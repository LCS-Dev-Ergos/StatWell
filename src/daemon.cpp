#include "daemon.hpp"

#include "cadence.hpp"
#include "snapshot.hpp"
#include "snapshot_store.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <system_error>
#include <thread>

namespace statwell {
namespace {
using Clock = std::chrono::steady_clock;
volatile std::sig_atomic_t stop_requested = 0;

extern "C" void request_stop(int) noexcept { stop_requested = 1; }

class SignalHandler {
public:
  explicit SignalHandler(int signal) : signal_(signal) {
    struct sigaction action{};
    action.sa_handler = request_stop;
    sigemptyset(&action.sa_mask);
    if (sigaction(signal_, &action, &previous_) != 0) {
      throw std::system_error(errno, std::generic_category(), "install daemon signal handler");
    }
  }
  ~SignalHandler() { sigaction(signal_, &previous_, nullptr); }
  SignalHandler(const SignalHandler &) = delete;
  SignalHandler &operator=(const SignalHandler &) = delete;

private:
  int signal_;
  struct sigaction previous_{};
};

std::int64_t unix_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

class SystemProbes {
public:
  explicit SystemProbes(const SampleOptions &options)
      : disk_path_(options.disk_path), network_(options.interface_name) {}

  Result<MetricValue> read(Metric metric) {
    switch (metric) {
    case Metric::cpu:
      return cpu_.sample();
    case Metric::memory:
      return sample_memory();
    case Metric::load:
      return sample_load();
    case Metric::disk:
      return sample_disk(disk_path_);
    case Metric::battery:
      return sample_battery();
    case Metric::network:
      return network_.sample();
    case Metric::count:
      break;
    }
    return std::unexpected(ProbeError{ErrorCode::invalid_input});
  }

private:
  std::string disk_path_;
  CpuProbe cpu_;
  NetworkProbe network_;
};

} // namespace

void run_daemon(const DaemonOptions &options) {
  stop_requested = 0;
  const SignalHandler interrupt(SIGINT);
  const SignalHandler terminate(SIGTERM);
  SnapshotStore store(options.runtime_directory);
  SystemProbes probes(options.probes);
  Snapshot snapshot{};
  snapshot.instance_id = snapshot_instance_id();
  std::array<Clock::time_point, metric_count> next{};
  next.fill(Clock::now());
  while (stop_requested == 0) {
    bool changed = false;
    for (std::size_t index = 0; index < metric_count; ++index) {
      const auto start = Clock::now();
      if (start >= next[index]) {
        auto result = probes.read(static_cast<Metric>(index));
        const auto finished = Clock::now();
        auto &record = snapshot.metrics[index];
        record.max_age_ms = max_age_ms(options.cadences[index]);
        const auto duration =
            std::chrono::duration_cast<std::chrono::microseconds>(finished - start);
        record.record_attempt({record.attempt.sequence + 1, unix_ms(), duration.count()}, result);
        next[index] = finished + options.cadences[index];
        changed = true;
      }
    }
    if (changed) {
      ++snapshot.sequence;
      snapshot.captured_at_unix_ms = unix_ms();
      store.publish(render_snapshot(snapshot));
    }
    const auto wake = std::min(*std::min_element(next.begin(), next.end()),
                               Clock::now() + std::chrono::milliseconds(100));
    std::this_thread::sleep_until(wake);
  }
  store.remove_snapshot();
}
} // namespace statwell
