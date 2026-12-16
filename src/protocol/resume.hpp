//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/resume.hpp
 * @brief Detects system sleep independently of wall-clock changes.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <chrono>
#include <optional>

namespace statwell::detail {
/// Estimate accumulated sleep since boot. Discard failed or widely separated clock reads.
[[nodiscard]] std::optional<std::chrono::nanoseconds> sleep_offset() noexcept;

/// Track sleep independently in each long-running event loop.
class ResumeDetector {
public:
  /// Report a sleep increase of at least 100 ms once. Missing observations preserve the baseline.
  [[nodiscard]] bool
  resumed(std::optional<std::chrono::nanoseconds> offset = sleep_offset()) noexcept {
    if (!offset) {
      return false;
    }
    const bool woke = previous_ && *offset - *previous_ >= std::chrono::milliseconds{100};
    previous_ = offset;
    return woke;
  }

private:
  std::optional<std::chrono::nanoseconds> previous_;
};
} // namespace statwell::detail
