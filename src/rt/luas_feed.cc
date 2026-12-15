#include "motis/rt/luas_feed.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <locale>
#include <map>
#include <sstream>

#include "boost/url/url.hpp"
#include "nigiri/logging.h"
#include "date/tz.h"
#include "pugixml.hpp"
#include "utf8proc.h"
#include "utl/verify.h"

#include "motis/rt/luas_network.h"
#include "motis/rt/operator_schedule.h"

namespace asio = boost::asio;
using namespace std::chrono_literals;

namespace motis {
namespace {

constexpr auto kResponseLimit = 100'000U;
constexpr auto kMinInterval = 1s;
constexpr auto kTimeout = 8s;
constexpr auto kDiscoveryRetry = 300s;
constexpr auto kPublishInterval = 15s;
constexpr auto kStaleFeed = 180s;
constexpr auto kCaptureSkew = 60s;

date::sys_seconds wall_now() {
  return date::floor<std::chrono::seconds>(std::chrono::system_clock::now());
}

bool valid_utf8(std::string_view const xml) {
  auto const* pos = reinterpret_cast<utf8proc_uint8_t const*>(xml.data());
  auto const* end = pos + xml.size();
  while (pos != end) {
    auto character = utf8proc_int32_t{};
    auto const length = utf8proc_iterate(pos, end - pos, &character);
    if (length <= 0 || character == 0) {
      return false;
    }
    pos += length;
  }
  return true;
}

template <typename Time>
std::optional<Time> parse_time(std::string_view const value,
                               char const* const format) {
  auto in = std::istringstream{std::string{value}};
  in.imbue(std::locale::classic());
  auto out = Time{};
  if ((in >> date::parse(format, out)) &&
      in.peek() == std::char_traits<char>::eof()) {
    return out;
  }
  return std::nullopt;
}

date::sys_seconds forecast_time(std::string_view const value,
                                date::sys_seconds captured_at) {
  using micros = std::chrono::microseconds;
  using instant = date::sys_time<micros>;
  auto normalised = std::string{value};
  if (normalised.size() > 10U && normalised[10] == ' ') {
    normalised[10] = 'T';
  }
  for (auto const* format : {"%FT%TZ", "%FT%T%Ez", "%FT%T%z"}) {
    if (auto const time = parse_time<instant>(normalised, format); time) {
      return date::floor<std::chrono::seconds>(*time);
    }
  }
  auto const local = parse_time<date::local_time<micros>>(normalised, "%FT%T");
  utl::verify_silent(local.has_value(), "invalid Luas forecast timestamp");
  static auto const* dublin = date::locate_zone("Europe/Dublin");
  auto const info = dublin->get_info(*local);
  utl::verify_silent(info.result != date::local_info::nonexistent,
                     "Luas forecast falls in a skipped Dublin hour");
  auto const earlier = dublin->to_sys(*local, date::choose::earliest);
  auto const later = dublin->to_sys(*local, date::choose::latest);
  auto const closest = std::chrono::abs(earlier - captured_at) <=
                               std::chrono::abs(later - captured_at)
                           ? earlier
                           : later;
  return date::floor<std::chrono::seconds>(closest);
}

struct luas_feed final : native_feed {
  luas_feed(nigiri::timetable const& tt,
            nigiri::source_idx_t const src,
            config::timetable::dataset::rt const& ep)
      : timetable_{tt, src, "10000"},
        network_{timetable_},
        matcher_{timetable_, network_},
        url_{ep.url_},
        headers_{ep.headers_.value_or(headers_t{})} {}

  asio::awaitable<clock::time_point> poll() override {
    if (network_.stops().empty()) {
      co_return co_await discover();
    }
    auto const now = clock::now();
    if (now >= next_publish_) {
      next_publish_ = now + kPublishInterval;
      publish(wall_now());
    }
    if (clock::now() >= requests_.next_) {
      auto const& code = network_.stops()[next_stop_].code_;
      next_stop_ = (next_stop_ + 1U) % network_.stops().size();
      co_await fetch_board(code);
    }
    co_return std::min(requests_.next_, next_publish_);
  }

  transit_realtime::FeedMessage const& current(date::sys_seconds now) override {
    if (now < expires_) {
      return latest_;
    }
    auto* header = empty_.mutable_header();
    header->set_gtfs_realtime_version("2.0");
    header->set_incrementality(transit_realtime::FeedHeader::FULL_DATASET);
    header->set_timestamp(now.time_since_epoch().count());
    return empty_;
  }

private:
  asio::awaitable<clock::time_point> discover() {
    auto retry = kDiscoveryRetry;
    try {
      auto const reply = co_await fetch(url_ + "?action=stops&encrypt=false",
                                        headers_, kResponseLimit, kTimeout);
      if (reply.status_ == 200U) {
        auto const total = network_.map_stops(reply.body_);
        auto const mapped = network_.stops().size();
        nigiri::log(nigiri::log_lvl::info, "motis.rt",
                    "Luas mapped {} of {} stops", mapped, total);
        if (mapped != 0U) {
          co_return clock::now() + kMinInterval;
        }
      } else {
        retry = std::max(retry, reply.retry_after_.value_or(0s));
        nigiri::log(nigiri::log_lvl::error, "motis.rt",
                    "Luas stop discovery returned HTTP {}", reply.status_);
      }
    } catch (std::exception const&) {
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "Luas stop discovery failed");
    }
    co_return clock::now() + retry;
  }

  asio::awaitable<void> fetch_board(std::string const& code) {
    auto url = boost::urls::url{url_};
    auto params = url.params();
    params.append(
        {{"action", "forecast"}, {"stop", code}, {"encrypt", "false"}});
    auto const captured = wall_now();
    requests_.requested(clock::now());
    ++attempts_;
    auto received = false;
    try {
      auto const reply = co_await fetch(std::string{url.buffer()}, headers_,
                                        kResponseLimit, kTimeout);
      if (reply.status_ == 200U) {
        received = true;
        boards_.insert_or_assign(code,
                                 parse_luas_board(reply.body_, code, captured));
        ++responses_;
        requests_.succeeded();
      } else {
        ++http_errors_[reply.status_];
        requests_.refused(clock::now(), reply.status_, reply.retry_after_);
      }
    } catch (std::exception const&) {
      ++(received ? invalid_ : transport_errors_);
      requests_.failed(clock::now());
    }
  }

  void publish(date::sys_seconds const now) {
    auto oldest = now;
    auto fresh = 0U;
    for (auto const& [_, board] : boards_) {
      if (board.observed_ <= now && now - board.observed_ <= kLuasBoardAge) {
        ++fresh;
        oldest = std::min(oldest, board.observed_);
      }
    }
    try {
      latest_ = matcher_.convert(boards_, now);
      expires_ = fresh == 0U ? now : oldest + kStaleFeed;
    } catch (std::exception const&) {
      nigiri::log(nigiri::log_lvl::error, "motis.rt",
                  "Luas forecast publication failed");
      return;
    }
    auto const steady_now = clock::now();
    if (!next_summary_) {
      next_summary_ = steady_now + 90s;
    } else if (steady_now >= *next_summary_) {
      auto red = 0U;
      auto green = 0U;
      auto forecasts = std::size_t{};
      for (auto const& [code, board] : boards_) {
        if (board.observed_ > now || now - board.observed_ > kLuasBoardAge) {
          continue;
        }
        auto const line = network_.line(code);
        red += line == "RED";
        green += line == "GREEN";
        for (auto const& calls : board.calls_) {
          forecasts += calls.size();
        }
      }
      nigiri::log(nigiri::log_lvl::info, "motis.rt",
                  "Luas forecasts at {} of {} stops ({} Red, {} Green), "
                  "{} forecasts, {} trip updates, {} "
                  "successful requests out of {}, {} invalid responses, "
                  "{} transport errors",
                  fresh, network_.stops().size(), red, green, forecasts,
                  latest_.entity_size(), responses_, attempts_, invalid_,
                  transport_errors_);
      for (auto const& [status, count] : http_errors_) {
        nigiri::log(nigiri::log_lvl::info, "motis.rt",
                    "Luas HTTP {}: {} responses", status, count);
      }
      http_errors_.clear();
      attempts_ = responses_ = invalid_ = transport_errors_ = 0U;
      next_summary_ = steady_now + 1h;
    }
  }

  operator_schedule timetable_;
  luas_network network_;
  luas_matcher matcher_;
  std::string url_;
  headers_t headers_;
  std::size_t next_stop_{};
  luas_poll_schedule requests_;
  clock::time_point next_publish_{};
  std::optional<clock::time_point> next_summary_;
  date::sys_seconds expires_{};
  luas_boards boards_;
  transit_realtime::FeedMessage latest_;
  transit_realtime::FeedMessage empty_;
  unsigned attempts_{};
  unsigned responses_{};
  unsigned invalid_{};
  unsigned transport_errors_{};
  std::map<unsigned, unsigned> http_errors_;
};

}  // namespace

luas_board parse_luas_board(std::string_view const xml,
                            std::string_view const expected_stop,
                            date::sys_seconds const captured_at) {
  utl::verify_silent(!xml.empty() && xml.size() <= kResponseLimit &&
                         !xml.contains("<!DOCTYPE") && valid_utf8(xml),
                     "invalid Luas forecast XML");
  auto doc = pugi::xml_document{};
  utl::verify_silent(
      static_cast<bool>(doc.load_buffer(
          xml.data(), xml.size(), pugi::parse_default, pugi::encoding_utf8)),
      "malformed Luas forecast XML");
  auto const root = doc.document_element();
  utl::verify_silent(std::string_view{root.name()} == "stopInfo" &&
                         std::string_view{root.attribute("stopAbv").value()} ==
                             expected_stop &&
                         std::count_if(doc.begin(), doc.end(),
                                       [](pugi::xml_node const node) {
                                         return node.type() ==
                                                pugi::node_element;
                                       }) == 1,
                     "unexpected Luas forecast stop");
  auto const created =
      forecast_time(root.attribute("created").value(), captured_at);
  utl::verify_silent(std::chrono::abs(created - captured_at) <= kCaptureSkew,
                     "Luas forecast timestamp outside capture window");
  auto board = luas_board{.observed_ = created, .calls_ = {}};
  auto seen = std::array<bool, 2>{};
  for (auto const direction : root.children("direction")) {
    auto const name = std::string_view{direction.attribute("name").value()};
    utl::verify_silent(name == "Inbound" || name == "Outbound",
                       "unknown Luas forecast direction");
    auto const index = name == "Inbound" ? 1U : 0U;
    utl::verify_silent(!seen[index], "duplicate Luas forecast direction");
    seen[index] = true;
    for (auto const tram : direction.children("tram")) {
      auto const countdown = tram.attribute("dueMins");
      utl::verify_silent(static_cast<bool>(countdown),
                         "missing Luas forecast countdown");
      auto const value = std::string_view{countdown.value()};
      auto const due = value == "DUE";
      auto minutes = 0U;
      if (!due) {
        auto const end = value.data() + value.size();
        auto const [last, error] = std::from_chars(value.data(), end, minutes);
        // The API also supplies messages such as "No trams forecast".
        if (value.size() > 3U || last != end || error != std::errc{}) {
          continue;
        }
      }
      auto const destination = tram.attribute("destination");
      utl::verify_silent(static_cast<bool>(destination),
                         "missing Luas forecast destination");
      board.calls_[index].push_back({destination.value(),
                                     created + minutes * 1min,
                                     due || minutes == 0U});
    }
  }
  utl::verify_silent(seen[0] && seen[1], "incomplete Luas forecast directions");
  return board;
}

void luas_poll_schedule::requested(time_point const now) {
  next_ = now + kMinInterval;
}

void luas_poll_schedule::succeeded() { failures_ = 0U; }

void luas_poll_schedule::failed(time_point const received,
                                std::chrono::seconds const minimum) {
  constexpr auto delays = std::array{1s, 5s, 10s, 20s, 40s, 60s};
  auto const delay = delays[failures_];
  if (failures_ + 1U < delays.size()) {
    ++failures_;
  }
  next_ = received + std::max(delay, minimum);
}

void luas_poll_schedule::refused(
    time_point const received,
    unsigned const status,
    std::optional<std::chrono::seconds> const retry_after) {
  if (status == 429U || status == 503U) {
    failed(received, retry_after.value_or(15s));
  } else if (status >= 500U || status == 401U || status == 403U) {
    failed(received);
  }
}

std::shared_ptr<native_feed> make_luas_feed(
    nigiri::timetable const& tt,
    nigiri::source_idx_t const src,
    config::timetable::dataset::rt const& ep) {
  return std::make_shared<luas_feed>(tt, src, ep);
}

}  // namespace motis
