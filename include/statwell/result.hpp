//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/result.hpp
 * @brief Defines probe results, failure categories and diagnostic codes.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

namespace statwell {
/// Stable failure categories shared by native and derived readings.
/// unavailable covers missing counters, a missing baseline or an unusable interval.
/// unsupported identifies a facility or hardware source absent from this system.
/// invalid_input identifies invalid arguments or malformed native data.
/// system_failure reports a failed operating-system operation or subprocess.
enum class ErrorCode : std::uint8_t { unavailable, unsupported, invalid_input, system_failure };

/// A stable category with an optional native diagnostic code.
struct ProbeError {
  ErrorCode code;
  int native_code{}; ///< Platform error or command status supplied by the probe. Zero means absent.
};

/// Holds a reading of type T or the error for that reading.
template <class T> using Result = std::expected<T, ProbeError>;

/// Returns the stable string literal for a declared ErrorCode value.
[[nodiscard]] constexpr std::string_view error_name(ErrorCode code) noexcept {
  switch (code) {
  case ErrorCode::unavailable:
    return "unavailable";
  case ErrorCode::unsupported:
    return "unsupported";
  case ErrorCode::invalid_input:
    return "invalid_input";
  case ErrorCode::system_failure:
    return "system_failure";
  }
  std::unreachable();
}
} // namespace statwell
