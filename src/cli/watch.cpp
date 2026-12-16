//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/watch.cpp
 * @brief Watches cached metrics and delivers changes to SketchyBar on macOS.
 */
//===------------------------------------------------------------------------------------------===//

#include "watch.hpp"

#include "protocol/snapshot_store.hpp"
#include "sample_cli.hpp"
#include "watch/sketchybar_mach.hpp"
#include "watch/watch_state.hpp"

#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace statwell {
namespace {
constexpr std::string_view usage =
    "Usage: statwell watch --metric NAME --event NAME [--runtime-dir PATH]\n";

int invalid_arguments() {
  std::cerr << "statwell: invalid watch arguments (see --help)\n";
  return 2;
}

#if defined(__APPLE__)
std::int64_t unix_ms() noexcept {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

int run_watch(std::string_view runtime_directory, const WatchSelection& selection) {
  const char* configured_bar = std::getenv("BAR_NAME");
  const std::string_view bar = configured_bar != nullptr ? configured_bar : "sketchybar";
  if (!watch::valid_name(bar)) {
    return invalid_arguments();
  }

  watch::SketchyBarSender sender(bar);
  watch::DeliveryState delivery;
  const auto registration = watch::registration_arguments(selection.event);
  std::string last_diagnostic;
  const auto report = [&last_diagnostic](std::string_view message) {
    if (last_diagnostic != message) {
      std::cerr << "statwell watch: " << message << '\n';
      last_diagnostic = message;
    }
  };

  for (;;) {
    const auto now = watch::DeliveryState::Clock::now();
    if (delivery.registration_due(now)) {
      if (!sender.send(registration)) {
        report("Mach service unavailable; reconnecting");
        std::this_thread::sleep_for(delivery.disconnected());
        continue;
      }
      delivery.registered(now);
    }

    std::optional<CachedSnapshot> cached;
    try {
      cached = read_cached_snapshot(runtime_directory);
    } catch (const std::exception& error) {
      report(std::string("snapshot read failed: ") + error.what() + "; waiting for recovery");
      std::this_thread::sleep_for(std::chrono::seconds{2});
      continue;
    }
    if (!cached) {
      report("snapshot absent; waiting for publication");
      std::this_thread::sleep_for(std::chrono::seconds{2});
      continue;
    }

    auto event = watch::project_event(cached->decoded, selection, unix_ms());
    if (!event) {
      report("selected metric absent; waiting for publication");
      std::this_thread::sleep_for(std::chrono::seconds{2});
      continue;
    }
    if (delivery.trigger_due(event->identity)) {
      if (!sender.send(event->arguments)) {
        report("Mach delivery failed; reconnecting");
        std::this_thread::sleep_for(delivery.disconnected());
        continue;
      }
      delivery.delivered(std::move(event->identity));
      if (!last_diagnostic.empty()) {
        std::cerr << "statwell watch: delivery recovered\n";
        last_diagnostic.clear();
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{200});
  }
}
#endif
} // namespace

int cli::run_watch_command(int argc, char** argv) {
  std::string runtime_directory;
  WatchSelection selection;
  for (int index = 2; index < argc; ++index) {
    const std::string_view option = argv[index];
    if (option == "--help" || option == "-h") {
      std::cout << usage;
      return finish_output("help");
    }
    if (++index == argc) {
      return invalid_arguments();
    }
    const std::string_view value = argv[index];
    if (option == "--runtime-dir" && !value.empty()) {
      runtime_directory = value;
    } else if (option == "--metric") {
      selection.metric = value;
    } else if (option == "--event") {
      selection.event = value;
    } else {
      return invalid_arguments();
    }
  }
  if (!watch::valid_selection(selection)) {
    return invalid_arguments();
  }
  if (runtime_directory.empty()) {
    runtime_directory = default_runtime_directory();
  }
  // Retrying cannot repair a relative path, and a missing bar would hide the cause.
  if (!runtime_directory.starts_with('/')) {
    std::cerr << "statwell: runtime directory requires an absolute path\n";
    return 2;
  }
#if defined(__APPLE__)
  return run_watch(runtime_directory, selection);
#else
  std::cerr << "statwell: SketchyBar Mach watch is available on macOS only\n";
  return 2;
#endif
}
} // namespace statwell
