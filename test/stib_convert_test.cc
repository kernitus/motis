#include "gtest/gtest.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "boost/json.hpp"
#include "date/date.h"

#include "nigiri/loader/load.h"
#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/stib_convert.h"

namespace motis {
namespace {

namespace n = nigiri;
using namespace std::chrono_literals;
using namespace date::literals;

constexpr auto kDay = date::sys_days{2026_y / 12 / 15};
constexpr auto kNow = date::sys_seconds{kDay + 7h + 10min};

constexpr auto kGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
STIB,STIB,https://example.test,Europe/Brussels

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
1001,First stop,50.800,4.350
1002F,Middle stop,50.810,4.350
1003,Last stop,50.820,4.350

# routes.txt
route_id,agency_id,route_short_name,route_type
R10,STIB,10,3

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
R10,active,t0810,Last stop,0
R10,active,t0820,Last stop,0

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
t0810,08:10:00,08:10:00,1001,2
t0810,08:14:00,08:14:00,1002F,5
t0810,08:18:00,08:18:00,1003,8
t0820,08:20:00,08:20:00,1001,2
t0820,08:24:00,08:24:00,1002F,5
t0820,08:28:00,08:28:00,1003,8

# calendar_dates.txt
service_id,date,exception_type
active,20261215,1
)";

auto const kFirstNotice = R"(
[{"id":"works","lines":[{"id":"10"}],"content":[{"text":[{"en":"Road works"}]}]}]
)";
auto const kLatestNotice = R"(
[{"id":"diversion","lines":[{"id":"10"}],"content":[{"text":[{"en":"Diversion"}]}]}]
)";
auto const kFirstWaiting = R"(
[{"pointid":1002,"lineid":"10","passingtimes":[
  {"expectedArrivalTime":"2026-12-15T08:15:00+01:00","destination":{"en":"Last stop"}}
]}]
)";
auto const kLatestWaiting = R"(
[{"pointid":1002,"lineid":"10","passingtimes":[
  {"expectedArrivalTime":"2026-12-15T08:25:00+01:00","destination":{"en":"Last stop"}}
]}]
)";
auto const kMovingVehicle = R"(
[{"lineid":"10","vehiclepositions":[
  {"pointId":1001,"directionId":"1003","distanceFromPoint":150}
]}]
)";
auto const kWaitingVehicle = R"(
[{"lineid":"10","vehiclepositions":[
  {"pointId":1001,"directionId":"1003","distanceFromPoint":0}
]}]
)";

boost::json::array records(std::string_view const source) {
  return boost::json::parse(source).as_array();
}

struct snapshot {
  std::vector<std::string> notices_;
  std::vector<std::pair<std::string, std::int64_t>> predictions_;
  std::vector<std::pair<std::string, std::uint64_t>> vehicles_;

  bool operator==(snapshot const&) const = default;
};

snapshot observe(stib_converter& converter, date::sys_seconds const now) {
  auto result = snapshot{};
  for (auto const& entity : converter.current(now).entity()) {
    if (entity.has_alert()) {
      result.notices_.push_back(entity.id());
    }
    if (entity.has_trip_update()) {
      auto const& trip = entity.trip_update();
      result.predictions_.emplace_back(
          trip.trip().trip_id(), trip.stop_time_update(0).arrival().time());
    }
    if (entity.has_vehicle()) {
      auto const& vehicle = entity.vehicle();
      result.vehicles_.emplace_back(vehicle.trip().trip_id(),
                                    vehicle.timestamp());
    }
  }
  return result;
}

TEST(stib_convert, replaces_and_expires_endpoints_independently) {
  auto const tt =
      n::loader::load({{"stib", kGtfs}}, {}, {kDay, kDay + date::days{2}});
  auto converter = stib_converter{tt, nullptr, n::source_idx_t{0U}};

  converter.notices(records(kFirstNotice), kNow);
  converter.waiting(records(kFirstWaiting), kNow);
  converter.vehicles(records(kMovingVehicle), kNow + 40s);
  auto const initial = observe(converter, kNow + 40s);
  ASSERT_EQ((snapshot{{"alert-works"},
                      {{"t0810", (kNow + 5min).time_since_epoch().count()}},
                      {{"t0810", (kNow + 40s).time_since_epoch().count()}}}),
            initial);

  converter.waiting(records(kLatestWaiting), kNow + 80s);
  auto expected = initial;
  expected.predictions_ = {
      {"t0820", (kNow + 15min).time_since_epoch().count()}};
  EXPECT_EQ(expected, observe(converter, kNow + 80s));

  converter.notices(records(kLatestNotice), kNow + 2min);
  expected.notices_ = {"alert-diversion"};
  EXPECT_EQ(expected, observe(converter, kNow + 2min));
  EXPECT_EQ(expected, observe(converter, kNow + 5min + 39s));

  expected.vehicles_.clear();
  EXPECT_EQ(expected, observe(converter, kNow + 5min + 40s));

  converter.vehicles(records(kWaitingVehicle), kNow + 6min);
  expected.vehicles_ = {{"t0820", (kNow + 6min).time_since_epoch().count()}};
  EXPECT_EQ(expected, observe(converter, kNow + 6min));

  expected.predictions_.clear();
  EXPECT_EQ(expected, observe(converter, kNow + 6min + 20s));
  EXPECT_EQ(expected, observe(converter, kNow + 6min + 21s));

  expected.vehicles_.clear();
  EXPECT_EQ(expected, observe(converter, kNow + 11min));
  EXPECT_EQ(expected, observe(converter, kNow + 20min));
}

TEST(stib_convert, empty_snapshots_replace_only_their_own_data) {
  auto const tt =
      n::loader::load({{"stib", kGtfs}}, {}, {kDay, kDay + date::days{2}});
  auto converter = stib_converter{tt, nullptr, n::source_idx_t{0U}};
  converter.notices(records(kFirstNotice), kNow);
  converter.waiting(records(kFirstWaiting), kNow);
  converter.vehicles(records(kMovingVehicle), kNow + 40s);

  auto expected = observe(converter, kNow + 40s);
  ASSERT_EQ(1U, expected.notices_.size());
  ASSERT_EQ(1U, expected.predictions_.size());
  ASSERT_EQ(1U, expected.vehicles_.size());

  converter.notices({}, kNow + 41s);
  expected.notices_.clear();
  EXPECT_EQ(expected, observe(converter, kNow + 41s));

  converter.vehicles({}, kNow + 42s);
  expected.vehicles_.clear();
  EXPECT_EQ(expected, observe(converter, kNow + 42s));

  converter.waiting({}, kNow + 43s);
  EXPECT_EQ(snapshot{}, observe(converter, kNow + 43s));
}

}  // namespace
}  // namespace motis
