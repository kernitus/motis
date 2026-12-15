#include "gtest/gtest.h"

#include "fmt/format.h"

#include "motis/rt/luas_feed.h"

namespace motis {
namespace {

using namespace std::chrono_literals;
using namespace date::literals;

constexpr auto kCapture = date::sys_days{2026_y / 12 / 12} + 15h + 32min + 47s;
constexpr auto kEmptyDirections = R"(
<direction name="Inbound"/>
<direction name="Outbound"/>)";

std::string xml(std::string_view const created,
                std::string_view const content = kEmptyDirections) {
  return fmt::format(R"(<stopInfo created="{}" stopAbv="SUI">{}</stopInfo>)",
                     created, content);
}

TEST(luas_feed, parses_countdowns_in_their_direction_and_ignores_messages) {
  auto const board = parse_luas_board(xml("2026-12-12T15:32:47",
                                          R"(
<direction name="Inbound">
  <tram dueMins="DUE" destination="The Point"/>
  <tram dueMins="10" destination="Connolly"/>
  <tram dueMins="End of service"/>
</direction>
<direction name="Outbound">
  <tram dueMins="4" destination="St. Stephen's Green"/>
  <tram dueMins="1024" destination="Tallaght"/>
  <tram dueMins="&quot;" destination="Tallaght"/>
</direction>)"),
                                      "SUI", kCapture);
  EXPECT_EQ(kCapture, board.observed_);
  ASSERT_EQ(1U, board.calls_[0].size());
  EXPECT_EQ("St. Stephen's Green", board.calls_[0][0].destination_);
  EXPECT_EQ(kCapture + 4min, board.calls_[0][0].arrival_);
  EXPECT_FALSE(board.calls_[0][0].due_);
  ASSERT_EQ(2U, board.calls_[1].size());
  EXPECT_EQ("The Point", board.calls_[1][0].destination_);
  EXPECT_EQ(kCapture, board.calls_[1][0].arrival_);
  EXPECT_TRUE(board.calls_[1][0].due_);
  EXPECT_EQ("Connolly", board.calls_[1][1].destination_);
  EXPECT_EQ(kCapture + 10min, board.calls_[1][1].arrival_);
  EXPECT_FALSE(board.calls_[1][1].due_);
}

TEST(luas_feed, uses_server_offset_when_present) {
  for (auto const* stamp : {"2026-12-12T15:32:47Z", "2026-12-12T16:32:47+01:00",
                            "2026-12-12 16:32:47.126+0100"}) {
    EXPECT_EQ(kCapture,
              parse_luas_board(xml(stamp), "SUI", kCapture).observed_);
  }
}

TEST(luas_feed, resolves_the_dublin_clock_change_against_the_capture) {
  auto const repeated = xml("2026-10-25T01:30:00");
  auto const first = date::sys_days{2026_y / 10 / 25} + 30min;
  auto const second = first + 1h;
  EXPECT_EQ(first, parse_luas_board(repeated, "SUI", first + 1s).observed_);
  EXPECT_EQ(second, parse_luas_board(repeated, "SUI", second + 1s).observed_);
  EXPECT_THROW(parse_luas_board(xml("2026-03-29T01:30:00"), "SUI",
                                date::sys_days{2026_y / 3 / 29} + 1h + 30min),
               std::runtime_error);
}

TEST(luas_feed, rejects_wrong_stop_stale_capture_and_broken_xml) {
  auto const body = xml("2026-12-12T15:32:47");
  EXPECT_THROW(parse_luas_board(body, "GOL", kCapture), std::runtime_error);
  EXPECT_THROW(parse_luas_board(body, "SUI", kCapture + 61s),
               std::runtime_error);
  EXPECT_THROW(parse_luas_board(body, "SUI", kCapture - 61s),
               std::runtime_error);
  EXPECT_THROW(parse_luas_board(body + "<extra/>", "SUI", kCapture),
               std::runtime_error);
  EXPECT_THROW(parse_luas_board("<!DOCTYPE stopInfo>" + body, "SUI", kCapture),
               std::runtime_error);
  EXPECT_THROW(
      parse_luas_board(body + std::string(100'000, ' '), "SUI", kCapture),
      std::runtime_error);
  EXPECT_THROW(parse_luas_board(body + '\0', "SUI", kCapture),
               std::runtime_error);
  EXPECT_THROW(parse_luas_board(xml("2026-12-12T15:32:47+00:00unexpected"),
                                "SUI", kCapture),
               std::runtime_error);
}

TEST(luas_feed, rejects_incomplete_duplicate_and_invalid_directions) {
  for (auto const* directions :
       {R"(<direction name="Inbound"/>)",
        R"(<direction name="Inbound"/><direction name="Inbound"/>)",
        R"(<direction name="Inbound"/><direction name="Unknown"/>)"}) {
    EXPECT_THROW(parse_luas_board(xml("2026-12-12T15:32:47", directions), "SUI",
                                  kCapture),
                 std::runtime_error);
  }
}

TEST(luas_feed, schedules_retry_after_from_receipt) {
  for (auto const status : {429U, 503U}) {
    auto schedule = luas_poll_schedule{};
    auto const sent = native_feed::clock::time_point{} + 12s;
    schedule.requested(sent);
    EXPECT_EQ(sent + 1s, schedule.next_);
    auto const received = sent + 4s;
    schedule.refused(received, status, 20s);
    EXPECT_EQ(received + 20s, schedule.next_);
  }
}

TEST(luas_feed, backs_off_after_failures_and_resets_after_success) {
  auto schedule = luas_poll_schedule{};
  auto now = native_feed::clock::time_point{};
  for (auto const delay : {1s, 5s, 10s, 20s, 40s, 60s, 60s}) {
    schedule.requested(now);
    schedule.failed(now);
    EXPECT_EQ(now + delay, schedule.next_);
    now = schedule.next_;
  }
  schedule.succeeded();
  schedule.requested(now);
  schedule.refused(now, 302U, std::nullopt);
  EXPECT_EQ(now + 1s, schedule.next_);
  schedule.failed(now);
  EXPECT_EQ(now + 1s, schedule.next_);
  schedule.refused(now, 503U, std::nullopt);
  EXPECT_EQ(now + 15s, schedule.next_);
}

}  // namespace
}  // namespace motis
