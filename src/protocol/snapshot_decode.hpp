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
/// Largest accepted encoded document, in bytes.
inline constexpr std::size_t snapshot_max_bytes = std::size_t{128} * 1'024;

using SnapshotValue = std::variant<MetricValue, PackageCounts>;

/// Latest attempt and optional retained value, which may predate the attempt.
struct DecodedSnapshotMetric {
  SampleAttempt attempt;
  std::int64_t value_at_unix_ms;
  std::int64_t max_age_ms;
  bool refreshing;
  std::optional<ProbeError> error;
  std::optional<SnapshotValue> value;
};

/// Validated version-one records keyed by their protocol names.
struct DecodedSnapshot {
  std::string instance_id;
  std::uint64_t sequence;
  std::int64_t captured_at_unix_ms;
  std::map<std::string, DecodedSnapshotMetric, std::less<>> metrics;
};

/// Validate all six required system metrics and any recognized package counts.
/// Unknown fields and metrics are skipped only after JSON parsing succeeds.
/// @param document Borrowed JSON of at most snapshot_max_bytes and 32 nested containers.
/// @return An owned snapshot or invalid_input for malformed or incompatible records.
[[nodiscard]] Result<DecodedSnapshot> decode_snapshot(std::string_view document);
} // namespace statwell
