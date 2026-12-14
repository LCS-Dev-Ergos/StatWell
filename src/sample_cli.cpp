#include "sample_cli.hpp"

#include "sample_output.hpp"
#include "statwell/packages.hpp"
#include "statwell/sample.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace statwell::cli {
namespace {
constexpr std::string_view homebrew_metric = "homebrew";

// The child has its own process group. Only the CLI bridges foreground signals
// to the provider, since library callers own their cancellation policy.
std::atomic<int> interrupted{};
static_assert(std::atomic<int>::is_always_lock_free);

extern "C" void remember_signal(int signal) noexcept { interrupted.store(signal); }

class ScopedSignal {
public:
  explicit ScopedSignal(int signal) : signal_(signal) {
    if (sigaction(signal_, nullptr, &previous_) != 0) {
      throw std::system_error(errno, std::generic_category());
    }
    if (previous_.sa_handler == SIG_IGN) {
      return;
    }
    struct sigaction action{};
    action.sa_handler = remember_signal;
    sigemptyset(&action.sa_mask);
    if (sigaction(signal_, &action, nullptr) != 0) {
      throw std::system_error(errno, std::generic_category());
    }
  }
  ~ScopedSignal() { sigaction(signal_, &previous_, nullptr); }
  ScopedSignal(const ScopedSignal &) = delete;
  ScopedSignal &operator=(const ScopedSignal &) = delete;

private:
  int signal_;
  struct sigaction previous_{};
};

Result<HomebrewSample> check_homebrew(const std::string &path, std::chrono::milliseconds timeout) {
  const ScopedSignal interrupt(SIGINT);
  const ScopedSignal terminate(SIGTERM);
  const ScopedSignal quit(SIGQUIT);
  const ScopedSignal hangup(SIGHUP);
  std::stop_source cancellation;
  // Requesting stop can invoke callbacks and is not async-signal-safe.
  std::jthread watcher([&](const std::stop_token &done) {
    while (!done.stop_requested()) {
      if (interrupted.load() != 0) {
        cancellation.request_stop();
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
  });
  return sample_homebrew(path, timeout, cancellation.get_token());
}

struct DurationRange {
  std::chrono::milliseconds minimum;
  std::chrono::milliseconds maximum;
};

int invalid_arguments() {
  std::cerr << "statwell: invalid arguments (see --help)\n";
  return 2;
}

std::optional<std::chrono::milliseconds> parse_duration(std::string_view value,
                                                        DurationRange range) noexcept {
  if (value.empty()) {
    return std::nullopt;
  }

  int count = 0;
  const auto *const begin = value.data();
  const auto *const end = begin + value.size();
  const auto [parsed, error] = std::from_chars(begin, end, count);
  const std::chrono::milliseconds duration(count);
  if (error != std::errc{} || parsed != end || duration < range.minimum ||
      duration > range.maximum) {
    return std::nullopt;
  }
  return duration;
}

} // namespace

void write_usage(std::ostream &out) {
  out << "Usage: statwell [sample] [--metric NAME]... [--format json|kv] [--version]\n"
         "       statwell snapshot [--cadence NAME=MS]... [--runtime-dir PATH] [--cached-only] "
         "[--disk-path PATH] [--interface "
         "NAME]\n"
         "       statwell daemon [--cadence NAME=MS]... [--runtime-dir PATH] [--disk-path PATH] "
         "[--interface NAME]\n"
         "  --cadence NAME=MS          Set a daemon or snapshot period (100 to 3600000 ms).\n"
         "  --metric NAME              cpu, memory, load, disk, battery, network, homebrew\n"
         "                             Defaults to cpu, memory, load, disk, and battery. May be "
         "repeated.\n"
         "  --disk-path PATH           Filesystem to measure (default: home directory).\n"
         "  --interface NAME           Interface to sample. Required to obtain network rates.\n"
         "  --interval-ms N            CPU and network interval, 50 to 5000 ms (default: 200).\n"
         "  --homebrew-bin PATH        Absolute brew path (default: /opt/homebrew/bin/brew).\n"
         "  --package-timeout-ms N     Package check deadline, 100 to 60000 ms (default: 10000).\n";
}

int run_sample_cli(int argc, char **argv) {
  SampleOptions options;
  std::string homebrew_bin = default_homebrew_bin;
  std::chrono::milliseconds package_timeout = default_package_timeout;
  bool homebrew_selected = false;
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
      const auto metric = parse_metric(value);
      if (!metric && value != homebrew_metric) {
        return invalid_arguments();
      }
      if (!explicit_metrics) {
        options.selected.fill(false);
        explicit_metrics = true;
      }
      if (metric) {
        options.selected[metric_index(*metric)] = true;
      } else {
        homebrew_selected = true;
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
      homebrew_bin = value;
    } else if (option == "--package-timeout-ms") {
      const auto timeout = parse_duration(value, {min_package_timeout, max_package_timeout});
      if (!timeout) {
        return invalid_arguments();
      }
      package_timeout = *timeout;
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
  HomebrewReading homebrew;
  if (homebrew_selected) {
    homebrew = check_homebrew(homebrew_bin, package_timeout);
    if (const int signal = interrupted.load()) {
      std::raise(signal);
      return 128 + signal;
    }
    batch.captured_at_unix_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
  }
  if (key_value) {
    write_kv(std::cout, batch, homebrew);
  } else {
    write_json(std::cout, batch, homebrew);
  }
  if (!std::cout.flush()) {
    std::cerr << "statwell: cannot write sample\n";
    return 1;
  }
  const auto successful = [](const auto &reading) { return reading.value.has_value(); };
  return (homebrew && homebrew->has_value()) || std::ranges::any_of(batch.readings, successful) ? 0
                                                                                                : 1;
}
} // namespace statwell::cli
