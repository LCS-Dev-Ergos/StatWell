#pragma once

#include <iosfwd>

namespace statwell {
struct SampleBatch;

namespace cli {
void write_json(std::ostream &out, const SampleBatch &batch);
void write_kv(std::ostream &out, const SampleBatch &batch);
} // namespace cli
} // namespace statwell
