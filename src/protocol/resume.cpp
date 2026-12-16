//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/resume.cpp
 * @brief Compares elapsed and awake time on macOS and Linux.
 */
//===------------------------------------------------------------------------------------------===//

#include "resume.hpp"

#include <time.h>

namespace statwell::detail {
namespace {
std::optional<std::chrono::nanoseconds> read_offset() noexcept {
#if defined(__APPLE__)
  constexpr auto elapsed = CLOCK_MONOTONIC_RAW;
  constexpr auto awake = CLOCK_UPTIME_RAW;
#else
  constexpr auto elapsed = CLOCK_BOOTTIME;
  constexpr auto awake = CLOCK_MONOTONIC;
#endif
  timespec before{}, uptime{}, after{};
  if (::clock_gettime(elapsed, &before) != 0 || ::clock_gettime(awake, &uptime) != 0 ||
      ::clock_gettime(elapsed, &after) != 0) {
    return std::nullopt;
  }
  const auto duration = [](const timespec& value) {
    return std::chrono::seconds{value.tv_sec} + std::chrono::nanoseconds{value.tv_nsec};
  };
  // Preemption or a suspend between calls must not introduce a spurious offset.
  if (duration(after) - duration(before) > std::chrono::milliseconds{10}) {
    return std::nullopt;
  }
  return duration(before) - duration(uptime);
}
} // namespace

std::optional<std::chrono::nanoseconds> sleep_offset() noexcept {
  const auto offset = read_offset();
  return offset ? offset : read_offset();
}
} // namespace statwell::detail
