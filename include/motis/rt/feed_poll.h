#pragma once

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "date/date.h"

namespace motis {

// Decides in which update cycles a GTFS-RT feed is fetched and which body is
// applied when it is not. It has no clock of its own: callers pass the time of
// the current update cycle.
struct feed_poll {
  using time_point = std::chrono::steady_clock::time_point;

  // Upper bound for a wait requested by the provider through Retry-After.
  static constexpr auto kMaxRetryAfter = std::chrono::seconds{3600};

  // How long a kept body is applied after the first unsuccessful fetch since
  // the last successful one.
  static constexpr auto kMaxStaleReuse = std::chrono::seconds{300};

  // interval: the feed's own update interval, or the update cycle if it has
  // none. keep_body: the feed has its own interval, so it is fetched only when
  // due and its last body is applied again in the cycles in between.
  feed_poll(std::chrono::seconds const interval, bool const keep_body)
      : interval_{interval}, keep_body_{keep_body} {}

  bool due(time_point const now) const {
    return !next_due_.has_value() || now >= *next_due_;
  }

  // Body to apply in a cycle without a successful fetch, or nullptr.
  std::string const* kept_body(time_point const now) {
    if (failing_since_.has_value() && now - *failing_since_ > kMaxStaleReuse) {
      body_.reset();
    }
    return body_.has_value() ? &*body_ : nullptr;
  }

  void succeeded(time_point const now, std::string body) {
    // Counting from this fetch keeps two fetches at least one interval apart,
    // which matters when the interval reflects a provider's request limit.
    next_due_ = now + interval_;
    if (keep_body_) {
      body_ = std::move(body);
    }
    failing_since_.reset();
  }

  // Any unsuccessful fetch: wait for Retry-After if the provider sent one,
  // otherwise for the interval, but no longer than a kept body stays in use.
  void failed(time_point const now,
              std::optional<std::chrono::seconds> const retry_after) {
    next_due_ =
        now +
        std::min(retry_after.value_or(std::min(interval_, kMaxStaleReuse)),
                 kMaxRetryAfter);
    if (!failing_since_.has_value()) {
      failing_since_ = now;
    }
  }

private:
  std::chrono::seconds interval_;
  bool keep_body_;
  std::optional<time_point> next_due_{};
  std::optional<time_point> failing_since_{};
  std::optional<std::string> body_{};
};

// Counts the fetches of a GTFS-RT feed and the feed versions they brought, and
// summarises them in one line per period. Like feed_poll, it has no clock of
// its own: callers pass the time of the current update cycle.
struct feed_stats {
  using time_point = feed_poll::time_point;

  static constexpr auto kPeriod = std::chrono::hours{1};

  // feed_timestamp: the timestamp in the feed header, zero if it has none.
  void succeeded(time_point now, date::sys_seconds feed_timestamp);

  // refused: the provider answered with HTTP 429.
  void failed(time_point now, bool refused);

  // Once the current period has lasted kPeriod, returns its summary and starts
  // a new period at `now`.
  std::optional<std::string> summary(time_point now);

private:
  void start_period(time_point now);

  std::optional<time_point> period_start_{};
  unsigned succeeded_{0U};
  unsigned failed_{0U};
  unsigned refused_{0U};
  unsigned new_{0U};

  // Gaps between consecutive increasing header timestamps in this period.
  unsigned gaps_{0U};
  std::chrono::seconds gap_min_{};
  std::chrono::seconds gap_max_{};
  std::chrono::seconds gap_sum_{};

  std::optional<date::sys_seconds> last_version_{};
  bool last_version_in_period_{false};
};

// Names a feed in log lines: the dataset tag and the URL without user
// information, query or fragment, which may carry credentials.
std::string feed_log_name(std::string_view tag, std::string_view url);

// Wait requested by a Retry-After header value (RFC 9110, section 10.2.3):
// delta-seconds or an IMF-fixdate HTTP-date. Returns std::nullopt if the value
// cannot be parsed. Values too large to represent saturate, and dates in the
// past give zero.
std::optional<std::chrono::seconds> parse_retry_after(std::string_view,
                                                      date::sys_seconds now);

}  // namespace motis
