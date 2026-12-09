#include "motis/endpoints/agencies.h"

#include <algorithm>
#include <charconv>
#include <functional>
#include <tuple>

#include "utf8proc.h"

#include "net/bad_request_exception.h"
#include "net/not_found_exception.h"
#include "utl/verify.h"

#include "nigiri/stop.h"
#include "nigiri/timetable.h"

#include "motis/parse_location.h"
#include "motis/point_rtree.h"
#include "motis/tag_lookup.h"

namespace n = nigiri;

namespace motis::ep {
namespace {

constexpr auto kNearbyRadius = 800.0;

std::optional<std::string_view> normalise(
    std::string_view const value, std::vector<utf8proc_int32_t>& scratch) {
  auto const input = reinterpret_cast<utf8proc_uint8_t const*>(value.data());
  auto const options = static_cast<utf8proc_option_t>(
      UTF8PROC_DECOMPOSE | UTF8PROC_CASEFOLD | UTF8PROC_STRIPMARK);
  // Keep one spare entry for the terminator written by utf8proc_reencode.
  scratch.resize(value.size() + 1U);
  auto size = utf8proc_decompose(input, value.size(), scratch.data(),
                                 scratch.size() - 1U, options);
  if (size < 0) {
    return std::nullopt;
  }
  if (static_cast<std::size_t>(size) >= scratch.size()) {
    scratch.resize(static_cast<std::size_t>(size) + 1U);
    size = utf8proc_decompose(input, value.size(), scratch.data(),
                              scratch.size() - 1U, options);
  }
  auto const end = scratch.begin() + size;
  auto const kept = std::remove_if(scratch.begin(), end, [](auto const cp) {
    auto const category = utf8proc_category(cp);
    return category == UTF8PROC_CATEGORY_PD ||
           category == UTF8PROC_CATEGORY_ZS ||
           category == UTF8PROC_CATEGORY_ZL ||
           category == UTF8PROC_CATEGORY_ZP || (cp >= 0x09 && cp <= 0x0D) ||
           cp == 0xFEFF;
  });
  auto const length = utf8proc_reencode(scratch.data(), kept - scratch.begin(),
                                        static_cast<utf8proc_option_t>(0));
  return std::string_view{reinterpret_cast<char const*>(scratch.data()),
                          static_cast<std::size_t>(length)};
}

geo::latlng centre(n::timetable const& tt,
                   tag_lookup const& tags,
                   std::string_view const place) {
  if (auto const location = parse_location(place); location.has_value()) {
    auto const& pos = location->pos_;
    utl::verify<net::bad_request_exception>(
        pos.lat() >= -90.0 && pos.lat() <= 90.0 && pos.lng() >= -180.0 &&
            pos.lng() <= 180.0,
        "invalid operator lookup coordinates");
    return pos;
  }
  try {
    return tt.locations_.coordinates_[tags.get_location(tt, place)];
  } catch (net::not_found_exception const& e) {
    throw net::bad_request_exception{e.what()};
  }
}

n::hash_set<n::provider_idx_t> nearby_providers(
    n::timetable const& tt,
    tag_lookup const& tags,
    point_rtree<n::location_idx_t> const& rtree,
    api::agencies_params const& q) {
  auto stops = n::hash_set<n::location_idx_t>{};
  for (auto const* place : {&q.fromPlace_, &q.toPlace_}) {
    if (!place->has_value()) {
      continue;
    }
    auto const pos = centre(tt, tags, **place);
    auto bounds = geo::box{pos, kNearbyRadius};
    auto const collect = [&](geo::latlng const& candidate,
                             n::location_idx_t const stop) {
      if (geo::distance(pos, candidate) < kNearbyRadius) {
        stops.emplace(stop);
      }
    };
    if (bounds.min_.lat() <= -90.0 || bounds.max_.lat() >= 90.0) {
      bounds.min_.lng_ = -180.0;
      bounds.max_.lng_ = 180.0;
    }
    rtree.find(bounds, std::cref(collect));
    // The spatial index stores longitudes in [-180, 180].
    if (bounds.min_.lng() < -180.0) {
      rtree.find({{bounds.min_.lat(), bounds.min_.lng() + 360.0},
                  {bounds.max_.lat(), 180.0}},
                 std::cref(collect));
    }
    if (bounds.max_.lng() > 180.0) {
      rtree.find({{bounds.min_.lat(), -180.0},
                  {bounds.max_.lat(), bounds.max_.lng() - 360.0}},
                 std::cref(collect));
    }
  }

  auto routes = n::hash_set<n::route_idx_t>{};
  for (auto const stop : stops) {
    auto const serving = tt.location_routes_[stop];
    routes.insert(serving.begin(), serving.end());
  }

  auto providers = n::hash_set<n::provider_idx_t>{};
  auto sections = std::vector<std::size_t>{};
  for (auto const route : routes) {
    sections.clear();
    auto const sequence = tt.route_location_seq_[route];
    for (auto i = 0U; i != sequence.size(); ++i) {
      auto const stop = n::stop{sequence[i]};
      if (!stops.contains(stop.location_idx())) {
        continue;
      }
      if (i != 0U && stop.out_allowed()) {
        sections.push_back(i - 1U);
      }
      if (i + 1U != sequence.size() && stop.in_allowed()) {
        sections.push_back(i);
      }
    }
    if (sections.empty()) {
      continue;
    }
    for (auto const transport : tt.route_transport_ranges_[route]) {
      auto const serving = tt.transport_section_providers_[transport];
      if (serving.size() == 1U) {
        providers.emplace(serving.front());
      } else {
        for (auto const section : sections) {
          if (section < serving.size()) {
            providers.emplace(serving[section]);
          }
        }
      }
    }
  }
  providers.erase(n::provider_idx_t::invalid());
  return providers;
}

}  // namespace

api::agencies_response agencies::operator()(
    boost::urls::url_view const& url) const {
  auto const params = url.params();
  auto const limit_param = params.find("limit");
  if (limit_param != params.end()) {
    auto const value = (*limit_param).value;
    auto const end = value.data() + value.size();
    auto limit = 0;
    auto const [pos, error] = std::from_chars(value.data(), end, limit);
    utl::verify<net::bad_request_exception>(
        error == std::errc{} && pos == end && limit >= 1 && limit <= 100,
        "operator search limit must be between 1 and 100");
  }
  auto const q = api::agencies_params{params};
  auto const nearby = q.fromPlace_.has_value() || q.toPlace_.has_value();
  utl::verify<net::bad_request_exception>(
      nearby + q.q_.has_value() + q.ids_.has_value() <= 1,
      "operator lookup modes are mutually exclusive");
  utl::verify<net::bad_request_exception>(
      limit_param == params.end() || q.q_.has_value(),
      "operator search limit requires q");

  auto query = std::string{};
  auto scratch = std::vector<utf8proc_int32_t>{};
  if (q.q_.has_value()) {
    utl::verify<net::bad_request_exception>(q.q_->size() <= 256,
                                            "operator search term is too long");
    auto const term = normalise(*q.q_, scratch);
    utl::verify<net::bad_request_exception>(term.has_value(),
                                            "invalid UTF-8 search term");
    query = *term;
    if (query.empty()) {
      return {};
    }
  }

  auto result = api::agencies_response{};
  auto seen = n::hash_set<std::string>{};
  auto const add = [&](n::provider_idx_t const provider) {
    auto const& p = tt_.providers_[provider];
    auto const id = tags_.agency_id(tt_, p);
    if (!id.has_value()) {
      return;
    }
    auto const translated = tt_.translate(q.language_, p.name_);
    auto const name = translated.empty() ? tt_.strings_.get(p.id_) : translated;
    auto const contains_query = [&](std::string_view const value) {
      return normalise(value, scratch).value_or("").contains(query);
    };
    if ((!q.q_.has_value() || contains_query(name) || contains_query(*id)) &&
        seen.emplace(*id).second) {
      result.emplace_back(api::Agency{.id_ = *id, .name_ = std::string{name}});
    }
  };
  if (q.ids_.has_value()) {
    for (auto const& id : *q.ids_) {
      auto const providers = tags_.find_agencies(tt_, id);
      if (!providers.empty()) {
        add(providers.front());
      }
    }
  } else if (nearby) {
    std::ranges::for_each(nearby_providers(tt_, tags_, loc_rtree_, q), add);
  } else {
    std::ranges::for_each(tt_.provider_id_to_idx_, add);
  }
  auto const order = [](api::Agency const& a, api::Agency const& b) {
    return std::tie(a.name_, a.id_) < std::tie(b.name_, b.id_);
  };
  if (q.q_.has_value() && result.size() > static_cast<std::size_t>(q.limit_)) {
    std::ranges::partial_sort(result, result.begin() + q.limit_, order);
    result.resize(static_cast<std::size_t>(q.limit_));
  } else {
    std::ranges::sort(result, order);
  }
  return result;
}

}  // namespace motis::ep
