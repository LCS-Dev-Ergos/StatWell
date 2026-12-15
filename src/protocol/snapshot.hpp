//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/snapshot.hpp
 * @brief Defines snapshot state, attempt metadata and serialization operations.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "cadence.hpp"
#include "package_provider.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace statwell {
template <class Value> struct SnapshotReading {
  SampleAttempt attempt{};
  std::int64_t value_at_unix_ms{};
  std::int64_t max_age_ms{};
  bool refreshing{};
  std::optional<ProbeError> error;
  std::optional<Value> value;

  /// Record the latest attempt, preserving the last good value and its time on failure.
  void record_attempt(SampleAttempt latest, const Result<Value>& result) {
    attempt = latest;
    refreshing = false;
    if (result) {
      value = *result;
      value_at_unix_ms = latest.sampled_at_unix_ms;
      error.reset();
    } else {
      error = result.error();
    }
  }
};

using SnapshotMetric = SnapshotReading<MetricValue>;
using PackageSnapshotMetric = SnapshotReading<PackageCounts>;

struct Snapshot {
  std::string instance_id;
  std::uint64_t sequence{};
  std::int64_t captured_at_unix_ms{};
  std::array<SnapshotMetric, metric_count> metrics{};
  std::array<std::optional<PackageSnapshotMetric>, package_providers.size()> package_metrics{};
};

/// Copy the batch into a new instance and derive freshness from the supplied periods.
[[nodiscard]] Snapshot make_oneshot_snapshot(const SampleBatch& batch,
                                             const Cadences& cadences = default_cadences);
/// Generate a fresh identifier for this publisher or one-shot invocation.
[[nodiscard]] std::string snapshot_instance_id();
/// Serialize the system metrics and attached provider records as version-1 JSON.
[[nodiscard]] std::string render_snapshot(const Snapshot& snapshot);
} // namespace statwell
