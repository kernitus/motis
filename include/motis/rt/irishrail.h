#pragma once

#include <string_view>
#include <unordered_map>
#include <vector>

#include "date/date.h"

#include "nigiri/types.h"

namespace nigiri {
struct timetable;
}

namespace transit_realtime {
class FeedMessage;
}

namespace motis {

struct irishrail_report {
  unsigned positions_{};
  unsigned duplicate_{};
  unsigned status_n_{};
  unsigned status_t_{};
  unsigned status_missing_{};
  unsigned status_other_{};
  unsigned bad_record_{};
  unsigned zero_coordinates_{};
  unsigned outside_ireland_{};
  unsigned outside_service_day_{};
  unsigned unknown_train_{};
  unsigned inactive_trip_{};
  unsigned ambiguous_trip_{};
};

struct irishrail {
  irishrail(nigiri::timetable const&, nigiri::source_idx_t);

  transit_realtime::FeedMessage convert(
      std::string_view xml,
      date::sys_seconds fetched_at,
      irishrail_report* report = nullptr) const;

private:
  nigiri::timetable const& tt_;
  nigiri::source_idx_t src_;
  std::unordered_map<std::string_view, std::vector<nigiri::trip_idx_t>>
      by_code_;
};

}  // namespace motis
