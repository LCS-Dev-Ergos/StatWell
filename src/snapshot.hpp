#pragma once

#include "cadence.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace statwell {
struct SnapshotMetric {
  SampleAttempt attempt{};
  std::int64_t value_at_unix_ms{};
  std::int64_t max_age_ms{};
  bool refreshing{};
  std::optional<ProbeError> error;
  std::optional<MetricValue> value;

  /// Record the latest attempt, preserving the last good value and its time on failure.
  void record_attempt(SampleAttempt latest, const Result<MetricValue> &result);
};

struct Snapshot {
  std::string instance_id;
  std::uint64_t sequence{};
  std::int64_t captured_at_unix_ms{};
  std::array<SnapshotMetric, metric_count> metrics{};
};

/// Copy the batch into a new instance and derive freshness from the supplied periods.
[[nodiscard]] Snapshot make_oneshot_snapshot(const SampleBatch &batch,
                                             const Cadences &cadences = default_cadences);
[[nodiscard]] std::string snapshot_instance_id();
[[nodiscard]] std::string render_snapshot(const Snapshot &snapshot);
} // namespace statwell
