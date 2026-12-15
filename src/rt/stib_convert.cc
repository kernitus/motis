#include "motis/rt/stib_convert.h"

#include <algorithm>

#include "motis/rt/stib_schedule.h"

namespace motis {
namespace gtfs = transit_realtime;
using namespace std::chrono_literals;

struct stib_converter::state {
  state(nigiri::timetable const& tt,
        nigiri::shapes_storage const* shapes,
        nigiri::source_idx_t const src)
      : schedule_{tt, src}, shapes_{shapes} {}

  stib_schedule schedule_;
  nigiri::shapes_storage const* shapes_;
  stib_predictions predictions_;
  stib_delays delays_;
  gtfs::FeedMessage alerts_, trips_, positions_, combined_;
  date::sys_seconds newest_{}, trips_until_{}, positions_until_{};
  bool dirty_{true};

  void replace(gtfs::FeedMessage& dest,
               gtfs::FeedMessage& result,
               date::sys_seconds const now) {
    dest.Swap(&result);
    newest_ = std::max(newest_, now);
    dirty_ = true;
  }
};

stib_converter::stib_converter(nigiri::timetable const& tt,
                               nigiri::shapes_storage const* shapes,
                               nigiri::source_idx_t const src)
    : state_{std::make_unique<state>(tt, shapes, src)} {}

stib_converter::~stib_converter() = default;

void stib_converter::waiting(boost::json::array const& records,
                             date::sys_seconds const now) {
  auto& s = *state_;
  s.schedule_.refresh(now);
  auto result = gtfs::FeedMessage{};
  s.delays_ = s.predictions_.update(s.schedule_, records, now, result);
  s.replace(s.trips_, result, now);
  s.trips_until_ = now + 5min;
}

void stib_converter::vehicles(boost::json::array const& records,
                              date::sys_seconds const now) {
  auto& s = *state_;
  s.schedule_.refresh(now);
  if (now >= s.trips_until_) {
    s.delays_.clear();
  }
  auto result = gtfs::FeedMessage{};
  stib_positions(s.schedule_, s.shapes_, records, now, s.delays_, result);
  s.replace(s.positions_, result, now);
  s.positions_until_ = now + 5min;
}

void stib_converter::notices(boost::json::array const& records,
                             date::sys_seconds const now) {
  auto& s = *state_;
  s.schedule_.refresh(now);
  auto result = gtfs::FeedMessage{};
  stib_alerts(s.schedule_, records, result);
  s.replace(s.alerts_, result, now);
}

gtfs::FeedMessage const& stib_converter::current(date::sys_seconds const now) {
  auto& s = *state_;
  // A failed poll leaves the previous snapshot in place. Trip predictions and
  // positions expire independently, while notices last until replaced.
  auto const expire = [&](gtfs::FeedMessage& part, date::sys_seconds until) {
    if (now >= until && !part.entity().empty()) {
      part.Clear();
      s.dirty_ = true;
    }
  };
  expire(s.trips_, s.trips_until_);
  expire(s.positions_, s.positions_until_);
  if (s.dirty_) {
    s.combined_.Clear();
    auto* header = s.combined_.mutable_header();
    header->set_gtfs_realtime_version("2.0");
    header->set_incrementality(gtfs::FeedHeader::FULL_DATASET);
    auto const stamp = s.newest_ == date::sys_seconds{} ? now : s.newest_;
    header->set_timestamp(stamp.time_since_epoch().count());
    auto* entities = s.combined_.mutable_entity();
    for (auto const* part : {&s.alerts_, &s.trips_, &s.positions_}) {
      entities->MergeFrom(part->entity());
    }
    s.dirty_ = false;
  }
  return s.combined_;
}

}  // namespace motis
