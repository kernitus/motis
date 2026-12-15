#include "gtest/gtest.h"

#include <chrono>
#include <string>
#include <string_view>

#include "date/date.h"

#include "nigiri/loader/dir.h"
#include "nigiri/loader/gtfs/load_timetable.h"
#include "nigiri/loader/import_context.h"
#include "nigiri/loader/init_finish.h"
#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/luas_match.h"
#include "motis/rt/luas_network.h"
#include "motis/rt/operator_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;
using namespace std::chrono_literals;
using namespace date;

constexpr auto kSource = n::source_idx_t{0U};
constexpr auto kDay = date::sys_days{2026_y / December / 12};
constexpr auto kNow = date::sys_seconds{kDay + 12h};
constexpr auto kStopList = R"(
<stops>
  <line name="Red Line">
    <stop abrev="WEST" lat="53.35" long="-6.25">West</stop>
    <stop abrev="CENTRE" lat="53.36" long="-6.26">Centre</stop>
    <stop abrev="EAST" lat="53.37" long="-6.27">East</stop>
    <stop abrev="NORTH" lat="53.38" long="-6.28">North</stop>
  </line>
</stops>
)";

n::timetable load_timetable() {
  auto tt = n::timetable{};
  tt.date_range_ = {kDay - date::days{1}, kDay + date::days{2}};
  auto ctx = n::loader::import_context{tt};
  n::loader::register_special_stations(tt, ctx);
  auto const files = n::loader::mem_dir::read(R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
10000,Luas,https://example.ie,Europe/Dublin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,West,53.35,-6.25
B,Centre,53.36,-6.26
C,East,53.37,-6.27
D,North,53.38,-6.28

# routes.txt
route_id,agency_id,route_short_name,route_type
red,10000,Red,0

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
red,S,first,Terminus,1
red,S,following,Terminus,1
red,S,branch-centre,Branch Terminus,1
red,S,branch-north,Branch Terminus,1
red,S,close,Close,1
red,S,subminute,Short Hop,1
red,S,dwell,Crossing Dwell,1
red,S,overlap,Overlap,1
red,T,overlap-later,Overlap,1
red,P,night,After Midnight,1

# calendar_dates.txt
service_id,date,exception_type
S,20261212,1
T,20261212,1
P,20261211,1

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
first,12:02:00,12:02:00,A,10
first,12:04:00,12:04:00,B,20
first,12:06:00,12:06:00,C,30
following,12:04:00,12:04:00,A,1
following,12:06:00,12:06:00,B,2
following,12:08:00,12:08:00,C,3
branch-centre,12:02:00,12:02:00,A,1
branch-centre,12:04:00,12:04:00,B,2
branch-north,12:02:00,12:02:00,A,1
branch-north,12:04:00,12:04:00,D,2
close,12:02:00,12:02:00,A,1
close,12:03:00,12:03:00,B,2
subminute,12:42:05,12:42:05,A,1
subminute,12:42:55,12:42:55,B,2
dwell,12:00:15,12:00:15,A,1
dwell,12:01:50,12:02:10,B,2
dwell,12:02:50,12:02:50,C,3
overlap,12:18:00,12:18:00,A,1
overlap,12:20:00,12:20:00,B,2
overlap-later,12:22:00,12:22:00,A,1
overlap-later,12:24:00,12:24:00,B,2
night,24:02:00,24:02:00,A,1
night,24:04:00,24:04:00,B,2
)");
  n::loader::gtfs::load_timetable({.default_tz_ = "Europe/Dublin",
                                   .gtfs_schedule_details_agency_ = "10000"},
                                  kSource, files, tt, ctx);
  n::loader::finalize(tt, ctx);
  return tt;
}

struct scenario {
  scenario() { network_.map_stops(kStopList); }

  n::timetable tt_{load_timetable()};
  operator_schedule schedule_{tt_, kSource, "10000"};
  luas_network network_{schedule_};
  luas_matcher matcher_{schedule_, network_};
};

void put(luas_boards& boards,
         std::string const& code,
         date::sys_seconds const arrival,
         std::string_view const destination = "Terminus",
         date::sys_seconds const observed = kNow) {
  auto& board = boards[code];
  board.observed_ = observed;
  board.calls_[1].push_back({std::string{destination}, arrival});
}

TEST(luas_match, joins_adjacent_arrivals_with_their_platforms_and_sequences) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  put(boards, "WEST", kNow + 2min, "TERMINUS ");
  put(boards, "CENTRE", kNow + 4min);
  put(boards, "EAST", kNow + 6min);
  auto const feed = fixture.matcher_.convert(boards, kNow);
  ASSERT_EQ(1, feed.entity_size());
  auto const& trip = feed.entity(0).trip_update();
  EXPECT_EQ("first", trip.trip().trip_id());
  EXPECT_EQ("red", trip.trip().route_id());
  EXPECT_EQ("20261212", trip.trip().start_date());
  EXPECT_EQ(1U, trip.trip().direction_id());
  ASSERT_EQ(3, trip.stop_time_update_size());
  EXPECT_EQ("A", trip.stop_time_update(0).stop_id());
  EXPECT_EQ("B", trip.stop_time_update(1).stop_id());
  EXPECT_EQ("C", trip.stop_time_update(2).stop_id());
  EXPECT_EQ(20U, trip.stop_time_update(1).stop_sequence());
  EXPECT_EQ((kNow + 4min).time_since_epoch().count(),
            trip.stop_time_update(1).arrival().time());
  EXPECT_FALSE(trip.stop_time_update(1).has_departure());
}

TEST(luas_match, drops_the_same_observation_matched_to_two_branches) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  put(boards, "WEST", kNow + 2min, "Branch Terminus");
  put(boards, "CENTRE", kNow + 4min, "Branch Terminus");
  put(boards, "NORTH", kNow + 4min, "Branch Terminus");
  EXPECT_EQ(0, fixture.matcher_.convert(boards, kNow).entity_size());
}

TEST(luas_match,
     excludes_same_minute_arrivals_that_would_imply_no_travel_time) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  put(boards, "WEST", kNow + 2min, "Close");
  put(boards, "CENTRE", kNow + 2min + 59s, "Close");
  EXPECT_EQ(0, fixture.matcher_.convert(boards, kNow).entity_size());
}

TEST(luas_match, uses_original_seconds_for_a_short_scheduled_hop) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  auto const first = kNow + 42min + 45s;
  auto const second = kNow + 43min + 35s;
  auto const observed = kNow + 42min;
  put(boards, "WEST", first, "Short Hop", observed);
  put(boards, "CENTRE", second, "Short Hop", observed);

  auto const feed = fixture.matcher_.convert(boards, observed);
  ASSERT_EQ(1, feed.entity_size());
  auto const& trip = feed.entity(0).trip_update();
  EXPECT_EQ("subminute", trip.trip().trip_id());
  ASSERT_EQ(2, trip.stop_time_update_size());
  EXPECT_EQ(first.time_since_epoch().count(),
            trip.stop_time_update(0).arrival().time());
  EXPECT_EQ(second.time_since_epoch().count(),
            trip.stop_time_update(1).arrival().time());
}

TEST(luas_match, respects_dwell_across_the_minute_boundary) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  put(boards, "CENTRE", kNow + 1min + 50s, "Crossing Dwell");
  put(boards, "EAST", kNow + 2min + 50s, "Crossing Dwell");
  EXPECT_EQ(0, fixture.matcher_.convert(boards, kNow).entity_size());
}

TEST(luas_match, keeps_past_forecast_in_ambiguity_check_until_board_expires) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  auto const observed = kNow + 1min;
  put(boards, "WEST", kNow + 2min, "Terminus", observed);
  put(boards, "WEST", kNow + 3min, "Terminus", observed);
  put(boards, "CENTRE", kNow + 4min, "Terminus", observed);
  EXPECT_EQ(0,
            fixture.matcher_.convert(boards, kNow + 2min + 1s).entity_size());

  boards.at("WEST").calls_[1].erase(boards.at("WEST").calls_[1].begin());
  EXPECT_EQ(1,
            fixture.matcher_.convert(boards, kNow + 2min + 1s).entity_size());
  EXPECT_EQ(0,
            fixture.matcher_.convert(boards, kNow + 3min + 1s).entity_size());
}

TEST(luas_match, preserves_a_trip_assignment_when_a_later_poll_is_ambiguous) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  put(boards, "WEST", kNow + 2min);
  put(boards, "CENTRE", kNow + 4min);
  auto const first = fixture.matcher_.convert(boards, kNow);
  ASSERT_EQ(1, first.entity_size());
  ASSERT_EQ("first", first.entity(0).trip_update().trip().trip_id());

  auto later = luas_boards{};
  put(later, "WEST", kNow + 3min + 30s, "Terminus", kNow + 1min);
  put(later, "CENTRE", kNow + 5min + 30s, "Terminus", kNow + 1min);
  auto const linked = fixture.matcher_.convert(later, kNow + 1min);
  ASSERT_EQ(1, linked.entity_size());
  EXPECT_EQ("first", linked.entity(0).trip_update().trip().trip_id());

  auto independent = luas_matcher{fixture.schedule_, fixture.network_};
  EXPECT_EQ(0, independent.convert(later, kNow + 1min).entity_size());
}

TEST(luas_match, declines_updates_when_two_services_with_the_same_days_fit) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  put(boards, "WEST", kNow + 18min, "Overlap");
  put(boards, "CENTRE", kNow + 20min, "Overlap");
  EXPECT_EQ(0, fixture.matcher_.convert(boards, kNow).entity_size());
}

TEST(luas_match,
     uses_the_previous_service_date_when_a_trip_starts_past_midnight) {
  auto fixture = scenario{};
  auto boards = luas_boards{};
  auto const midnight = date::sys_seconds{kDay};
  put(boards, "WEST", midnight + 2min, "After Midnight", midnight);
  put(boards, "CENTRE", midnight + 4min, "After Midnight", midnight);
  auto const feed = fixture.matcher_.convert(boards, midnight);
  ASSERT_EQ(1, feed.entity_size());
  EXPECT_EQ("night", feed.entity(0).trip_update().trip().trip_id());
  EXPECT_EQ("20261211", feed.entity(0).trip_update().trip().start_date());
}

}  // namespace
}  // namespace motis
