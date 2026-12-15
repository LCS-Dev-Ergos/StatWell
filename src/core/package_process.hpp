//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/package_process.hpp
 * @brief Declares the provider command runner and its process outcomes.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stop_token>
#include <string>

namespace statwell::detail {
enum class ProcessStatus : std::uint8_t {
  exited,
  signaled,
  invalid_input,
  timed_out,
  cancelled,
  output_limit,
  spawn_failed,
  system_failure,
};

struct ProcessResult {
  ProcessStatus status;
  std::string output; ///< Owned stdout prefix, at most max_output bytes.
  int exit_code{-1};  ///< Valid only for exited, including nonzero command exits.
  int native_code{};  ///< Terminating signal or native error number when available.
};

/// Run a trusted absolute executable directly with borrowed arguments excluding argv[0].
/// Embedded NULs are rejected. An optional borrowed NAME=value assignment replaces
/// that variable only in the child. The child otherwise inherits environment and cwd,
/// reads from /dev/null and discards stderr. Output beyond the byte limit stops collection.
/// Completion requires both child exit and stdout EOF, including inherited writers.
/// The child starts with default signal dispositions and an empty signal mask.
/// A stop request or steady-clock deadline ends collection and initiates cleanup.
/// Launch and reaping can extend past the deadline. The caller must allow this function
/// to reap its child. Cleanup signals the process group, including on normal leader exit.
/// Descendants that leave the group are outside this contract.
[[nodiscard]] ProcessResult
run_package_process(const std::string& executable, std::span<const std::string> arguments,
                    std::size_t max_output, std::chrono::steady_clock::time_point deadline,
                    const std::stop_token& stop = {}, const std::string& assignment = {});
} // namespace statwell::detail
