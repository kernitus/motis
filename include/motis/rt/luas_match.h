#pragma once

#include <array>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "date/date.h"

namespace transit_realtime {
class FeedMessage;
}

namespace motis {

struct luas_network;
struct operator_schedule;

struct luas_forecast {
  std::string destination_;
  date::sys_seconds arrival_;
  bool due_{false};
};

struct luas_board {
  date::sys_seconds observed_;
  // GTFS direction 0 is outbound and direction 1 is inbound.
  std::array<std::vector<luas_forecast>, 2> calls_;
};

using luas_boards = std::map<std::string, luas_board, std::less<>>;
inline constexpr auto kLuasBoardAge = std::chrono::seconds{120};

struct luas_matcher {
  luas_matcher(operator_schedule&, luas_network const&);
  ~luas_matcher();

  transit_realtime::FeedMessage convert(luas_boards const&,
                                        date::sys_seconds now);

private:
  struct state;
  std::unique_ptr<state> state_;
};

}  // namespace motis
