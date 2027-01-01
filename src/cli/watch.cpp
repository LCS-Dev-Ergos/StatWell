//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/watch.cpp
 * @brief Watches cached metrics and delivers changes to SketchyBar on macOS.
 */
//===------------------------------------------------------------------------------------------===//

#include "watch.hpp"

#include "protocol/resume.hpp"
#include "protocol/snapshot_store.hpp"
#include "sample_cli.hpp"
#include "watch/sketchybar_mach.hpp"
#include "watch/snapshot_wait.hpp"
#include "watch/watch_state.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace statwell {
namespace {
constexpr std::string_view usage = "Usage: statwell watch --metric NAME --event NAME [--metric "
                                   "NAME --event NAME ...] [--runtime-dir PATH]\n";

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

int run_watch(std::string_view runtime_directory, const std::vector<WatchSelection>& selections) {
  const char* configured_bar = std::getenv("BAR_NAME");
  const std::string_view bar = configured_bar != nullptr ? configured_bar : "sketchybar";
  if (!watch::valid_name(bar)) {
    return invalid_arguments();
  }

  watch::SketchyBarSender sender(bar);
  detail::ResumeDetector resume;
  SnapshotReader reader;
  watch::SnapshotWait changes;
  watch::DeliveryState delivery;
  std::set<std::string_view> missing;
  std::string last_diagnostic;
  const auto report = [&last_diagnostic](std::string_view message) {
    if (last_diagnostic != message) {
      std::cerr << "statwell watch: " << message << '\n';
      last_diagnostic = message;
    }
  };

  for (;;) {
    const auto now = watch::DeliveryState::Clock::now();
    if (resume.resumed() || delivery.registration_due(now)) {
      if (!std::ranges::all_of(selections, [&](const auto& selection) {
            return sender.send(watch::registration_arguments(selection.event));
          })) {
        report("Mach service unavailable; reconnecting");
        std::this_thread::sleep_for(delivery.disconnected());
        continue;
      }
      delivery.registered(now);
    }

    detail::RuntimeFd observed;
    const DecodedSnapshot* cached = nullptr;
    try {
      cached = reader.read(runtime_directory, &observed);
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

    const auto sampled = watch::DeliveryState::Clock::now();
    const auto timestamp = unix_ms();
    auto deadline = delivery.next_registration();
    bool sent = false;
    bool failed = false;
    for (const auto& selection : selections) {
      auto event = watch::project_event(*cached, selection, timestamp);
      if (!event) {
        if (missing.insert(selection.metric).second) {
          std::cerr << "statwell watch: selected metric absent; waiting for publication ("
                    << selection.metric << ")\n";
        }
        continue;
      }
      deadline = std::min(deadline, sampled + event->recheck_after);
      if (missing.erase(selection.metric) != 0) {
        std::cerr << "statwell watch: metric available (" << selection.metric << ")\n";
      }
      if (!delivery.trigger_due(selection.event, event->identity)) {
        continue;
      }
      if (!sender.send(event->arguments)) {
        failed = true;
        break;
      }
      delivery.delivered(selection.event, std::move(event->identity));
      sent = true;
    }
    if (failed) {
      observed = detail::RuntimeFd{};
      report("Mach delivery failed; reconnecting");
      std::this_thread::sleep_for(delivery.disconnected());
      continue;
    }
    if (sent) {
      delivery.completed();
    }
    if (!last_diagnostic.empty() && sent) {
      std::cerr << "statwell watch: delivery recovered\n";
      last_diagnostic.clear();
    }
    if (missing.size() == selections.size()) {
      observed = detail::RuntimeFd{};
      std::this_thread::sleep_for(std::chrono::seconds{2});
    } else {
      changes.wait(observed.get(), deadline);
    }
  }
}
#endif
} // namespace

int cli::run_watch_command(int argc, char** argv) {
  std::string runtime_directory;
  std::vector<WatchSelection> selections;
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
    } else if (option == "--metric" && !value.empty() && selection.metric.empty()) {
      selection.metric = value;
    } else if (option == "--event" && !value.empty() && selection.event.empty()) {
      selection.event = value;
    } else {
      return invalid_arguments();
    }
    if (!selection.metric.empty() && !selection.event.empty()) {
      if (!watch::valid_selection(selection) ||
          std::ranges::any_of(selections, [&](const auto& prior) {
            return prior.metric == selection.metric || prior.event == selection.event;
          })) {
        return invalid_arguments();
      }
      selections.push_back(selection);
      selection = {};
    }
  }
  if (selections.empty() || !selection.metric.empty() || !selection.event.empty()) {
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
  return run_watch(runtime_directory, selections);
#else
  std::cerr << "statwell: SketchyBar Mach watch is available on macOS only\n";
  return 2;
#endif
}
} // namespace statwell
