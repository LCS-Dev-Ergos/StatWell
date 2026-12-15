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
enum class Pressure : std::uint8_t { unknown, normal, warning, critical };

/// Physical memory capacity and its used and available partitions, in bytes.
/// Used and available memory sum to total capacity.
struct MemorySample {
  std::uint64_t total_bytes;
  std::uint64_t used_bytes;
  std::uint64_t available_bytes;
  Pressure pressure;
};

/// Reads physical memory and pressure. macOS adds wired and compressed pages to internal
/// pages after subtracting purgeable pages. Linux uses MemAvailable to derive use.
/// An unavailable pressure reading leaves capacity usable. A failed capacity read reports
/// system_failure and inconsistent counts report invalid_input.
[[nodiscard]] Result<MemorySample> sample_memory() noexcept;
/// Returns a static string view naming the pressure level. Unrecognized values map to unknown.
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
