//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/daemon/resume_clock.cpp
 * @brief Simulates one hour of sleep only in the resume test executable.
 */
//===------------------------------------------------------------------------------------------===//

#include "protocol/resume.hpp"

#include <cstdlib>
#include <unistd.h>

namespace statwell::detail {
std::optional<std::chrono::nanoseconds> sleep_offset() noexcept {
  const char* marker = std::getenv("STATWELL_TEST_WAKE");
  return std::chrono::hours{marker && ::access(marker, F_OK) == 0 ? 1 : 0};
}
} // namespace statwell::detail
