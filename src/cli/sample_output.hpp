//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/sample_output.hpp
 * @brief Declares one-shot output writers and optional package readings.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/packages.hpp"

#include <iosfwd>
#include <optional>

namespace statwell {
struct SampleBatch;

namespace cli {
/// An absent reading means the provider was not selected.
struct PackageReadings {
  std::optional<Result<HomebrewSample>> homebrew;
  std::optional<Result<PacmanSample>> pacman;
};

/// Write one newline-terminated JSON batch, appending selected providers after system metrics.
/// The caller owns the stream and checks it after flushing. Fixed precision and boolalpha persist.
void write_json(std::ostream& out, const SampleBatch& batch, const PackageReadings& packages);
/// Write schema and capture time first, then one qualified field per line.
/// Uses the same borrowed inputs, stream formatting and error handling as write_json().
void write_kv(std::ostream& out, const SampleBatch& batch, const PackageReadings& packages);
} // namespace cli
} // namespace statwell
