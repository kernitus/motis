#include "motis/rt/stib_schedule.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <set>
#include <tuple>

#include "date/tz.h"
#include "utf8proc.h"

#include "utl/verify.h"

#include "nigiri/timetable.h"
#include "nigiri/translations_view.h"

namespace motis {
namespace n = nigiri;
namespace {

bool space(utf8proc_int32_t const cp) {
  auto const category = utf8proc_category(cp);
  return (cp >= 9 && cp <= 13) || (cp >= 28 && cp <= 31) || cp == 0x85 ||
         category == UTF8PROC_CATEGORY_ZS || category == UTF8PROC_CATEGORY_ZL ||
         category == UTF8PROC_CATEGORY_ZP;
}

bool word(utf8proc_int32_t const cp) {
  auto const category = utf8proc_category(cp);
  return cp == '_' ||
         (category >= UTF8PROC_CATEGORY_LU &&
          category <= UTF8PROC_CATEGORY_LO) ||
         (category >= UTF8PROC_CATEGORY_ND && category <= UTF8PROC_CATEGORY_NO);
}

bool saint(std::string_view const text) {
  return text == "saint" || text == "sainte" || text == "sint" ||
         text == "st" || text == "ste";
}

std::string_view stop_number(std::string_view const id, bool const live) {
  auto const suffix = id.find_first_not_of("0123456789");
  auto const number = id.substr(0U, suffix);
  if (number.empty()) {
    return {};
  }
  auto const letters = id.substr(number.size());
  if ((live && letters.size() > 1U) ||
      letters.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") !=
          std::string_view::npos) {
    return {};
  }
  auto const nonzero = number.find_first_not_of('0');
  return nonzero == std::string_view::npos ? number.substr(0U, 1U)
                                           : number.substr(nonzero);
}

bool is_platform(n::timetable const& tt, n::location_idx_t const stop) {
  auto const type = tt.locations_.types_[stop];
  return type == n::location_type::kTrack ||
         (type == n::location_type::kStation &&
          tt.locations_.children_[stop].empty());
}

date::sys_days service_day(date::sys_seconds const now) {
  static auto const* const brussels = date::locate_zone("Europe/Brussels");
  return date::sys_days{
      date::floor<date::days>(brussels->to_local(now)).time_since_epoch()};
}

}  // namespace

std::string stib_normalise(std::string_view const text) {
  if (text.empty()) {
    return {};
  }
  auto* output = static_cast<utf8proc_uint8_t*>(nullptr);
  auto const size = utf8proc_map(
      reinterpret_cast<utf8proc_uint8_t const*>(text.data()), text.size(),
      &output,
      static_cast<utf8proc_option_t>(UTF8PROC_COMPAT | UTF8PROC_DECOMPOSE |
                                     UTF8PROC_STRIPMARK | UTF8PROC_CASEFOLD));
  auto const buffer = std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)>{
      output, std::free};
  utl::verify(size >= 0, "Invalid STIB text encoding");
  auto next = [&](utf8proc_ssize_t const i) {
    auto codepoint = utf8proc_int32_t{};
    auto const bytes = utf8proc_iterate(output + i, size - i, &codepoint);
    return std::pair{codepoint, bytes};
  };
  auto result = std::string{};
  auto separator = false;
  for (auto i = utf8proc_ssize_t{0}; i < size;) {
    auto const start = i;
    auto const [cp, length] = next(i);
    i += length;
    if (space(cp)) {
      separator = !result.empty();
      continue;
    }
    if (separator) {
      result.push_back(' ');
      separator = false;
    }
    auto const is_word = word(cp);
    while (is_word && i < size) {
      auto const [following, bytes] = next(i);
      if (!word(following)) {
        break;
      }
      i += bytes;
    }
    auto const part =
        std::string_view{reinterpret_cast<char const*>(output + start),
                         static_cast<std::size_t>(i - start)};
    result.append(saint(part) ? std::string_view{"saint"} : part);
  }
  return result;
}

date::sys_seconds stib_call::time() const {
  auto const& call = run_->calls_[index_];
  return call.arrival_ ? *call.arrival_ : *call.departure_;
}

stib_schedule::stib_schedule(n::timetable const& tt, n::source_idx_t const src)
    : schedule_{tt, src} {
  if (to_idx(src) >= tt.route_ids_.size()) {
    return;
  }
  auto const& ids = tt.route_ids_[src];
  for (auto i = 0U; i != ids.route_id_short_names_.size(); ++i) {
    auto const route = n::route_id_idx_t{i};
    auto const line =
        tt.get_default_translation(ids.route_id_short_names_[route]);
    if (!line.empty()) {
      routes_by_line_[line].push_back(route);
    }
  }
  for (auto const stop : schedule_.locations_) {
    if (!is_platform(tt, stop)) {
      continue;
    }
    auto const name = schedule_.stop_name(stop);
    if (!name.empty()) {
      by_name_[name].push_back(stop);
    }
    auto const number = stop_number(schedule_.stop_id(stop), false);
    if (!number.empty()) {
      by_number_[number].push_back(stop);
    }
  }
}

void stib_schedule::refresh(date::sys_seconds const now) {
  auto const today = service_day(now);
  if (day_ == today) {
    return;
  }
  day_.reset();
  calls_.clear();
  headsigns_.clear();
  patterns_.clear();
  projected_.clear();

  auto const& tt = schedule_.tt_;
  using pattern_key =
      std::pair<n::route_id_idx_t,
                std::vector<std::pair<n::location_idx_t, std::uint32_t>>>;
  auto patterns = std::map<pattern_key, std::size_t>{};
  for (auto const day : {today - date::days{1}, today}) {
    for (auto const& run : schedule_.runs(day)) {
      auto const route = tt.trip_route_id_[run.trip_];
      auto const headsign = run.calls_.front().headsign_;
      auto [names, inserted] = headsigns_.try_emplace(headsign);
      if (inserted) {
        for (auto const [language, text] :
             n::get_translation_view(tt, headsign)) {
          auto name = stib_normalise(text);
          if (!name.empty()) {
            names->second.push_back(std::move(name));
          }
        }
        std::ranges::sort(names->second);
        auto const tail = std::ranges::unique(names->second);
        names->second.erase(tail.begin(), tail.end());
      }
      if (!patterns_.contains(run.trip_)) {
        auto key = pattern_key{route, {}};
        key.second.reserve(run.calls_.size());
        for (auto const& call : run.calls_) {
          key.second.emplace_back(call.stop_, call.sequence_);
        }
        auto const [pattern, _] =
            patterns.try_emplace(std::move(key), patterns.size());
        patterns_.emplace(run.trip_, pattern->second);
      }
      for (auto i = n::stop_idx_t{0}; i != run.calls_.size(); ++i) {
        calls_[{route, run.calls_[i].stop_}].push_back({&run, i});
      }
    }
  }
  for (auto& [key, calls] : calls_) {
    std::ranges::sort(calls, [](stib_call const& a, stib_call const& b) {
      return std::tuple{a.time(), a.run_->service_day_, a.run_->trip_,
                        a.index_} < std::tuple{b.time(), b.run_->service_day_,
                                               b.run_->trip_, b.index_};
    });
  }
  day_ = today;
}

stib_schedule::route_span stib_schedule::routes(
    std::string_view const line) const {
  auto const found = routes_by_line_.find(line);
  return found == routes_by_line_.end() ? route_span{} : found->second;
}

std::string_view stib_schedule::route_id(n::route_id_idx_t const route) const {
  return schedule_.tt_.route_ids_[schedule_.src_].ids_.get(route);
}

std::span<stib_call const> stib_schedule::calls(
    n::route_id_idx_t const route, n::location_idx_t const stop) const {
  auto const found = calls_.find({route, stop});
  return found == calls_.end() ? std::span<stib_call const>{} : found->second;
}

bool stib_schedule::serves(n::route_id_idx_t const route,
                           n::location_idx_t const stop) const {
  return calls_.contains({route, stop});
}

stib_schedule::stop_list stib_schedule::platforms(
    std::string_view const live_id) const {
  auto const number = stop_number(live_id, true);
  auto const found = by_number_.find(number);
  auto result = found == by_number_.end() ? stop_list{} : found->second;
  auto const exact = schedule_.find_stop(live_id);
  if (exact && is_platform(schedule_.tt_, *exact) &&
      std::ranges::find(result, *exact) == result.end()) {
    result.push_back(*exact);
  }
  return result;
}

std::optional<n::location_idx_t> stib_schedule::resolve_stop(
    std::string_view const live_id, route_span const routes) const {
  auto const stops = served_platforms(live_id, routes);
  return stops.size() == 1U ? std::optional{stops.front()} : std::nullopt;
}

stib_schedule::stop_list stib_schedule::served_platforms(
    std::string_view const live_id, route_span const routes) const {
  auto const options = platforms(live_id);
  auto const exact = std::ranges::find_if(options, [&](auto const stop) {
    return schedule_.stop_id(stop) == live_id;
  });
  auto is_served = [&](auto const stop) {
    return std::ranges::any_of(
        routes, [&](auto const route) { return serves(route, stop); });
  };
  if (exact != options.end() && is_served(*exact)) {
    return {*exact};
  }
  auto served = stop_list{};
  std::ranges::copy_if(options, std::back_inserter(served), is_served);
  if (!served.empty()) {
    return served;
  }
  if (exact != options.end()) {
    return {*exact};
  }
  return options.size() == 1U ? options : stop_list{};
}

stib_schedule::stop_list stib_schedule::sibling_platforms(
    std::span<n::location_idx_t const> const stops,
    route_span const routes) const {
  auto siblings = std::set<n::location_idx_t>{};
  for (auto const stop : stops) {
    auto const aliases = by_name_.find(schedule_.stop_name(stop));
    if (aliases == by_name_.end()) {
      continue;
    }
    for (auto const sibling : aliases->second) {
      if (std::ranges::find(stops, sibling) == stops.end() &&
          std::ranges::any_of(
              routes, [&](auto route) { return serves(route, sibling); })) {
        siblings.insert(sibling);
      }
    }
  }
  return {siblings.begin(), siblings.end()};
}

std::span<std::string const> stib_schedule::headsigns(
    operator_run const& run) const {
  return headsigns_.at(run.calls_.front().headsign_);
}

std::size_t stib_schedule::pattern(operator_run const& run) const {
  return patterns_.at(run.trip_);
}

}  // namespace motis
