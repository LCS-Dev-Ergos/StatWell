//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/packages.hpp
 * @brief Defines update counts and synchronous Homebrew and Pacman probes.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/result.hpp"

#include <chrono>
#include <cstdint>
#include <stop_token>
#include <string>

namespace statwell {
/// Default absolute path to the Homebrew executable.
inline constexpr char default_homebrew_bin[] = "/opt/homebrew/bin/brew";
/// Default absolute path to the Pacman update checker.
inline constexpr char default_checkupdates_bin[] = "/usr/bin/checkupdates";
/// Default collection deadline for each provider invocation.
inline constexpr std::chrono::milliseconds default_package_timeout{10'000};
/// Shortest accepted collection timeout, inclusive.
inline constexpr std::chrono::milliseconds min_package_timeout{100};
/// Longest accepted collection timeout, inclusive.
inline constexpr std::chrono::milliseconds max_package_timeout{60'000};

/// Available updates reported by Homebrew. Total equals formulae plus casks.
struct HomebrewSample {
  std::uint32_t total;    ///< Number of outdated formulae and casks combined.
  std::uint32_t formulae; ///< Outdated formula entries.
  std::uint32_t casks;    ///< Outdated cask entries.
};

/// Runs brew outdated --json=v2 synchronously using a trusted absolute path.
/// Sets HOMEBREW_NO_AUTO_UPDATE=1 in the child to query available metadata.
/// The 100 to 60,000 ms timeout bounds output collection, not cleanup or parsing.
/// Both formulae and casks must occur once as arrays of objects. Empty arrays are valid.
/// Invalid arguments or malformed output return invalid_input. Spawn errors, a command failure,
/// timeout, cancellation and excessive output return system_failure with a native error, signal or
/// exit code. Timeout, cancellation and stdout beyond 4 MiB use ETIMEDOUT, ECANCELED and EOVERFLOW.
/// @param executable Borrowed absolute path to the trusted brew executable.
/// @param timeout Collection deadline from min_package_timeout through max_package_timeout.
/// @param stop Borrowed token for requesting cancellation during collection.
/// @return Owned update counts or the argument, execution or parsing error.
[[nodiscard]] Result<HomebrewSample>
sample_homebrew(const std::string& executable = default_homebrew_bin,
                std::chrono::milliseconds timeout = default_package_timeout,
                const std::stop_token& stop = {});

/// Number of update rows reported by checkupdates.
struct PacmanSample {
  std::uint32_t total; ///< Number of pending package upgrades.
};

/// Runs checkupdates --nocolor synchronously without requesting elevated privileges.
/// Exit 0 requires one "name current -> available" record per line. Fields use
/// visible ASCII with spaces or tabs between fields and optional surrounding padding.
/// Accepts LF, CRLF or an unterminated final row. The 4096-byte limit excludes only LF.
/// Empty stdout with exit 0 or 2 means zero updates.
/// Invalid arguments or malformed rows return invalid_input. Other nonzero exits,
/// including exit 2 with output, return system_failure with the process exit code.
/// Uses the same 100 to 60,000 ms collection timeout, 4 MiB limit, cancellation
/// and native process error reporting as sample_homebrew.
/// @param executable Borrowed absolute path to the trusted checkupdates executable.
/// @param timeout Collection deadline from min_package_timeout through max_package_timeout.
/// @param stop Borrowed token for requesting cancellation during collection.
/// @return Owned update count or the argument, execution or parsing error.
[[nodiscard]] Result<PacmanSample>
sample_pacman(const std::string& executable = default_checkupdates_bin,
              std::chrono::milliseconds timeout = default_package_timeout,
              const std::stop_token& stop = {});
} // namespace statwell
