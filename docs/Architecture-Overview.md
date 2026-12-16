# StatWell Architecture

Use the [command line](../README.md) to collect readings from a script. Link the core library when a C++ application needs typed results or owns the sampling schedule. A long-running client can instead read a [snapshot](Snapshot-Protocol.md) from a shared publisher.

## Follow a Reading

Consider two clients that both display network throughput. Running `sample` twice makes each client read the interface counters, wait and read them again. A daemon can retain one baseline and publish a single rate that both clients reuse.

For a valid `snapshot` request, the cache result determines whether StatWell runs probes. Only a cache miss permits direct sampling.

```mermaid
flowchart TD
    Request["statwell snapshot"] --> Cache{"Cache result"}
    Cache -->|Valid publication| Serve["Write the published snapshot to stdout"]
    Cache -->|Unsafe path or invalid data| Error["Report the cache error and exit 3"]
    Cache -->|No publication| Mode{"--cached-only?"}
    Mode -->|Yes| Miss["Exit 1 with empty stdout"]
    Mode -->|No| Sample["Sample locally and write the result to stdout"]
```

| Path | Who measures | What the client receives |
| --- | --- | --- |
| `sample` | The calling process measures the selected metrics. CPU and network share the interval between reads. | A JSON or KV batch with one result per selected metric. |
| Direct `snapshot` | When no active publication exists, the reader can collect a complete snapshot itself. | A new instance with per-metric timestamps and freshness limits. |
| `daemon` → `snapshot --cached-only` | One publisher holds the runtime lease and updates metrics as they become due. | The validated publication, or a cache miss. The reader never runs probes. |
| `daemon` → `watch` | The watcher reads the publication and projects each selected metric into a [SketchyBar event](SketchyBar-Integration.md). | Change notifications on macOS, with periodic replay. |

The distinction matters on failure. A sample reports the error for that invocation. A publisher can keep a previous value while reporting a newer failed attempt. Clients that need a usable value must also check its age. An active publisher can stall.

Native system probes run on the daemon's sampling thread. A slow native operation can delay other system readings. [Package checks](Package-Providers.md) run on separate workers. Workers return completions to the scheduler, which updates the snapshot and publishes it. A refresh request asks the owning daemon to run a check.

## Install StatWell

Build from the checkout root and choose a writable prefix. This example keeps the installation under the build directory.

```sh
cmake --preset release
cmake --build --preset release
cmake --install builds/release --prefix "$PWD/builds/stage"
"$PWD/builds/stage/bin/statwell" --version
```

The standalone install includes the CLI, static library, public headers, MIT license and CMake package files. Use relative GNUInstallDirs destinations to keep the prefix relocatable. When embedding StatWell with `add_subdirectory`, the parent owns installation.

## User Service Templates

Installation places a service file under `share/statwell/services/` by default. It leaves service registration and startup to the user. Both templates run `statwell daemon` in the foreground with the default [runtime directory](Snapshot-Protocol.md#runtime-directory-and-cache). Neither enables package providers. Stop any existing publisher for that directory before starting another.

| Platform | Installed File | Behavior When Loaded |
| --- | --- | --- |
| macOS | `dev.lcs.statwell.plist` | The per-user launch agent starts on load. `KeepAlive` requests a restart even after a clean exit. `ProcessType` is `Background`. |
| Linux | `statwell.service` | The systemd user unit restarts after a failure with a two-second delay. Its install target is `default.target`. |

The files contain the absolute executable path for the installation prefix. Staging with `DESTDIR` keeps the staging root out of the command. If the prefix changes, reinstall with `cmake --install` and the new `--prefix` before using the service file. The CMake package itself remains relocatable.

A running daemon keeps using the old build after you replace the files. To upgrade or roll back, install the chosen build, restart the service and check that `statwell snapshot --cached-only` reports a new `instance_id`.

On macOS, validate the plist with `plutil -lint`. The original icon is installed separately as `share/statwell/statwell.icns`. On Linux, run `systemd-analyze --user verify` on the unit at its final location. Both checks accept a file path and leave the service inactive.

For a staged installation, remove only the staging directory you created. If you registered a personal copy separately, unload the launch agent from the GUI domain or stop and disable the systemd user unit before removing that copy. Reload the systemd user manager after removing a unit.

## Use the Core Library

The [public headers](../include/statwell/) expose individual probes, stateful counter readers and system batches. A `Result<T>` is a `std::expected<T, ProbeError>`. Check it before accessing the value. The error category is portable. The optional native code depends on the operation and platform.

Create the following two files in a separate directory. Use a C++23 toolchain compatible with the installed library. The package resolves Threads and carries the macOS framework links. Consumers do not need nlohmann/json. The imported executable `StatWell::statwell` is also available for custom commands.

**CMakeLists.txt**

```cmake
cmake_minimum_required(VERSION 3.25)
project(LoadReader LANGUAGES CXX)

find_package(StatWell CONFIG REQUIRED)
add_executable(load_reader main.cpp)
target_link_libraries(load_reader PRIVATE StatWell::statwell_core)
```

**main.cpp**

```cpp
#include <statwell/load.hpp>

#include <iostream>

int main() {
  const auto load = statwell::sample_load();
  if (!load) {
    std::cerr << statwell::error_name(load.error().code) << '\n';
    return 1;
  }
  std::cout << load->one_minute << '\n';
}
```

Run from the consumer directory, substituting the absolute installation prefix.

```sh
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=/path/to/prefix
cmake --build build --target load_reader
./build/load_reader
```

To build from source instead, place the checkout in a subdirectory named `StatWell` and replace `find_package` with `add_subdirectory(StatWell EXCLUDE_FROM_ALL)`. This requires the [build dependencies](../README.md#build-and-take-a-sample). StatWell leaves the compilation database settings under the control of the parent and skips its own tests and Python lookup by default. To include the StatWell tests in a parent suite, call `include(CTest)` in the parent, enable `BUILD_TESTING` and `STATWELL_BUILD_TESTS`, and omit `EXCLUDE_FROM_ALL` so the test binaries are built. Standalone builds use `BUILD_TESTING` alone.

For several system metrics, use [`sample(SampleOptions)`](../include/statwell/sample.hpp) and inspect each reading independently. The batch owns its results. The [package probes](../include/statwell/packages.hpp) are separate synchronous operations.

For continuous CPU or network sampling, keep a [CpuProbe](../include/statwell/cpu.hpp) or [NetworkProbe](../include/statwell/network.hpp) across reads. Serialize calls on each instance. The first successful counter read establishes a baseline and produces `unavailable`. A valid interval with no network traffic produces a zero rate.

## Build Targets and Ownership

The [CMake target definitions](../CMakeLists.txt) establish the dependency boundaries. Each arrow points from a target to a StatWell library it links directly. External dependencies are omitted.

```mermaid
flowchart TD
    CLI["statwell"] --> Daemon["statwell_daemon"]
    CLI --> Watch["statwell_watch"]
    Daemon --> Protocol["statwell_protocol"]
    Watch --> Protocol
    Protocol --> Core["statwell_core"]
```

| Target | Responsibility | Source entry points |
| --- | --- | --- |
| `statwell_core` | Native probes, system batches, package parsers and controlled execution of external commands. | [Sampling](../src/core/sample.cpp), [providers](../src/core/packages.cpp), [process runner](../src/core/package_process.cpp) |
| `statwell_protocol` | Encode and validate snapshots, resolve runtime directories and publish through atomic replacement. | [Encoder](../src/protocol/snapshot.cpp), [decoder](../src/protocol/snapshot_decode.cpp), [store](../src/protocol/snapshot_store.cpp) |
| `statwell_daemon` | Schedule native readings, coordinate provider workers and consume refresh requests. | [Publisher](../src/daemon/daemon.cpp), [workers](../src/daemon/daemon_packages.cpp), [refresh](../src/daemon/provider_refresh.cpp) |
| `statwell_watch` | Track delivery state and encode messages for the macOS transport. | [Projection](../src/watch/watch_state.cpp), [transport](../src/watch/sketchybar_mach.cpp) |
| `statwell` | Parse commands, select direct or cached execution, report errors and write output. | [Dispatch](../src/cli/main.cpp), [sampling CLI](../src/cli/sample_cli.cpp), [watch loop](../src/cli/watch.cpp) |

The serializers and event projection share [metric field definitions](../src/protocol/metric_fields.hpp). A field change can affect several consumers. Check the sample, snapshot and watch contracts together using the [verification guide](Verification.md). JSON parser types stay out of public headers.
