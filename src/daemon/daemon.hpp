//===------------------------------------------------------------------------------------------===//
/**
 * @file src/daemon/daemon.hpp
 * @brief Declares foreground publisher configuration and lifecycle.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "protocol/cadence.hpp"
#include "protocol/package_provider.hpp"

#include <string>

namespace statwell {
struct DaemonOptions {
  SampleOptions probes;
  std::string runtime_directory;
  Cadences cadences{default_cadences};
  PackageDaemonOptions packages{};
};

/// Run one foreground publisher until SIGINT, SIGTERM, SIGHUP or SIGQUIT, then remove its snapshot.
/// Inherited ignored signals remain ignored.
/// Call once on the main thread. The process signal handlers are restored on exit.
/// Enabled providers run on independent workers, cancelled and joined before cleanup.
/// All metrics run on their own schedules. Only disk_path and interface_name are
/// used from probes. Lease, signal setup and publication failures throw.
void run_daemon(const DaemonOptions& options);
} // namespace statwell
