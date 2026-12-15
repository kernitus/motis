#include "motis/rt/irishrail.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <locale>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>

#include "date/tz.h"
#include "fmt/format.h"
#include "pugixml.hpp"
#include "utf8proc.h"

#include "utl/verify.h"

#include "nigiri/rt/gtfsrt_resolve_run.h"
#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

namespace n = nigiri;

namespace motis {
namespace {

constexpr auto kNamespace =
    std::string_view{"http://api.irishrail.ie/realtime/"};
constexpr auto kMaxBody = 4U * 1024U * 1024U;

bool is_irishrail(std::string_view const name) {
  if (name.empty()) {
    return false;
  }
  auto* output = static_cast<utf8proc_uint8_t*>(nullptr);
  auto const size = utf8proc_map(
      reinterpret_cast<utf8proc_uint8_t const*>(name.data()), name.size(),
      &output,
      static_cast<utf8proc_option_t>(UTF8PROC_COMPAT | UTF8PROC_DECOMPOSE |
                                     UTF8PROC_STRIPMARK | UTF8PROC_CASEFOLD));
  auto const buffer = std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)>{
      output, std::free};
  if (size <= 0) {
    return false;
  }
  auto const folded =
      std::string_view{reinterpret_cast<char const*>(buffer.get()),
                       static_cast<std::size_t>(size)};
  return folded.contains("irish rail") || folded.contains("iarnrod eireann");
}

std::string_view trim(std::string_view const value) {
  constexpr auto kWhitespace = std::string_view{" \t\r\n"};
  auto const start = value.find_first_not_of(kWhitespace);
  return start == std::string_view::npos
             ? std::string_view{}
             : value.substr(start,
                            value.find_last_not_of(kWhitespace) - start + 1U);
}

bool is_element(pugi::xml_node const node, std::string_view const local_name) {
  static auto const namespace_uri = pugi::xpath_query{"namespace-uri()"};
  auto name = std::string_view{node.name()};
  if (auto const colon = name.find(':'); colon != std::string_view::npos) {
    name.remove_prefix(colon + 1U);
  }
  return name == local_name &&
         namespace_uri.evaluate_string(node) == kNamespace;
}

std::string_view field(pugi::xml_node const row, std::string_view const name) {
  for (auto const child : row.children()) {
    if (is_element(child, name)) {
      return trim(child.child_value());
    }
  }
  return {};
}

std::optional<date::sys_days> service_day(std::string_view const text) {
  auto in = std::istringstream{std::string{text}};
  in.imbue(std::locale::classic());
  auto day = date::sys_days{};
  if (!(in >> date::parse("%d %b %Y", day)) ||
      in.peek() != std::char_traits<char>::eof()) {
    return std::nullopt;
  }
  return day;
}

std::optional<double> coordinate(std::string_view text) {
  if (text.starts_with('+')) {
    text.remove_prefix(1U);
  }
  if (text.empty()) {
    return std::nullopt;
  }
  auto value = 0.0;
  auto const end = text.data() + text.size();
  auto const [last, error] = std::from_chars(text.data(), end, value);
  if (last != end || error != std::errc{} || !std::isfinite(value)) {
    return std::nullopt;
  }
  return value;
}

}  // namespace

irishrail::irishrail(n::timetable const& tt, n::source_idx_t const src)
    : tt_{tt}, src_{src} {
  auto const& routes = tt_.route_ids_[src_];
  auto rail_providers = std::vector<bool>(tt_.providers_.size());
  for (auto i = 0U; i < rail_providers.size(); ++i) {
    auto const& provider = tt_.providers_[n::provider_idx_t{i}];
    rail_providers[i] =
        provider.src_ == src_ &&
        is_irishrail(tt_.get_default_translation(provider.name_));
  }
  auto rail_routes = std::vector<bool>(routes.route_id_provider_.size());
  for (auto i = 0U; i < rail_routes.size(); ++i) {
    auto const provider = routes.route_id_provider_[n::route_id_idx_t{i}];
    rail_routes[i] = provider != n::provider_idx_t::invalid() &&
                     rail_providers[to_idx(provider)];
  }
  for (auto i = 0U; i < tt_.n_trips(); ++i) {
    auto const trip = n::trip_idx_t{i};
    if (tt_.trip_id_src_[trip] != src_) {
      continue;
    }
    auto const route = tt_.trip_route_id_[trip];
    if (route == n::route_id_idx_t::invalid() || !rail_routes[to_idx(route)]) {
      continue;
    }
    auto const code =
        trim(tt_.get_default_translation(tt_.trip_short_names_[trip]));
    if (!code.empty()) {
      by_code_[code].push_back(trip);
    }
  }
}

transit_realtime::FeedMessage irishrail::convert(
    std::string_view const xml,
    date::sys_seconds const fetched_at,
    irishrail_report* const report) const {
  utl::verify(xml.size() <= kMaxBody, "Irish Rail response exceeds size limit");
  auto doc = pugi::xml_document{};
  auto const parsed = doc.load_buffer(
      xml.data(), xml.size(), pugi::parse_default | pugi::parse_doctype);
  auto const root = doc.document_element();
  utl::verify(parsed && is_element(root, "ArrayOfObjTrainPositions") &&
                  root == doc.first_child() && root == doc.last_child(),
              "invalid Irish Rail current trains document");

  static auto const* const dublin = date::locate_zone("Europe/Dublin");
  auto const today = date::sys_days{
      date::floor<date::days>(dublin->to_local(fetched_at)).time_since_epoch()};
  auto const previous = today - date::days{1};
  struct train_report {
    pugi::xml_node row_;
    unsigned copies_{1U};
  };
  auto counts = irishrail_report{};
  auto rows =
      std::map<std::pair<std::string_view, date::sys_days>, train_report>{};
  for (auto const row : root.children()) {
    if (!is_element(row, "objTrainPositions")) {
      continue;
    }
    auto const code = field(row, "TrainCode");
    auto const day = service_day(field(row, "TrainDate"));
    if (code.empty() || !day) {
      ++counts.bad_record_;
      continue;
    }
    auto const [stored, inserted] =
        rows.try_emplace({code, *day}, train_report{row});
    if (!inserted) {
      ++stored->second.copies_;
    }
  }

  auto feed = transit_realtime::FeedMessage{};
  auto* const header = feed.mutable_header();
  header->set_gtfs_realtime_version("2.0");
  header->set_incrementality(transit_realtime::FeedHeader::FULL_DATASET);
  auto const stamp = fetched_at.time_since_epoch().count();
  header->set_timestamp(stamp);

  auto const& routes = tt_.route_ids_[src_];
  for (auto const& [key, reported] : rows) {
    if (reported.copies_ > 1U) {
      counts.duplicate_ += reported.copies_;
      continue;
    }
    auto const row = reported.row_;
    auto const status = field(row, "TrainStatus");
    if (status != "R") {
      if (status == "N") {
        ++counts.status_n_;
      } else if (status == "T") {
        ++counts.status_t_;
      } else if (status.empty()) {
        ++counts.status_missing_;
      } else {
        ++counts.status_other_;
      }
      continue;
    }
    auto const lat = coordinate(field(row, "TrainLatitude"));
    auto const lon = coordinate(field(row, "TrainLongitude"));
    if (!lat || !lon) {
      ++counts.bad_record_;
      continue;
    }
    if (*lat == 0.0 || *lon == 0.0) {
      ++counts.zero_coordinates_;
      continue;
    }
    if (*lat < 51.3 || *lat > 55.5 || *lon < -10.7 || *lon > -5.3) {
      ++counts.outside_ireland_;
      continue;
    }
    auto const& [code, day] = key;
    if (day != today && day != previous) {
      ++counts.outside_service_day_;
      continue;
    }
    auto const candidates = by_code_.find(code);
    if (candidates == by_code_.end()) {
      ++counts.unknown_train_;
      continue;
    }
    auto matched = std::optional<n::trip_idx_t>{};
    auto ambiguous = false;
    for (auto const trip : candidates->second) {
      auto active = false;
      n::rt::resolve_trip(today, tt_, trip, day, std::nullopt,
                          [&](n::rt::run const&, n::trip_idx_t) {
                            active = true;
                            return utl::continue_t::kBreak;
                          });
      if (active) {
        if (matched.has_value()) {
          ambiguous = true;
          break;
        }
        matched = trip;
      }
    }
    if (ambiguous) {
      ++counts.ambiguous_trip_;
      continue;
    }
    if (!matched) {
      ++counts.inactive_trip_;
      continue;
    }
    auto const trip = *matched;
    auto const start_date = date::format("%Y%m%d", day);
    auto* const entity = feed.add_entity();
    entity->set_id(fmt::format("{}-{}", code, start_date));
    auto* const vehicle = entity->mutable_vehicle();
    auto* const descriptor = vehicle->mutable_trip();
    descriptor->set_trip_id(tt_.trip_id_strings_[trip].view());
    descriptor->set_route_id(routes.ids_.get(tt_.trip_route_id_[trip]));
    descriptor->set_start_date(start_date);
    if (tt_.trip_has_gtfs_direction_id_.test(trip)) {
      descriptor->set_direction_id(tt_.trip_direction_id_.test(trip) ? 1U : 0U);
    }
    vehicle->set_timestamp(stamp);
    vehicle->mutable_position()->set_latitude(static_cast<float>(*lat));
    vehicle->mutable_position()->set_longitude(static_cast<float>(*lon));
    vehicle->mutable_vehicle()->set_id(code);
    vehicle->mutable_vehicle()->set_label(code);
    ++counts.positions_;
  }
  if (report != nullptr) {
    *report = counts;
  }
  return feed;
}

}  // namespace motis
