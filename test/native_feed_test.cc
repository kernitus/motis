#include "gtest/gtest.h"

#include <stdexcept>

#include "boost/asio/co_spawn.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/use_future.hpp"
#include "nigiri/loader/load.h"
#include "nigiri/rt/vdv_aus.h"

#include "motis/rt/native_feed.h"
#include "motis/rt/rt_metrics.h"

namespace motis {
namespace {

namespace rt = transit_realtime;
namespace asio = boost::asio;
using namespace std::chrono_literals;
using namespace date::literals;

constexpr auto kDay = date::sys_days{2026_y / 12 / 15};
constexpr auto kReceived = date::sys_seconds{kDay + 8h};

constexpr auto kGtfs = R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
IR,Irish Rail,https://example.test,Europe/Dublin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,First stop,53.35,-6.25
B,Last stop,53.38,-6.28

# routes.txt
route_id,agency_id,route_short_name,route_type
rail,IR,R,2

# trips.txt
route_id,service_id,trip_id,trip_short_name
rail,active,t0800,E100

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
t0800,08:00:00,08:00:00,A,1
t0800,08:10:00,08:10:00,B,2

# calendar_dates.txt
service_id,date,exception_type
active,20261215,1
)";

constexpr auto kPositions = R"(
<ArrayOfObjTrainPositions xmlns="http://api.irishrail.ie/realtime/">
  <objTrainPositions>
    <TrainCode>E100</TrainCode>
    <TrainDate>15 Dec 2026</TrainDate>
    <TrainStatus>R</TrainStatus>
    <TrainLatitude>53.35</TrainLatitude>
    <TrainLongitude>-6.25</TrainLongitude>
  </objTrainPositions>
</ArrayOfObjTrainPositions>)";

native_feed::clock::time_point poll(native_feed& feed) {
  auto context = asio::io_context{};
  auto result = asio::co_spawn(context, feed.poll(), asio::use_future);
  context.run();
  return result.get();
}

TEST(native_feed, irishrail_expires_after_five_minutes_despite_fetch_failures) {
  auto registry = prometheus::Registry{};
  auto families = rt_metric_families{registry};
  auto metrics = gtfsrt_metrics{"ie", families};
  auto tt =
      nigiri::loader::load({{"ie", kGtfs}}, {}, {kDay, kDay + date::days{2}});
  auto attempt = 0U;
  auto const feed = make_irishrail_feed(
      tt, nigiri::source_idx_t{0U}, {.url_ = "https://example.test/positions"},
      [&](std::string, headers_t const&, std::size_t,
          std::chrono::seconds) -> asio::awaitable<feed_response> {
        switch (++attempt) {
          case 1U: co_return feed_response{200U, kPositions, {}, kReceived};
          case 2U: co_return feed_response{503U, {}, 30s, kReceived + 1min};
          case 3U: throw std::runtime_error{"transport failed"};
          default:
            co_return feed_response{200U, kPositions, {}, kReceived + 6min};
        }
      });

  // The endpoint's metrics wrapper can be destroyed while the registry lives.
  feed->set_fetch_metrics(gtfsrt_metrics{"ie", families});
  EXPECT_EQ(0, feed->current(kReceived).entity_size());
  EXPECT_EQ(0.0, metrics.updates_requested_.Value());

  poll(*feed);
  auto const& fresh = feed->current(kReceived);
  ASSERT_EQ(1, fresh.entity_size());
  EXPECT_EQ("t0800", fresh.entity(0).vehicle().trip().trip_id());
  EXPECT_EQ(1.0, metrics.updates_requested_.Value());
  EXPECT_EQ(1.0, metrics.updates_successful_.Value());
  EXPECT_EQ(0.0, metrics.updates_error_.Value());
  auto const first_success =
      static_cast<double>(kReceived.time_since_epoch().count());
  EXPECT_EQ(first_success, metrics.last_update_timestamp_.Value());

  poll(*feed);
  EXPECT_NO_THROW(poll(*feed));
  EXPECT_EQ(1, feed->current(kReceived + 5min - 1s).entity_size());
  auto const& expired = feed->current(kReceived + 5min);
  EXPECT_TRUE(expired.IsInitialized());
  EXPECT_EQ(rt::FeedHeader::FULL_DATASET, expired.header().incrementality());
  EXPECT_EQ(0, expired.entity_size());
  EXPECT_EQ(3.0, metrics.updates_requested_.Value());
  EXPECT_EQ(1.0, metrics.updates_successful_.Value());
  EXPECT_EQ(2.0, metrics.updates_error_.Value());
  EXPECT_EQ(first_success, metrics.last_update_timestamp_.Value());

  poll(*feed);
  EXPECT_EQ(1, feed->current(kReceived + 6min).entity_size());
  EXPECT_EQ(4.0, metrics.updates_requested_.Value());
  EXPECT_EQ(2.0, metrics.updates_successful_.Value());
  EXPECT_EQ(2.0, metrics.updates_error_.Value());
  EXPECT_EQ(first_success + 360.0, metrics.last_update_timestamp_.Value());
}

TEST(native_feed, accepts_fractional_intervals_and_rejects_invalid_values) {
  EXPECT_EQ(42500ms, parse_native_poll_interval("  +42.5  ", "TEST_INTERVAL"));
  EXPECT_EQ(250ms, parse_native_poll_interval("2.5e-1", "TEST_INTERVAL"));
  for (auto const* invalid :
       {"", " ", "0", "-1", "nan", "inf", "9999999999999", "2ms", "+"}) {
    EXPECT_THROW(parse_native_poll_interval(invalid, "TEST_INTERVAL"),
                 std::invalid_argument);
  }
}

TEST(native_feed, irishrail_uses_configured_interval_and_provider_retry) {
  auto const tt =
      nigiri::loader::load({{"ie", kGtfs}}, {}, {kDay, kDay + date::days{2}});
  auto now = native_feed::clock::time_point{} + 1h;
  auto attempt = 0U;
  auto const feed = make_irishrail_feed(
      tt, nigiri::source_idx_t{0U}, {.url_ = "https://example.test/positions"},
      [&](std::string, headers_t const&, std::size_t,
          std::chrono::seconds) -> asio::awaitable<feed_response> {
        now += 1s;
        switch (++attempt) {
          case 1U: co_return feed_response{200U, kPositions, {}, kReceived};
          case 2U: co_return feed_response{429U, {}, 30s, kReceived + 1min};
          default: throw std::runtime_error{"transport failed"};
        }
      },
      parse_native_poll_interval("12.5", "IRISHRAIL_INTERVAL"),
      [&] { return now; });

  auto const start = now;
  auto const next = poll(*feed);
  EXPECT_EQ(start + 12500ms, next);
  now = next;
  auto const after_refusal = poll(*feed);
  EXPECT_EQ(next + 31s, after_refusal);
  now = after_refusal;
  EXPECT_EQ(after_refusal + 12500ms, poll(*feed));
}

}  // namespace
}  // namespace motis
