#include "gtest/gtest.h"

#include "motis/config.h"

using namespace motis;
using namespace std::string_literals;

TEST(motis, config) {
  auto const c = config{
      .osm_ = {"europe-latest.osm.pbf"},
      .tiles_ = {{.profile_ = "deps/tiles/profile/profile.lua"}},
      .timetable_ = {config::timetable{
          .first_day_ = "2024-10-02",
          .num_days_ = 2U,
          .datasets_ =
              {{"de",
                {.path_ = "delfi.gtfs.zip",
                 .clasz_bikes_allowed_ = {{{"LONGDISTANCE", false},
                                           {"REGIONAL", true}}},
                 .clasz_reservation_not_required_ = {{{"LONGDISTANCE", true},
                                                      {"COACH", false}}},
                 .rt_ =
                     {{{.url_ =
                            R"(https://stc.traines.eu/mirror/german-delfi-gtfs-rt/latest.gtfs-rt.pbf)",
                        .headers_ = {{{"Authorization", "test"}}}}}}}},
               {"nl",
                {.path_ = "nl.gtfs.zip",
                 .rt_ =
                     {{{.url_ = R"(https://gtfs.ovapi.nl/nl/trainUpdates.pb)"},
                       {.url_ =
                            R"(https://gtfs.ovapi.nl/nl/tripUpdates.pb)"}}}}}},
          .assistance_times_ = {"assistance.csv"}}},
      .street_routing_ = true,
      .limits_ = config::limits{},
      .osr_footpath_ = true,
      .geocoding_ = true};

  EXPECT_EQ(fmt::format(R"(
osm: europe-latest.osm.pbf
tiles:
  profile: deps/tiles/profile/profile.lua
  db_size: 274877906944
  flush_threshold: 100000
timetable:
  first_day: 2024-10-02
  num_days: 2
  tb: false
  railviz: true
  with_shapes: true
  adjust_footpaths: true
  merge_dupes_intra_src: false
  merge_dupes_inter_src: false
  link_stop_distance: 100
  update_interval: 60
  http_timeout: 30
  canned_rt: false
  incremental_rt_update: false
  extend_missing_footpaths: false
  max_footpath_length: 15
  default_transfer_time: 2
  max_matching_distance: 25.000000
  preprocess_max_matching_distance: 250.000000
  datasets:
    de:
      path: delfi.gtfs.zip
      extend_calendar: false
      default_bikes_allowed: false
      default_cars_allowed: false
      default_reservation_not_required: true
      clasz_bikes_allowed:
        LONGDISTANCE: false
        REGIONAL: true
      clasz_reservation_not_required:
        COACH: false
        LONGDISTANCE: true
      rt:
        - url: https://stc.traines.eu/mirror/german-delfi-gtfs-rt/latest.gtfs-rt.pbf
          headers:
            Authorization: test
          protocol: gtfsrt
    nl:
      path: nl.gtfs.zip
      extend_calendar: false
      default_bikes_allowed: false
      default_cars_allowed: false
      default_reservation_not_required: true
      clasz_reservation_not_required:
        AIR: false
        COACH: false
        NIGHT: false
        ODM: false
        RIDESHARING: false
      rt:
        - url: https://gtfs.ovapi.nl/nl/trainUpdates.pb
          protocol: gtfsrt
        - url: https://gtfs.ovapi.nl/nl/tripUpdates.pb
          protocol: gtfsrt
  assistance_times: assistance.csv
elevators: false
street_routing: true
limits:
  geocode_max_suggestions: 512
  gtfsrt_expose_max_trip_updates: 100
  levels_max_box_diagonal_meters: 20000
  max_max_matching_distance: 250.000000
  onetoall_max_results: 65535
  onetoall_max_travel_minutes: 90
  onetomany_max_many: 128
  plan_max_leg_alternatives: 10
  plan_max_radius_meters: 200000
  plan_max_results: 256
  plan_max_search_window_minutes: 5760
  reverse_geocode_max_results: 512
  route_search_max_results: 512
  routing_max_timeout_seconds: 90
  stop_max_radius_meters: 10000
  stops_max_results: 8192
  stoptimes_max_results: 1024
  street_routing_max_direct_seconds: 21600
  street_routing_max_prepost_transit_seconds: 3600
osr_footpath: true
geocoding: true
reverse_geocoding: false
)",
                        std::thread::hardware_concurrency()),
            (std::stringstream{} << "\n"
                                 << c << "\n")
                .str());

  EXPECT_EQ(c, config::read(R"(
osm: europe-latest.osm.pbf
tiles:
  profile: deps/tiles/profile/profile.lua
timetable:
  first_day: 2024-10-02
  num_days: 2
  tb: false
  datasets:
    de:
      path: delfi.gtfs.zip
      clasz_bikes_allowed:
        LONGDISTANCE: false
        REGIONAL: true
      clasz_reservation_not_required:
        COACH: false
        LONGDISTANCE: true
      rt:
        - url: https://stc.traines.eu/mirror/german-delfi-gtfs-rt/latest.gtfs-rt.pbf
          headers:
            Authorization: test
    nl:
      path: nl.gtfs.zip
      default_bikes_allowed: false
      default_cars_allowed: false
      default_reservation_not_required: true
      extend_calendar: false
      rt:
        - url: https://gtfs.ovapi.nl/nl/trainUpdates.pb
        - url: https://gtfs.ovapi.nl/nl/tripUpdates.pb
  assistance_times: assistance.csv
elevators: false
street_routing: true
osr_footpath: true
geocoding: true
)"s));

  EXPECT_TRUE(c.use_street_routing());

  // Using street_routing struct
  {
    // Setting height_data_dir
    {
      auto const street_routing_config =
          config{.osm_ = {"europe-latest.osm.pbf"},
                 .street_routing_ =
                     config::street_routing{.elevation_data_dir_ = "srtm/"},
                 .limits_ = config::limits{}};
      EXPECT_EQ(street_routing_config, config::read(R"(
street_routing:
  elevation_data_dir: srtm/
osm: europe-latest.osm.pbf
)"s));
      EXPECT_TRUE(street_routing_config.use_street_routing());
    }

    // Using empty street_routing map
    {
      auto const street_routing_config =
          config{.osm_ = {"europe-latest.osm.pbf"},
                 .street_routing_ = config::street_routing{},
                 .limits_ = config::limits{}};
      EXPECT_EQ(street_routing_config, config::read(R"(
street_routing: {}
osm: europe-latest.osm.pbf
)"s));
      EXPECT_TRUE(street_routing_config.use_street_routing());
    }

    // No street_routing defined
    EXPECT_FALSE(config::read(R"(
osm: europe-latest.osm.pbf
)"s)
                     .use_street_routing());

    // street_routing disabled
    EXPECT_FALSE(config::read(R"(
osm: europe-latest.osm.pbf
street_routing: false
)"s)
                     .use_street_routing());

    // Will throw if street_routing is set but osm is not
    EXPECT_ANY_THROW(config::read(R"(
street_routing: {}
)"s));
  }
}

TEST(motis, config_gbfs_cache_size) {
  EXPECT_ANY_THROW(config::read(R"(
osm: europe-latest.osm.pbf
gbfs:
  cache_size: 0
)"s));
}

TEST(motis, config_rt_update_interval) {
  auto const c = config::read(R"(
timetable:
  update_interval: 20
  datasets:
    ie:
      path: ie.gtfs.zip
      rt:
        - url: https://example.org/gtfsr/vehicles
        - url: https://example.org/gtfsr/trip-updates
          update_interval: 40
        - url: https://example.org/gtfsr/alerts
          update_interval: 20
)"s);
  auto const& rt = *c.timetable_->datasets_.at("ie").rt_;
  ASSERT_EQ(3U, rt.size());
  EXPECT_EQ(std::nullopt, rt[0].update_interval_);
  EXPECT_EQ(std::optional{40U}, rt[1].update_interval_);
  EXPECT_EQ(std::optional{20U}, rt[2].update_interval_);
  EXPECT_EQ(c, config::read((std::stringstream{} << c).str()));
}

TEST(motis, config_rt_update_interval_requires_gtfsrt) {
  EXPECT_NO_THROW(config::read(R"(
timetable:
  datasets:
    ch:
      path: ch.gtfs.zip
      rt:
        - url: https://example.org/siri
          protocol: siri
)"s));
  EXPECT_ANY_THROW(config::read(R"(
timetable:
  datasets:
    ch:
      path: ch.gtfs.zip
      rt:
        - url: https://example.org/siri
          protocol: siri
          update_interval: 120
)"s));
}

TEST(motis, config_rt_update_interval_not_below_global) {
  EXPECT_NO_THROW(config::read(R"(
timetable:
  update_interval: 20
  datasets:
    ie:
      path: ie.gtfs.zip
      rt:
        - url: https://example.org/gtfsr/vehicles
          update_interval: 20
)"s));
  EXPECT_ANY_THROW(config::read(R"(
timetable:
  update_interval: 20
  datasets:
    ie:
      path: ie.gtfs.zip
      rt:
        - url: https://example.org/gtfsr/vehicles
          update_interval: 10
)"s));
}

namespace {

auto native_config() {
  return config::read(R"(
timetable:
  update_interval: 25
  datasets:
    ie:
      path: ie.gtfs.zip
      rt:
        - url: https://rail.example.test/current-trains
          protocol: irishrail
        - url: https://luas.example.test/
          protocol: luas
        - url: https://nta.example.test/TripUpdates
          protocol: nta
          update_interval: 50
        - url: http://proxy.example.test/vehicles?format=protobuf
    be:
      path: be.gtfs.zip
      rt:
        - url: https://stib.example.test/api
          protocol: stib
)"s);
}

TEST(motis, config_native_rt_protocols) {
  using protocol = config::timetable::dataset::rt::protocol;
  auto const c = native_config();
  auto const& ie = *c.timetable_->datasets_.at("ie").rt_;
  ASSERT_EQ(4U, ie.size());
  EXPECT_EQ(protocol::irishrail, ie[0].protocol_);
  EXPECT_EQ(protocol::luas, ie[1].protocol_);
  EXPECT_EQ(protocol::nta, ie[2].protocol_);
  EXPECT_EQ(std::optional{50U}, ie[2].update_interval_);
  EXPECT_EQ(protocol::gtfsrt, ie[3].protocol_);
  EXPECT_EQ(protocol::stib,
            c.timetable_->datasets_.at("be").rt_->front().protocol_);
  EXPECT_EQ(c, config::read((std::stringstream{} << c).str()));
}

TEST(motis, config_native_rt_requires_https_without_url_credentials) {
  auto c = native_config();
  auto& url = c.timetable_->datasets_.at("ie").rt_->front().url_;
  for (auto const* invalid : {
           "http://rail.example.test/",
           "https:/",
           "https://%00.example.test/",
           "https://user:pass@rail.example.test/",
           "https://rail.example.test/?token=sample",
           "https://rail.example.test/#fragment",
       }) {
    url = invalid;
    EXPECT_THROW(c.verify(), std::runtime_error);
  }
}

TEST(motis, config_native_rt_pairs_luas_and_nta_in_the_same_dataset) {
  auto c = native_config();
  auto& ie = *c.timetable_->datasets_.at("ie").rt_;
  auto& be = *c.timetable_->datasets_.at("be").rt_;
  auto const nta = ie.at(2U);
  ie.erase(ie.begin() + 2U);
  EXPECT_THROW(c.verify(), std::runtime_error);
  be.push_back(nta);
  EXPECT_THROW(c.verify(), std::runtime_error);
  be.pop_back();
  ie.push_back(nta);
  EXPECT_NO_THROW(c.verify());
}

TEST(motis, config_native_rt_rejects_repeated_protocols) {
  auto c = native_config();
  auto& rt = *c.timetable_->datasets_.at("ie").rt_;
  rt.push_back(rt.front());
  EXPECT_THROW(c.verify(), std::runtime_error);
}

TEST(motis, config_native_rt_validates_poll_intervals) {
  using protocol = config::timetable::dataset::rt::protocol;
  auto c = native_config();
  for (auto& [tag, dataset] : c.timetable_->datasets_) {
    for (auto& rt : *dataset.rt_) {
      if (rt.protocol_ == protocol::gtfsrt) {
        continue;
      }
      auto const previous = rt.update_interval_;
      rt.update_interval_ = rt.protocol_ == protocol::nta ? 20U : 50U;
      EXPECT_THROW(c.verify(), std::runtime_error) << tag;
      rt.update_interval_ = previous;
    }
  }
  EXPECT_NO_THROW(c.verify());
}

TEST(motis, config_native_rt_requires_clean_timetable_for_trip_updates) {
  auto c = native_config();
  c.timetable_->incremental_rt_update_ = true;
  EXPECT_THROW(c.verify(), std::runtime_error);
  c.timetable_->datasets_.erase("be");
  EXPECT_THROW(c.verify(), std::runtime_error);
  auto& ie = *c.timetable_->datasets_.at("ie").rt_;
  ie.erase(ie.begin() + 1U, ie.begin() + 3U);
  EXPECT_NO_THROW(c.verify());
}

}  // namespace
