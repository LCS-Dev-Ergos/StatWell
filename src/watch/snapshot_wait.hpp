//===------------------------------------------------------------------------------------------===//
/**
 * @file src/watch/snapshot_wait.hpp
 * @brief Waits for snapshot replacement on macOS with a bounded polling fallback.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#if defined(__APPLE__)
#include <chrono>

namespace statwell::watch {
/// Limit sustained publication bursts while allowing a pair of closely spaced updates.
class SnapshotWait {
public:
  /// Borrow the validated file for one wait. A notification only prompts a new validated read.
  /// Poll on errors and never deliberately delay a scheduled freshness or registration check.
  void wait(int file, std::chrono::steady_clock::time_point deadline);

private:
  std::chrono::steady_clock::time_point next_{};
};
} // namespace statwell::watch
#endif
