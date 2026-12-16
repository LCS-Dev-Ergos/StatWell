//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/cpu.hpp
 * @brief Defines CPU counters, rate sampling and aggregate tick parsing.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/result.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace statwell {
/// Cumulative native CPU ticks summed across processors. Nice time has its own counter.
struct CpuTicks {
  std::uint64_t user;   ///< User ticks excluding nice time.
  std::uint64_t system; ///< Kernel ticks, including interrupt time on Linux.
  std::uint64_t idle;   ///< Idle ticks, including I/O wait and steal time on Linux.
  std::uint64_t nice;   ///< Ticks attributed to processes running at adjusted priority.
};

/// CPU-time percentages over the interval between two counter readings.
struct CpuSample {
  double user_percent;   ///< User time, including nice time.
  double system_percent; ///< System time.
  double total_percent;  ///< Combined user and system time, from 0 through 100.
};

/// Reads cumulative CPU ticks.
/// @return Aggregate counters, or system_failure for a failed native read and
/// invalid_input when the delivered counters are incomplete or malformed.
[[nodiscard]] Result<CpuTicks> read_cpu_ticks() noexcept;
/// Computes percentages using elapsed ticks, including idle ticks in the denominator.
/// @param before Earlier aggregate reading.
/// @param after Later reading from the same host.
/// @return Utilization percentages, or unavailable if a counter decreased or no ticks elapsed.
[[nodiscard]] Result<CpuSample> derive_cpu(const CpuTicks& before, const CpuTicks& after) noexcept;

/// Maintains a baseline for a sequence of CPU readings. Serialize calls on each instance.
class CpuProbe {
public:
  /// Reads the host counters and applies the baseline rules of observe().
  /// @return Utilization since the previous valid read, unavailable for a new baseline,
  /// or the native read error.
  [[nodiscard]] Result<CpuSample> sample() noexcept;

  /// Copies successful counter readings into the baseline, including the first reading and
  /// readings with rollback or zero elapsed ticks. Those intervals report unavailable.
  /// A supplied error is returned unchanged and preserves the previous baseline.
  /// @param current Borrowed counter reading or failed read.
  /// @return The interval percentages, unavailable for a reset, or the supplied error.
  [[nodiscard]] Result<CpuSample> observe(const Result<CpuTicks>& current) noexcept;

private:
  std::optional<CpuTicks> previous_;
};

namespace detail {
/// Parses the aggregate cpu row from Linux /proc/stat. The row is borrowed during parsing.
[[nodiscard]] Result<CpuTicks> parse_proc_stat(std::string_view text) noexcept;
} // namespace detail
} // namespace statwell
