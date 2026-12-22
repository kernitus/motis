#include "motis/rt_update.h"

#include <filesystem>
#include <variant>

#include "boost/asio/co_spawn.hpp"
#include "boost/asio/detached.hpp"
#include "boost/asio/experimental/parallel_group.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/this_coro.hpp"
#include "boost/asio/use_awaitable.hpp"
#include "boost/beast/core/buffers_to_string.hpp"

#include "utl/read_file.h"
#include "utl/timer.h"
#include "utl/verify.h"
#include "utl/visit.h"

#include "nigiri/rt/create_rt_timetable.h"
#include "nigiri/rt/gtfsrt_update.h"
#include "nigiri/rt/rt_timetable.h"
#include "nigiri/rt/rt_transfer_rules.h"

#if defined(NIGIRI_CUDA)
#include "nigiri/routing/gpu/raptor.h"
#endif

#include "motis/config.h"
#include "motis/data.h"
#include "motis/elevators/update_elevators.h"
#include "motis/http_req.h"
#include "motis/railviz.h"
#include "motis/repeat.h"
#include "motis/rt/auser.h"
#include "motis/rt/feed_poll.h"
#include "motis/rt/luas_feed.h"
#include "motis/rt/luas_network.h"
#include "motis/rt/native_feed.h"
#include "motis/rt/rt_metrics.h"
#include "motis/rt/stib_feed.h"
#include "motis/tag_lookup.h"
#include "motis/vehicle_positions.h"

namespace n = nigiri;
namespace asio = boost::asio;
namespace fs = std::filesystem;
using asio::awaitable;

namespace motis {

asio::awaitable<ptr<elevators>> update_elevators(config const& c,
                                                 data const& d,
                                                 n::rt_timetable& new_rtt) {
  utl::verify(c.has_elevators() && c.get_elevators()->url_ && c.timetable_,
              "elevator update requires settings for timetable + elevators");
  auto const res =
      co_await http_GET(boost::urls::url{*c.get_elevators()->url_},
                        c.get_elevators()->headers_.value_or(headers_t{}),
                        std::chrono::seconds{c.get_elevators()->http_timeout_});
  co_return update_elevators(c, d, get_http_body(res), new_rtt);
}

std::string get_dump_path(auto&& ep) {
  auto const normalize = [](std::string const& x) {
    auto ret = std::string{};
    ret.resize(x.size());
    for (auto [to, from] : utl::zip(ret, x)) {
      auto const c = from;
      if (('0' <= c && c <= '9') ||  //
          ('a' <= c && c <= 'z') ||  //
          ('A' <= c && c <= 'Z')) {
        to = c;
      } else {
        to = '_';
      }
    }
    return ret;
  };
  return fmt::format("dump_rt/{}-{}", ep.tag_, normalize(ep.ep_.url_));
}

struct gtfs_rt_endpoint {
  config::timetable::dataset::rt ep_;
  n::source_idx_t src_;
  std::string tag_;
  gtfsrt_metrics metrics_;
  std::uint32_t feed_id_;
  feed_poll poll_;
  feed_stats stats_;
  std::shared_ptr<native_feed> native_{};
  std::optional<luas_filter> filter_{};
  std::optional<feed_poll::time_point> next_filter_summary_{};
};

struct auser_endpoint {
  config::timetable::dataset::rt ep_;
  n::source_idx_t src_;
  std::string tag_;
  vdvaus_metrics metrics_;
};

using endpoints_t = std::vector<std::variant<gtfs_rt_endpoint, auser_endpoint>>;

using stats_t = std::variant<n::rt::statistics, n::rt::vdv_aus::statistics>;

bool finalize_rtt(n::timetable const& tt, n::rt_timetable& rtt) {
  n::rt::resolve_conflicts(tt, rtt);
  rtt.update_lbs(tt);
#if defined(NIGIRI_CUDA)
  try {
    rtt.gpu_rtt_.ptr_ = n::routing::gpu::make_gpu_rtt(tt, rtt);
    return true;
  } catch (std::exception const& e) {
    n::log(n::log_lvl::error, "motis.rt", "GPU rt timetable upload failed: {}",
           e.what());
    rtt.gpu_rtt_.ptr_.reset();
  }
#endif
  return false;
}

endpoints_t make_endpoints(config const& c, data& d) {
  auto endpoints = endpoints_t{};
  auto const metric_families = rt_metric_families{d.metrics_->registry_};
  for (auto const& [tag, dataset] : c.timetable_->datasets_) {
    if (dataset.rt_.has_value()) {
      auto const src = d.tags_->get_src(tag);
      for (auto const& ep : *dataset.rt_) {
        using protocol = config::timetable::dataset::rt::protocol;
        switch (ep.protocol_) {
          case protocol::irishrail:
          case protocol::luas:
          case protocol::stib:
          case protocol::nta:
          case protocol::gtfsrt: {
            auto native = std::shared_ptr<native_feed>{};
            auto filter = std::optional<luas_filter>{};
            if (ep.protocol_ == protocol::nta) {
              filter.emplace(*d.tt_, src);
            } else if (!c.timetable_->canned_rt_) {
              if (ep.protocol_ == protocol::irishrail) {
                native = make_irishrail_feed(*d.tt_, src, ep);
              } else if (ep.protocol_ == protocol::luas) {
                native = make_luas_feed(*d.tt_, src, ep);
              } else if (ep.protocol_ == protocol::stib) {
                native = make_stib_feed(*d.tt_, d.shapes_.get(), src, ep);
              }
            }
            endpoints.push_back(gtfs_rt_endpoint{
                ep, src, tag, gtfsrt_metrics{tag, metric_families},
                static_cast<std::uint32_t>(endpoints.size()),
                feed_poll{std::chrono::seconds{ep.update_interval_.value_or(
                              c.timetable_->update_interval_)},
                          ep.update_interval_.has_value()},
                feed_stats{}, std::move(native), std::move(filter)});
            break;
          }
          case protocol::siri_json:
          case protocol::siri: [[fallthrough]];
          case protocol::auser:
            endpoints.push_back(auser_endpoint{
                ep, src, tag, vdvaus_metrics{tag, metric_families}});
            break;
        }
      }
    }
  }
  return endpoints;
}

struct applied_gtfsrt {
  n::rt::statistics stats_;
  std::optional<luas_filter_counts> filter_counts_{};
};

applied_gtfsrt apply_gtfsrt(data const& d,
                            n::rt_timetable& rtt,
                            vehicle_position_updates& positions,
                            gtfs_rt_endpoint const& ep,
                            std::string_view const body,
                            std::optional<date::sys_seconds> const now) {
  auto message = transit_realtime::FeedMessage{};
  if (!message.ParseFromArray(body.data(), static_cast<int>(body.size()))) {
    return {.stats_ = {.parser_error_ = true}};
  }
  auto counts = std::optional<luas_filter_counts>{};
  if (ep.filter_) {
    counts = ep.filter_->remove(message);
  }
  // A dumped body can come from a native feed.
  using protocol = config::timetable::dataset::rt::protocol;
  auto const is_gtfsrt =
      ep.ep_.protocol_ == protocol::gtfsrt || ep.ep_.protocol_ == protocol::nta;
  positions.apply(ep.src_, ep.feed_id_, message, now, is_gtfsrt);
  if (auto const n_replaced = positions.replace_contradicted_predictions(
          *d.tt_, ep.feed_id_, message, now);
      n_replaced != 0U) {
    n::log(n::log_lvl::info, "motis.rt",
           "rt feed {}: vehicle positions replaced {} contradicted predictions",
           feed_log_name(ep.tag_, ep.ep_.url_), n_replaced);
  }
  return {n::rt::gtfsrt_update_msg(*d.tt_, rtt, ep.src_, ep.tag_, message,
                                   false, ep.feed_id_),
          counts};
}

// Applies the dumped rt bodies (dump_rt/) of all endpoints synchronously.
void apply_canned(data& d,
                  endpoints_t const& endpoints,
                  n::rt_timetable& rtt,
                  vehicle_position_updates& positions) {
  fmt::println("WARNING: READING CANNED RT");

  auto const stats = utl::to_vec(endpoints, [&](auto&& ep) -> stats_t {
    try {
      return utl::visit(
          ep,
          [&](gtfs_rt_endpoint const& g) -> stats_t {
            auto const path = get_dump_path(g);
            auto const body = utl::read_file(path.c_str());
            if (body.has_value()) {
              return apply_gtfsrt(d, rtt, positions, g, *body, std::nullopt)
                  .stats_;
            } else {
              return n::rt::statistics{.parser_error_ = true};
            }
          },
          [&](auser_endpoint const& a) -> stats_t {
            auto const path = get_dump_path(a);
            auto& auser = d.auser_->at(a.ep_.url_);
            auto const body = utl::read_file(path.c_str());
            if (body.has_value()) {
              return auser.consume_update(*body, rtt);
            } else {
              return n::rt::vdv_aus::statistics{.error_ = true};
            }
          });
    } catch (std::exception const& e) {
      std::cout << "EXCEPTION: " << e.what() << "\n";
      return n::rt::statistics{.parser_error_ = true};
    }
  });

  for (auto const [s, ep] : utl::zip(stats, endpoints)) {
    utl::visit(
        ep,
        [&](gtfs_rt_endpoint const& g) {
          n::log(n::log_lvl::info, "motis.rt",
                 "GTFS-RT update stats for tag={}, url={}: {}", g.tag_,
                 g.ep_.url_, fmt::streamed(std::get<n::rt::statistics>(s)));
        },
        [&](auser_endpoint const& a) {
          n::log(n::log_lvl::info, "motis.rt",
                 "VDV AUS update stats for tag={}, url={}:\n{}", a.tag_,
                 a.ep_.url_,
                 fmt::streamed(std::get<n::rt::vdv_aus::statistics>(s)));
        });
  }
}

// Fetches a GTFS-RT feed if it is due. Without a successful fetch, the body
// kept from an earlier cycle is applied, if any. Logs the feed's fetch summary
// once per feed_stats::kPeriod.
awaitable<n::rt::statistics> update_gtfsrt(
    data const& d,
    n::rt_timetable& rtt,
    vehicle_position_updates& positions,
    gtfs_rt_endpoint& g,
    bool const dump_rt,
    std::chrono::seconds const timeout,
    std::chrono::steady_clock::time_point const cycle) {
  auto const now =
      date::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  if (g.native_) {
    auto const& msg = g.native_->current(now);
    if (dump_rt) {
      auto out = std::ofstream{get_dump_path(g), std::ios::binary};
      msg.SerializeToOstream(&out);
    }
    positions.apply(g.src_, g.feed_id_, msg, now);
    co_return n::rt::gtfsrt_update_msg(*d.tt_, rtt, g.src_, g.tag_, msg, false,
                                       g.feed_id_);
  }
  if (auto const summary = g.stats_.summary(cycle); summary.has_value()) {
    n::log(n::log_lvl::info, "motis.rt", "rt feed {}: {}",
           feed_log_name(g.tag_, g.ep_.url_), *summary);
  }
  if (g.poll_.due(cycle)) {
    g.metrics_.updates_requested_.Increment();
    auto retry_after = std::optional<std::chrono::seconds>{};
    auto refused = false;
    try {
      constexpr auto kNtaLimit = 5U * 1024U * 1024U;
      auto const headers = g.ep_.headers_.value_or(headers_t{});
      auto const res = co_await (
          g.filter_ ? http_feed_GET(boost::urls::url{g.ep_.url_}, headers,
                                    timeout, kNtaLimit)
                    : http_GET(boost::urls::url{g.ep_.url_}, headers, timeout));
      if (res.result() == http::status::too_many_requests) {
        refused = true;
        retry_after = parse_retry_after(res[http::field::retry_after], now);
      }
      utl::verify(
          http::to_status_class(res.result()) == http::status_class::successful,
          "HTTP status {}", res.result_int());
      auto body =
          g.filter_ ? get_http_body(res, kNtaLimit) : get_http_body(res);
      if (dump_rt) {
        std::ofstream{get_dump_path(g)}.write(body.c_str(),
                                              static_cast<long>(body.size()));
      }
      auto const [stats, filter_counts] =
          apply_gtfsrt(d, rtt, positions, g, body, now);
      utl::verify(!stats.parser_error_ && !stats.no_header_,
                  "response is not a GTFS-RT feed");
      g.poll_.succeeded(cycle, std::move(body));
      g.stats_.succeeded(cycle, stats.feed_timestamp_);
      if (filter_counts &&
          (!g.next_filter_summary_ || cycle >= *g.next_filter_summary_)) {
        n::log(n::log_lvl::info, "motis.rt",
               "NTA trip updates removed {} Luas ({} with conflicting route "
               "IDs), retained {} with unresolved routes",
               filter_counts->removed_, filter_counts->conflicting_route_,
               filter_counts->unresolved_route_);
        g.next_filter_summary_ = cycle + feed_stats::kPeriod;
      }
      co_return stats;
    } catch (std::exception const& e) {
      g.poll_.failed(cycle, retry_after);
      g.stats_.failed(cycle, refused);
      g.metrics_.updates_error_.Increment();
      n::log(n::log_lvl::error, "motis.rt", "RT FETCH ERROR: tag={}, error={}",
             g.tag_, e.what());
    }
  }
  auto const* body = g.poll_.kept_body(cycle);
  co_return body != nullptr
      ? apply_gtfsrt(d, rtt, positions, g, *body, now).stats_
      : n::rt::statistics{.parser_error_ = true, .no_header_ = true};
}

awaitable<void> update_rt(config const& c,
                          data& d,
                          bool const dump_rt,
                          endpoints_t& endpoints,
                          vehicle_position_updates& positions,
                          std::chrono::steady_clock::time_point const cycle) {
  auto executor = co_await asio::this_coro::executor;
  // Create new real-time timetable.
  auto const today = std::chrono::time_point_cast<date::days>(
      std::chrono::system_clock::now());
  auto rtt = std::make_unique<n::rt_timetable>(
      c.timetable_->incremental_rt_update_
          ? n::rt_timetable{*d.rt_->rtt_}
          : n::rt::create_rt_timetable(*d.tt_, today));

  // Schedule updates for each real-time endpoint.
  auto const timeout = std::chrono::seconds{c.timetable_->http_timeout_};

  if (c.timetable_->canned_rt_) {
    apply_canned(d, endpoints, *rtt, positions);
  } else if (!endpoints.empty()) {
    auto const fetch = utl::to_vec(endpoints, [&](auto const& ep) {
      auto const* g = std::get_if<gtfs_rt_endpoint>(&ep);
      return g == nullptr || (!g->native_ && g->poll_.due(cycle));
    });
    auto awaitables = utl::to_vec(
        endpoints, [&](std::variant<gtfs_rt_endpoint, auser_endpoint>& x) {
          return boost::asio::co_spawn(
              executor,
              [&]() -> awaitable<std::variant<n::rt::statistics,
                                              n::rt::vdv_aus::statistics>> {
                auto ret = std::variant<n::rt::statistics,
                                        n::rt::vdv_aus::statistics>{};
                co_await std::visit(
                    utl::overloaded{
                        [&](gtfs_rt_endpoint& g) -> awaitable<void> {
                          ret = co_await update_gtfsrt(d, *rtt, positions, g,
                                                       dump_rt, timeout, cycle);
                        },
                        [&](auser_endpoint const& a) -> awaitable<void> {
                          a.metrics_.updates_requested_.Increment();
                          auto& auser = d.auser_->at(a.ep_.url_);
                          try {
                            auto const fetch_url =
                                boost::urls::url{auser.fetch_url(a.ep_.url_)};
                            fmt::println("[auser] fetch url: {}",
                                         fetch_url.c_str());
                            auto const res = co_await http_GET(
                                fetch_url, a.ep_.headers_.value_or(headers_t{}),
                                timeout);
                            auto body = get_http_body(res);
                            if (dump_rt) {
                              std::ofstream{get_dump_path(a)}.write(
                                  body.c_str(), static_cast<long>(body.size()));
                            }
                            ret = auser.consume_update(body, *rtt, true);
                          } catch (std::exception const& e) {
                            a.metrics_.updates_error_.Increment();
                            n::log(
                                n::log_lvl::error, "motis.rt",
                                "VDV AUS FETCH ERROR: tag={}, url={}, error={}",
                                a.tag_, a.ep_.url_, e.what());
                            ret =
                                nigiri::rt::vdv_aus::statistics{.error_ = true};
                          }
                        }},
                    x);
                co_return ret;
              },
              asio::deferred);
        });

    // Wait for all updates to finish
    auto [_, exceptions, stats] =
        co_await asio::experimental::make_parallel_group(awaitables)
            .async_wait(asio::experimental::wait_for_all(),
                        asio::use_awaitable);

    //  Print statistics.
    for (auto const [ep, ex, s, fetched] :
         utl::zip(endpoints, exceptions, stats, fetch)) {
      utl::visit(
          ep,
          [&](gtfs_rt_endpoint const& g) {
            try {
              if (ex) {
                std::rethrow_exception(ex);
              }

              if (fetched) {
                g.metrics_.updates_successful_.Increment();
                g.metrics_.last_update_timestamp_.SetToCurrentTime();
              }
              g.metrics_.update(std::get<n::rt::statistics>(s));

              n::log(n::log_lvl::info, "motis.rt",
                     "GTFS-RT update stats for tag={}, url={}: {}", g.tag_,
                     g.ep_.url_, fmt::streamed(std::get<n::rt::statistics>(s)));
            } catch (std::exception const& e) {
              g.metrics_.updates_error_.Increment();
              n::log(n::log_lvl::error, "motis.rt",
                     "GTFS-RT update failed: tag={}, url={}, error={}", g.tag_,
                     g.ep_.url_, e.what());
            }
          },
          [&](auser_endpoint const& a) {
            try {
              if (ex) {
                std::rethrow_exception(ex);
              }

              a.metrics_.updates_successful_.Increment();
              a.metrics_.last_update_timestamp_.SetToCurrentTime();
              a.metrics_.update(std::get<n::rt::vdv_aus::statistics>(s));

              n::log(n::log_lvl::info, "motis.rt",
                     "VDV AUS update stats for tag={}, url={}:\n{}", a.tag_,
                     a.ep_.url_,
                     fmt::streamed(std::get<n::rt::vdv_aus::statistics>(s)));
            } catch (std::exception const& e) {
              a.metrics_.updates_error_.Increment();
              n::log(n::log_lvl::error, "motis.rt",
                     "VDV AUS update failed: tag={}, url={}, error={}", a.tag_,
                     a.ep_.url_, e.what());
            }
          });
    }
  }

  auto elevators = std::unique_ptr<motis::elevators>{};
  if (c.has_elevators() && c.get_elevators()->url_) {
    try {
      elevators = co_await update_elevators(c, d, *rtt);
    } catch (std::exception const& e) {
      n::log(n::log_lvl::error, "motis.rt",
             "elevator update failed, keeping previous elevators: {}",
             e.what());
      elevators = std::move(d.rt_->e_);
    }
  } else {
    elevators = std::move(d.rt_->e_);
  }
  d.metrics_->gpu_rt_timetable_.Set(finalize_rtt(*d.tt_, *rtt) ? 1.0 : 0.0);

  // Update real-time timetable shared pointer.
  auto railviz_rt = std::make_unique<railviz_rt_index>(*d.tt_, *rtt);
  auto const now = c.timetable_->canned_rt_
                       ? std::optional<date::sys_seconds>{}
                       : std::optional{date::floor<std::chrono::seconds>(
                             std::chrono::system_clock::now())};
  auto vehicle_positions =
      positions.snapshot(*d.tt_, *rtt, *d.tags_, now, d.w_.get(), d.l_.get());
  auto new_rt =
      std::make_shared<rt>(std::move(rtt), std::move(elevators),
                           std::move(railviz_rt), std::move(vehicle_positions));
  std::atomic_store(&d.rt_, std::move(new_rt));

  d.metrics_->last_update_rt_.SetToCurrentTime();
}

void apply_canned_rt_update(config const& c,
                            data& d,
                            date::sys_days const day) {
  auto const endpoints = make_endpoints(c, d);
  auto rtt = std::make_unique<n::rt_timetable>(
      n::rt::create_rt_timetable(*d.tt_, day));
  auto positions = vehicle_position_updates{};
  apply_canned(d, endpoints, *rtt, positions);
  d.metrics_->gpu_rt_timetable_.Set(finalize_rtt(*d.tt_, *rtt) ? 1.0 : 0.0);

  auto railviz_rt = std::make_unique<railviz_rt_index>(*d.tt_, *rtt);
  auto vehicle_positions = positions.snapshot(
      *d.tt_, *rtt, *d.tags_, std::nullopt, d.w_.get(), d.l_.get());
  auto new_rt =
      std::make_shared<rt>(std::move(rtt), std::move(d.rt_->e_),
                           std::move(railviz_rt), std::move(vehicle_positions));
  std::atomic_store(&d.rt_, std::move(new_rt));
}

void run_rt_update(boost::asio::io_context& ioc, config const& c, data& d) {
  boost::asio::co_spawn(
      ioc,
      [&c, &d]() -> awaitable<void> {
        auto const dump_rt = fs::is_directory("dump_rt");
        if (dump_rt) {
          fmt::println("WARNING: DUMPING TO dump_rt\n");
        }

        auto executor = co_await asio::this_coro::executor;

        auto endpoints = make_endpoints(c, d);
        auto positions = vehicle_position_updates{};
        for (auto const& ep : endpoints) {
          if (auto const* g = std::get_if<gtfs_rt_endpoint>(&ep);
              g != nullptr && g->native_) {
            g->native_->set_fetch_metrics(g->metrics_);
            asio::co_spawn(
                executor,
                run_native(g->native_, feed_log_name(g->tag_, g->ep_.url_)),
                asio::detached);
          }
        }

        // Cycles never start early, so a cycle is at least one interval after
        // the previous one. Taking that as its time keeps clock jitter from
        // making a feed miss the cycle in which it is due.
        auto const interval =
            std::chrono::seconds{c.timetable_->update_interval_};
        auto cycle = std::optional<std::chrono::steady_clock::time_point>{};
        co_await repeat(interval, "rt update", [&] {
          auto const now = std::chrono::steady_clock::now();
          cycle = cycle.has_value() ? std::max(*cycle + interval, now) : now;
          return update_rt(c, d, dump_rt, endpoints, positions, *cycle);
        });
      },
      boost::asio::detached);
}

}  // namespace motis
