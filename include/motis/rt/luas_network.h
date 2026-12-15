#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "nigiri/types.h"

namespace nigiri {
struct timetable;
}

namespace transit_realtime {
class FeedMessage;
}

namespace motis {

struct operator_schedule;

std::string luas_line_name(std::string_view);

struct luas_stop {
  std::string code_;
  std::string line_;
  std::array<std::optional<nigiri::location_idx_t>, 2> platforms_;
};

struct luas_network {
  explicit luas_network(operator_schedule const&);

  // Returns the count in the operator's listing. Unmatched and ambiguous
  // platforms are excluded from the polling order and platform lookups.
  std::size_t map_stops(std::string_view xml);

  std::vector<luas_stop> const& stops() const { return stops_; }
  std::optional<nigiri::location_idx_t> platform(std::string_view code,
                                                 unsigned direction) const;
  std::string_view code(nigiri::location_idx_t, unsigned direction) const;
  std::string_view line(std::string_view code) const;

private:
  luas_stop const* find(std::string_view code) const;

  struct scheduled_platform {
    std::string line_;
    std::string label_;
    unsigned direction_;
    nigiri::location_idx_t stop_;
  };
  operator_schedule const& schedule_;
  std::vector<scheduled_platform> scheduled_;
  std::vector<luas_stop> stops_;
  std::map<std::pair<nigiri::location_idx_t, unsigned>, std::size_t>
      stop_by_platform_;
};

struct luas_filter_counts {
  unsigned removed_{};
  unsigned conflicting_route_{};
  unsigned unresolved_route_{};
};

struct luas_filter {
  luas_filter(nigiri::timetable const&, nigiri::source_idx_t);

  // Remove Luas TripUpdates while preserving other payloads in mixed entities.
  luas_filter_counts remove(transit_realtime::FeedMessage&) const;

private:
  std::unordered_set<std::string_view> route_ids_;
  std::unordered_set<std::string_view> trip_ids_;
};

}  // namespace motis
