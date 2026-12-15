#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "date/date.h"
#include "geo/latlng.h"

#include "nigiri/rt/run.h"
#include "nigiri/types.h"

namespace nigiri {
struct timetable;
}

namespace motis {

struct operator_call {
  nigiri::location_idx_t stop_;
  std::uint32_t sequence_;
  std::optional<date::sys_seconds> arrival_;
  std::optional<date::sys_seconds> departure_;
  nigiri::translation_idx_t headsign_;
};

struct operator_run {
  nigiri::trip_idx_t trip_;
  nigiri::rt::run run_;
  date::sys_days service_day_;
  nigiri::string_idx_t service_id_;
  std::vector<operator_call> calls_;
};

// Timetable view for an operator's native real-time adapter. Use the same
// imported timetable and trip resolver as the real-time update pipeline.
struct operator_schedule {
  operator_schedule(nigiri::timetable const&,
                    nigiri::source_idx_t,
                    std::optional<std::string_view> agency_id = std::nullopt);

  std::string_view stop_id(nigiri::location_idx_t) const;
  std::string_view stop_name(nigiri::location_idx_t) const;
  geo::latlng coordinates(nigiri::location_idx_t) const;
  std::optional<nigiri::location_idx_t> find_stop(std::string_view) const;
  std::string_view route_id(nigiri::trip_idx_t) const;
  std::string_view route_name(nigiri::trip_idx_t) const;
  std::string_view trip_id(nigiri::trip_idx_t) const;
  std::optional<unsigned> direction(nigiri::trip_idx_t) const;

  // The day is the GTFS service date. Calls can fall outside that civil day.
  // The view remains valid while its day is among the three most recently used.
  std::span<operator_run const> runs(date::sys_days service_day);

  nigiri::timetable const& tt_;
  nigiri::source_idx_t src_;
  std::vector<nigiri::trip_idx_t> trips_;
  std::vector<nigiri::location_idx_t> locations_;

private:
  struct day_runs {
    date::sys_days day_;
    std::vector<operator_run> runs_;
  };
  std::vector<day_runs> days_;
};

}  // namespace motis
