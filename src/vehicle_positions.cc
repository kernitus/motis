#include "motis/vehicle_positions.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#include "geo/latlng.h"
#include "gtfsrt/gtfs-realtime.pb.h"

#include "nigiri/loader/gtfs/stop_seq_number_encoding.h"
#include "nigiri/rt/gtfsrt_resolve_run.h"
#include "nigiri/rt/rt_timetable.h"

#include "osr/lookup.h"
#include "osr/ways.h"

#include "motis/tag_lookup.h"

namespace n = nigiri;
namespace gtfs = transit_realtime;

using namespace std::chrono_literals;

namespace motis {
namespace {

constexpr auto kRetention = 30min;
constexpr auto kClockSkew = 60s;
constexpr auto kNearbyStopDistance = 150.0;
constexpr auto kNearbyStreetDistance = 50.0;

// Changing predicted times needs a stricter freshness than display.
constexpr auto kSightingFreshness = 180s;
constexpr auto kAtStopDistance = 100.0;
constexpr auto kContradiction = 5min;
constexpr auto kRecentSightings = std::size_t{4U};
// Bounds how long a prediction far in the future can keep a correction.
constexpr auto kMaxOverrun = n::i32_minutes{24h};

std::optional<std::string> nearby_street(osr::ways const& ways,
                                         osr::lookup const& lookup,
                                         geo::latlng const& position) {
  auto closest = kNearbyStreetDistance;
  auto closest_way = osr::way_idx_t::invalid();
  lookup.find(
      geo::box{position, kNearbyStreetDistance}, [&](osr::way_idx_t const way) {
        auto const label = ways.way_names_[way];
        auto const& properties = ways.r_->way_properties_[way];
        if (label == osr::string_idx_t::invalid() ||
            ways.strings_[label].view().empty() ||
            ways.way_polylines_[way].size() < 2U ||
            (!properties.is_car_accessible() &&
             !properties.is_bus_accessible()) ||
            properties.is_parking() || properties.is_elevator() ||
            properties.is_platform_) {
          return;
        }
        auto const distance =
            geo::distance(position, lookup.project(way, position));
        if (distance < closest || (distance == closest && way < closest_way &&
                                   closest_way != osr::way_idx_t::invalid())) {
          closest = distance;
          closest_way = way;
        }
      });
  if (closest_way == osr::way_idx_t::invalid()) {
    return std::nullopt;
  }
  return std::string{ways.strings_[ways.way_names_[closest_way]].view()};
}

date::sys_seconds timestamp(std::uint64_t const seconds) {
  // Keep the value within the range of civil dates supported by date::year.
  constexpr auto kLast = 253402300799ULL;  // 9999-12-31 23:59:59 UTC
  return seconds == 0U || seconds > kLast
             ? date::sys_seconds{}
             : date::sys_seconds{std::chrono::seconds{seconds}};
}

bool valid_at(date::sys_seconds const observed, date::sys_seconds const now) {
  return observed != date::sys_seconds{} && observed <= now + kClockSkew &&
         observed > now - kRetention;
}

struct trip_instance {
  n::rt::run run_;
  n::trip_idx_t trip_;
};

std::optional<trip_instance> resolve_vehicle_trip(
    n::timetable const& tt,
    n::rt_timetable const& rtt,
    n::source_idx_t const source,
    gtfs::TripDescriptor const& trip,
    date::sys_seconds const observed) {
  auto const date_specified = !trip.start_date().empty();
  auto const has_id = !trip.trip_id().empty();
  if ((!has_id && !(trip.has_route_id() && trip.has_direction_id() &&
                    date_specified && trip.has_start_time())) ||
      (trip.has_direction_id() && trip.direction_id() > 1U)) {
    return std::nullopt;
  }
  auto start_time = std::optional<n::duration_t>{};
  if (trip.has_start_time()) {
    auto const& value = trip.start_time();
    auto const sep = value.find(':');
    auto const is_digit = [](char c) { return c >= '0' && c <= '9'; };
    if (sep == std::string::npos || sep == 0U || sep > 2U ||
        value.size() != sep + 6U || value[sep + 3U] != ':' ||
        !std::ranges::all_of(std::string_view{value}.substr(0, sep),
                             is_digit) ||
        !std::ranges::all_of(std::string_view{value}.substr(sep + 1U, 2U),
                             is_digit) ||
        !std::ranges::all_of(std::string_view{value}.substr(sep + 4U, 2U),
                             is_digit) ||
        value[sep + 1U] > '5' || value[sep + 4U] > '5') {
      return std::nullopt;
    }
    start_time = n::loader::gtfs::hhmm_to_min(value);
  }
  auto service_date = std::optional<date::sys_days>{};
  if (date_specified) {
    auto const& value = trip.start_date();
    auto yyyymmdd = 0U;
    auto const [end, error] =
        std::from_chars(value.data(), value.data() + value.size(), yyyymmdd);
    auto const day = date::year_month_day{
        date::year{static_cast<int>(yyyymmdd / 10000U)},
        date::month{(yyyymmdd / 100U) % 100U}, date::day{yyyymmdd % 100U}};
    if (value.size() != 8U || error != std::errc{} ||
        end != value.data() + value.size() || !day.ok()) {
      return std::nullopt;
    }
    service_date = date::sys_days{day};
  }

  auto const observed_day = date::floor<date::days>(observed);
  auto selected = std::optional<trip_instance>{};
  auto ambiguous = false;
  auto const candidate = [&](n::rt::run run, n::trip_idx_t const static_trip) {
    n::rt::resolve_rt(rtt, run, trip.trip_id(), source);
    if (!run.valid() || run.stop_range_.size() < 2) {
      return utl::continue_t::kContinue;
    }
    auto const fr = n::rt::frun{tt, &rtt, run};
    if (run.stop_range_.to_ > fr.size()) {
      return utl::continue_t::kContinue;
    }
    auto const first = fr[0U];
    auto const last =
        fr[static_cast<n::stop_idx_t>(run.stop_range_.size() - 1U)];
    auto const departure = first.time(n::event_type::kDep);
    auto const known_direction =
        run.is_scheduled() ? tt.trip_has_gtfs_direction_id_.test(static_trip)
                           : rtt.rt_transport_has_direction_id_.test(run.rt_);
    if (fr.is_cancelled() ||
        (trip.has_route_id() &&
         trip.route_id() != first.get_route_id(n::event_type::kDep)) ||
        (trip.has_direction_id() &&
         (known_direction
              ? trip.direction_id() !=
                    to_idx(first.get_direction_id(n::event_type::kDep))
              : !has_id))) {
      return utl::continue_t::kContinue;
    }
    if (!date_specified || !run.is_scheduled()) {
      // When the service date is absent, consider only runs operating around
      // the observation, including services whose timetable day spans midnight.
      if (observed + kRetention < departure ||
          observed - kRetention > last.time(n::event_type::kArr)) {
        return utl::continue_t::kContinue;
      }
    }
    if (!run.is_scheduled() && service_date) {
      auto const tz_idx = first.get_tz(n::event_type::kDep);
      if (tz_idx == n::timezone_idx_t::invalid()) {
        return utl::continue_t::kContinue;
      }
      auto const local = n::to_local_time(tt.timezones_.at(tz_idx), departure);
      auto const days =
          local.time_since_epoch() - service_date->time_since_epoch();
      if (start_time ? days != *start_time : days < 0min || days >= 24h) {
        return utl::continue_t::kContinue;
      }
    }
    if (selected.has_value() &&
        (selected->run_ != run || selected->trip_ != static_trip)) {
      ambiguous = true;
      return utl::continue_t::kBreak;
    }
    selected = trip_instance{run, static_trip};
    return utl::continue_t::kContinue;
  };

  auto const relationship = trip.schedule_relationship();
  if (relationship == gtfs::TripDescriptor::ADDED ||
      relationship == gtfs::TripDescriptor::NEW) {
    if (has_id) {
      candidate({}, n::trip_idx_t::invalid());
    }
  } else if (relationship == gtfs::TripDescriptor::SCHEDULED ||
             relationship == gtfs::TripDescriptor::UNSCHEDULED) {
    if (service_date) {
      if (has_id) {
        n::rt::resolve_static_trip_id(observed_day, tt, source, trip.trip_id(),
                                      service_date, start_time, candidate);
      } else {
        n::rt::resolve_static_route(
            observed_day, tt, source, trip.route_id(),
            n::direction_id_t{static_cast<std::uint8_t>(trip.direction_id())},
            *service_date, *start_time, candidate);
      }
    } else {
      for (auto offset = -1; offset <= 1 && !ambiguous; ++offset) {
        n::rt::resolve_static_trip_id(observed_day + date::days{offset}, tt,
                                      source, trip.trip_id(), std::nullopt,
                                      start_time, candidate);
      }
    }
  }
  if (ambiguous) {
    return std::nullopt;
  }
  return selected;
}

struct report {
  gtfs::VehiclePosition position_;
  date::sys_seconds observed_;
};

struct feed {
  n::source_idx_t source_;
  bool is_gtfsrt_;
  date::sys_seconds as_of_;
  std::unordered_map<std::string, report> reports_;
};

// Without a live clock (replay), the newest feed time stands in for it.
date::sys_seconds current_time(
    std::unordered_map<std::uint32_t, feed> const& feeds,
    std::optional<date::sys_seconds> const live_time) {
  auto now = live_time.value_or(date::sys_seconds{});
  if (!live_time) {
    for (auto const& [_, f] : feeds) {
      now = std::max(now, f.as_of_);
    }
  }
  return now;
}

auto assignment(gtfs::TripDescriptor const& trip) {
  return std::tie(trip.trip_id(), trip.start_date(), trip.start_time(),
                  trip.route_id());
}

api::VehiclePosition to_response(n::timetable const& tt,
                                 n::rt_timetable const& rtt,
                                 tag_lookup const& tags,
                                 trip_instance const& trip,
                                 report const& r,
                                 osr::ways const* ways,
                                 osr::lookup const* lookup) {
  auto const& v = r.position_;
  auto const position =
      geo::latlng{v.position().latitude(), v.position().longitude()};
  auto response =
      api::VehiclePosition{.lat_ = position.lat(), .lon_ = position.lng()};
  // The generic date-time constructor rounds to minutes for timetable times.
  response.observedAt_.time_ = r.observed_;
  auto nearby_distance = kNearbyStopDistance;
  auto const fr = n::rt::frun{tt, &rtt, trip.run_};
  auto const n_stops = static_cast<n::stop_idx_t>(trip.run_.stop_range_.size());
  auto const stop_sequences = n::loader::gtfs::stop_seq_number_range{
      trip.run_.is_scheduled()
          ? std::span{tt.trip_stop_seq_numbers_[trip.trip_]}
          : std::span<n::stop_idx_t const>{},
      n_stops};
  auto seq = stop_sequences.begin();
  for (auto i = n::stop_idx_t{}; i < n_stops; ++i, ++seq) {
    auto const stop = fr[i];
    auto const location = stop.get_location_idx();
    auto const near =
        geo::distance(position, tt.locations_.coordinates_[location]);
    if (near < nearby_distance) {
      nearby_distance = near;
      response.nearbyStopName_ = std::string{stop.name({})};
    }
    auto const stop_id_matches =
        v.has_stop_id() && v.stop_id() == stop.get_location_id();
    auto const sequence_matches = v.has_current_stop_sequence() &&
                                  trip.run_.is_scheduled() &&
                                  v.current_stop_sequence() == *seq;
    if (stop_id_matches || (!v.has_stop_id() && sequence_matches)) {
      response.stopId_ = tags.id(tt, location);
      response.stopName_ = std::string{stop.name({})};
    }
  }
  if (!response.nearbyStopName_ && ways != nullptr && lookup != nullptr) {
    response.nearbyStreetName_ = nearby_street(*ways, *lookup, position);
  }
  if (v.has_current_stop_sequence()) {
    response.stopSequence_ = v.current_stop_sequence();
    switch (v.current_status()) {
      case gtfs::VehiclePosition::INCOMING_AT:
        response.status_ = api::statusEnum::INCOMING_AT;
        break;
      case gtfs::VehiclePosition::STOPPED_AT:
        response.status_ = api::statusEnum::STOPPED_AT;
        break;
      case gtfs::VehiclePosition::IN_TRANSIT_TO:
        response.status_ = api::statusEnum::IN_TRANSIT_TO;
        break;
      default: break;
    }
  }
  return response;
}

// A report of a vehicle at one or more stops of its run.
struct sighting {
  geo::latlng position_;
  date::sys_seconds observed_;
  // The visits within reach, counted from the first stop of the run. A run can
  // pass the same place more than once.
  std::vector<n::stop_idx_t> visits_;
};

// What is known about the vehicle that serves a scheduled run.
struct vehicle_track {
  std::pair<std::uint32_t, std::string> vehicle_;  // feed, vehicle ID
  date::sys_seconds reported_{};
  std::vector<sighting> recent_{};
  // The latest sighting that an earlier one confirms, with the confirmed visits
  // only. A single sighting does not tell where a vehicle is on its run: it can
  // be near a stop that it serves later or on the way back. While the vehicle
  // stays there, `place_` holds its latest report and `arrived_` the time of
  // the first one.
  sighting place_{};
  date::sys_seconds arrived_{};
  bool is_at_place_{false};
  // Whether the predictions of this run are being replaced, because of its own
  // vehicle or because of the vehicle on a later run of the transport.
  bool is_corrected_{false};
  bool is_ended_{false};
  // The latest end of the run by any prediction or correction.
  n::unixtime_t end_{};
};

// Ordered, so that the runs that share a transport follow each other. The keys
// hold no real-time transport, as that changes with every update.
using vehicle_tracks_t = std::map<n::rt::run, vehicle_track>;

// The events of a run are its first departure, followed by the arrival and the
// departure at each further stop, and the arrival at its last stop.
std::vector<n::unixtime_t> scheduled_times(n::timetable const& tt,
                                           n::rt::run const& run) {
  auto times = std::vector<n::unixtime_t>(2U * run.stop_range_.size() - 2U);
  for (auto i = 0U; i != times.size(); ++i) {
    times[i] = tt.event_time(
        run.t_,
        static_cast<n::stop_idx_t>(run.stop_range_.from_ + (i + 1U) / 2U),
        i % 2U == 0U ? n::event_type::kDep : n::event_type::kArr);
  }
  return times;
}

n::unixtime_t scheduled_end(n::timetable const& tt, n::rt::run const& run) {
  return tt.event_time(run.t_,
                       static_cast<n::stop_idx_t>(run.stop_range_.to_ - 1U),
                       n::event_type::kArr);
}

// The delay of a vehicle seen at a visit, relative to the scheduled arrival or,
// at the first stop, departure.
std::chrono::seconds delay_at(n::timetable const& tt,
                              n::rt::run const& run,
                              n::stop_idx_t const visit,
                              date::sys_seconds const observed) {
  return observed -
         tt.event_time(
             run.t_, static_cast<n::stop_idx_t>(run.stop_range_.from_ + visit),
             visit == 0U ? n::event_type::kDep : n::event_type::kArr);
}

// The delay after a vehicle was last seen at a visit: from the departure there
// on or, at the last stop, from the arrival. A vehicle does not depart early,
// and a scheduled wait is not a delay.
n::i32_minutes delay_after(n::timetable const& tt,
                           n::rt::run const& run,
                           n::stop_idx_t const visit,
                           date::sys_seconds const observed) {
  auto const scheduled = tt.event_time(
      run.t_, static_cast<n::stop_idx_t>(run.stop_range_.from_ + visit),
      visit + 1 == run.stop_range_.size() ? n::event_type::kArr
                                          : n::event_type::kDep);
  return std::max(date::floor<n::i32_minutes>(observed - scheduled),
                  n::i32_minutes{0});
}

bool is_contradicted(n::unixtime_t const predicted,
                     date::sys_seconds const observed) {
  return predicted > observed + kContradiction;
}

void drop_finished(n::timetable const& tt,
                   date::sys_seconds const now,
                   vehicle_tracks_t& tracks) {
  std::erase_if(tracks, [&](auto const& entry) {
    return now > std::min(entry.second.end_,
                          scheduled_end(tt, entry.first) + kMaxOverrun);
  });
}

void track(n::timetable const& tt,
           n::rt_timetable const& rtt,
           n::rt::run const& reported_run,
           std::uint32_t const feed_id,
           report const& r,
           vehicle_tracks_t& tracks) {
  auto const run = n::rt::run{.t_ = reported_run.t_,
                              .stop_range_ = reported_run.stop_range_};
  auto const fr = n::rt::frun{tt, &rtt, run};
  auto const n_stops = static_cast<n::stop_idx_t>(run.stop_range_.size());
  auto const vehicle = std::pair{feed_id, r.position_.vehicle().id()};
  auto& t =
      tracks.try_emplace(run, vehicle_track{.vehicle_ = vehicle}).first->second;
  if (t.vehicle_ != vehicle) {
    t = vehicle_track{.vehicle_ = vehicle, .end_ = t.end_};
  }
  t.reported_ = r.observed_;
  t.end_ = std::max(t.end_, fr[static_cast<n::stop_idx_t>(n_stops - 1U)].time(
                                n::event_type::kArr));

  // Two reports without a vehicle ID can come from different vehicles. They
  // only show that a vehicle serves the run, possibly not the one known before.
  if (vehicle.second.empty()) {
    return;
  }

  // Until the run starts, its vehicle may pass any of its stops on the way to
  // the first one, or still be finishing an earlier trip.
  if (delay_at(tt, run, 0U, r.observed_) < 0s ||
      (!t.recent_.empty() && r.observed_ <= t.recent_.back().observed_)) {
    return;
  }
  auto seen = sighting{
      {r.position_.position().latitude(), r.position_.position().longitude()},
      r.observed_,
      {}};
  for (auto i = n::stop_idx_t{0U}; i != n_stops; ++i) {
    if (geo::distance(seen.position_, fr[i].pos()) <= kAtStopDistance) {
      seen.visits_.push_back(i);
    }
  }
  // Once the vehicle has left, it can pass the same stop on a later visit.
  t.is_at_place_ =
      t.is_at_place_ &&
      std::ranges::contains(seen.visits_, t.place_.visits_.front());
  if (seen.visits_.empty()) {
    return;
  }

  // An earlier sighting confirms a visit if the vehicle has since moved there
  // from an earlier visit at the pace of the schedule.
  auto const has_moved = [&](sighting const& from) {
    return geo::distance(from.position_, seen.position_) > kAtStopDistance;
  };
  auto place = seen;
  std::erase_if(place.visits_, [&](n::stop_idx_t const to) {
    return std::ranges::none_of(t.recent_, [&](sighting const& earlier) {
      return has_moved(earlier) &&
             std::ranges::any_of(
                 earlier.visits_, [&](n::stop_idx_t const from) {
                   return from < to &&
                          std::chrono::abs(
                              delay_at(tt, run, to, seen.observed_) -
                              delay_at(tt, run, from, earlier.observed_)) <=
                              kContradiction;
                 });
    });
  });
  if (t.is_at_place_ && (place.visits_.empty() ||
                         place.visits_.front() == t.place_.visits_.front())) {
    // The vehicle has not departed yet. At the last stop, it has arrived.
    if (t.place_.visits_.front() + 1 != n_stops) {
      t.place_.observed_ = seen.observed_;
    }
  } else if (!place.visits_.empty()) {
    t.place_ = std::move(place);
    t.arrived_ = seen.observed_;
    t.is_at_place_ = true;
  }
  if (!t.place_.visits_.empty()) {
    t.end_ = std::max(t.end_, scheduled_end(tt, run) +
                                  delay_after(tt, run, t.place_.visits_.front(),
                                              t.place_.observed_));
  }
  if (!t.recent_.empty() && !has_moved(t.recent_.back())) {
    t.recent_.pop_back();
  } else if (t.recent_.size() == kRecentSightings) {
    t.recent_.erase(begin(t.recent_));
  }
  t.recent_.push_back(std::move(seen));
}

// Returns the run that nigiri applies a trip update to. A trip without a start
// date runs on the day around the message time on which it operates closest to
// it. Keep this in line with guess_start_date in nigiri's gtfsrt_update.cc.
std::optional<trip_instance> resolve_updated_trip(
    n::timetable const& tt,
    n::source_idx_t const source,
    gtfs::TripDescriptor const& trip,
    date::sys_seconds const message_time) {
  auto const today = date::floor<date::days>(message_time);
  auto const now = date::floor<n::i32_minutes>(message_time);
  auto closest = n::i32_minutes{12h};
  auto best = std::vector<trip_instance>{};
  for (auto const offset : {0, -1, 1}) {
    auto gap = n::i32_minutes::max();
    auto runs = std::vector<trip_instance>{};
    n::rt::resolve_static(
        today + date::days{offset}, tt, source, trip,
        [&](n::rt::run const& run, n::trip_idx_t const trip_idx) {
          if (run.stop_range_.size() < 2) {
            return utl::continue_t::kContinue;
          }
          auto const times = scheduled_times(tt, run);
          gap = std::min(gap, std::max({times.front() - now, now - times.back(),
                                        n::i32_minutes{0}}));
          runs.push_back({run, trip_idx});
          return utl::continue_t::kContinue;
        });
    if (trip.has_start_date()) {
      best = std::move(runs);
      break;
    }
    if (gap < closest) {
      closest = gap;
      best = std::move(runs);
    }
  }
  return best.size() == 1U ? std::optional{best.front()} : std::nullopt;
}

struct stop_update {
  n::stop_idx_t stop_sequence_;
  gtfs::TripUpdate_StopTimeUpdate const* update_{nullptr};
};

// Assigns the updates to the stops of the run. Keep this in line with
// update_run in nigiri's gtfsrt_update.cc.
std::vector<stop_update> match_stops(n::timetable const& tt,
                                     trip_instance const& trip,
                                     gtfs::TripUpdate const& trip_update) {
  auto const& run = trip.run_;
  auto const n_stops = static_cast<n::stop_idx_t>(run.stop_range_.size());
  auto const location_seq =
      tt.route_location_seq_[tt.transport_route_[run.t_.t_idx_]];
  auto seq =
      n::loader::gtfs::stop_seq_number_range{
          std::span{tt.trip_stop_seq_numbers_[trip.trip_]}, n_stops}
          .begin();
  auto stops = std::vector<stop_update>{};
  auto ids = std::vector<std::string_view>{};
  for (auto const stop : run.stop_range_) {
    stops.push_back({*seq});
    ids.push_back(
        tt.locations_.ids_[tt.base(n::stop{location_seq[stop]}.location_idx())]
            .view());
    ++seq;
  }

  auto const& updates = trip_update.stop_time_update();
  auto it = updates.begin();
  for (auto i = 0U; i != stops.size(); ++i) {
    for (; it != updates.end(); ++it) {
      auto const next = std::next(it);
      if (next != updates.end() &&
          it->schedule_relationship() ==
              gtfs::TripUpdate_StopTimeUpdate::SKIPPED &&
          next->schedule_relationship() ==
              gtfs::TripUpdate_StopTimeUpdate::SCHEDULED &&
          it->has_stop_sequence() && next->has_stop_sequence() &&
          it->stop_sequence() == next->stop_sequence()) {
        continue;
      }
      auto const use_id =
          it->has_stop_id() &&
          (!it->has_stop_sequence() ||
           std::count(begin(ids) + i, end(ids), it->stop_id()) < 2);
      auto match = i;
      while (match != stops.size() &&
             !(it->has_stop_sequence() &&
               it->stop_sequence() == stops[match].stop_sequence_) &&
             !(use_id && it->stop_id() == ids[match])) {
        ++match;
      }
      if (match == i) {
        stops[i].update_ = &*it++;
      }
      if (match != stops.size()) {
        break;
      }
    }
  }
  return stops;
}

// Returns the event times that nigiri would derive from the updates if the run
// had its transport to itself, or nothing if they contain no prediction. Keep
// this in line with update_run in nigiri's gtfsrt_update.cc.
std::vector<n::unixtime_t> predicted_times(
    n::rt::run const& run,
    std::vector<n::unixtime_t> const& scheduled,
    std::vector<stop_update> const& stops) {
  auto times = scheduled;
  auto delay = std::optional<n::i32_minutes>{};
  auto has_prediction = false;
  auto const predict = [&](std::size_t const i,
                           gtfs::TripUpdate_StopTimeEvent const* event) {
    auto const earliest = i == 0U ? n::unixtime_t{} : times[i - 1U];
    if (event != nullptr && event->has_time()) {
      times[i] = std::max(earliest, n::unixtime_t{duration_cast<n::i32_minutes>(
                                        std::chrono::seconds{event->time()})});
      delay = times[i] - scheduled[i];
      has_prediction = true;
      return;
    }
    if (event != nullptr && event->has_delay()) {
      delay =
          duration_cast<n::i32_minutes>(std::chrono::seconds{event->delay()});
    }
    if (delay) {
      has_prediction = true;
      times[i] = std::max(earliest, scheduled[i] + *delay);
    }
  };
  for (auto i = 0U; i != stops.size(); ++i) {
    auto const* update = stops[i].update_;
    if (update != nullptr && update->schedule_relationship() ==
                                 gtfs::TripUpdate_StopTimeUpdate::NO_DATA) {
      update = nullptr;
      delay.reset();
    }
    auto const* arrival = update != nullptr && update->has_arrival()
                              ? &update->arrival()
                              : nullptr;
    auto const* departure = update != nullptr && update->has_departure()
                                ? &update->departure()
                                : nullptr;
    if (i != 0U) {
      predict(2U * i - 1U, arrival);
    } else if (departure == nullptr && run.stop_range_.from_ == 0U) {
      departure = arrival;
    }
    if (i + 1U != stops.size()) {
      predict(2U * i, departure);
    }
  }
  for (auto i = 1U; i != times.size(); ++i) {
    times[i] = std::max(times[i], times[i - 1U]);
  }
  return has_prediction ? times : std::vector<n::unixtime_t>{};
}

// Replaces the times of a trip update that the vehicles contradict. Returns
// whether it did.
bool replace_prediction(n::timetable const& tt,
                        trip_instance const& trip,
                        gtfs::TripUpdate& trip_update,
                        date::sys_seconds const now,
                        vehicle_tracks_t& tracks) {
  auto const& run = trip.run_;
  auto const it = tracks.find(run);
  auto* own = it == tracks.end() ? nullptr : &it->second;
  auto later = tracks.upper_bound(run);
  auto const is_same_transport = [&] {
    return later != tracks.end() && later->first.t_ == run.t_;
  };
  if (own == nullptr && !is_same_transport()) {
    return false;
  }

  auto const scheduled = scheduled_times(tt, run);
  auto const stops = match_stops(tt, trip, trip_update);
  auto const predicted = predicted_times(run, scheduled, stops);
  if (predicted.empty()) {
    return false;
  }
  auto const last = scheduled.size() - 1U;
  auto end = predicted[last];
  // The delays up to the arrival at the visit where the vehicle was seen, and
  // from the departure there on.
  auto visit = n::stop_idx_t{0U};
  auto delay_before = n::i32_minutes{0};
  auto delay_from_visit = std::optional<n::i32_minutes>{};
  auto const delay_of = [&](std::size_t const i) {
    return i < 2U * visit ? delay_before : *delay_from_visit;
  };
  auto const is_fresh = [&](date::sys_seconds const observed) {
    return observed >= now - kSightingFreshness;
  };

  // A replacement starts from a recent place only, as the vehicle can have been
  // held up since. It goes on until a prediction or a newer place agrees.
  if (own != nullptr) {
    auto const& place = own->place_;
    own->end_ = std::max(own->end_, end);
    own->is_corrected_ =
        !place.visits_.empty() &&
        (own->is_corrected_ || is_fresh(place.observed_)) &&
        std::ranges::all_of(place.visits_, [&](n::stop_idx_t const v) {
          // The arrival, as the vehicle can wait there. No place is at the
          // first stop.
          return is_contradicted(predicted[2U * v - 1U], place.observed_);
        });
    if (own->is_corrected_) {
      // If several visits fit, the earliest one takes the fewest stops away.
      // Rounding down puts the arrival there, and every event before it, no
      // later than the observation.
      visit = place.visits_.front();
      delay_before =
          date::floor<n::i32_minutes>(delay_at(tt, run, visit, own->arrived_));
      delay_from_visit = delay_after(tt, run, visit, place.observed_);
      end = scheduled[last] + delay_of(last);
    }
  }

  // A vehicle on a later trip of the transport has finished this one, unless
  // another vehicle serves it. Left in place, a later end would raise the times
  // of that trip. How long the vehicle stays at its place there does not
  // matter.
  auto const was_ended = own != nullptr && own->is_ended_;
  auto is_ended = false;
  for (; is_same_transport(); ++later) {
    auto& next = later->second;
    auto const& place = next.place_;
    if (place.visits_.empty() || !(was_ended || is_fresh(place.observed_)) ||
        (own != nullptr && is_fresh(own->reported_) &&
         (own->vehicle_ != next.vehicle_ ||
          own->reported_ > place.observed_)) ||
        !is_contradicted(end, next.arrived_)) {
      continue;
    }
    is_ended = true;
    next.end_ = std::max(next.end_, predicted[last]);
    visit = 0U;
    delay_from_visit =
        delay_after(tt, later->first, place.visits_.front(), next.arrived_);
    end = scheduled[last] + delay_of(last);
    if (own == nullptr) {
      own = &tracks
                 .emplace(run, vehicle_track{.vehicle_ = next.vehicle_,
                                             .end_ = predicted[last]})
                 .first->second;
    }
  }
  if (own != nullptr) {
    own->is_ended_ = is_ended;
  }
  if (!delay_from_visit) {
    return false;
  }

  auto replaced =
      google::protobuf::RepeatedPtrField<gtfs::TripUpdate_StopTimeUpdate>{};
  for (auto i = 0U; i != stops.size(); ++i) {
    // nigiri propagates the delay to the stops without an update.
    if (stops[i].update_ == nullptr && i != 0U && i != visit) {
      continue;
    }
    auto& update = *replaced.Add();
    if (stops[i].update_ != nullptr) {
      update = *stops[i].update_;
    }
    update.set_stop_sequence(stops[i].stop_sequence_);
    update.clear_arrival();
    update.clear_departure();
    if (update.schedule_relationship() ==
        gtfs::TripUpdate_StopTimeUpdate::NO_DATA) {
      update.clear_schedule_relationship();
    }
    auto const seconds_at = [&](std::size_t const event) {
      return static_cast<std::int32_t>(
          std::chrono::seconds{delay_of(event)}.count());
    };
    if (i != 0U) {
      update.mutable_arrival()->set_delay(seconds_at(2U * i - 1U));
    }
    if (2U * i < last) {
      update.mutable_departure()->set_delay(seconds_at(2U * i));
    }
  }
  trip_update.mutable_stop_time_update()->Swap(&replaced);
  return true;
}

}  // namespace

struct vehicle_position_updates::state {
  std::unordered_map<std::uint32_t, feed> feeds_;
  vehicle_tracks_t tracks_;
};

vehicle_position_updates::vehicle_position_updates()
    : state_{std::make_unique<state>()} {}
vehicle_position_updates::~vehicle_position_updates() = default;

void vehicle_position_updates::apply(
    n::source_idx_t const source,
    std::uint32_t const feed_id,
    gtfs::FeedMessage const& message,
    std::optional<date::sys_seconds> const live_time,
    bool const is_gtfsrt) {
  auto& previous = state_->feeds_[feed_id];
  previous.source_ = source;
  previous.is_gtfsrt_ = is_gtfsrt;
  auto const as_of = timestamp(message.header().timestamp());
  if (source == n::source_idx_t::invalid() || as_of == date::sys_seconds{} ||
      (live_time && as_of > *live_time + kClockSkew)) {
    return;
  }
  if (as_of < previous.as_of_) {
    return;
  }
  previous.as_of_ = as_of;
  auto const full =
      message.header().incrementality() == gtfs::FeedHeader::FULL_DATASET;
  auto next = std::unordered_map<std::string, report>{};
  auto& reports = full ? next : previous.reports_;
  for (auto const& entity : message.entity()) {
    if (entity.id().empty()) {
      continue;
    }
    auto const& v = entity.vehicle();
    auto const observed = timestamp(v.timestamp());
    auto const lat = v.position().latitude();
    auto const lon = v.position().longitude();
    if (entity.is_deleted() || !entity.has_vehicle() ||
        (!v.has_trip() && v.vehicle().id().empty()) ||
        !v.position().has_latitude() || !v.position().has_longitude() ||
        !std::isfinite(lat) || lat < -90.0F || lat > 90.0F ||
        !std::isfinite(lon) || lon < -180.0F || lon > 180.0F ||
        !valid_at(observed, as_of) ||
        (live_time && !valid_at(observed, *live_time))) {
      if (!full) {
        reports.erase(entity.id());
      }
      continue;
    }
    auto const it = reports.find(entity.id());
    if (it == reports.end() || observed >= it->second.observed_) {
      reports.insert_or_assign(entity.id(), report{v, observed});
    }
  }
  if (full) {
    previous.reports_ = std::move(next);
  }
}

std::size_t vehicle_position_updates::replace_contradicted_predictions(
    n::timetable const& tt,
    std::uint32_t const feed_id,
    gtfs::FeedMessage& message,
    std::optional<date::sys_seconds> const live_time) {
  auto n_replaced = std::size_t{0U};
  auto const feed = state_->feeds_.find(feed_id);
  if (feed == end(state_->feeds_) || !feed->second.is_gtfsrt_) {
    return n_replaced;
  }
  auto const now = current_time(state_->feeds_, live_time);
  auto const message_time = timestamp(message.header().timestamp());
  for (auto& entity : *message.mutable_entity()) {
    if (!entity.has_trip_update() ||
        entity.trip_update().trip().schedule_relationship() !=
            gtfs::TripDescriptor::SCHEDULED) {
      continue;
    }
    auto& update = *entity.mutable_trip_update();
    try {
      auto const trip = resolve_updated_trip(tt, feed->second.source_,
                                             update.trip(), message_time);
      if (trip && replace_prediction(tt, *trip, update, now, state_->tracks_)) {
        ++n_replaced;
      }
    } catch (std::exception const&) {
      // nigiri reports the malformed update when it is applied.
    }
  }
  return n_replaced;
}

std::unique_ptr<vehicle_position_index> vehicle_position_updates::snapshot(
    n::timetable const& tt,
    n::rt_timetable const& rtt,
    tag_lookup const& tags,
    std::optional<date::sys_seconds> const live_time,
    osr::ways const* ways,
    osr::lookup const* lookup) {
  auto snapshot = std::make_unique<vehicle_position_index>();
  auto const now = current_time(state_->feeds_, live_time);
  if (!live_time) {
    snapshot->replay_time_ = now;
  }
  struct latest_assignment {
    report const* report_;
    bool ambiguous_{false};
  };
  auto latest =
      std::map<std::pair<std::uint32_t, std::string_view>, latest_assignment>{};
  auto const vehicle_key = [](std::uint32_t const feed_id, report const& r) {
    return std::pair{feed_id, std::string_view{r.position_.vehicle().id()}};
  };
  for (auto& [feed_id, feed] : state_->feeds_) {
    std::erase_if(feed.reports_, [&](auto const& entry) {
      return !valid_at(entry.second.observed_, now);
    });
    for (auto const& [entity_id, report] : feed.reports_) {
      auto const key = vehicle_key(feed_id, report);
      if (key.second.empty()) {
        continue;
      }
      auto const [it, inserted] =
          latest.try_emplace(key, latest_assignment{&report});
      if (inserted) {
        continue;
      }
      auto& pick = it->second;
      if (pick.report_->observed_ < report.observed_) {
        pick = latest_assignment{&report};
      } else if (pick.report_->observed_ == report.observed_ &&
                 assignment(pick.report_->position_.trip()) !=
                     assignment(report.position_.trip())) {
        pick.ambiguous_ = true;
      }
    }
  }
  struct vehicle_report {
    n::rt::run run_;
    std::uint32_t feed_id_;
    report const* report_;
  };
  auto accepted = std::unordered_map<std::string, vehicle_report>{};
  auto conflict = std::unordered_map<std::string, date::sys_seconds>{};
  for (auto const& [feed_id, feed] : state_->feeds_) {
    for (auto const& [entity_id, report] : feed.reports_) {
      auto const current = latest.find(vehicle_key(feed_id, report));
      if (current != latest.end() &&
          (current->second.ambiguous_ ||
           current->second.report_->observed_ > report.observed_)) {
        continue;
      }
      try {
        auto const trip = resolve_vehicle_trip(
            tt, rtt, feed.source_, report.position_.trip(), report.observed_);
        if (!trip) {
          continue;
        }
        auto const first = n::rt::frun{tt, &rtt, trip->run_};
        if (trip->run_.is_scheduled() &&
            first[0U].get_trip_idx(n::event_type::kDep) != trip->trip_) {
          // A timetable can merge two published trips. Only attach to the
          // trip identity exposed in the response.
          continue;
        }
        auto const id = tags.id(tt, first[0U], n::event_type::kDep);
        auto const it = snapshot->by_trip_.find(id);
        if (it == snapshot->by_trip_.end() ||
            *it->second.observedAt_ < report.observed_) {
          snapshot->by_trip_.insert_or_assign(
              id, to_response(tt, rtt, tags, *trip, report, ways, lookup));
          accepted.insert_or_assign(
              id, vehicle_report{trip->run_, feed_id, &report});
        } else if (*it->second.observedAt_ == report.observed_ &&
                   (it->second.lat_ != report.position_.position().latitude() ||
                    it->second.lon_ !=
                        report.position_.position().longitude())) {
          conflict.insert_or_assign(id, report.observed_);
        } else if (auto& r = accepted.at(id);
                   r.report_->observed_ == report.observed_ &&
                   vehicle_key(feed_id, report) <
                       vehicle_key(r.feed_id_, *r.report_)) {
          // Vehicles that report the same are picked in a fixed order.
          r = vehicle_report{trip->run_, feed_id, &report};
        }
      } catch (std::exception const&) {
        // A malformed trip descriptor must not invalidate other observations.
      }
    }
  }
  std::erase_if(snapshot->by_trip_, [&](auto const& entry) {
    auto const it = conflict.find(entry.first);
    return it != conflict.end() && it->second == *entry.second.observedAt_;
  });

  drop_finished(tt, now, state_->tracks_);
  for (auto const& [id, r] : accepted) {
    if (state_->feeds_.at(r.feed_id_).is_gtfsrt_ && r.run_.is_scheduled() &&
        snapshot->by_trip_.contains(id) &&
        r.report_->observed_ >= now - kSightingFreshness) {
      track(tt, rtt, r.run_, r.feed_id_, *r.report_, state_->tracks_);
    }
  }
  return snapshot;
}

std::optional<api::VehiclePosition> vehicle_position_index::find(
    std::string const& trip_id, date::sys_seconds const now) const {
  auto const it = by_trip_.find(trip_id);
  if (it == by_trip_.end() ||
      !valid_at(*it->second.observedAt_, replay_time_.value_or(now))) {
    return std::nullopt;
  }
  return it->second;
}

}  // namespace motis
