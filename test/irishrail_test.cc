#include "gtest/gtest.h"

#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>

#include "date/date.h"
#include "fmt/format.h"

#include "nigiri/loader/dir.h"
#include "nigiri/loader/gtfs/load_timetable.h"
#include "nigiri/loader/import_context.h"
#include "nigiri/loader/init_finish.h"
#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/irishrail.h"

namespace n = nigiri;

namespace motis {
namespace {

using namespace std::chrono_literals;
using namespace date;

constexpr auto kSource = n::source_idx_t{0U};
// 23:10 UTC on 15 June is already 16 June in Dublin.
constexpr auto kCurrent =
    date::sys_seconds{date::sys_days{2026_y / June / 15} + 23h + 10min};

n::timetable timetable() {
  auto tt = n::timetable{};
  tt.date_range_ = {date::sys_days{2026_y / June / 14},
                    date::sys_days{2026_y / June / 18}};
  auto ctx = n::loader::import_context{tt};
  n::loader::register_special_stations(tt, ctx);
  auto const files = n::loader::mem_dir::read(R"(
# agency.txt
agency_id,agency_name,agency_url,agency_timezone
IR,Iarnród Éireann,https://example.ie,Europe/Dublin
B,Test Bus,https://example.ie,Europe/Dublin

# stops.txt
stop_id,stop_name,stop_lat,stop_lon
A,Alpha,53.35,-6.25
B,Bravo,53.38,-6.28

# routes.txt
route_id,agency_id,route_short_name,route_type
rail,IR,R,2
bus,B,B,3

# trips.txt
route_id,service_id,trip_id,trip_short_name,direction_id
rail,previous,last-night,E100,0
rail,current,tonight,E100,1
rail,current,first-E200,E200,0
rail,current,second-E200,E200,0
rail,current,duplicate,E300,0
rail,current,bad-position,E400,0
rail,current,early,E500,0
bus,current,bus-E100,E100,1

# calendar_dates.txt
service_id,date,exception_type
previous,20260615,1
current,20260616,1

# stop_times.txt
trip_id,arrival_time,departure_time,stop_id,stop_sequence
last-night,23:50:00,23:50:00,A,1
last-night,24:20:00,24:20:00,B,2
tonight,00:05:00,00:05:00,A,1
tonight,00:40:00,00:40:00,B,2
first-E200,01:00:00,01:00:00,A,1
first-E200,01:25:00,01:25:00,B,2
second-E200,01:05:00,01:05:00,A,1
second-E200,01:30:00,01:30:00,B,2
duplicate,01:10:00,01:10:00,A,1
duplicate,01:35:00,01:35:00,B,2
bad-position,01:15:00,01:15:00,A,1
bad-position,01:40:00,01:40:00,B,2
early,01:20:00,01:20:00,A,1
early,01:45:00,01:45:00,B,2
bus-E100,00:05:00,00:05:00,A,1
bus-E100,00:40:00,00:40:00,B,2
)");
  n::loader::gtfs::load_timetable({.default_tz_ = "Europe/Dublin"}, kSource,
                                  files, tt, ctx);
  n::loader::gtfs::load_timetable({.default_tz_ = "Europe/Dublin"},
                                  n::source_idx_t{1U}, files, tt, ctx);
  n::loader::finalize(tt, ctx);
  return tt;
}

std::string report(std::string_view const code,
                   std::string_view const day,
                   std::string_view const status = "R",
                   std::string_view const lat = "53.35") {
  return fmt::format(R"(
<ir:objTrainPositions>
  <ir:TrainCode>  {}  </ir:TrainCode>
  <ir:TrainDate>{}</ir:TrainDate>
  <ir:TrainStatus>{}</ir:TrainStatus>
  <ir:TrainLatitude>{}</ir:TrainLatitude>
  <ir:TrainLongitude>-6.25</ir:TrainLongitude>
</ir:objTrainPositions>)",
                     code, day, status, lat);
}

std::string response(std::string_view const rows) {
  return fmt::format(
      R"(<?xml version="1.0"?>
<ir:ArrayOfObjTrainPositions xmlns:ir="http://api.irishrail.ie/realtime/">
{}
</ir:ArrayOfObjTrainPositions>)",
      rows);
}

TEST(irishrail, matches_unique_running_trains_on_current_and_previous_day) {
  auto const tt = timetable();
  auto const adapter = irishrail{tt, kSource};
  auto const xml =
      response(report("E100", "16 Jun 2026") + report("E100", "15 Jun 2026") +
               report("E100", "14 Jun 2026") + report("E100", "17 Jun 2026") +
               report("E200", "16 Jun 2026") + report("E300", "16 Jun 2026") +
               report("E300", "16 Jun 2026", "N") +
               report("E400", "16 Jun 2026", "R", "0") +
               report("E500", "16 Jun 2026", "N"));
  auto const feed = adapter.convert(xml, kCurrent);
  ASSERT_EQ(2, feed.entity_size());
  EXPECT_EQ(transit_realtime::FeedHeader::FULL_DATASET,
            feed.header().incrementality());
  EXPECT_EQ(kCurrent.time_since_epoch().count(), feed.header().timestamp());
  auto const& previous = feed.entity(0);
  EXPECT_EQ("E100-20260615", previous.id());
  EXPECT_EQ("last-night", previous.vehicle().trip().trip_id());
  EXPECT_EQ("20260615", previous.vehicle().trip().start_date());
  EXPECT_EQ(0U, previous.vehicle().trip().direction_id());
  auto const& current = feed.entity(1);
  EXPECT_EQ("E100-20260616", current.id());
  EXPECT_EQ("tonight", current.vehicle().trip().trip_id());
  EXPECT_EQ("rail", current.vehicle().trip().route_id());
  EXPECT_EQ("20260616", current.vehicle().trip().start_date());
  EXPECT_EQ(1U, current.vehicle().trip().direction_id());
  EXPECT_EQ("E100", current.vehicle().vehicle().id());
  EXPECT_EQ(kCurrent.time_since_epoch().count(), current.vehicle().timestamp());
  EXPECT_FLOAT_EQ(53.35F, current.vehicle().position().latitude());
  EXPECT_FLOAT_EQ(-6.25F, current.vehicle().position().longitude());
  EXPECT_FALSE(current.has_trip_update());
}

TEST(irishrail, distinguishes_empty_feed_from_invalid_response) {
  auto const tt = timetable();
  auto const adapter = irishrail{tt, kSource};
  EXPECT_EQ(0, adapter.convert(response(""), kCurrent).entity_size());
  EXPECT_THROW(adapter.convert("<html/>", kCurrent), std::runtime_error);
  EXPECT_THROW(adapter.convert("<ArrayOfObjTrainPositions/>", kCurrent),
               std::runtime_error);
  EXPECT_THROW(adapter.convert(response("<ir:objTrainPositions>"), kCurrent),
               std::runtime_error);
  EXPECT_THROW(adapter.convert(R"(<!DOCTYPE ArrayOfObjTrainPositions>
<ArrayOfObjTrainPositions xmlns="http://api.irishrail.ie/realtime/"/>)",
                               kCurrent),
               std::runtime_error);
}

TEST(irishrail, counts_reported_positions_and_classifies_dropped_trains) {
  auto const tt = timetable();
  auto const adapter = irishrail{tt, kSource};
  auto const xml = response(
      report("E100", "16 Jun 2026") + report("E300", "16 Jun 2026") +
      report("E300", "16 Jun 2026", "N") + report("E100", "15 Jun 2026", "N") +
      report("E500", "16 Jun 2026", "T") + report("E600", "16 Jun 2026", "") +
      report("E700", "16 Jun 2026", "unrecognised") +
      report("E800", "yesterday") + report("E400", "16 Jun 2026", "R", "0") +
      report("E400", "15 Jun 2026", "R", "61") + report("E100", "14 Jun 2026") +
      report("E999", "16 Jun 2026") + report("E500", "15 Jun 2026") +
      report("E200", "16 Jun 2026"));
  auto counts = irishrail_report{};
  auto const feed = adapter.convert(xml, kCurrent, &counts);
  ASSERT_EQ(1, feed.entity_size());
  EXPECT_EQ(1U, counts.positions_);
  EXPECT_EQ(2U, counts.duplicate_);
  EXPECT_EQ(1U, counts.status_n_);
  EXPECT_EQ(1U, counts.status_t_);
  EXPECT_EQ(1U, counts.status_missing_);
  EXPECT_EQ(1U, counts.status_other_);
  EXPECT_EQ(1U, counts.bad_record_);
  EXPECT_EQ(1U, counts.zero_coordinates_);
  EXPECT_EQ(1U, counts.outside_ireland_);
  EXPECT_EQ(1U, counts.outside_service_day_);
  EXPECT_EQ(1U, counts.unknown_train_);
  EXPECT_EQ(1U, counts.inactive_trip_);
  EXPECT_EQ(1U, counts.ambiguous_trip_);

  EXPECT_THROW(adapter.convert("<html/>", kCurrent, &counts),
               std::runtime_error);
  EXPECT_EQ(1U, counts.positions_);
}

}  // namespace
}  // namespace motis
