#include "motis/rt/stib_convert.h"

#include <algorithm>
#include <chrono>
#include <locale>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "boost/json/value.hpp"
#include "boost/system/system_error.hpp"
#include "fmt/format.h"
#include "utf8proc.h"

#include "motis/rt/stib_json.h"
#include "motis/rt/stib_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;
using namespace std::chrono_literals;
using timestamp = date::sys_time<std::chrono::microseconds>;
using trip_key = std::pair<n::trip_idx_t, date::sys_days>;
using names = std::set<std::string, std::less<>>;
using group = std::tuple<stib_schedule::stop_list, std::string, names>;
using memories = std::map<group, std::vector<std::pair<timestamp, trip_key>>>;

constexpr auto kEarly = 5min;
constexpr auto kLate = 30min;
constexpr auto kSwitchCost = 5min;
constexpr auto kLinkTolerance = 2min;
constexpr auto kMemoryAge = 5min;
constexpr auto kPastTolerance = 1min;
constexpr auto kMaxPredictions = 128U;

struct prediction {
  timestamp at_;
  names destinations_;
};

std::optional<timestamp> parse_time(std::string_view const value) {
  for (auto const* format : {"%FT%TZ", "%FT%T%Ez", "%FT%T%z"}) {
    auto in = std::istringstream{std::string{value}};
    in.imbue(std::locale::classic());
    auto at = timestamp{};
    if ((in >> date::parse(format, at)) &&
        in.peek() == std::char_traits<char>::eof()) {
      return at;
    }
  }
  return std::nullopt;
}

bool placeholder(boost::json::value const& entry) {
  auto const& message = stib_json::field(entry, "message");
  for (auto const& [language, last, no_board] :
       {std::tuple{"en", "last departure", "do not embark"},
        std::tuple{"fr", "dernier passage", "ne pas embarquer"},
        std::tuple{"nl", "laatste vertrek", "niet instappen"}}) {
    auto const& text = stib_json::field(message, language);
    if (!text.is_string()) {
      continue;
    }
    auto const value = stib_normalise(text.as_string());
    if (!value.empty()) {
      return value != last && value != no_board;
    }
  }
  return false;
}

std::optional<prediction> read_prediction(boost::json::value const& entry,
                                          stib_report& report) {
  if (!entry.is_object()) {
    ++report["prediction: bad record"];
    return std::nullopt;
  }
  if (placeholder(entry)) {
    ++report["prediction: placeholder"];
    return std::nullopt;
  }
  auto const* const destination =
      stib_json::field(entry, "destination").if_object();
  auto const& time = stib_json::field(entry, "expectedArrivalTime");
  if (destination == nullptr) {
    ++report["prediction: no destination"];
    return std::nullopt;
  }
  auto result = prediction{};
  for (auto const& label : *destination) {
    if (auto const* const text = label.value().if_string(); text != nullptr) {
      auto name = stib_normalise(*text);
      if (!name.empty()) {
        result.destinations_.insert(std::move(name));
      }
    }
  }
  if (result.destinations_.empty()) {
    ++report["prediction: no destination"];
    return std::nullopt;
  }
  auto const parsed =
      time.is_string() ? parse_time(time.as_string()) : std::nullopt;
  if (!parsed) {
    ++report["prediction: invalid time"];
    return std::nullopt;
  }
  result.at_ = *parsed;
  return result;
}

std::vector<std::string_view> words(std::string_view const text) {
  auto result = std::vector<std::string_view>{};
  auto const* const utf8 =
      reinterpret_cast<utf8proc_uint8_t const*>(text.data());
  auto start = std::optional<std::size_t>{};
  for (auto pos = std::size_t{0}; pos != text.size();) {
    auto cp = utf8proc_int32_t{};
    auto const size = utf8proc_iterate(utf8 + pos, text.size() - pos, &cp);
    if (size <= 0) {
      return {};
    }
    auto const category = utf8proc_category(cp);
    auto const alphanumeric =
        (category >= UTF8PROC_CATEGORY_LU &&
         category <= UTF8PROC_CATEGORY_LO) ||
        (category >= UTF8PROC_CATEGORY_ND && category <= UTF8PROC_CATEGORY_NO);
    if (alphanumeric) {
      if (!start) {
        start = pos;
      }
    } else if (start) {
      result.push_back(text.substr(*start, pos - *start));
      start.reset();
    }
    pos += static_cast<std::size_t>(size);
  }
  if (start) {
    result.push_back(text.substr(*start));
  }
  return result;
}

bool loosely_matches(std::string_view const destination,
                     std::string_view const headsign) {
  auto const tail = words(headsign);
  auto const wanted = words(destination);
  if (wanted.empty() || wanted.size() > tail.size()) {
    return false;
  }
  return std::ranges::equal(
      wanted, std::span{tail}.last(wanted.size()),
      [](std::string_view const a, std::string_view const b) {
        return a.starts_with(b) || b.starts_with(a);
      });
}

using headsign = std::span<std::string const>;

struct compare_headsign {
  bool operator()(headsign const a, headsign const b) const {
    return std::ranges::lexicographical_compare(a, b);
  }
};

using headsign_set = std::set<headsign, compare_headsign>;

std::vector<stib_call> matching_calls(stib_schedule const& schedule,
                                      stib_schedule::route_span const routes,
                                      stib_schedule::stop_list const& stops,
                                      names const& destinations,
                                      bool& ambiguous) {
  ambiguous = false;
  auto calls = std::vector<stib_call>{};
  auto headsigns = headsign_set{};
  for (auto const route : routes) {
    for (auto const stop : stops) {
      for (auto const& call : schedule.calls(route, stop)) {
        calls.push_back(call);
        headsigns.insert(schedule.headsigns(*call.run_));
      }
    }
  }

  auto accepted = headsign_set{};
  for (auto const signs : headsigns) {
    if (std::ranges::any_of(signs, [&](std::string const& sign) {
          return destinations.contains(sign);
        })) {
      accepted.insert(signs);
    }
  }
  if (accepted.empty()) {
    for (auto const signs : headsigns) {
      if (std::ranges::any_of(destinations, [&](std::string const& name) {
            return std::ranges::any_of(signs, [&](std::string const& sign) {
              return loosely_matches(name, sign);
            });
          })) {
        if (!accepted.empty()) {
          ambiguous = true;
          return {};
        }
        accepted.insert(signs);
      }
    }
  }
  std::erase_if(calls, [&](stib_call const& call) {
    return !accepted.contains(schedule.headsigns(*call.run_));
  });
  return calls;
}

trip_key trip(stib_call const& call) {
  return {call.run_->trip_, call.run_->service_day_};
}

std::vector<std::optional<trip_key>> link_prior(
    std::span<timestamp const> const live,
    std::span<std::pair<timestamp, trip_key> const> const previous) {
  auto closest = std::vector<
      std::tuple<std::chrono::microseconds, std::size_t, std::size_t>>{};
  for (auto i = std::size_t{0}; i != live.size(); ++i) {
    for (auto j = std::size_t{0}; j != previous.size(); ++j) {
      auto const delta = abs(live[i] - previous[j].first);
      if (delta <= kLinkTolerance) {
        closest.emplace_back(delta, i, j);
      }
    }
  }
  std::ranges::sort(closest);
  auto used = std::vector<bool>(previous.size());
  auto linked = std::vector<std::optional<trip_key>>(live.size());
  for (auto const& [delta, i, j] : closest) {
    if (!linked[i] && !used[j]) {
      linked[i] = previous[j].second;
      used[j] = true;
    }
  }
  return linked;
}

std::vector<std::pair<std::size_t, std::size_t>> assign(
    std::span<timestamp const> const live,
    std::span<stib_call const> const calls,
    std::span<std::optional<trip_key> const> const prior) {
  // Maximising the number of matches takes priority over minimising deviation.
  using score = std::pair<unsigned, std::chrono::microseconds>;
  auto best =
      std::vector(live.size() + 1U, std::vector<score>(calls.size() + 1U));
  for (auto i = std::size_t{1}; i <= live.size(); ++i) {
    for (auto j = std::size_t{1}; j <= calls.size(); ++j) {
      auto value = std::max(best[i - 1U][j], best[i][j - 1U]);
      auto const deviation = live[i - 1U] - calls[j - 1U].time();
      if (deviation >= -kEarly && deviation <= kLate) {
        auto cost = std::max(deviation, -2 * deviation);
        if (prior[i - 1U] && prior[i - 1U] != trip(calls[j - 1U])) {
          cost += kSwitchCost;
        }
        auto const [count, penalty] = best[i - 1U][j - 1U];
        value = std::max(value, score{count + 1U, penalty - cost});
      }
      best[i][j] = value;
    }
  }

  auto matches = std::vector<std::pair<std::size_t, std::size_t>>{};
  auto i = live.size();
  auto j = calls.size();
  while (i != 0U && j != 0U) {
    if (best[i][j] == best[i - 1U][j]) {
      --i;
    } else if (best[i][j] == best[i][j - 1U]) {
      --j;
    } else {
      matches.emplace_back(--i, --j);
    }
  }
  std::ranges::reverse(matches);
  return matches;
}

struct matched_call {
  n::stop_idx_t index_;
  timestamp at_;
  group const* group_;
};

std::vector<matched_call> consistent(std::vector<matched_call>& calls) {
  std::ranges::stable_sort(
      calls, [](matched_call const& a, matched_call const& b) {
        return std::tie(a.index_, a.at_) < std::tie(b.index_, b.at_);
      });
  auto length = std::vector<std::size_t>(calls.size(), 1U);
  auto prior = std::vector<std::size_t>(calls.size(), calls.size());
  for (auto i = std::size_t{1}; i < calls.size(); ++i) {
    for (auto j = std::size_t{0}; j != i; ++j) {
      if (calls[j].index_ < calls[i].index_ && calls[j].at_ <= calls[i].at_ &&
          length[j] + 1U > length[i]) {
        length[i] = length[j] + 1U;
        prior[i] = j;
      }
    }
  }

  auto result = std::vector<matched_call>{};
  auto start = static_cast<std::size_t>(std::ranges::max_element(length) -
                                        begin(length));
  for (auto i = start; i != calls.size(); i = prior[i]) {
    result.push_back(calls[i]);
  }
  std::ranges::reverse(result);
  return result;
}

}  // namespace

struct stib_predictions::state {
  std::optional<date::sys_seconds> fetched_{};
  memories previous_{};
};

stib_predictions::stib_predictions() : state_{std::make_unique<state>()} {}
stib_predictions::~stib_predictions() = default;

stib_delays stib_predictions::update(stib_schedule const& schedule,
                                     boost::json::array const& records,
                                     date::sys_seconds const fetched,
                                     transit_realtime::FeedMessage& feed,
                                     stib_report* const diagnostics) {
  auto ignored = stib_report{};
  auto& report = diagnostics == nullptr ? ignored : *diagnostics;
  auto& memory = *state_;
  if (memory.fetched_ &&
      (fetched < *memory.fetched_ || fetched - *memory.fetched_ > kMemoryAge)) {
    memory.previous_.clear();
  }

  auto groups = std::map<group, std::set<timestamp>>{};
  auto reported =
      std::map<std::string, std::set<n::location_idx_t>, std::less<>>{};
  for (auto const& record : records) {
    auto const line = stib_json::text(stib_json::field(record, "lineid"));
    auto const point = stib_json::text(stib_json::field(record, "pointid"));
    if (line.empty() || point.empty()) {
      ++report["prediction: bad record"];
      continue;
    }
    auto entries = boost::json::array{};
    try {
      entries = stib_json::list(stib_json::field(record, "passingtimes"));
    } catch (std::invalid_argument const&) {
      ++report["prediction: bad record"];
      continue;
    } catch (boost::system::system_error const&) {
      ++report["prediction: bad record"];
      continue;
    }
    auto const routes = schedule.routes(line);
    auto stops = routes.empty() ? stib_schedule::stop_list{}
                                : schedule.served_platforms(point, routes);
    std::ranges::sort(stops);
    if (!stops.empty()) {
      reported[line].insert(begin(stops), end(stops));
    }
    for (auto const& entry : entries) {
      auto passing = read_prediction(entry, report);
      if (!passing) {
        continue;
      }
      if (routes.empty()) {
        ++report["prediction: unknown line"];
        continue;
      }
      if (stops.empty()) {
        ++report["prediction: unknown stop"];
        continue;
      }
      if (passing->at_ < fetched - kPastTolerance) {
        ++report["prediction: in the past"];
        continue;
      }
      auto& times = groups[{stops, line, std::move(passing->destinations_)}];
      if (times.size() <= kMaxPredictions) {
        times.insert(passing->at_);
      } else {
        ++report["prediction: oversized group"];
      }
    }
  }

  auto per_run = std::map<operator_run const*, std::vector<matched_call>>{};
  for (auto const& [key, times] : groups) {
    if (times.size() > kMaxPredictions) {
      report["prediction: oversized group"] += times.size();
      continue;
    }
    auto const& [stops, line, destinations] = key;
    auto const routes = schedule.routes(line);
    auto ambiguous = false;
    auto calls =
        matching_calls(schedule, routes, stops, destinations, ambiguous);
    if (calls.empty() && !ambiguous) {
      auto siblings = schedule.sibling_platforms(stops, routes);
      std::erase_if(siblings, [&](n::location_idx_t const stop) {
        return reported.at(line).contains(stop);
      });
      calls =
          matching_calls(schedule, routes, siblings, destinations, ambiguous);
    }
    if (calls.empty()) {
      report[ambiguous ? "prediction: ambiguous destination"
                       : "prediction: no trip"] += times.size();
      continue;
    }
    auto const platform =
        calls.front().run_->calls_[calls.front().index_].stop_;
    if (!std::ranges::all_of(calls, [&](stib_call const& call) {
          return call.run_->calls_[call.index_].stop_ == platform;
        })) {
      report["prediction: ambiguous platform"] += times.size();
      continue;
    }

    auto const low = *begin(times) - kLate;
    auto const high = *rbegin(times) + kEarly;
    std::erase_if(calls, [&](stib_call const& call) {
      return call.time() < low || call.time() > high;
    });
    if (calls.empty()) {
      report["prediction: outside window"] += times.size();
      continue;
    }
    std::ranges::stable_sort(calls, {}, &stib_call::time);
    auto const predicted = std::vector<timestamp>{begin(times), end(times)};
    using prior_span = std::span<std::pair<timestamp, trip_key> const>;
    auto const previous = memory.previous_.find(key);
    auto const prior =
        link_prior(predicted, previous == end(memory.previous_)
                                  ? prior_span{}
                                  : prior_span{previous->second});
    auto const matches = assign(predicted, calls, prior);
    report["prediction: outside window"] += predicted.size() - matches.size();
    for (auto const& [p, c] : matches) {
      auto const& call = calls[c];
      per_run[call.run_].push_back({call.index_, predicted[p], &key});
    }
  }

  auto delays = stib_delays{};
  auto published = memories{};
  auto by_trip = std::map<trip_key, std::vector<operator_run const*>>{};
  for (auto const& [run, found] : per_run) {
    by_trip[{run->trip_, run->service_day_}].push_back(run);
  }
  for (auto const& [key, runs] : by_trip) {
    if (runs.size() != 1U) {
      for (auto const* run : runs) {
        report["prediction: ambiguous trip"] += per_run.at(run).size();
      }
      continue;
    }
    auto const& run = *runs.front();
    auto& found = per_run.at(&run);
    auto const kept = consistent(found);
    report["prediction: contradicts its trip"] += found.size() - kept.size();
    auto const trip_id = schedule.schedule_.trip_id(run.trip_);
    auto const start_date = date::format("%Y%m%d", run.service_day_);
    auto* const entity = feed.add_entity();
    entity->set_id(fmt::format("trip-{}-{}", trip_id, start_date));
    auto* const update = entity->mutable_trip_update();
    auto* const descriptor = update->mutable_trip();
    descriptor->set_trip_id(trip_id);
    descriptor->set_start_date(start_date);
    descriptor->set_route_id(schedule.schedule_.route_id(run.trip_));
    update->set_timestamp(fetched.time_since_epoch().count());
    delays[key] = std::chrono::round<std::chrono::seconds>(
        kept.front().at_ - stib_call{&run, kept.front().index_}.time());
    for (auto const& call : kept) {
      auto const& stop = run.calls_[call.index_];
      auto* const stop_update = update->add_stop_time_update();
      stop_update->set_stop_sequence(stop.sequence_);
      stop_update->set_stop_id(schedule.schedule_.stop_id(stop.stop_));
      stop_update->mutable_arrival()->set_time(
          std::chrono::round<std::chrono::seconds>(call.at_)
              .time_since_epoch()
              .count());
      published[*call.group_].emplace_back(call.at_, key);
    }
    ++report["trip updates"];
  }
  memory.fetched_ = fetched;
  memory.previous_ = std::move(published);
  return delays;
}

}  // namespace motis
