#include <algorithm>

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
route_id,service_id,trip_id,trip_headsign,direction_id,block_id
tram,saturday,night,Eastbound,1,BLOCK
tram,saturday,return,Westbound,0,BLOCK
tram,sunday,noon,,,
bus,sunday,other,Westbound,0,

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
night,23:50:15,23:50:15,A,2
night,24:01:37,24:02:09,B,7
night,24:10:57,24:10:57,C,13
return,24:12:07,24:12:07,C,10
return,24:18:21,24:18:21,A,30
noon,12:00:17,12:00:17,A,10
noon,12:10:00,12:10:00,B,20
noon,12:20:00,12:20:00,C,30
other,13:00:42,13:00:42,C,1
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
      {{"first", kGtfs, {.gtfs_schedule_details_agency_ = "10000"}},
       {"second", kGtfs}},
      {.merge_dupes_intra_src_ = false, .merge_dupes_inter_src_ = false},
      {kSaturday, kSunday + date::days{2}});
}

motis::operator_run const* find_run(
    motis::operator_schedule const& schedule,
    std::span<motis::operator_run const> const runs,
    std::string_view const id) {
  auto const found = std::ranges::find_if(
      runs, [&](auto const& run) { return schedule.trip_id(run.trip_) == id; });
  return found == runs.end() ? nullptr : &*found;
}

TEST(operator_schedule, resolves_service_day_and_stop_sequences) {
  auto const tt = load_timetable();
  auto schedule = motis::operator_schedule{tt, n::source_idx_t{0}, "10000"};
  ASSERT_EQ(3U, schedule.trips_.size());
  auto const saturday = schedule.runs(kSaturday);
  auto const* night = find_run(schedule, saturday, "night");
  ASSERT_NE(nullptr, night);
  auto const& run = *night;
  EXPECT_EQ("tram", schedule.route_id(run.trip_));
  EXPECT_EQ("Red", schedule.route_name(run.trip_));
  EXPECT_EQ(1U, schedule.direction(run.trip_));
  EXPECT_EQ(kSaturday, run.service_day_);
  ASSERT_NE(n::string_idx_t::invalid(), run.service_id_);
  EXPECT_EQ("saturday", tt.strings_.get(run.service_id_));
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
  EXPECT_EQ(kSaturday + 23h + 50min + 15s, *first.departure_);
  EXPECT_EQ(kSunday + 1min + 37s, *middle.arrival_);
  EXPECT_EQ(kSunday + 2min + 9s, *middle.departure_);
  EXPECT_EQ(kSunday + 10min + 57s, *last.arrival_);
  EXPECT_EQ("Eastbound", tt.get_default_translation(last.headsign_));
  EXPECT_EQ("B", schedule.stop_id(middle.stop_));
  EXPECT_EQ("Middle Stop", schedule.stop_name(middle.stop_));
  EXPECT_DOUBLE_EQ(53.36, schedule.coordinates(middle.stop_).lat_);

  auto const* returning = find_run(schedule, saturday, "return");
  ASSERT_NE(nullptr, returning);
  EXPECT_EQ(run.run_.t_, returning->run_.t_);
  ASSERT_GT(returning->run_.stop_range_.from_, 0U);
  ASSERT_EQ(2U, returning->calls_.size());
  EXPECT_FALSE(returning->calls_.front().arrival_.has_value());
  ASSERT_TRUE(returning->calls_.front().departure_.has_value());
  ASSERT_TRUE(returning->calls_.back().arrival_.has_value());
  EXPECT_EQ(kSunday + 12min + 7s, *returning->calls_.front().departure_);
  EXPECT_EQ(kSunday + 18min + 21s, *returning->calls_.back().arrival_);

  auto const sunday = schedule.runs(kSunday);
  ASSERT_EQ(1U, sunday.size());
  auto const& noon = sunday.front();
  EXPECT_EQ("noon", schedule.trip_id(noon.trip_));
  EXPECT_FALSE(schedule.direction(noon.trip_).has_value());
  ASSERT_EQ(3U, noon.calls_.size());
  EXPECT_EQ(30U, noon.calls_.back().sequence_);
  ASSERT_TRUE(noon.calls_.front().departure_.has_value());
  EXPECT_EQ(kSunday + 11h + 17s, *noon.calls_.front().departure_);
  EXPECT_EQ("Last Stop",
            tt.get_default_translation(noon.calls_.front().headsign_));
  EXPECT_TRUE(schedule.runs(kSunday + date::days{1}).empty());
  EXPECT_NE(nullptr, find_run(schedule, schedule.runs(kSaturday), "night"));
}

TEST(operator_schedule, falls_back_to_minutes_without_imported_details) {
  auto const tt = load_timetable();
  auto bus = motis::operator_schedule{tt, n::source_idx_t{0}, "bus"};
  auto const runs = bus.runs(kSunday);
  ASSERT_EQ(1U, runs.size());
  EXPECT_EQ(n::string_idx_t::invalid(), runs.front().service_id_);
  auto const first = runs.front().calls_.front().departure_;
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(kSunday + 12h, *first);

  auto minute_only = motis::operator_schedule{tt, n::source_idx_t{1}, "10000"};
  auto const* preceding =
      find_run(minute_only, minute_only.runs(kSaturday), "night");
  ASSERT_NE(nullptr, preceding);
  EXPECT_EQ(n::string_idx_t::invalid(), preceding->service_id_);
  auto const arrival = preceding->calls_.back().arrival_;
  ASSERT_TRUE(arrival.has_value());
  EXPECT_EQ(kSunday + 10min, *arrival);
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
  ASSERT_EQ(2U, schedule.runs(kSaturday).size());
  ASSERT_EQ(1U, schedule.runs(kSunday).size());
  EXPECT_TRUE(schedule.runs(kSunday + date::days{1}).empty());

  auto const revisited = schedule.runs(kSaturday);
  EXPECT_TRUE(schedule.runs(kSunday + date::days{2}).empty());

  ASSERT_EQ(2U, revisited.size());
  auto const* night = find_run(schedule, revisited, "night");
  ASSERT_NE(nullptr, night);
  EXPECT_EQ(kSaturday, night->service_day_);
}

}  // namespace
