#include "statwell/battery.hpp"
#include "statwell/cpu.hpp"
#include "statwell/disk.hpp"
#include "statwell/load.hpp"
#include "statwell/memory.hpp"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace {
constexpr int min_interval_ms = 50;
constexpr int max_interval_ms = 5'000;
constexpr int default_interval_ms = 200;

constexpr std::string_view usage =
    "Usage: statwell [sample] [--metric load|cpu|memory|disk|battery] [--format json] "
    "[--interval-ms N]\n"
    "  --disk-path PATH  Filesystem to measure (default: home directory).\n"
    "  --interval-ms N  CPU sampling interval, 50 to 5000 ms (default: 200).\n";

enum class Metric : std::uint8_t { load, cpu, memory, disk, battery };

int invalid_arguments() {
  std::cerr << usage;
  return 2;
}

std::optional<Metric> metric_named(std::string_view name) noexcept {
  if (name == "load") {
    return Metric::load;
  }
  if (name == "cpu") {
    return Metric::cpu;
  }
  if (name == "memory") {
    return Metric::memory;
  }
  if (name == "disk") {
    return Metric::disk;
  }
  if (name == "battery") {
    return Metric::battery;
  }
  return std::nullopt;
}

std::string_view default_disk_path() noexcept {
  const char *home = std::getenv("HOME");
  return home != nullptr && *home != '\0' ? home : "/";
}

std::optional<int> parse_interval(std::string_view value) noexcept {
  if (value.empty()) {
    return std::nullopt;
  }

  int interval = 0;
  const auto *const begin = value.data();
  const auto *const end = begin + value.size();
  const auto [parsed, error] = std::from_chars(begin, end, interval);
  if (error != std::errc{} || parsed != end || interval < min_interval_ms ||
      interval > max_interval_ms) {
    return std::nullopt;
  }
  return interval;
}

statwell::Result<statwell::CpuSample> sample_cpu(std::chrono::milliseconds interval) {
  const auto before = statwell::read_cpu_ticks();
  if (!before) {
    return std::unexpected(before.error());
  }

  std::this_thread::sleep_for(interval);
  const auto after = statwell::read_cpu_ticks();
  if (!after) {
    return std::unexpected(after.error());
  }
  return statwell::derive_cpu(*before, *after);
}

void write_fields(const statwell::LoadSample &load) {
  std::cout << ",\"one_minute\":" << load.one_minute << ",\"five_minutes\":" << load.five_minutes
            << ",\"fifteen_minutes\":" << load.fifteen_minutes;
}

void write_fields(const statwell::CpuSample &cpu) {
  std::cout << ",\"user_percent\":" << cpu.user_percent
            << ",\"system_percent\":" << cpu.system_percent
            << ",\"total_percent\":" << cpu.total_percent;
}

void write_fields(const statwell::MemorySample &memory) {
  std::cout << ",\"total_bytes\":" << memory.total_bytes << ",\"used_bytes\":" << memory.used_bytes
            << ",\"available_bytes\":" << memory.available_bytes << ",\"pressure\":\""
            << statwell::pressure_name(memory.pressure) << '"';
}

void write_fields(const statwell::DiskSample &disk) {
  std::cout << ",\"total_bytes\":" << disk.total_bytes
            << ",\"available_bytes\":" << disk.available_bytes;
}

void write_fields(const statwell::BatterySample &battery) {
  std::cout << ",\"percent\":" << static_cast<unsigned int>(battery.percent)
            << ",\"charging\":" << std::boolalpha << battery.charging
            << ",\"external_power\":" << battery.external_power;
}

template <class Sample>
int write_sample(std::string_view name, const statwell::Result<Sample> &result) {
  const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  std::cout << "{\"schema_version\":1,\"captured_at_unix_ms\":" << timestamp.count()
            << ",\"metrics\":{\"" << name << "\":{";
  if (result) {
    std::cout << std::fixed << std::setprecision(6) << "\"status\":\"ok\"";
    write_fields(*result);
  } else {
    std::cout << "\"status\":\"error\",\"error\":\"" << statwell::error_name(result.error().code)
              << "\",\"native_code\":" << result.error().native_code;
  }
  std::cout << "}}}\n";
  return result ? 0 : 1;
}
} // namespace

int main(int argc, char **argv) try {
  std::optional<Metric> selected;
  std::optional<int> interval;
  std::optional<std::string_view> disk_path;
  int index = 1;
  if (index < argc && std::string_view(argv[index]) == "sample") {
    ++index;
  }
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      std::cout << usage;
      return 0;
    }
    if (index == argc) {
      return invalid_arguments();
    }
    const std::string_view value = argv[index++];
    if (option == "--metric") {
      const auto metric = metric_named(value);
      if (!metric || (selected && selected != metric)) {
        return invalid_arguments();
      }
      selected = metric;
    } else if (option == "--interval-ms") {
      interval = parse_interval(value);
      if (!interval) {
        return invalid_arguments();
      }
    } else if (option == "--disk-path") {
      disk_path = value;
    } else if (option != "--format" || value != "json") {
      return invalid_arguments();
    }
  }

  const auto metric = selected.value_or(Metric::load);
  if ((interval && metric != Metric::cpu) || (disk_path && metric != Metric::disk)) {
    return invalid_arguments();
  }
  switch (metric) {
  case Metric::load:
    return write_sample("load", statwell::sample_load());
  case Metric::cpu:
    return write_sample(
        "cpu", sample_cpu(std::chrono::milliseconds(interval.value_or(default_interval_ms))));
  case Metric::memory:
    return write_sample("memory", statwell::sample_memory());
  case Metric::disk:
    return write_sample(
        "disk", statwell::sample_disk(std::string(disk_path.value_or(default_disk_path()))));
  case Metric::battery:
    return write_sample("battery", statwell::sample_battery());
  }
} catch (const std::exception &) {
  std::cerr << "statwell: sampling failed\n";
  return 1;
}
