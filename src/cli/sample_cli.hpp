//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/sample_cli.hpp
 * @brief Declares sample command handling and one-shot snapshot construction.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "protocol/cadence.hpp"
#include "protocol/package_provider.hpp"

#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace statwell::cli {
struct DurationRange {
  std::chrono::milliseconds minimum;
  std::chrono::milliseconds maximum;
};

/// Parse an integer millisecond duration within inclusive bounds.
[[nodiscard]] std::optional<std::chrono::milliseconds> parse_duration(std::string_view value,
                                                                      DurationRange range) noexcept;

/// Sample selected system metrics and enabled providers once. Call on the main thread.
/// Restores foreground signal handlers after cleaning up package workers.
[[nodiscard]] std::string direct_snapshot(const SampleOptions& options, const Cadences& cadences,
                                          const PackageDaemonOptions& packages);

/// Print the shared command synopsis and option descriptions.
void write_usage(std::ostream& out);
/// Flush stdout after writing the named content. Return 0, or 1 after reporting a failure.
[[nodiscard]] int finish_output(std::string_view content);
/// Execute a sample request using borrowed process arguments and return its exit status.
int run_sample_cli(int argc, char** argv);
} // namespace statwell::cli
