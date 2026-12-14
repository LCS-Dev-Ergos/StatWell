#pragma once

#include "statwell/sample.hpp"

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
} // namespace statwell
