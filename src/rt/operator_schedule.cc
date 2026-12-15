#include "motis/rt/operator_schedule.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

#include "nigiri/loader/gtfs/stop_seq_number_encoding.h"
#include "nigiri/rt/gtfsrt_resolve_run.h"
#include "nigiri/timetable.h"

namespace motis {
namespace n = nigiri;

operator_schedule::operator_schedule(
    n::timetable const& tt,
    n::source_idx_t const src,
    std::optional<std::string_view> const agency_id)
    : tt_{tt}, src_{src} {
  if (to_idx(src_) >= tt_.route_ids_.size()) {
    return;
  }
  auto const provider = agency_id ? tt_.get_provider_idx(*agency_id, src_)
                                  : n::provider_idx_t::invalid();
  if (agency_id && provider == n::provider_idx_t::invalid()) {
    return;
  }
  auto const& routes = tt_.route_ids_[src_];
  for (auto i = 0U; i != routes.route_id_trips_.size(); ++i) {
    auto const route = n::route_id_idx_t{i};
    if (!agency_id || routes.route_id_provider_[route] == provider) {
      auto const trips = routes.route_id_trips_[route];
      trips_.insert(end(trips_), begin(trips), end(trips));
    }
  }
  for (auto i = 0U; i != tt_.n_locations(); ++i) {
    auto const stop = n::location_idx_t{i};
    if (tt_.locations_.src_[stop] == src_) {
      locations_.push_back(stop);
    }
  }
}

std::string_view operator_schedule::stop_id(
    n::location_idx_t const stop) const {
  return tt_.locations_.ids_[stop].view();
}

std::string_view operator_schedule::stop_name(
    n::location_idx_t const stop) const {
  return tt_.get_default_name(stop);
}

geo::latlng operator_schedule::coordinates(n::location_idx_t const stop) const {
  return tt_.locations_.coordinates_[stop];
}

std::optional<n::location_idx_t> operator_schedule::find_stop(
    std::string_view const id) const {
  return tt_.find(n::location_id{id, src_});
}

std::string_view operator_schedule::route_id(n::trip_idx_t const trip) const {
  return tt_.route_ids_[src_].ids_.get(tt_.trip_route_id_[trip]);
}

std::string_view operator_schedule::route_name(n::trip_idx_t const trip) const {
  return tt_.get_default_translation(
      tt_.route_ids_[src_].route_id_short_names_[tt_.trip_route_id_[trip]]);
}

std::string_view operator_schedule::trip_id(n::trip_idx_t const trip) const {
  return tt_.trip_id_strings_[trip].view();
}

std::optional<unsigned> operator_schedule::direction(
    n::trip_idx_t const trip) const {
  if (!tt_.trip_has_gtfs_direction_id_.test(trip)) {
    return std::nullopt;
  }
  return tt_.trip_direction_id_.test(trip) ? 1U : 0U;
}

std::span<operator_run const> operator_schedule::runs(
    date::sys_days const service_day) {
  if (auto const found = std::ranges::find(days_, service_day, &day_runs::day_);
      found != days_.end()) {
    std::rotate(found, std::next(found), days_.end());
    return days_.back().runs_;
  }
  if (days_.size() == 3U) {
    days_.erase(days_.begin());
  }
  auto day = day_runs{service_day, {}};
  for (auto const trip : trips_) {
    n::rt::resolve_trip(
        service_day, tt_, trip, service_day, std::nullopt,
        [&](n::rt::run const& run, n::trip_idx_t const resolved_trip) {
          auto const transport = run.t_.t_idx_;
          auto const route = tt_.transport_route_[transport];
          auto const stops = tt_.route_location_seq_[route];
          auto const directions = tt_.transport_section_directions_[transport];
          auto const last =
              static_cast<n::stop_idx_t>(run.stop_range_.to_ - 1U);
          auto const destination = n::stop{stops[last]}.location_idx();
          auto const sequences = n::loader::gtfs::stop_seq_number_range{
              std::span{tt_.trip_stop_seq_numbers_[resolved_trip]},
              static_cast<n::stop_idx_t>(run.stop_range_.size())};
          auto const details = tt_.get_gtfs_schedule_details(resolved_trip);
          auto const n_stops = static_cast<std::size_t>(run.stop_range_.size());
          auto const has_seconds = details.seconds_.size() == n_stops;
          auto native = operator_run{
              resolved_trip, run, service_day, details.service_id_, {}};
          native.calls_.reserve(n_stops);
          auto sequence = sequences.begin();
          for (auto i = run.stop_range_.from_; i != run.stop_range_.to_;
               ++i, ++sequence) {
            auto const section =
                i == last ? static_cast<n::stop_idx_t>(i - 1U) : i;
            auto const direction =
                directions.empty()
                    ? n::kEmptyTranslation
                    : directions[directions.size() == 1U ? 0U : section];
            auto const offset =
                static_cast<std::size_t>(i - run.stop_range_.from_);
            auto const seconds = has_seconds ? details.seconds_[offset]
                                             : n::gtfs_event_seconds{};
            auto const event_at = [&](n::event_type const event,
                                      std::uint8_t const value) {
              return date::sys_seconds{tt_.event_time(run.t_, i, event)} +
                     std::chrono::seconds{
                         value == n::gtfs_event_seconds::kMissing ? 0U : value};
            };
            native.calls_.push_back(operator_call{
                .stop_ = n::stop{stops[i]}.location_idx(),
                .sequence_ = *sequence,
                .arrival_ = i == run.stop_range_.from_
                                ? std::nullopt
                                : std::optional{event_at(n::event_type::kArr,
                                                         seconds.arrival_)},
                .departure_ = i == last
                                  ? std::nullopt
                                  : std::optional{event_at(n::event_type::kDep,
                                                           seconds.departure_)},
                .headsign_ = direction == n::kEmptyTranslation
                                 ? tt_.locations_.names_[destination]
                                 : direction});
          }
          day.runs_.push_back(std::move(native));
          return utl::continue_t::kContinue;
        });
  }
  days_.push_back(std::move(day));
  return days_.back().runs_;
}

}  // namespace motis
