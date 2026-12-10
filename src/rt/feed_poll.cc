#include "motis/rt/feed_poll.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <system_error>

#include "boost/url/parse.hpp"
#include "boost/url/url.hpp"

#include "fmt/format.h"

namespace motis {

void feed_stats::start_period(time_point const now) {
  if (!period_start_.has_value()) {
    period_start_ = now;
  }
}

void feed_stats::succeeded(time_point const now,
                           date::sys_seconds const feed_timestamp) {
  start_period(now);
  ++succeeded_;
  if (feed_timestamp == date::sys_seconds{}) {
    // Without a timestamp, versions cannot be told apart. Counting every
    // fetch as new never suggests polling less often than the feed changes.
    ++new_;
    last_version_.reset();
    last_version_in_period_ = false;
    return;
  }
  if (last_version_ == feed_timestamp) {
    return;
  }
  ++new_;
  // A step back in time, for example from a lagging server behind a load
  // balancer, is a new version but no republishing interval.
  if (last_version_in_period_ && feed_timestamp > *last_version_) {
    auto const gap = feed_timestamp - *last_version_;
    gap_min_ = gaps_ == 0U ? gap : std::min(gap_min_, gap);
    gap_max_ = gaps_ == 0U ? gap : std::max(gap_max_, gap);
    gap_sum_ += gap;
    ++gaps_;
  }
  last_version_ = feed_timestamp;
  last_version_in_period_ = true;
}

void feed_stats::failed(time_point const now, bool const refused) {
  start_period(now);
  ++failed_;
  if (refused) {
    ++refused_;
  }
  // The feed may have changed unseen during the failure and the wait after
  // it, so the next version gives no republishing interval.
  last_version_in_period_ = false;
}

std::optional<std::string> feed_stats::summary(time_point const now) {
  start_period(now);
  if (now - *period_start_ < kPeriod) {
    return std::nullopt;
  }
  auto line =
      fmt::format("{} fetches, {} ok, {} failed ({} refused), {} new",
                  succeeded_ + failed_, succeeded_, failed_, refused_, new_);
  if (gaps_ != 0U) {
    auto const mean = std::lround(static_cast<double>(gap_sum_.count()) /
                                  static_cast<double>(gaps_));
    line += fmt::format(", republished every {} to {} s (mean {})",
                        gap_min_.count(), gap_max_.count(), mean);
  }
  // The last version stays known, so that the first fetch of the new period
  // counts as new only if the feed changed.
  auto const last_version = last_version_;
  *this = feed_stats{};
  period_start_ = now;
  last_version_ = last_version;
  return line;
}

std::string feed_log_name(std::string_view const tag,
                          std::string_view const url) {
  auto const parsed = boost::urls::parse_uri(url);
  if (!parsed) {
    // Such a URL cannot be fetched either, and its parts are unknown.
    return fmt::format("{} (invalid URL)", tag);
  }
  auto u = boost::urls::url{*parsed};
  u.remove_userinfo();
  u.remove_query();
  u.remove_fragment();
  return fmt::format("{} {}", tag, u.buffer());
}

std::optional<std::chrono::seconds> parse_retry_after(
    std::string_view const value, date::sys_seconds const now) {
  auto const end = value.data() + value.size();
  auto delta = std::uint32_t{};
  auto const [ptr, ec] = std::from_chars(value.data(), end, delta);
  if (ptr == end && ec == std::errc{}) {
    return std::chrono::seconds{delta};
  }
  if (ptr == end && ec == std::errc::result_out_of_range) {
    return std::chrono::seconds::max();
  }

  auto date = date::sys_seconds{};
  auto in = std::istringstream{std::string{value}};
  in >> date::parse("%a, %d %b %Y %T GMT", date);
  if (in.fail()) {
    return std::nullopt;
  }
  return std::max(std::chrono::seconds{0}, date - now);
}

}  // namespace motis
