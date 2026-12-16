//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/daemon/daemon_packages.cpp
 * @brief Verifies provider scheduling, snapshot updates and shutdown cancellation.
 */
//===------------------------------------------------------------------------------------------===//

#include "daemon/daemon_packages.hpp"
#include "daemon/daemon.hpp"

#include "protocol/snapshot_decode.hpp"
#include "protocol/snapshot_store.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using statwell::PackageProvider;
using namespace std::chrono_literals;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

class Fixture {
public:
  Fixture() {
    std::string prefix = "/tmp/statwell-providers.XXXXXX";
    const auto* created = ::mkdtemp(prefix.data());
    expect(created != nullptr, "Could not create package daemon test fixture");
    root = created;
  }

  Fixture(const Fixture&) = delete;
  Fixture& operator=(const Fixture&) = delete;

  ~Fixture() {
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }

  fs::path script(const fs::path& name, std::string_view text) const {
    const auto file = root / name;
    {
      std::ofstream out(file);
      out << "#!/bin/sh\n" << text;
      expect(static_cast<bool>(out), "Could not write synthetic provider executable");
    }
    expect(::chmod(file.c_str(), 0700) == 0, "Could not activate synthetic provider executable");
    return file;
  }

  fs::path root;
};

template <class Predicate> void wait_for(const Predicate& condition) {
  const auto deadline = Clock::now() + 3s;
  while (!condition()) {
    expect(Clock::now() < deadline, "Provider test timed out");
    std::this_thread::sleep_for(5ms);
  }
}

statwell::Snapshot sample_snapshot() {
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  return statwell::make_oneshot_snapshot({now.count(), {}});
}

void check_provider_states(const Fixture& fixture) {
  const auto executable = fixture.script("brew-states", R"fixture(
marker="${0%/*}/brew-state-marker"
if test -f "$marker"; then
  rm "$marker"
  exit 12
fi
: > "$marker"
printf '%s\n' '{"formulae":[{}],"casks":[{}]}'
)fixture");
  auto snapshot = sample_snapshot();
  statwell::PackageDaemonOptions options;
  options.enabled[statwell::provider_index(PackageProvider::homebrew)] = true;
  options.cadences[statwell::provider_index(PackageProvider::homebrew)] = 10min;
  options.homebrew_bin = executable.string();
  statwell::DaemonPackages providers(options);
  providers.attach(snapshot);

  auto& selected = snapshot.package_metrics[statwell::provider_index(PackageProvider::homebrew)];
  if (!selected) {
    throw std::runtime_error("The enabled provider lacks a snapshot record");
  }
  const auto& record = *selected;
  expect(!record.refreshing && record.attempt.sequence == 0 && record.max_age_ms == 1'800'000 &&
             !snapshot.package_metrics[statwell::provider_index(PackageProvider::pacman)],
         "Enabling one provider initializes only its own cadence and state");
  expect(providers.tick(snapshot, Clock::now()) && record.refreshing &&
             record.attempt.sequence == 0,
         "A running worker publishes refreshing before it completes");
  const auto pending = statwell::decode_snapshot(statwell::render_snapshot(snapshot));
  expect(pending && pending->metrics.at("homebrew").refreshing,
         "Snapshot JSON retains pending state while no value exists");

  wait_for([&] {
    (void)providers.tick(snapshot, Clock::now());
    return record.attempt.sequence == 1;
  });
  const auto completed = record.value_at_unix_ms;
  expect(record.value && record.value->total == 2 && !record.error && completed > 0 &&
             !record.refreshing,
         "A background success stores the value and completion timestamp");
  expect(!providers.tick(snapshot, Clock::now()), "The configured cadence suppresses extra work");
  expect(!providers.request(PackageProvider::pacman), "A disabled provider declines refresh");
  expect(providers.request(PackageProvider::homebrew) &&
             providers.request(PackageProvider::homebrew) && providers.tick(snapshot, Clock::now()),
         "Duplicate refreshes schedule one immediate retry");
  wait_for([&] {
    (void)providers.tick(snapshot, Clock::now());
    return record.attempt.sequence == 2;
  });
  expect(record.error && record.error->native_code == 12 && record.value &&
             record.value->total == 2 && record.value_at_unix_ms == completed && !record.refreshing,
         "A failed refresh retains its previous value and diagnostic");
  expect(!providers.tick(snapshot, Clock::now()), "A failure waits for its retry delay");
  const auto stale = statwell::decode_snapshot(statwell::render_snapshot(snapshot));
  expect(stale && stale->metrics.at("homebrew").error && stale->metrics.at("homebrew").value,
         "Stale package values round-trip alongside their latest failure");
  expect(!providers.tick(snapshot, Clock::now() + 15s), "Retry must wait for backoff");
  expect(providers.tick(snapshot, Clock::now() + 31s), "Retry must start after backoff");
  wait_for([&] { return !providers.collect_started(snapshot); });
  expect(record.attempt.sequence == 3 && !record.error && record.value &&
             !providers.tick(snapshot, Clock::now() + 5min),
         "Recovery clears the error and restores the configured cadence");
}

void check_shutdown(const Fixture& fixture) {
  const auto executable = fixture.script("pacman-waits", R"fixture(
printf '%s\n' "$$" > "${0%/*}/worker.pid"
exec /bin/sleep 20
)fixture");
  auto snapshot = sample_snapshot();
  statwell::PackageDaemonOptions options;
  options.enabled[statwell::provider_index(PackageProvider::pacman)] = true;
  options.pacman_bin = executable.string();
  options.timeout = 20s;
  statwell::DaemonPackages providers(options);
  providers.attach(snapshot);
  expect(providers.tick(snapshot, Clock::now()), "The cancellable provider did not start");
  const auto pid_file = fixture.root / "worker.pid";
  pid_t worker{};
  wait_for([&] {
    std::ifstream input(pid_file);
    return static_cast<bool>(input >> worker) && worker > 0;
  });
  const auto started = Clock::now();
  providers.stop();
  expect(Clock::now() - started < 2s && ::kill(worker, 0) == -1 && errno == ESRCH,
         "Stopping providers interrupts and reaps a running subprocess");
  expect(!providers.request(PackageProvider::pacman) && !providers.tick(snapshot, Clock::now()),
         "Shutdown prevents another worker from starting");
}

void check_oneshot_providers(const Fixture& fixture) {
  const auto pacman = fixture.script("pacman-once", "printf '%s\n' 'fixture 1 -> 2'\n");
  const auto brew = fixture.script("brew-once", "exit 17\n");
  statwell::PackageDaemonOptions providers;
  providers.enabled.fill(true);
  providers.pacman_bin = pacman.string();
  providers.homebrew_bin = brew.string();
  providers.cadences[statwell::provider_index(PackageProvider::pacman)] = 40min;
  statwell::SampleOptions options;
  options.interval = statwell::min_sample_interval;
  auto cadences = statwell::default_cadences;
  cadences[statwell::metric_index(statwell::Metric::load)] = 700ms;
  statwell::DaemonPackages checks(providers);
  auto snapshot = statwell::make_oneshot_snapshot(statwell::sample(options), cadences);
  checks.attach(snapshot);
  expect(checks.tick(snapshot, Clock::now()), "One-shot providers did not start");
  wait_for([&] { return !checks.collect_started(snapshot); });
  const auto decoded = statwell::decode_snapshot(statwell::render_snapshot(snapshot));
  expect(decoded && decoded->metrics.at("load").max_age_ms == 2'100,
         "One-shot package snapshots retain system cadence overrides");
  const auto& homebrew = decoded->metrics.at("homebrew");
  const auto& checkupdates = decoded->metrics.at("pacman");
  const auto* counts =
      checkupdates.value ? std::get_if<statwell::PackageCounts>(&*checkupdates.value) : nullptr;
  expect(homebrew.attempt.sequence == 1 && homebrew.attempt.duration_us > 0 && homebrew.error &&
             homebrew.error->native_code == 17 && !homebrew.refreshing &&
             checkupdates.attempt.sequence == 1 && checkupdates.attempt.duration_us > 0 &&
             checkupdates.max_age_ms == 7'200'000 && !checkupdates.refreshing &&
             counts != nullptr && counts->total == 1,
         "Opted-in providers each complete one timed attempt with independent error state");
}

class DaemonChild {
public:
  explicit DaemonChild(const statwell::DaemonOptions& options) : pid_(::fork()) {
    expect(pid_ >= 0, "Could not fork daemon test process");
    if (pid_ == 0) {
      try {
        statwell::run_daemon(options);
        ::_exit(EXIT_SUCCESS);
      } catch (...) {
        ::_exit(EXIT_FAILURE);
      }
    }
  }

  DaemonChild(const DaemonChild&) = delete;
  DaemonChild& operator=(const DaemonChild&) = delete;

  ~DaemonChild() {
    if (pid_ > 0) {
      ::kill(pid_, SIGKILL);
      while (::waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {
      }
    }
  }

  void stop() {
    expect(::kill(pid_, SIGTERM) == 0, "Could not stop the synthetic daemon");
    int status{};
    wait_for([&] {
      const auto waited = ::waitpid(pid_, &status, WNOHANG);
      if (waited == pid_) {
        pid_ = -1;
        return true;
      }
      expect(waited >= 0 || errno == EINTR, "Could not wait for the synthetic daemon");
      return false;
    });
    expect(WIFEXITED(status) && WEXITSTATUS(status) == 0,
           "The synthetic daemon did not exit cleanly");
  }

private:
  pid_t pid_;
};

void check_daemon_sampling(const Fixture& fixture) {
  const auto executable = fixture.script("pacman-daemon-waits", R"fixture(
printf '%s\n' "$$" > "${0%/*}/daemon-worker.pid"
exec /bin/sleep 20
)fixture");
  statwell::DaemonOptions options;
  options.runtime_directory = (fixture.root / "daemon").string();
  options.cadences[statwell::metric_index(statwell::Metric::cpu)] = 100ms;
  options.packages.enabled[statwell::provider_index(PackageProvider::pacman)] = true;
  options.packages.pacman_bin = executable.string();
  options.packages.timeout = 20s;
  DaemonChild daemon(options);
  wait_for([&] {
    const auto cached = statwell::read_cached_snapshot(options.runtime_directory);
    return cached && cached->decoded.metrics.at("cpu").attempt.sequence >= 3 &&
           cached->decoded.metrics.at("pacman").refreshing;
  });
  const auto pid_file = fixture.root / "daemon-worker.pid";
  pid_t worker{};
  wait_for([&] {
    std::ifstream input(pid_file);
    return static_cast<bool>(input >> worker) && worker > 0;
  });
  daemon.stop();
  expect(::kill(worker, 0) == -1 && errno == ESRCH &&
             !statwell::read_cached_snapshot(options.runtime_directory),
         "Daemon shutdown cancels the worker and removes the active snapshot");
}
} // namespace

int main() try {
  expect(statwell::package_retry_delay(1) == 30s && statwell::package_retry_delay(2) == 60s &&
             statwell::package_retry_delay(3) == 120s && statwell::package_retry_delay(4) == 300s &&
             statwell::package_retry_delay(8) == 300s,
         "Package retry delay follows the capped schedule");
  const Fixture fixture;
  check_provider_states(fixture);
  check_shutdown(fixture);
  check_oneshot_providers(fixture);
  check_daemon_sampling(fixture);
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
