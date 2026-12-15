#include "gtest/gtest.h"

#include "nigiri/loader/load.h"
#include "nigiri/timetable.h"

#include "motis/rt/operator_schedule.h"

namespace {

namespace n = nigiri;
using namespace std::chrono_literals;
using namespace date::literals;

constexpr auto kGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
10000,Luas,https://www.luas.ie,Europe/Dublin
bus,Bus,https://example.com,Europe/Dublin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,First Stop,53.35,-6.27
B,Middle Stop,53.36,-6.26
C,Last Stop,53.37,-6.25

# routes.txt
route_id,agency_id,route_short_name,route_type
tram,10000,Red,0
bus,bus,42,3

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
tram,saturday,night,Eastbound,1
tram,sunday,noon,,
bus,sunday,other,Westbound,0

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
night,23:50:00,23:50:00,A,2
night,24:01:00,24:02:00,B,7
night,24:10:00,24:10:00,C,13
noon,12:00:00,12:00:00,A,10
noon,12:10:00,12:10:00,B,20
noon,12:20:00,12:20:00,C,30
other,13:00:00,13:00:00,C,1
other,13:10:00,13:10:00,A,2

# calendar_dates.txt
service_id,date,exception_type
saturday,20260328,1
sunday,20260329,1
)";

constexpr auto kSaturday = date::sys_days{2026_y / 3 / 28};
constexpr auto kSunday = date::sys_days{2026_y / 3 / 29};

n::timetable load_timetable() {
  return n::loader::load(
      {{"first", kGtfs}, {"second", kGtfs}},
      {.merge_dupes_intra_src_ = false, .merge_dupes_inter_src_ = false},
      {kSaturday, kSunday + date::days{2}});
}

TEST(operator_schedule, resolves_service_day_and_stop_sequences) {
  auto const tt = load_timetable();
  auto schedule = motis::operator_schedule{tt, n::source_idx_t{0}, "10000"};
  ASSERT_EQ(2U, schedule.trips_.size());
  auto const night = schedule.runs(kSaturday);
  ASSERT_EQ(1U, night.size());
  auto const& run = night.front();
  EXPECT_EQ("night", schedule.trip_id(run.trip_));
  EXPECT_EQ("tram", schedule.route_id(run.trip_));
  EXPECT_EQ("Red", schedule.route_name(run.trip_));
  EXPECT_EQ(1U, schedule.direction(run.trip_));
  EXPECT_EQ(kSaturday, run.service_day_);
  ASSERT_EQ(3U, run.calls_.size());
  auto const& first = run.calls_.front();
  auto const& middle = run.calls_[1];
  auto const& last = run.calls_.back();
  EXPECT_EQ(2U, first.sequence_);
  EXPECT_EQ(7U, middle.sequence_);
  EXPECT_EQ(13U, last.sequence_);
  EXPECT_FALSE(first.arrival_.has_value());
  EXPECT_FALSE(last.departure_.has_value());
  ASSERT_TRUE(first.departure_.has_value());
  ASSERT_TRUE(middle.arrival_.has_value());
  ASSERT_TRUE(middle.departure_.has_value());
  ASSERT_TRUE(last.arrival_.has_value());
  EXPECT_EQ(kSaturday + 23h + 50min, *first.departure_);
  EXPECT_EQ(kSunday + 1min, *middle.arrival_);
  EXPECT_EQ(kSunday + 2min, *middle.departure_);
  EXPECT_EQ(kSunday + 10min, *last.arrival_);
  EXPECT_EQ("Eastbound", tt.get_default_translation(last.headsign_));
  EXPECT_EQ("B", schedule.stop_id(middle.stop_));
  EXPECT_EQ("Middle Stop", schedule.stop_name(middle.stop_));
  EXPECT_DOUBLE_EQ(53.36, schedule.coordinates(middle.stop_).lat_);

  auto const sunday = schedule.runs(kSunday);
  ASSERT_EQ(1U, sunday.size());
  auto const& noon = sunday.front();
  EXPECT_EQ("noon", schedule.trip_id(noon.trip_));
  EXPECT_FALSE(schedule.direction(noon.trip_).has_value());
  ASSERT_EQ(3U, noon.calls_.size());
  EXPECT_EQ(30U, noon.calls_.back().sequence_);
  ASSERT_TRUE(noon.calls_.front().departure_.has_value());
  EXPECT_EQ(kSunday + 11h, *noon.calls_.front().departure_);
  EXPECT_EQ("Last Stop",
            tt.get_default_translation(noon.calls_.front().headsign_));
  EXPECT_TRUE(schedule.runs(kSunday + date::days{1}).empty());
  EXPECT_EQ("night", schedule.trip_id(schedule.runs(kSaturday).front().trip_));
}

TEST(operator_schedule, scopes_agencies_and_stops_to_the_configured_source) {
  auto const tt = load_timetable();
  auto first = motis::operator_schedule{tt, n::source_idx_t{0}};
  auto second = motis::operator_schedule{tt, n::source_idx_t{1}, "bus"};
  auto const a1 = first.find_stop("A");
  auto const a2 = second.find_stop("A");
  ASSERT_TRUE(a1.has_value());
  ASSERT_TRUE(a2.has_value());
  EXPECT_NE(*a1, *a2);
  EXPECT_EQ("A", second.stop_id(*a2));
  EXPECT_EQ(2U, first.runs(kSunday).size());
  auto const runs = second.runs(kSunday);
  ASSERT_EQ(1U, runs.size());
  EXPECT_EQ("other", second.trip_id(runs.front().trip_));
  EXPECT_EQ(*a2, runs.front().calls_.back().stop_);
  EXPECT_TRUE(second.runs(kSaturday).empty());
  auto none = motis::operator_schedule{tt, n::source_idx_t{0}, "unknown"};
  EXPECT_TRUE(none.runs(kSunday).empty());
}

TEST(operator_schedule, keeps_a_recently_revisited_service_day_available) {
  auto const tt = load_timetable();
  auto schedule = motis::operator_schedule{tt, n::source_idx_t{0}, "10000"};
  ASSERT_EQ(1U, schedule.runs(kSaturday).size());
  ASSERT_EQ(1U, schedule.runs(kSunday).size());
  EXPECT_TRUE(schedule.runs(kSunday + date::days{1}).empty());

  auto const revisited = schedule.runs(kSaturday);
  EXPECT_TRUE(schedule.runs(kSunday + date::days{2}).empty());

  ASSERT_EQ(1U, revisited.size());
  EXPECT_EQ(kSaturday, revisited.front().service_day_);
  EXPECT_EQ("night", schedule.trip_id(revisited.front().trip_));
}

}  // namespace
