#include "boost/json/parse.hpp"
#include "gtest/gtest.h"

#include <algorithm>
#include <filesystem>

#include "nigiri/loader/load.h"
#include "nigiri/shapes_storage.h"
#include "fmt/format.h"

#include "motis/rt/stib_convert.h"
#include "motis/rt/stib_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;
namespace rt = transit_realtime;
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace date::literals;

constexpr auto kDay = date::sys_days{2026_y / 12 / 15};
constexpr auto kEight = kDay + 7h;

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
route_id,service_id,trip_id,trip_headsign,direction_id,shape_id
R10,active,t0800,Last stop,0,loop
R10,active,t0810,Last stop,0,loop
R10,active,t0820,Last stop,0,loop
R10,active,r0805,First stop,1,

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
t0800,08:00:00,08:00:00,1001,2
t0800,08:04:00,08:04:00,1002F,5
t0800,08:08:00,08:08:00,1003,8
t0810,08:10:00,08:10:00,1001,2
t0810,08:14:00,08:14:00,1002F,5
t0810,08:18:00,08:18:00,1003,8
t0820,08:20:00,08:20:00,1001,2
t0820,08:24:00,08:24:00,1002F,5
t0820,08:28:00,08:28:00,1003,8
r0805,08:05:00,08:05:00,1003,2
r0805,08:09:00,08:09:00,1002F,5
r0805,08:13:00,08:13:00,1001,8

# shapes.txt
shape_id,shape_pt_lat,shape_pt_lon,shape_pt_sequence
loop,50.800,4.350,0
loop,50.800,4.355,1
loop,50.810,4.350,2
loop,50.820,4.350,3

# calendar_dates.txt
service_id,date,exception_type
active,20261215,1
)";

n::timetable timetable(n::shapes_storage* shapes = nullptr,
                       std::string_view const gtfs = kGtfs) {
  return n::loader::load({{"stib", std::string{gtfs}}}, {},
                         {kDay, kDay + date::days{2}}, nullptr, shapes);
}

rt::FeedMessage positions(stib_schedule& schedule,
                          date::sys_seconds const now,
                          std::string_view const records,
                          stib_delays const& delays = {},
                          n::shapes_storage const* shapes = nullptr) {
  schedule.refresh(now);
  auto feed = rt::FeedMessage{};
  stib_positions(schedule, shapes, boost::json::parse(records).as_array(), now,
                 delays, feed);
  return feed;
}

TEST(stib_positions, assigns_moving_and_waiting_vehicles_to_distinct_trips) {
  auto const tt = timetable();
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const now = kEight + 10min + 30s;
  auto const feed = positions(schedule, now, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":1001,"directionId":"1003","distanceFromPoint":0},
      {"pointId":1001,"directionId":"1003","distanceFromPoint":"150"}
    ]}])");
  ASSERT_EQ(2, feed.entity_size());
  auto const& moving = feed.entity(0).vehicle();
  EXPECT_EQ("t0810", moving.trip().trip_id());
  EXPECT_EQ("20261215", moving.trip().start_date());
  EXPECT_EQ("R10", moving.trip().route_id());
  EXPECT_EQ(rt::VehiclePosition::IN_TRANSIT_TO, moving.current_status());
  EXPECT_EQ("1002F", moving.stop_id());
  EXPECT_EQ(5U, moving.current_stop_sequence());
  EXPECT_EQ(now.time_since_epoch().count(), moving.timestamp());
  auto const& waiting = feed.entity(1).vehicle();
  EXPECT_EQ("t0820", waiting.trip().trip_id());
  EXPECT_EQ(rt::VehiclePosition::STOPPED_AT, waiting.current_status());
  EXPECT_EQ("1001", waiting.stop_id());
}

TEST(stib_positions, uses_delays_for_trip_attribution) {
  auto const tt = timetable();
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const now = kEight + 16min;
  auto const records = R"([{"lineid":10,"vehiclepositions":
    "[{\"pointId\":\"1002\",\"directionId\":\"1003\",\"distanceFromPoint\":30}]"}])";
  auto const on_time = positions(schedule, now, records);
  ASSERT_EQ(1, on_time.entity_size());
  EXPECT_EQ("t0810", on_time.entity(0).vehicle().trip().trip_id());

  auto const trip = std::ranges::find_if(
      schedule.schedule_.trips_,
      [&](auto t) { return schedule.schedule_.trip_id(t) == "t0800"; });
  ASSERT_NE(schedule.schedule_.trips_.end(), trip);
  auto const delayed =
      positions(schedule, now, records, {{{*trip, kDay}, 12min}});
  ASSERT_EQ(1, delayed.entity_size());
  EXPECT_EQ("t0800", delayed.entity(0).vehicle().trip().trip_id());
}

TEST(stib_positions,
     short_working_does_not_move_a_stop_forward_in_vehicle_order) {
  auto gtfs = std::string{kGtfs};
  gtfs.insert(gtfs.find("\n# stop_times.txt"),
              "R10,active,short,Last stop,0,loop\n");
  gtfs.insert(gtfs.find("\n# shapes.txt"),
              "short,08:03:00,08:03:00,1002F,5\n"
              "short,08:07:00,08:07:00,1003,8\n");
  auto const tt = timetable(nullptr, gtfs);
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const feed = positions(schedule, kEight + 13min + 30s, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":1002,"directionId":"1003","distanceFromPoint":50},
      {"pointId":1001,"directionId":"1003","distanceFromPoint":100}
    ]}])");
  ASSERT_EQ(2, feed.entity_size());
  EXPECT_EQ("t0810", feed.entity(0).vehicle().trip().trip_id());
  EXPECT_EQ("1002F", feed.entity(0).vehicle().stop_id());
  EXPECT_EQ("t0800", feed.entity(1).vehicle().trip().trip_id());
  EXPECT_EQ("1003", feed.entity(1).vehicle().stop_id());
}

TEST(stib_positions, uses_stop_coordinates_and_direction_without_a_trip) {
  auto const tt = timetable();
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const feed = positions(schedule, kEight - 2h, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":"1002","directionId":"1003"}
    ]}])");
  ASSERT_EQ(1, feed.entity_size());
  auto const& position = feed.entity(0).vehicle();
  EXPECT_EQ("stib-10-1002", position.vehicle().id());
  EXPECT_FALSE(position.trip().has_trip_id());
  EXPECT_FALSE(position.has_current_stop_sequence());
  EXPECT_EQ("R10", position.trip().route_id());
  ASSERT_TRUE(position.trip().has_direction_id());
  EXPECT_EQ(0U, position.trip().direction_id());
  EXPECT_NEAR(50.810, position.position().latitude(), 0.00001);
  EXPECT_NEAR(4.350, position.position().longitude(), 0.00001);
}

TEST(stib_positions, omits_ambiguous_stops_and_non_finite_distances) {
  auto const tt = timetable();
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const feed = positions(schedule, kEight + 9min, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":"1002","directionId":"9999","distanceFromPoint":12}
    ]},{"lineid":"10","vehiclepositions":[
      {"pointId":"1002","directionId":"1003","distanceFromPoint":"nan"}
    ]}])");
  EXPECT_EQ(0, feed.entity_size());
}

struct temporary_directory {
  temporary_directory() {
    for (auto sequence = 0U;; ++sequence) {
      path_ = fs::temp_directory_path() /
              fmt::format("motis-test-stib-vehicle-shape-{}", sequence);
      if (fs::create_directory(path_)) {
        return;
      }
    }
  }

  ~temporary_directory() {
    auto error = std::error_code{};
    fs::remove_all(path_, error);
  }

  fs::path path_;
};

TEST(stib_positions, walks_the_loaded_shape_and_clamps_at_the_next_stop) {
  auto const directory = temporary_directory{};
  auto shapes =
      n::shapes_storage{directory.path_, cista::mmap::protection::WRITE};
  auto const tt = timetable(&shapes);
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const feed = positions(schedule, kEight + 12min,
                              R"([{"lineid":"10","vehiclepositions":[
        {"pointId":"1001","directionId":"1003","distanceFromPoint":100},
        {"pointId":"1001","directionId":"1003","distanceFromPoint":9000}
      ]}])",
                              {}, &shapes);
  ASSERT_EQ(2, feed.entity_size());
  auto const& eastbound = feed.entity(0).vehicle().position();
  EXPECT_NEAR(50.800, eastbound.latitude(), 0.00001);
  EXPECT_GT(eastbound.longitude(), 4.351);
  EXPECT_LT(eastbound.longitude(), 4.355);
  ASSERT_TRUE(eastbound.has_bearing());
  EXPECT_NEAR(90.0, eastbound.bearing(), 0.01);
  auto const& clamped = feed.entity(1).vehicle().position();
  EXPECT_NEAR(50.810, clamped.latitude(), 0.00001);
  EXPECT_NEAR(4.350, clamped.longitude(), 0.00001);
}

std::string gtfs_with_shape(std::string_view const vertices) {
  auto gtfs = std::string{kGtfs};
  auto const first = gtfs.find("loop,50.800,4.350,0");
  auto const last = gtfs.find("# calendar_dates.txt", first);
  gtfs.replace(first, last - first, vertices);
  return gtfs;
}

TEST(stib_positions,
     starts_between_shape_vertices_and_walks_past_the_last_stop) {
  auto const directory = temporary_directory{};
  auto shapes =
      n::shapes_storage{directory.path_, cista::mmap::protection::WRITE};
  auto const gtfs = gtfs_with_shape(R"(loop,50.795,4.350,0
loop,50.805,4.350,1
loop,50.815,4.350,2
loop,50.825,4.350,3
loop,50.825,4.350,4

)");
  auto const tt = timetable(&shapes, gtfs);
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const middles = positions(schedule, kEight + 12min, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":1001,"directionId":"1003","distanceFromPoint":200},
      {"pointId":1001,"directionId":"1003","distanceFromPoint":9000}
    ]}])",
                                 {}, &shapes);
  ASSERT_EQ(2, middles.entity_size());
  EXPECT_NEAR(50.80180, middles.entity(0).vehicle().position().latitude(),
              0.00001);
  EXPECT_NEAR(50.81000, middles.entity(1).vehicle().position().latitude(),
              0.00001);

  auto const terminal = positions(schedule, kEight + 18min, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":1003,"directionId":"1003","distanceFromPoint":0},
      {"pointId":1003,"directionId":"1003","distanceFromPoint":200},
      {"pointId":1003,"directionId":"1003","distanceFromPoint":9000}
    ]}])",
                                  {}, &shapes);
  ASSERT_EQ(3, terminal.entity_size());
  EXPECT_NEAR(50.82000, terminal.entity(0).vehicle().position().latitude(),
              0.00001);
  EXPECT_NEAR(50.82180, terminal.entity(1).vehicle().position().latitude(),
              0.00001);
  EXPECT_NEAR(50.82500, terminal.entity(2).vehicle().position().latitude(),
              0.00001);
}

TEST(stib_positions, favours_the_first_pass_near_a_stop_on_a_loop) {
  auto const directory = temporary_directory{};
  auto shapes =
      n::shapes_storage{directory.path_, cista::mmap::protection::WRITE};
  auto const gtfs = gtfs_with_shape(R"(loop,50.799,4.35025,0
loop,50.805,4.35025,1
loop,50.807,4.35500,2
loop,50.800,4.35000,3
loop,50.810,4.35000,4
loop,50.820,4.35000,5

)");
  auto const tt = timetable(&shapes, gtfs);
  auto schedule = stib_schedule{tt, n::source_idx_t{0}};
  auto const feed = positions(schedule, kEight + 12min, R"(
    [{"lineid":"10","vehiclepositions":[
      {"pointId":1001,"directionId":"1003","distanceFromPoint":200}
    ]}])",
                              {}, &shapes);
  ASSERT_EQ(1, feed.entity_size());
  auto const& location = feed.entity(0).vehicle().position();
  EXPECT_NEAR(50.80180, location.latitude(), 0.00001);
  EXPECT_NEAR(4.35025, location.longitude(), 0.00001);
}

}  // namespace
}  // namespace motis
