#include <algorithm>
#include <array>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

#include "nigiri/loader/load.h"

#include "motis/rt/stib_schedule.h"

namespace {

namespace n = nigiri;
using namespace date::literals;
using namespace std::chrono_literals;

constexpr auto kGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
STIB,STIB,https://www.stib-mivb.be,Europe/Brussels

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
001002B,Central,50.85,4.35
1002A,Central,50.8501,4.3501
1055,Central,50.85,4.3503
1002TMP,Temporary,50.8499,4.3503
1003,Terminus,50.855,4.36

# routes.txt
route_id,agency_id,route_short_name,route_type
R10,STIB,10,0
R11,STIB,10,0
R20,STIB,20,3

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
R10,yesterday,night,St-Job,0
R10,today,early,St-Job,0
R11,today,branch,Terminus,0
R20,today,temporary,Temporary,0

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
night,24:10:00,24:10:00,001002B,10
night,24:20:00,24:20:00,1003,20
early,00:25:00,00:25:00,001002B,10
early,00:35:00,00:35:00,1003,20
branch,00:35:00,00:35:00,1002A,1
branch,00:37:00,00:37:00,1055,2
branch,00:43:00,00:43:00,1003,3
temporary,00:45:00,00:45:00,1003,1
temporary,00:55:00,00:55:00,1002TMP,2

# translations.txt
table_name,field_name,language,translation,record_id,record_sub_id,field_value
trips,trip_headsign,nl,Sint-Job,,,St-Job
trips,trip_headsign,fr,Place Saint-Job,,,St-Job

# calendar_dates.txt
service_id,date,exception_type
yesterday,20261214,1
today,20261215,1
)";

constexpr auto kPrevious = date::sys_days{2026_y / 12 / 14};
constexpr auto kToday = date::sys_days{2026_y / 12 / 15};
constexpr auto kNow = date::sys_seconds{kPrevious + 23h + 8min};

TEST(stib_schedule, finds_calls_across_brussels_midnight) {
  auto const tt = n::loader::load({{"test", kGtfs}}, {},
                                  {kPrevious, kToday + date::days{2}});
  auto schedule = motis::stib_schedule{tt, n::source_idx_t{0}};
  schedule.refresh(kNow);
  auto const line = schedule.routes("10");
  ASSERT_EQ(2U, line.size());
  auto const first = std::ranges::find_if(
      line, [&](auto const r) { return schedule.route_id(r) == "R10"; });
  ASSERT_NE(line.end(), first);
  auto const selected_route = std::array{*first};
  auto const stop = schedule.resolve_stop("01002", selected_route);
  ASSERT_TRUE(stop.has_value());
  EXPECT_EQ("001002B", schedule.schedule_.stop_id(*stop));
  auto const calls = schedule.calls(*first, *stop);
  ASSERT_EQ(2U, calls.size());
  EXPECT_EQ(kPrevious, calls[0].run_->service_day_);
  EXPECT_EQ(kToday, calls[1].run_->service_day_);
  EXPECT_EQ(kPrevious + 23h + 10min, calls[0].time());
  EXPECT_EQ(kPrevious + 23h + 25min, calls[1].time());
  EXPECT_EQ(10U, calls[0].run_->calls_[calls[0].index_].sequence_);
  EXPECT_EQ(schedule.pattern(*calls[0].run_), schedule.pattern(*calls[1].run_));
  EXPECT_THAT(schedule.headsigns(*calls[0].run_),
              testing::UnorderedElementsAre("place saint-job", "saint-job"));

  schedule.refresh(kNow + 24h);
  auto const next = schedule.calls(*first, *stop);
  ASSERT_EQ(1U, next.size());
  EXPECT_EQ(kToday, next.front().run_->service_day_);
  EXPECT_EQ("early", schedule.schedule_.trip_id(next.front().run_->trip_));
}

TEST(stib_schedule, resolves_platform_aliases_only_when_unambiguous) {
  auto const tt = n::loader::load({{"test", kGtfs}}, {},
                                  {kPrevious, kToday + date::days{2}});
  auto schedule = motis::stib_schedule{tt, n::source_idx_t{0}};
  schedule.refresh(kNow);
  auto const line = schedule.routes("10");
  ASSERT_EQ(2U, line.size());
  auto const first = std::ranges::find_if(
      line, [&](auto const r) { return schedule.route_id(r) == "R10"; });
  ASSERT_NE(line.end(), first);
  auto const a = schedule.schedule_.find_stop("1002A");
  auto const b = schedule.schedule_.find_stop("001002B");
  auto const sibling = schedule.schedule_.find_stop("1055");
  ASSERT_TRUE(a.has_value());
  ASSERT_TRUE(b.has_value());
  ASSERT_TRUE(sibling.has_value());
  EXPECT_FALSE(schedule.resolve_stop("1002", line).has_value());
  EXPECT_THAT(schedule.served_platforms("1002", line),
              testing::UnorderedElementsAre(*a, *b));
  EXPECT_EQ(a, schedule.resolve_stop("1002A", line));
  auto const selected_route = std::array{*first};
  EXPECT_EQ(b, schedule.resolve_stop("1002A", selected_route));
  EXPECT_THAT(schedule.sibling_platforms({&*b, 1U}, line),
              testing::UnorderedElementsAre(*a, *sibling));
  EXPECT_TRUE(schedule.platforms("1002ZZ").empty());
  auto const temporary = schedule.resolve_stop("1002TMP", line);
  ASSERT_TRUE(temporary.has_value());
  EXPECT_EQ("1002TMP", schedule.schedule_.stop_id(*temporary));
}

TEST(stib_schedule, normalises_saint_aliases_without_changing_other_words) {
  EXPECT_EQ("place saint-job", motis::stib_normalise("  Plácé   St-JÖB "));
  EXPECT_EQ("parvis saint.gilles", motis::stib_normalise("Parvis Ste.Gilles"));
  EXPECT_EQ("saint pieters", motis::stib_normalise("SINT\u00A0PIETERS"));
  EXPECT_EQ("stalle stephanie saintctelette",
            motis::stib_normalise("STALLE STEPHANIE SAINTCTELETTE"));
}

}  // namespace
