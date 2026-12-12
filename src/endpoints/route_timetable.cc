#include "motis/endpoints/route_timetable.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "date/date.h"
#include "date/tz.h"

#include "fmt/format.h"

#include "utl/to_vec.h"
#include "utl/verify.h"

#include "net/bad_request_exception.h"
#include "net/not_found_exception.h"

#include "nigiri/rt/frun.h"
#include "nigiri/timetable.h"

#include "motis/place.h"
#include "motis/tag_lookup.h"
#include "motis/timetable/clasz_to_mode.h"

namespace n = nigiri;

namespace motis::ep {

namespace {

constexpr auto const kApiVersion = 6U;

struct route_ref {
  n::source_idx_t src_;
  n::route_id_idx_t r_id_;
};

route_ref resolve_route(n::timetable const& tt,
                        tag_lookup const& tags,
                        std::string_view const id) {
  auto const split = id.find('_');
  auto const src = split == std::string_view::npos
                       ? n::source_idx_t::invalid()
                       : tags.get_src(id.substr(0U, split));
  auto const r_id =
      src == n::source_idx_t::invalid() || to_idx(src) >= tt.route_ids_.size()
          ? std::nullopt
          : tt.route_ids_[src].ids_.find(id.substr(split + 1U));
  utl::verify<net::not_found_exception>(r_id.has_value(), "unknown route {:?}",
                                        id);
  return {src, *r_id};
}

date::sys_days parse_date(std::string_view const s) {
  auto const number = [&](std::size_t const from, std::size_t const len) {
    auto value = 0;
    auto const begin = s.data() + from;
    auto const [ptr, ec] = std::from_chars(begin, begin + len, value);
    return ec == std::errc{} && ptr == begin + len ? value : -1;
  };
  auto const y =
      s.size() == 10U && s[4] == '-' && s[7] == '-' ? number(0U, 4U) : -1;
  auto const m = y == -1 ? -1 : number(5U, 2U);
  auto const d = m == -1 ? -1 : number(8U, 2U);
  auto const ymd = date::year{y} / date::month{static_cast<unsigned>(m)} /
                   date::day{static_cast<unsigned>(d)};
  utl::verify<net::bad_request_exception>(
      y != -1 && m != -1 && d != -1 && ymd.ok(),
      "invalid date {:?}, expected YYYY-MM-DD", s);
  return date::sys_days{ymd};
}

// One trip of the route on one transport, before choosing a day.
struct trip_section {
  n::trip_idx_t trip_;
  n::transport_idx_t t_;
  n::interval<n::stop_idx_t> stops_;
};

// Trips with a GTFS direction_id are grouped by it, others by their first
// and last station.
struct direction_key {
  friend bool operator<(direction_key const& a, direction_key const& b) {
    return std::tie(a.id_, a.from_, a.to_) < std::tie(b.id_, b.from_, b.to_);
  }

  std::optional<bool> id_{};
  n::location_idx_t from_{n::location_idx_t::invalid()};
  n::location_idx_t to_{n::location_idx_t::invalid()};
};

// First and last stops are counted separately: on a branched line the
// commonest pair can end at a different branch than most trips.
struct direction_stats {
  std::map<n::location_idx_t, unsigned> firsts_;
  std::map<n::location_idx_t, unsigned> lasts_;
  std::map<n::translation_idx_t, unsigned> headsigns_;
  std::vector<std::pair<n::unixtime_t, api::RouteRun>> runs_;
};

template <typename T>
T most_common(std::map<T, unsigned> const& counts) {
  return std::ranges::max_element(
             counts, {}, [](auto const& entry) { return entry.second; })
      ->first;
}

std::pair<n::location_idx_t, n::location_idx_t> terminals(
    n::timetable const& tt, trip_section const& s) {
  auto const seq = tt.route_location_seq_[tt.transport_route_[s.t_]];
  auto const station = [&](n::stop_idx_t const i) {
    return tt.locations_.get_root_idx(n::stop{seq[i]}.location_idx());
  };
  return {station(s.stops_.from_),
          station(static_cast<n::stop_idx_t>(s.stops_.to_ - 1U))};
}

n::translation_idx_t headsign(n::timetable const& tt, trip_section const& s) {
  auto const directions = tt.transport_section_directions_[s.t_];
  if (directions.empty()) {
    return n::kEmptyTranslation;
  }
  return directions.size() == 1U ? directions[0] : directions[s.stops_.from_];
}

direction_key get_direction(n::timetable const& tt, trip_section const& s) {
  if (tt.trip_has_gtfs_direction_id_.test(s.trip_)) {
    return {.id_ = tt.trip_direction_id_.test(s.trip_)};
  }
  auto const [from, to] = terminals(tt, s);
  return {.from_ = from, .to_ = to};
}

std::optional<std::string> non_empty(std::string_view const s) {
  return s.empty() ? std::nullopt : std::optional{std::string{s}};
}

}  // namespace

api::RouteTimetable route_timetable::operator()(
    boost::urls::url_view const& url) const {
  auto const q = api::routeTimetable_params{url.params()};
  auto const& lang = q.language_;
  auto const [src, r_id] = resolve_route(tt_, tags_, q.routeId_);
  auto const& rids = tt_.route_ids_[src];

  auto sections = std::vector<trip_section>{};
  for (auto const trip : rids.route_id_trips_[r_id]) {
    for (auto const [t, stops] : tt_.trip_transport_ranges_[trip]) {
      sections.push_back({trip, t, stops});
    }
  }
  utl::verify<net::not_found_exception>(!sections.empty(),
                                        "route {:?} has no trips", q.routeId_);

  auto const provider = rids.route_id_provider_[r_id];
  auto const* tz =
      provider == n::provider_idx_t::invalid() ||
              tt_.providers_[provider].tz_ == n::timezone_idx_t::invalid()
          ? nullptr
          : n::to_time_zone(tt_.timezones_[tt_.providers_[provider].tz_]);
  auto const tz_name =
      tz == nullptr ? std::nullopt : std::optional{std::string{tz->name()}};

  auto const today = [&]() {
    auto const now = std::chrono::system_clock::now();
    return tz == nullptr ? std::chrono::floor<date::days>(now)
                         : date::sys_days{
                               std::chrono::floor<date::days>(tz->to_local(now))
                                   .time_since_epoch()};
  };
  auto const day = q.date_.has_value() ? parse_date(*q.date_) : today();

  auto directions = std::map<direction_key, direction_stats>{};
  for (auto const& s : sections) {
    auto& d = directions[get_direction(tt_, s)];
    auto const [first, last] = terminals(tt_, s);
    ++d.firsts_[first];
    ++d.lasts_[last];
    if (auto const h = headsign(tt_, s); h != n::kEmptyTranslation) {
      ++d.headsigns_[h];
    }
  }

  auto patterns = std::vector<std::vector<n::stop::value_type>>{};
  auto const get_pattern = [&](trip_section const& s) {
    auto const seq = tt_.route_location_seq_[tt_.transport_route_[s.t_]];
    auto stops = std::vector<n::stop::value_type>{seq.begin() + s.stops_.from_,
                                                  seq.begin() + s.stops_.to_};
    // In a block the boundary stops also carry the neighbouring trip's flags:
    // nobody alights at a run's first stop or boards at its last.
    auto const front = n::stop{stops.front()};
    auto const back = n::stop{stops.back()};
    stops.front() = n::stop{front.location_idx(), front.in_allowed(), false,
                            front.in_allowed_wheelchair(), false}
                        .value();
    stops.back() = n::stop{back.location_idx(), false, back.out_allowed(),
                           false, back.out_allowed_wheelchair()}
                       .value();
    auto const it = std::ranges::find(patterns, stops);
    if (it != end(patterns)) {
      return static_cast<std::int64_t>(std::distance(begin(patterns), it));
    }
    patterns.push_back(std::move(stops));
    return static_cast<std::int64_t>(patterns.size() - 1U);
  };

  auto const interval_from = tt_.internal_interval_days().from_;
  for (auto const& s : sections) {
    auto const [first_dep_offset, tz_offset] =
        tt_.transport_first_dep_offset_[s.t_].to_offset();
    // The day on which the transport (the vehicle block) runs for service
    // day `day`; nigiri gives every trip of a block its transport's day.
    auto const utc_day = (day + first_dep_offset - interval_from).count();
    if (utc_day < 0 || utc_day >= n::kMaxDays ||
        !tt_.is_transport_active(s.t_, n::day_idx_t{utc_day})) {
      continue;
    }
    auto const fr = n::rt::frun{
        tt_,
        nullptr,
        {.t_ = {s.t_, n::day_idx_t{utc_day}}, .stop_range_ = s.stops_}};

    auto const first = s.stops_.from_;
    auto const last = static_cast<n::stop_idx_t>(s.stops_.to_ - 1U);
    auto times = std::vector<api::RouteStopTime>{};
    times.reserve(s.stops_.size());
    for (auto const stop : fr) {
      auto& st = times.emplace_back();
      if (stop.stop_idx_ != last) {
        st.departure_ = {stop.scheduled_time(n::event_type::kDep)};
      }
      if (stop.stop_idx_ != first) {
        auto const arr = stop.scheduled_time(n::event_type::kArr);
        if (stop.stop_idx_ == last ||
            arr != stop.scheduled_time(n::event_type::kDep)) {
          st.arrival_ = {arr};
        }
      }
    }

    directions[get_direction(tt_, s)].runs_.emplace_back(
        fr[0].scheduled_time(n::event_type::kDep),
        api::RouteRun{
            .tripId_ = tags_.id(tt_, fr[0], n::event_type::kDep),
            .headsign_ = non_empty(tt_.translate(lang, headsign(tt_, s))),
            .pattern_ = get_pattern(s),
            .stopTimes_ = std::move(times)});
  }

  auto res = api::RouteTimetable{
      .routeId_ = q.routeId_,
      .mode_ = to_mode(tt_.route_clasz_[tt_.transport_route_[sections[0].t_]],
                       kApiVersion),
      .routeType_ =
          static_cast<std::int64_t>(to_idx(rids.route_id_type_[r_id])),
      .shortName_ =
          std::string{tt_.translate(lang, rids.route_id_short_names_[r_id])},
      .longName_ =
          std::string{tt_.translate(lang, rids.route_id_long_names_[r_id])},
      .color_ = to_str(rids.route_id_colors_[r_id].color_),
      .textColor_ = to_str(rids.route_id_colors_[r_id].text_color_),
      .agencyId_ = provider == n::provider_idx_t::invalid()
                       ? std::nullopt
                       : tags_.agency_id(tt_, tt_.providers_[provider]),
      .agencyName_ =
          provider == n::provider_idx_t::invalid()
              ? std::nullopt
              : non_empty(tt_.translate(lang, tt_.providers_[provider].name_)),
      .date_ = date::format("%F", day),
      .tz_ = tz_name};

  auto const name = [&](n::location_idx_t const l) {
    return std::string{tt_.translate(lang, tt_.locations_.names_[l])};
  };
  for (auto& [key, d] : directions) {
    std::ranges::sort(d.runs_, [](auto const& a, auto const& b) {
      return std::tie(a.first, a.second.tripId_) <
             std::tie(b.first, b.second.tripId_);
    });
    auto const from = most_common(d.firsts_);
    auto const to = most_common(d.lasts_);
    res.directions_.push_back(api::RouteDirection{
        .directionId_ = key.id_.transform(
            [](bool const id) { return static_cast<std::int64_t>(id); }),
        .headsign_ =
            d.headsigns_.empty()
                ? std::nullopt
                : non_empty(tt_.translate(lang, most_common(d.headsigns_))),
        .from_ = name(from),
        .to_ = name(to),
        .runs_ =
            utl::to_vec(d.runs_, [](auto& r) { return std::move(r.second); })});
  }
  std::ranges::stable_sort(res.directions_, [](api::RouteDirection const& a,
                                               api::RouteDirection const& b) {
    return std::tuple{!a.directionId_.has_value(), a.directionId_, a.from_,
                      a.to_} < std::tuple{!b.directionId_.has_value(),
                                          b.directionId_, b.from_, b.to_};
  });

  for (auto const& p : patterns) {
    auto& stops = res.patterns_.emplace_back().stops_;
    for (auto const v : p) {
      auto const s = n::stop{v};
      auto place = to_place(&tt_, &tags_, w_, pl_, matches_, ae_, tz_, lang,
                            tt_location{s.location_idx()}, osr::location{},
                            osr::location{}, "", tz_name);
      place.pickupType_ = s.in_allowed()
                              ? api::PickupDropoffTypeEnum::NORMAL
                              : api::PickupDropoffTypeEnum::NOT_ALLOWED;
      place.dropoffType_ = s.out_allowed()
                               ? api::PickupDropoffTypeEnum::NORMAL
                               : api::PickupDropoffTypeEnum::NOT_ALLOWED;
      stops.push_back(std::move(place));
    }
  }
  return res;
}

}  // namespace motis::ep
