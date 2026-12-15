#include "motis/rt/stib_convert.h"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "boost/system/system_error.hpp"
#include "utf8proc.h"

#include "motis/rt/stib_json.h"
#include "motis/rt/stib_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;

constexpr auto kLanguages = std::array<std::string_view, 3>{"en", "fr", "nl"};
constexpr auto kHeadlineMin = 30U;
constexpr auto kHeadlineMax = 120U;

struct character {
  utf8proc_int32_t value_;
  std::size_t width_;
};

character next_character(std::string_view const text, std::size_t const pos) {
  auto value = utf8proc_int32_t{};
  auto const width = utf8proc_iterate(
      reinterpret_cast<utf8proc_uint8_t const*>(text.data() + pos),
      text.size() - pos, &value);
  if (width <= 0) {
    throw std::invalid_argument{"invalid UTF-8 in STIB notice"};
  }
  return {value, static_cast<std::size_t>(width)};
}

bool whitespace(utf8proc_int32_t const cp) {
  auto const category = utf8proc_category(cp);
  return (cp >= 9 && cp <= 13) || (cp >= 28 && cp <= 31) || cp == 0x85 ||
         category == UTF8PROC_CATEGORY_ZS || category == UTF8PROC_CATEGORY_ZL ||
         category == UTF8PROC_CATEGORY_ZP;
}

std::string_view trim(std::string_view const text) {
  auto first = std::optional<std::size_t>{};
  auto last = std::size_t{0};
  for (auto pos = std::size_t{0}; pos != text.size();) {
    auto const [cp, size] = next_character(text, pos);
    if (!whitespace(cp)) {
      if (!first) {
        first = pos;
      }
      last = pos + size;
    }
    pos += size;
  }
  return first ? text.substr(*first, last - *first) : std::string_view{};
}

std::string headline(std::string_view const body) {
  auto result = std::string{};
  auto count = 0U;
  auto limit = std::size_t{0};
  auto sentence_end = false;
  auto between_sentences = false;
  for (auto pos = std::size_t{0}; pos != body.size();) {
    auto const [cp, size] = next_character(body, pos);
    if (between_sentences && whitespace(cp)) {
      pos += size;
      continue;
    }
    if (sentence_end && whitespace(cp)) {
      if (count >= kHeadlineMin) {
        break;
      }
      result.push_back(' ');
      between_sentences = true;
    } else {
      result.append(body.substr(pos, size));
      between_sentences = false;
    }
    sentence_end = cp == '.' || cp == '?' || cp == '!';
    if (++count == kHeadlineMax) {
      limit = result.size();
    }
    pos += size;
  }
  if (count > kHeadlineMax) {
    result.resize(limit);
    if (auto const last_space = result.rfind(' ');
        last_space != std::string::npos) {
      result.resize(last_space);
    }
    result += "…";
  }
  return result;
}

std::vector<std::string> ids(boost::json::value const& list) {
  auto found = std::set<std::string, std::less<>>{};
  auto result = std::vector<std::string>{};
  for (auto const& item : stib_json::list(list)) {
    auto id = stib_json::text(stib_json::field(item, "id"));
    if (id.empty()) {
      throw std::invalid_argument{"missing id in STIB notice"};
    }
    if (found.insert(id).second) {
      result.push_back(std::move(id));
    }
  }
  return result;
}

struct notice {
  std::string id_;
  std::vector<std::string> lines_, points_;
  std::array<std::string, kLanguages.size()> descriptions_;
};

notice read_notice(boost::json::value const& value) {
  auto result = notice{.id_ = stib_json::text(stib_json::field(value, "id")),
                       .lines_ = ids(stib_json::field(value, "lines")),
                       .points_ = ids(stib_json::field(value, "points")),
                       .descriptions_ = {}};
  for (auto const& item : stib_json::list(stib_json::field(value, "content"))) {
    for (auto const& texts : stib_json::list(stib_json::field(item, "text"))) {
      for (auto i = 0U; i != kLanguages.size(); ++i) {
        auto const& value = stib_json::field(texts, kLanguages[i]);
        if (value.is_string()) {
          auto const part = trim(value.as_string());
          if (!part.empty()) {
            auto& desc = result.descriptions_[i];
            if (!desc.empty()) {
              desc.push_back('\n');
            }
            desc.append(part);
          }
        }
      }
    }
  }
  return result;
}

}  // namespace

void stib_alerts(stib_schedule const& schedule,
                 boost::json::array const& records,
                 transit_realtime::FeedMessage& feed,
                 stib_report* const diagnostics) {
  auto ignored = stib_report{};
  auto& report = diagnostics == nullptr ? ignored : *diagnostics;
  auto seen = std::set<std::string, std::less<>>{};
  for (auto const& record : records) {
    auto current = std::optional<notice>{};
    try {
      current.emplace(read_notice(record));
    } catch (std::invalid_argument const&) {
      ++report["alert: bad record"];
      continue;
    } catch (boost::system::system_error const&) {
      ++report["alert: bad record"];
      continue;
    }
    auto const& [id, lines, points, descriptions] = *current;
    if (id.empty()) {
      ++report["alert: bad record"];
      continue;
    }
    if (!seen.insert(id).second) {
      ++report["alert: duplicate"];
      continue;
    }

    auto routes = std::vector<n::route_id_idx_t>{};
    for (auto const& line : lines) {
      auto const found = schedule.routes(line);
      if (found.empty()) {
        ++report["alert: unknown line"];
      }
      routes.insert(end(routes), begin(found), end(found));
    }
    auto const single_line = lines.size() == 1U && !routes.empty();
    auto const filter = single_line ? stib_schedule::route_span{routes}
                                    : stib_schedule::route_span{};
    auto stops = stib_schedule::stop_list{};
    for (auto const& point : points) {
      auto const stop = schedule.resolve_stop(point, filter);
      if (!stop) {
        ++report["alert: unknown stop"];
      } else if (std::ranges::find(stops, *stop) == end(stops)) {
        stops.push_back(*stop);
      }
    }
    if (routes.empty() && stops.empty()) {
      ++report["alert: no resolvable line or stop"];
      continue;
    }
    if (std::ranges::all_of(descriptions, &std::string::empty)) {
      ++report["alert: no text"];
      continue;
    }

    auto* const entry = feed.add_entity();
    entry->set_id("alert-" + id);
    auto* const alert = entry->mutable_alert();
    alert->set_effect(transit_realtime::Alert::UNKNOWN_EFFECT);
    auto const selector = [&](std::optional<n::route_id_idx_t> const route,
                              std::optional<n::location_idx_t> const stop) {
      auto* const target = alert->add_informed_entity();
      if (route) {
        target->set_route_id(schedule.route_id(*route));
      }
      if (stop) {
        target->set_stop_id(schedule.schedule_.stop_id(*stop));
      }
    };
    if (single_line && !stops.empty()) {
      // A diversion can name a stop the route no longer serves. Leave the
      // stop visible even when there is no corresponding scheduled call.
      for (auto const stop : stops) {
        auto added = false;
        for (auto const route : routes) {
          if (schedule.serves(route, stop)) {
            selector(route, stop);
            added = true;
          }
        }
        if (!added) {
          selector(std::nullopt, stop);
        }
      }
    } else {
      // A separate selector for each route or stop avoids a cross product.
      for (auto const route : routes) {
        selector(route, std::nullopt);
      }
      for (auto const stop : stops) {
        selector(std::nullopt, stop);
      }
    }

    for (auto i = 0U; i != kLanguages.size(); ++i) {
      if (descriptions[i].empty()) {
        continue;
      }
      auto* const title = alert->mutable_header_text()->add_translation();
      title->set_language(kLanguages[i]);
      title->set_text(headline(descriptions[i]));
      auto* const body = alert->mutable_description_text()->add_translation();
      body->set_language(kLanguages[i]);
      body->set_text(descriptions[i]);
    }
    ++report["alerts"];
  }
}

}  // namespace motis
