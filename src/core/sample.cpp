//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/sample.cpp
 * @brief Collects selected metrics and shares a counter interval for CPU and network.
 */
//===------------------------------------------------------------------------------------------===//

#include "sample_sources.hpp"

#include <cstdlib>
#include <thread>
#include <utility>

namespace statwell {
namespace {
constexpr std::array<std::string_view, metric_count> metric_names{
    "cpu", "memory", "load", "disk", "battery", "network",
};

constexpr detail::SampleSources native_sources{
    .read_cpu = read_cpu_ticks,
    .read_memory = sample_memory,
    .read_load = sample_load,
    .read_disk = sample_disk,
    .read_battery = sample_battery,
    .read_network = read_network_counters,
    .wait = [](std::chrono::milliseconds interval) { std::this_thread::sleep_for(interval); },
    .measurement_time = std::chrono::steady_clock::now,
    .capture_time = std::chrono::system_clock::now,
};

using Clock = std::chrono::steady_clock;

struct Measurement {
  SampleAttempt attempt{};
  Clock::time_point finished{};
};

std::int64_t unix_ms(std::chrono::system_clock::time_point time) noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

template <class Read>
auto measure(Measurement& measurement, const detail::SampleSources& sources, const Read& read) {
  const auto started = sources.measurement_time();
  auto result = read();
  measurement.finished = sources.measurement_time();
  ++measurement.attempt.sequence;
  measurement.attempt.sampled_at_unix_ms = unix_ms(sources.capture_time());
  measurement.attempt.duration_us =
      std::chrono::duration_cast<std::chrono::microseconds>(measurement.finished - started).count();
  return result;
}

template <class T>
void append(std::vector<MetricReading>& readings, Metric metric, Result<T> result,
            const Measurement& measurement) {
  readings.push_back({metric,
                      std::move(result).transform([](T value) { return MetricValue{value}; }),
                      measurement.attempt});
}

template <class Read>
void append_gauge(std::vector<MetricReading>& readings, Metric metric,
                  const detail::SampleSources& sources, const Read& read) {
  Measurement measurement;
  auto result = measure(measurement, sources, read);
  append(readings, metric, std::move(result), measurement);
}
} // namespace

std::string_view metric_name(Metric metric) noexcept {
  const auto index = metric_index(metric);
  return index < metric_names.size() ? metric_names[index] : std::string_view{};
}

std::optional<Metric> parse_metric(std::string_view name) noexcept {
  for (std::size_t index = 0; index < metric_names.size(); ++index) {
    if (metric_names[index] == name) {
      return static_cast<Metric>(index);
    }
  }
  return std::nullopt;
}

std::string default_disk_path() {
  const char* const home = std::getenv("HOME");
  return home != nullptr && *home != '\0' ? home : "/";
}

SampleBatch sample(const SampleOptions& options) {
  return detail::sample_with_sources(options, native_sources);
}

SampleBatch detail::sample_with_sources(const SampleOptions& options,
                                        const SampleSources& sources) {
  const auto selected = [&options](Metric metric) {
    return options.selected[metric_index(metric)];
  };
  const bool valid_interval =
      options.interval >= min_sample_interval && options.interval <= max_sample_interval;
  constexpr std::unexpected invalid{ProbeError{ErrorCode::invalid_input}};

  Measurement cpu_measurement;
  const auto cpu_read = [&]() -> Result<CpuTicks> {
    return valid_interval ? sources.read_cpu() : Result<CpuTicks>{invalid};
  };
  const Result<CpuTicks> cpu_before = selected(Metric::cpu)
                                          ? measure(cpu_measurement, sources, cpu_read)
                                          : Result<CpuTicks>{invalid};

  Measurement network_measurement;
  const auto network_read = [&]() -> Result<NetworkCounters> {
    return valid_interval && !options.interface_name.empty()
               ? sources.read_network(options.interface_name)
               : Result<NetworkCounters>{invalid};
  };
  const Result<NetworkCounters> network_before =
      selected(Metric::network) ? measure(network_measurement, sources, network_read)
                                : Result<NetworkCounters>{invalid};
  const auto network_start = network_measurement.finished;

  // A single wait serves both rate probes. A failed baseline needs no second reading.
  if (cpu_before || network_before) {
    sources.wait(options.interval);
  }

  auto cpu = cpu_before.and_then([&](const CpuTicks& before) {
    return measure(cpu_measurement, sources, [&] {
      return sources.read_cpu().and_then(
          [&before](const CpuTicks& after) { return derive_cpu(before, after); });
    });
  });
  auto network = network_before.and_then([&](const NetworkCounters& before) {
    return measure(network_measurement, sources, [&] {
      return sources.read_network(options.interface_name)
          .and_then([&](const NetworkCounters& after) {
            const auto finished = sources.measurement_time();
            return derive_network(before, after, finished - network_start);
          });
    });
  });

  std::vector<MetricReading> readings;
  readings.reserve(metric_count);
  if (selected(Metric::cpu)) {
    append(readings, Metric::cpu, std::move(cpu), cpu_measurement);
  }
  if (selected(Metric::memory)) {
    append_gauge(readings, Metric::memory, sources, sources.read_memory);
  }
  if (selected(Metric::load)) {
    append_gauge(readings, Metric::load, sources, sources.read_load);
  }
  if (selected(Metric::disk)) {
    append_gauge(readings, Metric::disk, sources,
                 [&] { return sources.read_disk(options.disk_path); });
  }
  if (selected(Metric::battery)) {
    append_gauge(readings, Metric::battery, sources, sources.read_battery);
  }
  if (selected(Metric::network)) {
    append(readings, Metric::network, std::move(network), network_measurement);
  }

  return {unix_ms(sources.capture_time()), std::move(readings)};
}
} // namespace statwell
