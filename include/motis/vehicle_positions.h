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

  void apply(nigiri::source_idx_t,
             std::uint32_t feed_id,
             transit_realtime::FeedMessage const&,
             std::optional<date::sys_seconds> live_time);

  std::unique_ptr<vehicle_position_index> snapshot(
      nigiri::timetable const&,
      nigiri::rt_timetable const&,
      tag_lookup const&,
      std::optional<date::sys_seconds> live_time,
      osr::ways const* = nullptr,
      osr::lookup const* = nullptr);

private:
  struct state;
  std::unique_ptr<state> state_;
};

}  // namespace motis
