#include "gtest/gtest.h"

#include <deque>
#include <stdexcept>
#include <vector>

#include "boost/asio/co_spawn.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/use_future.hpp"
#include "fmt/format.h"

#include "motis/rt/stib_feed.h"

namespace motis {
namespace {

using namespace std::chrono_literals;
using namespace date::literals;

constexpr auto kStart = native_feed::clock::time_point{} + 1h;
constexpr auto kWall = date::sys_days{2026_y / 12 / 15} + 8h;

struct stib_test_api {
  struct exchange {
    std::string body_;
    unsigned status_{200U};
    std::chrono::seconds elapsed_{};
    std::optional<std::chrono::seconds> retry_after_{};
  };

  stib_poll_result run(stib_endpoint const endpoint,
                       std::optional<native_interval> const interval = {}) {
    auto context = boost::asio::io_context{};
    auto const base =
        std::string{"https://stib.example.test/datasets/stibmivb/"};
    auto const permissions = headers_t{{"bmc-partner-key", "example-key"}};
    auto const fetch = stib_fetch{
        [this](std::string url, headers_t const& headers,
               std::size_t body_limit,
               std::chrono::seconds) -> boost::asio::awaitable<feed_response> {
          urls_.push_back(std::move(url));
          limits_.push_back(body_limit);
          EXPECT_EQ("example-key", headers.at("bmc-partner-key"));
          if (replies_.empty()) {
            throw std::runtime_error{"unexpected request"};
          }
          auto reply = std::move(replies_.front());
          replies_.pop_front();
          now_ += reply.elapsed_;
          auto const elapsed =
              std::chrono::duration_cast<std::chrono::seconds>(now_ - kStart);
          co_return feed_response{reply.status_, std::move(reply.body_),
                                  reply.retry_after_, kWall + elapsed};
        }};
    auto const clock = native_clock{[&]() { return now_; }};
    auto completed = boost::asio::co_spawn(
        context,
        poll_stib_endpoint(endpoint, base, permissions, fetch, clock, interval),
        boost::asio::use_future);
    context.run();
    return completed.get();
  }

  std::deque<exchange> replies_{};
  native_feed::clock::time_point now_{kStart};
  std::vector<std::string> urls_{};
  std::vector<std::size_t> limits_{};
};

TEST(stib_feed, pages_by_received_rows_and_keeps_later_duplicate_records) {
  auto api =
      stib_test_api{.replies_ = {{.body_ = R"({"totalCount":4,"results":[
        {"pointid":"9","lineid":"10","revision":1},
        {"pointid":"9","lineid":"11","revision":1}]})",
                                  .elapsed_ = 2s},
                                 {.body_ = R"({"total_count":4,"results":[
        {"pointid":"9","lineid":"10","revision":2},
        {"pointid":"6","lineid":"10","revision":1}]})",
                                  .elapsed_ = 3s}}};
  auto const result = api.run(stib_endpoint::waiting);
  EXPECT_EQ(2U, result.requests_);
  constexpr auto limit = std::size_t{32U * 1024U * 1024U};
  EXPECT_EQ((std::vector{limit, limit}), api.limits_);
  EXPECT_EQ(kStart + 80s, result.next_);
  EXPECT_EQ((std::vector<std::string>{
                "https://stib.example.test/datasets/stibmivb/rt/WaitingTimes",
                "https://stib.example.test/datasets/stibmivb/rt/"
                "WaitingTimes?limit=1000&offset=2"}),
            api.urls_);
  ASSERT_TRUE(result.snapshot_.has_value());
  EXPECT_EQ(kWall + 2s, result.snapshot_->fetched_at_);
  EXPECT_EQ(0U, result.snapshot_->shortfall_);
  auto const& records = result.snapshot_->records_;
  ASSERT_EQ(3U, records.size());
  EXPECT_EQ(2, records[0].as_object().at("revision").as_int64());
  EXPECT_EQ("11", records[1].as_object().at("lineid").as_string());
  EXPECT_EQ("6", records[2].as_object().at("pointid").as_string());
}

TEST(stib_feed, a_failed_page_does_not_replace_the_snapshot) {
  auto api = stib_test_api{
      .replies_ = {
          {.body_ = R"({"total_count":2,"results":[{"lineid":"19"}]})"},
          {.body_ = "",
           .status_ = 403U,
           .elapsed_ = 5s,
           .retry_after_ = 120s}}};
  auto const result = api.run(stib_endpoint::vehicles);
  EXPECT_FALSE(result.snapshot_.has_value());
  EXPECT_EQ(403U, result.refused_status_);
  EXPECT_EQ(kStart + 125s, result.next_);
  EXPECT_EQ(2U, result.requests_);
}

TEST(stib_feed, invalid_data_is_distinct_from_an_empty_snapshot) {
  for (auto const* invalid : {
           "{",
           R"({"results": {}})",
           R"({"results": [1]})",
           R"({"results": [{"id":[]} ]})",
       }) {
    auto api = stib_test_api{.replies_ = {{.body_ = invalid}}};
    auto const result = api.run(stib_endpoint::notices);
    EXPECT_FALSE(result.snapshot_.has_value());
    EXPECT_EQ(kStart + 600s, result.next_);
  }
  auto api = stib_test_api{.replies_ = {{.body_ = R"({"results": []})"}}};
  auto const result = api.run(stib_endpoint::notices);
  ASSERT_TRUE(result.snapshot_.has_value());
  EXPECT_TRUE(result.snapshot_->records_.empty());
}

TEST(stib_feed, an_empty_page_reports_the_remaining_shortfall) {
  auto api = stib_test_api{
      .replies_ = {
          {.body_ = R"({"totalCount":3,"results":[{"id":"notice-1"}]})"},
          {.body_ = R"({"total_count":3,"results":[]})"}}};
  auto const result = api.run(stib_endpoint::notices);
  ASSERT_TRUE(result.snapshot_.has_value());
  EXPECT_EQ(1U, result.snapshot_->records_.size());
  EXPECT_EQ(2U, result.snapshot_->shortfall_);
  EXPECT_EQ(kStart + 1200s, result.next_);
}

TEST(stib_feed, caps_requests_even_if_reported_total_is_unreachable) {
  auto api = stib_test_api{};
  for (auto i = 0U; i < 12U; ++i) {
    api.replies_.push_back(
        {.body_ = fmt::format(
             R"({{"total_count":50000,"results":[{{"lineid":"{}"}}]}})", i)});
  }
  auto const result = api.run(stib_endpoint::vehicles);
  ASSERT_TRUE(result.snapshot_.has_value());
  EXPECT_EQ(10U, result.requests_);
  EXPECT_EQ(10U, result.snapshot_->records_.size());
  EXPECT_EQ(49990U, result.snapshot_->shortfall_);
  EXPECT_EQ(kStart + 400s, result.next_);
  EXPECT_EQ(2U, api.replies_.size());
}

TEST(stib_feed, next_poll_accounts_for_requests_even_if_retry_after_is_short) {
  auto api = stib_test_api{
      .replies_ = {
          {.body_ = R"({"total_count":2,"results":[{"id":"one"}]})"},
          {.body_ = "", .status_ = 429U, .elapsed_ = 5s, .retry_after_ = 1s}}};
  auto const result = api.run(stib_endpoint::notices);
  EXPECT_FALSE(result.snapshot_.has_value());
  EXPECT_EQ(kStart + 1200s, result.next_);
}

TEST(stib_feed, accounts_for_each_page_using_the_configured_interval) {
  auto api = stib_test_api{
      .replies_ = {
          {.body_ = R"({"total_count":2,"results":[{"lineid":"19"}]})"},
          {.body_ = "", .status_ = 429U, .elapsed_ = 2s, .retry_after_ = 1s}}};
  auto const result =
      api.run(stib_endpoint::vehicles,
              parse_native_poll_interval("22.75", "STIB_VEHICLES_INTERVAL"));
  EXPECT_FALSE(result.snapshot_.has_value());
  EXPECT_EQ(2U, result.requests_);
  EXPECT_EQ(kStart + 45500ms, result.next_);
}

}  // namespace
}  // namespace motis
