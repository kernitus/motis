#include "motis/stop_code_index.h"

#include <algorithm>
#include <cctype>

#include "nigiri/special_stations.h"
#include "nigiri/timetable.h"

namespace n = nigiri;

namespace motis {

namespace {

constexpr auto const kMaxCodeLength = 16U;

bool is_code_char(char const c) {
  return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' ||
         c == '_' || c == '-';
}

bool is_digit(char const c) {
  return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

bool is_space(char const c) {
  return std::isspace(static_cast<unsigned char>(c)) != 0;
}

bool is_code_token(std::string_view const s) {
  return !s.empty() && s.size() <= kMaxCodeLength &&
         std::ranges::all_of(s, is_code_char);
}

std::string_view trim(std::string_view s) {
  while (!s.empty() && is_space(s.front())) {
    s.remove_prefix(1U);
  }
  while (!s.empty() && is_space(s.back())) {
    s.remove_suffix(1U);
  }
  return s;
}

}  // namespace

std::optional<stop_code_query> parse_stop_code_query(
    std::string_view const text) {
  auto const trimmed = trim(text);
  auto const offset = [&](std::string_view const part) {
    return static_cast<std::size_t>(part.data() - text.data());
  };

  if (is_code_token(trimmed) && std::ranges::any_of(trimmed, is_digit)) {
    return stop_code_query{trimmed, offset(trimmed)};
  }

  constexpr auto const kPrefix = std::string_view{"stop"};
  if (trimmed.size() <= kPrefix.size() ||
      fold_stop_code(trimmed.substr(0U, kPrefix.size())) != kPrefix ||
      !is_space(trimmed[kPrefix.size()])) {
    return std::nullopt;
  }
  auto const code = trim(trimmed.substr(kPrefix.size()));
  return is_code_token(code)
             ? std::optional{stop_code_query{code, offset(code)}}
             : std::nullopt;
}

std::string fold_stop_code(std::string_view const code) {
  auto folded = std::string{trim(code)};
  for (auto& c : folded) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return folded;
}

std::string normalise_stop_code(std::string_view const code) {
  auto folded = fold_stop_code(code);
  if (!folded.empty() && std::ranges::all_of(folded, is_digit)) {
    auto const first = folded.find_first_not_of('0');
    folded.erase(0U, first == std::string::npos ? folded.size() - 1U : first);
  }
  return folded;
}

std::string_view get_stop_code(n::timetable const& tt,
                               n::location_idx_t const l) {
  auto const t = tt.locations_.stop_codes_[l];
  return t == n::translation_idx_t::invalid() ? std::string_view{}
                                              : tt.get_default_translation(t);
}

stop_code_index::stop_code_index(n::timetable const& tt) {
  for (auto l = n::location_idx_t{n::kNSpecialStations}; l != tt.n_locations();
       ++l) {
    auto key = normalise_stop_code(get_stop_code(tt, l));
    if (!key.empty()) {
      codes_.emplace_back(std::move(key), l);
    }
  }
  std::ranges::sort(codes_);
}

std::vector<n::location_idx_t> stop_code_index::find(
    std::string_view const code) const {
  auto const key = normalise_stop_code(code);
  auto const [from, to] = std::ranges::equal_range(
      codes_, std::string_view{key}, {},
      [](auto const& entry) { return std::string_view{entry.first}; });
  auto stops = std::vector<n::location_idx_t>{};
  for (auto it = from; it != to; ++it) {
    stops.push_back(it->second);
  }
  return stops;
}

}  // namespace motis
