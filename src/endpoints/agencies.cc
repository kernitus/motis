#include "motis/endpoints/agencies.h"

#include <algorithm>
#include <tuple>

#include "nigiri/timetable.h"

#include "motis/tag_lookup.h"

namespace motis::ep {

api::agencies_response agencies::operator()(
    boost::urls::url_view const& url) const {
  auto const q = api::agencies_params{url.params()};
  auto result = api::agencies_response{};
  result.reserve(tt_.provider_id_to_idx_.size());
  for (auto const provider : tt_.provider_id_to_idx_) {
    auto const& p = tt_.providers_[provider];
    auto id = tags_.agency_id(tt_, p);
    if (id.has_value() && (result.empty() || result.back().id_ != *id)) {
      auto const name = tt_.translate(q.language_, p.name_);
      result.emplace_back(api::Agency{
          .id_ = std::move(*id),
          .name_ = std::string{name.empty() ? tt_.strings_.get(p.id_) : name}});
    }
  }
  std::ranges::sort(result, [](api::Agency const& a, api::Agency const& b) {
    return std::tie(a.name_, a.id_) < std::tie(b.name_, b.id_);
  });
  return result;
}

}  // namespace motis::ep
