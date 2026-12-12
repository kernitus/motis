#pragma once

#include "boost/url/url_view.hpp"

#include "motis-api/motis-api.h"
#include "motis/adr_extend_tt.h"
#include "motis/fwd.h"
#include "motis/match_platforms.h"

namespace motis::ep {

struct route_timetable {
  api::RouteTimetable operator()(boost::urls::url_view const&) const;

  nigiri::timetable const& tt_;
  tag_lookup const& tags_;
  osr::ways const* w_;
  osr::platforms const* pl_;
  platform_matches_t const* matches_;
  adr_ext const* ae_;
  tz_map_t const* tz_;
};

}  // namespace motis::ep
