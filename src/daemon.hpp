#pragma once

#include "cadence.hpp"

#include <string>

namespace statwell {
struct DaemonOptions {
  SampleOptions probes;
  std::string runtime_directory;
  Cadences cadences{default_cadences};
};

/// Run one foreground publisher until SIGINT or SIGTERM, then remove its snapshot.
/// Call once on the main thread. The process signal handlers are restored on exit.
/// All metrics run on their own schedules. Only disk_path and interface_name are
/// used from probes. Lease, signal setup and publication failures throw.
void run_daemon(const DaemonOptions &options);
} // namespace statwell
