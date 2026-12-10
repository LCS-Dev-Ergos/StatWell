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

template <class T>
void append(std::vector<MetricReading> &readings, Metric metric, Result<T> result) {
  readings.push_back(
      {metric, std::move(result).transform([](T value) { return MetricValue{value}; })});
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
  const char *const home = std::getenv("HOME");
  return home != nullptr && *home != '\0' ? home : "/";
}

SampleBatch sample(const SampleOptions &options) {
  return detail::sample_with_sources(options, native_sources);
}

SampleBatch detail::sample_with_sources(const SampleOptions &options,
                                        const SampleSources &sources) {
  const auto selected = [&options](Metric metric) {
    return options.selected[metric_index(metric)];
  };
  const bool valid_interval =
      options.interval >= min_sample_interval && options.interval <= max_sample_interval;
  constexpr std::unexpected invalid{ProbeError{ErrorCode::invalid_input}};

  const Result<CpuTicks> cpu_before =
      selected(Metric::cpu) && valid_interval ? sources.read_cpu() : Result<CpuTicks>{invalid};
  const Result<NetworkCounters> network_before =
      selected(Metric::network) && valid_interval && !options.interface_name.empty()
          ? sources.read_network(options.interface_name)
          : Result<NetworkCounters>{invalid};
  const auto network_start =
      network_before ? sources.measurement_time() : std::chrono::steady_clock::time_point{};

  // A single wait serves both rate probes. A failed baseline needs no second reading.
  if (cpu_before || network_before) {
    sources.wait(options.interval);
  }

  auto cpu = cpu_before.and_then([&sources](const CpuTicks &before) {
    return sources.read_cpu().and_then(
        [&before](const CpuTicks &after) { return derive_cpu(before, after); });
  });
  auto network = network_before.and_then([&](const NetworkCounters &before) {
    return sources.read_network(options.interface_name).and_then([&](const NetworkCounters &after) {
      const auto finished = sources.measurement_time();
      return derive_network(before, after, finished - network_start);
    });
  });

  std::vector<MetricReading> readings;
  readings.reserve(metric_count);
  if (selected(Metric::cpu)) {
    append(readings, Metric::cpu, std::move(cpu));
  }
  if (selected(Metric::memory)) {
    append(readings, Metric::memory, sources.read_memory());
  }
  if (selected(Metric::load)) {
    append(readings, Metric::load, sources.read_load());
  }
  if (selected(Metric::disk)) {
    append(readings, Metric::disk, sources.read_disk(options.disk_path));
  }
  if (selected(Metric::battery)) {
    append(readings, Metric::battery, sources.read_battery());
  }
  if (selected(Metric::network)) {
    append(readings, Metric::network, std::move(network));
  }

  const auto captured = sources.capture_time().time_since_epoch();
  return {std::chrono::duration_cast<std::chrono::milliseconds>(captured).count(),
          std::move(readings)};
}
} // namespace statwell
