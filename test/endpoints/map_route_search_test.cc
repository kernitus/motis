#include "gmock/gmock-matchers.h"
#include "gtest/gtest.h"

#include <array>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "net/bad_request_exception.h"

#include "utl/init_from.h"
#include "utl/to_vec.h"

#include "motis-api/motis-api.h"
#include "motis/config.h"
#include "motis/data.h"
#include "motis/endpoints/map/route_search.h"
#include "motis/import.h"

using namespace motis;
using namespace testing;

constexpr auto const kGTFS = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
Test,Test Agency,https://example.com,Europe/Berlin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
DA_1,DA Hbf,49.8724891,8.6281994
DA_2,DA Sued,49.8750407,8.6312172
DA_3,DA Ost,49.8742551,8.6321063
HH_1,HH Hbf,53.5528000,10.0067000
HH_2,HH Altona,53.5575000,10.0150000

# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
L9_DA,Test,L9,Línia 9,1
L9_HH,Test,L9,Línia 9,1
L91,Test,L91,Línia 91,3
N9,Test,N9,Bus L9 Nit,3
L9X,Test,L9X,Línia 9 hivern,3

# trips.txt
route_id,service_id,trip_id,trip_headsign
L9_DA,S1,T_L9_DA,Nord
L9_HH,S1,T_L9_HH,Nord
L91,S1,T_L91,Nord
N9,S1,T_N9,Nord
L9X,S_OLD,T_L9X,Nord

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
T_L9_DA,01:00:00,01:00:00,DA_1,1
T_L9_DA,01:10:00,01:10:00,DA_2,2
T_L9_HH,01:00:00,01:00:00,HH_1,1
T_L9_HH,01:10:00,01:10:00,HH_2,2
T_L91,01:00:00,01:00:00,DA_2,1
T_L91,01:10:00,01:10:00,DA_3,2
T_N9,01:00:00,01:00:00,DA_3,1
T_N9,01:10:00,01:10:00,DA_1,2
T_L9X,01:00:00,01:00:00,DA_1,1
T_L9X,01:10:00,01:10:00,DA_3,2

# calendar_dates.txt
service_id,date,exception_type
S1,20190501,1
S_OLD,20190401,1
)";

namespace {

std::vector<std::string> ids(api::routeSearch_response const& res) {
  return utl::to_vec(res.routes_, [](api::RouteMatch const& m) {
    return m.transitRoute_.id_;
  });
}

}  // namespace

TEST(motis, map_route_search) {
  auto ec = std::error_code{};
  std::filesystem::remove_all("test/data", ec);

  auto const c = config{.timetable_ = config::timetable{
                            .first_day_ = "2019-05-01",
                            .num_days_ = 2,
                            .datasets_ = {{"test", {.path_ = kGTFS}}}}};
  import(c, "test/data");
  auto d = data{"test/data", c};

  auto const search = utl::init_from<ep::route_search>(d).value();

  {
    auto const res = search("/api/experimental/map/route-search?text=L9");

    EXPECT_THAT(ids(res), ElementsAre("L9_DA", "L9_HH", "L91", "N9"));
    EXPECT_THAT(ids(res), Not(Contains("L9X")));

    EXPECT_EQ(res.routes_[0].mode_, api::ModeEnum::SUBWAY);
    EXPECT_EQ(res.routes_[3].mode_, api::ModeEnum::BUS);
    EXPECT_THAT(res.routes_[0].agencyName_,
                Optional(std::string{"Test Agency"}));
    EXPECT_FALSE(res.routes_[0].routeIndexes_.empty());
    EXPECT_THAT(res.routes_[0].transitRoute_.shortName_, Eq("L9"));
    EXPECT_THAT(res.routes_[0].transitRoute_.longName_, Eq("Línia 9"));
    EXPECT_THAT(res.routes_[0].routeId_, Eq("test_L9_DA"));
  }

  {
    auto const res = search(
        "/api/experimental/map/route-search?text=L9&place=49.87,8.63"
        "&placeBias=5");

    EXPECT_THAT(ids(res), ElementsAre("L9_DA", "L91", "N9", "L9_HH"));
  }

  {
    auto const unbiased = search("/api/experimental/map/route-search?text=L9");
    auto const zero_bias = search(
        "/api/experimental/map/route-search?text=L9&place=53.55,10.0"
        "&placeBias=0");

    EXPECT_EQ(ids(unbiased), ids(zero_bias));
  }

  {
    auto const res = search("/api/experimental/map/route-search?text=L");

    EXPECT_THAT(ids(res), Contains("L9_DA"));
    EXPECT_THAT(ids(res), Not(Contains("L9X")));
  }

  {
    auto const res =
        search("/api/experimental/map/route-search?text=linia%209");

    EXPECT_THAT(ids(res), Contains("L9_DA"));
  }

  {
    auto const res =
        search("/api/experimental/map/route-search?text=L9&numResults=2");

    EXPECT_EQ(res.routes_.size(), 2U);
  }

  {
    auto const limited =
        config{.limits_ = config::limits{.route_search_max_results_ = 1}};
    auto const capped =
        ep::route_search{limited, *d.tt_, d.shapes_.get(), *d.tags_};

    auto const res =
        capped("/api/experimental/map/route-search?text=L9&numResults=5");

    EXPECT_EQ(res.routes_.size(), 1U);
    EXPECT_THAT(ids(res), ElementsAre("L9_DA"));
  }

  {
    auto const no_shapes =
        ep::route_search{d.config_, *d.tt_, nullptr, *d.tags_};

    auto const res = no_shapes(
        "/api/experimental/map/route-search?text=L9&place=49.87,8.63"
        "&placeBias=5");

    EXPECT_THAT(ids(res), ElementsAre("L9_DA", "L91", "N9", "L9_HH"));
  }

  {
    EXPECT_THROW(search("/api/experimental/map/route-search?text="),
                 net::bad_request_exception);
    for (auto const* text : {"%20", "%20%20", "-", "%20-%20", "%2F"}) {
      EXPECT_THROW(
          search(std::string{"/api/experimental/map/route-search?text="} +
                 text),
          net::bad_request_exception)
          << text;
    }
    EXPECT_THROW(
        search("/api/experimental/map/route-search?text=L9&numResults=0"),
        net::bad_request_exception);
    EXPECT_THROW(
        search("/api/experimental/map/route-search?text=L9&place=nonsense"),
        net::bad_request_exception);
  }
}

namespace {

// Two Luas tram lines, two buses that mention the Luas in their long name and
// twelve more Dublin Bus routes.
std::string dublin_gtfs() {
  auto routes = std::vector<std::array<std::string, 5>>{
      {"GREEN", "LUAS", "Green", "Parnell - Brides Glen", "0"},
      {"RED", "LUAS", "Red", "The Point - Tallaght", "0"},
      {"B44", "DB", "44", "Stephen's Green - Luas Sandyford", "3"},
      {"B65", "DB", "65", "Luas Tallaght - Blessington", "3"}};
  for (auto i = 1; i <= 12; ++i) {
    routes.push_back({"D" + std::to_string(i), "DB", std::to_string(100 + i),
                      "Suburb " + std::to_string(i), "3"});
  }

  auto gtfs = std::string{R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
LUAS,Luas,https://example.ie,Europe/Dublin
DB,Dublin Bus,https://example.ie,Europe/Dublin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,Alpha,53.30,-6.30
B,Bravo,53.31,-6.30

# calendar_dates.txt
service_id,date,exception_type
S1,20190501,1

# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
)"};
  for (auto const& [id, agency, short_name, long_name, type] : routes) {
    gtfs += id + "," + agency + "," + short_name + "," + long_name + "," +
            type + "\n";
  }
  gtfs += "\n# trips.txt\nroute_id,service_id,trip_id\n";
  for (auto const& r : routes) {
    gtfs += r[0] + ",S1,T_" + r[0] + "\n";
  }
  gtfs +=
      "\n# stop_times.txt\n"
      "trip_id,arrival_time,departure_time,stop_id,stop_sequence\n";
  for (auto const& r : routes) {
    gtfs += "T_" + r[0] + ",10:00:00,10:00:00,A,1\n";
    gtfs += "T_" + r[0] + ",10:10:00,10:10:00,B,2\n";
  }
  return gtfs;
}

}  // namespace

TEST(motis, map_route_search_words) {
  auto const dir = std::string{"test/data_route_search_words"};
  auto ec = std::error_code{};
  std::filesystem::remove_all(dir, ec);

  auto const c = config{.timetable_ = config::timetable{
                            .first_day_ = "2019-05-01",
                            .num_days_ = 2,
                            .datasets_ = {{"ie", {.path_ = dublin_gtfs()}}}}};
  import(c, dir);
  auto d = data{dir, c};

  auto const search = utl::init_from<ep::route_search>(d).value();

  // The agency name finds both tram lines, ahead of buses that only mention
  // the Luas in their long name.
  {
    auto const res = search("/api/experimental/map/route-search?text=luas");
    auto const found = ids(res);
    ASSERT_EQ(4U, found.size());
    EXPECT_THAT(std::vector(begin(found), begin(found) + 2),
                UnorderedElementsAre("GREEN", "RED"));
    EXPECT_THAT(std::vector(begin(found) + 2, end(found)),
                UnorderedElementsAre("B44", "B65"));
  }

  // Each word has to match the short, long or agency name.
  {
    auto const res =
        search("/api/experimental/map/route-search?text=luas%20green");
    EXPECT_THAT(ids(res), ElementsAre("GREEN", "B44"));
  }

  // "line" matches no name and is ignored.
  {
    auto const res =
        search("/api/experimental/map/route-search?text=Green%20Line");
    EXPECT_THAT(ids(res), ElementsAre("GREEN", "B44"));
  }

  // A word that matches nothing else is not ignored.
  {
    auto const res =
        search("/api/experimental/map/route-search?text=green%20tram");
    EXPECT_TRUE(res.routes_.empty());
  }

  // Words from the long name, in any order and without the dash.
  {
    auto const res =
        search("/api/experimental/map/route-search?text=tallaght%20point");
    EXPECT_THAT(ids(res), ElementsAre("RED"));
  }

  // An agency with many routes still returns at most numResults.
  {
    auto const res = search(
        "/api/experimental/map/route-search?text=dublin%20bus&numResults=5");
    ASSERT_EQ(5U, res.routes_.size());
    for (auto const& m : res.routes_) {
      EXPECT_THAT(m.agencyName_, Optional(std::string{"Dublin Bus"}));
    }

    auto const default_limit =
        search("/api/experimental/map/route-search?text=dublin%20bus");
    EXPECT_EQ(10U, default_limit.routes_.size());
  }
}
