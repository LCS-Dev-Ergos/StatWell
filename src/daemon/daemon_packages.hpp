//===------------------------------------------------------------------------------------------===//
/**
 * @file src/daemon/daemon_packages.hpp
 * @brief Declares the daemon scheduler and completion state for package providers.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "protocol/package_provider.hpp"
#include "protocol/snapshot.hpp"
#include "statwell/packages.hpp"

#include <mutex>
#include <thread>

namespace statwell {
/// Return the capped retry delay for a consecutive failure count.
[[nodiscard]] std::chrono::seconds package_retry_delay(unsigned int failures) noexcept;

/// Single-owner scheduler. Workers only publish completions under their job mutex.
/// Use one attached snapshot on the owning thread until shutdown.
class DaemonPackages {
public:
  /// Own the configuration and reject invalid enabled periods.
  explicit DaemonPackages(PackageDaemonOptions options);
  /// Cancel all outstanding work and join the workers.
  ~DaemonPackages();
  DaemonPackages(const DaemonPackages&) = delete;
  DaemonPackages& operator=(const DaemonPackages&) = delete;

  /// Initialize enabled records in a fresh snapshot before the first tick.
  void attach(Snapshot& snapshot) const;
  /// Apply completed attempts without scheduling more. Return true while work remains.
  [[nodiscard]] bool collect_started(Snapshot& snapshot);
  /// Collect results and start due jobs. Return true if publication is needed.
  [[nodiscard]] bool tick(Snapshot& snapshot, std::chrono::steady_clock::time_point now);
  /// Coalesce requests for an enabled provider, including while its worker is busy.
  /// Return false after shutdown or when the provider is disabled.
  [[nodiscard]] bool request(PackageProvider provider) noexcept;
  /// Permanently disable scheduling, cancel all jobs and join before returning.
  void stop();

private:
  struct Completion {
    Result<PackageCounts> result;
    std::chrono::steady_clock::time_point finished;
    std::int64_t completed_at_unix_ms;
    std::int64_t duration_us;
  };

  struct Job {
    std::chrono::steady_clock::time_point next{};
    unsigned int failures{};
    bool requested{};
    std::mutex mutex;
    std::optional<Completion> completed;
    std::jthread worker;
  };

  [[nodiscard]] Result<PackageCounts> probe(PackageProvider provider,
                                            const std::stop_token& stop) const;
  void start(PackageProvider provider, PackageSnapshotMetric& metric);
  [[nodiscard]] bool poll(PackageProvider provider, PackageSnapshotMetric& metric);
  void finish(PackageProvider provider, PackageSnapshotMetric& metric, Completion completed);

  PackageDaemonOptions options_;
  std::array<Job, package_providers.size()> jobs_;
  bool stopped_{};
};
} // namespace statwell
