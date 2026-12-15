#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "boost/asio/awaitable.hpp"
#include "nigiri/rt/gtfsrt_update.h"
#include "date/date.h"

#include "nigiri/types.h"
#include "motis/config.h"
#include "motis/fwd.h"

namespace motis {

// The poller and the timetable update run on the same real-time io_context.
// Only the latter writes to the real-time timetable. An in-flight HTTP request
// must leave the last complete snapshot available to the next update.
struct native_feed {
  using clock = std::chrono::steady_clock;
  virtual ~native_feed() = default;
  virtual boost::asio::awaitable<clock::time_point> poll() = 0;
  virtual transit_realtime::FeedMessage const& current(date::sys_seconds) = 0;
};

struct feed_response {
  unsigned status_;
  std::string body_;
  std::optional<std::chrono::seconds> retry_after_;
  date::sys_seconds received_;
};

boost::asio::awaitable<feed_response> fetch_native(
    std::string url,
    headers_t const& headers,
    std::size_t body_limit,
    std::chrono::seconds timeout = std::chrono::seconds{10});

boost::asio::awaitable<void> run_native(std::shared_ptr<native_feed>,
                                        std::string name);

std::shared_ptr<native_feed> make_irishrail_feed(
    nigiri::timetable const&,
    nigiri::source_idx_t,
    config::timetable::dataset::rt const&);

}  // namespace motis
