#include "daemon.hpp"

#include "cadence.hpp"
#include "daemon_packages.hpp"
#include "foreground_signals.hpp"
#include "snapshot.hpp"
#include "snapshot_store.hpp"

#include <algorithm>
#include <atomic>
#include <thread>

namespace statwell {
namespace {
using Clock = std::chrono::steady_clock;
std::atomic<int> stop_requested{};
static_assert(std::atomic<int>::is_always_lock_free);

extern "C" void request_stop(int) noexcept { stop_requested = 1; }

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
  const ForegroundSignals signals(request_stop);
  SnapshotStore store(options.runtime_directory);
  SystemProbes probes(options.probes);
  Snapshot snapshot{};
  snapshot.instance_id = snapshot_instance_id();
  DaemonPackages packages(options.packages);
  packages.attach(snapshot);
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
    if (stop_requested != 0) {
      break;
    }
    changed |= packages.tick(snapshot, Clock::now());
    if (changed) {
      ++snapshot.sequence;
      snapshot.captured_at_unix_ms = unix_ms();
      store.publish(render_snapshot(snapshot));
    }
    const auto wake = std::min(*std::min_element(next.begin(), next.end()),
                               Clock::now() + std::chrono::milliseconds(100));
    std::this_thread::sleep_until(wake);
  }
  packages.stop();
  store.remove_snapshot();
}
} // namespace statwell
