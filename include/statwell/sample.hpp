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
enum class Metric : std::uint8_t {
  cpu,     ///< Processor utilization.
  memory,  ///< Physical memory usage and pressure.
  load,    ///< System load averages.
  disk,    ///< Filesystem capacity.
  battery, ///< Internal battery charge and power state.
  network, ///< Interface throughput.
  count    ///< Array size sentinel, excluded from sampling.
};

/// Converts a metric to its selection index.
/// @param metric Metric enumerator or the count sentinel.
/// @return Zero-based index. Metric::count yields the array size, not a valid subscript.
[[nodiscard]] constexpr std::size_t metric_index(Metric metric) noexcept {
  return static_cast<std::size_t>(metric);
}

/// Number of selectable system metrics.
inline constexpr std::size_t metric_count = metric_index(Metric::count);
/// Shortest accepted wait between rate readings, inclusive.
inline constexpr std::chrono::milliseconds min_sample_interval{50};
/// Longest accepted wait between rate readings, inclusive.
inline constexpr std::chrono::milliseconds max_sample_interval{5'000};
/// Shared wait used when the caller provides no interval.
inline constexpr std::chrono::milliseconds default_sample_interval{200};

/// Names a system metric.
/// @param metric Metric to look up.
/// @return Static name or an empty view for the sentinel or an invalid index.
[[nodiscard]] std::string_view metric_name(Metric metric) noexcept;
/// Recognizes exact, case-sensitive system metric names.
/// @param name Borrowed candidate name.
/// @return Matching metric or std::nullopt for an unknown name.
[[nodiscard]] std::optional<Metric> parse_metric(std::string_view name) noexcept;
/// Selects the default filesystem probe path.
/// @return An owning path from HOME, with / as the fallback when HOME is absent or empty.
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
  Metric metric;             ///< Selected metric identifying the expected value type.
  Result<MetricValue> value; ///< Reading or probe failure for this metric.
  SampleAttempt attempt{};   ///< Timing of the last attempt, including a failed one.
};

/// Owns the selected readings and the Unix wall time in milliseconds at batch completion.
struct SampleBatch {
  std::int64_t captured_at_unix_ms;    ///< Unix time in milliseconds after all attempts.
  std::vector<MetricReading> readings; ///< Selected metrics in canonical order, including failures.
};

/// Collects one reading per selected metric in Metric order.
/// Successful first CPU or network reads share one wait before their second reads.
/// An out-of-range interval or missing network interface reports invalid_input for the affected
/// metrics. Each other selected probe supplies its own result, even when another probe fails.
/// @param options Borrowed selection and probe settings, used synchronously.
/// @return An owned batch of selected readings, empty when nothing is selected.
/// @note This call can block for the shared interval and the time spent in native probes.
[[nodiscard]] SampleBatch sample(const SampleOptions& options = {});
} // namespace statwell
