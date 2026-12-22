#include "gtest/gtest.h"

#include <algorithm>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "boost/json.hpp"
#include "boost/url/url.hpp"

#include "utl/init_from.h"

#include "nigiri/rt/frun.h"
#include "nigiri/rt/gtfsrt_update.h"
#include "nigiri/rt/rt_timetable.h"

#include "motis/data.h"
#include "motis/endpoints/refresh_itinerary.h"
#include "motis/endpoints/routing.h"
#include "motis/endpoints/stop_times.h"
#include "motis/endpoints/trip.h"
#include "motis/import.h"
#include "motis/rt_update.h"
#include "motis/tag_lookup.h"
#include "motis/vehicle_positions.h"

using namespace motis;
using namespace std::chrono_literals;
namespace gtfs = transit_realtime;
namespace n = nigiri;

namespace {

constexpr auto kDay = date::sys_days{date::year{2026} / 12 / 9};
constexpr auto kObserved = kDay + 10h + 3min + 17s;
constexpr auto kBus = "20261209_10:00_first_bus";
constexpr auto kDuplicate = "20261209_10:00_second_bus";
constexpr auto kNextDay = "20261210_10:00_first_bus";
constexpr auto kForecastOnly = "20261209_10:29_first_forecast";
constexpr auto kAdded = "20261209_10:04_first_extra";

constexpr auto const kGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
local,City Bus,https://city.example,Etc/UTC
# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,Museum,53.35,-6.25
B,Square,53.36,-6.25
C,Station,53.37,-6.25
# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
city,local,41,,3
# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
city,day,bus,Station,0
city,day,forecast,Station,
city,day,night,Station,0
# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
bus,10:00:00,10:00:00,A,10
bus,10:03:00,10:04:00,B,20
bus,10:12:00,10:12:00,C,30
forecast,10:29:00,10:29:00,A,1
forecast,10:40:00,10:40:00,C,2
night,23:55:00,23:55:00,A,10
night,24:05:00,24:05:00,B,20
night,24:14:00,24:14:00,C,30
# calendar_dates.txt
service_id,date,exception_type
day,20261209,1
day,20261210,1
)";

std::uint64_t unix_seconds(date::sys_seconds const time) {
  return static_cast<std::uint64_t>(time.time_since_epoch().count());
}

gtfs::FeedMessage new_feed(date::sys_seconds const as_of) {
  auto feed = gtfs::FeedMessage{};
  auto* const header = feed.mutable_header();
  header->set_gtfs_realtime_version("2.0");
  header->set_timestamp(unix_seconds(as_of));
  return feed;
}

gtfs::VehiclePosition& add_position(gtfs::FeedMessage& feed,
                                    std::string const& entity_id,
                                    std::string const& trip_id,
                                    date::sys_seconds const observed) {
  auto* const entity = feed.add_entity();
  entity->set_id(entity_id);
  auto& v = *entity->mutable_vehicle();
  auto& trip = *v.mutable_trip();
  trip.set_trip_id(trip_id);
  trip.set_start_date("20261209");
  trip.set_route_id("city");
  v.set_timestamp(unix_seconds(observed));
  v.mutable_position()->set_latitude(53.36F);
  v.mutable_position()->set_longitude(-6.25F);
  return v;
}

}  // namespace

TEST(motis, vehicle_position_observations) {
  auto const cfg =
      config{.timetable_ =
                 config::timetable{.first_day_ = "2026-12-09",
                                   .num_days_ = 2,
                                   .datasets_ = {{"first", {.path_ = kGtfs}},
                                                 {"second", {.path_ = kGtfs}}}},
             .street_routing_ = false};
  auto const path = "test/data_vehicle_positions";
  import(cfg, path);
  auto d = data{path, cfg};
  d.init_rtt(kDay);

  auto const src = d.tags_->get_src("first");
  auto updates = vehicle_position_updates{};
  auto feed = new_feed(kObserved + 7s);
  auto& v = add_position(feed, "physical_bus", "bus", kObserved);
  v.mutable_vehicle()->set_id("vehicle_a");
  v.mutable_trip()->set_start_time("10:00:00");
  v.set_current_stop_sequence(20);
  v.set_current_status(gtfs::VehiclePosition::STOPPED_AT);
  auto& no_timestamp = add_position(feed, "future", "forecast", kObserved);
  no_timestamp.clear_timestamp();
  auto& no_known_direction =
      add_position(feed, "missing_direction", "forecast", kObserved);
  no_known_direction.mutable_trip()->clear_trip_id();
  no_known_direction.mutable_trip()->set_start_time("10:29:00");
  no_known_direction.mutable_trip()->set_direction_id(0);
  updates.apply(src, 0, feed, std::nullopt);

  auto const build_snapshot = [&](std::optional<date::sys_seconds> now) {
    return updates.snapshot(*d.tt_, *d.rt_->rtt_, *d.tags_, now);
  };
  d.rt_->vehicle_positions_ = build_snapshot(std::nullopt);
  auto const first_snapshot = d.rt_->vehicle_positions_;
  auto const position = first_snapshot->find(kBus);
  ASSERT_TRUE(position);
  EXPECT_EQ(*position->observedAt_, kObserved);
  EXPECT_FLOAT_EQ(position->lat_, 53.36F);
  EXPECT_FLOAT_EQ(position->lon_, -6.25F);
  EXPECT_EQ(position->stopId_, "first_B");
  EXPECT_EQ(position->stopSequence_, 20);
  EXPECT_EQ(position->status_, api::statusEnum::STOPPED_AT);
  EXPECT_EQ(position->nearbyStopName_, "Square");
  EXPECT_FALSE(first_snapshot->find(kDuplicate));
  EXPECT_FALSE(first_snapshot->find(kNextDay));
  EXPECT_FALSE(first_snapshot->find(kForecastOnly));

  auto const trip = utl::init_from<ep::trip>(d).value();
  auto const board = utl::init_from<ep::stop_times>(d).value();
  auto const plan = utl::init_from<ep::routing>(d).value();
  auto const route = [&](char const* query) {
    auto const result = plan(query);
    EXPECT_FALSE(result.itineraries_.empty());
    return result.itineraries_.at(0);
  };
  auto const board_query =
      "/api/v6/stoptimes?stopId=first_B&time=2026-12-09T10:03:00Z&n=3";
  auto const journey_query =
      "/api/v6/plan?fromPlace=first_B&toPlace=first_C"
      "&time=2026-12-09T10:03:00Z&numItineraries=1";
  auto const saved_trip = trip("/api/v6/trip?tripId=20261209_10:00_first_bus");
  EXPECT_EQ(saved_trip.vehiclePosition_, position);
  EXPECT_EQ(saved_trip.legs_.front().vehiclePosition_, position);
  EXPECT_FALSE(saved_trip.legs_.front().realTime_);
  auto const saved_board = board(board_query).stopTimes_.front();
  EXPECT_EQ(saved_board.vehiclePosition_, position);
  EXPECT_FALSE(saved_board.realTime_);
  auto const saved_journey = route(journey_query);
  EXPECT_FALSE(saved_journey.vehiclePosition_);
  EXPECT_EQ(saved_journey.legs_.front().vehiclePosition_, position);
  EXPECT_FALSE(saved_journey.legs_.front().realTime_);
  auto const refresh = utl::init_from<ep::refresh_itinerary>(d).value();
  auto refresh_url =
      boost::urls::url{"/api/v6/refresh-itinerary?detailedLegs=false"};
  refresh_url.params().set("itineraryId", saved_journey.id_);
  EXPECT_EQ(refresh(refresh_url).legs_.front().vehiclePosition_, position);
  EXPECT_FALSE(board("/api/v6/stoptimes?stopId=first_B"
                     "&time=2026-12-09T10:03:00Z&realtimeMode=OFF&n=3")
                   .stopTimes_.front()
                   .vehiclePosition_);
  auto const position_json = boost::json::value_from(*position).as_object();
  EXPECT_EQ(position_json.at("observedAt").as_string(), "2026-12-09T10:03:17Z");

  auto night_updates = vehicle_position_updates{};
  auto const after_midnight = kDay + 24h + 5min + 27s;
  auto night = new_feed(after_midnight + 10s);
  add_position(night, "night_bus", "night", after_midnight)
      .mutable_trip()
      ->clear_start_date();
  night_updates.apply(src, 0, night, std::nullopt);
  auto const night_snapshot =
      night_updates.snapshot(*d.tt_, *d.rt_->rtt_, *d.tags_, std::nullopt);
  auto const night_bus = night_snapshot->find("20261209_23:55_first_night");
  ASSERT_TRUE(night_bus);
  EXPECT_EQ(*night_bus->observedAt_, after_midnight);
  EXPECT_FALSE(night_snapshot->find("20261210_23:55_first_night"));

  auto prediction = new_feed(kObserved + 8s);
  auto* const entry = prediction.add_entity();
  entry->set_id("prediction");
  auto& update = *entry->mutable_trip_update();
  update.mutable_trip()->set_trip_id("forecast");
  update.mutable_trip()->set_start_date("20261209");
  auto* const delayed = update.add_stop_time_update();
  delayed->set_stop_sequence(1);
  delayed->mutable_departure()->set_delay(120);
  n::rt::gtfsrt_update_msg(*d.tt_, *d.rt_->rtt_, src, "first", prediction);
  auto const predicted_trip =
      trip("/api/v6/trip?tripId=20261209_10:29_first_forecast").legs_.front();
  EXPECT_TRUE(predicted_trip.realTime_);
  EXPECT_FALSE(predicted_trip.vehiclePosition_);

  auto added = new_feed(kObserved + 9s);
  auto* const added_trip = added.add_entity();
  added_trip->set_id("extra");
  auto& addition = *added_trip->mutable_trip_update();
  auto& descriptor = *addition.mutable_trip();
  descriptor.set_trip_id("extra");
  descriptor.set_route_id("city");
  descriptor.set_start_date("20261209");
  descriptor.set_start_time("10:04:00");
  descriptor.set_schedule_relationship(gtfs::TripDescriptor::ADDED);
  auto& from = *addition.add_stop_time_update();
  from.set_stop_id("B");
  from.set_stop_sequence(1);
  from.mutable_departure()->set_time(unix_seconds(kDay + 10h + 4min));
  auto& to = *addition.add_stop_time_update();
  to.set_stop_id("C");
  to.set_stop_sequence(2);
  to.mutable_arrival()->set_time(unix_seconds(kDay + 10h + 13min));
  n::rt::gtfsrt_update_msg(*d.tt_, *d.rt_->rtt_, src, "first", added);
  auto added_report = new_feed(kObserved + 10s);
  auto& extra = add_position(added_report, "shuttle", "extra", kObserved);
  *extra.mutable_trip() = descriptor;
  updates.apply(src, 1, added_report, std::nullopt);
  d.rt_->vehicle_positions_ = build_snapshot(std::nullopt);
  EXPECT_TRUE(d.rt_->vehicle_positions_->find(kAdded));
  EXPECT_TRUE(trip("/api/v6/trip?tripId=20261209_10:04_first_extra")
                  .legs_.front()
                  .vehiclePosition_);

  auto conflict = new_feed(kObserved + 12s);
  auto& conflicting = add_position(conflict, "second_bus", "bus", kObserved);
  conflicting.mutable_position()->set_longitude(-6.26F);
  updates.apply(src, 2, conflict, std::nullopt);
  EXPECT_FALSE(build_snapshot(std::nullopt)->find(kBus));
  auto deletion = new_feed(kObserved + 13s);
  deletion.mutable_header()->set_incrementality(gtfs::FeedHeader::DIFFERENTIAL);
  auto* const deleted = deletion.add_entity();
  deleted->set_id("second_bus");
  deleted->set_is_deleted(true);
  updates.apply(src, 2, deletion, std::nullopt);
  EXPECT_TRUE(build_snapshot(std::nullopt)->find(kBus));

  auto reassigned = new_feed(kObserved + 14s);
  reassigned.mutable_header()->set_incrementality(
      gtfs::FeedHeader::DIFFERENTIAL);
  auto& fresh =
      add_position(reassigned, "new_assignment", "extra", kObserved + 11s);
  fresh.mutable_vehicle()->set_id("vehicle_a");
  *fresh.mutable_trip() = descriptor;
  updates.apply(src, 0, reassigned, std::nullopt);
  auto const after_reassignment = build_snapshot(std::nullopt);
  EXPECT_FALSE(after_reassignment->find(kBus));
  auto const reassigned_position = after_reassignment->find(kAdded);
  ASSERT_TRUE(reassigned_position);
  EXPECT_EQ(*reassigned_position->observedAt_, kObserved + 11s);

  auto newer = new_feed(kObserved + 15s);
  auto& moved = add_position(newer, "physical_bus", "bus", kObserved + 12s);
  moved.clear_trip();
  updates.apply(src, 0, newer, std::nullopt);
  EXPECT_FALSE(build_snapshot(std::nullopt)->find(kBus));
  EXPECT_TRUE(first_snapshot->find(kBus));
  updates.apply(src, 0, feed, std::nullopt);
  EXPECT_FALSE(build_snapshot(std::nullopt)->find(kBus));
  auto restored = new_feed(kObserved + 16s);
  add_position(restored, "physical_bus", "bus", kObserved);
  updates.apply(src, 0, restored, std::nullopt);
  auto const live = build_snapshot(kObserved + 1min);
  EXPECT_TRUE(live->find(kBus, kObserved + 29min));
  EXPECT_FALSE(live->find(kBus, kObserved + 30min));

  auto cancellation = new_feed(kObserved + 18s);
  auto* const cancel = cancellation.add_entity();
  cancel->set_id("cancelled");
  auto* const cancelled = cancel->mutable_trip_update()->mutable_trip();
  cancelled->set_trip_id("bus");
  cancelled->set_start_date("20261209");
  cancelled->set_schedule_relationship(gtfs::TripDescriptor::CANCELED);
  n::rt::gtfsrt_update_msg(*d.tt_, *d.rt_->rtt_, src, "first", cancellation);
  d.rt_->vehicle_positions_ = build_snapshot(std::nullopt);
  EXPECT_FALSE(d.rt_->vehicle_positions_->find(kBus));
}

TEST(motis, vehicle_position_nearby_street) {
  auto const cfg =
      config{.osm_ = {"test/resources/vehicle_position_streets.osm.pbf"},
             .timetable_ =
                 config::timetable{.first_day_ = "2026-12-09",
                                   .num_days_ = 1,
                                   .datasets_ = {{"first", {.path_ = kGtfs}}}},
             .street_routing_ = true};
  auto const path = "test/data_vehicle_position_streets";
  import(cfg, path);
  auto d = data{path, cfg};
  d.init_rtt(kDay);

  auto const src = d.tags_->get_src("first");
  auto const position_at = [&](float const latitude, bool const load_streets) {
    auto updates = vehicle_position_updates{};
    auto feed = new_feed(kObserved + 7s);
    add_position(feed, "physical_bus", "bus", kObserved)
        .mutable_position()
        ->set_latitude(latitude);
    updates.apply(src, 0, feed, std::nullopt);
    return updates
        .snapshot(*d.tt_, *d.rt_->rtt_, *d.tags_, std::nullopt,
                  load_streets ? d.w_.get() : nullptr,
                  load_streets ? d.l_.get() : nullptr)
        ->find(kBus);
  };

  auto const near_road = position_at(53.35530F, true);
  ASSERT_TRUE(near_road);
  EXPECT_FALSE(near_road->nearbyStopName_);
  EXPECT_EQ(near_road->nearbyStreetName_, "Market Street");

  auto const near_stop = position_at(53.36F, true);
  ASSERT_TRUE(near_stop);
  EXPECT_EQ(near_stop->nearbyStopName_, "Square");
  EXPECT_FALSE(near_stop->nearbyStreetName_);

  auto const designation = position_at(53.365F, true);
  ASSERT_TRUE(designation);
  EXPECT_EQ(designation->nearbyStreetName_, "R118");

  for (auto const& missing :
       {position_at(53.35475F, true), position_at(53.35530F, false)}) {
    ASSERT_TRUE(missing);
    EXPECT_FALSE(missing->nearbyStopName_);
    EXPECT_FALSE(missing->nearbyStreetName_);
  }
}

namespace {

constexpr auto const kCorrectionGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
local,City Bus,https://city.example,Etc/UTC
# stops.txt
stop_id,stop_name,stop_lat,stop_lon,location_type,parent_station,platform_code
A,Depot,53.35,-6.25,0,,
B,Market,53.36,-6.25,0,,
C,Bridge,53.37,-6.25,0,,
D,Church,53.38,-6.25,0,,
E,Harbour,53.39,-6.25,0,,
P,College,53.40,-6.25,1,,
P1,College,53.40,-6.25,0,P,1
P2,College,53.40,-6.25,0,P,2
X,Farm,54.35,-6.25,0,,
Y,Mill,54.36,-6.25,0,,
S0,School,53.5,-6.25,0,,
S1,Temple,53.51,-6.25,0,,
S2,Forge,53.52,-6.25,0,,
S3,Castle,53.53,-6.25,0,,
S4,Lodge,53.54,-6.25,0,,
N3,Castle,53.5315,-6.25,0,,
N2,Forge,53.5215,-6.25,0,,
N1,Temple,53.5081,-6.25,0,,
N0,School,53.4981,-6.25,0,,
# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
city,local,41,,3
# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id,block_id
city,day,line,Harbour,0,
city,day,loop,Church,0,
city,day,outbound,Bridge,0,shift
city,day,onward,Harbour,0,shift
city,day,arriving,Market,0,rest
city,day,leaving,Church,0,rest
city,day,circle,Depot,0,
city,day,campus,Harbour,0,
city,day,street,School,0,
city,day,spur,Church,0,
city,day,rural,Mill,0,
# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
line,10:00:00,10:00:00,A,1
line,10:10:00,10:10:00,B,2
line,10:20:00,10:25:00,C,3
line,10:35:00,10:35:00,D,4
line,10:45:00,10:45:00,E,5
loop,11:00:00,11:00:00,A,1
loop,11:10:00,11:10:00,B,2
loop,11:20:00,11:20:00,C,3
loop,11:30:00,11:30:00,B,4
loop,11:40:00,11:40:00,D,5
outbound,12:00:00,12:00:00,A,1
outbound,12:10:00,12:10:00,B,2
outbound,12:20:00,12:20:00,C,3
onward,12:30:00,12:30:00,C,1
onward,12:40:00,12:40:00,D,2
onward,12:50:00,12:50:00,E,3
circle,13:00:00,13:00:00,A,1
circle,13:10:00,13:10:00,B,2
circle,13:20:00,13:20:00,C,3
circle,13:30:00,13:30:00,A,4
campus,14:00:00,14:00:00,A,5
campus,14:10:00,14:10:00,B,10
campus,14:20:00,14:20:00,C,15
campus,14:30:00,14:30:00,P1,20
campus,14:40:00,14:40:00,E,25
street,15:00:00,15:00:00,S0,1
street,15:05:00,15:05:00,S1,2
street,15:07:00,15:07:00,S2,3
street,15:08:00,15:08:00,S3,4
street,15:12:00,15:12:00,S4,5
street,15:16:00,15:16:00,N3,6
street,15:18:00,15:18:00,N2,7
street,15:20:00,15:20:00,N1,8
street,15:25:00,15:25:00,N0,9
spur,16:00:00,16:00:00,A,1
spur,16:10:00,16:10:00,B,2
spur,16:14:00,16:14:00,C,3
spur,16:18:00,16:18:00,B,4
spur,16:28:00,16:28:00,D,5
arriving,17:00:00,17:00:00,A,1
arriving,17:10:00,17:10:00,B,2
leaving,17:20:00,17:20:00,B,1
leaving,17:30:00,17:40:00,C,2
leaving,17:50:00,17:50:00,D,3
rural,00:00:00,00:00:00,X,1
rural,00:10:00,00:10:00,Y,2
# frequencies.txt
trip_id,start_time,end_time,headway_secs,exact_times
rural,11:20:00,12:20:00,60,1
# calendar_dates.txt
service_id,date,exception_type
day,20261209,1
)";

constexpr auto kLine = "20261209_10:00_first_line";
constexpr auto kLoop = "20261209_11:00_first_loop";
constexpr auto kOutbound = "20261209_12:00_first_outbound";
constexpr auto kOnward = "20261209_12:30_first_onward";
constexpr auto kCircle = "20261209_13:00_first_circle";
constexpr auto kCampus = "20261209_14:00_first_campus";
constexpr auto kStreet = "20261209_15:00_first_street";
constexpr auto kSpur = "20261209_16:00_first_spur";
constexpr auto kArriving = "20261209_17:00_first_arriving";
constexpr auto kLeaving = "20261209_17:20_first_leaving";

constexpr auto kAtA = 53.35F;
constexpr auto kAtB = 53.36F;
constexpr auto kAtC = 53.37F;
constexpr auto kAtD = 53.38F;
constexpr auto kAtE = 53.39F;
constexpr auto kBetweenBAndC = 53.365F;
constexpr auto kBetweenCAndD = 53.375F;

n::unixtime_t at(std::chrono::hours const h, std::chrono::minutes const m) {
  return n::unixtime_t{kDay + h + m};
}

// The scheduled arrivals and departures of each trip, in event order.
using times_t = std::vector<n::unixtime_t>;
auto const kLineSchedule =
    times_t{at(10h, 0min),  at(10h, 10min), at(10h, 10min), at(10h, 20min),
            at(10h, 25min), at(10h, 35min), at(10h, 35min), at(10h, 45min)};
// The line when a vehicle is seen one minute late at the third stop, where it
// has five minutes to wait.
auto const kLineSeenAtBridge =
    times_t{at(10h, 1min),  at(10h, 11min), at(10h, 11min), at(10h, 21min),
            at(10h, 25min), at(10h, 35min), at(10h, 35min), at(10h, 45min)};
auto const kLoopSchedule =
    times_t{at(11h, 0min),  at(11h, 10min), at(11h, 10min), at(11h, 20min),
            at(11h, 20min), at(11h, 30min), at(11h, 30min), at(11h, 40min)};
auto const kOutboundSchedule =
    times_t{at(12h, 0min), at(12h, 10min), at(12h, 10min), at(12h, 20min)};
auto const kOnwardSchedule =
    times_t{at(12h, 30min), at(12h, 40min), at(12h, 40min), at(12h, 50min)};
auto const kCircleSchedule =
    times_t{at(13h, 0min),  at(13h, 10min), at(13h, 10min),
            at(13h, 20min), at(13h, 20min), at(13h, 30min)};
auto const kCampusSchedule =
    times_t{at(14h, 0min),  at(14h, 10min), at(14h, 10min), at(14h, 20min),
            at(14h, 20min), at(14h, 30min), at(14h, 30min), at(14h, 40min)};

auto const kStreetSchedule =
    times_t{at(15h, 0min),  at(15h, 5min),  at(15h, 5min),  at(15h, 7min),
            at(15h, 7min),  at(15h, 8min),  at(15h, 8min),  at(15h, 12min),
            at(15h, 12min), at(15h, 16min), at(15h, 16min), at(15h, 18min),
            at(15h, 18min), at(15h, 20min), at(15h, 20min), at(15h, 25min)};
auto const kSpurSchedule =
    times_t{at(16h, 0min),  at(16h, 10min), at(16h, 10min), at(16h, 14min),
            at(16h, 14min), at(16h, 18min), at(16h, 18min), at(16h, 28min)};

auto const kArrivingSchedule = times_t{at(17h, 0min), at(17h, 10min)};
auto const kLeavingSchedule =
    times_t{at(17h, 20min), at(17h, 30min), at(17h, 40min), at(17h, 50min)};

times_t shifted(times_t times, std::chrono::minutes const delay) {
  for (auto& t : times) {
    t += delay;
  }
  return times;
}

gtfs::TripUpdate update_for(std::string const& trip_id) {
  auto update = gtfs::TripUpdate{};
  update.mutable_trip()->set_trip_id(trip_id);
  update.mutable_trip()->set_start_date("20261209");
  return update;
}

// A single prediction for the first stop, which applies to the whole trip.
gtfs::TripUpdate late(std::string const& trip_id,
                      std::chrono::seconds const delay,
                      unsigned const first_stop_sequence = 1U) {
  auto update = update_for(trip_id);
  auto* const first = update.add_stop_time_update();
  first->set_stop_sequence(first_stop_sequence);
  first->mutable_departure()->set_delay(static_cast<int>(delay.count()));
  return update;
}

struct seen {
  std::string trip_id_;
  float latitude_;
  date::sys_seconds observed_;
  std::string vehicle_{"bus"};
  std::string start_time_{};
};

struct vehicle_position_corrections : testing::Test {
  static void SetUpTestSuite() {
    auto const cfg =
        config{.timetable_ =
                   config::timetable{
                       .first_day_ = "2026-12-09",
                       .num_days_ = 1,
                       .datasets_ = {{"first", {.path_ = kCorrectionGtfs}}}},
               .street_routing_ = false};
    auto const path = "test/data_vehicle_position_corrections";
    import(cfg, path);
    config_ = std::make_unique<config>(cfg);
    data_ = std::make_unique<data>(path, *config_);
  }

  static void TearDownTestSuite() {
    data_.reset();
    config_.reset();
  }

  static gtfs::FeedMessage trip_feed(
      std::vector<gtfs::TripUpdate> const& updates,
      date::sys_seconds const as_of) {
    auto feed = new_feed(as_of);
    for (auto const& update : updates) {
      auto* const entity = feed.add_entity();
      entity->set_id(update.trip().trip_id());
      *entity->mutable_trip_update() = update;
    }
    return feed;
  }

  static gtfs::FeedMessage position_feed(std::vector<seen> const& reports,
                                         date::sys_seconds const as_of) {
    auto feed = new_feed(as_of);
    for (auto const& r : reports) {
      auto& v = add_position(feed, r.trip_id_ + r.vehicle_ + r.start_time_,
                             r.trip_id_, r.observed_);
      v.mutable_vehicle()->set_id(r.vehicle_);
      v.mutable_position()->set_latitude(r.latitude_);
      if (!r.start_time_.empty()) {
        v.mutable_trip()->set_start_time(r.start_time_);
      }
    }
    return feed;
  }

  // One update cycle: a new real-time timetable, to which the feeds are
  // applied in either order.
  void cycle(date::sys_seconds const as_of,
             std::vector<gtfs::TripUpdate> const& updates,
             std::vector<seen> const& reports,
             bool const positions_first = false) {
    d_.init_rtt(kDay);
    n_replaced_ = 0U;
    auto const apply = [&](std::uint32_t const feed_id,
                           gtfs::FeedMessage message) {
      positions_->apply(src_, feed_id, message, std::nullopt,
                        !native_feeds_.contains(feed_id));
      n_replaced_ += positions_->replace_contradicted_predictions(
          *d_.tt_, feed_id, message, std::nullopt);
      n::rt::gtfsrt_update_msg(*d_.tt_, *d_.rt_->rtt_, src_, "first", message,
                               false, feed_id);
    };
    if (positions_first) {
      apply(kPositionFeed, position_feed(reports, as_of));
    }
    apply(kUpdateFeed, trip_feed(updates, as_of));
    if (!positions_first) {
      apply(kPositionFeed, position_feed(reports, as_of));
    }
    finalize_rtt(*d_.tt_, *d_.rt_->rtt_);
    d_.rt_->vehicle_positions_ =
        positions_->snapshot(*d_.tt_, *d_.rt_->rtt_, *d_.tags_, std::nullopt);
  }

  // The vehicle is reported in one cycle after another. Together, the reports
  // apply to the predictions of the last cycle.
  void observe(gtfs::TripUpdate const& update,
               std::vector<seen> const& reports,
               std::chrono::seconds const age = 10s) {
    positions_.emplace();
    for (auto const& r : reports) {
      cycle(r.observed_, {update}, {r});
    }
    cycle(reports.back().observed_ + age, {update}, {});
  }

  // The vehicle goes on reporting from the same stop every minute.
  void stay(std::vector<gtfs::TripUpdate> const& updates,
            seen report,
            date::sys_seconds const until) {
    for (; report.observed_ <= until; report.observed_ += 1min) {
      cycle(report.observed_, updates, {report});
    }
    cycle(until + 10s, updates, {});
  }

  n::rt::frun run(std::string_view const trip_id) const {
    auto const [r, _] =
        d_.tags_->get_trip(*d_.tt_, d_.rt_->rtt_.get(), trip_id);
    return n::rt::frun{*d_.tt_, d_.rt_->rtt_.get(), r};
  }

  // Arrivals and departures of a run as the planner sees them.
  times_t times(std::string_view const trip_id) const {
    auto const fr = run(trip_id);
    auto const n_stops = static_cast<n::stop_idx_t>(fr.stop_range_.size());
    auto result = times_t{};
    for (auto i = n::stop_idx_t{0U}; i != n_stops; ++i) {
      if (i != 0U) {
        result.push_back(fr[i].time(n::event_type::kArr));
      }
      if (i + 1U != n_stops) {
        result.push_back(fr[i].time(n::event_type::kDep));
      }
    }
    return result;
  }

  api::Itinerary plan(std::string const& query) const {
    auto const result = utl::init_from<ep::routing>(d_).value()(
        "/api/v6/plan?numItineraries=1&" + query);
    EXPECT_FALSE(result.itineraries_.empty());
    return result.itineraries_.empty() ? api::Itinerary{}
                                       : result.itineraries_.front();
  }

  static constexpr auto kUpdateFeed = 0U;
  static constexpr auto kPositionFeed = 1U;
  static std::unique_ptr<config> config_;
  static std::unique_ptr<data> data_;

  data& d_{*data_};
  n::source_idx_t src_{d_.tags_->get_src("first")};
  std::optional<vehicle_position_updates> positions_{std::in_place};
  std::set<std::uint32_t> native_feeds_{};
  std::size_t n_replaced_{0U};  // in the last cycle
};

std::unique_ptr<config> vehicle_position_corrections::config_;
std::unique_ptr<data> vehicle_position_corrections::data_;

}  // namespace

// The prediction is 30 minutes late, but the vehicle reports itself at the
// second and the third stop one minute after its scheduled arrival.
TEST_F(vehicle_position_corrections, replaces_a_stale_prediction) {
  auto const stale = std::vector{late("line", 30min)};
  auto const at_market = seen{"line", kAtB, kDay + 10h + 11min + 30s};
  auto const at_bridge = seen{"line", kAtC, kDay + 10h + 21min + 30s};
  auto const market_to_church = [&] {
    return *plan("fromPlace=first_B&toPlace=first_D&time=2026-12-09T10:22:00Z")
                .startTime_;
  };
  for (auto const positions_first : {false, true}) {
    positions_.emplace();
    cycle(at_market.observed_, stale, {at_market}, positions_first);
    cycle(at_market.observed_ + 25s, stale, {at_market}, positions_first);
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
    // The reports correct the cycle after the one in which the second arrives,
    // whichever feed arrives first.
    cycle(at_bridge.observed_, stale, {at_bridge}, positions_first);
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
    EXPECT_EQ(market_to_church(), at(10h, 40min));
    auto const position = d_.rt_->vehicle_positions_->find(kLine);

    cycle(at_bridge.observed_ + 25s, stale, {at_bridge}, positions_first);
    EXPECT_EQ(times(kLine), kLineSeenAtBridge);
    EXPECT_EQ(n_replaced_, 1U);
    EXPECT_LE(times(kLine)[3], at_bridge.observed_);
    // The vehicle left the second stop long ago, so a journey from there has
    // to take the next trip, which passes the Market stop again at 11:30.
    EXPECT_EQ(market_to_church(), at(11h, 30min));
    ASSERT_TRUE(position);
    EXPECT_EQ(position->nearbyStopName_, "Bridge");
    EXPECT_EQ(d_.rt_->vehicle_positions_->find(kLine), position);
  }
}

TEST_F(vehicle_position_corrections, needs_recent_reports) {
  auto const stale = late("line", 30min);
  auto const at_market = seen{"line", kAtB, kDay + 10h + 11min + 30s};
  auto const at_bridge = seen{"line", kAtC, kDay + 10h + 21min + 30s};
  observe(stale, {at_market, at_bridge}, 181s);
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
  observe(stale, {at_market, at_bridge}, 180s);
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);

  // The first report arrives late.
  for (auto const& [age, expected] :
       {std::pair{181s, shifted(kLineSchedule, 30min)},
        std::pair{180s, kLineSeenAtBridge}}) {
    positions_.emplace();
    cycle(at_market.observed_ + age, {stale}, {at_market});
    cycle(at_bridge.observed_, {stale}, {at_bridge});
    cycle(at_bridge.observed_, {stale}, {});
    EXPECT_EQ(times(kLine), expected);
  }
}

TEST_F(vehicle_position_corrections, needs_reports_that_fit_the_schedule) {
  auto const stale = late("line", 30min);
  auto const at_market = seen{"line", kAtB, kDay + 10h + 11min + 30s};
  // The vehicle loses five minutes on the way, or one second more.
  auto const at_bridge = kDay + 10h + 26min + 30s;
  observe(stale, {at_market, {"line", kAtC, at_bridge}});
  EXPECT_EQ(times(kLine),
            (times_t{at(10h, 6min), at(10h, 16min), at(10h, 16min),
                     at(10h, 26min), at(10h, 26min), at(10h, 36min),
                     at(10h, 36min), at(10h, 46min)}));
  observe(stale, {at_market, {"line", kAtC, at_bridge + 1s}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
}

TEST_F(vehicle_position_corrections, leaves_plausible_predictions) {
  // The prediction matches the position.
  observe(late("line", 10min), {{"line", kAtC, kDay + 10h + 30min + 30s},
                                {"line", kAtD, kDay + 10h + 45min + 30s}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 10min));

  // The prediction is five minutes later than the position, and then six.
  auto const five_late = std::vector<seen>{{"line", kAtC, kDay + 10h + 25min},
                                           {"line", kAtD, kDay + 10h + 40min}};
  observe(late("line", 10min), five_late);
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 10min));
  observe(late("line", 11min), five_late);
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 5min));

  // The vehicle is five minutes early where the prediction is on time.
  auto const five_early = std::vector<seen>{{"line", kAtB, kDay + 10h + 5min},
                                            {"line", kAtC, kDay + 10h + 15min}};
  observe(late("line", 0min), five_early);
  EXPECT_EQ(times(kLine), kLineSchedule);
  // A scheduled wait of five minutes does not add to the difference.
  observe(late("line", 5min), {{"line", kAtB, kDay + 10h + 10min},
                               {"line", kAtC, kDay + 10h + 20min}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 5min));

  // Vehicles wait at the first stop before they depart.
  observe(late("line", 30min), {{"line", kAtA, kDay + 10h + 30s},
                                {"line", kAtA, kDay + 10h + 5min}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));

  // A trip without predictions keeps its schedule.
  positions_.emplace();
  for (auto const& report : five_late) {
    cycle(report.observed_, {}, {report});
  }
  cycle(five_late.back().observed_, {}, {});
  EXPECT_FALSE(run(kLine).is_rt());
  EXPECT_EQ(times(kLine), kLineSchedule);
}

// The vehicle was on time until it was held up after the third stop.
TEST_F(vehicle_position_corrections, leaves_a_late_prediction_after_a_hold) {
  auto const at_market = seen{"line", kAtB, kDay + 10h + 11min + 30s};
  auto const at_bridge = seen{"line", kAtC, kDay + 10h + 21min + 30s};
  auto const held = kDay + 10h + 40min;
  // Whether the prediction was right before, or stale and then right.
  for (auto const& [before, expected] :
       {std::pair{1min, shifted(kLineSchedule, 1min)},
        std::pair{30min, kLineSeenAtBridge}}) {
    observe(late("line", before), {at_market, at_bridge});
    EXPECT_EQ(times(kLine), expected);
    cycle(held - 1min, {late("line", 1min)},
          {{"line", kBetweenCAndD, held - 1min}});
    cycle(held, {late("line", 16min)}, {{"line", kBetweenCAndD, held}});
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 16min));
  }

  // The prediction is wrong at first and comes true. A single report does not
  // tell, but two do.
  auto const right_later = std::vector{late("line", 16min)};
  observe(right_later.front(), {at_market, at_bridge});
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);
  auto const at_church = kDay + 10h + 50min + 10s;
  auto const at_harbour = kDay + 11h + 10s;
  cycle(at_church, right_later, {{"line", kAtD, at_church}});
  cycle(at_church + 25s, right_later, {});
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);
  cycle(at_harbour, right_later, {{"line", kAtE, at_harbour}});
  cycle(at_harbour + 25s, right_later, {});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 16min));
}

// On its way to a late start, a vehicle can pass later stops of the trip.
TEST_F(vehicle_position_corrections, ignores_the_way_to_the_first_stop) {
  auto const right = std::vector{late("line", 15min)};
  positions_.emplace();
  for (auto const& report :
       std::vector<seen>{{"line", kAtD, kDay + 10h + 4min + 50s},
                         {"line", kAtA, kDay + 10h + 14min + 50s},
                         {"line", kAtB, kDay + 10h + 24min + 50s}}) {
    cycle(report.observed_, right, {report});
    cycle(report.observed_ + 25s, right, {});
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 15min));
  }

  // It can also pass several of them in reverse.
  observe(late("street", 10min), {{"street", 53.53F, kDay + 15h + 2min},
                                  {"street", 53.52F, kDay + 15h + 3min + 30s},
                                  {"street", 53.51F, kDay + 15h + 5min}});
  EXPECT_EQ(times(kStreet), shifted(kStreetSchedule, 10min));

  // Before the trip is due to start, reports do not count at all.
  auto const stale = std::vector{late("line", 30min)};
  auto const start = kDay + 10h + 0s;
  observe(stale.front(),
          {{"line", kAtC, start - 1s}, {"line", kAtD, start + 15min}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
  // They do not get in the way of the reports from the start of the trip.
  auto const at_depot = start + 16min + 30s;
  auto const at_market = start + 26min + 30s;
  cycle(at_depot, stale, {{"line", kAtA, at_depot}});
  cycle(at_market, stale, {{"line", kAtB, at_market}});
  cycle(at_market + 25s, stale, {});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 16min));

  observe(stale.front(),
          {{"line", kAtC, start}, {"line", kAtD, start + 15min}});
  auto expected = shifted(kLineSchedule, -20min);
  std::copy(begin(kLineSchedule) + 6, end(kLineSchedule), begin(expected) + 6);
  EXPECT_EQ(times(kLine), expected);
}

// The trip runs up a street and back. The stops on the two sides are not level,
// so a vehicle on its way up can be in reach of a stop on the way back only.
TEST_F(vehicle_position_corrections, tells_the_two_sides_of_a_street_apart) {
  constexpr auto kNearN1Only = 53.50895F;
  auto const before_s1 =
      std::vector<seen>{{"street", kNearN1Only, kDay + 15h + 12min + 1s},
                        {"street", 53.51F, kDay + 15h + 13min},
                        {"street", 53.52F, kDay + 15h + 14min + 17s},
                        {"street", 53.53F, kDay + 15h + 16min + 10s}};
  auto const after_s1 =
      std::vector<seen>{{"street", 53.51F, kDay + 15h + 13min},
                        {"street", 53.5215F, kDay + 15h + 16min + 30s},
                        {"street", 53.53F, kDay + 15h + 18min}};
  for (auto const& reports : {before_s1, after_s1}) {
    for (auto i = 1U; i <= reports.size(); ++i) {
      observe(late("street", 8min), {begin(reports), begin(reports) + i});
      EXPECT_EQ(times(kStreet), shifted(kStreetSchedule, 8min));
    }
  }

  // The stop on the way back does not hide the ones that follow.
  observe(late("street", 30min), {begin(before_s1), begin(before_s1) + 2});
  EXPECT_EQ(times(kStreet), shifted(kStreetSchedule, 30min));
  observe(late("street", 30min), {begin(before_s1), begin(before_s1) + 3});
  EXPECT_EQ(times(kStreet), shifted(kStreetSchedule, 7min));
  observe(late("street", 30min), before_s1);
  EXPECT_EQ(times(kStreet), shifted(kStreetSchedule, 8min));
}

// An early vehicle keeps to its schedule from its departure at the stop where
// it was seen.
TEST_F(vehicle_position_corrections, holds_an_early_vehicle_to_its_schedule) {
  auto const start_of = [&](std::string const& query) {
    return *plan(query + "&time=2026-12-09T10:15:10Z").startTime_;
  };
  auto const from_market = std::string{"fromPlace=first_B&toPlace=first_D"};
  auto const from_bridge = std::string{"fromPlace=first_C&toPlace=first_E"};
  // The prediction is less than five minutes behind the schedule at the third
  // stop, but more than five minutes behind the vehicle.
  auto slightly_late = late("line", 6min);
  auto* const bridge = slightly_late.add_stop_time_update();
  bridge->set_stop_sequence(3U);
  bridge->mutable_arrival()->set_delay(180);
  cycle(kDay + 10h + 15min, {slightly_late}, {});
  EXPECT_EQ(start_of(from_market), at(10h, 16min));
  observe(slightly_late, {{"line", kAtB, kDay + 10h + 5min},
                          {"line", kAtC, kDay + 10h + 15min}});
  // The vehicle has left the second stop, and the next trip passes there at
  // 11:30 for the last time. It waits at the third stop until 10:25.
  EXPECT_EQ(start_of(from_market), at(11h, 30min));
  EXPECT_EQ(start_of(from_bridge), at(10h, 25min));

  observe(late("line", 30min), {{"line", kAtB, kDay + 10h + 5min},
                                {"line", kAtC, kDay + 10h + 15min}});
  auto expected = shifted(kLineSchedule, -5min);
  std::copy(begin(kLineSchedule) + 4, end(kLineSchedule), begin(expected) + 4);
  EXPECT_EQ(times(kLine), expected);

  observe(late("line", 30min), {{"line", kAtD, kDay + 10h + 30min},
                                {"line", kAtE, kDay + 10h + 40min}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, -5min));
}

// The delay of a vehicle that waits at a stop is counted from its scheduled
// departure, and only if it overstays that.
TEST_F(vehicle_position_corrections, does_not_take_a_wait_for_a_delay) {
  auto const stale = late("line", 30min);
  observe(stale, {{"line", kAtB, kDay + 10h + 10min + 30s},
                  {"line", kAtC, kDay + 10h + 24min + 30s}});
  auto expected = shifted(kLineSchedule, 4min);
  std::copy(begin(kLineSchedule) + 4, end(kLineSchedule), begin(expected) + 4);
  EXPECT_EQ(times(kLine), expected);
  EXPECT_EQ(*plan("fromPlace=first_C&toPlace=first_E&time=2026-12-09T10:24:40Z")
                 .startTime_,
            at(10h, 25min));

  observe(stale, {{"line", kAtB, kDay + 10h + 13min},
                  {"line", kAtC, kDay + 10h + 27min + 30s}});
  EXPECT_EQ(times(kLine),
            (times_t{at(10h, 7min), at(10h, 17min), at(10h, 17min),
                     at(10h, 27min), at(10h, 27min), at(10h, 37min),
                     at(10h, 37min), at(10h, 47min)}));

  // The corrected end, 11:02, comes after the predicted one, 10:53.
  auto update = update_for("line");
  for (auto const& [stop_sequence, delay] :
       {std::pair{3U, 28min}, std::pair{4U, 0min}}) {
    auto* const stop = update.add_stop_time_update();
    stop->set_stop_sequence(stop_sequence);
    stop->mutable_arrival()->set_delay(
        static_cast<int>(std::chrono::seconds{delay}.count()));
  }
  observe(update, {{"line", kAtB, kDay + 10h + 28min},
                   {"line", kAtC, kDay + 10h + 42min}});
  auto const corrected_end = kDay + 11h + 2min;
  for (auto const as_of : {corrected_end + 0s, corrected_end + 1s}) {
    cycle(as_of, {update}, {});
    EXPECT_EQ(times(kLine).back(), at(11h, 2min));
  }
  cycle(corrected_end + 2s, {update}, {});
  EXPECT_EQ(times(kLine).back(), at(10h, 53min));

  // The same delay applies to the previous trip of a block.
  observe(late("arriving", 60min),
          {{"leaving", kAtB, kDay + 17h + 21min},
           {"leaving", kAtC, kDay + 17h + 33min + 30s}});
  EXPECT_EQ(times(kArriving), kArrivingSchedule);
  EXPECT_EQ(times(kLeaving), kLeavingSchedule);
  observe(late("arriving", 60min),
          {{"leaving", kAtB, kDay + 17h + 27min},
           {"leaving", kAtC, kDay + 17h + 41min + 30s}});
  EXPECT_EQ(times(kArriving), shifted(kArrivingSchedule, 1min));
  // At the last stop, there is only the arrival.
  observe(late("arriving", 60min),
          {{"leaving", kAtC, kDay + 17h + 33min},
           {"leaving", kAtD, kDay + 17h + 54min + 30s}});
  EXPECT_EQ(times(kArriving), shifted(kArrivingSchedule, 4min));
}

// A vehicle that stays at a stop has not departed, however long that takes.
TEST_F(vehicle_position_corrections, follows_a_vehicle_that_stays_at_a_stop) {
  auto const stale = late("line", 30min);
  auto const at_depot = seen{"line", kAtA, kDay + 10h + 30s};
  auto const at_market = seen{"line", kAtB, kDay + 10h + 10min + 14s};
  auto const last_report = kDay + 10h + 17min + 14s;
  auto const market_to_church = [&](std::string const& time) {
    return *plan("fromPlace=first_B&toPlace=first_D&time=2026-12-09T" + time +
                 "Z")
                .startTime_;
  };
  // On time up to the arrival at the stop, and seven minutes late from there.
  auto held = shifted(kLineSchedule, 7min);
  std::copy_n(begin(kLineSchedule), 2, begin(held));
  auto const hold = [&](gtfs::TripUpdate const& update) {
    observe(update, {at_depot, at_market});
    stay({update}, at_market, last_report);
  };

  hold(stale);
  EXPECT_EQ(times(kLine), held);
  EXPECT_EQ(market_to_church("10:17:20"), at(10h, 17min));
  // The vehicle falls silent. It may have departed.
  for (auto const silence : {181s, 600s}) {
    cycle(last_report + silence, {stale}, {});
    EXPECT_EQ(times(kLine), held);
  }
  EXPECT_EQ(market_to_church("10:28:00"), at(11h, 30min));

  // It leaves and is seen at the next stop.
  hold(stale);
  auto const on_the_way = seen{"line", kBetweenBAndC, last_report + 2min};
  auto const at_bridge = seen{"line", kAtC, kDay + 10h + 27min + 30s};
  cycle(on_the_way.observed_, {stale}, {on_the_way});
  cycle(at_bridge.observed_, {stale}, {at_bridge});
  EXPECT_EQ(times(kLine), held);
  cycle(at_bridge.observed_ + 10s, {stale}, {});
  auto const up_to_bridge = shifted(kLineSchedule, 7min);
  auto expected = shifted(kLineSchedule, 2min);
  std::copy_n(begin(up_to_bridge), 4, begin(expected));
  EXPECT_EQ(times(kLine), expected);

  // A prediction that was too late becomes right.
  auto const right = late("line", 12min);
  observe(right, {at_depot, at_market});
  EXPECT_EQ(market_to_church("10:10:30"), at(10h, 10min));
  stay({right}, at_market, last_report - 1min);
  EXPECT_EQ(market_to_church("10:16:30"), at(10h, 16min));
  stay({right}, at_market, last_report);
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 12min));
  EXPECT_EQ(market_to_church("10:17:20"), at(10h, 22min));

  // A prediction that was right becomes stale during the stay.
  hold(late("line", 0min));
  EXPECT_EQ(times(kLine), kLineSchedule);
  cycle(last_report + 20s, {stale}, {});
  EXPECT_EQ(times(kLine), held);

  // The corrected end, 10:52, comes after the predicted one, 10:45.
  auto update = update_for("line");
  for (auto const& [stop_sequence, delay] :
       {std::pair{2U, 20min}, std::pair{3U, 0min}}) {
    auto* const stop = update.add_stop_time_update();
    stop->set_stop_sequence(stop_sequence);
    stop->mutable_arrival()->set_delay(
        static_cast<int>(std::chrono::seconds{delay}.count()));
  }
  hold(update);
  for (auto const as_of : {kDay + 10h + 52min + 0s, kDay + 10h + 52min + 1s}) {
    cycle(as_of, {update}, {});
    EXPECT_EQ(times(kLine), held);
  }
  cycle(kDay + 10h + 52min + 2s, {update}, {});
  EXPECT_EQ(times(kLine).back(), at(10h, 45min));
}

// Once a vehicle has left a stop, passing it again does not undo that.
TEST_F(vehicle_position_corrections, follows_a_vehicle_that_left_a_stop) {
  auto const stale = late("loop", 30min);
  auto const market_to_church = [&] {
    return *plan("fromPlace=first_B&toPlace=first_D&time=2026-12-09T11:23:20Z")
                .startTime_;
  };
  auto const at_depot = seen{"loop", kAtA, kDay + 11h + 1min};
  auto const at_market = seen{"loop", kAtB, kDay + 11h + 11min + 30s};
  auto const again = seen{"loop", kAtB, kDay + 11h + 23min};
  // It is near another stop or none in between.
  for (auto const latitude : {kBetweenBAndC, kAtD}) {
    observe(stale, {at_depot, at_market});
    auto const away = at_market.observed_ + 2min;
    cycle(away, {stale}, {{"loop", latitude, away}});
    cycle(again.observed_, {stale}, {again});
    cycle(again.observed_ + 10s, {stale}, {});
    EXPECT_EQ(times(kLoop), shifted(kLoopSchedule, 1min));
    EXPECT_EQ(market_to_church(), at(11h, 31min));
  }

  // On a circular trip, it stays at one stop, returns there by mistake and goes
  // on to its last stop, where it first departed.
  auto const circular = late("circle", 40min);
  auto const at_b = seen{"circle", kAtB, kDay + 13h + 10min + 20s};
  observe(circular, {{"circle", kAtA, kDay + 13h + 10s}, at_b});
  stay({circular}, at_b, kDay + 13h + 18min + 20s);
  auto held = shifted(kCircleSchedule, 8min);
  std::copy_n(begin(kCircleSchedule), 2, begin(held));
  EXPECT_EQ(times(kCircle), held);
  for (auto const& [latitude, observed] :
       {std::pair{kBetweenBAndC, kDay + 13h + 20min + 0s},
        std::pair{kAtB, kDay + 13h + 24min + 0s}}) {
    cycle(observed, {circular}, {{"circle", latitude, observed}});
    cycle(observed + 10s, {circular}, {});
    EXPECT_EQ(times(kCircle), held);
  }
  auto const back = seen{"circle", kAtA, kDay + 13h + 40min + 10s};
  cycle(back.observed_, {circular}, {back});
  cycle(back.observed_ + 10s, {circular}, {});
  EXPECT_EQ(times(kCircle), shifted(kCircleSchedule, 10min));
}

// A vehicle that waits at its last stop has arrived, even if the prediction is
// less than five minutes away in the end.
TEST_F(vehicle_position_corrections, ends_the_trip_at_the_last_stop) {
  auto const stale = late("line", 10min);
  auto const at_harbour = seen{"line", kAtE, kDay + 10h + 45min + 20s};
  observe(stale, {{"line", kAtD, kDay + 10h + 35min + 20s}, at_harbour});
  EXPECT_EQ(times(kLine), kLineSchedule);
  stay({stale}, at_harbour, kDay + 10h + 53min + 20s);
  EXPECT_EQ(times(kLine), kLineSchedule);
  EXPECT_EQ(*plan("fromPlace=first_D&toPlace=first_E&time=2026-12-09T10:40:00Z")
                 .startTime_,
            at(12h, 40min));
}

// A vehicle near two stops of its trip can go on to the second one without
// getting far from the first.
TEST_F(vehicle_position_corrections, moves_on_to_a_nearby_stop) {
  constexpr auto kNearS3AndN3 = 53.53075F;
  auto const stale = late("street", 30min);
  auto const up = seen{"street", kNearS3AndN3, kDay + 15h + 8min + 20s};
  auto const down = seen{"street", kNearS3AndN3, kDay + 15h + 16min + 20s};
  observe(stale, {{"street", 53.52F, kDay + 15h + 7min + 10s}, up});
  EXPECT_EQ(times(kStreet), kStreetSchedule);
  cycle(down.observed_, {stale}, {down});
  cycle(down.observed_ + 10s, {stale}, {});
  EXPECT_EQ(times(kStreet), kStreetSchedule);
}

// The correction lasts while the vehicle is between stops, after it stops
// reporting and after it moves to another trip, until the trip is over by both
// the corrected and the replaced prediction.
TEST_F(vehicle_position_corrections, lasts_until_the_trip_is_over) {
  auto const at_market = kDay + 10h + 11min + 30s;
  auto const at_stop = kDay + 10h + 21min + 30s;
  auto const stale = std::vector{late("line", 30min)};
  auto const uncorrected = shifted(kLineSchedule, 30min);
  auto const expect = [&](times_t const& expected,
                          date::sys_seconds const as_of,
                          std::vector<seen> const& reports) {
    cycle(as_of, stale, reports);
    EXPECT_EQ(times(kLine), expected);
  };
  expect(uncorrected, at_market, {{"line", kAtB, at_market}});
  expect(uncorrected, at_stop, {{"line", kAtC, at_stop}});
  expect(kLineSeenAtBridge, at_stop + 25s,
         {{"line", kBetweenCAndD, at_stop + 20s}});
  expect(kLineSeenAtBridge, at_stop + 181s,
         {{"line", kBetweenCAndD, at_stop + 170s}});
  expect(kLineSeenAtBridge, at_stop + 10min,
         {{"line", kBetweenCAndD, at_stop + 9min}});
  expect(kLineSeenAtBridge, at_stop + 14min, {});
  auto const moved_on = kDay + 11h;
  expect(kLineSeenAtBridge, moved_on, {{"loop", kAtA, moved_on}});
  // The corrected trip ended at 10:45, and the prediction ends at 11:15.
  expect(kLineSeenAtBridge, kDay + 11h + 15min, {});
  // The place is dropped at the end of the cycle.
  expect(kLineSeenAtBridge, kDay + 11h + 15min + 1s, {});
  expect(uncorrected, kDay + 11h + 15min + 2s, {});

  // A prediction that grows after the vehicle was seen extends the correction,
  // by at most a day.
  observe(stale.front(), {{"line", kAtB, at_market}, {"line", kAtC, at_stop}});
  auto const expect_grown = [&](std::chrono::minutes const predicted,
                                times_t const& expected,
                                date::sys_seconds const as_of) {
    cycle(as_of, {late("line", predicted)}, {});
    EXPECT_EQ(times(kLine), expected);
  };
  expect_grown(60min, kLineSeenAtBridge, at_stop + 1min);
  expect_grown(60min, kLineSeenAtBridge, kDay + 11h + 45min);
  expect_grown(48h, kLineSeenAtBridge, kDay + 11h + 45min);
  expect_grown(48h, kLineSeenAtBridge, kDay + 34h + 45min);
  expect_grown(48h, kLineSeenAtBridge, kDay + 34h + 45min + 1s);
  expect_grown(48h, shifted(kLineSchedule, 48h), kDay + 34h + 45min + 2s);
}

TEST_F(vehicle_position_corrections, survives_a_cycle_without_the_trip) {
  auto const stale = late("line", 30min);
  observe(stale, {{"line", kAtB, kDay + 10h + 11min + 30s},
                  {"line", kAtC, kDay + 10h + 21min + 30s}});
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);
  // The feed first lacks the times of the trip and then the whole trip.
  cycle(kDay + 10h + 46min, {update_for("line")}, {});
  EXPECT_EQ(times(kLine), kLineSchedule);
  cycle(kDay + 10h + 46min + 30s, {}, {});
  EXPECT_EQ(times(kLine), kLineSchedule);
  cycle(kDay + 10h + 47min, {stale}, {});
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);

  // The vehicle is seen at the last two stops, and the feed lacks the trip from
  // the second of them on.
  positions_.emplace();
  auto const at_church = kDay + 10h + 35min + 10s;
  auto const at_harbour = kDay + 10h + 45min + 10s;
  cycle(at_church, {stale}, {{"line", kAtD, at_church}});
  cycle(at_harbour, {}, {{"line", kAtE, at_harbour}});
  cycle(at_harbour + 25s, {}, {});
  cycle(at_harbour + 50s, {stale}, {});
  EXPECT_EQ(times(kLine), kLineSchedule);
  EXPECT_TRUE(run(kLine).is_rt());
}

TEST_F(vehicle_position_corrections, ends_when_another_vehicle_takes_over) {
  auto const at_market = kDay + 10h + 11min + 30s;
  auto const at_bridge = kDay + 10h + 21min + 30s;
  auto const stale = late("line", 30min);
  for (auto const latitude : {kBetweenCAndD, kAtD}) {
    observe(stale, {{"line", kAtB, at_market}, {"line", kAtC, at_bridge}});
    EXPECT_EQ(times(kLine), kLineSeenAtBridge);
    cycle(at_bridge + 1min, {stale},
          {{"line", latitude, at_bridge + 1min, "replacement"}});
    cycle(at_bridge + 2min, {stale}, {});
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
  }

  // Reports of two vehicles do not add up.
  observe(stale, {{"line", kAtB, at_market, "bus"},
                  {"line", kAtC, at_bridge, "replacement"}});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
}

// The loop serves the Market stop twice.
TEST_F(vehicle_position_corrections, tells_repeated_visits_apart) {
  // A late vehicle at the first visit is near the second one as well.
  observe(late("loop", 15min), {{"loop", kAtA, kDay + 11h + 15min},
                                {"loop", kAtB, kDay + 11h + 25min + 30s}});
  EXPECT_EQ(times(kLoop), shifted(kLoopSchedule, 15min));

  // Corrected at the stop between the visits, or at the first visit, the
  // vehicle is next seen at the second one.
  auto const at_depot = seen{"loop", kAtA, kDay + 11h + 1min + 10s};
  auto const first = seen{"loop", kAtB, kDay + 11h + 11min + 30s};
  auto const middle = seen{"loop", kAtC, kDay + 11h + 21min + 30s};
  auto const second = seen{"loop", kAtB, kDay + 11h + 32min + 10s};
  auto const stale = std::vector{late("loop", 15min)};
  for (auto const& before :
       {std::vector{first, middle}, std::vector{at_depot, first}}) {
    observe(stale.front(), before);
    EXPECT_EQ(times(kLoop), shifted(kLoopSchedule, 1min));
    cycle(second.observed_, stale, {second});
    EXPECT_EQ(times(kLoop), shifted(kLoopSchedule, 1min));
    cycle(second.observed_ + 25s, stale, {});
    EXPECT_EQ(times(kLoop), shifted(kLoopSchedule, 2min));
  }

  // A coupled vehicle that reports the same does not take over, whichever of
  // the two comes first in the feed.
  for (auto const reversed : {false, true}) {
    auto both = std::vector{second, second};
    both[reversed ? 0U : 1U].vehicle_ = "coupled";
    observe(stale.front(), {first, middle});
    cycle(second.observed_, stale, both);
    cycle(second.observed_ + 25s, stale, {});
    EXPECT_EQ(times(kLoop), shifted(kLoopSchedule, 2min));
  }

  // The spur returns to the Market stop after eight minutes, so that both
  // visits fit. The prediction is right for the first one.
  auto const either = std::vector<seen>{{"spur", kAtA, kDay + 16h + 2min},
                                        {"spur", kAtB, kDay + 16h + 16min}};
  observe(late("spur", 9min), either);
  EXPECT_EQ(times(kSpur), shifted(kSpurSchedule, 9min));
  // This one is wrong for both. The vehicle may still be at the first.
  observe(late("spur", 30min), either);
  EXPECT_EQ(times(kSpur), shifted(kSpurSchedule, 6min));
}

// The circle ends where it starts.
TEST_F(vehicle_position_corrections, follows_a_circular_trip_to_its_end) {
  // The vehicle is still waiting to depart when the trip is due to end, and it
  // did not report in between.
  observe(late("circle", 30min), {{"circle", kAtA, kDay + 13h + 10s},
                                  {"circle", kAtA, kDay + 13h + 28min}});
  EXPECT_EQ(times(kCircle), shifted(kCircleSchedule, 30min));

  positions_.emplace();
  auto const stale = std::vector{late("circle", 30min)};
  for (auto const& [latitude, observed, delay] :
       {std::tuple{kAtA, kDay + 13h + 0s, 30min},
        std::tuple{kAtB, kDay + 13h + 11min + 10s, 1min},
        std::tuple{kAtC, kDay + 13h + 22min + 10s, 2min},
        std::tuple{kAtA, kDay + 13h + 33min + 10s, 3min},
        // It stays at its last stop.
        std::tuple{kAtA, kDay + 13h + 34min + 10s, 3min},
        std::tuple{kAtA, kDay + 13h + 45min + 10s, 3min}}) {
    cycle(observed, stale, {{"circle", latitude, observed}});
    cycle(observed + 25s, stale, {});
    EXPECT_EQ(times(kCircle), shifted(kCircleSchedule, delay));
  }
}

// The vehicle IDs and observation times of native feeds can be inferred.
TEST_F(vehicle_position_corrections, leaves_native_feeds_out) {
  auto const at_bridge = seen{"line", kAtC, kDay + 10h + 21min + 30s};
  auto const reports =
      std::vector<seen>{{"line", kAtB, kDay + 10h + 11min + 30s}, at_bridge};
  auto const stale = late("line", 30min);
  // Native positions correct neither native predictions nor those of a GTFS
  // Realtime feed with the same source. Native predictions are never changed.
  for (auto const& native : {std::set{kUpdateFeed, kPositionFeed},
                             std::set{kPositionFeed}, std::set{kUpdateFeed}}) {
    native_feeds_ = native;
    observe(stale, reports);
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
    EXPECT_EQ(n_replaced_, 0U);

    cycle(at_bridge.observed_ + 20s, {stale}, {at_bridge});
    auto const position = d_.rt_->vehicle_positions_->find(kLine);
    ASSERT_TRUE(position);
    EXPECT_EQ(position->nearbyStopName_, "Bridge");
  }
  native_feeds_.clear();
  observe(stale, reports);
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);
}

// Two trips of a block share one transport, and nigiri keeps its events in
// order. A stale delay of the first trip therefore raises the second one.
TEST_F(vehicle_position_corrections, frees_the_next_trip_of_a_block) {
  auto const at_depot = seen{"outbound", kAtA, kDay + 12h + 1min + 30s};
  auto const at_market = seen{"outbound", kAtB, kDay + 12h + 11min + 30s};
  auto const run_block = [&](std::vector<gtfs::TripUpdate> const& updates) {
    positions_.emplace();
    cycle(at_depot.observed_, updates, {at_depot});
    cycle(at_market.observed_, updates, {at_market});
    cycle(at_market.observed_ + 25s, updates, {});
    EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 1min));
  };
  run_block({late("outbound", 60min)});
  EXPECT_NE(run(kOnward).stop_range_.from_, 0U);
  EXPECT_EQ(times(kOnward), kOnwardSchedule);

  // The next trip keeps a prediction of its own at every stop.
  for (auto const delay : {2min, 21min}) {
    run_block({late("outbound", 60min), late("onward", delay)});
    EXPECT_EQ(times(kOnward), shifted(kOnwardSchedule, delay));
    run_block({late("onward", delay), late("outbound", 60min)});
    EXPECT_EQ(times(kOnward), shifted(kOnwardSchedule, delay));
  }

  // The correction of the first trip outlasts the change to the next one.
  for (auto const observed : {kDay + 12h + 35min, kDay + 12h + 36min}) {
    cycle(observed, {late("outbound", 60min)},
          {{"onward", kBetweenCAndD, observed}});
    EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 1min));
    EXPECT_EQ(times(kOnward), kOnwardSchedule);
  }

  // Correcting the second trip leaves the first one alone.
  observe(late("onward", 30min), {{"onward", kAtC, kDay + 12h + 31min + 30s},
                                  {"onward", kAtD, kDay + 12h + 41min + 30s}});
  EXPECT_EQ(times(kOutbound), kOutboundSchedule);
  EXPECT_EQ(times(kOnward), shifted(kOnwardSchedule, 1min));
}

// A vehicle on the second trip of a block has finished the first one.
TEST_F(vehicle_position_corrections, ends_the_previous_trip_of_a_block) {
  auto const stale = std::vector{late("outbound", 60min)};
  auto const at_bridge = kDay + 12h + 32min + 30s;
  auto const at_church = kDay + 12h + 42min + 30s;
  // The prediction may also appear only after the vehicle was seen. It ends at
  // 13:20, after both trips.
  for (auto const& known_before : {stale, {}}) {
    positions_.emplace();
    cycle(at_bridge, known_before, {{"onward", kAtC, at_bridge}});
    cycle(at_church, known_before, {{"onward", kAtD, at_church}});
    // A single sighting on the second trip does not end the first one.
    EXPECT_EQ(times(kOnward), known_before.empty()
                                  ? kOnwardSchedule
                                  : times_t(4U, at(13h, 20min)));
    for (auto const as_of :
         {at_church + 25s, kDay + 12h + 55min + 0s, kDay + 13h + 20min + 0s}) {
      cycle(as_of, stale, {});
      EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 2min));
      EXPECT_EQ(times(kOnward), kOnwardSchedule);
    }
  }

  // Like any other, this correction starts from a recent place only.
  auto const on_second = std::vector<seen>{{"onward", kAtC, at_bridge},
                                           {"onward", kAtD, at_church}};
  observe(stale.front(), on_second, 180s);
  EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 2min));
  observe(stale.front(), on_second, 181s);
  EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 60min));

  // An early vehicle ends the first trip on time, even if it was seen waiting
  // to start that trip.
  observe(stale.front(), {{"outbound", kAtA, kDay + 12h},
                          {"onward", kAtC, kDay + 12h + 30min},
                          {"onward", kAtD, kDay + 12h + 38min + 30s}});
  EXPECT_EQ(times(kOutbound), kOutboundSchedule);
  EXPECT_EQ(times(kOnward), kOnwardSchedule);
  // It then turns out to be on the first trip still.
  auto const back = kDay + 12h + 39min;
  cycle(back, stale, {{"outbound", kBetweenBAndC, back}});
  cycle(back + 25s, stale, {});
  EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 60min));

  // A plausible delay of the first trip stays.
  observe(late("outbound", 12min), {{"onward", kAtC, kDay + 12h + 30min},
                                    {"onward", kAtD, kDay + 12h + 40min}});
  EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 12min));
}

// The second trip of a block cannot start while the vehicle stays at a stop of
// the first one. A stay on the second trip does not delay the first one.
TEST_F(vehicle_position_corrections, follows_a_stay_through_a_block) {
  auto const start_of = [&](std::string const& query) {
    return *plan(query).startTime_;
  };
  auto const at_market = seen{"outbound", kAtB, kDay + 12h + 10min + 20s};
  auto const stale = std::vector{late("outbound", 90min)};
  observe(stale.front(), {{"outbound", kAtA, kDay + 12h + 20s}, at_market});
  EXPECT_EQ(times(kOutbound), kOutboundSchedule);
  EXPECT_EQ(times(kOnward), kOnwardSchedule);
  stay(stale, at_market, kDay + 12h + 38min + 20s);
  EXPECT_EQ(times(kOutbound), (times_t{at(12h, 0min), at(12h, 10min),
                                       at(12h, 38min), at(12h, 48min)}));
  EXPECT_EQ(times(kOnward), (times_t{at(12h, 48min), at(12h, 48min),
                                     at(12h, 48min), at(12h, 50min)}));
  EXPECT_EQ(start_of("fromPlace=first_C&toPlace=first_E"
                     "&time=2026-12-09T12:38:30Z"),
            at(12h, 48min));

  auto const both = std::vector{late("outbound", 60min), late("onward", 60min)};
  auto const at_church = seen{"onward", kAtD, kDay + 12h + 41min + 20s};
  positions_.emplace();
  cycle(kDay + 12h + 31min, both, {{"onward", kAtC, kDay + 12h + 31min}});
  // The prediction for the first trip ends at 13:20.
  stay(both, at_church, kDay + 13h + 18min + 20s);
  EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 1min));
  EXPECT_EQ(times(kOnward), (times_t{at(12h, 31min), at(12h, 41min),
                                     at(13h, 18min), at(13h, 28min)}));
  EXPECT_EQ(start_of("fromPlace=first_D&toPlace=first_E"
                     "&time=2026-12-09T13:18:30Z"),
            at(13h, 18min));

  // The prediction for the first trip appears only during the stay.
  auto const only_second = std::vector{both.back()};
  positions_.emplace();
  cycle(kDay + 12h + 31min, only_second,
        {{"onward", kAtC, kDay + 12h + 31min}});
  stay(only_second, at_church, kDay + 12h + 55min + 20s);
  EXPECT_EQ(times(kOutbound), kOutboundSchedule);
  cycle(kDay + 12h + 55min + 40s, both, {});
  EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 1min));
}

// While another vehicle serves the first trip of a block, the one on the second
// trip says nothing about it.
TEST_F(vehicle_position_corrections, keeps_the_trip_of_another_vehicle) {
  auto const right = std::vector{late("outbound", 30min)};
  auto const at_bridge = kDay + 12h + 30min + 10s;
  auto const at_church = kDay + 12h + 40min + 10s;
  auto const last_report = kDay + 12h + 39min;
  // The vehicle on the first trip is at a stop, or in reach of none.
  for (auto const latitude : {kAtB, kBetweenBAndC}) {
    positions_.emplace();
    cycle(at_bridge, right,
          {{"outbound", latitude, at_bridge, "bus"},
           {"onward", kAtC, at_bridge, "replacement"}});
    cycle(at_church, right,
          {{"outbound", latitude, last_report, "bus"},
           {"onward", kAtD, at_church, "replacement"}});
    cycle(last_report + 180s, right, {});
    EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 30min));
    // It no longer reports.
    cycle(last_report + 181s, right, {});
    EXPECT_EQ(times(kOutbound), kOutboundSchedule);
    // It reports again.
    cycle(last_report + 200s, right,
          {{"outbound", latitude, last_report + 200s, "bus"}});
    cycle(last_report + 225s, right, {});
    EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 30min));
  }
}

// Without vehicle IDs, any two reports can come from different vehicles.
TEST_F(vehicle_position_corrections, needs_vehicle_ids) {
  auto const at_market = kDay + 10h + 11min + 30s;
  auto const at_bridge = kDay + 10h + 21min + 30s;
  auto const stale = late("line", 30min);
  for (auto const& [first, second] :
       {std::pair{"", ""}, std::pair{"bus", ""}, std::pair{"", "bus"}}) {
    observe(stale, {{"line", kAtB, at_market, first},
                    {"line", kAtC, at_bridge, second}});
    EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));
    cycle(at_bridge + 20s, {stale}, {{"line", kAtC, at_bridge, second}});
    EXPECT_TRUE(d_.rt_->vehicle_positions_->find(kLine));
  }

  // The vehicle on the trip can have been replaced.
  observe(stale, {{"line", kAtB, at_market}, {"line", kAtC, at_bridge}});
  EXPECT_EQ(times(kLine), kLineSeenAtBridge);
  cycle(at_bridge + 1min, {stale},
        {{"line", kBetweenCAndD, at_bridge + 1min, ""}});
  cycle(at_bridge + 2min, {stale}, {});
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 30min));

  // The first trip of a block can have a vehicle of its own.
  auto const right = std::vector{late("outbound", 30min)};
  auto const at_stop_c = kDay + 12h + 30min + 10s;
  auto const at_stop_d = kDay + 12h + 40min + 10s;
  auto const last_report = kDay + 12h + 39min;
  for (auto const& on_second : {"", "replacement"}) {
    positions_.emplace();
    cycle(at_stop_c, right, {{"onward", kAtC, at_stop_c, on_second}});
    cycle(at_stop_d, right,
          {{"outbound", kBetweenBAndC, last_report, ""},
           {"onward", kAtD, at_stop_d, on_second}});
    cycle(last_report + 180s, right, {});
    EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 30min));
    // Without a recent report there, an identified vehicle ends that trip.
    cycle(last_report + 181s, right, {});
    EXPECT_EQ(times(kOutbound),
              shifted(kOutboundSchedule,
                      std::string_view{on_second}.empty() ? 30min : 0min));
  }
}

// Both trips of a block have a stale prediction, and the first one really is
// 21 minutes late. The result depends neither on the order of the feeds'
// entities nor on the other trips that are tracked.
TEST_F(vehicle_position_corrections, keeps_a_corrected_block_in_order) {
  for (auto const n_unrelated : {0, 60}) {
    for (auto const reversed : {false, true}) {
      auto updates =
          std::vector{late("outbound", 60min), late("onward", 60min)};
      auto starts = std::vector<std::string>{};
      for (auto i = 0; i != n_unrelated; ++i) {
        starts.push_back(
            fmt::format("{:02}:{:02}:00", 11 + (20 + i) / 60, (20 + i) % 60));
        updates.push_back(late("rural", 60min));
        updates.back().mutable_trip()->set_start_time(starts.back());
      }
      if (reversed) {
        std::ranges::reverse(updates);
      }
      positions_.emplace();
      for (auto const& [bus, rural_latitude] :
           {std::pair{seen{"outbound", kAtA, kDay + 12h + 21min + 10s}, 54.35F},
            std::pair{seen{"outbound", kAtB, kDay + 12h + 31min + 10s}, 54.36F},
            std::pair{seen{"outbound", kAtB, kDay + 12h + 31min + 35s}, 54.36F},
            std::pair{seen{"onward", kAtC, kDay + 12h + 42min + 10s}, 54.36F},
            std::pair{seen{"onward", kAtD, kDay + 12h + 52min + 10s}, 54.36F},
            std::pair{seen{"onward", kAtD, kDay + 12h + 52min + 35s},
                      54.36F}}) {
        auto reports = std::vector<seen>{};
        for (auto const& start : starts) {
          reports.push_back(
              {"rural", rural_latitude, bus.observed_, start, start});
        }
        reports.insert(reversed ? end(reports) : begin(reports), bus);
        cycle(bus.observed_, updates, reports);
      }
      EXPECT_EQ(times(kOutbound), shifted(kOutboundSchedule, 21min));
      EXPECT_EQ(times(kOnward), shifted(kOnwardSchedule, 12min));

      auto const legs =
          plan("fromPlace=first_B&toPlace=first_E&time=2026-12-09T12:20:00Z")
              .legs_;
      ASSERT_FALSE(legs.empty());
      EXPECT_EQ(*legs.front().startTime_, at(12h, 31min));
      EXPECT_EQ(*legs.back().endTime_, at(13h, 2min));
      for (auto i = 0U; i != legs.size(); ++i) {
        EXPECT_LE(*legs[i].startTime_, *legs[i].endTime_);
        if (i != 0U) {
          EXPECT_LE(*legs[i - 1U].endTime_, *legs[i].startTime_);
        }
      }
    }
  }
}

TEST_F(vehicle_position_corrections, keeps_everything_but_the_times) {
  auto update = late("campus", 30min, 5U);
  auto* const skipped = update.add_stop_time_update();
  skipped->set_stop_sequence(15U);
  skipped->set_schedule_relationship(gtfs::TripUpdate_StopTimeUpdate::SKIPPED);
  auto* const reassigned = update.add_stop_time_update();
  reassigned->set_stop_id("P1");
  reassigned->mutable_stop_time_properties()->set_assigned_stop_id("P2");
  reassigned->mutable_arrival()->set_time(unix_seconds(kDay + 15h));
  auto* const unknown = update.add_stop_time_update();
  unknown->set_stop_sequence(25U);
  unknown->set_schedule_relationship(gtfs::TripUpdate_StopTimeUpdate::NO_DATA);

  auto const expect_stops = [&] {
    auto const fr = run(kCampus);
    ASSERT_EQ(fr.stop_range_.size(), 5U);
    EXPECT_TRUE(fr[1U].in_allowed());
    EXPECT_FALSE(fr[2U].in_allowed());
    EXPECT_FALSE(fr[2U].out_allowed());
    EXPECT_TRUE(fr[3U].out_allowed());
    EXPECT_EQ(d_.tt_->locations_.ids_[fr[3U].get_location_idx()].view(), "P2");
  };
  auto const at_depot = seen{"campus", kAtA, kDay + 14h + 1min + 10s};
  auto const at_market = seen{"campus", kAtB, kDay + 14h + 11min + 10s};
  cycle(at_depot.observed_, {update}, {at_depot});
  cycle(at_market.observed_, {update}, {at_market});
  EXPECT_EQ(
      times(kCampus),
      (times_t{at(14h, 30min), at(14h, 40min), at(14h, 40min), at(14h, 50min),
               at(14h, 50min), at(15h, 0min), at(15h, 0min), at(15h, 0min)}));
  expect_stops();
  cycle(at_market.observed_, {update}, {});
  EXPECT_EQ(times(kCampus), shifted(kCampusSchedule, 1min));
  expect_stops();

  // The cancellation of a trip stays.
  update.mutable_trip()->set_schedule_relationship(
      gtfs::TripDescriptor::CANCELED);
  cycle(at_market.observed_, {update}, {});
  EXPECT_TRUE(run(kCampus).is_cancelled());
}

// The prediction where the vehicle is follows from the updates of other stops.
TEST_F(vehicle_position_corrections, reads_predictions_as_nigiri_does) {
  auto const to_church =
      std::vector<seen>{{"line", kAtC, kDay + 10h + 21min + 10s},
                        {"line", kAtD, kDay + 10h + 36min + 10s}};

  // Only one earlier stop is predicted, by its ID and with an absolute time.
  auto update = update_for("line");
  auto* const market = update.add_stop_time_update();
  market->set_stop_id("B");
  market->mutable_departure()->set_time(unix_seconds(kDay + 10h + 55min));
  cycle(kDay + 10h, {update}, {});
  auto expected = shifted(kLineSchedule, 45min);
  expected[0] = kLineSchedule[0];
  expected[1] = kLineSchedule[1];
  EXPECT_EQ(times(kLine), expected);
  observe(update, to_church);
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 1min));

  // A later update for the stop where the vehicle is agrees with the position.
  auto* const church = update.add_stop_time_update();
  church->set_stop_sequence(4U);
  church->mutable_arrival()->set_delay(120);
  market->mutable_departure()->set_time(unix_seconds(kDay + 10h + 20min));
  observe(update, to_church);
  EXPECT_EQ(times(kLine),
            (times_t{at(10h, 0min), at(10h, 10min), at(10h, 20min),
                     at(10h, 30min), at(10h, 35min), at(10h, 37min),
                     at(10h, 37min), at(10h, 47min)}));

  // The stop ID of an update is ambiguous on the loop, so its stop sequence
  // decides: only the stops from the second visit on are predicted late.
  auto loop = update_for("loop");
  auto* const second = loop.add_stop_time_update();
  second->set_stop_id("B");
  second->set_stop_sequence(4U);
  second->mutable_arrival()->set_delay(1800);
  observe(loop, {{"loop", kAtB, kDay + 11h + 11min + 10s},
                 {"loop", kAtC, kDay + 11h + 21min + 10s}});
  auto late_end = kLoopSchedule;
  for (auto i = 5U; i != late_end.size(); ++i) {
    late_end[i] += 30min;
  }
  EXPECT_EQ(times(kLoop), late_end);

  // An update without a start date applies to the trip of the day.
  auto undated = late("line", 30min);
  undated.mutable_trip()->clear_start_date();
  observe(undated, to_church);
  EXPECT_EQ(times(kLine), shifted(kLineSchedule, 1min));
}
