#include "motis/rt/native_feed.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>

#include "boost/asio/steady_timer.hpp"
#include "boost/asio/this_coro.hpp"
#include "boost/asio/use_awaitable.hpp"

#include "nigiri/logging.h"
#include "nigiri/rt/vdv_aus.h"
#include "utl/verify.h"

#include "motis/http_req.h"
#include "motis/rt/feed_poll.h"
#include "motis/rt/irishrail.h"
#include "motis/rt/rt_metrics.h"

namespace asio = boost::asio;
using namespace std::chrono_literals;

namespace motis {
namespace {

asio::awaitable<feed_response> fetch_native(
    std::string url,
    headers_t const& headers,
    std::size_t const body_limit,
    std::chrono::seconds const timeout) {
  auto const res = co_await http_feed_GET(boost::urls::url{url}, headers,
                                          timeout, body_limit);
  auto const now =
      date::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  auto const status = res.result_int();
  auto retry = std::optional<std::chrono::seconds>{};
  if (status != 200U) {
    retry = parse_retry_after(res[http::field::retry_after], now);
    if (retry) {
      *retry = std::min(*retry, feed_poll::kMaxRetryAfter);
    }
  }
  co_return feed_response{
      status, status == 200U ? get_http_body(res, body_limit) : std::string{},
      retry, now};
}

}  // namespace

native_interval parse_native_poll_interval(std::string_view value,
                                           std::string_view const variable) {
  // Leave room to charge up to ten requests to one STIB poll and add the
  // resulting interval to the steady clock.
  constexpr auto limit =
      std::chrono::duration<double>{native_interval::max() / 16};
  constexpr auto whitespace = std::string_view{" \t\r\n\v\f"};
  auto const first = value.find_first_not_of(whitespace);
  if (first != std::string_view::npos) {
    value =
        value.substr(first, value.find_last_not_of(whitespace) - first + 1U);
  }
  if (value.starts_with('+')) {
    value.remove_prefix(1U);
  }
  auto seconds = 0.0;
  auto const* end = value.data() + value.size();
  auto const [last, error] = std::from_chars(value.data(), end, seconds);
  utl::verify_silent<std::invalid_argument>(
      last == end && error == std::errc{} && std::isfinite(seconds) &&
          seconds > 0.0 && seconds <= limit.count(),
      "{} must be a positive number of seconds in the supported timer range",
      variable);
  return std::chrono::ceil<native_interval>(
      std::chrono::duration<double>{seconds});
}

native_interval native_poll_interval(char const* const variable,
                                     std::chrono::seconds const fallback) {
  auto const* value = std::getenv(variable);
  return value == nullptr
             ? std::chrono::duration_cast<native_interval>(fallback)
             : parse_native_poll_interval(value, variable);
}

native_interval irishrail_poll_interval() {
  return native_poll_interval("IRISHRAIL_INTERVAL", 30s);
}

native_feed::native_feed(native_fetch transport)
    : transport_{transport ? std::move(transport)
                           : native_fetch{fetch_native}} {}

void native_feed::set_fetch_metrics(gtfsrt_metrics const& metrics) {
  fetch_metrics_.emplace(fetch_metric_refs{
      metrics.updates_requested_, metrics.updates_successful_,
      metrics.updates_error_, metrics.last_update_timestamp_});
}

asio::awaitable<feed_response> native_feed::fetch(
    std::string url,
    headers_t const& headers,
    std::size_t const body_limit,
    std::chrono::seconds const timeout) {
  if (fetch_metrics_) {
    fetch_metrics_->requested_.Increment();
  }
  auto response = feed_response{};
  try {
    response =
        co_await transport_(std::move(url), headers, body_limit, timeout);
  } catch (...) {
    if (fetch_metrics_) {
      fetch_metrics_->error_.Increment();
    }
    throw;
  }
  if (fetch_metrics_) {
    if (response.status_ == 200U) {
      fetch_metrics_->successful_.Increment();
      fetch_metrics_->last_update_.Set(
          static_cast<double>(response.received_.time_since_epoch().count()));
    } else {
      fetch_metrics_->error_.Increment();
    }
  }
  co_return response;
}

asio::awaitable<void> run_native(std::shared_ptr<native_feed> feed,
                                 std::string name) {
  auto timer = asio::steady_timer{co_await asio::this_coro::executor};
  for (;;) {
    try {
      timer.expires_at(co_await feed->poll());
    } catch (std::exception const&) {
      // Exceptions may contain credentials, request details or provider data.
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "native feed {} failed, retrying in one minute", name);
      timer.expires_after(1min);
    }
    co_await timer.async_wait(asio::use_awaitable);
  }
}

namespace {

struct rail_feed final : native_feed {
  rail_feed(nigiri::timetable const& tt,
            nigiri::source_idx_t const src,
            config::timetable::dataset::rt const& ep,
            native_fetch transport,
            native_interval const interval,
            native_clock now)
      : native_feed{std::move(transport)},
        rail_{tt, src},
        url_{ep.url_},
        headers_{ep.headers_.value_or(headers_t{})},
        interval_{interval},
        now_{std::move(now)} {}

  asio::awaitable<clock::time_point> poll() override {
    auto const next = now_() + interval_;
    try {
      auto const res = co_await fetch(url_, headers_, 4U * 1024U * 1024U);
      if (res.status_ != 200U) {
        nigiri::log(nigiri::log_lvl::error, "motis.rt",
                    "Irish Rail returned HTTP {}", res.status_);
        auto const retry = std::clamp(res.retry_after_.value_or(0s), 0s,
                                      feed_poll::kMaxRetryAfter);
        co_return std::max(next, now_() + std::max(1s, retry));
      }
      latest_ = rail_.convert(res.body_, res.received_);
      expires_ = res.received_ + 5min;
    } catch (std::exception const&) {
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "Irish Rail fetch or conversion failed");
    }
    co_return std::max(next, now_() + 1s);
  }

  transit_realtime::FeedMessage const& current(date::sys_seconds now) override {
    if (now >= expires_) {
      // An empty full dataset clears this feed's markers. Otherwise the
      // generic position index could retain them for another 25 minutes.
      latest_.clear_entity();
      auto* h = latest_.mutable_header();
      h->set_gtfs_realtime_version("2.0");
      h->set_incrementality(transit_realtime::FeedHeader::FULL_DATASET);
      h->set_timestamp(now.time_since_epoch().count());
    }
    return latest_;
  }

  irishrail rail_;
  std::string url_;
  headers_t headers_;
  native_interval interval_;
  native_clock now_;
  transit_realtime::FeedMessage latest_;
  date::sys_seconds expires_{};
};

}  // namespace

std::shared_ptr<native_feed> make_irishrail_feed(
    nigiri::timetable const& tt,
    nigiri::source_idx_t const src,
    config::timetable::dataset::rt const& ep,
    native_fetch transport,
    native_interval const interval,
    native_clock now) {
  return std::make_shared<rail_feed>(tt, src, ep, std::move(transport),
                                     interval, std::move(now));
}

}  // namespace motis
