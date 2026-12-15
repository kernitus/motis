#include "gtest/gtest.h"

#include "nigiri/loader/load.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/luas_network.h"
#include "motis/rt/operator_schedule.h"

namespace {

namespace n = nigiri;
using namespace date::literals;

constexpr auto kGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
10000,Luas,https://www.luas.ie,Europe/Dublin
bus,Bus,https://example.com,Europe/Dublin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
I,Kingswood,53.3021,-6.3656
O,Kingswood,53.3022,-6.3655
P,Other Platform,53.3024,-6.3658
OUP,Ó’Connell Upr,53.3520,-6.2605
S,St. Stephen's Green,53.3390,-6.2604
X,Ambiguous,53.3110,-6.3735
Y,Ambiguous,53.3112,-6.3735
B,Kingswood,53.3023,-6.3656

# routes.txt
route_id,agency_id,route_short_name,route_type
tram_r,10000,Luas Red Line,0
tram_g,10000,Green,0
bus_r,bus,Red,3

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id
tram_r,weekday,red_in,Kingswood,1
tram_r,weekday,red_out,Other Platform,0
tram_g,weekday,green,St Stephen's Green,1
bus_r,weekday,bus,Other Platform,1

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
red_in,11:00:00,11:00:00,X,1
red_in,11:01:00,11:01:00,Y,2
red_in,11:02:00,11:02:00,I,3
red_out,11:20:00,11:20:00,O,1
red_out,11:22:00,11:22:00,P,2
green,12:10:00,12:10:00,OUP,1
green,12:20:00,12:20:00,S,2
bus,11:10:00,11:10:00,B,1
bus,11:12:00,11:12:00,P,2

# calendar_dates.txt
service_id,date,exception_type
weekday,20261217,1
)";

constexpr auto kListing = R"(<stops>
  <line name="RED">
    <stop abrev="KIN" lat="53.3021" long="-6.3656">Kingswood</stop>
    <stop abrev="AMB" lat="53.3110" long="-6.3735">Ambiguous</stop>
    <stop abrev="TOO" lat="53.3520" long="-6.2605">O'Connell Upper</stop>
  </line>
  <line name="Luas Green Line">
    <stop abrev="OUP" lat="53.3520" long="-6.2605">O'Connell Upper</stop>
    <stop abrev="SSG" lat="53.3390" long="-6.2604">St Stephen's Green</stop>
  </line>
</stops>)";

constexpr auto kFirst = date::sys_days{2026_y / 12 / 15};
constexpr auto kSource = n::source_idx_t{0U};

n::timetable load_timetable() {
  return n::loader::load({{"test", kGtfs}}, {},
                         {kFirst, kFirst + date::days{4}});
}

TEST(luas_network, discovers_the_unique_platform_in_each_direction) {
  auto const tt = load_timetable();
  auto schedule = motis::operator_schedule{tt, kSource, "10000"};
  EXPECT_TRUE(schedule.runs(kFirst).empty());
  auto network = motis::luas_network{schedule};
  EXPECT_EQ(5U, network.map_stops(kListing));
  ASSERT_EQ(3U, network.stops().size());
  EXPECT_EQ("KIN", network.stops()[0].code_);
  EXPECT_EQ("OUP", network.stops()[1].code_);
  EXPECT_EQ("RED", network.line("KIN"));
  EXPECT_EQ("GREEN", network.line("OUP"));
  EXPECT_EQ(schedule.find_stop("I"), network.platform("KIN", 1));
  EXPECT_EQ(schedule.find_stop("O"), network.platform("KIN", 0));
  EXPECT_EQ(schedule.find_stop("OUP"), network.platform("OUP", 1));
  EXPECT_EQ(schedule.find_stop("S"), network.platform("SSG", 1));
  EXPECT_EQ("KIN", network.code(*schedule.find_stop("I"), 1));
  EXPECT_FALSE(network.platform("OUP", 0).has_value());
  EXPECT_FALSE(network.platform("AMB", 1).has_value());
  EXPECT_FALSE(network.platform("TOO", 0).has_value());
}

TEST(luas_network, rejects_invalid_listing_and_ambiguous_platform_claims) {
  auto const tt = load_timetable();
  auto const schedule = motis::operator_schedule{tt, kSource, "10000"};
  auto network = motis::luas_network{schedule};
  network.map_stops(kListing);
  EXPECT_THROW(
      network.map_stops(R"(<!DOCTYPE stops [<!ENTITY x "x">]><stops/>)"),
      std::runtime_error);
  EXPECT_THROW(
      network.map_stops(
          R"(<stops><line name="Red"><stop abrev="K&amp;I" lat="53.3021" long="-6.3656">Kingswood</stop></line></stops>)"),
      std::runtime_error);
  EXPECT_THROW(
      network.map_stops(
          R"(<stops><line name="Red"><stop abrev="KIN" lat="NaN" long="-6.3656">Kingswood</stop></line></stops>)"),
      std::runtime_error);
  EXPECT_TRUE(network.platform("KIN", 1).has_value());
  EXPECT_EQ(2U, network.map_stops(
                    R"(<stops><line name="Red">
                       <stop abrev="KIN" lat="53.3021" long="-6.3656">Kingswood</stop>
                       <stop abrev="DUP" lat="53.3021" long="-6.3656">Kingswood</stop>
                       </line></stops>)"));
  EXPECT_TRUE(network.stops().empty());
  EXPECT_TRUE(network.code(*schedule.find_stop("I"), 1).empty());
}

TEST(luas_filter, suppresses_known_tram_routes_when_luas_is_missing) {
  auto gtfs = std::string{kGtfs};
  for (auto pos = gtfs.find("10000"); pos != std::string::npos;
       pos = gtfs.find("10000", pos + 5U)) {
    gtfs.replace(pos, 5U, "other");
  }
  auto const tt =
      n::loader::load({{"test", gtfs}}, {}, {kFirst, kFirst + date::days{4}});
  auto const filter = motis::luas_filter{tt, kSource};
  auto feed = transit_realtime::FeedMessage{};
  feed.mutable_header()->set_gtfs_realtime_version("2.0");
  for (auto const* route : {"10000_RED_g_a", "bus_r", "10000_GREEN_g_a"}) {
    auto* entity = feed.add_entity();
    entity->set_id(route);
    auto* trip = entity->mutable_trip_update()->mutable_trip();
    trip->set_route_id(route);
    trip->set_trip_id("bus");
  }
  EXPECT_EQ(2U, filter.remove(feed).removed_);
  ASSERT_EQ(1, feed.entity_size());
  EXPECT_EQ("bus_r", feed.entity(0).trip_update().trip().route_id());
}

TEST(luas_filter, keeps_non_luas_updates_and_other_entity_payloads) {
  auto const tt = load_timetable();
  auto const filter = motis::luas_filter{tt, kSource};
  auto feed = transit_realtime::FeedMessage{};
  feed.mutable_header()->set_gtfs_realtime_version("2.0");
  auto make_update = [&](std::string_view const id, std::string_view const trip,
                         std::string_view const route) {
    auto* entity = feed.add_entity();
    entity->set_id(id);
    auto* descriptor = entity->mutable_trip_update()->mutable_trip();
    if (!trip.empty()) {
      descriptor->set_trip_id(trip);
    }
    if (!route.empty()) {
      descriptor->set_route_id(route);
    }
    return entity;
  };
  make_update("bus", "bus", "bus_r");
  make_update("known_luas_trip", "red_in", "");
  make_update("luas_route", "", "tram_g");
  make_update("matching_route_and_trip", "red_in", "tram_r");
  auto* mixed = make_update("mixed", "red_out", "bus_r");
  mixed->mutable_alert()->mutable_header_text()->add_translation()->set_text(
      "Retained alert");
  mixed->mutable_vehicle()->mutable_position()->set_latitude(53.3F);
  make_update("no_match", "unknown", "");
  make_update("has_route", "unknown", "unknown_route");
  auto* alert = feed.add_entity();
  alert->set_id("alert");
  alert->mutable_alert();

  auto const counts = filter.remove(feed);
  EXPECT_EQ(4U, counts.removed_);
  EXPECT_EQ(1U, counts.conflicting_route_);
  EXPECT_EQ(1U, counts.unresolved_route_);
  ASSERT_EQ(5, feed.entity_size());
  EXPECT_EQ("bus", feed.entity(0).id());
  EXPECT_EQ("bus", feed.entity(0).trip_update().trip().trip_id());
  EXPECT_EQ("mixed", feed.entity(1).id());
  EXPECT_FALSE(feed.entity(1).has_trip_update());
  EXPECT_EQ("Retained alert",
            feed.entity(1).alert().header_text().translation(0).text());
  EXPECT_FLOAT_EQ(53.3F, feed.entity(1).vehicle().position().latitude());
  EXPECT_EQ("unknown", feed.entity(2).trip_update().trip().trip_id());
  EXPECT_EQ("unknown_route", feed.entity(3).trip_update().trip().route_id());
  EXPECT_TRUE(feed.entity(4).has_alert());
  auto const replay = filter.remove(feed);
  EXPECT_EQ(0U, replay.removed_);
  EXPECT_EQ(0U, replay.conflicting_route_);
  EXPECT_EQ(1U, replay.unresolved_route_);
}

}  // namespace
