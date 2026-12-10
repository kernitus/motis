#include "gtest/gtest.h"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "date/date.h"

#include "motis/rt/feed_poll.h"

using namespace motis;
using namespace std::chrono_literals;

namespace {

auto const t0 = feed_poll::time_point{} + 1h;

// Runs update cycles that each start `late` after the scheduled time and
// returns, per cycle, whether the feed was fetched. Fetches succeed and store
// the cycle number as body; other cycles must find the last fetched body.
std::vector<bool> run_cycles(feed_poll& poll,
                             std::chrono::seconds const cycle,
                             std::chrono::milliseconds const late,
                             unsigned const n) {
  auto fetched = std::vector<bool>{};
  auto last_body = std::string{};
  for (auto i = 0U; i != n; ++i) {
    auto const now = t0 + i * (cycle + late);
    if (poll.due(now)) {
      last_body = std::to_string(i);
      poll.succeeded(now, last_body);
      fetched.push_back(true);
    } else {
      auto const* body = poll.kept_body(now);
      EXPECT_NE(nullptr, body);
      if (body != nullptr) {
        EXPECT_EQ(last_body, *body);
      }
      fetched.push_back(false);
    }
  }
  return fetched;
}

std::vector<bool> every(unsigned const k, unsigned const n) {
  auto v = std::vector<bool>{};
  for (auto i = 0U; i != n; ++i) {
    v.push_back(i % k == 0U);
  }
  return v;
}

}  // namespace

TEST(feed_poll, due_on_first_cycle) {
  auto with_body = feed_poll{40s, true};
  auto without_body = feed_poll{20s, false};
  EXPECT_TRUE(with_body.due(t0));
  EXPECT_TRUE(without_body.due(t0));
  EXPECT_EQ(nullptr, with_body.kept_body(t0));
}

TEST(feed_poll, interval_equal_to_cycle_is_due_every_late_cycle) {
  auto poll = feed_poll{20s, true};
  EXPECT_EQ(every(1U, 50U), run_cycles(poll, 20s, 3ms, 50U));
}

TEST(feed_poll, interval_equal_to_cycle_is_due_every_punctual_cycle) {
  auto poll = feed_poll{20s, true};
  EXPECT_EQ(every(1U, 10U), run_cycles(poll, 20s, 0ms, 10U));
}

TEST(feed_poll, double_interval_is_due_every_second_cycle) {
  auto poll = feed_poll{40s, true};
  EXPECT_EQ(every(2U, 50U), run_cycles(poll, 20s, 5ms, 50U));
}

TEST(feed_poll, long_interval_is_due_every_fifteenth_cycle) {
  auto poll = feed_poll{300s, true};
  EXPECT_EQ(every(15U, 46U), run_cycles(poll, 20s, 2ms, 46U));
}

TEST(feed_poll, without_own_interval_is_due_every_cycle_and_keeps_no_body) {
  auto poll = feed_poll{20s, false};
  poll.succeeded(t0, "a");
  EXPECT_EQ(nullptr, poll.kept_body(t0 + 1s));
  EXPECT_TRUE(poll.due(t0 + 20s));
  poll.succeeded(t0 + 20s + 3ms, "b");
  EXPECT_TRUE(poll.due(t0 + 40s + 5ms));
}

TEST(feed_poll, fetches_are_never_closer_than_the_interval) {
  // 60 s is not a multiple of the 25 s cycle, and cycles may overrun.
  auto poll = feed_poll{60s, true};
  auto fetches = std::vector<feed_poll::time_point>{};
  for (auto now = t0; now < t0 + 20min; now += 25s) {
    if (poll.due(now)) {
      poll.succeeded(now, "a");
      fetches.push_back(now);
    }
  }
  ASSERT_GT(fetches.size(), 2U);
  for (auto i = 1U; i != fetches.size(); ++i) {
    EXPECT_GE(fetches[i] - fetches[i - 1U], 60s);
  }
}

TEST(feed_poll, body_is_reused_until_next_fetch) {
  auto poll = feed_poll{40s, true};
  poll.succeeded(t0, "a");
  EXPECT_FALSE(poll.due(t0 + 20s));
  ASSERT_NE(nullptr, poll.kept_body(t0 + 20s));
  EXPECT_EQ("a", *poll.kept_body(t0 + 20s));

  ASSERT_TRUE(poll.due(t0 + 40s));
  poll.succeeded(t0 + 40s, "b");
  ASSERT_NE(nullptr, poll.kept_body(t0 + 60s));
  EXPECT_EQ("b", *poll.kept_body(t0 + 60s));
}

TEST(feed_poll, failure_keeps_body_and_waits_own_interval) {
  auto poll = feed_poll{40s, true};
  poll.succeeded(t0, "a");
  ASSERT_TRUE(poll.due(t0 + 40s));
  poll.failed(t0 + 40s, std::nullopt);
  ASSERT_NE(nullptr, poll.kept_body(t0 + 40s));
  EXPECT_EQ("a", *poll.kept_body(t0 + 40s));
  EXPECT_FALSE(poll.due(t0 + 60s));
  ASSERT_TRUE(poll.due(t0 + 80s));

  // The schedule continues from the successful retry.
  poll.succeeded(t0 + 80s, "b");
  EXPECT_FALSE(poll.due(t0 + 100s));
  EXPECT_TRUE(poll.due(t0 + 120s));
  EXPECT_EQ("b", *poll.kept_body(t0 + 100s));
}

TEST(feed_poll, failure_of_long_interval_retries_before_body_is_dropped) {
  auto poll = feed_poll{900s, true};
  poll.succeeded(t0, "a");
  poll.failed(t0 + 900s, std::nullopt);
  EXPECT_FALSE(poll.due(t0 + 1199s));
  ASSERT_TRUE(poll.due(t0 + 1200s));
  ASSERT_NE(nullptr, poll.kept_body(t0 + 1200s));
  EXPECT_EQ("a", *poll.kept_body(t0 + 1200s));
}

TEST(feed_poll, failure_without_own_interval_retries_next_cycle) {
  auto poll = feed_poll{20s, false};
  poll.failed(t0, std::nullopt);
  EXPECT_EQ(nullptr, poll.kept_body(t0));
  EXPECT_TRUE(poll.due(t0 + 20s));
}

TEST(feed_poll, retry_after_defers_fetch_and_keeps_body) {
  auto poll = feed_poll{40s, true};
  poll.succeeded(t0, "a");
  poll.failed(t0 + 40s, 54s);
  EXPECT_FALSE(poll.due(t0 + 60s));
  EXPECT_FALSE(poll.due(t0 + 80s));
  EXPECT_TRUE(poll.due(t0 + 100s));
  ASSERT_NE(nullptr, poll.kept_body(t0 + 80s));
  EXPECT_EQ("a", *poll.kept_body(t0 + 80s));
}

TEST(feed_poll, missing_retry_after_waits_own_interval) {
  auto poll = feed_poll{40s, true};
  poll.failed(t0, std::nullopt);
  EXPECT_FALSE(poll.due(t0 + 39s));
  EXPECT_TRUE(poll.due(t0 + 40s));

  auto without_body = feed_poll{20s, false};
  without_body.failed(t0, std::nullopt);
  EXPECT_FALSE(without_body.due(t0 + 19s));
  EXPECT_TRUE(without_body.due(t0 + 20s));
}

TEST(feed_poll, body_is_dropped_five_minutes_after_first_failure) {
  auto poll = feed_poll{40s, true};
  poll.succeeded(t0, "a");

  // Repeated failures do not extend the reuse period.
  auto const first_429 = t0 + 40s;
  for (auto t = first_429; t <= first_429 + 280s; t += 60s) {
    ASSERT_TRUE(poll.due(t));
    poll.failed(t, 54s);
  }
  EXPECT_NE(nullptr, poll.kept_body(first_429 + 300s));
  EXPECT_EQ(nullptr, poll.kept_body(first_429 + 320s));
  EXPECT_EQ(nullptr, poll.kept_body(first_429 + 340s));
}

TEST(feed_poll, success_ends_the_reuse_period) {
  auto poll = feed_poll{40s, true};
  poll.succeeded(t0, "a");
  poll.failed(t0 + 40s, 600s);
  EXPECT_EQ(nullptr, poll.kept_body(t0 + 400s));

  ASSERT_TRUE(poll.due(t0 + 640s));
  poll.succeeded(t0 + 640s, "b");
  EXPECT_FALSE(poll.due(t0 + 660s));
  EXPECT_TRUE(poll.due(t0 + 680s));

  // A later failure starts a new five-minute reuse period.
  poll.failed(t0 + 680s, 54s);
  ASSERT_NE(nullptr, poll.kept_body(t0 + 980s));
  EXPECT_EQ("b", *poll.kept_body(t0 + 980s));
  EXPECT_EQ(nullptr, poll.kept_body(t0 + 1000s));
}

TEST(feed_poll, retry_after_is_clamped_to_one_hour) {
  auto poll = feed_poll{40s, true};
  poll.failed(t0, 7200s);
  EXPECT_FALSE(poll.due(t0 + 3599s));
  EXPECT_TRUE(poll.due(t0 + 3600s));

  auto saturated = feed_poll{40s, true};
  saturated.failed(t0, std::chrono::seconds::max());
  EXPECT_FALSE(saturated.due(t0 + 3599s));
  EXPECT_TRUE(saturated.due(t0 + 3600s));
}

TEST(retry_after, delta_seconds) {
  auto const now = date::sys_seconds{};
  EXPECT_EQ(std::optional{54s}, parse_retry_after("54", now));
  EXPECT_EQ(std::optional{0s}, parse_retry_after("0", now));
}

TEST(retry_after, invalid_values) {
  auto const now = date::sys_seconds{};
  EXPECT_EQ(std::nullopt, parse_retry_after("", now));
  EXPECT_EQ(std::nullopt, parse_retry_after("soon", now));
  EXPECT_EQ(std::nullopt, parse_retry_after("12abc", now));
  EXPECT_EQ(std::nullopt, parse_retry_after("-5", now));
  EXPECT_EQ(std::nullopt, parse_retry_after("1.5", now));
}

TEST(retry_after, huge_value_saturates) {
  auto const wait =
      parse_retry_after("99999999999999999999999", date::sys_seconds{});
  ASSERT_TRUE(wait.has_value());
  EXPECT_GE(*wait, feed_poll::kMaxRetryAfter);
}

TEST(retry_after, http_date) {
  auto const now = date::sys_days{date::October / 21 / 2015} + 7h + 27min;
  EXPECT_EQ(std::optional{60s},
            parse_retry_after("Wed, 21 Oct 2015 07:28:00 GMT", now));
  EXPECT_EQ(std::optional{0s},
            parse_retry_after("Wed, 21 Oct 2015 07:00:00 GMT", now));
  // Obsolete asctime format is not supported.
  EXPECT_EQ(std::nullopt, parse_retry_after("Wed Oct 21 07:28:00 2015", now));
}

namespace {

auto const ts0 = date::sys_days{date::December / 10 / 2026} + 12h;

}  // namespace

TEST(feed_stats, counts_each_outcome) {
  auto stats = feed_stats{};
  stats.succeeded(t0, ts0);
  stats.failed(t0 + 20s, false);
  stats.failed(t0 + 40s, true);
  stats.succeeded(t0 + 60s, ts0);
  EXPECT_EQ(
      std::optional<std::string>{
          "4 fetches, 2 ok, 2 failed (1 refused), 1 new"},
      stats.summary(t0 + 1h));
}

TEST(feed_stats, new_versions_and_gaps) {
  auto stats = feed_stats{};
  // Versions published at +0, +20, +50 and +60 s, each fetched twice.
  auto now = t0;
  for (auto const published : {0s, 20s, 50s, 60s}) {
    for (auto i = 0; i != 2; ++i) {
      stats.succeeded(now, ts0 + published);
      now += 15s;
    }
  }
  EXPECT_EQ(std::optional<std::string>{"8 fetches, 8 ok, 0 failed (0 refused), "
                                       "4 new, republished every 10 to 30 s "
                                       "(mean 20)"},
            stats.summary(t0 + 1h));
}

TEST(feed_stats, step_back_is_new_but_no_gap) {
  auto stats = feed_stats{};
  stats.succeeded(t0, ts0 + 30s);
  stats.succeeded(t0 + 20s, ts0);
  stats.succeeded(t0 + 40s, ts0 + 30s);
  EXPECT_EQ(std::optional<std::string>{"3 fetches, 3 ok, 0 failed (0 refused), "
                                       "3 new, republished every 30 to 30 s "
                                       "(mean 30)"},
            stats.summary(t0 + 1h));
}

TEST(feed_stats, missing_timestamp_counts_every_fetch_as_new) {
  auto stats = feed_stats{};
  stats.succeeded(t0, date::sys_seconds{});
  stats.succeeded(t0 + 20s, date::sys_seconds{});
  stats.succeeded(t0 + 40s, date::sys_seconds{});
  EXPECT_EQ(
      std::optional<std::string>{
          "3 fetches, 3 ok, 0 failed (0 refused), 3 new"},
      stats.summary(t0 + 1h));
}

TEST(feed_stats, no_gap_spans_a_missing_timestamp) {
  auto stats = feed_stats{};
  stats.succeeded(t0, ts0);
  stats.succeeded(t0 + 20s, date::sys_seconds{});
  stats.succeeded(t0 + 40s, ts0 + 40s);
  stats.succeeded(t0 + 60s, ts0 + 70s);
  EXPECT_EQ(std::optional<std::string>{"4 fetches, 4 ok, 0 failed (0 refused), "
                                       "4 new, republished every 30 to 30 s "
                                       "(mean 30)"},
            stats.summary(t0 + 1h));
}

TEST(feed_stats, no_gap_spans_a_failed_fetch) {
  auto stats = feed_stats{};
  stats.succeeded(t0, ts0);
  stats.succeeded(t0 + 20s, ts0 + 20s);
  stats.failed(t0 + 40s, true);
  stats.succeeded(t0 + 340s, ts0 + 340s);
  stats.succeeded(t0 + 360s, ts0 + 365s);
  EXPECT_EQ(std::optional<std::string>{"5 fetches, 4 ok, 1 failed (1 refused), "
                                       "4 new, republished every 20 to 25 s "
                                       "(mean 23)"},
            stats.summary(t0 + 1h));
}

TEST(feed_stats, one_summary_per_hour_then_reset) {
  auto stats = feed_stats{};
  EXPECT_EQ(std::nullopt, stats.summary(t0));
  stats.succeeded(t0, ts0);
  stats.succeeded(t0 + 30min, ts0 + 30s);
  EXPECT_EQ(std::nullopt, stats.summary(t0 + 1h - 1ms));
  EXPECT_EQ(std::optional<std::string>{"2 fetches, 2 ok, 0 failed (0 refused), "
                                       "2 new, republished every 30 to 30 s "
                                       "(mean 30)"},
            stats.summary(t0 + 1h + 5s));
  EXPECT_EQ(std::nullopt, stats.summary(t0 + 1h + 5s));

  // The new period starts at the summary. An unchanged feed is not new, and
  // no gap spans two periods.
  stats.succeeded(t0 + 1h + 10s, ts0 + 30s);
  stats.succeeded(t0 + 1h + 30s, ts0 + 90s);
  EXPECT_EQ(std::nullopt, stats.summary(t0 + 2h + 4s));
  EXPECT_EQ(
      std::optional<std::string>{
          "2 fetches, 2 ok, 0 failed (0 refused), 1 new"},
      stats.summary(t0 + 2h + 5s));
  EXPECT_EQ(
      std::optional<std::string>{
          "0 fetches, 0 ok, 0 failed (0 refused), 0 new"},
      stats.summary(t0 + 3h + 5s));
}

TEST(feed_stats, period_starts_at_first_fetch) {
  auto stats = feed_stats{};
  stats.failed(t0, true);
  EXPECT_EQ(std::nullopt, stats.summary(t0 + 59min));
  EXPECT_EQ(
      std::optional<std::string>{
          "1 fetches, 0 ok, 1 failed (1 refused), 0 new"},
      stats.summary(t0 + 1h));
}

TEST(feed_log_name, drops_credentials_from_url) {
  EXPECT_EQ("ie https://api.example.org/gtfsr/v2/TripUpdates",
            feed_log_name("ie",
                          "https://api.example.org/gtfsr/v2/"
                          "TripUpdates?format=pb&key=secret#frag"));
  EXPECT_EQ("ie https://example.org:8443/rt",
            feed_log_name("ie", "https://user:secret@example.org:8443/rt"));
  EXPECT_EQ("de http://example.org/rt.pb",
            feed_log_name("de", "http://example.org/rt.pb"));
  EXPECT_EQ("de (invalid URL)", feed_log_name("de", "not a url?key=secret"));
}
