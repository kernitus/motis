#pragma once

#include <cstdint>
#include <functional>

#include "boost/json/array.hpp"

#include "motis/rt/native_feed.h"

namespace motis {

enum class stib_endpoint { waiting, vehicles, notices };

native_interval stib_poll_interval(stib_endpoint);

struct stib_records {
  boost::json::array records_;
  date::sys_seconds fetched_at_;
  std::uint64_t shortfall_{};
};

struct stib_poll_result {
  native_feed::clock::time_point next_;
  std::optional<stib_records> snapshot_;
  unsigned requests_{};
  std::optional<unsigned> refused_status_;
};

using stib_fetch = std::function<boost::asio::awaitable<feed_response>(
    std::string, headers_t const&, std::size_t, std::chrono::seconds)>;

boost::asio::awaitable<stib_poll_result> poll_stib_endpoint(
    stib_endpoint,
    std::string const& base_url,
    headers_t const&,
    stib_fetch const&,
    native_clock const&,
    std::optional<native_interval> interval = {});

std::shared_ptr<native_feed> make_stib_feed(
    nigiri::timetable const&,
    nigiri::shapes_storage const*,
    nigiri::source_idx_t,
    config::timetable::dataset::rt const&);

}  // namespace motis
