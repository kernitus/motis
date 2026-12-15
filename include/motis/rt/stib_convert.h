#pragma once

#include <map>
#include <memory>
#include <utility>

#include "boost/json/array.hpp"
#include "date/date.h"

#include "nigiri/rt/gtfsrt_update.h"
#include "motis/fwd.h"

namespace motis {

struct stib_schedule;

// Timetable runs are rebuilt at midnight. Keep stable keys across that change.
using stib_delays = std::map<std::pair<nigiri::trip_idx_t, date::sys_days>,
                             std::chrono::seconds>;

struct stib_predictions {
  stib_predictions();
  ~stib_predictions();
  stib_delays update(stib_schedule const&,
                     boost::json::array const&,
                     date::sys_seconds,
                     transit_realtime::FeedMessage&);

private:
  struct state;
  std::unique_ptr<state> state_;
};

void stib_positions(stib_schedule const&,
                    nigiri::shapes_storage const*,
                    boost::json::array const&,
                    date::sys_seconds,
                    stib_delays const&,
                    transit_realtime::FeedMessage&);

void stib_alerts(stib_schedule const&,
                 boost::json::array const&,
                 transit_realtime::FeedMessage&);

struct stib_converter {
  stib_converter(nigiri::timetable const&,
                 nigiri::shapes_storage const*,
                 nigiri::source_idx_t);
  ~stib_converter();

  void waiting(boost::json::array const&, date::sys_seconds);
  void vehicles(boost::json::array const&, date::sys_seconds);
  void notices(boost::json::array const&, date::sys_seconds);
  transit_realtime::FeedMessage const& current(date::sys_seconds);

private:
  struct state;
  std::unique_ptr<state> state_;
};

}  // namespace motis
