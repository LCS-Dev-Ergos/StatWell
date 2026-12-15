//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/package_provider.hpp
 * @brief Defines provider names, update counts and background check options.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/packages.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace statwell {
enum class PackageProvider : std::uint8_t { homebrew, pacman };

/// Return the array slot for a known provider.
[[nodiscard]] constexpr std::size_t provider_index(PackageProvider provider) noexcept {
  return static_cast<std::size_t>(provider);
}

inline constexpr std::array package_providers{PackageProvider::homebrew, PackageProvider::pacman};

/// Return the stable CLI and snapshot name for a known provider.
[[nodiscard]] constexpr std::string_view provider_name(PackageProvider provider) noexcept {
  return provider == PackageProvider::homebrew ? "homebrew" : "pacman";
}

/// Match an exact provider name without retaining the input.
[[nodiscard]] constexpr std::optional<PackageProvider>
parse_package_provider(std::string_view name) noexcept {
  for (const auto provider : package_providers) {
    if (provider_name(provider) == name) {
      return provider;
    }
  }
  return std::nullopt;
}

/// Owned update totals. Only Homebrew supplies the formula and cask breakdown.
struct PackageCounts {
  struct Breakdown {
    std::uint32_t formulae;
    std::uint32_t casks;
  };

  std::uint32_t total;
  std::optional<Breakdown> breakdown;
};
using PackageCadences = std::array<std::chrono::milliseconds, package_providers.size()>;
inline constexpr PackageCadences default_package_cadences{std::chrono::minutes{15},
                                                          std::chrono::hours{1}};

/// Disabled by default. Each enabled provider owns its executable path and period.
struct PackageDaemonOptions {
  std::array<bool, package_providers.size()> enabled{};
  PackageCadences cadences{default_package_cadences};
  std::string homebrew_bin{default_homebrew_bin};
  std::string pacman_bin{default_checkupdates_bin};
  std::chrono::milliseconds timeout{default_package_timeout};
};

} // namespace statwell
