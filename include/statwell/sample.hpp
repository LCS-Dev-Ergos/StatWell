//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/sample.hpp
 * @brief Defines metric selection, attempt timing and one-shot batch sampling.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/battery.hpp"
#include "statwell/cpu.hpp"
#include "statwell/disk.hpp"
#include "statwell/load.hpp"
#include "statwell/memory.hpp"
#include "statwell/network.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace statwell {
/// System metrics in batch output order. count is the size sentinel.
enum class Metric : std::uint8_t { cpu, memory, load, disk, battery, network, count };

/// Converts a metric to its selection index. The count index is the array size.
[[nodiscard]] constexpr std::size_t metric_index(Metric metric) noexcept {
  return static_cast<std::size_t>(metric);
}

inline constexpr std::size_t metric_count = metric_index(Metric::count);
/// Inclusive bounds and default for the shared CPU and network counter interval.
inline constexpr std::chrono::milliseconds min_sample_interval{50};
inline constexpr std::chrono::milliseconds max_sample_interval{5'000};
inline constexpr std::chrono::milliseconds default_sample_interval{200};

/// Returns the stable name of a system metric or an empty view for an invalid index.
[[nodiscard]] std::string_view metric_name(Metric metric) noexcept;
/// Recognizes exact, case-sensitive system metric names.
[[nodiscard]] std::optional<Metric> parse_metric(std::string_view name) noexcept;
/// Returns an owning path from HOME, with / as the fallback when HOME is absent or empty.
[[nodiscard]] std::string default_disk_path();

/// Owned configuration for one batch.
struct SampleOptions {
  /// One flag per Metric index. By default, selects CPU, memory, load, disk and battery.
  std::array<bool, metric_count> selected{true, true, true, true, true, false};
  std::string disk_path{default_disk_path()}; ///< Path on the filesystem to measure.
  std::string interface_name;                 ///< Required when network is selected.
  std::chrono::milliseconds interval{default_sample_interval}; ///< Counter sampling delay.
};

/// A successful reading in the native value type corresponding to its Metric.
using MetricValue =
    std::variant<CpuSample, MemorySample, LoadSample, DiskSample, BatterySample, NetworkSample>;

/// Timing of the latest attempt for this metric within the batch.
struct SampleAttempt {
  std::uint64_t sequence{}; ///< Counts attempts including failed reads; zero before any attempt.
  std::int64_t sampled_at_unix_ms{}; ///< Wall time at completion of the latest attempt.
  std::int64_t duration_us{}; ///< Monotonic duration of that attempt, excluding the interval wait.
};

/// One selected metric and the outcome of sampling it.
struct MetricReading {
  Metric metric;
  Result<MetricValue> value;
  SampleAttempt attempt{};
};

/// Owns the selected readings and the Unix wall time in milliseconds at batch completion.
struct SampleBatch {
  std::int64_t captured_at_unix_ms;
  std::vector<MetricReading> readings;
};

/// Collects one reading per selected metric in Metric order.
/// Successful first CPU or network reads share one wait before their second reads.
/// An out-of-range interval or missing network interface reports invalid_input for the affected
/// metrics. Each other selected probe supplies its own result, even when another probe fails.
[[nodiscard]] SampleBatch sample(const SampleOptions& options = {});
} // namespace statwell
