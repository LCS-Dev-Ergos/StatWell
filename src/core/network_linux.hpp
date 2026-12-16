//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/network_linux.hpp
 * @brief Identifies active Linux interfaces independently of their link addresses.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <ifaddrs.h>
#include <net/if.h>
#include <string_view>

namespace statwell::detail {
/// Check the flags of a named interface in a borrowed getifaddrs list.
/// A tunnel can have counters in /proc/net/dev even when ifa_addr is null.
[[nodiscard]] inline bool interface_is_up(const ifaddrs* entries, std::string_view name) noexcept {
  for (auto* entry = entries; entry != nullptr; entry = entry->ifa_next) {
    if (entry->ifa_name != nullptr && name == entry->ifa_name) {
      return (entry->ifa_flags & IFF_UP) != 0;
    }
  }
  return false;
}
} // namespace statwell::detail
