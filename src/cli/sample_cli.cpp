//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/sample_cli.cpp
 * @brief Parses sample options and runs one-shot system and package checks.
 */
//===------------------------------------------------------------------------------------------===//

#include "sample_cli.hpp"

#include "daemon/daemon_packages.hpp"
#include "daemon/foreground_signals.hpp"
#include "sample_output.hpp"
#include "statwell/packages.hpp"
#include "statwell/sample.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace statwell::cli {
namespace {
constexpr std::string_view homebrew_metric = "homebrew";
constexpr std::string_view pacman_metric = "pacman";

// The child has its own process group. Only the CLI bridges foreground signals
// to the provider, since library callers own their cancellation policy.
std::atomic<int> interrupted{};
static_assert(std::atomic<int>::is_always_lock_free);

extern "C" void remember_signal(int signal) noexcept { interrupted.store(signal); }

struct PackageOptions {
  std::string homebrew_bin = default_homebrew_bin;
  std::string checkupdates_bin = default_checkupdates_bin;
  std::chrono::milliseconds timeout = default_package_timeout;
  bool homebrew_selected = false;
  bool pacman_selected = false;
};

PackageReadings check_packages(const PackageOptions& options) {
  const ForegroundSignals signals(remember_signal);
  std::stop_source cancellation;
  // Requesting stop can invoke callbacks and is not async-signal-safe.
  std::jthread watcher([&](const std::stop_token& done) {
    while (!done.stop_requested()) {
      if (interrupted.load() != 0) {
        cancellation.request_stop();
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
  });
  PackageReadings readings;
  if (options.homebrew_selected) {
    readings.homebrew =
        sample_homebrew(options.homebrew_bin, options.timeout, cancellation.get_token());
  }
  if (options.pacman_selected && interrupted.load() == 0) {
    readings.pacman =
        sample_pacman(options.checkupdates_bin, options.timeout, cancellation.get_token());
  }
  return readings;
}

int invalid_arguments() {
  std::cerr << "statwell: invalid arguments (see --help)\n";
  return 2;
}

} // namespace

std::optional<std::chrono::milliseconds> parse_duration(std::string_view value,
                                                        DurationRange range) noexcept {
  if (value.empty()) {
    return std::nullopt;
  }

  int count = 0;
  const auto* const begin = value.data();
  const auto* const end = begin + value.size();
  const auto [parsed, error] = std::from_chars(begin, end, count);
  const std::chrono::milliseconds duration(count);
  if (error != std::errc{} || parsed != end || duration < range.minimum ||
      duration > range.maximum) {
    return std::nullopt;
  }
  return duration;
}

std::string direct_snapshot(const SampleOptions& options, const Cadences& cadences,
                            const PackageDaemonOptions& packages) {
  if (std::ranges::none_of(packages.enabled, [](bool enabled) { return enabled; })) {
    return render_snapshot(make_oneshot_snapshot(sample(options), cadences));
  }
  Snapshot state{};
  {
    const ForegroundSignals signals(remember_signal);
    DaemonPackages checks(packages);
    checks.attach(state);
    (void)checks.tick(state, std::chrono::steady_clock::now());
    while (!interrupted.load() && checks.collect_started(state)) {
      std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
  }
  if (const int signal = interrupted.load()) {
    std::raise(signal);
    throw std::runtime_error("snapshot interrupted");
  }
  // Sample short-lived system values last so slow package checks cannot age them out.
  auto snapshot = make_oneshot_snapshot(sample(options), cadences);
  snapshot.package_metrics = state.package_metrics;
  return render_snapshot(snapshot);
}

void write_usage(std::ostream& out) {
  out << "Usage: statwell [sample] [--metric NAME]... [--format json|kv] [--version]\n"
         "       statwell snapshot [--provider NAME]... [--cadence NAME=MS]... [--runtime-dir "
         "PATH] [--cached-only] "
         "[--disk-path PATH] [--interface "
         "NAME]\n"
         "       statwell daemon [--provider NAME]... [--cadence NAME=MS]... [--runtime-dir PATH] "
         "[--disk-path PATH] "
         "[--interface NAME]\n"
         "       statwell watch --metric NAME --event NAME [--metric NAME --event NAME ...] "
         "[--runtime-dir PATH]\n"
         "       statwell refresh --provider NAME [--runtime-dir PATH]\n"
         "  --provider NAME            Select homebrew or pacman for daemon, snapshot or refresh.\n"
         "  --cadence NAME=MS          Set a daemon or snapshot period (100 to 3600000 ms).\n"
         "  --metric NAME              cpu, memory, load, disk, battery, network, homebrew, "
         "pacman\n"
         "                             Defaults to cpu, memory, load, disk, and battery. May be "
         "repeated.\n"
         "  --disk-path PATH           Filesystem to measure (default: home directory).\n"
         "  --interface NAME           Interface to sample. Required to obtain network rates.\n"
         "  --interval-ms N            CPU and network interval, 50 to 5000 ms (default: 200).\n"
         "  --homebrew-bin PATH        Absolute brew path (default: /opt/homebrew/bin/brew).\n"
         "  --checkupdates-bin PATH    Absolute checkupdates path (default: "
         "/usr/bin/checkupdates).\n"
         "  --package-timeout-ms N     Per-provider deadline, 100 to 60000 ms (default: 10000).\n";
}

int finish_output(std::string_view content) {
  if (std::cout.flush()) {
    return 0;
  }
  std::cerr << "statwell: cannot write " << content << '\n';
  return 1;
}

int run_sample_cli(int argc, char** argv) {
  SampleOptions options;
  PackageOptions package_options;
  bool explicit_metrics = false;
  bool key_value = false;
  int index = 1;
  if (index < argc && std::string_view(argv[index]) == "sample") {
    ++index;
  }
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      write_usage(std::cout);
      return finish_output("help");
    }
    if (option == "--version") {
      std::cout << "statwell " STATWELL_VERSION "\n";
      return finish_output("version");
    }
    if (index == argc) {
      return invalid_arguments();
    }

    const std::string_view value = argv[index++];
    if (option == "--metric") {
      const auto metric = parse_metric(value);
      if (!metric && value != homebrew_metric && value != pacman_metric) {
        return invalid_arguments();
      }
      if (!explicit_metrics) {
        options.selected.fill(false);
        explicit_metrics = true;
      }
      if (metric) {
        options.selected[metric_index(*metric)] = true;
      } else if (value == homebrew_metric) {
        package_options.homebrew_selected = true;
      } else {
        package_options.pacman_selected = true;
      }
    } else if (option == "--interval-ms") {
      const auto interval = parse_duration(value, {min_sample_interval, max_sample_interval});
      if (!interval) {
        return invalid_arguments();
      }
      options.interval = *interval;
    } else if (option == "--disk-path") {
      options.disk_path = value;
    } else if (option == "--interface") {
      options.interface_name = value;
    } else if (option == "--homebrew-bin") {
      package_options.homebrew_bin = value;
    } else if (option == "--checkupdates-bin") {
      package_options.checkupdates_bin = value;
    } else if (option == "--package-timeout-ms") {
      const auto timeout = parse_duration(value, {min_package_timeout, max_package_timeout});
      if (!timeout) {
        return invalid_arguments();
      }
      package_options.timeout = *timeout;
    } else if (option == "--format" && (value == "json" || value == "kv")) {
      key_value = value == "kv";
    } else {
      return invalid_arguments();
    }
  }

  if (options.selected[metric_index(Metric::network)] && options.interface_name.empty()) {
    return invalid_arguments();
  }
  auto batch = sample(options);
  PackageReadings packages;
  if (package_options.homebrew_selected || package_options.pacman_selected) {
    packages = check_packages(package_options);
    if (const int signal = interrupted.load()) {
      std::raise(signal);
      return 128 + signal;
    }
    batch.captured_at_unix_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
  }
  if (key_value) {
    write_kv(std::cout, batch, packages);
  } else {
    write_json(std::cout, batch, packages);
  }
  if (const int status = finish_output("sample"); status != 0) {
    return status;
  }
  const auto successful = [](const auto& reading) { return reading.value.has_value(); };
  const bool package_success = (packages.homebrew && packages.homebrew->has_value()) ||
                               (packages.pacman && packages.pacman->has_value());
  return package_success || std::ranges::any_of(batch.readings, successful) ? 0 : 1;
}
} // namespace statwell::cli
