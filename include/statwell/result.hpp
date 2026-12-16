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

/// Native system probes, package update counts and batch sampling.
namespace statwell {
/// Stable failure categories shared by native and derived readings.
enum class ErrorCode : std::uint8_t {
  unavailable,   ///< No usable reading for this observation or interval.
  unsupported,   ///< Hardware or operating system support is absent.
  invalid_input, ///< An argument or input record failed validation.
  system_failure ///< A system operation or provider command failed.
};

/// A stable category with an optional native diagnostic code.
struct ProbeError {
  ErrorCode code;    ///< Portable category for branching independently of native codes.
  int native_code{}; ///< Platform error or command status supplied by the probe. Zero means absent.
};

/// Holds a reading of type T or the error for that reading.
template <class T> using Result = std::expected<T, ProbeError>;

/// Names a probe failure for serialization.
/// @param code A declared ErrorCode enumerator. Other values violate the precondition.
/// @return A view of a string literal with static storage duration.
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
