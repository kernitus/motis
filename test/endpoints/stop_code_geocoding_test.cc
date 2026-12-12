#include "gtest/gtest.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "utl/init_from.h"
#include "utl/to_vec.h"

#include "motis/config.h"
#include "motis/data.h"
#include "motis/endpoints/adr/geocode.h"
#include "motis/endpoints/stop.h"
#include "motis/endpoints/stop_times.h"
#include "motis/import.h"

using namespace motis;

namespace {

// Abbey Street: the two directions of a tram stop share one code and name.
// Market Square: same name, different codes (9 sorts before 10).
// Central Station: a station and its platform both carry the letters-only
// code XQ.
// Dock Station: only its platform carries a code.
// Dock Road: the same code and name in Ireland and in Belgium.
constexpr auto const kIrishGTFS = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
IE,Irish Operator,https://example.ie,Europe/Dublin

# stops.txt
stop_id,stop_code,stop_name,stop_lat,stop_lon,location_type,parent_station
S1,7591,Main Street,53.3400,-6.2600,0,
T1,4501,Abbey Street,53.3480,-6.2580,0,
T2,4501,Abbey Street,53.3481,-6.2581,0,
M1,10,Market Square,53.3300,-6.2700,0,
M2,9,Market Square,53.3301,-6.2701,0,
Z1,00123,Harbour Road,53.2900,-6.1300,0,
Z2,123,Quay Lane,53.2950,-6.1350,0,
P,XQ,Central Station,53.3500,-6.2500,1,
P1,XQ,Central Station Platform 1,53.3501,-6.2501,0,P
DS,,Dock Station,53.3450,-6.2300,1,
DS1,5001,Dock Station Platform,53.3451,-6.2301,0,DS
QI,6200,Dock Road,53.3460,-6.2200,0,

# calendar_dates.txt
service_id,date,exception_type
S,20200101,1

# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
BUS,IE,1,,3
TRAM,IE,Green,,0

# trips.txt
route_id,service_id,trip_id,trip_headsign
BUS,S,B1,Quay
BUS,S,B2,Market
TRAM,S,L1,Out
TRAM,S,L2,In
TRAM,S,L3,Back
BUS,S,B3,Dock

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
B1,10:00:00,10:00:00,S1,1
B1,10:05:00,10:05:00,Z1,2
B1,10:10:00,10:10:00,Z2,3
B2,11:00:00,11:00:00,M1,1
B2,11:05:00,11:05:00,M2,2
B2,11:10:00,11:10:00,P1,3
L1,12:00:00,12:00:00,T1,1
L1,12:05:00,12:05:00,P1,2
L2,13:00:00,13:00:00,P1,1
L2,13:05:00,13:05:00,T2,2
L3,14:00:00,14:00:00,T2,1
L3,14:05:00,14:05:00,P1,2
B3,15:00:00,15:00:00,DS1,1
B3,15:10:00,15:10:00,QI,2
)";

constexpr auto const kBelgianGTFS = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
BE,Belgian Operator,https://example.be,Europe/Brussels

# stops.txt
stop_id,stop_code,stop_name,stop_lat,stop_lon
G,7591,Gare Centrale,50.8450,4.3570
H,8000,Bourse,50.8480,4.3500
QB,6200,Dock Road,50.8500,4.3400

# calendar_dates.txt
service_id,date,exception_type
S,20200101,1

# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
T,BE,3,,0

# trips.txt
route_id,service_id,trip_id,trip_headsign
T,S,T1,Bourse

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
T1,10:00:00,10:00:00,G,1
T1,10:05:00,10:05:00,H,2
T1,10:10:00,10:10:00,QB,3
)";

std::vector<std::string> ids(api::geocode_response const& res) {
  return utl::to_vec(res, [](api::Match const& m) { return m.id_; });
}

bool contains(std::vector<std::string> const& v, std::string const& x) {
  return std::ranges::find(v, x) != end(v);
}

}  // namespace

TEST(motis, stop_code_geocoding) {
  auto const dir = std::filesystem::path{"test/data_stop_code_geocoding"};
  auto ec = std::error_code{};
  std::filesystem::remove_all(dir, ec);

  auto const c = config{
      .timetable_ =
          config::timetable{.first_day_ = "2020-01-01",
                            .num_days_ = 2,
                            .datasets_ = {{"ie", {.path_ = kIrishGTFS}},
                                          {"be", {.path_ = kBelgianGTFS}}}},
      .geocoding_ = true};
  import(c, dir);
  auto d = data{dir, c};

  auto const geocode = utl::init_from<ep::geocode>(d).value();
  auto const stop_times = utl::init_from<ep::stop_times>(d).value();
  auto const exact_board = [&](std::string const& id) {
    return utl::to_vec(
        stop_times("/api/v6/stoptimes?stopId=" + id +
                   "&exactRadius=true&radius=0&time=2020-01-01T00:00:00Z&n=10")
            .stopTimes_,
        [](api::StopTime const& st) { return st.place_.stopId_.value(); });
  };

  // A unique code: the stop comes first, as a stop of its own.
  {
    auto const res = geocode("/api/v1/geocode?text=8000");
    ASSERT_FALSE(res.empty());
    auto const& m = res.front();
    EXPECT_EQ("be_H", m.id_);
    EXPECT_EQ(api::LocationTypeEnum::STOP, m.type_);
    EXPECT_EQ("Bourse", m.name_);
    EXPECT_EQ(std::optional<std::string>{"8000"}, m.stopCode_);
    EXPECT_EQ((std::optional<std::vector<std::string>>{{"8000"}}),
              m.stopCodes_);
    EXPECT_EQ(std::optional<bool>{true}, m.exactStop_);
    EXPECT_DOUBLE_EQ(50.8480, m.lat_);
    EXPECT_DOUBLE_EQ(4.3500, m.lon_);
    ASSERT_TRUE(m.modes_.has_value());
    EXPECT_TRUE(std::ranges::find(*m.modes_, api::ModeEnum::TRAM) !=
                end(*m.modes_));
    EXPECT_EQ((std::vector<std::vector<double>>{{0.0, 4.0}}), m.tokens_);
    EXPECT_EQ(1, std::ranges::count(ids(res), "be_H"));
  }

  // A code shared by the two directions of a tram stop, with one name: one
  // match for the stop as the name search groups it, without exactStop, so
  // that its board covers both directions.
  {
    auto const res = geocode("/api/v1/geocode?text=4501");
    ASSERT_FALSE(res.empty());
    auto const& m = res.front();
    EXPECT_TRUE(m.id_ == "ie_T1" || m.id_ == "ie_T2") << m.id_;
    EXPECT_EQ("Abbey Street", m.name_);
    EXPECT_FALSE(m.exactStop_.has_value());
    EXPECT_EQ(std::optional<std::string>{"4501"}, m.stopCode_);
    EXPECT_EQ((std::optional<std::vector<std::string>>{{"4501"}}),
              m.stopCodes_);
    EXPECT_EQ((std::vector<std::vector<double>>{{0.0, 4.0}}), m.tokens_);
    EXPECT_EQ(1, std::ranges::count_if(res, [](api::Match const& x) {
                return x.name_ == "Abbey Street";
              }));

    auto const one = geocode("/api/v1/geocode?text=4501&numResults=1");
    EXPECT_EQ((std::vector<std::string>{m.id_}), ids(one));

    auto const board = stop_times("/api/v6/stoptimes?stopId=" + m.id_ +
                                  "&time=2020-01-01T00:00:00Z&n=10");
    auto const board_stops = utl::to_vec(
        board.stopTimes_,
        [](api::StopTime const& st) { return st.place_.stopId_.value(); });
    EXPECT_TRUE(contains(board_stops, "ie_T1"));
    EXPECT_TRUE(contains(board_stops, "ie_T2"));

    // An exact board for one of the stops still shows that stop only.
    EXPECT_EQ((std::vector<std::string>{"ie_T1"}), exact_board("ie_T1"));
  }

  // The same code and name in two datasets: separate stops.
  {
    auto const res = geocode("/api/v1/geocode?text=6200");
    ASSERT_GE(res.size(), 2U);
    EXPECT_EQ("be_QB", res[0].id_);
    EXPECT_EQ("ie_QI", res[1].id_);
    EXPECT_EQ(std::optional<bool>{true}, res[0].exactStop_);
    EXPECT_EQ(std::optional<bool>{true}, res[1].exactStop_);
    EXPECT_EQ("Dock Road", res[0].name_);
    EXPECT_EQ("Dock Road", res[1].name_);
  }

  // A platform with a code under a station without one: its exact board
  // shows the platform.
  {
    auto const res = geocode("/api/v1/geocode?text=5001");
    ASSERT_FALSE(res.empty());
    EXPECT_EQ("ie_DS1", res[0].id_);
    EXPECT_EQ(std::optional<bool>{true}, res[0].exactStop_);
    EXPECT_EQ((std::vector<std::string>{"ie_DS1"}), exact_board(res[0].id_));
  }

  // The same code in two datasets: by name, or by distance from a place.
  {
    auto const res = geocode("/api/v1/geocode?text=7591");
    ASSERT_GE(res.size(), 2U);
    EXPECT_EQ("be_G", res[0].id_);
    EXPECT_EQ("ie_S1", res[1].id_);

    auto const near_dublin =
        geocode("/api/v1/geocode?text=7591&place=53.35,-6.26");
    ASSERT_GE(near_dublin.size(), 2U);
    EXPECT_EQ("ie_S1", near_dublin[0].id_);
    EXPECT_EQ("be_G", near_dublin[1].id_);
  }

  // "stop" followed by the code, in any case, with the code's offset.
  {
    auto const res = geocode("/api/v1/geocode?text=Stop%207591");
    ASSERT_GE(res.size(), 2U);
    EXPECT_EQ("be_G", res[0].id_);
    EXPECT_EQ("ie_S1", res[1].id_);
    EXPECT_EQ((std::vector<std::vector<double>>{{5.0, 4.0}}), res[0].tokens_);
  }

  // An unknown code finds no stop by code and still answers.
  {
    auto const res = geocode("/api/v1/geocode?text=9999");
    EXPECT_TRUE(std::ranges::none_of(res, [](api::Match const& m) {
      return m.stopCode_.has_value() || m.exactStop_.has_value();
    }));
  }

  // Leading zeros: exact matches first, then those differing in zeros only.
  {
    auto const plain = geocode("/api/v1/geocode?text=123");
    ASSERT_GE(plain.size(), 2U);
    EXPECT_EQ("ie_Z2", plain[0].id_);
    EXPECT_EQ("ie_Z1", plain[1].id_);
    EXPECT_EQ(std::optional<std::string>{"00123"}, plain[1].stopCode_);

    auto const padded = geocode("/api/v1/geocode?text=00123");
    ASSERT_GE(padded.size(), 2U);
    EXPECT_EQ("ie_Z1", padded[0].id_);
    EXPECT_EQ("ie_Z2", padded[1].id_);
  }

  // A letters-only code needs the "stop" prefix. The platform is left out
  // because its station carries the same code.
  {
    auto const res = geocode("/api/v1/geocode?text=stop%20xq");
    ASSERT_FALSE(res.empty());
    EXPECT_EQ("ie_P", res[0].id_);
    EXPECT_EQ(std::optional<std::string>{"XQ"}, res[0].stopCode_);
    ASSERT_TRUE(res[0].modes_.has_value());
    EXPECT_FALSE(res[0].modes_->empty());
    EXPECT_FALSE(contains(ids(res), "ie_P1"));
    EXPECT_EQ(std::optional<bool>{true}, res[0].exactStop_);

    // The station's exact board shows its platform.
    auto const board = exact_board(res[0].id_);
    ASSERT_FALSE(board.empty());
    EXPECT_TRUE(std::ranges::all_of(
        board, [](std::string const& id) { return id == "ie_P1"; }));

    auto const bare = geocode("/api/v1/geocode?text=XQ");
    EXPECT_FALSE(contains(ids(bare), "ie_P"));
    EXPECT_FALSE(contains(ids(bare), "ie_P1"));
  }

  // The type filter can exclude stops.
  {
    auto const res = geocode("/api/v1/geocode?text=7591&type=ADDRESS,PLACE");
    EXPECT_FALSE(contains(ids(res), "ie_S1"));
    EXPECT_FALSE(contains(ids(res), "be_G"));

    auto const stops = geocode("/api/v1/geocode?text=7591&type=STOP");
    ASSERT_GE(stops.size(), 2U);
    EXPECT_EQ("be_G", stops[0].id_);
  }

  // The mode filter applies to each stop.
  {
    auto const tram = geocode("/api/v1/geocode?text=7591&mode=TRAM");
    ASSERT_FALSE(tram.empty());
    EXPECT_EQ("be_G", tram[0].id_);
    EXPECT_FALSE(contains(ids(tram), "ie_S1"));

    auto const bus = geocode("/api/v1/geocode?text=7591&mode=BUS");
    ASSERT_FALSE(bus.empty());
    EXPECT_EQ("ie_S1", bus[0].id_);
    EXPECT_FALSE(contains(ids(bus), "be_G"));
  }

  // A name search still merges stops of the same name into one place, with
  // a code only if all of them share it.
  {
    auto const abbey = geocode("/api/v1/geocode?text=Abbey%20Street");
    auto const abbey_ids = ids(abbey);
    EXPECT_NE(contains(abbey_ids, "ie_T1"), contains(abbey_ids, "ie_T2"));
    auto const it = std::ranges::find_if(abbey, [](api::Match const& m) {
      return m.id_ == "ie_T1" || m.id_ == "ie_T2";
    });
    ASSERT_NE(end(abbey), it);
    EXPECT_EQ(std::optional<std::string>{"4501"}, it->stopCode_);
    EXPECT_EQ((std::optional<std::vector<std::string>>{{"4501"}}),
              it->stopCodes_);
    EXPECT_FALSE(it->exactStop_.has_value());

    auto const market = geocode("/api/v1/geocode?text=Market%20Square");
    auto const market_ids = ids(market);
    EXPECT_NE(contains(market_ids, "ie_M1"), contains(market_ids, "ie_M2"));
    auto const m_it = std::ranges::find_if(market, [](api::Match const& m) {
      return m.id_ == "ie_M1" || m.id_ == "ie_M2";
    });
    ASSERT_NE(end(market), m_it);
    EXPECT_FALSE(m_it->stopCode_.has_value());
    EXPECT_EQ((std::optional<std::vector<std::string>>{{"9", "10"}}),
              m_it->stopCodes_);
    EXPECT_FALSE(m_it->exactStop_.has_value());
  }

  // The id of a code match works with the stop endpoint.
  {
    auto const res = geocode("/api/v1/geocode?text=5001");
    ASSERT_FALSE(res.empty());
    auto const stop = utl::init_from<ep::stop>(d).value();
    auto const info = stop("/api/v6/stop?stopId=" + res[0].id_);
    EXPECT_EQ("ie_DS1", info.place_.stopId_);
    EXPECT_EQ(std::optional<std::string>{"5001"}, info.place_.stopCode_);
  }
}
