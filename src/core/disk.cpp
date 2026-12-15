//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/disk.cpp
 * @brief Reads filesystem capacity through statvfs and converts blocks to bytes.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/disk.hpp"

#include <cerrno>
#include <expected>
#include <limits>
#include <sys/statvfs.h>

namespace statwell {
Result<DiskSample> derive_disk(std::uint64_t blocks, std::uint64_t available_blocks,
                               std::uint64_t fragment_size) noexcept {
  constexpr auto max_bytes = std::numeric_limits<std::uint64_t>::max();
  if (fragment_size == 0 || blocks == 0 || available_blocks > blocks ||
      blocks > max_bytes / fragment_size) {
    return std::unexpected(ProbeError{ErrorCode::invalid_input});
  }

  return DiskSample{blocks * fragment_size, available_blocks * fragment_size};
}

Result<DiskSample> sample_disk(const std::string& path) noexcept {
  if (path.empty() || path.find('\0') != std::string::npos) {
    return std::unexpected(ProbeError{ErrorCode::invalid_input});
  }

  struct statvfs filesystem{};
  if (::statvfs(path.c_str(), &filesystem) != 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }

  return derive_disk(filesystem.f_blocks, filesystem.f_bavail, filesystem.f_frsize);
}
} // namespace statwell
