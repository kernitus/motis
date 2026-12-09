#pragma once

#include "nigiri/types.h"
#include "motis-api/motis-api.h"
#include "motis/fwd.h"

namespace motis {

template <typename>
struct point_rtree;

namespace ep {

struct agencies {
  api::agencies_response operator()(boost::urls::url_view const&) const;

  nigiri::timetable const& tt_;
  tag_lookup const& tags_;
  point_rtree<nigiri::location_idx_t> const& loc_rtree_;
};

}  // namespace ep
}  // namespace motis
