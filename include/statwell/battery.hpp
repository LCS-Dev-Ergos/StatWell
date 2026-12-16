//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/battery.hpp
 * @brief Defines the battery reading, native probe and capacity conversion.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/result.hpp"

#include <cstdint>

namespace statwell {
/// Charge and power state of one internal battery.
struct BatterySample {
  std::uint8_t percent; ///< Remaining charge, from 0 through 100.
  bool charging;        ///< The battery reports active charging.
  bool external_power;  ///< The system reports an online external power source.
};

/// Reads a present internal battery from the operating system.
/// @return Charge and power state, or unsupported when none is available, invalid_input for
/// malformed capacity or status, and system_failure when a required system operation fails.
[[nodiscard]] Result<BatterySample> sample_battery() noexcept;

namespace detail {
/// Converts capacity in matching units to the nearest whole percentage.
/// Returns invalid_input unless maximum is positive and current lies between zero and maximum.
[[nodiscard]] Result<BatterySample> derive_battery(std::int32_t current, std::int32_t maximum,
                                                   bool charging, bool external_power) noexcept;

#if defined(__linux__)
/// Reads the Linux power-supply directory supplied by the caller.
/// The path points to a NUL-terminated string borrowed for this call.
[[nodiscard]] Result<BatterySample> sample_linux_battery(const char* power_supply_path) noexcept;
#endif
} // namespace detail
} // namespace statwell
