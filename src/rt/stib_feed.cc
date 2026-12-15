#include "motis/rt/stib_feed.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <unordered_map>

#include "boost/json/parse.hpp"
#include "boost/json/serialize.hpp"
#include "nigiri/logging.h"
#include "fmt/format.h"
#include "utl/verify.h"

#include "motis/rt/feed_poll.h"
#include "motis/rt/stib_convert.h"

namespace asio = boost::asio;
namespace json = boost::json;
using namespace std::chrono_literals;

namespace motis {
namespace {

constexpr auto kBodyLimit = std::size_t{32U * 1024U * 1024U};
constexpr auto kPageSize = 1000U;
constexpr auto kMaxPages = 10U;
constexpr auto kHttpTimeout = 10s;

struct endpoint_settings {
  std::string_view path_;
  char const* interval_variable_;
  std::chrono::seconds default_interval_;
  std::string_view key_;
  std::string_view second_key_;
};

endpoint_settings settings(stib_endpoint const endpoint) {
  switch (endpoint) {
    case stib_endpoint::waiting:
      return {"rt/WaitingTimes", "STIB_WAITING_INTERVAL", 40s, "pointid",
              "lineid"};
    case stib_endpoint::vehicles:
      return {
          "rt/VehiclePositions", "STIB_VEHICLES_INTERVAL", 40s, "lineid", {}};
    case stib_endpoint::notices:
      return {
          "rt/TravellersInformation", "STIB_NOTICES_INTERVAL", 600s, "id", {}};
  }
  std::unreachable();
}

std::string key_part(json::object const& record, std::string_view const field) {
  auto const* value = record.if_contains(field);
  if (value == nullptr) {
    return "null";
  }
  utl::verify_silent(!value->is_object() && !value->is_array(),
                     "invalid STIB record identifier");
  return json::serialize(*value);
}

std::optional<std::uint64_t> record_count(json::object const& document) {
  auto const* count = document.if_contains("total_count");
  if (count == nullptr) {
    count = document.if_contains("totalCount");
  }
  if (count != nullptr) {
    if (auto const* value = count->if_uint64(); value != nullptr) {
      return *value;
    }
    if (auto const* value = count->if_int64();
        value != nullptr && *value >= 0) {
      return static_cast<std::uint64_t>(*value);
    }
  }
  return std::nullopt;
}

using update = void (stib_converter::*)(json::array const&, date::sys_seconds);

struct endpoint_state {
  endpoint_state(stib_endpoint const endpoint, update const convert)
      : endpoint_{endpoint},
        convert_{convert},
        interval_{stib_poll_interval(endpoint)} {}

  stib_endpoint endpoint_;
  update convert_;
  native_interval interval_;
  native_feed::clock::time_point next_{};
  std::uint64_t shortfall_{};
  std::uint64_t max_shortfall_{};
  unsigned polls_{};
  unsigned requests_{};
  unsigned failures_{};
};

struct stib_feed final : native_feed {
  stib_feed(nigiri::timetable const& tt,
            nigiri::shapes_storage const* shapes,
            nigiri::source_idx_t const src,
            config::timetable::dataset::rt const& ep)
      : convert_{tt, shapes, src},
        base_url_{ep.url_},
        headers_{ep.headers_.value_or(headers_t{})} {}

  asio::awaitable<clock::time_point> poll() override {
    for (auto& endpoint : endpoints_) {
      if (clock::now() >= endpoint.next_) {
        co_await poll_one(endpoint);
      }
    }
    auto const now = clock::now();
    if (now >= next_summary_) {
      for (auto& endpoint : endpoints_) {
        nigiri::log(nigiri::log_lvl::info, "motis.rt",
                    "STIB {}: {} polls, {} requests, {} failed polls, "
                    "maximum shortfall {} records",
                    settings(endpoint.endpoint_).path_, endpoint.polls_,
                    endpoint.requests_, endpoint.failures_,
                    endpoint.max_shortfall_);
        endpoint.polls_ = endpoint.requests_ = endpoint.failures_ = 0U;
        endpoint.max_shortfall_ = 0U;
      }
      auto const snapshot_time =
          date::floor<std::chrono::seconds>(std::chrono::system_clock::now());
      auto summary = std::string{};
      for (auto const& [reason, count] : convert_.summary(snapshot_time)) {
        fmt::format_to(std::back_inserter(summary), "{}{}={}",
                       summary.empty() ? "" : ", ", reason, count);
      }
      nigiri::log(nigiri::log_lvl::info, "motis.rt", "STIB latest: {}",
                  summary.empty() ? "no records" : summary);
      next_summary_ = now + 1h;
    }
    auto const first = std::min_element(endpoints_.begin(), endpoints_.end(),
                                        [](auto const& a, auto const& b) {
                                          return a.next_ < b.next_;
                                        })
                           ->next_;
    co_return std::max(first, now + 1s);
  }

  transit_realtime::FeedMessage const& current(date::sys_seconds now) override {
    return convert_.current(now);
  }

private:
  asio::awaitable<void> poll_one(endpoint_state& endpoint) {
    auto const fetcher = stib_fetch{
        [this](std::string url, headers_t const& headers,
               std::size_t body_limit, std::chrono::seconds timeout) {
          return fetch(std::move(url), headers, body_limit, timeout);
        }};
    static auto const now = native_clock{clock::now};
    auto const result =
        co_await poll_stib_endpoint(endpoint.endpoint_, base_url_, headers_,
                                    fetcher, now, endpoint.interval_);
    auto const path = settings(endpoint.endpoint_).path_;
    endpoint.next_ = result.next_;
    ++endpoint.polls_;
    endpoint.requests_ += result.requests_;
    if (!result.snapshot_) {
      ++endpoint.failures_;
      if (result.refused_status_) {
        nigiri::log(nigiri::log_lvl::error, "motis.rt",
                    "STIB {} returned HTTP {}", path, *result.refused_status_);
      } else {
        nigiri::log(nigiri::log_lvl::error, "motis.rt",
                    "STIB {} could not be fetched or decoded", path);
      }
      co_return;
    }
    auto const& snapshot = *result.snapshot_;
    endpoint.max_shortfall_ =
        std::max(endpoint.max_shortfall_, snapshot.shortfall_);
    try {
      (convert_.*endpoint.convert_)(snapshot.records_, snapshot.fetched_at_);
    } catch (std::exception const&) {
      ++endpoint.failures_;
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "STIB {} conversion failed", path);
      co_return;
    }
    if (snapshot.shortfall_ != 0U && endpoint.shortfall_ == 0U) {
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "STIB {} is missing {} records after {} requests", path,
                  snapshot.shortfall_, result.requests_);
    } else if (snapshot.shortfall_ == 0U && endpoint.shortfall_ != 0U) {
      nigiri::log(nigiri::log_lvl::info, "motis.rt",
                  "STIB {} returned all records", path);
    }
    endpoint.shortfall_ = snapshot.shortfall_;
  }

  stib_converter convert_;
  std::string base_url_;
  headers_t headers_;
  std::array<endpoint_state, 3> endpoints_{
      endpoint_state{stib_endpoint::waiting, &stib_converter::waiting},
      endpoint_state{stib_endpoint::vehicles, &stib_converter::vehicles},
      endpoint_state{stib_endpoint::notices, &stib_converter::notices}};
  clock::time_point next_summary_{clock::now() + 1h};
};

}  // namespace

native_interval stib_poll_interval(stib_endpoint const endpoint) {
  auto const config = settings(endpoint);
  return native_poll_interval(config.interval_variable_,
                              config.default_interval_);
}

asio::awaitable<stib_poll_result> poll_stib_endpoint(
    stib_endpoint const endpoint,
    std::string const& base_url,
    headers_t const& headers,
    stib_fetch const& fetch,
    native_clock const& now,
    std::optional<native_interval> const interval) {
  auto const config = settings(endpoint);
  auto const cadence = interval.value_or(config.default_interval_);
  auto const start = now();
  auto const path = fmt::format(
      "{}/{}",
      std::string_view{base_url}.substr(0, base_url.find_last_not_of('/') + 1U),
      config.path_);
  auto result = stib_poll_result{.next_ = start,
                                 .snapshot_ = std::nullopt,
                                 .refused_status_ = std::nullopt};
  auto snapshot = stib_records{};
  auto by_key = std::unordered_map<std::string, std::size_t>{};
  auto received = std::uint64_t{};
  auto total = std::optional<std::uint64_t>{};
  try {
    while (result.requests_ < kMaxPages) {
      auto url = path;
      if (received != 0U) {
        fmt::format_to(std::back_inserter(url), "?limit={}&offset={}",
                       kPageSize, received);
      }
      ++result.requests_;
      auto reply =
          co_await fetch(std::move(url), headers, kBodyLimit, kHttpTimeout);
      if (reply.status_ != 200U) {
        result.refused_status_ = reply.status_;
        if (reply.retry_after_) {
          result.next_ = now() + std::clamp(*reply.retry_after_, 0s,
                                            feed_poll::kMaxRetryAfter);
        }
        break;
      }
      if (result.requests_ == 1U) {
        snapshot.fetched_at_ = reply.received_;
      }
      utl::verify_silent(reply.body_.size() <= kBodyLimit,
                         "STIB reply exceeds page size limit");
      auto document = json::parse(reply.body_);
      auto& root = document.as_object();
      auto& page = root.at("results").as_array();
      total = record_count(root);
      received += page.size();
      for (auto& value : page) {
        auto const& record = value.as_object();
        auto key = key_part(record, config.key_);
        if (!config.second_key_.empty()) {
          key.push_back('\0');
          key += key_part(record, config.second_key_);
        }
        auto const [it, inserted] =
            by_key.try_emplace(std::move(key), snapshot.records_.size());
        if (inserted) {
          snapshot.records_.push_back(std::move(value));
        } else {
          snapshot.records_[it->second] = std::move(value);
        }
      }
      if (page.empty() || !total || received >= *total) {
        break;
      }
    }
    if (!result.refused_status_) {
      snapshot.shortfall_ = total && *total > received ? *total - received : 0U;
      result.snapshot_ = std::move(snapshot);
    }
  } catch (std::exception const&) {
    // Keep serving the last successful snapshot when any page fails.
  }
  result.next_ = std::max(result.next_, start + result.requests_ * cadence);
  co_return result;
}

std::shared_ptr<native_feed> make_stib_feed(
    nigiri::timetable const& tt,
    nigiri::shapes_storage const* shapes,
    nigiri::source_idx_t const src,
    config::timetable::dataset::rt const& ep) {
  return std::make_shared<stib_feed>(tt, shapes, src, ep);
}

}  // namespace motis
