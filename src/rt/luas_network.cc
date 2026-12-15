#include "motis/rt/luas_network.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <memory>
#include <ranges>
#include <set>

#include "pugixml.hpp"
#include "utf8proc.h"

#include "geo/latlng.h"
#include "utl/verify.h"

#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/operator_schedule.h"

namespace motis {
namespace n = nigiri;
namespace {

constexpr auto kAgency = std::string_view{"10000"};
constexpr auto kMaxListingBytes = 100'000U;
constexpr auto kMaxDistanceMetres = 125.0;

bool valid_code(std::string_view const code) {
  return !code.empty() && code.size() <= 8U &&
         std::ranges::all_of(code, [](char const c) {
           return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
         });
}

bool word_character(char const c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

std::string normalise_label(std::string_view const label) {
  if (label.empty()) {
    return {};
  }
  auto* output = static_cast<utf8proc_uint8_t*>(nullptr);
  auto const size = utf8proc_map(
      reinterpret_cast<utf8proc_uint8_t const*>(label.data()), label.size(),
      &output,
      static_cast<utf8proc_option_t>(UTF8PROC_COMPAT | UTF8PROC_DECOMPOSE |
                                     UTF8PROC_STRIPMARK | UTF8PROC_CASEFOLD));
  auto const buffer = std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)>{
      output, std::free};
  utl::verify(size >= 0, "Invalid Luas label encoding");
  auto const folded =
      std::string_view{reinterpret_cast<char const*>(buffer.get()),
                       static_cast<std::size_t>(size)};
  auto normal = std::string{};
  for (auto first = folded.begin(); first != folded.end();) {
    first = std::find_if(first, folded.end(), word_character);
    auto const last = std::find_if_not(first, folded.end(), word_character);
    if (first == last) {
      break;
    }
    auto const word = std::string_view{first, last};
    if (!normal.empty()) {
      normal.push_back(' ');
    }
    normal.append(word == "st" ? "street" : word == "upr" ? "upper" : word);
    first = last;
  }
  return normal;
}

bool labels_match(std::string_view a, std::string_view b) {
  if (a.size() > b.size()) {
    std::swap(a, b);
  }
  return !a.empty() && (a == b || (b.starts_with(a) && b[a.size()] == ' '));
}

double coordinate(std::string_view text, double const bound) {
  constexpr auto kWhitespace = std::string_view{" \r\n\t"};
  auto const first = text.find_first_not_of(kWhitespace);
  utl::verify(first != std::string_view::npos, "Missing Luas stop coordinates");
  text = text.substr(first, text.find_last_not_of(kWhitespace) - first + 1U);
  if (text.starts_with('+')) {
    text.remove_prefix(1U);
  }
  auto value = 0.0;
  auto const [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), value);
  utl::verify(error == std::errc{} && end == text.data() + text.size() &&
                  value >= -bound && value <= bound,
              "Invalid Luas stop coordinates");
  return value;
}

}  // namespace

std::string luas_line_name(std::string_view const label) {
  auto line = normalise_label(label);
  if (line.starts_with("luas ")) {
    line.erase(0U, 5U);
  }
  if (line == "luas" || line == "line") {
    return {};
  }
  if (line.ends_with(" line")) {
    line.resize(line.size() - 5U);
  }
  std::ranges::transform(line, line.begin(), [](char const c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
  });
  return line;
}

luas_network::luas_network(operator_schedule const& schedule)
    : schedule_{schedule} {
  auto const& tt = schedule_.tt_;
  auto groups =
      std::map<std::pair<std::string, unsigned>, std::set<n::location_idx_t>>{};
  auto lines = std::map<std::string_view, std::string>{};
  for (auto const trip : schedule_.trips_) {
    auto const direction = schedule_.direction(trip);
    if (!direction) {
      continue;
    }
    auto const route_name = schedule_.route_name(trip);
    auto [line, inserted] = lines.try_emplace(route_name);
    if (inserted) {
      line->second = luas_line_name(route_name);
    }
    if (line->second.empty()) {
      continue;
    }
    auto& platforms = groups[{line->second, *direction}];
    for (auto const& [transport, range] : tt.trip_transport_ranges_[trip]) {
      auto const locations =
          tt.route_location_seq_[tt.transport_route_[transport]];
      for (auto i = range.from_; i != range.to_; ++i) {
        platforms.insert(n::stop{locations[i]}.location_idx());
      }
    }
  }
  for (auto const& [group, platforms] : groups) {
    auto const& [line, direction] = group;
    for (auto const stop : platforms) {
      scheduled_.push_back(
          {line, normalise_label(schedule_.stop_name(stop)), direction, stop});
    }
  }
}

std::size_t luas_network::map_stops(std::string_view const xml) {
  utl::verify(xml.size() <= kMaxListingBytes && !xml.contains("<!DOCTYPE") &&
                  !xml.contains('\0'),
              "Invalid Luas stop listing");
  auto doc = pugi::xml_document{};
  utl::verify(doc.load_buffer(xml.data(), xml.size(), pugi::parse_default,
                              pugi::encoding_utf8),
              "Invalid Luas stop listing XML");
  auto const root = doc.document_element();
  utl::verify(root && std::string_view{root.name()} == "stops" &&
                  root.first_child() && !root.next_sibling(),
              "Invalid Luas stop listing root");
  auto lines = std::unordered_set<std::string>{};
  auto codes = std::unordered_set<std::string_view>{};
  auto listed = std::vector<luas_stop>{};
  auto claims = std::map<std::pair<n::location_idx_t, unsigned>, unsigned>{};
  for (auto const line_node : root.children()) {
    auto const line = luas_line_name(line_node.attribute("name").value());
    utl::verify(std::string_view{line_node.name()} == "line" && !line.empty() &&
                    line_node.first_child() && lines.insert(line).second,
                "Invalid or duplicate Luas line");
    for (auto const stop : line_node.children()) {
      auto const code = std::string_view{stop.attribute("abrev").value()};
      auto const name = normalise_label(stop.child_value());
      utl::verify(std::string_view{stop.name()} == "stop" && valid_code(code) &&
                      codes.insert(code).second && !name.empty() &&
                      std::ranges::none_of(stop.children(),
                                           [](pugi::xml_node const child) {
                                             return child.type() ==
                                                    pugi::node_element;
                                           }),
                  "Invalid or duplicate Luas stop");
      auto const position =
          geo::latlng{coordinate(stop.attribute("lat").value(), 90.0),
                      coordinate(stop.attribute("long").value(), 180.0)};
      auto entry = luas_stop{std::string{code}, line, {}};
      for (auto direction = 0U; direction != entry.platforms_.size();
           ++direction) {
        auto candidate = std::optional<n::location_idx_t>{};
        for (auto const& platform : scheduled_) {
          if (platform.line_ != line || platform.direction_ != direction ||
              !labels_match(name, platform.label_) ||
              geo::distance(position, schedule_.coordinates(platform.stop_)) >
                  kMaxDistanceMetres) {
            continue;
          }
          if (candidate) {
            candidate.reset();
            break;
          }
          candidate = platform.stop_;
        }
        if (candidate) {
          entry.platforms_[direction] = candidate;
          ++claims[{*candidate, direction}];
        }
      }
      listed.push_back(std::move(entry));
    }
  }

  auto mapped = std::vector<luas_stop>{};
  auto by_platform = decltype(stop_by_platform_){};
  for (auto& entry : listed) {
    auto any_mapped = false;
    for (auto direction = 0U; direction != entry.platforms_.size();
         ++direction) {
      auto& candidate = entry.platforms_[direction];
      if (!candidate) {
        continue;
      }
      auto const key = std::pair{*candidate, direction};
      if (claims.at(key) == 1U) {
        by_platform.emplace(key, mapped.size());
        any_mapped = true;
      } else {
        candidate.reset();
      }
    }
    if (any_mapped) {
      mapped.push_back(std::move(entry));
    }
  }
  stops_ = std::move(mapped);
  stop_by_platform_ = std::move(by_platform);
  return listed.size();
}

luas_stop const* luas_network::find(std::string_view const code) const {
  auto const it = std::ranges::find(stops_, code, &luas_stop::code_);
  return it == stops_.end() ? nullptr : &*it;
}

std::optional<n::location_idx_t> luas_network::platform(
    std::string_view const code, unsigned const direction) const {
  auto const* stop = find(code);
  return stop && direction < stop->platforms_.size()
             ? stop->platforms_[direction]
             : std::nullopt;
}

std::string_view luas_network::code(n::location_idx_t const stop,
                                    unsigned const direction) const {
  auto const found = stop_by_platform_.find({stop, direction});
  return found == stop_by_platform_.end() ? std::string_view{}
                                          : stops_[found->second].code_;
}

std::string_view luas_network::line(std::string_view const code) const {
  auto const* stop = find(code);
  return stop ? std::string_view{stop->line_} : std::string_view{};
}

luas_filter::luas_filter(n::timetable const& tt, n::source_idx_t const source) {
  // The national feed can still contain Luas updates when an import lacks
  // usable tram trips. Only then fall back to the operator's known routes.
  auto const fallback = [&] {
    route_ids_.insert({"10000_RED_g_a", "10000_GREEN_g_a"});
  };
  auto const provider = tt.get_provider_idx(kAgency, source);
  if (provider == n::provider_idx_t::invalid() ||
      to_idx(source) >= tt.route_ids_.size()) {
    fallback();
    return;
  }
  auto const& routes = tt.route_ids_[source];
  for (auto i = 0U; i != routes.route_id_provider_.size(); ++i) {
    auto const route = n::route_id_idx_t{i};
    if (routes.route_id_provider_[route] != provider) {
      continue;
    }
    route_ids_.emplace(routes.ids_.get(route));
    if (i < routes.route_id_trips_.size()) {
      for (auto const trip : routes.route_id_trips_[route]) {
        trip_ids_.emplace(tt.trip_id_strings_[trip].view());
      }
    }
  }
  if (trip_ids_.empty()) {
    fallback();
  }
}

luas_filter_counts luas_filter::remove(
    transit_realtime::FeedMessage& feed) const {
  auto fields = std::vector<google::protobuf::FieldDescriptor const*>{};
  auto counts = luas_filter_counts{};
  auto kept = 0;
  auto& entities = *feed.mutable_entity();
  for (auto i = 0; i != entities.size(); ++i) {
    auto& entity = *entities.Mutable(i);
    if (entity.has_trip_update()) {
      auto const& trip = entity.trip_update().trip();
      // MOTIS can resolve a known trip ID even when its route ID disagrees.
      auto const known_trip = trip_ids_.contains(trip.trip_id());
      auto const known_route = route_ids_.contains(trip.route_id());
      if (known_trip || known_route) {
        ++counts.removed_;
        if (known_trip && !known_route && !trip.route_id().empty()) {
          ++counts.conflicting_route_;
        }
        entity.clear_trip_update();
        auto const* reflect = entity.GetReflection();
        reflect->ListFields(entity, &fields);
        if (reflect->GetUnknownFields(entity).empty() &&
            std::ranges::none_of(fields, [](auto const* field) {
              return field->number() !=
                         transit_realtime::FeedEntity::kIdFieldNumber &&
                     field->number() !=
                         transit_realtime::FeedEntity::kIsDeletedFieldNumber;
            })) {
          continue;
        }
      } else if (trip.route_id().empty()) {
        ++counts.unresolved_route_;
      }
    }
    if (i != kept) {
      entities.SwapElements(i, kept);
    }
    ++kept;
  }
  if (kept != entities.size()) {
    entities.DeleteSubrange(kept, entities.size() - kept);
  }
  return counts;
}

}  // namespace motis
