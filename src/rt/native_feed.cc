#include "motis/rt/native_feed.h"

#include <algorithm>

#include "boost/asio/steady_timer.hpp"
#include "boost/asio/this_coro.hpp"
#include "boost/asio/use_awaitable.hpp"

#include "nigiri/logging.h"

#include "motis/http_req.h"
#include "motis/rt/feed_poll.h"
#include "motis/rt/irishrail.h"

namespace asio = boost::asio;
using namespace std::chrono_literals;

namespace motis {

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
            config::timetable::dataset::rt const& ep)
      : rail_{tt, src},
        url_{ep.url_},
        headers_{ep.headers_.value_or(headers_t{})} {}

  asio::awaitable<clock::time_point> poll() override {
    auto const next = clock::now() + 30s;
    auto const res = co_await fetch_native(url_, headers_, 4U * 1024U * 1024U);
    if (res.status_ != 200U) {
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "Irish Rail returned HTTP {}", res.status_);
      co_return std::max(next, clock::now() + res.retry_after_.value_or(0s));
    }
    latest_ = rail_.convert(res.body_, res.received_);
    expires_ = res.received_ + 5min;
    co_return next;
  }

  transit_realtime::FeedMessage const& current(date::sys_seconds now) override {
    if (now >= expires_) {
      // An empty full dataset clears this feed's markers. Otherwise the
      // generic position index could retain them for another 25 minutes.
      latest_.clear_entity();
      auto* h = latest_.mutable_header();
      h->set_gtfs_realtime_version("2.0");
      h->set_timestamp(now.time_since_epoch().count());
    }
    return latest_;
  }

  irishrail rail_;
  std::string url_;
  headers_t headers_;
  transit_realtime::FeedMessage latest_;
  date::sys_seconds expires_{};
};

}  // namespace

std::shared_ptr<native_feed> make_irishrail_feed(
    nigiri::timetable const& tt,
    nigiri::source_idx_t const src,
    config::timetable::dataset::rt const& ep) {
  return std::make_shared<rail_feed>(tt, src, ep);
}

}  // namespace motis
