//===------------------------------------------------------------------------------------------===//
/**
 * @file src/daemon/daemon_packages.cpp
 * @brief Runs background provider checks and collects results, retries and refreshes.
 */
//===------------------------------------------------------------------------------------------===//

#include "daemon_packages.hpp"

#include <algorithm>
#include <cerrno>
#include <new>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace statwell {
namespace {
using Clock = std::chrono::steady_clock;

std::int64_t unix_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}
} // namespace

std::chrono::seconds package_retry_delay(unsigned int failures) noexcept {
  constexpr std::array delays{std::chrono::seconds(30), std::chrono::seconds(60),
                              std::chrono::seconds(120), std::chrono::seconds(300)};
  return delays[std::clamp(failures, 1U, static_cast<unsigned int>(delays.size())) - 1U];
}

DaemonPackages::DaemonPackages(PackageDaemonOptions options) : options_(std::move(options)) {
  for (const auto provider : package_providers) {
    const auto index = provider_index(provider);
    const auto cadence = options_.cadences[index];
    if (options_.enabled[index] &&
        (cadence < std::chrono::milliseconds(100) || cadence > std::chrono::hours(1))) {
      throw std::invalid_argument("provider cadence is outside 100 to 3600000 milliseconds");
    }
  }
}

DaemonPackages::~DaemonPackages() {
  for (auto& job : jobs_) {
    job.worker.request_stop();
  }
}

void DaemonPackages::attach(Snapshot& snapshot) const {
  for (const auto provider : package_providers) {
    const auto index = provider_index(provider);
    if (options_.enabled[index]) {
      snapshot.package_metrics[index].emplace().max_age_ms = max_age_ms(options_.cadences[index]);
    }
  }
}

bool DaemonPackages::collect_started(Snapshot& snapshot) {
  if (stopped_) {
    return false;
  }
  bool pending = false;
  for (const auto provider : package_providers) {
    if (auto& metric = snapshot.package_metrics[provider_index(provider)]) {
      (void)poll(provider, *metric);
      pending |= metric->refreshing;
    }
  }
  return pending;
}

bool DaemonPackages::request(PackageProvider provider) noexcept {
  const auto index = provider_index(provider);
  if (stopped_ || !options_.enabled[index]) {
    return false;
  }
  jobs_[index].requested = true;
  return true;
}

bool DaemonPackages::tick(Snapshot& snapshot, Clock::time_point now) {
  if (stopped_) {
    return false;
  }
  bool changed = false;
  for (const auto provider : package_providers) {
    const auto index = provider_index(provider);
    auto& metric = snapshot.package_metrics[index];
    if (!metric) {
      continue;
    }
    changed |= poll(provider, *metric);
    const auto& job = jobs_[index];
    if (!job.worker.joinable() && (job.requested || now >= job.next)) {
      start(provider, *metric);
      changed = true;
    }
  }
  return changed;
}

void DaemonPackages::stop() {
  stopped_ = true;
  for (auto& job : jobs_) {
    job.worker.request_stop();
  }
  for (auto& job : jobs_) {
    if (job.worker.joinable()) {
      job.worker.join();
    }
  }
}

Result<PackageCounts> DaemonPackages::probe(PackageProvider provider,
                                            const std::stop_token& stop) const {
  if (provider == PackageProvider::homebrew) {
    return sample_homebrew(options_.homebrew_bin, options_.timeout, stop)
        .transform([](const HomebrewSample& value) {
          return PackageCounts{value.total, PackageCounts::Breakdown{value.formulae, value.casks}};
        });
  }
  return sample_pacman(options_.pacman_bin, options_.timeout, stop)
      .transform(
          [](const PacmanSample& value) { return PackageCounts{value.total, std::nullopt}; });
}

void DaemonPackages::start(PackageProvider provider, PackageSnapshotMetric& metric) {
  auto& job = jobs_[provider_index(provider)];
  job.requested = false;
  const auto launch_started = Clock::now();
  const auto launch_failed = [&](int native_code) {
    const auto finished = Clock::now();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(finished - launch_started).count();
    finish(provider, metric,
           {std::unexpected(ProbeError{ErrorCode::system_failure, native_code}), finished,
            unix_ms(), elapsed});
  };
  try {
    job.worker = std::jthread([this, provider, &job](const std::stop_token& stop) {
      const auto began = Clock::now();
      auto result = [&]() -> Result<PackageCounts> {
        try {
          return probe(provider, stop);
        } catch (const std::bad_alloc&) {
          return std::unexpected(ProbeError{ErrorCode::system_failure, ENOMEM});
        } catch (...) {
          return std::unexpected(ProbeError{ErrorCode::system_failure});
        }
      }();
      const auto finished = Clock::now();
      const auto duration =
          std::chrono::duration_cast<std::chrono::microseconds>(finished - began).count();
      const std::lock_guard guard(job.mutex);
      job.completed = Completion{std::move(result), finished, unix_ms(), duration};
    });
    metric.refreshing = true;
  } catch (const std::system_error& error) {
    launch_failed(error.code().value());
  } catch (const std::bad_alloc&) {
    launch_failed(ENOMEM);
  }
}

bool DaemonPackages::poll(PackageProvider provider, PackageSnapshotMetric& metric) {
  auto& job = jobs_[provider_index(provider)];
  std::optional<Completion> completed;
  {
    const std::lock_guard guard(job.mutex);
    completed = std::exchange(job.completed, std::nullopt);
  }
  if (!completed) {
    return false;
  }
  if (job.worker.joinable()) {
    job.worker.join();
  }
  finish(provider, metric, std::move(*completed));
  return true;
}

void DaemonPackages::finish(PackageProvider provider, PackageSnapshotMetric& metric,
                            Completion completed) {
  const auto index = provider_index(provider);
  auto& job = jobs_[index];
  metric.record_attempt(
      {metric.attempt.sequence + 1, completed.completed_at_unix_ms, completed.duration_us},
      completed.result);
  if (completed.result) {
    job.failures = 0;
    job.next = completed.finished + options_.cadences[index];
  } else {
    job.failures = std::min(job.failures + 1U, 4U);
    job.next = completed.finished + package_retry_delay(job.failures);
  }
}
} // namespace statwell
