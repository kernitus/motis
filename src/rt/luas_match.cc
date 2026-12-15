#include "motis/rt/luas_match.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>

#include "date/tz.h"
#include "fmt/format.h"
#include "utf8proc.h"

#include "nigiri/timetable.h"

#include "gtfsrt/gtfs-realtime.pb.h"

#include "motis/rt/luas_network.h"
#include "motis/rt/operator_schedule.h"

namespace motis {
namespace {

namespace n = nigiri;
using namespace std::chrono_literals;
using time = date::sys_seconds;

constexpr auto kCaptureSkew = 60s;
constexpr auto kPriorAge = 180s;
constexpr auto kTravelTolerance = 60s;
constexpr auto kLinkTolerance = 90s;
constexpr auto kEarly = 5min;
constexpr auto kLate = 30min;
constexpr auto kMaxForecasts = 64U;
// Costs use twice the mean delay penalty to retain half seconds exactly.
constexpr auto kOmitCost = 1200;
constexpr auto kMinAdvantage = 120;
constexpr auto kNoMatch = -1;

using trip_key = std::pair<n::trip_idx_t, date::sys_days>;
using service_key = std::variant<n::string_idx_t, n::bitfield_idx_t>;
using corridor =
    std::tuple<n::location_idx_t, n::location_idx_t, std::string, std::string>;
using index_pair = std::pair<std::size_t, std::size_t>;

struct segment {
  trip_key trip_;
  service_key service_;
  unsigned direction_;
  unsigned first_sequence_, second_sequence_;
  time first_, second_, first_departure_;
  std::optional<time> previous_departure_;
};

struct observation {
  time at_;
  bool due_;
};

struct observed_pair {
  observation const* first_;
  observation const* second_;
};

struct prior_pair {
  time first_, second_;
  std::optional<trip_key> trip_;
};

struct paired_forecasts {
  std::vector<observed_pair> pairs_;
  std::vector<std::optional<trip_key>> linked_;
  std::vector<std::pair<std::size_t, segment const*>> updates_;
};

using by_destination =
    std::map<std::string, std::vector<observation>, std::less<>>;

struct observed_board {
  time observed_;
  std::array<by_destination, 2> calls_;
};

std::string destination_key(std::string_view const name) {
  if (name.empty()) {
    return {};
  }
  auto* output = static_cast<utf8proc_uint8_t*>(nullptr);
  auto const size = utf8proc_map(
      reinterpret_cast<utf8proc_uint8_t const*>(name.data()), name.size(),
      &output,
      static_cast<utf8proc_option_t>(UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD));
  auto const buffer = std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)>{
      output, std::free};
  if (size <= 0) {
    return {};
  }

  auto result = std::string{};
  auto space = false;
  for (auto offset = utf8proc_ssize_t{0}; offset < size;) {
    auto cp = utf8proc_int32_t{};
    auto const length = utf8proc_iterate(output + offset, size - offset, &cp);
    if (length <= 0) {
      return {};
    }
    auto const category = utf8proc_category(cp);
    if (category == UTF8PROC_CATEGORY_ZS || category == UTF8PROC_CATEGORY_ZL ||
        category == UTF8PROC_CATEGORY_ZP || (cp >= 9 && cp <= 13) ||
        cp == 0x85) {
      space = !result.empty();
    } else {
      if (space) {
        result.push_back(' ');
        space = false;
      }
      result.append(reinterpret_cast<char const*>(output + offset),
                    static_cast<std::size_t>(length));
    }
    offset += length;
  }
  return result;
}

template <typename First, typename Second, typename Compatible>
std::vector<index_pair> unique_links(First const& left,
                                     Second const& right,
                                     Compatible compatible) {
  auto counts = std::vector<std::size_t>(left.size());
  auto targets = std::vector<std::size_t>(left.size());
  auto reciprocals = std::vector<std::size_t>(right.size());
  for (auto i = std::size_t{0}; i != left.size(); ++i) {
    for (auto j = std::size_t{0}; j != right.size(); ++j) {
      if (compatible(left[i], right[j])) {
        ++counts[i];
        targets[i] = j;
        ++reciprocals[j];
      }
    }
  }
  auto links = std::vector<index_pair>{};
  for (auto i = std::size_t{0}; i != left.size(); ++i) {
    if (counts[i] == 1U && reciprocals[targets[i]] == 1U) {
      links.emplace_back(i, targets[i]);
    }
  }
  return links;
}

std::vector<observed_pair> pair_calls(
    std::span<observation const> const first,
    std::span<observation const> const second,
    std::set<std::chrono::seconds> const& durations) {
  auto pairs = std::vector<observed_pair>{};
  for (auto const& [i, j] : unique_links(
           first, second, [&](observation const& a, observation const& b) {
             auto const duration = b.at_ - a.at_;
             if (duration < 0s) {
               return false;
             }
             auto const similar =
                 durations.lower_bound(duration - kTravelTolerance);
             return similar != end(durations) &&
                    *similar <= duration + kTravelTolerance;
           })) {
    // A due or expired forecast can make a neighbouring time ambiguous.
    if (!first[i].due_ && !second[j].due_) {
      pairs.push_back({&first[i], &second[j]});
    }
  }
  std::ranges::sort(pairs, [](observed_pair const& a, observed_pair const& b) {
    return std::tie(a.first_->at_, a.second_->at_) <
           std::tie(b.first_->at_, b.second_->at_);
  });
  return pairs;
}

int pairing_cost(observed_pair const& pair, segment const& run) {
  auto const first = pair.first_->at_ - run.first_;
  auto const second = pair.second_->at_ - run.second_;
  if (abs(second - first) > kTravelTolerance || first < -kEarly ||
      first > kLate || second < -kEarly || second > kLate) {
    return kNoMatch;
  }
  auto const penalty = [](std::chrono::seconds const delay) {
    return static_cast<int>(std::max(delay, -2 * delay).count());
  };
  return penalty(first) + penalty(second);
}

bool valid_at_minute_precision(observed_pair const& pair, segment const& run) {
  using std::chrono::minutes;
  auto const first = date::floor<minutes>(pair.first_->at_);
  if (run.previous_departure_ &&
      first <= date::floor<minutes>(*run.previous_departure_)) {
    return false;
  }
  // Nigiri propagates the first arrival's delay to the first departure.
  auto const dwell = date::floor<minutes>(run.first_departure_) -
                     date::floor<minutes>(run.first_);
  return first + dwell < date::floor<minutes>(pair.second_->at_);
}

using costs = std::vector<std::vector<int>>;

struct assignment {
  int cost_;
  std::vector<index_pair> pairs_;
};

assignment optimise(costs const& options,
                    std::optional<index_pair> const excluded = std::nullopt) {
  auto const n = options.size();
  auto const m = n == 0U ? 0U : options.front().size();
  auto scores = costs(n + 1U, std::vector<int>(m + 1U));
  for (auto i = n; i-- != 0U;) {
    scores[i][m] = kOmitCost + scores[i + 1][m];
    for (auto j = m; j-- != 0U;) {
      auto score = std::min(kOmitCost + scores[i + 1][j], scores[i][j + 1]);
      if (options[i][j] != kNoMatch && excluded != index_pair{i, j}) {
        score = std::min(score, options[i][j] + scores[i + 1][j + 1]);
      }
      scores[i][j] = score;
    }
  }

  auto result = assignment{scores[0][0], {}};
  if (!excluded) {
    auto i = std::size_t{0};
    auto j = std::size_t{0};
    while (i != n && j != m) {
      auto const score = scores[i][j];
      if (score == kOmitCost + scores[i + 1][j]) {
        ++i;
      } else if (score == scores[i][j + 1]) {
        ++j;
      } else {
        result.pairs_.emplace_back(i++, j++);
      }
    }
  }
  return result;
}

costs candidates(std::span<observed_pair const> const pairs,
                 std::span<segment const> const runs) {
  auto result = costs(pairs.size(), std::vector<int>(runs.size(), kNoMatch));
  for (auto i = std::size_t{0}; i != pairs.size(); ++i) {
    using calendar = std::pair<service_key, date::sys_days>;
    auto service = std::optional<calendar>{};
    for (auto j = std::size_t{0}; j != runs.size(); ++j) {
      auto const cost = pairing_cost(pairs[i], runs[j]);
      if (cost == kNoMatch) {
        continue;
      }
      auto const next = calendar{runs[j].service_, runs[j].trip_.second};
      if (service && *service != next) {
        // Several active schedules could explain this tram.
        std::ranges::fill(result[i], kNoMatch);
        break;
      }
      service = next;
      result[i][j] = cost;
    }
  }
  return result;
}

bool downstream_order(index_pair const a,
                      index_pair const b,
                      std::span<observed_pair const> const pairs,
                      std::span<segment const> const runs) {
  return pairs[a.first].second_->at_ <= pairs[b.first].second_->at_ &&
         runs[a.second].second_ <= runs[b.second].second_;
}

paired_forecasts assign_pairs(std::vector<observed_pair> pairs,
                              std::span<segment const> const schedule,
                              std::span<prior_pair const> const prior) {
  auto result = paired_forecasts{std::move(pairs), {}, {}};
  auto const count = result.pairs_.size();
  if (count == 0U) {
    return result;
  }
  auto const& fresh = result.pairs_;
  result.linked_.resize(count);
  auto const first = std::ranges::lower_bound(
      schedule, fresh.front().first_->at_ - kLate, {}, &segment::first_);
  auto const last = std::ranges::upper_bound(
      schedule, fresh.back().first_->at_ + kEarly, {}, &segment::first_);
  auto const runs = std::span<segment const>{first, last};

  auto costs_by_run = candidates(fresh, runs);
  auto anchors = std::vector<index_pair>{};
  auto reserved = std::set<trip_key>{};
  auto const nearby = [](prior_pair const& before, observed_pair const& now) {
    return abs(now.first_->at_ - before.first_) <= kLinkTolerance &&
           abs(now.second_->at_ - before.second_) <= kLinkTolerance;
  };
  for (auto const& [old, i] : unique_links(prior, fresh, nearby)) {
    if (!prior[old].trip_) {
      continue;
    }
    auto const trip = *prior[old].trip_;
    result.linked_[i] = trip;
    reserved.insert(trip);
    auto j = std::size_t{0};
    while (j != runs.size() &&
           (costs_by_run[i][j] == kNoMatch || runs[j].trip_ != trip)) {
      ++j;
    }
    if (j == runs.size()) {
      // A linked tram can remain unmatched, but cannot take another trip.
      std::ranges::fill(costs_by_run[i], kNoMatch);
    } else {
      anchors.emplace_back(i, j);
    }
  }
  std::ranges::sort(anchors);
  for (auto i = 1U; i < anchors.size(); ++i) {
    auto const a = anchors[i - 1U];
    auto const b = anchors[i];
    if (a.second >= b.second || !downstream_order(a, b, fresh, runs)) {
      return result;
    }
  }

  auto matched = anchors;
  auto pair_begin = std::size_t{0};
  auto run_begin = std::size_t{0};
  anchors.emplace_back(count, runs.size());
  for (auto const& [pair_end, run_end] : anchors) {
    auto choices = costs(pair_end - pair_begin,
                         std::vector<int>(run_end - run_begin, kNoMatch));
    auto const before = index_pair{pair_begin == 0U ? 0U : pair_begin - 1U,
                                   run_begin == 0U ? 0U : run_begin - 1U};
    auto const after = index_pair{pair_end, run_end};
    for (auto i = pair_begin; i != pair_end; ++i) {
      for (auto j = run_begin; j != run_end; ++j) {
        auto const edge = index_pair{i, j};
        if (!reserved.contains(runs[j].trip_) &&
            (pair_begin == 0U || downstream_order(before, edge, fresh, runs)) &&
            (pair_end == count || downstream_order(edge, after, fresh, runs))) {
          choices[i - pair_begin][j - run_begin] = costs_by_run[i][j];
        }
      }
    }
    auto const optimum = optimise(choices);
    for (auto const& edge : optimum.pairs_) {
      if (optimise(choices, edge).cost_ - optimum.cost_ > kMinAdvantage) {
        matched.emplace_back(pair_begin + edge.first, run_begin + edge.second);
      }
    }
    pair_begin = pair_end + 1U;
    run_begin = run_end + 1U;
  }

  // Keep unsafe candidates in the identity comparison, then drop the updates
  // which would imply equal or reversed stop times at minute precision.
  std::erase_if(matched, [&](index_pair const edge) {
    return !valid_at_minute_precision(fresh[edge.first], runs[edge.second]);
  });
  std::ranges::sort(matched);
  auto conflicting = std::vector<bool>(count);
  for (auto i = 0U; i != matched.size(); ++i) {
    for (auto j = i + 1U; j != matched.size(); ++j) {
      if (!downstream_order(matched[i], matched[j], fresh, runs)) {
        conflicting[matched[i].first] = true;
        conflicting[matched[j].first] = true;
      }
    }
  }
  for (auto const& [i, j] : matched) {
    if (!conflicting[i]) {
      result.updates_.emplace_back(i, &runs[j]);
    }
  }
  return result;
}

struct proposed_update {
  corridor const* corridor_;
  segment const* run_;
  observed_pair pair_;
  std::size_t index_;
};

struct observed_call {
  observation const* value_;
  n::location_idx_t stop_;
  unsigned sequence_;
};

std::array<observed_call, 2> calls(proposed_update const& p) {
  return {
      {{p.pair_.first_, std::get<0>(*p.corridor_), p.run_->first_sequence_},
       {p.pair_.second_, std::get<1>(*p.corridor_), p.run_->second_sequence_}}};
}

bool joins(proposed_update const* a, proposed_update const* b) {
  auto const last = calls(*a).back();
  auto const next = calls(*b).front();
  return last.sequence_ == next.sequence_ && last.stop_ == next.stop_ &&
         last.value_ == next.value_;
}

std::span<proposed_update const* const> longest_chain(
    std::vector<proposed_update const*>& updates) {
  std::ranges::sort(updates, {}, [](proposed_update const* p) {
    return p->run_->first_sequence_;
  });
  auto const list = std::span<proposed_update const* const>{updates};
  auto best = list.first(1);
  auto start = std::size_t{0};
  for (auto i = std::size_t{1}; i != list.size(); ++i) {
    if (!joins(list[i - 1U], list[i])) {
      start = i;
    }
    if (i - start + 1U > best.size()) {
      best = list.subspan(start, i - start + 1U);
    }
  }
  return best;
}

struct corridor_schedule {
  std::vector<segment> segments_;
  std::set<std::chrono::seconds> durations_;
  bool conflicting_directions_{false};
};

}  // namespace

struct luas_matcher::state {
  operator_schedule& schedule_;
  luas_network const& network_;
  std::map<corridor, corridor_schedule> corridors_{};
  std::optional<date::sys_days> day_{};
  std::map<corridor, std::vector<prior_pair>> prior_{};
  std::optional<time> last_observation_{};

  void load_day(date::sys_days today);
  void write_updates(transit_realtime::FeedMessage&,
                     std::map<corridor const*, paired_forecasts>&);
};

void luas_matcher::state::load_day(date::sys_days const today) {
  if (day_ == today) {
    return;
  }
  corridors_.clear();
  for (auto const day : {today - date::days{1}, today, today + date::days{1}}) {
    for (auto const& run : schedule_.runs(day)) {
      auto const direction = schedule_.direction(run.trip_);
      if (!direction || run.calls_.size() < 2U) {
        continue;
      }
      auto const line = luas_line_name(schedule_.route_name(run.trip_));
      auto const destination = destination_key(
          schedule_.tt_.get_default_translation(run.calls_.front().headsign_));
      if (line.empty() || destination.empty()) {
        continue;
      }
      auto const service =
          run.service_id_ == n::string_idx_t::invalid()
              ? service_key{schedule_.tt_
                                .transport_traffic_days_[run.run_.t_.t_idx_]}
              : service_key{run.service_id_};
      for (auto i = 0U; i + 1U < run.calls_.size(); ++i) {
        auto const& a = run.calls_[i];
        auto const& b = run.calls_[i + 1U];
        auto const first = a.arrival_ ? a.arrival_ : a.departure_;
        auto const second = b.arrival_ ? b.arrival_ : b.departure_;
        auto previous = std::optional<time>{};
        if (i != 0U) {
          previous = run.calls_[i - 1U].departure_;
        }
        if (!first || !second || *second <= *first || !a.departure_ ||
            (i != 0U && !previous)) {
          continue;
        }
        auto& current = corridors_[{a.stop_, b.stop_, destination, line}];
        if (!current.segments_.empty() &&
            current.segments_.front().direction_ != direction) {
          current.conflicting_directions_ = true;
        }
        current.segments_.push_back(segment{{run.trip_, day},
                                            service,
                                            *direction,
                                            a.sequence_,
                                            b.sequence_,
                                            *first,
                                            *second,
                                            *a.departure_,
                                            previous});
        current.durations_.insert(*second - *first);
      }
    }
  }
  for (auto& [key, corridor] : corridors_) {
    std::ranges::sort(corridor.segments_,
                      [](segment const& a, segment const& b) {
                        return std::tie(a.first_, a.second_, a.trip_) <
                               std::tie(b.first_, b.second_, b.trip_);
                      });
  }
  day_ = today;
}

void luas_matcher::state::write_updates(
    transit_realtime::FeedMessage& feed,
    std::map<corridor const*, paired_forecasts>& paired) {
  using trip_call = std::pair<trip_key, unsigned>;
  auto updates = std::vector<proposed_update>{};
  auto trips_by_obs = std::map<observation const*, std::set<trip_key>>{};
  auto calls_by_obs = std::map<observation const*, std::set<trip_call>>{};
  auto obs_by_call = std::map<trip_call, std::set<observation const*>>{};
  for (auto const& [key, matches] : paired) {
    for (auto i = 0U; i != matches.pairs_.size(); ++i) {
      if (matches.linked_[i]) {
        trips_by_obs[matches.pairs_[i].first_].insert(*matches.linked_[i]);
        trips_by_obs[matches.pairs_[i].second_].insert(*matches.linked_[i]);
      }
    }
    for (auto const& [i, run] : matches.updates_) {
      auto const& update = updates.emplace_back(key, run, matches.pairs_[i], i);
      for (auto const& call : calls(update)) {
        auto const call_key = trip_call{run->trip_, call.sequence_};
        trips_by_obs[call.value_].insert(run->trip_);
        calls_by_obs[call.value_].insert(call_key);
        obs_by_call[call_key].insert(call.value_);
      }
    }
  }

  auto conflicts = std::set<observation const*>{};
  for (auto const& [obs, keys] : trips_by_obs) {
    if (keys.size() > 1 || calls_by_obs[obs].size() > 1) {
      conflicts.insert(obs);
    }
  }
  for (auto const& [key, observations] : obs_by_call) {
    if (observations.size() > 1U) {
      conflicts.insert(begin(observations), end(observations));
    }
  }

  auto by_trip = std::map<trip_key, std::vector<proposed_update const*>>{};
  auto const conflicting = [&](observed_pair const& p) {
    return conflicts.contains(p.first_) || conflicts.contains(p.second_);
  };
  for (auto const& update : updates) {
    if (!conflicting(update.pair_)) {
      by_trip[update.run_->trip_].push_back(&update);
    }
  }
  for (auto& [key, matches] : paired) {
    for (auto i = 0U; i != matches.pairs_.size(); ++i) {
      if (conflicting(matches.pairs_[i])) {
        matches.linked_[i].reset();
      }
    }
  }

  for (auto& [trip, proposed] : by_trip) {
    auto const [id, day] = trip;
    auto const trip_id = schedule_.trip_id(id);
    auto const date = date::format("%Y%m%d", day);
    auto const chain = longest_chain(proposed);
    auto* const entry = feed.add_entity();
    entry->set_id(fmt::format("luas-{}-{}", trip_id, date));
    auto* const update = entry->mutable_trip_update();
    auto* const descriptor = update->mutable_trip();
    descriptor->set_trip_id(trip_id);
    descriptor->set_start_date(date);
    descriptor->set_route_id(schedule_.route_id(id));
    descriptor->set_direction_id(chain.front()->run_->direction_);
    update->set_timestamp(feed.header().timestamp());
    auto const add = [&](observed_call const& call) {
      auto* const stop = update->add_stop_time_update();
      stop->set_stop_sequence(call.sequence_);
      stop->set_stop_id(schedule_.stop_id(call.stop_));
      stop->mutable_arrival()->set_time(
          call.value_->at_.time_since_epoch().count());
    };
    add(calls(*chain.front()).front());
    for (auto const* proposal : chain) {
      add(calls(*proposal).back());
      paired.at(proposal->corridor_).linked_[proposal->index_] = trip;
    }
  }

  prior_.clear();
  for (auto const& [key, matches] : paired) {
    auto& previous = prior_[*key];
    for (auto i = 0U; i != matches.pairs_.size(); ++i) {
      auto const& p = matches.pairs_[i];
      previous.push_back({p.first_->at_, p.second_->at_, matches.linked_[i]});
    }
  }
}

luas_matcher::luas_matcher(operator_schedule& schedule,
                           luas_network const& network)
    : state_{std::make_unique<state>(schedule, network)} {}

luas_matcher::~luas_matcher() = default;

transit_realtime::FeedMessage luas_matcher::convert(
    luas_boards const& forecasts, time const now) {
  auto& state = *state_;
  auto feed = transit_realtime::FeedMessage{};
  auto* const header = feed.mutable_header();
  header->set_gtfs_realtime_version("2.0");
  header->set_incrementality(transit_realtime::FeedHeader::FULL_DATASET);
  if (!state.last_observation_ || now - *state.last_observation_ > kPriorAge) {
    state.prior_.clear();
  }
  state.last_observation_.reset();

  auto observations = std::map<std::string_view, observed_board, std::less<>>{};
  for (auto const& [code, board] : forecasts) {
    if (board.observed_ > now || now - board.observed_ > kLuasBoardAge) {
      continue;
    }
    auto& target = observations[code];
    target.observed_ = board.observed_;
    state.last_observation_ = std::max(
        state.last_observation_.value_or(board.observed_), board.observed_);
    for (auto dir = 0U; dir != board.calls_.size(); ++dir) {
      if (board.calls_[dir].size() > kMaxForecasts) {
        continue;
      }
      for (auto const& forecast : board.calls_[dir]) {
        if (forecast.arrival_ < board.observed_ ||
            forecast.arrival_ - board.observed_ > 1h) {
          continue;
        }
        auto key = destination_key(forecast.destination_);
        if (!key.empty()) {
          target.calls_[dir][std::move(key)].push_back(
              {forecast.arrival_, forecast.due_ ||
                                      forecast.arrival_ == board.observed_ ||
                                      forecast.arrival_ < now});
        }
      }
    }
  }
  if (!state.last_observation_) {
    state.prior_.clear();
    return feed;
  }
  header->set_timestamp(state.last_observation_->time_since_epoch().count());

  static auto const* const dublin = date::locate_zone("Europe/Dublin");
  state.load_day(date::sys_days{
      date::floor<date::days>(dublin->to_local(now)).time_since_epoch()});
  auto paired = std::map<corridor const*, paired_forecasts>{};
  for (auto const& [key, schedule] : state.corridors_) {
    auto const& [first, second, destination, line] = key;
    auto const direction = schedule.segments_.front().direction_;
    auto const from = state.network_.code(first, direction);
    auto const to = state.network_.code(second, direction);
    if (from.empty() || to.empty() || from == to ||
        state.network_.line(from) != line || state.network_.line(to) != line ||
        schedule.conflicting_directions_) {
      continue;
    }
    auto const left = observations.find(from);
    auto const right = observations.find(to);
    if (left == end(observations) || right == end(observations) ||
        abs(left->second.observed_ - right->second.observed_) > kCaptureSkew) {
      continue;
    }
    auto const& upstream = left->second.calls_[direction];
    auto const& downstream = right->second.calls_[direction];
    auto const a = upstream.find(destination);
    auto const b = downstream.find(destination);
    if (a == end(upstream) || b == end(downstream)) {
      continue;
    }
    auto pairs = pair_calls(a->second, b->second, schedule.durations_);
    if (!pairs.empty()) {
      auto const prior = state.prior_.find(key);
      paired.emplace(&key, assign_pairs(std::move(pairs), schedule.segments_,
                                        prior == end(state.prior_)
                                            ? std::span<prior_pair const>{}
                                            : prior->second));
    }
  }
  state.write_updates(feed, paired);
  return feed;
}

}  // namespace motis
