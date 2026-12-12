#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nigiri/types.h"

#include "motis/fwd.h"

namespace motis {

// The stop code in a geocoding query, as typed, and its byte offset in the
// query text.
struct stop_code_query {
  std::string_view code_;
  std::size_t pos_;
};

// A query asks for a stop by its code if it is a single token of letters,
// digits, '.', '_' and '-' of at most 16 characters that contains a digit, or
// "stop" followed by such a token, which may then be letters only.
std::optional<stop_code_query> parse_stop_code_query(std::string_view text);

// Trims and folds ASCII letters to lower case. All-digit codes also lose their
// leading zeros, keeping a single "0".
std::string normalise_stop_code(std::string_view);

// The stop's GTFS stop_code in the default language, empty if it has none.
std::string_view get_stop_code(nigiri::timetable const&,
                               nigiri::location_idx_t);

// Trims and folds ASCII letters to lower case, keeping leading zeros.
std::string fold_stop_code(std::string_view);

// GTFS stop_code (default translation) -> stops, keyed by
// normalise_stop_code.
struct stop_code_index {
  explicit stop_code_index(nigiri::timetable const&);

  // Stops whose normalised code equals the normalised query code, in
  // timetable order.
  std::vector<nigiri::location_idx_t> find(std::string_view code) const;

  std::vector<std::pair<std::string, nigiri::location_idx_t>> codes_;
};

}  // namespace motis
