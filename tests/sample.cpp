#include "sample_sources.hpp"

#include <array>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <iostream>

namespace {
using statwell::ErrorCode;
using statwell::Metric;
using statwell::MetricReading;
using namespace std::chrono_literals;

enum class Event : std::uint8_t {
  cpu,
  memory,
  load,
  disk,
  battery,
  network,
  measure,
  wait,
  capture
};

struct Fixture {
  std::array<Event, 16> events{};
  std::size_t event_count{};
  std::size_t cpu_reads{};
  std::size_t network_reads{};
  std::size_t clock_reads{};
  std::chrono::milliseconds waited{};
  std::string_view disk_path;
  std::string_view interface_name;
  std::array<statwell::Result<statwell::CpuTicks>, 2> cpu{statwell::CpuTicks{100, 100, 100, 100},
                                                          statwell::CpuTicks{101, 100, 101, 100}};
  std::array<statwell::Result<statwell::NetworkCounters>, 2> network{
      statwell::NetworkCounters{10, 20}, statwell::NetworkCounters{30, 60}};
};

Fixture fixture;

void expect(bool condition, std::string_view description) {
  if (!condition) {
    std::cerr << description << '\n';
    std::exit(EXIT_FAILURE);
  }
}

void record(Event event) noexcept {
  if (fixture.event_count == fixture.events.size()) {
    std::abort();
  }
  fixture.events[fixture.event_count++] = event;
}

void expect_events(std::initializer_list<Event> events) {
  expect(events.size() == fixture.event_count, "Only the selected probes and clocks are invoked");
  std::size_t index = 0;
  for (const Event event : events) {
    expect(event == fixture.events[index++], "Sampling called a probe outside its phase");
  }
}

constexpr statwell::detail::SampleSources sources{
    .read_cpu = []() noexcept -> statwell::Result<statwell::CpuTicks> {
      record(Event::cpu);
      const auto index = fixture.cpu_reads++;
      return fixture.cpu[index == 0 ? 0 : 1];
    },
    .read_memory = []() noexcept -> statwell::Result<statwell::MemorySample> {
      record(Event::memory);
      return statwell::MemorySample{300, 200, 100, statwell::Pressure::normal};
    },
    .read_load = []() noexcept -> statwell::Result<statwell::LoadSample> {
      record(Event::load);
      return statwell::LoadSample{1, 2, 3};
    },
    .read_disk = [](const std::string &path) noexcept -> statwell::Result<statwell::DiskSample> {
      record(Event::disk);
      fixture.disk_path = path;
      return statwell::DiskSample{600, 500};
    },
    .read_battery = []() noexcept -> statwell::Result<statwell::BatterySample> {
      record(Event::battery);
      return std::unexpected(statwell::ProbeError{ErrorCode::unsupported});
    },
    .read_network = [](std::string_view interface_name) noexcept
        -> statwell::Result<statwell::NetworkCounters> {
      record(Event::network);
      fixture.interface_name = interface_name;
      const auto index = fixture.network_reads++;
      return fixture.network[index == 0 ? 0 : 1];
    },
    .wait =
        [](std::chrono::milliseconds elapsed) {
          record(Event::wait);
          fixture.waited = elapsed;
        },
    .measurement_time =
        []() noexcept {
          record(Event::measure);
          return std::chrono::steady_clock::time_point(fixture.clock_reads++ == 0 ? 0s : 2s);
        },
    .capture_time =
        []() noexcept {
          record(Event::capture);
          return std::chrono::system_clock::time_point(123s + 456ms);
        },
};

template <class T> const T *value_for(const MetricReading &reading, Metric metric) {
  expect(reading.metric == metric, "The metric batch follows the declared metric order");
  return reading.value ? std::get_if<T>(&*reading.value) : nullptr;
}

bool has_error(const MetricReading &reading, Metric metric, ErrorCode code, int native_code = 0) {
  return reading.metric == metric && !reading.value && reading.value.error().code == code &&
         reading.value.error().native_code == native_code;
}

void check_default_batch() {
  fixture = {};
  const statwell::SampleOptions options;
  const auto batch = statwell::detail::sample_with_sources(options, sources);
  expect(batch.captured_at_unix_ms == 123'456, "The capture time is in Unix milliseconds");
  expect(batch.readings.size() == 5, "The default selection includes the five baseline metrics");
  const auto *cpu = value_for<statwell::CpuSample>(batch.readings[0], Metric::cpu);
  const auto *memory = value_for<statwell::MemorySample>(batch.readings[1], Metric::memory);
  const auto *load = value_for<statwell::LoadSample>(batch.readings[2], Metric::load);
  const auto *disk = value_for<statwell::DiskSample>(batch.readings[3], Metric::disk);
  expect(cpu != nullptr && cpu->total_percent == 50.0, "Default CPU reading retains its type");
  expect(memory != nullptr && memory->total_bytes == 300, "Memory retains its typed reading");
  expect(load != nullptr && load->one_minute == 1, "Load retains its typed reading");
  expect(disk != nullptr && disk->available_bytes == 500, "Disk retains its typed reading");
  expect(fixture.disk_path == statwell::default_disk_path(), "Disk uses the centralized default");
  expect(has_error(batch.readings[4], Metric::battery, ErrorCode::unsupported),
         "An unsupported battery is retained beside successful readings");
  expect(fixture.waited == statwell::default_sample_interval, "CPU uses the default interval");
  expect_events({Event::cpu, Event::wait, Event::cpu, Event::memory, Event::load, Event::disk,
                 Event::battery, Event::capture});
}

void check_shared_interval() {
  fixture = {};
  statwell::SampleOptions options;
  options.selected.fill(false);
  options.selected[statwell::metric_index(Metric::cpu)] = true;
  options.selected[statwell::metric_index(Metric::network)] = true;
  options.interface_name = "fixture";
  options.interval = 75ms;
  const auto batch = statwell::detail::sample_with_sources(options, sources);
  expect(batch.readings.size() == 2, "Only two rate metrics were selected");
  const auto *cpu = value_for<statwell::CpuSample>(batch.readings[0], Metric::cpu);
  const auto *network = value_for<statwell::NetworkSample>(batch.readings[1], Metric::network);
  expect(cpu != nullptr && cpu->total_percent == 50.0,
         "CPU derives a reading across the shared wait");
  expect(network != nullptr && network->download_bytes_per_second == 10.0 &&
             network->upload_bytes_per_second == 20.0,
         "Network divides by the actual elapsed steady time");
  expect(fixture.interface_name == options.interface_name, "The specified network name is passed");
  expect(fixture.waited == 75ms, "One wait uses the requested interval");
  expect_events({Event::cpu, Event::network, Event::measure, Event::wait, Event::cpu,
                 Event::network, Event::measure, Event::capture});
}

void check_partial_errors() {
  fixture = {};
  fixture.cpu[0] = std::unexpected(statwell::ProbeError{ErrorCode::system_failure, 17});
  fixture.network[1] = std::unexpected(statwell::ProbeError{ErrorCode::system_failure, 42});
  statwell::SampleOptions options;
  options.selected.fill(false);
  options.selected[statwell::metric_index(Metric::cpu)] = true;
  options.selected[statwell::metric_index(Metric::load)] = true;
  options.selected[statwell::metric_index(Metric::network)] = true;
  options.interface_name = "fixture";
  const auto batch = statwell::detail::sample_with_sources(options, sources);
  expect(batch.readings.size() == 3, "All selected metrics return a result");
  expect(has_error(batch.readings[0], Metric::cpu, ErrorCode::system_failure, 17),
         "A first-read failure preserves its native diagnostic");
  expect(value_for<statwell::LoadSample>(batch.readings[1], Metric::load) != nullptr,
         "A gauge succeeds alongside rate failures");
  expect(has_error(batch.readings[2], Metric::network, ErrorCode::system_failure, 42),
         "A second-read failure preserves its native diagnostic");
  expect_events({Event::cpu, Event::network, Event::measure, Event::wait, Event::network,
                 Event::load, Event::capture});
}

void check_selective_sampling() {
  fixture = {};
  statwell::SampleOptions options;
  options.selected.fill(false);
  options.selected[statwell::metric_index(Metric::load)] = true;
  const auto batch = statwell::detail::sample_with_sources(options, sources);
  expect(batch.readings.size() == 1 &&
             value_for<statwell::LoadSample>(batch.readings.front(), Metric::load) != nullptr,
         "One-shot gauge selection does not read other metrics");
  expect_events({Event::load, Event::capture});

  fixture = {};
  options.selected[statwell::metric_index(Metric::network)] = true;
  const auto missing_name = statwell::detail::sample_with_sources(options, sources);
  expect(missing_name.readings.size() == 2 &&
             has_error(missing_name.readings[1], Metric::network, ErrorCode::invalid_input),
         "An explicitly selected network requires an interface name");
  expect_events({Event::load, Event::capture});

  fixture = {};
  options.selected[statwell::metric_index(Metric::cpu)] = true;
  options.interface_name = "fixture";
  options.interval = 0ms;
  const auto bad_interval = statwell::detail::sample_with_sources(options, sources);
  expect(bad_interval.readings.size() == 3 &&
             has_error(bad_interval.readings[0], Metric::cpu, ErrorCode::invalid_input) &&
             value_for<statwell::LoadSample>(bad_interval.readings[1], Metric::load) != nullptr &&
             has_error(bad_interval.readings[2], Metric::network, ErrorCode::invalid_input),
         "Invalid timing affects only the selected rate metrics");
  expect_events({Event::load, Event::capture});

  fixture = {};
  options.selected.fill(false);
  const auto empty = statwell::detail::sample_with_sources(options, sources);
  expect(empty.readings.empty(), "An explicitly empty selection stays empty");
  expect_events({Event::capture});
}
} // namespace

int main() try {
  check_default_batch();
  check_shared_interval();
  check_partial_errors();
  check_selective_sampling();
  expect(statwell::parse_metric("network") == Metric::network &&
             statwell::metric_name(Metric::network) == "network" &&
             !statwell::parse_metric("unrecognized"),
         "Metric name lookup agrees with the supported vocabulary");
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
