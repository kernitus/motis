#include "motis/rt/stib_convert.h"

#include <algorithm>
#include <optional>

#include "motis/rt/stib_schedule.h"

namespace motis {
namespace gtfs = transit_realtime;
using namespace std::chrono_literals;

namespace {

constexpr auto kLiveAge = 5min;

struct vehicle_snapshot {
  boost::json::array records_;
  date::sys_seconds fetched_;
};

}  // namespace

struct stib_converter::state {
  state(nigiri::timetable const& tt,
        nigiri::shapes_storage const* shapes,
        nigiri::source_idx_t const src)
      : schedule_{tt, src}, shapes_{shapes} {}

  stib_schedule schedule_;
  nigiri::shapes_storage const* shapes_;
  stib_predictions predictions_;
  stib_delays delays_;
  std::optional<vehicle_snapshot> vehicles_;
  gtfs::FeedMessage alerts_, trips_, positions_, combined_;
  stib_report alerts_report_, trips_report_, positions_report_;
  date::sys_seconds newest_{};
  std::optional<date::sys_seconds> trips_until_;
  bool rematch_positions_{false};
  bool dirty_{true};

  void received(date::sys_seconds const now) {
    newest_ = std::max(newest_, now);
    dirty_ = true;
  }

  void replace(gtfs::FeedMessage& dest,
               gtfs::FeedMessage& result,
               date::sys_seconds const now) {
    dest.Swap(&result);
    received(now);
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
  auto report = stib_report{};
  auto delays =
      s.predictions_.update(s.schedule_, records, now, result, &report);
  s.rematch_positions_ |= s.delays_ != delays;
  s.delays_ = std::move(delays);
  s.trips_report_ = std::move(report);
  s.replace(s.trips_, result, now);
  s.trips_until_ = now + kLiveAge;
}

void stib_converter::vehicles(boost::json::array const& records,
                              date::sys_seconds const now) {
  auto& s = *state_;
  s.vehicles_ = vehicle_snapshot{records, now};
  s.rematch_positions_ = true;
  s.received(now);
}

void stib_converter::notices(boost::json::array const& records,
                             date::sys_seconds const now) {
  auto& s = *state_;
  s.schedule_.refresh(now);
  auto result = gtfs::FeedMessage{};
  auto report = stib_report{};
  stib_alerts(s.schedule_, records, result, &report);
  s.alerts_report_ = std::move(report);
  s.replace(s.alerts_, result, now);
}

gtfs::FeedMessage const& stib_converter::current(date::sys_seconds const now) {
  auto& s = *state_;
  // A failed poll leaves the previous snapshot in place. Trip predictions and
  // positions expire independently, while notices last until replaced.
  if (s.trips_until_ && now >= *s.trips_until_) {
    s.trips_until_.reset();
    s.trips_report_ = {{"waiting times stale", 1U}};
    if (!s.trips_.entity().empty()) {
      s.trips_.Clear();
      s.dirty_ = true;
    }
    if (!s.delays_.empty()) {
      s.delays_.clear();
      s.rematch_positions_ = true;
    }
  }
  if (s.vehicles_ && now - s.vehicles_->fetched_ >= kLiveAge) {
    s.vehicles_.reset();
    s.positions_.Clear();
    s.positions_report_ = {{"vehicle positions stale", 1U}};
    s.dirty_ = true;
  }
  if (s.rematch_positions_ && s.vehicles_) {
    // Both endpoints can change between calls to current(). Match once with
    // the latest delay information and the original vehicle observation time.
    auto result = gtfs::FeedMessage{};
    auto report = stib_report{};
    s.schedule_.refresh(now);
    stib_positions(s.schedule_, s.shapes_, s.vehicles_->records_,
                   s.vehicles_->fetched_, s.delays_, result, &report);
    s.positions_.Swap(&result);
    s.positions_report_ = std::move(report);
    s.dirty_ = true;
  }
  s.rematch_positions_ = false;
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

stib_report stib_converter::summary(date::sys_seconds const now) {
  current(now);
  auto const& s = *state_;
  auto report = stib_report{};
  for (auto const* part :
       {&s.alerts_report_, &s.trips_report_, &s.positions_report_}) {
    for (auto const& [label, count] : *part) {
      if (count != 0U) {
        report[label] += count;
      }
    }
  }
  return report;
}

}  // namespace motis
