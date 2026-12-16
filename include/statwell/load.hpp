//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/load.hpp
 * @brief Defines native load averages and the system load probe.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/result.hpp"

namespace statwell {
/// Native system load averages over one, five and fifteen minutes.
struct LoadSample {
  double one_minute;      ///< One-minute load average.
  double five_minutes;    ///< Five-minute load average.
  double fifteen_minutes; ///< Fifteen-minute load average.
};

/// Reads all three load averages as finite, nonnegative values.
/// @return The three native averages, or system_failure when the native call cannot supply all
/// three and invalid_input for an invalid native value. A system failure carries errno when
/// available.
[[nodiscard]] Result<LoadSample> sample_load() noexcept;
} // namespace statwell
