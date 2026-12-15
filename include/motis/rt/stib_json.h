#pragma once

#include <stdexcept>
#include <string>
#include <string_view>

#include "boost/json.hpp"

namespace motis::stib_json {

inline boost::json::value const& field(boost::json::value const& v,
                                       std::string_view const name) {
  static auto const missing = boost::json::value{};
  auto const* object = v.if_object();
  auto const* found = object == nullptr ? nullptr : object->if_contains(name);
  return found == nullptr ? missing : *found;
}

inline std::string text(boost::json::value const& v) {
  if (v.is_string()) {
    return std::string{v.as_string()};
  } else if (v.is_int64()) {
    return std::to_string(v.as_int64());
  } else if (v.is_uint64()) {
    return std::to_string(v.as_uint64());
  }
  return {};
}

// STIB supplies some nested arrays as JSON encoded in a string.
inline boost::json::array list(boost::json::value const& v) {
  if (v.is_array()) {
    return v.as_array();
  }
  if (v.is_null()) {
    return {};
  }
  if (v.is_string()) {
    auto const& s = v.as_string();
    if (s.find_first_not_of(" \t\r\n") == boost::json::string::npos) {
      return {};
    }
    auto parsed = boost::json::parse(s);
    if (parsed.is_null()) {
      return {};
    }
    if (parsed.is_array()) {
      return std::move(parsed.as_array());
    }
  }
  throw std::invalid_argument{"expected a STIB list"};
}

}  // namespace motis::stib_json
