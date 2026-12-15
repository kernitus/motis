#include "gtest/gtest.h"

#include <chrono>
#include <string_view>

#include "boost/json.hpp"
#include "date/date.h"

#include "nigiri/loader/dir.h"
#include "nigiri/loader/gtfs/load_timetable.h"
#include "nigiri/loader/import_context.h"
#include "nigiri/loader/init_finish.h"
#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/stib_convert.h"
#include "motis/rt/stib_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;
using namespace std::chrono_literals;
using namespace date;

constexpr auto kSource = n::source_idx_t{0U};
constexpr auto kDay = date::sys_days{2026_y / December / 10};
constexpr auto kNow = date::sys_seconds{kDay + 7h + 10min};

n::timetable load_timetable() {
  auto tt = n::timetable{};
  tt.date_range_ = {kDay - date::days{1}, kDay + date::days{2}};
  auto ctx = n::loader::import_context{tt};
  n::loader::register_special_stations(tt, ctx);
  auto const files = n::loader::mem_dir::read(R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
1,STIB,https://example.be,Europe/Brussels

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
1001,Depart,50.83,4.35
1002F,Neighbourhood,50.84,4.36
1003,Square,50.85,4.37
1004,Terminus,50.86,4.38

# routes.txt
route_id,agency_id,route_short_name,route_type
R10,1,10,3
R20,1,20,3
R21,1,20,3

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
R10,S,early,DÉLTA,1
R10,S,next,DÉLTA,1
R20,S,station,Schaerbeek Gare,1
R21,S,other,Schaerbeek Grand,1

# translations.txt
table_name,field_name,language,translation,record_id,record_sub_id,field_value
trips,trip_headsign,nl,Eindpunt,early,,
trips,trip_headsign,nl,Eindpunt,next,,

# calendar_dates.txt
service_id,date,exception_type
S,20261210,1

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
early,08:10:00,08:10:00,1001,1
early,08:14:00,08:14:00,1002F,2
early,08:18:00,08:18:00,1003,3
early,08:22:00,08:22:00,1004,4
next,08:20:00,08:20:00,1001,1
next,08:24:00,08:24:00,1002F,2
next,08:28:00,08:28:00,1003,3
next,08:32:00,08:32:00,1004,4
station,08:18:00,08:18:00,1001,1
station,08:22:00,08:22:00,1002F,2
other,08:20:00,08:20:00,1001,1
other,08:24:00,08:24:00,1003,2
)");
  n::loader::gtfs::load_timetable({.default_tz_ = "Europe/Brussels"}, kSource,
                                  files, tt, ctx);
  n::loader::finalize(tt, ctx);
  return tt;
}

struct scenario {
  scenario() { schedule_.refresh(kNow); }

  transit_realtime::FeedMessage predictions(
      std::string_view const json, date::sys_seconds const now = kNow) {
    auto feed = transit_realtime::FeedMessage{};
    matcher_.update(schedule_, boost::json::parse(json).as_array(), now, feed);
    return feed;
  }

  n::timetable tt_{load_timetable()};
  stib_schedule schedule_{tt_, kSource};
  stib_predictions matcher_{};
};

TEST(stib_predictions, keeps_valid_multilingual_times_and_skips_placeholders) {
  auto fixture = scenario{};
  auto const feed = fixture.predictions(R"(
[
  {"pointid":1001,"lineid":"10","passingtimes":"bad list"},
  {"pointid":1001,"lineid":"10","passingtimes":{"unexpected":true}},
  {"pointid":1002,"lineid":10,"passingtimes":"[{\"expectedArrivalTime\":\"2026-12-10T08:15:30.55+01:00\",\"destination\":{\"nl\":\"Eindpunt\"},\"message\":{\"nl\":\"Laatste vertrek\"}}]"},
  {"pointid":"1003","lineid":"10","passingtimes":[
    {"expectedArrivalTime":"2026-12-10T07:21:00Z","message":{"en":"End of service"},"destination":{"fr":"Delta"}},
    {"expectedArrivalTime":"2026-12-10T08:25:00+01:00"},
    {"expectedArrivalTime":"2026-12-10T08:25:00","destination":{"fr":"Delta"}}
  ]}
]
)");
  ASSERT_EQ(1, feed.entity_size());
  auto const& trip = feed.entity(0).trip_update();
  EXPECT_EQ("early", trip.trip().trip_id());
  EXPECT_EQ("R10", trip.trip().route_id());
  EXPECT_EQ("20261210", trip.trip().start_date());
  ASSERT_EQ(1, trip.stop_time_update_size());
  EXPECT_EQ("1002F", trip.stop_time_update(0).stop_id());
  EXPECT_EQ(2U, trip.stop_time_update(0).stop_sequence());
  EXPECT_EQ((kDay + 7h + 15min + 31s).time_since_epoch().count(),
            trip.stop_time_update(0).arrival().time());
}

TEST(stib_predictions,
     rejects_loosely_ambiguous_destinations_and_accepts_exact) {
  auto fixture = scenario{};
  auto const loose = fixture.predictions(R"(
[{"pointid":"1001","lineid":"20","passingtimes":[
  {"expectedArrivalTime":"2026-12-10T07:20:00Z","destination":{"fr":"SCHAERBEEK G."}}
]}]
)");
  EXPECT_EQ(0, loose.entity_size());

  auto const exact = fixture.predictions(R"(
[{"pointid":"1001","lineid":"20","passingtimes":[
  {"expectedArrivalTime":"2026-12-10T07:20:00Z","destination":{"fr":"SCHAERBEEK GARE"}}
]}]
)");
  ASSERT_EQ(1, exact.entity_size());
  EXPECT_EQ("station", exact.entity(0).trip_update().trip().trip_id());
}

TEST(stib_predictions, preserves_trip_assignment_across_two_polls) {
  auto fixture = scenario{};
  constexpr auto first = R"(
[{"pointid":"1002","lineid":"10","passingtimes":[
  {"expectedArrivalTime":"2026-12-10T07:20:00Z","destination":{"fr":"Delta"}}
]}]
)";
  constexpr auto second = R"(
[{"pointid":"1002","lineid":"10","passingtimes":[
  {"expectedArrivalTime":"2026-12-10T07:21:00Z","destination":{"fr":"Delta"}}
]}]
)";
  auto const initial = fixture.predictions(first);
  ASSERT_EQ(1, initial.entity_size());
  ASSERT_EQ("early", initial.entity(0).trip_update().trip().trip_id());
  auto const retained = fixture.predictions(second, kNow + 40s);
  ASSERT_EQ(1, retained.entity_size());
  EXPECT_EQ("early", retained.entity(0).trip_update().trip().trip_id());
  auto const expired = fixture.predictions(second, kNow + 6min);
  ASSERT_EQ(1, expired.entity_size());
  EXPECT_EQ("next", expired.entity(0).trip_update().trip().trip_id());
}

TEST(stib_predictions,
     excludes_a_stop_prediction_that_conflicts_with_the_trip) {
  auto fixture = scenario{};
  auto const feed = fixture.predictions(R"(
[
  {"pointid":"1001","lineid":"10","passingtimes":[
    {"expectedArrivalTime":"2026-12-10T07:11:00Z","destination":{"fr":"Delta"}}
  ]},
  {"pointid":"1002","lineid":"10","passingtimes":[
    {"expectedArrivalTime":"2026-12-10T07:15:00Z","destination":{"fr":"Delta"}}
  ]},
  {"pointid":"1003","lineid":"10","passingtimes":[
    {"expectedArrivalTime":"2026-12-10T07:14:30Z","destination":{"fr":"Delta"}}
  ]},
  {"pointid":"1004","lineid":"10","passingtimes":[
    {"expectedArrivalTime":"2026-12-10T07:24:00Z","destination":{"fr":"Delta"}}
  ]}
]
)");
  ASSERT_EQ(1, feed.entity_size());
  auto const& update = feed.entity(0).trip_update();
  ASSERT_EQ(3, update.stop_time_update_size());
  EXPECT_EQ("1001", update.stop_time_update(0).stop_id());
  EXPECT_EQ("1002F", update.stop_time_update(1).stop_id());
  EXPECT_EQ("1004", update.stop_time_update(2).stop_id());
}

}  // namespace
}  // namespace motis
