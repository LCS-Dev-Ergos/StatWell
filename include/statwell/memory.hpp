//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/memory.hpp
 * @brief Defines physical memory and pressure readings and their native conversions.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/result.hpp"

#include <cstdint>
#include <string_view>

namespace statwell {
/// Operating-system memory pressure, with unknown for a missing or unusable pressure reading.
enum class Pressure : std::uint8_t {
  unknown, ///< Pressure information is missing or unusable.
  normal,  ///< No elevated pressure detected.
  warning, ///< Elevated pressure.
  critical ///< Severe pressure.
};

/// Physical memory capacity and its used and available partitions, in bytes.
/// Used and available memory sum to total capacity.
struct MemorySample {
  std::uint64_t total_bytes;     ///< Physical memory capacity.
  std::uint64_t used_bytes;      ///< Memory in use according to the platform accounting rules.
  std::uint64_t available_bytes; ///< Total capacity minus used memory.
  Pressure pressure;             ///< Independent pressure estimate, possibly unknown.
};

/// Reads physical memory and pressure. macOS adds wired pages and pages occupied by the compressor
/// to internal pages after subtracting purgeable pages. Linux uses MemAvailable to derive use.
/// @return Byte counts even if pressure is unknown. A failed capacity read reports
/// system_failure and inconsistent counts report invalid_input.
[[nodiscard]] Result<MemorySample> sample_memory() noexcept;
/// Names a memory pressure level.
/// @param pressure Native pressure translated to its portable category.
/// @return A view of a static name, or `unknown` for unrecognized values.
[[nodiscard]] std::string_view pressure_name(Pressure pressure) noexcept;

namespace detail {
/// Physical capacity and page size in bytes, followed by native page counts.
struct MemoryPages {
  std::uint64_t total_bytes;
  std::uint64_t page_size;
  std::uint64_t internal;
  std::uint64_t purgeable;
  std::uint64_t wired;
  std::uint64_t compressor;
};

/// Builds byte counts from native page counts. Rejects zero capacity or page size,
/// excessive purgeable pages, and used counts that would exceed physical capacity.
[[nodiscard]] Result<MemorySample> derive_memory(const MemoryPages& pages,
                                                 Pressure pressure) noexcept;
/// Converts a native macOS pressure code to a portable level.
[[nodiscard]] Pressure darwin_pressure(int level) noexcept;

/// Borrows Linux memory and optional pressure records for the duration of parsing.
struct LinuxMemoryRecords {
  std::string_view meminfo;
  std::string_view psi{};
};

/// Reads MemTotal and MemAvailable in KiB. Invalid or absent pressure data produces unknown.
[[nodiscard]] Result<MemorySample> parse_meminfo(const LinuxMemoryRecords& records) noexcept;
} // namespace detail
} // namespace statwell
