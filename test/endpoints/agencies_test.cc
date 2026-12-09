#include "gtest/gtest.h"

#include <algorithm>

#include "boost/url/url.hpp"

#include "utl/init_from.h"

#include "net/bad_request_exception.h"

#include "motis/data.h"
#include "motis/endpoints/agencies.h"
#include "motis/endpoints/refresh_itinerary.h"
#include "motis/endpoints/routing.h"
#include "motis/import.h"

using namespace motis;

namespace {

constexpr auto const kOperatorTimetable = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
"local,city",City Bus,https://city.example,Etc/UTC
coach,Express Coach,https://coach.example,Etc/UTC
rail,Rail,https://rail.example,Etc/UTC

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,Airport,53.42,-6.25
B,Interchange,53.35,-6.27
C,City Centre,53.29,-6.26

# routes.txt
route_id,agency_id,route_short_name,route_long_name,route_type
city,"local,city",41,,3
fast,coach,X1,,3
express,coach,X2,,3
train,rail,RT,,2

# trips.txt
route_id,service_id,trip_id,trip_headsign
city,day,bus,Interchange
city,day,later-bus,Interchange
fast,day,fast,Interchange
express,day,express,City Centre
train,day,train,City Centre
train,day,later-train,City Centre

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
bus,10:06:00,10:06:00,A,1
bus,10:19:00,10:19:00,B,2
later-bus,11:06:00,11:06:00,A,1
later-bus,11:19:00,11:19:00,B,2
fast,10:06:00,10:06:00,A,1
fast,10:14:00,10:14:00,B,2
express,10:07:00,10:07:00,A,1
express,10:25:00,10:25:00,C,2
train,10:25:00,10:25:00,B,1
train,10:40:00,10:40:00,C,2
later-train,11:25:00,11:25:00,B,1
later-train,11:40:00,11:40:00,C,2

# calendar_dates.txt
service_id,date,exception_type
day,20241215,1
)";

std::vector<std::string> operators(api::Itinerary const& itin) {
  auto selected = std::vector<std::string>{};
  for (auto const& leg : itin.legs_) {
    if (leg.tripId_.has_value()) {
      selected.emplace_back(leg.scopedAgencyId_.value_or(""));
    }
  }
  return selected;
}

bool has_coach_alternative(api::Itinerary const& itin) {
  return std::ranges::any_of(itin.legs_, [](api::Leg const& leg) {
    return leg.alternatives_.has_value() &&
           std::ranges::any_of(*leg.alternatives_, [](auto const& legs) {
             return std::ranges::any_of(legs, [](api::Leg const& alt) {
               return alt.scopedAgencyId_ == "test_coach";
             });
           });
  });
}

}  // namespace

TEST(motis, plan_with_selected_operators) {
  auto ec = std::error_code{};
  std::filesystem::remove_all("test/data_operator_selection", ec);

  auto const c =
      config{.timetable_ =
                 config::timetable{
                     .first_day_ = "2024-12-15",
                     .num_days_ = 1,
                     .datasets_ = {{"test", {.path_ = kOperatorTimetable}}}},
             .street_routing_ = false};
  import(c, "test/data_operator_selection");
  auto d = data{"test/data_operator_selection", c};

  auto const agencies = utl::init_from<ep::agencies>(d).value();
  auto const catalogue = agencies("/api/v6/agencies");
  ASSERT_EQ(catalogue.size(), 3U);
  EXPECT_EQ(catalogue.front().name_, "City Bus");
  EXPECT_EQ(catalogue.front().id_, "test_local%2Ccity");
  EXPECT_EQ(catalogue[1].id_, "test_coach");
  EXPECT_EQ(catalogue[2].id_, "test_rail");

  auto const plan = utl::init_from<ep::routing>(d).value();
  auto const post = utl::init_from<ep::routing_post>(d).value();
  auto url = boost::urls::url{
      "/api/v6/plan?fromPlace=test_A&toPlace=test_C&time=2024-12-15T10:00:00Z"
      "&searchWindow=3600&numItineraries=1&maxItineraries=1&numLegAlternatives="
      "3"};
  auto const unrestricted = plan(url);
  ASSERT_FALSE(unrestricted.itineraries_.empty());
  EXPECT_EQ(operators(unrestricted.itineraries_.front()),
            (std::vector<std::string>{"test_coach"}));

  url.params().set("allowedAgencies", catalogue.front().id_);
  EXPECT_TRUE(plan(url).itineraries_.empty());

  auto const selection = catalogue.front().id_ + ",test_rail";
  auto const expected =
      std::vector<std::string>{catalogue.front().id_, "test_rail"};
  url.params().set("allowedAgencies", selection);
  auto const filtered = plan(url);
  ASSERT_EQ(filtered.itineraries_.size(), 1U);
  EXPECT_EQ(operators(filtered.itineraries_.front()), expected);
  EXPECT_EQ(filtered.itineraries_.front().legs_.front().agencyId_,
            "local,city");
  EXPECT_FALSE(has_coach_alternative(filtered.itineraries_.front()));

  auto const posted = post(url, api::PlanPostBody{});
  ASSERT_EQ(posted.itineraries_.size(), 1U);
  EXPECT_EQ(operators(posted.itineraries_.front()), expected);

  ASSERT_FALSE(filtered.nextPageCursor_.empty());
  url.params().set("pageCursor", filtered.nextPageCursor_);
  auto const next_page = plan(url);
  ASSERT_EQ(next_page.itineraries_.size(), 1U);
  EXPECT_EQ(operators(next_page.itineraries_.front()), expected);
  EXPECT_GT(next_page.itineraries_.front().startTime_,
            filtered.itineraries_.front().startTime_);

  auto const refresh = utl::init_from<ep::refresh_itinerary>(d).value();
  auto refresh_url = boost::urls::url{
      "/api/v6/refresh-itinerary?numLegAlternatives=3&detailedLegs=false"};
  refresh_url.params().set("itineraryId", filtered.itineraries_.front().id_);
  EXPECT_TRUE(has_coach_alternative(refresh(refresh_url)));
  refresh_url.params().set("allowedAgencies", selection);
  auto const refreshed = refresh(refresh_url);
  EXPECT_EQ(operators(refreshed), expected);
  EXPECT_FALSE(has_coach_alternative(refreshed));

  url.params().set("allowedAgencies", selection + ",unknown_rail");
  EXPECT_THROW(plan(url), net::bad_request_exception);
  url.params().set("allowedAgencies", "");
  EXPECT_THROW(plan(url), net::bad_request_exception);
}
