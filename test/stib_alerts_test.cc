#include "gtest/gtest.h"

#include <chrono>
#include <string>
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
1002F,Square,50.84,4.36
1002G,Square,50.85,4.37
1003,Terminus,50.86,4.38

# routes.txt
route_id,agency_id,route_short_name,route_type
R10,1,10,3
R20,1,20,3

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
R10,S,first,Square,1
R20,S,second,Terminus,1

# calendar_dates.txt
service_id,date,exception_type
S,20261210,1

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
first,08:10:00,08:10:00,1001,1
first,08:14:00,08:14:00,1002F,2
second,08:20:00,08:20:00,1002G,1
second,08:24:00,08:24:00,1003,2
)");
  n::loader::gtfs::load_timetable({.default_tz_ = "Europe/Brussels"}, kSource,
                                  files, tt, ctx);
  n::loader::finalize(tt, ctx);
  return tt;
}

transit_realtime::FeedMessage alerts(boost::json::array const& records) {
  auto const tt = load_timetable();
  auto schedule = stib_schedule{tt, kSource};
  schedule.refresh(kDay + 8h);
  auto feed = transit_realtime::FeedMessage{};
  stib_alerts(schedule, records, feed);
  return feed;
}

TEST(stib_alerts,
     pairs_the_named_line_with_its_platform_but_keeps_skipped_stop) {
  auto const input = boost::json::parse(R"(
[
  {"id":41,"lines":"[{\"id\":10},{\"id\":\"10\"}]","points":[{"id":"1002"},{"id":"1003"},{"id":"01003"}],
   "content":[{"text":[{"en":"  Works. Until December, buses use the other platform. Allow extra time.  ","fr":"Travaux. Le bus part d'un autre quai."}]},
              {"text":"[{\"nl\":\"Werken bij het perron.\"},{\"en\":\" Use the other entrance. \"}]"}]},
  {"id":41,"lines":[{"id":"10"}],"content":[{"text":[{"en":"Duplicate"}]}]}
]
)");
  auto const feed = alerts(input.as_array());
  ASSERT_EQ(1, feed.entity_size());
  auto const& entry = feed.entity(0);
  EXPECT_EQ("alert-41", entry.id());
  auto const& alert = entry.alert();
  EXPECT_EQ(transit_realtime::Alert::UNKNOWN_EFFECT, alert.effect());
  EXPECT_EQ(0, alert.active_period_size());
  ASSERT_EQ(2, alert.informed_entity_size());
  EXPECT_EQ("R10", alert.informed_entity(0).route_id());
  EXPECT_EQ("1002F", alert.informed_entity(0).stop_id());
  EXPECT_FALSE(alert.informed_entity(1).has_route_id());
  EXPECT_EQ("1003", alert.informed_entity(1).stop_id());
  ASSERT_EQ(3, alert.description_text().translation_size());
  EXPECT_EQ("en", alert.description_text().translation(0).language());
  EXPECT_EQ(
      "Works. Until December, buses use the other platform. Allow extra "
      "time.\nUse the other entrance.",
      alert.description_text().translation(0).text());
  EXPECT_EQ("fr", alert.description_text().translation(1).language());
  EXPECT_EQ("nl", alert.description_text().translation(2).language());
  EXPECT_EQ("Works. Until December, buses use the other platform.",
            alert.header_text().translation(0).text());
}

TEST(stib_alerts, resolves_many_lines_and_stops_independently) {
  auto const input = boost::json::parse(R"(
[
  {"id":"broken","lines":[{}],"content":[{"text":[{"en":"Unusable"}]}]},
  {"id":"unknown","lines":[{"id":"99"}],"points":[{"id":"9999"}],
   "content":[{"text":[{"en":"Unresolvable"}]}]},
  {"id":"multi","lines":[{"id":"10"},{"id":"20"}],
   "points":[{"id":"1002"},{"id":"1003"}],
   "content":[{"text":[{"en":"Shared notice"}]}]}
]
)");
  auto const feed = alerts(input.as_array());
  ASSERT_EQ(1, feed.entity_size());
  auto const& owner = feed.entity(0);
  EXPECT_EQ("alert-multi", owner.id());
  auto const& alert = owner.alert();
  ASSERT_EQ(3, alert.informed_entity_size());
  EXPECT_EQ("R10", alert.informed_entity(0).route_id());
  EXPECT_EQ("R20", alert.informed_entity(1).route_id());
  EXPECT_FALSE(alert.informed_entity(0).has_stop_id());
  EXPECT_FALSE(alert.informed_entity(1).has_stop_id());
  EXPECT_EQ("1003", alert.informed_entity(2).stop_id());
  EXPECT_FALSE(alert.informed_entity(2).has_route_id());
}

TEST(stib_alerts,
     trims_long_headlines_at_a_word_boundary_without_splitting_utf8) {
  auto body = std::string{"École "};
  for (auto i = 0U; i != 120U; ++i) {
    body += "é";
  }
  auto const input = boost::json::array{boost::json::object{
      {"id", "long"},
      {"points", boost::json::array{boost::json::object{{"id", "1003"}}}},
      {"content",
       boost::json::array{boost::json::object{
           {"text", boost::json::array{boost::json::object{{"fr", body}}}}}}}}};
  auto const feed = alerts(input);
  ASSERT_EQ(1, feed.entity_size());
  auto const& alert = feed.entity(0).alert();
  ASSERT_EQ(1, alert.header_text().translation_size());
  EXPECT_EQ("École…", alert.header_text().translation(0).text());
  EXPECT_EQ(body, alert.description_text().translation(0).text());
}

}  // namespace
}  // namespace motis
