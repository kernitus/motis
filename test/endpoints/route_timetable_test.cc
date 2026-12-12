#include "gtest/gtest.h"

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "date/date.h"

#include "utl/init_from.h"
#include "utl/to_vec.h"

#include "net/bad_request_exception.h"
#include "net/not_found_exception.h"

#include "motis/config.h"
#include "motis/data.h"
#include "motis/endpoints/route_timetable.h"
#include "motis/endpoints/trip.h"
#include "motis/import.h"

using namespace motis;

namespace {

// Route 15 runs A-B-C-D (direction 0) and back (direction 1) on 10 March
// only. T0830 is a short working to C, T2350 runs past midnight.
// Route X has no direction_id and is grouped by its first and last stop.
// Route B: P1 and Q1 form a vehicle block, P2 runs alone; none lets people
// alight at the first stop or board at the last.
// Route V branches: most trips start at B and most end at C, but the
// commonest pair of first and last stop is B-D.
constexpr auto const kGTFS = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
DB,Dublin Bus,https://example.ie,Europe/Dublin

# stops.txt
stop_id,stop_code,stop_name,stop_lat,stop_lon
A,100,Alpha,53.300,-6.300
B,200,Bravo,53.310,-6.300
C,300,Charlie,53.320,-6.300
D,400,Delta,53.330,-6.300
X,,Xray,53.400,-6.200
Y,,Yankee,53.410,-6.200

# calendar_dates.txt
service_id,date,exception_type
S,20260310,1

# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type,route_color,route_text_color
R15,DB,15,Alpha - Delta,3,FF0000,FFFFFF
RX,DB,X,Xray - Yankee,3,,
RB,DB,B,Block line,3,,
RV,DB,V,Branch line,3,,

# trips.txt
route_id,service_id,trip_id,trip_headsign,direction_id,block_id
R15,S,T0900,Delta,0,
R15,S,T0800,Delta,0,
R15,S,T0830,Charlie,0,
R15,S,T2350,Delta,0,
R15,S,U0815,Alpha,1,
RX,S,X1,,,
RX,S,X2,,,
RB,S,P1,Charlie,0,blk
RB,S,Q1,Alpha,1,blk
RB,S,P2,Charlie,0,
RV,S,V1,,0,
RV,S,V2,,0,
RV,S,V3,,0,
RV,S,V4,,0,
RV,S,V5,,0,
RV,S,V6,,0,
RV,S,V7,,0,

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence,pickup_type,drop_off_type
T0800,08:00:00,08:00:00,A,1,0,0
T0800,08:10:00,08:12:00,B,2,0,0
T0800,08:20:00,08:20:00,C,3,0,0
T0800,08:30:00,08:30:00,D,4,0,0
T0900,09:00:00,09:00:00,A,1,0,0
T0900,09:10:00,09:12:00,B,2,0,0
T0900,09:20:00,09:20:00,C,3,0,0
T0900,09:30:00,09:30:00,D,4,0,0
T0830,08:30:00,08:30:00,A,1,0,0
T0830,08:40:00,08:40:00,B,2,0,0
T0830,08:50:00,08:50:00,C,3,0,0
T2350,23:50:00,23:50:00,A,1,0,0
T2350,24:00:00,24:00:00,B,2,0,0
T2350,24:10:00,24:10:00,C,3,0,0
T2350,24:20:00,24:20:00,D,4,0,0
U0815,08:15:00,08:15:00,D,1,0,0
U0815,08:25:00,08:25:00,C,2,0,0
U0815,08:35:00,08:35:00,B,3,0,0
U0815,08:45:00,08:45:00,A,4,0,0
X1,10:00:00,10:00:00,X,1,0,0
X1,10:10:00,10:10:00,Y,2,0,0
X2,11:00:00,11:00:00,Y,1,0,0
X2,11:10:00,11:10:00,X,2,0,0
P1,14:00:00,14:00:00,A,1,0,1
P1,14:10:00,14:10:00,B,2,0,0
P1,14:20:00,14:20:00,C,3,1,0
Q1,15:00:00,15:00:00,C,1,0,1
Q1,15:10:00,15:10:00,B,2,0,0
Q1,15:20:00,15:20:00,A,3,1,0
P2,16:00:00,16:00:00,A,1,0,1
P2,16:10:00,16:10:00,B,2,0,0
P2,16:20:00,16:20:00,C,3,1,0
V1,06:00:00,06:00:00,B,1,0,0
V1,06:10:00,06:10:00,C,2,0,0
V1,06:20:00,06:20:00,D,3,0,0
V2,07:00:00,07:00:00,B,1,0,0
V2,07:10:00,07:10:00,C,2,0,0
V2,07:20:00,07:20:00,D,3,0,0
V3,08:00:00,08:00:00,B,1,0,0
V3,08:10:00,08:10:00,C,2,0,0
V3,08:20:00,08:20:00,D,3,0,0
V4,09:00:00,09:00:00,A,1,0,0
V4,09:10:00,09:10:00,B,2,0,0
V4,09:20:00,09:20:00,C,3,0,0
V5,10:00:00,10:00:00,A,1,0,0
V5,10:10:00,10:10:00,B,2,0,0
V5,10:20:00,10:20:00,C,3,0,0
V6,11:00:00,11:00:00,B,1,0,0
V6,11:10:00,11:10:00,C,2,0,0
V7,12:00:00,12:00:00,B,1,0,0
V7,12:10:00,12:10:00,C,2,0,0
)";

template <typename Time>
std::string iso(std::optional<Time> const& t) {
  return t.has_value() ? date::format("%FT%RZ", **t) : "-";
}

std::vector<std::string> trip_ids(api::RouteDirection const& d) {
  return utl::to_vec(d.runs_, [](api::RouteRun const& r) { return r.tripId_; });
}

std::vector<std::string> stop_ids(api::RouteTimetable const& res,
                                  api::RouteRun const& r) {
  return utl::to_vec(
      res.patterns_.at(static_cast<std::size_t>(r.pattern_)).stops_,
      [](api::Place const& p) { return p.stopId_.value(); });
}

std::string url_encode_colon(std::string s) {
  for (auto pos = s.find(':'); pos != std::string::npos; pos = s.find(':')) {
    s.replace(pos, 1U, "%3A");
  }
  return s;
}

}  // namespace

TEST(motis, route_timetable) {
  auto const dir = std::filesystem::path{"test/data_route_timetable"};
  auto ec = std::error_code{};
  std::filesystem::remove_all(dir, ec);

  auto const c = config{.timetable_ = config::timetable{
                            .first_day_ = "2026-03-09",
                            .num_days_ = 4,
                            .datasets_ = {{"test", {.path_ = kGTFS}}}}};
  import(c, dir);
  auto d = data{dir, c};

  auto const timetable = utl::init_from<ep::route_timetable>(d).value();

  auto const res = timetable(
      "/api/experimental/route-timetable?routeId=test_R15"
      "&date=2026-03-10");
  EXPECT_EQ("test_R15", res.routeId_);
  EXPECT_EQ("15", res.shortName_);
  EXPECT_EQ("Alpha - Delta", res.longName_);
  EXPECT_EQ(api::ModeEnum::BUS, res.mode_);
  EXPECT_EQ(std::optional<std::int64_t>{3}, res.routeType_);
  EXPECT_EQ(std::optional<std::string>{"ff0000"}, res.color_);
  EXPECT_EQ(std::optional<std::string>{"Dublin Bus"}, res.agencyName_);
  EXPECT_EQ(std::optional<std::string>{"test_DB"}, res.agencyId_);
  EXPECT_EQ("2026-03-10", res.date_);
  EXPECT_EQ(std::optional<std::string>{"Europe/Dublin"}, res.tz_);

  // Two directions by direction_id, short working included, in departure
  // order.
  ASSERT_EQ(2U, res.directions_.size());
  auto const& out = res.directions_[0];
  auto const& back = res.directions_[1];
  EXPECT_EQ(std::optional<std::int64_t>{0}, out.directionId_);
  EXPECT_EQ(std::optional<std::int64_t>{1}, back.directionId_);
  EXPECT_EQ(std::optional<std::string>{"Delta"}, out.headsign_);
  EXPECT_EQ("Alpha", out.from_);
  EXPECT_EQ("Delta", out.to_);
  EXPECT_EQ("Delta", back.from_);
  EXPECT_EQ("Alpha", back.to_);
  EXPECT_EQ((std::vector<std::string>{
                "20260310_08:00_test_T0800", "20260310_08:30_test_T0830",
                "20260310_09:00_test_T0900", "20260310_23:50_test_T2350"}),
            trip_ids(out));
  EXPECT_EQ((std::vector<std::string>{"20260310_08:15_test_U0815"}),
            trip_ids(back));

  // Runs with the same stops share a pattern.
  auto const& t0800 = out.runs_[0];
  auto const& t0830 = out.runs_[1];
  auto const& t0900 = out.runs_[2];
  EXPECT_EQ(t0800.pattern_, t0900.pattern_);
  EXPECT_NE(t0800.pattern_, t0830.pattern_);
  EXPECT_EQ(3U, res.patterns_.size());
  EXPECT_EQ((std::vector<std::string>{"test_A", "test_B", "test_C", "test_D"}),
            stop_ids(res, t0800));
  EXPECT_EQ((std::vector<std::string>{"test_A", "test_B", "test_C"}),
            stop_ids(res, t0830));
  EXPECT_EQ(std::optional<std::string>{"Charlie"}, t0830.headsign_);
  auto const& first_stop =
      res.patterns_[static_cast<std::size_t>(t0800.pattern_)].stops_[0];
  EXPECT_EQ(std::optional<std::string>{"100"}, first_stop.stopCode_);
  EXPECT_EQ("Alpha", first_stop.name_);

  // Times: no arrival at the first stop, no departure at the last, and an
  // arrival in between only where the vehicle waits.
  ASSERT_EQ(4U, t0800.stopTimes_.size());
  EXPECT_EQ("-", iso(t0800.stopTimes_[0].arrival_));
  EXPECT_EQ("2026-03-10T08:00Z", iso(t0800.stopTimes_[0].departure_));
  EXPECT_EQ("2026-03-10T08:10Z", iso(t0800.stopTimes_[1].arrival_));
  EXPECT_EQ("2026-03-10T08:12Z", iso(t0800.stopTimes_[1].departure_));
  EXPECT_EQ("-", iso(t0800.stopTimes_[2].arrival_));
  EXPECT_EQ("2026-03-10T08:20Z", iso(t0800.stopTimes_[2].departure_));
  EXPECT_EQ("2026-03-10T08:30Z", iso(t0800.stopTimes_[3].arrival_));
  EXPECT_EQ("-", iso(t0800.stopTimes_[3].departure_));

  // A run past midnight belongs to the day it starts, with full timestamps.
  auto const& t2350 = out.runs_[3];
  ASSERT_EQ(4U, t2350.stopTimes_.size());
  EXPECT_EQ("2026-03-10T23:50Z", iso(t2350.stopTimes_[0].departure_));
  EXPECT_EQ("2026-03-11T00:00Z", iso(t2350.stopTimes_[1].departure_));
  EXPECT_EQ("2026-03-11T00:20Z", iso(t2350.stopTimes_[3].arrival_));

  // The trip ID works with the trip endpoint.
  {
    auto const trip_ep = utl::init_from<ep::trip>(d).value();
    auto const itinerary =
        trip_ep("?tripId=" + url_encode_colon(t2350.tripId_));
    ASSERT_EQ(1U, itinerary.legs_.size());
    EXPECT_EQ(t2350.tripId_, itinerary.legs_[0].tripId_);
    EXPECT_EQ("Alpha", itinerary.legs_[0].from_.name_);
    EXPECT_EQ("Delta", itinerary.legs_[0].to_.name_);
  }

  // No service: the same directions, without runs.
  {
    auto const none = timetable(
        "/api/experimental/route-timetable?routeId=test_R15&date=2026-03-11");
    EXPECT_EQ("2026-03-11", none.date_);
    ASSERT_EQ(2U, none.directions_.size());
    EXPECT_TRUE(none.directions_[0].runs_.empty());
    EXPECT_TRUE(none.directions_[1].runs_.empty());
    EXPECT_TRUE(none.patterns_.empty());
  }

  // Without direction_id: one direction per pair of first and last stop.
  {
    auto const x = timetable(
        "/api/experimental/route-timetable?routeId=test_RX&date=2026-03-10");
    ASSERT_EQ(2U, x.directions_.size());
    EXPECT_FALSE(x.directions_[0].directionId_.has_value());
    EXPECT_EQ("Xray", x.directions_[0].from_);
    EXPECT_EQ("Yankee", x.directions_[0].to_);
    EXPECT_EQ((std::vector<std::string>{"20260310_10:00_test_X1"}),
              trip_ids(x.directions_[0]));
    EXPECT_EQ("Yankee", x.directions_[1].from_);
    EXPECT_EQ((std::vector<std::string>{"20260310_11:00_test_X2"}),
              trip_ids(x.directions_[1]));
  }

  // The commonest first and the commonest last stop, counted separately.
  {
    auto const v = timetable(
        "/api/experimental/route-timetable?routeId=test_RV&date=2026-03-10");
    ASSERT_EQ(1U, v.directions_.size());
    EXPECT_EQ("Bravo", v.directions_[0].from_);
    EXPECT_EQ("Charlie", v.directions_[0].to_);
    EXPECT_EQ(7U, v.directions_[0].runs_.size());
  }

  // In a block, the first and last stop of each run keep that run's own
  // pickup and drop-off rules, so runs with the same stops share a pattern.
  {
    auto const b = timetable(
        "/api/experimental/route-timetable?routeId=test_RB&date=2026-03-10");
    ASSERT_EQ(2U, b.directions_.size());
    auto const& there = b.directions_[0];
    EXPECT_EQ((std::vector<std::string>{"20260310_14:00_test_P1",
                                        "20260310_16:00_test_P2"}),
              trip_ids(there));
    ASSERT_EQ(2U, there.runs_.size());
    EXPECT_EQ(there.runs_[0].pattern_, there.runs_[1].pattern_);
    EXPECT_EQ(2U, b.patterns_.size());

    using enum api::PickupDropoffTypeEnum;
    auto const flags = [&](api::RouteRun const& r) {
      return utl::to_vec(
          b.patterns_.at(static_cast<std::size_t>(r.pattern_)).stops_,
          [](api::Place const& p) {
            return std::pair{p.pickupType_.value(), p.dropoffType_.value()};
          });
    };
    auto const expected = std::vector<
        std::pair<api::PickupDropoffTypeEnum, api::PickupDropoffTypeEnum>>{
        {NORMAL, NOT_ALLOWED}, {NORMAL, NORMAL}, {NOT_ALLOWED, NORMAL}};
    EXPECT_EQ(expected, flags(there.runs_[0]));
    ASSERT_EQ(1U, b.directions_[1].runs_.size());
    EXPECT_EQ(expected, flags(b.directions_[1].runs_[0]));
  }

  // Unknown routes and malformed dates.
  for (auto const* id : {"test_NOPE", "other_R15", "R15", ""}) {
    EXPECT_THROW(timetable(std::string{"/api/experimental/route-timetable?"
                                       "routeId="} +
                           id + "&date=2026-03-10"),
                 net::not_found_exception)
        << id;
  }
  for (auto const* date : {"2026-3-10", "2026-02-30", "10.03.2026",
                           "2026-03-10T00:00", "tomorrow", ""}) {
    EXPECT_THROW(timetable(std::string{"/api/experimental/route-timetable?"
                                       "routeId=test_R15&date="} +
                           date),
                 net::bad_request_exception)
        << date;
  }
}
