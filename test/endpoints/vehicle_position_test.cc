#include "gtest/gtest.h"

#include "boost/json.hpp"
#include "boost/url/url.hpp"

#include "utl/init_from.h"

#include "nigiri/rt/gtfsrt_update.h"
#include "nigiri/rt/rt_timetable.h"

#include "motis/data.h"
#include "motis/endpoints/refresh_itinerary.h"
#include "motis/endpoints/routing.h"
#include "motis/endpoints/stop_times.h"
#include "motis/endpoints/trip.h"
#include "motis/import.h"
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
