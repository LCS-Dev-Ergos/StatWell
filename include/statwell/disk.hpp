//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/disk.hpp
 * @brief Defines filesystem capacity readings, block conversion and path probing.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <cstdint>
#include <string>

#include "statwell/result.hpp"

namespace statwell {
/// Total filesystem capacity and space available to an unprivileged user, in bytes.
struct DiskSample {
  std::uint64_t total_bytes;     ///< Total capacity including reserved space.
  std::uint64_t available_bytes; ///< Free space available to an unprivileged user.
};

/// Converts total and available block counts using the fragment size in bytes.
/// @param blocks Total number of filesystem blocks.
/// @param available_blocks Blocks available to an unprivileged user.
/// @param fragment_size Bytes per block for both counts.
/// @return Byte counts, or invalid_input for zero capacity or fragment size, an excessive available
/// count, or a byte count outside the range of uint64_t.
[[nodiscard]] Result<DiskSample> derive_disk(std::uint64_t blocks, std::uint64_t available_blocks,
                                             std::uint64_t fragment_size) noexcept;

/// Samples the filesystem containing a file or directory.
/// @param path Borrowed pathname passed to statvfs for this call.
/// @return Capacity and available space, or invalid_input for an empty path, a path containing NUL
/// or invalid capacity data. Returns system_failure with the native code when the filesystem lookup
/// fails.
[[nodiscard]] Result<DiskSample> sample_disk(const std::string& path) noexcept;
} // namespace statwell
