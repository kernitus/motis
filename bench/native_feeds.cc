#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <ratio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "boost/json/parse.hpp"

#include "date/date.h"
#include "fmt/format.h"

#include "nigiri/shapes_storage.h"
#include "nigiri/timetable.h"

#include "motis/rt/irishrail.h"
#include "motis/rt/luas_feed.h"
#include "motis/rt/luas_network.h"
#include "motis/rt/operator_schedule.h"
#include "motis/rt/stib_convert.h"
#include "motis/tag_lookup.h"

namespace fs = std::filesystem;
namespace gtfs = transit_realtime;
namespace n = nigiri;

namespace {

using clock_type = std::chrono::steady_clock;
using micros = std::chrono::duration<double, std::micro>;
using counts = std::pair<std::size_t, std::size_t>;

constexpr auto kWarmups = 2U;
constexpr auto kUsage = std::string_view{
    "Usage: motis-native-bench SAMPLE_DIR REPEATS STIB_EPOCH "
    "LUAS_CAPTURE_EPOCH LUAS_PUBLISH_EPOCH [IRELAND_TAG STIB_TAG]\n"
    "Use Unix seconds for all epochs. Dataset tags default to ie and stib.\n"
    "SAMPLE_DIR must contain data/tt.bin, data/tags.bin, the imported shape "
    "files, nta.pb, rail.xml, rail.time, stops.xml, WaitingTimes.json and "
    "VehiclePositions.json.\n"
    "Luas boards are survey/<stop>.xml. An optional survey/<stop>.time "
    "supplies that board's capture epoch in place of LUAS_CAPTURE_EPOCH.\n"
    "The two STIB JSON files must contain results arrays. rail.time holds "
    "the Irish Rail capture epoch.\n"
    "Each stage has two warm-up runs. File loading and STIB JSON parsing "
    "are outside the measurements. Vehicle updates use the warmed waiting "
    "state.\n"};

std::string read_file(fs::path const& path) {
  if (!fs::is_regular_file(path)) {
    throw std::runtime_error(
        fmt::format("Expected a file at {}", path.string()));
  }
  auto file = std::ifstream{path, std::ios::binary};
  if (!file) {
    throw std::runtime_error(fmt::format("Unable to open {}", path.string()));
  }
  return std::string{std::istreambuf_iterator<char>{file}, {}};
}

template <typename Int>
Int positive_integer(std::string_view text, std::string_view const name) {
  constexpr auto whitespace = std::string_view{" \r\n\t"};
  auto const first = text.find_first_not_of(whitespace);
  if (first != std::string_view::npos) {
    text = text.substr(first, text.find_last_not_of(whitespace) - first + 1U);
    auto value = Int{};
    auto const end = text.data() + text.size();
    auto const [last, error] = std::from_chars(text.data(), end, value);
    if (error == std::errc{} && last == end && value > 0) {
      return value;
    }
  }
  throw std::runtime_error(fmt::format("{} must be a positive integer", name));
}

date::sys_seconds epoch(std::string_view const text,
                        std::string_view const name) {
  using seconds = std::chrono::seconds;
  auto const time =
      date::sys_seconds{seconds{positive_integer<seconds::rep>(text, name)}};
  if (time >= date::sys_days{date::year::max() / date::December / 31}) {
    throw std::runtime_error(
        fmt::format("{} is outside the supported date range", name));
  }
  return time;
}

boost::json::array records(fs::path const& path) {
  auto const body = read_file(path);
  try {
    auto result = boost::json::parse(body);
    return std::move(result.at("results").as_array());
  } catch (std::exception const& error) {
    throw std::runtime_error(
        fmt::format("{}: {}", path.string(), error.what()));
  }
}

n::source_idx_t source(motis::tag_lookup const& tags,
                       std::string_view const tag) {
  auto const src = tags.get_src(tag);
  if (src == n::source_idx_t::invalid()) {
    throw std::runtime_error(fmt::format("Unknown dataset tag {}", tag));
  }
  return src;
}

template <typename Work, typename Observe>
void measure(std::string_view const name,
             std::size_t const repeats,
             std::string_view const primary,
             std::string_view const secondary,
             Work work,
             Observe observe) {
  for (auto i = 0U; i != kWarmups; ++i) {
    work();
  }
  auto times = std::vector<micros>{};
  times.reserve(repeats);
  auto expected = std::optional<counts>{};
  auto const wall_start = clock_type::now();
  for (auto i = std::size_t{0}; i != repeats; ++i) {
    auto const start = clock_type::now();
    decltype(auto) result = work();
    auto const elapsed = clock_type::now() - start;
    auto const observed = observe(result);
    if (expected && observed != *expected) {
      throw std::runtime_error(
          fmt::format("{} counts changed on run {}", name, i + 1U));
    }
    expected = observed;
    times.emplace_back(elapsed);
  }
  auto const wall = micros{clock_type::now() - wall_start};
  std::ranges::sort(times);
  auto const percentile = [&](double const fraction) {
    auto const rank = std::ceil(fraction * static_cast<double>(times.size()));
    return times[static_cast<std::size_t>(rank) - 1U].count();
  };
  fmt::print("{} {}={}", name, primary, expected->first);
  if (!secondary.empty()) {
    fmt::print(" {}={}", secondary, expected->second);
  }
  fmt::print(" wall_us={:.3f} p50_us={:.3f} p95_us={:.3f} p99_us={:.3f}\n",
             wall.count(), percentile(0.50), percentile(0.95),
             percentile(0.99));
}

counts feed_size(gtfs::FeedMessage const& feed) {
  return {static_cast<std::size_t>(feed.entity_size()), 0U};
}

struct board_sample {
  std::string code_;
  std::string xml_;
  date::sys_seconds captured_;
};

void benchmark(fs::path const& samples,
               std::size_t const repeats,
               date::sys_seconds const stib_at,
               date::sys_seconds const luas_capture,
               date::sys_seconds const luas_at,
               std::string_view const ireland_tag,
               std::string_view const stib_tag) {
  auto const data = samples / "data";
  auto const tags = motis::tag_lookup::read(data / "tags.bin");
  auto tt = n::timetable::read(data / "tt.bin");
  tt->resolve();
  auto const shapes = n::shapes_storage{data, cista::mmap::protection::READ};
  auto const ireland = source(*tags, ireland_tag);
  auto const stib = source(*tags, stib_tag);

  auto const rail_time = samples / "rail.time";
  auto const rail_at = epoch(read_file(rail_time), rail_time.string());
  auto const rail_xml = read_file(samples / "rail.xml");
  auto const nta_pb = read_file(samples / "nta.pb");
  auto const waiting = records(samples / "WaitingTimes.json");
  auto const vehicles = records(samples / "VehiclePositions.json");

  auto schedule = motis::operator_schedule{*tt, ireland, "10000"};
  auto network = motis::luas_network{schedule};
  auto const stops = network.map_stops(read_file(samples / "stops.xml"));
  auto const survey = samples / "survey";
  auto board_samples = std::vector<board_sample>{};
  for (auto const& stop : network.stops()) {
    auto const xml = survey / (stop.code_ + ".xml");
    if (!fs::exists(xml)) {
      continue;
    }
    auto const time = survey / (stop.code_ + ".time");
    auto const captured =
        fs::exists(time) ? epoch(read_file(time), time.string()) : luas_capture;
    board_samples.push_back({stop.code_, read_file(xml), captured});
  }
  auto const parse_boards = [&] {
    auto parsed = motis::luas_boards{};
    for (auto const& board : board_samples) {
      try {
        parsed.emplace(
            board.code_,
            motis::parse_luas_board(board.xml_, board.code_, board.captured_));
      } catch (std::exception const& error) {
        throw std::runtime_error(
            fmt::format("Luas board {}: {}", board.code_, error.what()));
      }
    }
    return parsed;
  };
  auto const boards = parse_boards();
  auto const fresh = std::ranges::count_if(boards, [&](auto const& entry) {
    auto const observed = entry.second.observed_;
    return observed <= luas_at && luas_at - observed <= motis::kLuasBoardAge;
  });
  if (fresh == 0) {
    throw std::runtime_error(
        "No mapped Luas boards are fresh at the publication epoch");
  }
  fmt::print(
      "repeats={} warmups={} rail_epoch={} stib_epoch={} "
      "luas_capture_epoch={} luas_publish_epoch={} "
      "luas_stops={} luas_mapped_stops={} luas_fresh_boards={}\n",
      repeats, kWarmups, rail_at.time_since_epoch().count(),
      stib_at.time_since_epoch().count(),
      luas_capture.time_since_epoch().count(),
      luas_at.time_since_epoch().count(), stops, network.stops().size(), fresh);

  measure("luas_board_xml", repeats, "boards", "forecasts", parse_boards,
          [](motis::luas_boards const& parsed) {
            auto forecasts = std::size_t{0};
            for (auto const& entry : parsed) {
              for (auto const& calls : entry.second.calls_) {
                forecasts += calls.size();
              }
            }
            return counts{parsed.size(), forecasts};
          });
  auto matcher = motis::luas_matcher{schedule, network};
  measure(
      "luas_match", repeats, "trip_updates", "",
      [&] { return matcher.convert(boards, luas_at); }, feed_size);

  auto const filter = motis::luas_filter{*tt, ireland};
  measure(
      "nta_parse_filter", repeats, "kept_entities", "removed_trip_updates",
      [&] {
        auto feed = gtfs::FeedMessage{};
        if (!feed.ParseFromString(nta_pb)) {
          throw std::runtime_error("Invalid GTFS Realtime message in nta.pb");
        }
        auto const filtered = filter.remove(feed);
        return counts{static_cast<std::size_t>(feed.entity_size()),
                      filtered.removed_};
      },
      [](counts const result) { return result; });

  auto const rail = motis::irishrail{*tt, ireland};
  measure(
      "irishrail_convert", repeats, "positions", "",
      [&] { return rail.convert(rail_xml, rail_at); }, feed_size);

  auto converter = motis::stib_converter{*tt, &shapes, stib};
  measure(
      "stib_waiting", repeats, "trip_updates", "records",
      [&]() -> gtfs::FeedMessage const& {
        converter.waiting(waiting, stib_at);
        return converter.current(stib_at);
      },
      [&](gtfs::FeedMessage const& feed) {
        return counts{feed_size(feed).first, waiting.size()};
      });
  measure(
      "stib_vehicle_only", repeats, "positions", "records",
      [&]() -> gtfs::FeedMessage const& {
        converter.vehicles(vehicles, stib_at);
        return converter.current(stib_at);
      },
      [&](gtfs::FeedMessage const& feed) {
        auto const positions = std::ranges::count_if(
            feed.entity(),
            [](auto const& entry) { return entry.has_vehicle(); });
        return counts{static_cast<std::size_t>(positions), vehicles.size()};
      });
  measure(
      "stib_cached_read", repeats, "entities", "",
      [&]() -> gtfs::FeedMessage const& { return converter.current(stib_at); },
      feed_size);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view{argv[1]} == "--help") {
    fmt::print("{}", kUsage);
    return 0;
  }
  if (argc != 6 && argc != 8) {
    fmt::print(stderr, "{}", kUsage);
    return 2;
  }
  try {
    benchmark(argv[1], positive_integer<std::size_t>(argv[2], "REPEATS"),
              epoch(argv[3], "STIB_EPOCH"),
              epoch(argv[4], "LUAS_CAPTURE_EPOCH"),
              epoch(argv[5], "LUAS_PUBLISH_EPOCH"), argc == 8 ? argv[6] : "ie",
              argc == 8 ? argv[7] : "stib");
  } catch (std::exception const& error) {
    fmt::print(stderr, "motis-native-bench: {}\n", error.what());
    return 1;
  }
}
