#pragma once

#include "statwell/packages.hpp"

#include <iosfwd>
#include <optional>

namespace statwell {
struct SampleBatch;

namespace cli {
// An absent reading means the provider was not selected.
using HomebrewReading = std::optional<Result<HomebrewSample>>;
void write_json(std::ostream &out, const SampleBatch &batch, const HomebrewReading &homebrew);
void write_kv(std::ostream &out, const SampleBatch &batch, const HomebrewReading &homebrew);
} // namespace cli
} // namespace statwell
