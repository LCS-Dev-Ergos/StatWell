//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/snapshot_decode.hpp
 * @brief Defines the typed snapshot reader and its input limits.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "package_provider.hpp"
#include "statwell/sample.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace statwell {
inline constexpr std::size_t snapshot_max_bytes = std::size_t{128} * 1'024;

using SnapshotValue = std::variant<MetricValue, PackageCounts>;

struct DecodedSnapshotMetric {
  SampleAttempt attempt;
  std::int64_t value_at_unix_ms;
  std::int64_t max_age_ms;
  bool refreshing;
  std::optional<ProbeError> error;
  std::optional<SnapshotValue> value;
};

struct DecodedSnapshot {
  std::string instance_id;
  std::uint64_t sequence;
  std::int64_t captured_at_unix_ms;
  std::map<std::string, DecodedSnapshotMetric, std::less<>> metrics;
};

// Borrows the document during parsing and returns an owning copy of the known metrics.
// Rejects malformed or incompatible records with invalid_input. All six system metrics are
// required. Package counts are optional. Unknown fields and metrics are skipped after JSON
// parsing, so their contents must also parse within the numeric and nesting limits.
// The input limit is inclusive and nesting is limited to 32 containers.
[[nodiscard]] Result<DecodedSnapshot> decode_snapshot(std::string_view document);
} // namespace statwell
