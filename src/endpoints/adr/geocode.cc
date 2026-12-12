#include "motis/endpoints/adr/geocode.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "boost/thread/tss.hpp"

#include "fmt/format.h"

#include "geo/box.h"
#include "geo/latlng.h"

#include "utl/for_each_bit_set.h"
#include "utl/helpers/algorithm.h"
#include "utl/to_vec.h"

#include "net/bad_request_exception.h"

#include "nigiri/routing/clasz_mask.h"
#include "nigiri/timetable.h"

#include "adr/adr.h"
#include "adr/guess_context.h"
#include "adr/typeahead.h"

#include "motis/adr_extend_tt.h"
#include "motis/config.h"
#include "motis/endpoints/adr/filter_conv.h"
#include "motis/endpoints/adr/suggestions_to_response.h"
#include "motis/journey_to_response.h"
#include "motis/parse_location.h"
#include "motis/stop_code_index.h"
#include "motis/tag_lookup.h"
#include "motis/timetable/clasz_to_mode.h"
#include "motis/timetable/modes_to_clasz_mask.h"

namespace n = nigiri;
namespace a = adr;

namespace motis::ep {

constexpr auto const kDefaultSuggestions = 10U;

namespace {

constexpr auto const kMaxStationDepth = 20U;

n::routing::clasz_mask_t stop_clasz(n::timetable const& tt,
                                    n::location_idx_t const l,
                                    unsigned const depth = 0U) {
  auto mask = n::routing::clasz_mask_t{0U};
  for (auto const r : tt.location_routes_[l]) {
    mask |= n::routing::to_mask(tt.route_clasz_[r]);
  }
  if (depth < kMaxStationDepth && to_idx(l) < tt.locations_.children_.size()) {
    for (auto const c : tt.locations_.children_[l]) {
      mask |= stop_clasz(tt, c, depth + 1U);
    }
  }
  return mask;
}

bool has_ancestor_in(n::timetable const& tt,
                     n::location_idx_t const l,
                     std::vector<n::location_idx_t> const& sorted) {
  auto p = tt.locations_.parents_[l];
  for (auto i = 0U; i != kMaxStationDepth && p != n::location_idx_t::invalid();
       ++i, p = tt.locations_.parents_[p]) {
    if (std::ranges::binary_search(sorted, p)) {
      return true;
    }
  }
  return false;
}

// Stops whose GTFS stop_code matches a query that is a stop code, as matches
// for the individual stops (not the same-name places of the name search),
// except where several of them are the same place.
std::vector<api::Match> stop_code_matches(
    geocode const& g,
    api::geocode_params const& params,
    std::optional<geo::latlng> const& place,
    n::routing::clasz_mask_t const required_clasz,
    std::optional<geo::box> const& bbox,
    basic_string<a::language_idx_t> const& lang_indices,
    std::size_t const limit) {
  auto const* tt = g.tt_;
  auto const* tags = g.tags_;
  auto const* ae = g.ae_;
  auto const& t = g.t_;
  auto const stops_allowed =
      !params.type_.has_value() || params.type_->empty() ||
      utl::find(*params.type_, api::LocationTypeEnum::STOP) !=
          end(*params.type_);
  if (g.stop_codes_ == nullptr || tt == nullptr || tags == nullptr ||
      ae == nullptr || !stops_allowed) {
    return {};
  }
  auto const query = parse_stop_code_query(params.text_);
  if (!query.has_value()) {
    return {};
  }

  auto hits = g.stop_codes_->find(query->code_);
  utl::sort(hits);
  auto const folded_query = fold_stop_code(query->code_);

  struct candidate {
    bool inexact_;
    double distance_;
    std::string name_;
    std::string id_;
    n::location_idx_t l_;
    std::string_view code_;
    a::place_idx_t place_;
  };
  auto const place_of = [&](n::location_idx_t const l) {
    return a::place_idx_t{static_cast<a::place_idx_t::value_t>(
        t.ext_start_ +
        to_idx(ae->location_place_[tt->locations_.get_root_idx(l)]))};
  };
  auto candidates = std::vector<candidate>{};
  for (auto const l : hits) {
    auto const pos = tt->locations_.coordinates_[l];
    if (has_ancestor_in(*tt, l, hits) ||
        (bbox.has_value() && !bbox->contains(pos)) ||
        (required_clasz != 0U && (stop_clasz(*tt, l) & required_clasz) == 0U)) {
      continue;
    }
    candidates.push_back(candidate{
        .inexact_ = fold_stop_code(get_stop_code(*tt, l)) != folded_query,
        .distance_ = place.has_value() ? geo::distance(*place, pos) : 0.0,
        .name_ = std::string{tt->translate(params.language_,
                                           tt->locations_.names_[l])},
        .id_ = tags->id(*tt, l),
        .l_ = l,
        .code_ = get_stop_code(*tt, l),
        .place_ = place_of(l)});
  }
  utl::sort(candidates, [](candidate const& x, candidate const& y) {
    return std::tie(x.inexact_, x.distance_, x.name_, x.id_) <
           std::tie(y.inexact_, y.distance_, y.name_, y.id_);
  });

  // Hits with the same code, name and place, such as both platforms of a tram
  // stop, cannot be told apart: they become one match for the place, whose
  // board covers all of them.
  auto groups = std::vector<std::vector<candidate const*>>{};
  for (auto const& c : candidates) {
    auto const it = utl::find_if(groups, [&](auto const& group) {
      return group.front()->code_ == c.code_ &&
             group.front()->name_ == c.name_ &&
             group.front()->place_ == c.place_;
    });
    if (it == end(groups)) {
      groups.push_back({&c});
    } else {
      it->push_back(&c);
    }
  }
  if (groups.size() > limit) {
    groups.resize(limit);
  }

  auto res = std::vector<api::Match>{};
  for (auto const& group : groups) {
    auto const& c = *group.front();
    auto const p = c.place_;
    auto const pos = tt->locations_.coordinates_[c.l_];
    auto s = a::suggestion{.str_ = t.place_names_[p][0],
                           .location_ = p,
                           .coordinates_ = a::coordinates::from_latlng(pos),
                           .area_set_ = t.place_areas_[p],
                           .matched_area_lang_ = {},
                           .matched_areas_ = 0U,
                           .matched_tokens_ = 0U,
                           .score_ = 0.F};
    s.populate_areas(t);
    auto m =
        std::move(suggestions_to_response(t, g.f_, ae, tt, tags, g.w_, g.pl_,
                                          g.matches_, lang_indices, {}, {s})
                      .front());
    m.tokens_ = {{static_cast<double>(query->pos_),
                  static_cast<double>(query->code_.size())}};
    m.name_ = c.name_;
    if (group.size() > 1U) {
      // The place as the name search returns it, with its codes.
      res.push_back(std::move(m));
      continue;
    }
    m.id_ = c.id_;
    m.lat_ = pos.lat_;
    m.lon_ = pos.lng_;
    m.level_ = get_level(g.w_, g.pl_, g.matches_, c.l_);
    m.modes_ = to_modes(stop_clasz(*tt, c.l_), 5);
    m.stopCode_ = std::string{get_stop_code(*tt, c.l_)};
    m.stopCodes_ = std::vector{*m.stopCode_};
    m.exactStop_ = true;
    res.push_back(std::move(m));
  }
  return res;
}

}  // namespace

a::guess_context& get_guess_context(a::typeahead const& t, a::cache& cache) {
  auto static ctx = boost::thread_specific_ptr<a::guess_context>{};
  if (ctx.get() == nullptr || &ctx.get()->cache_ != &cache) {
    ctx.reset(new a::guess_context{cache});
  }
  ctx->resize(t);
  return *ctx;
}

api::geocode_response geocode::operator()(
    boost::urls::url_view const& url) const {
  auto const params = api::geocode_params{url.params()};
  auto const place = params.place_.transform([](std::string const& s) {
    auto const parsed = parse_location(s);
    utl::verify<net::bad_request_exception>(parsed.has_value(),
                                            "could not parse place {}", s);
    return parsed.value().pos_;
  });
  auto const required_modes =
      params.mode_.transform([](std::vector<api::ModeEnum> const& modes) {
        return to_clasz_mask(modes);
      });

  auto& ctx = get_guess_context(t_, cache_);

  auto lang_indices = basic_string<a::language_idx_t>{{a::kDefaultLang}};
  if (params.language_.has_value()) {
    for (auto const& language : *params.language_) {
      auto const l_idx = t_.resolve_language(language);
      if (l_idx != a::language_idx_t::invalid()) {
        lang_indices.push_back(l_idx);
      }
    }
  }
  auto const place_filter =
      required_modes
          .and_then(
              [&](n::routing::clasz_mask_t const required_clasz)
                  -> std::optional<std::function<bool(adr::place_idx_t)>> {
                if (required_clasz == 0U) {
                  return std::nullopt;
                }
                return {std::function{
                    [&, required_clasz](adr::place_idx_t place_idx) {
                      if (t_.place_type_[place_idx] !=
                          adr::amenity_category::kExtra) {
                        return true;
                      }
                      auto const i = adr_extra_place_idx_t{
                          static_cast<adr_extra_place_idx_t::value_t>(
                              place_idx - t_.ext_start_)};
                      return (ae_->place_clasz_.at(i) & required_clasz) != 0U;
                    }}};
              })
          .value_or(std::function<bool(adr::place_idx_t)>{});
  auto const config_limit =
      static_cast<std::int64_t>(config_.get_limits().geocode_max_suggestions_);
  auto const requested_limit =
      std::min(params.numResults_.value_or(kDefaultSuggestions), config_limit);
  utl::verify<net::bad_request_exception>(requested_limit >= 1,
                                          "limit must be >= 1");
  auto bbox = std::optional<geo::box>{};
  if (params.max_ && params.min_) {
    auto const min = parse_location(*params.min_);
    utl::verify<net::bad_request_exception>(
        min.has_value(), "could not parse min {}", *params.min_);
    auto const max = parse_location(*params.max_);
    utl::verify<net::bad_request_exception>(
        max.has_value(), "could not parse max {}", *params.max_);
    bbox = geo::box{min->pos_, max->pos_};
  }
  auto const token_pos = a::get_suggestions<false>(
      t_, params.text_, static_cast<unsigned>(requested_limit), lang_indices,
      ctx, place, static_cast<float>(params.placeBias_),
      to_filter_type(params.type_), place_filter, bbox);

  auto by_name =
      suggestions_to_response(t_, f_, ae_, tt_, tags_, w_, pl_, matches_,
                              lang_indices, token_pos, ctx.suggestions_);
  auto res = stop_code_matches(*this, params, place,
                               required_modes.value_or(0U), bbox, lang_indices,
                               static_cast<std::size_t>(requested_limit));
  if (res.empty()) {
    return by_name;
  }

  // Lower adr scores are better: rank the code matches ahead of the others.
  auto const best_by_name = by_name.empty() ? 0.0 : by_name.front().score_;
  for (auto i = 0U; i != res.size(); ++i) {
    res[i].score_ =
        std::min(best_by_name, 0.0) - static_cast<double>(res.size() - i);
  }
  for (auto& m : by_name) {
    if (res.size() == static_cast<std::size_t>(requested_limit)) {
      break;
    }
    if (utl::find_if(res, [&](api::Match const& x) {
          return x.id_ == m.id_;
        }) == end(res)) {
      res.push_back(std::move(m));
    }
  }
  return res;
}

}  // namespace motis::ep
