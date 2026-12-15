//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/cadence.hpp
 * @brief Defines default sampling intervals, freshness limits and cadence overrides.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/sample.hpp"

#include <charconv>

namespace statwell {
using Cadences = std::array<std::chrono::milliseconds, metric_count>;

/// Delays from probe completion to the next attempt, indexed by Metric.
inline constexpr Cadences default_cadences{std::chrono::seconds{2},  std::chrono::seconds{5},
                                           std::chrono::seconds{5},  std::chrono::seconds{60},
                                           std::chrono::seconds{30}, std::chrono::seconds{2}};

/// A value remains fresh for three sampling periods.
[[nodiscard]] constexpr std::int64_t max_age_ms(std::chrono::milliseconds cadence) noexcept {
  return 3 * cadence.count();
}
/// Apply one NAME=MS override in the inclusive range 100..3600000.
/// Invalid input returns false without changing any period.
[[nodiscard]] inline bool configure_cadence(std::string_view specification, Cadences& cadences) {
  const auto separator = specification.find('=');
  if (separator == std::string_view::npos) {
    return false;
  }
  const auto metric = parse_metric(specification.substr(0, separator));
  specification.remove_prefix(separator + 1);
  int milliseconds = 0;
  const auto* const begin = specification.data();
  const auto* const end = begin + specification.size();
  const auto [parsed, error] = std::from_chars(begin, end, milliseconds);
  if (!metric || error != std::errc{} || parsed != end || milliseconds < 100 ||
      milliseconds > 3'600'000) {
    return false;
  }
  cadences[metric_index(*metric)] = std::chrono::milliseconds{milliseconds};
  return true;
}
} // namespace statwell
