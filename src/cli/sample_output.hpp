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
// An absent reading means the provider was not selected.
struct PackageReadings {
  std::optional<Result<HomebrewSample>> homebrew;
  std::optional<Result<PacmanSample>> pacman;
};

void write_json(std::ostream& out, const SampleBatch& batch, const PackageReadings& packages);
void write_kv(std::ostream& out, const SampleBatch& batch, const PackageReadings& packages);
} // namespace cli
} // namespace statwell
