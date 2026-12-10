#include "motis/vehicle_positions.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <tuple>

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
  date::sys_seconds as_of_;
  std::unordered_map<std::string, report> reports_;
};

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

}  // namespace

struct vehicle_position_updates::state {
  std::unordered_map<std::uint32_t, feed> feeds_;
};

vehicle_position_updates::vehicle_position_updates()
    : state_{std::make_unique<state>()} {}
vehicle_position_updates::~vehicle_position_updates() = default;

void vehicle_position_updates::apply(
    n::source_idx_t const source,
    std::uint32_t const feed_id,
    gtfs::FeedMessage const& message,
    std::optional<date::sys_seconds> const live_time) {
  auto const as_of = timestamp(message.header().timestamp());
  if (source == n::source_idx_t::invalid() || as_of == date::sys_seconds{} ||
      (live_time && as_of > *live_time + kClockSkew)) {
    return;
  }
  auto& previous = state_->feeds_[feed_id];
  if (as_of < previous.as_of_) {
    return;
  }
  previous.source_ = source;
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

std::unique_ptr<vehicle_position_index> vehicle_position_updates::snapshot(
    n::timetable const& tt,
    n::rt_timetable const& rtt,
    tag_lookup const& tags,
    std::optional<date::sys_seconds> const live_time,
    osr::ways const* ways,
    osr::lookup const* lookup) {
  auto snapshot = std::make_unique<vehicle_position_index>();
  auto now = live_time.value_or(date::sys_seconds{});
  if (!live_time) {
    for (auto const& [_, f] : state_->feeds_) {
      now = std::max(now, f.as_of_);
    }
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
        } else if (*it->second.observedAt_ == report.observed_ &&
                   (it->second.lat_ != report.position_.position().latitude() ||
                    it->second.lon_ !=
                        report.position_.position().longitude())) {
          conflict.insert_or_assign(id, report.observed_);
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
