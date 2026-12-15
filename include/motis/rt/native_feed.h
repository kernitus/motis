#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "boost/asio/awaitable.hpp"
#include "nigiri/rt/gtfsrt_update.h"
#include "date/date.h"

#include "nigiri/types.h"
#include "motis/config.h"
#include "motis/fwd.h"

namespace prometheus {
class Counter;
class Gauge;
}  // namespace prometheus

namespace motis {

struct gtfsrt_metrics;

struct feed_response {
  unsigned status_;
  std::string body_;
  std::optional<std::chrono::seconds> retry_after_;
  date::sys_seconds received_;
};

using native_fetch = std::function<boost::asio::awaitable<feed_response>(
    std::string, headers_t const&, std::size_t, std::chrono::seconds)>;
using native_clock = std::function<std::chrono::steady_clock::time_point()>;
using native_interval = std::chrono::steady_clock::duration;

native_interval parse_native_poll_interval(std::string_view value,
                                           std::string_view variable);
native_interval native_poll_interval(char const* variable,
                                     std::chrono::seconds fallback);
native_interval irishrail_poll_interval();

// The poller and the timetable update run on the same real-time io_context.
// Only the latter writes to the real-time timetable. An in-flight HTTP request
// must leave the last complete snapshot available to the next update.
struct native_feed {
  using clock = std::chrono::steady_clock;
  explicit native_feed(native_fetch transport = {});
  virtual ~native_feed() = default;

  // Set before polling. The metrics registry owns the counters and gauge.
  void set_fetch_metrics(gtfsrt_metrics const&);

  virtual boost::asio::awaitable<clock::time_point> poll() = 0;
  virtual transit_realtime::FeedMessage const& current(date::sys_seconds) = 0;

protected:
  boost::asio::awaitable<feed_response> fetch(
      std::string url,
      headers_t const& headers,
      std::size_t body_limit,
      std::chrono::seconds timeout = std::chrono::seconds{10});

private:
  struct fetch_metric_refs {
    prometheus::Counter& requested_;
    prometheus::Counter& successful_;
    prometheus::Counter& error_;
    prometheus::Gauge& last_update_;
  };
  native_fetch transport_;
  std::optional<fetch_metric_refs> fetch_metrics_;
};

boost::asio::awaitable<void> run_native(std::shared_ptr<native_feed>,
                                        std::string name);

std::shared_ptr<native_feed> make_irishrail_feed(
    nigiri::timetable const&,
    nigiri::source_idx_t,
    config::timetable::dataset::rt const&,
    native_fetch transport = {},
    native_interval interval = irishrail_poll_interval(),
    native_clock now = native_feed::clock::now);

}  // namespace motis
