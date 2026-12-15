#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "motis/rt/operator_schedule.h"

namespace nigiri {
struct shapes_storage;
}

namespace motis {

std::string stib_normalise(std::string_view);

struct stib_call {
  date::sys_seconds time() const;

  operator_run const* run_;
  nigiri::stop_idx_t index_;
};

struct stib_schedule {
  using route_span = std::span<nigiri::route_id_idx_t const>;
  using stop_list = std::vector<nigiri::location_idx_t>;

  stib_schedule(nigiri::timetable const&, nigiri::source_idx_t);
  stib_schedule(stib_schedule const&) = delete;
  stib_schedule& operator=(stib_schedule const&) = delete;
  stib_schedule(stib_schedule&&) = default;

  // Call and headsign views remain valid until the Brussels service day
  // changes.
  void refresh(date::sys_seconds now);

  route_span routes(std::string_view line) const;
  std::string_view route_id(nigiri::route_id_idx_t) const;
  std::span<stib_call const> calls(nigiri::route_id_idx_t,
                                   nigiri::location_idx_t) const;
  bool serves(nigiri::route_id_idx_t, nigiri::location_idx_t) const;
  stop_list platforms(std::string_view live_id) const;
  std::optional<nigiri::location_idx_t> resolve_stop(std::string_view live_id,
                                                     route_span = {}) const;
  stop_list served_platforms(std::string_view live_id, route_span) const;
  stop_list sibling_platforms(std::span<nigiri::location_idx_t const>,
                              route_span) const;
  std::span<std::string const> headsigns(operator_run const&) const;
  std::size_t pattern(operator_run const&) const;

  struct projected_shape {
    std::span<geo::latlng const> points_;
    std::vector<double> cumulative_;
    std::vector<double> stops_;
  };

  // The mapped shape storage must outlive the schedule's projected shapes.
  projected_shape const* project(nigiri::shapes_storage const&,
                                 operator_run const&) const;

  operator_schedule schedule_;

private:
  using call_key = std::pair<nigiri::route_id_idx_t, nigiri::location_idx_t>;

  std::optional<date::sys_days> day_;
  std::map<std::string_view, std::vector<nigiri::route_id_idx_t>, std::less<>>
      routes_by_line_;
  std::map<std::string_view, stop_list, std::less<>> by_number_;
  std::map<std::string_view, stop_list, std::less<>> by_name_;
  std::map<call_key, std::vector<stib_call>> calls_;
  std::map<nigiri::translation_idx_t, std::vector<std::string>> headsigns_;
  std::map<nigiri::trip_idx_t, std::size_t> patterns_;
  mutable nigiri::shapes_storage const* shape_source_{nullptr};
  mutable std::map<std::pair<nigiri::scoped_shape_idx_t, std::size_t>,
                   projected_shape>
      projected_;
};

}  // namespace motis
