#pragma once

#include <string_view>

#include "motis/rt/luas_match.h"
#include "motis/rt/native_feed.h"

namespace motis {

luas_board parse_luas_board(std::string_view xml,
                            std::string_view expected_stop,
                            date::sys_seconds captured_at);

struct luas_poll_schedule {
  using time_point = native_feed::clock::time_point;

  void requested(time_point);
  void succeeded();
  void failed(time_point received,
              std::chrono::seconds minimum = std::chrono::seconds{1});
  void refused(time_point received,
               unsigned status,
               std::optional<std::chrono::seconds> retry_after);

  time_point next_{};

private:
  unsigned failures_{};
};

std::shared_ptr<native_feed> make_luas_feed(
    nigiri::timetable const&,
    nigiri::source_idx_t,
    config::timetable::dataset::rt const&);

}  // namespace motis
