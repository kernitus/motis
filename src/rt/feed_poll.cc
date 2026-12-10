#include "motis/rt/feed_poll.h"

#include <charconv>
#include <cstdint>
#include <sstream>
#include <system_error>

namespace motis {

std::optional<std::chrono::seconds> parse_retry_after(
    std::string_view const value, date::sys_seconds const now) {
  auto const end = value.data() + value.size();
  auto delta = std::uint32_t{};
  auto const [ptr, ec] = std::from_chars(value.data(), end, delta);
  if (ptr == end && ec == std::errc{}) {
    return std::chrono::seconds{delta};
  }
  if (ptr == end && ec == std::errc::result_out_of_range) {
    return std::chrono::seconds::max();
  }

  auto date = date::sys_seconds{};
  auto in = std::istringstream{std::string{value}};
  in >> date::parse("%a, %d %b %Y %T GMT", date);
  if (in.fail()) {
    return std::nullopt;
  }
  return std::max(std::chrono::seconds{0}, date - now);
}

}  // namespace motis
