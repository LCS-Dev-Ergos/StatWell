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
  double one_minute;
  double five_minutes;
  double fifteen_minutes;
};

/// Reads all three load averages as finite, nonnegative values.
/// Returns system_failure when the native call cannot supply all three and invalid_input
/// for an invalid native value. A system failure carries errno when available.
[[nodiscard]] Result<LoadSample> sample_load() noexcept;
} // namespace statwell
