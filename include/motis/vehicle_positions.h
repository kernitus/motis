#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include "date/date.h"

#include "nigiri/types.h"
#include "motis-api/motis-api.h"
#include "motis/fwd.h"

namespace transit_realtime {
class FeedMessage;
}

namespace motis {

struct vehicle_position_index {
  std::optional<api::VehiclePosition> find(
      std::string const& trip_id,
      date::sys_seconds now = date::floor<std::chrono::seconds>(
          std::chrono::system_clock::now())) const;

  std::optional<date::sys_seconds> replay_time_;
  std::unordered_map<std::string, api::VehiclePosition> by_trip_;
};

struct vehicle_position_updates {
  vehicle_position_updates();
  ~vehicle_position_updates();

  // Positions are displayed whatever their feed. Only the feeds fetched as GTFS
  // Realtime (protocols gtfsrt and nta) take part in replacing predictions. The
  // messages built from other sources (irishrail, luas, stib) do not, as their
  // vehicle IDs and observation times can be inferred.
  void apply(nigiri::source_idx_t,
             std::uint32_t feed_id,
             transit_realtime::FeedMessage const&,
             std::optional<date::sys_seconds> live_time,
             bool is_gtfsrt = false);

  // Replaces the predicted times of trips whose vehicle contradicts them, as
  // far as `snapshot` has established where it is, and returns the number of
  // trips. Call this after `apply` and before the message is applied to the
  // real-time timetable, which then propagates the delay.
  std::size_t replace_contradicted_predictions(
      nigiri::timetable const&,
      std::uint32_t feed_id,
      transit_realtime::FeedMessage&,
      std::optional<date::sys_seconds> live_time);

  // Call this once per update cycle, after all feeds have been applied. It
  // writes the vehicle positions to the real-time timetable and records where
  // the vehicles are, for the predictions of the next cycle.
  std::unique_ptr<vehicle_position_index> snapshot(
      nigiri::timetable const&,
      nigiri::rt_timetable&,
      tag_lookup const&,
      std::optional<date::sys_seconds> live_time,
      osr::ways const* = nullptr,
      osr::lookup const* = nullptr);

private:
  struct state;
  std::unique_ptr<state> state_;
};

}  // namespace motis
