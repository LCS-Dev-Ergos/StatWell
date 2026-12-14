#include "daemon.hpp"
#include "sample_output.hpp"
#include "snapshot.hpp"
#include "snapshot_store.hpp"
#include "statwell/sample.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {
constexpr std::string_view usage =
    "Usage: statwell [sample] [--metric NAME]... [--format json|kv] [--version]\n"
    "       statwell snapshot [--runtime-dir PATH] [--cached-only] [--disk-path PATH] [--interface "
    "NAME]\n"
    "       statwell daemon [--runtime-dir PATH] [--disk-path PATH] [--interface NAME]\n"
    "  --cadence NAME=MS  Set a daemon or snapshot period (100 to 3600000 ms).\n"
    "  --metric NAME     cpu, memory, load, disk, battery, network\n"
    "                    Defaults to all except network. May be repeated.\n"
    "  --disk-path PATH  Filesystem to measure (default: home directory).\n"
    "  --interface NAME  Interface to sample. Required to obtain network rates.\n"
    "  --interval-ms N   CPU and network interval, 50 to 5000 ms (default: 200).\n";

int invalid_arguments() {
  std::cerr << "statwell: invalid arguments (see --help)\n";
  return 2;
}

std::optional<std::chrono::milliseconds> parse_interval(std::string_view value) noexcept {
  if (value.empty()) {
    return std::nullopt;
  }

  int count = 0;
  const auto *const begin = value.data();
  const auto *const end = begin + value.size();
  const auto [parsed, error] = std::from_chars(begin, end, count);
  const std::chrono::milliseconds interval(count);
  if (error != std::errc{} || parsed != end || interval < statwell::min_sample_interval ||
      interval > statwell::max_sample_interval) {
    return std::nullopt;
  }
  return interval;
}
int run_service(int argc, char **argv, bool daemon) {
  statwell::SampleOptions options;
  std::string runtime_directory;
  auto cadences = statwell::default_cadences;
  bool cached_only = false;
  int index = 2;
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      std::cout << usage;
      return 0;
    }
    if (!daemon && option == "--cached-only") {
      cached_only = true;
      continue;
    }
    if (index == argc) {
      return invalid_arguments();
    }

    const std::string_view value = argv[index++];
    if (option == "--cadence") {
      if (!statwell::configure_cadence(value, cadences)) {
        return invalid_arguments();
      }
    } else if (option == "--runtime-dir") {
      if (value.empty()) {
        return invalid_arguments();
      }
      runtime_directory = value;
    } else if (option == "--disk-path") {
      options.disk_path = value;
    } else if (option == "--interface") {
      options.interface_name = value;
    } else {
      return invalid_arguments();
    }
  }

  if (daemon) {
    try {
      statwell::run_daemon(
          {.probes = options, .runtime_directory = runtime_directory, .cadences = cadences});
      return 0;
    } catch (const std::exception &error) {
      std::cerr << "statwell: daemon failed: " << error.what() << '\n';
      return 1;
    }
  }

  std::optional<statwell::CachedSnapshot> cached;
  try {
    cached = statwell::read_cached_snapshot(runtime_directory);
  } catch (const std::runtime_error &error) {
    std::cerr << "statwell: cannot read snapshot cache: " << error.what() << '\n';
    return 3;
  }
  if (cached) {
    std::cout << cached->content;
  } else if (cached_only) {
    return 1;
  } else {
    options.selected.fill(true);
    std::cout << statwell::render_snapshot(
        statwell::make_oneshot_snapshot(statwell::sample(options), cadences));
  }
  if (!std::cout.flush()) {
    std::cerr << "statwell: cannot write snapshot\n";
    return 1;
  }
  return 0;
}
} // namespace

int main(int argc, char **argv) try {
  if (argc > 1) {
    const std::string_view command = argv[1];
    if (command == "daemon" || command == "snapshot") {
      return run_service(argc, argv, command == "daemon");
    }
  }

  statwell::SampleOptions options;
  bool explicit_metrics = false;
  bool key_value = false;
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
    if (option == "--version") {
      std::cout << "statwell " STATWELL_VERSION "\n";
      return 0;
    }
    if (index == argc) {
      return invalid_arguments();
    }

    const std::string_view value = argv[index++];
    if (option == "--metric") {
      const auto metric = statwell::parse_metric(value);
      if (!metric) {
        return invalid_arguments();
      }
      if (!explicit_metrics) {
        options.selected.fill(false);
        explicit_metrics = true;
      }
      options.selected[statwell::metric_index(*metric)] = true;
    } else if (option == "--interval-ms") {
      const auto interval = parse_interval(value);
      if (!interval) {
        return invalid_arguments();
      }
      options.interval = *interval;
    } else if (option == "--disk-path") {
      options.disk_path = value;
    } else if (option == "--interface") {
      options.interface_name = value;
    } else if (option == "--format" && (value == "json" || value == "kv")) {
      key_value = value == "kv";
    } else {
      return invalid_arguments();
    }
  }

  if (options.selected[statwell::metric_index(statwell::Metric::network)] &&
      options.interface_name.empty()) {
    return invalid_arguments();
  }
  const auto batch = statwell::sample(options);
  if (key_value) {
    statwell::cli::write_kv(std::cout, batch);
  } else {
    statwell::cli::write_json(std::cout, batch);
  }
  const bool any_success = std::ranges::any_of(
      batch.readings, [](const auto &reading) { return reading.value.has_value(); });
  return any_success ? 0 : 1;
} catch (const std::exception &) {
  std::cerr << "statwell: sampling failed\n";
  return 1;
}
