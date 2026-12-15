#include "motis/rt/stib_convert.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "nigiri/shapes_storage.h"
#include "fmt/format.h"
#include "geo/latlng.h"
#include "utl/verify.h"

#include "motis/rt/stib_json.h"
#include "motis/rt/stib_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;
namespace rt = transit_realtime;
namespace json = boost::json;
using namespace std::chrono_literals;

struct raw_position {
  std::string stop_;
  std::string terminus_;
  double distance_;
};

struct vehicle {
  raw_position position_;
  std::vector<stib_call> candidates_;

  bool waiting() const {
    return position_.distance_ == 0.0 &&
           std::ranges::all_of(candidates_,
                               [](auto const& c) { return c.index_ == 0U; });
  }
};

struct group_key {
  std::string line_;
  stib_schedule::stop_list termini_;
  std::optional<unsigned> direction_;

  auto operator<=>(group_key const&) const = default;
};

double parse_distance(json::value const& value) {
  if (value.is_null()) {
    return 0.0;
  }
  auto distance = 0.0;
  if (value.is_number()) {
    distance = value.to_number<double>();
  } else {
    auto text = std::string_view{value.as_string()};
    auto const first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
      return 0.0;
    }
    text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1U);
    if (text.starts_with('+')) {
      text.remove_prefix(1U);
    }
    auto const end = text.data() + text.size();
    auto const [last, error] = std::from_chars(text.data(), end, distance);
    utl::verify_silent(last == end && error == std::errc{},
                       "invalid STIB vehicle distance");
  }
  utl::verify_silent(std::isfinite(distance), "invalid STIB vehicle distance");
  return distance;
}

std::vector<raw_position> read_positions(json::value const& record) {
  auto out = std::vector<raw_position>{};
  for (auto const& entry :
       stib_json::list(stib_json::field(record, "vehiclepositions"))) {
    auto stop = stib_json::text(stib_json::field(entry, "pointId"));
    auto terminus = stib_json::text(stib_json::field(entry, "directionId"));
    utl::verify_silent(!stop.empty() && !terminus.empty(),
                       "invalid STIB vehicle stop identity");
    out.push_back(
        {std::move(stop), std::move(terminus),
         parse_distance(stib_json::field(entry, "distanceFromPoint"))});
  }
  return out;
}

std::vector<stib_call> candidate_calls(
    stib_schedule const& schedule,
    stib_schedule::route_span const routes,
    stib_schedule::stop_list const& points,
    stib_schedule::stop_list const& termini) {
  auto candidates = std::vector<stib_call>{};
  for (auto const point : points) {
    auto at_point = std::vector<stib_call>{};
    auto by_run = std::unordered_map<operator_run const*, std::size_t>{};
    auto const last_visit = std::ranges::contains(termini, point);
    for (auto const route : routes) {
      for (auto const& call : schedule.calls(route, point)) {
        if (!termini.empty() &&
            !std::ranges::contains(termini, call.run_->calls_.back().stop_)) {
          continue;
        }
        auto const [it, inserted] =
            by_run.try_emplace(call.run_, at_point.size());
        if (inserted) {
          at_point.push_back(call);
        } else {
          auto& selected = at_point[it->second];
          if (last_visit ? call.index_ > selected.index_
                         : call.index_ < selected.index_) {
            selected = call;
          }
        }
      }
    }
    if (!at_point.empty()) {
      if (!candidates.empty()) {
        // A live stop number identifies several platforms. The trips towards
        // the vehicle's terminus must narrow it down to one of them.
        return {};
      }
      candidates = std::move(at_point);
    }
  }
  return candidates;
}

stib_call const* choose_trip(
    vehicle const& v,
    std::unordered_set<operator_run const*> const& used,
    stib_delays const& delays,
    date::sys_seconds const now) {
  auto const waiting = v.waiting();
  auto const begin = now - (waiting ? 1min : 30min);
  auto const end = now + (waiting ? 30min : 1min);
  auto best = static_cast<stib_call const*>(nullptr);
  auto best_time = date::sys_seconds{};
  for (auto const& candidate : v.candidates_) {
    auto const* run = candidate.run_;
    if (used.contains(run)) {
      continue;
    }
    auto const delay = delays.find({run->trip_, run->service_day_});
    auto const expected =
        candidate.time() + (delay == delays.end() ? 0s : delay->second);
    if (expected >= begin && expected <= end &&
        (best == nullptr ||
         (waiting ? expected < best_time : expected > best_time))) {
      best = &candidate;
      best_time = expected;
    }
  }
  return best;
}

stib_call const& typical_call(stib_schedule const& schedule, vehicle const& v) {
  auto pattern_counts = std::unordered_map<std::size_t, unsigned>{};
  for (auto const& call : v.candidates_) {
    ++pattern_counts[schedule.pattern(*call.run_)];
  }
  return *std::ranges::max_element(v.candidates_, {}, [&](auto const& c) {
    return pattern_counts.at(schedule.pattern(*c.run_));
  });
}

struct mapped_position {
  geo::latlng coordinates_;
  std::optional<double> bearing_;
};

mapped_position walk(std::span<geo::latlng const> const leg, double metres) {
  auto bearing = std::optional<double>{};
  for (auto i = std::size_t{1U}; i < leg.size(); ++i) {
    auto const from = leg[i - 1U];
    auto const to = leg[i];
    auto const length = geo::distance(from, to);
    if (length <= 0.0) {
      continue;
    }
    bearing = geo::bearing(from, to);
    if (metres < length) {
      auto const fraction = metres / length;
      return {{std::lerp(from.lat_, to.lat_, fraction),
               std::lerp(from.lng_, to.lng_, fraction)},
              bearing};
    }
    metres -= length;
  }
  return {leg.back(), bearing};
}

mapped_position locate_vehicle(operator_schedule const& schedule,
                               n::shapes_storage const* shapes,
                               stib_call const& at,
                               double const distance) {
  auto const& run = *at.run_;
  auto const has_next = at.index_ + 1U < run.calls_.size();
  if (run.calls_.size() == 1U) {
    return {schedule.coordinates(run.calls_.front().stop_), std::nullopt};
  }
  auto const start =
      static_cast<n::stop_idx_t>(has_next ? at.index_ : at.index_ - 1U);
  auto const end = static_cast<n::stop_idx_t>(start + 2U);
  auto const fallback =
      std::array{schedule.coordinates(run.calls_[start].stop_),
                 schedule.coordinates(run.calls_[start + 1U].stop_)};
  auto const leg = shapes == nullptr
                       ? std::span<geo::latlng const>{}
                       : shapes->get_shape(run.trip_, n::interval{start, end});
  auto const metres = has_next ? std::max(0.0, distance)
                               : std::numeric_limits<double>::infinity();
  if (leg.size() >= 2U) {
    auto const location = walk(leg, metres);
    if (location.bearing_) {
      return location;
    }
  }
  return walk(fallback, metres);
}

void add_position(stib_schedule const& schedule,
                  n::shapes_storage const* shapes,
                  vehicle const& v,
                  std::string_view const line,
                  stib_call const& call,
                  bool const trip_known,
                  date::sys_seconds const now,
                  std::unordered_map<std::string, unsigned>& ids,
                  rt::FeedMessage& feed) {
  auto const& timetable = schedule.schedule_;
  auto const& run = *call.run_;
  auto const trip_id = timetable.trip_id(run.trip_);
  auto id =
      fmt::format("stib-{}-{}", line, trip_known ? trip_id : v.position_.stop_);
  if (auto const copies = ++ids[id]; copies > 1U) {
    id = fmt::format("{}-{}", id, copies);
  }
  auto const location =
      locate_vehicle(timetable, shapes, call, v.position_.distance_);
  auto* const entity = feed.add_entity();
  entity->set_id(id);
  auto* const position = entity->mutable_vehicle();
  position->mutable_vehicle()->set_id(id);
  position->mutable_vehicle()->set_label(line);
  auto* const descriptor = position->mutable_trip();
  descriptor->set_route_id(timetable.route_id(run.trip_));
  if (trip_known) {
    descriptor->set_trip_id(trip_id);
    descriptor->set_start_date(date::format("%Y%m%d", run.service_day_));
  } else if (auto const direction = timetable.direction(run.trip_); direction) {
    descriptor->set_direction_id(*direction);
  }
  auto* const coordinates = position->mutable_position();
  coordinates->set_latitude(static_cast<float>(location.coordinates_.lat_));
  coordinates->set_longitude(static_cast<float>(location.coordinates_.lng_));
  if (location.bearing_) {
    coordinates->set_bearing(static_cast<float>(*location.bearing_));
  }
  auto const stopped =
      v.position_.distance_ == 0.0 || call.index_ + 1U >= run.calls_.size();
  auto const& stop = run.calls_[stopped ? call.index_ : call.index_ + 1U];
  position->set_current_status(stopped ? rt::VehiclePosition::STOPPED_AT
                                       : rt::VehiclePosition::IN_TRANSIT_TO);
  position->set_stop_id(timetable.stop_id(stop.stop_));
  if (trip_known) {
    position->set_current_stop_sequence(stop.sequence_);
  }
  position->set_timestamp(now.time_since_epoch().count());
}

}  // namespace

void stib_positions(stib_schedule const& schedule,
                    n::shapes_storage const* shapes,
                    json::array const& records,
                    date::sys_seconds const now,
                    stib_delays const& delays,
                    rt::FeedMessage& feed) {
  auto groups = std::map<group_key, std::vector<vehicle>>{};
  for (auto const& record : records) {
    auto const line = stib_json::text(stib_json::field(record, "lineid"));
    auto const routes = schedule.routes(line);
    if (routes.empty()) {
      continue;
    }
    auto entries = std::vector<raw_position>{};
    try {
      entries = read_positions(record);
    } catch (std::exception const&) {
      continue;
    }
    for (auto& entry : entries) {
      auto const points = schedule.served_platforms(entry.stop_, routes);
      auto const terminus = schedule.resolve_stop(entry.terminus_, routes);
      auto termini = terminus ? stib_schedule::stop_list{*terminus}
                              : schedule.platforms(entry.terminus_);
      auto candidates = candidate_calls(schedule, routes, points, termini);
      if (candidates.empty()) {
        continue;
      }
      auto direction = std::optional<unsigned>{};
      if (termini.empty()) {
        direction =
            schedule.schedule_.direction(candidates.front().run_->trip_);
        if (std::ranges::any_of(candidates, [&](auto const& call) {
              return schedule.schedule_.direction(call.run_->trip_) !=
                     direction;
            })) {
          continue;
        }
      }
      std::ranges::sort(termini);
      groups[{line, std::move(termini), direction}].push_back(
          {std::move(entry), std::move(candidates)});
    }
  }

  auto ids = std::unordered_map<std::string, unsigned>{};
  for (auto& [group, vehicles] : groups) {
    auto used = std::unordered_set<operator_run const*>{};
    // Let moving vehicles claim trips before vehicles waiting at their first
    // stop.
    std::ranges::stable_sort(vehicles, {}, [](auto const& v) {
      return std::tuple{v.waiting(), v.candidates_.front().index_,
                        v.position_.distance_};
    });
    for (auto const& v : vehicles) {
      auto const* call = choose_trip(v, used, delays, now);
      if (call != nullptr) {
        used.insert(call->run_);
      }
      add_position(schedule, shapes, v, group.line_,
                   call != nullptr ? *call : typical_call(schedule, v),
                   call != nullptr, now, ids, feed);
    }
  }
}

}  // namespace motis
