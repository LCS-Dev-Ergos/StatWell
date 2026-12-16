//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/daemon/provider_refresh.cpp
 * @brief Verifies refresh file lifecycle, daemon instance matching and coalescing.
 */
//===------------------------------------------------------------------------------------------===//

#include "daemon/provider_refresh.hpp"

#include "daemon/daemon_packages.hpp"
#include "protocol/snapshot_store.hpp"

#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using statwell::PackageProvider;
using namespace std::chrono_literals;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

template <class Operation> void expect_rejected(const Operation& operation, std::string_view what) {
  try {
    operation();
  } catch (const std::runtime_error&) {
    return;
  }
  throw std::runtime_error(std::string(what));
}

class Fixture {
public:
  Fixture() {
    std::string prefix = "/tmp/statwell-refresh.XXXXXX";
    const auto* created = ::mkdtemp(prefix.data());
    expect(created != nullptr, "Could not create refresh fixture");
    root = created;
  }

  Fixture(const Fixture&) = delete;
  Fixture& operator=(const Fixture&) = delete;

  ~Fixture() {
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }

  fs::path root;
};

statwell::Snapshot sample_snapshot() {
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  return statwell::make_oneshot_snapshot({now.count(), {}});
}

void check_refresh_files(const fs::path& root) {
  const auto runtime = root / "refresh";
  const auto path = runtime.string();
  expect_rejected([&] { statwell::request_provider_refresh(path, PackageProvider::homebrew); },
                  "An idle runtime acknowledged refresh");
  expect(!fs::exists(runtime), "Refresh does not create missing runtime directories");

  std::string prior_instance;
  {
    statwell::SnapshotStore store(path);
    auto snapshot = sample_snapshot();
    snapshot.package_metrics[statwell::provider_index(PackageProvider::homebrew)]
        .emplace()
        .max_age_ms = 2'700'000;
    store.publish(statwell::render_snapshot(snapshot));
    prior_instance = snapshot.instance_id;
    expect_rejected([&] { statwell::request_provider_refresh(path, PackageProvider::pacman); },
                    "A disabled provider acknowledged refresh");
    statwell::request_provider_refresh(path, PackageProvider::homebrew);
    statwell::request_provider_refresh(path, PackageProvider::homebrew);
    expect(statwell::consume_provider_refresh(store.directory_fd(), PackageProvider::homebrew,
                                              prior_instance) &&
               !statwell::consume_provider_refresh(store.directory_fd(), PackageProvider::homebrew,
                                                   prior_instance),
           "Duplicate requests are acknowledged as one queued refresh");

    const auto request = runtime / ("refresh.homebrew." + prior_instance);
    expect(::mkfifo(request.c_str(), 0600) == 0, "Could not create a request FIFO fixture");
    expect_rejected([&] { statwell::request_provider_refresh(path, PackageProvider::homebrew); },
                    "A malformed existing request was acknowledged");
    expect_rejected(
        [&] {
          (void)statwell::consume_provider_refresh(store.directory_fd(), PackageProvider::homebrew,
                                                   prior_instance);
        },
        "A malformed queued request was consumed");
    fs::remove(request);
    std::ofstream(request).put('x');
    expect(::chmod(request.c_str(), 0600) == 0, "Could not set request permissions");
    expect_rejected([&] { statwell::request_provider_refresh(path, PackageProvider::homebrew); },
                    "A nonempty request was acknowledged");
    fs::remove(request);
    fs::create_symlink(runtime / "snapshot.json", request);
    expect_rejected([&] { statwell::request_provider_refresh(path, PackageProvider::homebrew); },
                    "A request followed a symlink");
    fs::remove(request);
    expect_rejected(
        [&] {
          (void)statwell::consume_provider_refresh(store.directory_fd(), PackageProvider::homebrew,
                                                   "../invalid");
        },
        "An unsafe instance ID was accepted");
    auto pinned = statwell::pin_cached_snapshot(path);
    if (!pinned || !pinned->active()) {
      throw std::runtime_error("A live publication was not pinned");
    }

    statwell::request_provider_refresh(path, PackageProvider::homebrew);
    store.remove_snapshot();
    expect(!pinned->active(), "A removed publication remained active");
    expect_rejected([&] { statwell::request_provider_refresh(path, PackageProvider::homebrew); },
                    "A shutting-down owner accepted a refresh without a published snapshot");
  }

  const auto unrelated = runtime / "refresh.homebrew.notes";
  const auto nonempty = runtime / "refresh.pacman.a-b-c";
  const auto alias = runtime / "refresh.homebrew.1-2-3";
  std::ofstream(unrelated).close();
  std::ofstream(nonempty).put('x');
  expect(::chmod(unrelated.c_str(), 0600) == 0 && ::chmod(nonempty.c_str(), 0600) == 0,
         "Could not set fixture permissions");
  fs::create_symlink(unrelated, alias);
  statwell::SnapshotStore successor(path);
  expect(!fs::exists(runtime / ("refresh.homebrew." + prior_instance)),
         "The successor left an abandoned request");
  expect(fs::exists(unrelated) && fs::file_size(nonempty) == 1 && fs::is_symlink(alias),
         "Startup removed an unrelated entry");
  auto snapshot = sample_snapshot();
  snapshot.package_metrics[statwell::provider_index(PackageProvider::homebrew)]
      .emplace()
      .max_age_ms = 2'700'000;
  successor.publish(statwell::render_snapshot(snapshot));
  expect(prior_instance != snapshot.instance_id &&
             !statwell::consume_provider_refresh(successor.directory_fd(),
                                                 PackageProvider::homebrew, snapshot.instance_id),
         "A new daemon generation cannot consume an older generation's request");
  statwell::request_provider_refresh(path, PackageProvider::homebrew);
  expect(statwell::consume_provider_refresh(successor.directory_fd(), PackageProvider::homebrew,
                                            snapshot.instance_id),
         "The successor can acknowledge and consume a refresh of its own");
}

void check_pending_coalescence(const fs::path& root) {
  using Clock = std::chrono::steady_clock;
  const auto script = root / "brew-wait";
  {
    std::ofstream out(script);
    out << R"fixture(#!/bin/sh
d="${0%/*}"
printf '%s\n' run >> "$d/runs"
while ! test -f "$d/release"; do sleep 0.02; done
printf '%s\n' '{"formulae":[],"casks":[]}'
)fixture";
  }
  expect(::chmod(script.c_str(), 0700) == 0, "Could not activate synthetic provider");
  statwell::PackageDaemonOptions options;
  options.enabled[statwell::provider_index(PackageProvider::homebrew)] = true;
  options.homebrew_bin = script.string();
  auto snapshot = sample_snapshot();
  statwell::DaemonPackages providers(options);
  providers.attach(snapshot);
  const auto path = (root / "pending").string();
  statwell::SnapshotStore store(path);
  expect(providers.tick(snapshot, Clock::now()), "The first check starts asynchronously");
  store.publish(statwell::render_snapshot(snapshot));

  statwell::request_provider_refresh(path, PackageProvider::homebrew);
  statwell::request_provider_refresh(path, PackageProvider::homebrew);
  expect(statwell::consume_provider_refresh(store.directory_fd(), PackageProvider::homebrew,
                                            snapshot.instance_id) &&
             providers.request(PackageProvider::homebrew),
         "Acknowledged requests coalesce before reaching the active worker");
  expect(!providers.tick(snapshot, Clock::now()) && providers.request(PackageProvider::homebrew),
         "The pending check serializes later refreshes");
  std::ofstream(root / "release").put('\n');

  const auto deadline = Clock::now() + 3s;
  const auto index = statwell::provider_index(PackageProvider::homebrew);
  const auto& selected = snapshot.package_metrics[index];
  if (!selected) {
    throw std::runtime_error("The enabled provider lacks a snapshot record");
  }
  const auto& record = *selected;
  while (record.attempt.sequence < 2) {
    expect(Clock::now() < deadline, "The coalesced follow-up did not complete");
    (void)providers.tick(snapshot, Clock::now());
    std::this_thread::sleep_for(5ms);
  }
  expect(!providers.tick(snapshot, Clock::now()) && !record.refreshing && record.value &&
             record.attempt.sequence == 2,
         "Only one follow-up starts after a pending check");
  std::ifstream runs(root / "runs");
  std::string line;
  unsigned int count = 0;
  while (std::getline(runs, line)) {
    ++count;
  }
  expect(count == 2, "Exactly two subprocesses ran");
}
} // namespace

int main() try {
  const Fixture fixture;
  check_refresh_files(fixture.root);
  check_pending_coalescence(fixture.root);
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
