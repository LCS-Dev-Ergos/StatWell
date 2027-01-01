# Verify StatWell

After [building StatWell](../README.md#build-and-take-a-sample), run the tests from the checkout root.

```sh
ctest --preset debug
```

The [test tree](../tests/) groups probe contracts under `core/`, snapshot
encoding and storage under `protocol/`, publisher and refresh behavior under
`daemon/`, and event delivery under `watch/`. The `cli/` directory covers the
sample command. The `assets/`, `install/` and `tooling/` directories check the
icon, installed package and development tools.

## Check Python Tests and Tools

Run `ruff check tests tools`, `ruff format --check tests tools` and `mypy` from
the repository root. The [project settings](../pyproject.toml) target Python 3.9
syntax in Ruff and keep standard-library unittest assertions. Run mypy for
both supported platforms with `mypy --platform darwin` and `mypy --platform linux`.
The [Ubuntu CI job](../.github/workflows/check.yml) runs all four checks with
pinned Ruff and mypy versions. To reproduce them, install the same versions
in a Python 3.12 virtual environment. CTest does not require either tool.

## Build Profiles

Run each command from the checkout root. Use the same preset name to configure, build and test. Each preset uses Ninja, enables tests and writes its own `compile_commands.json`.

| Preset | Build Directory | Use |
| --- | --- | --- |
| `debug` | `builds/debug/` | Development and static analysis |
| `release` | `builds/release/` | Optimized binaries and timing comparisons |
| `relwithdebinfo` | `builds/relwithdebinfo/` | Optimized binaries with debug information |
| `asan-ubsan` | `builds/asan-ubsan/` | Debug with memory access and undefined behavior checks |
| `tsan` | `builds/tsan/` | Debug with data race detection |

```sh
cmake --preset relwithdebinfo
cmake --build --preset relwithdebinfo
ctest --preset relwithdebinfo
```

List the available profiles with `cmake --list-presets=all`. To migrate from `build/`, configure a fresh preset and update any editor or script paths. Leave old caches in place until you have checked their contents. CMake caches contain absolute paths.

Presets use the compiler that CMake finds, or the one named by `CXX` during the first configuration. Give each additional compiler its own directory. This example uses GCC on Linux.

```sh
cmake --preset debug -B builds/gcc-debug -DCMAKE_CXX_COMPILER=g++
cmake --build builds/gcc-debug
ctest --test-dir builds/gcc-debug --output-on-failure --no-tests=error
```

CI builds with Clang only, so run the whole suite when you use GCC.

For a separate build without tests or Python, use `cmake -S . -B builds/minimal -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF` followed by `cmake --build builds/minimal`.

## Make Shortcuts

The optional [Makefile](../Makefile) runs the same presets. Use `make configure` to generate the Debug compilation database, `make` to configure and build, or `make test` to build and run the suite. Set `PROFILE` to any preset in the table, for example `make test PROFILE=asan-ubsan`.

Use `make help` for the target list. The following shortcuts work from the checkout root.

| Command | Effect |
| --- | --- |
| `make compdb` | Configure and link the selected compilation database at the root. Replaces an existing symlink and refuses to overwrite a regular file. |
| `make run ARGS="--metric memory --format kv"` | Build and run `statwell sample`. The default selects load. Python splits quoted arguments without invoking a shell. |
| `make format-check` | Check all C++ sources and headers with the pinned formatter. |
| `make format` | Apply that formatter in place to the same files. |
| `make tidy` | Build the selected profile, test header filtering and analyze every translation unit. |
| `make nix-build` | Build the [Nix package](Nix.md) without a result symlink. |
| `make clean` | Clean the configured profile's build outputs. Keep its configuration and all other profiles. |

`make check` always runs the [full Debug check](#run-the-full-check) used by CI, regardless of `PROFILE`.

## Work in VS Code

Open the checkout root and install the [recommended extensions](../.vscode/extensions.json). Make, CMake, Ninja, clangd and the compiler must be on the editor's path. Use a clangd version matching [the formatter pin](../tools/clang-format.version) for consistent manual formatting. Format on save is off.

Run **StatWell: Configure Debug** once to generate `builds/debug/compile_commands.json`. Restart clangd if it opened files before the database existed. [Workspace settings](../.vscode/settings.json) keep clangd on Debug even when you select another preset in CMake Tools.

The default [build and test tasks](../.vscode/tasks.json) use Debug. The sanitizer tasks build or test each instrumented profile separately. **StatWell: Check** runs the full local check used by CI.

[CodeLLDB launches](../.vscode/launch.json) build their targets first. **StatWell: Sample** takes a CPU and memory sample. **StatWell: Sampling Tests** runs the sampling contract executable. Each foreground daemon uses `builds/<profile>/runtime` in the checkout, which must meet the [runtime directory requirements](Snapshot-Protocol.md#runtime-directory-and-cache). Pass the same absolute directory to a snapshot reader. The sanitizer launches use the same runtime options as their test presets.

## Run the Sanitizers

Use a compiler and standard library with the corresponding sanitizer runtime. Configure and run each suite separately. The test presets stop an affected process on its first sanitizer error and print failing test output.

```sh
cmake --preset asan-ubsan
cmake --build --preset asan-ubsan
ctest --preset asan-ubsan

cmake --preset tsan
cmake --build --preset tsan
ctest --preset tsan
```

The [sanitizer configuration](../cmake/Sanitizers.cmake) checks compiler instrumentation macros and links a probe against the selected runtime. A driver that silently drops address or thread instrumentation fails this check. A successful configuration does not guarantee that the host can run it. Check test output for runtime initialization failures. Leak detection depends on the platform and runtime. The presets do not force it on.

For custom build trees, set `STATWELL_SANITIZER` to `none` (the default), `asan-ubsan` or `tsan`. Use a separate directory for each mode and avoid adding sanitizer flags through the environment. The ordinary profiles select `none` explicitly.

## Run the Full Check

Use a clean build directory when changing compilers or standard libraries. The [CI workflow](../.github/workflows/check.yml) uses LLVM 20 on macOS and Ubuntu, with libc++ on Linux. The formatter has its own version in [tools/clang-format.version](../tools/clang-format.version). With the compiler, Ninja and clang-tidy on your path, you can install the formatter in an isolated environment.

```sh
python3 -m venv builds/format-env
. builds/format-env/bin/activate
python3 -m pip install --only-binary=:all: "clang-format==$(cat tools/clang-format.version)"
./scripts/check
```

[The check script](../scripts/check) verifies the formatter version, enables tests and builds Debug with Ninja, checks formatting, tests the header filter, runs clang-tidy and invokes CTest. Formatting covers all `.cpp` and `.hpp` files under `include/statwell/`, `src/` and `tests/`, including nested directories. The analysis runs on every `.cpp` file under `src/` and `tests/`. Verification fails if CTest finds no tests. The [header filter test](../tests/tooling/tidy_headers.py) and [package check](../tests/install/installed_package.py) run separately from the main CTest suite. The latter checks the staged service command and the macOS icon, moves the temporary installation and builds a separate consumer against the installed core and CLI.

For a focused analysis after configuring the build, run `./scripts/tidy -p builds/debug src/cli/main.cpp`. The wrapper limits header diagnostics to the checkout's `include/statwell/` and `src/` trees. Plain clang-tidy and editors use the fallback in [.clang-tidy](../.clang-tidy), which can also match similarly named directories in dependencies. If clang-tidy 20 suppresses header diagnostics when invoked from the checkout root, use `./scripts/tidy` or pass `--config-file=.clang-tidy` explicitly.

## Investigate a Failure

Use `ctest --preset debug -N` to list tests. For example, isolate the checks that read the running system.

```sh
ctest --preset debug -R '^sample_(battery|cpu|disk|load|memory|network)$'
```

The tests check capacities and valid ranges. To compare live values, take native readings immediately before and after the sample.

- **CPU.** Sample with a long interval such as `--interval-ms 2000`. On macOS, call `host_processor_info` with `PROCESSOR_CPU_LOAD_INFO` at both ends of the interval and sum the tick deltas across processors. On Linux, use the first line of `/proc/stat`, counting I/O wait and steal as idle time.
- **Load.** The [load test](../tests/cli/sample_load.py) compares averages only when the host readings before and after the command agree.
- **Disk.** Compare total bytes with `f_blocks × f_frsize` from `statvfs` on the same path. Available space uses `f_bavail` and can change between calls.
- **Memory.** Compare total bytes with `hw.memsize` on macOS or `MemTotal` in Linux's `/proc/meminfo` multiplied by 1024. For used bytes on macOS, add `Anonymous pages`, `Pages wired down` and `Pages occupied by compressor` from `vm_stat`. Subtract `Pages purgeable` and multiply by the page size. On Linux, compute `(MemTotal - MemAvailable) * 1024`.
- **Network.** Use the loopback interface (`lo0` on macOS or `lo` on Linux). A quiet interval can produce a valid zero rate. With steady loopback traffic, compare against byte counter deltas from `netstat -ibn` on macOS or `/proc/net/dev` on Linux.
- **Battery.** Compare the percentage, charging state and power source with `pmset -g batt` on macOS or `/sys/class/power_supply` on Linux.

| Area | Start With | What to Inspect |
| --- | --- | --- |
| Batch output | `sample_contract`, `sample_selection`, `sample_kv` | Selection, shared intervals, field order and partial failures. |
| [Snapshots](Snapshot-Protocol.md) | `snapshot_contract`, `snapshot_decode`, `snapshot_store`, `cached_snapshot_cli` | Validation, retained values, lease ownership and cache misses. |
| Scheduling | `daemon_cli`, `cadence_cli`, `resume`, `resume_cli` | Startup, refresh intervals, sleep detection and shutdown. |
| [Providers](Package-Providers.md) | `package_process`, `sample_packages`, `daemon_provider_cli`, `refresh_cli` | Output limits, cancellation, background checks and coalescing. |
| [SketchyBar](SketchyBar-Integration.md) | `watch_state`, `watch_cli` | Projection, freshness deadlines, vnode wakeups, polling fallback, replay and partial Mach delivery. |

The provider tests use synthetic commands. The macOS transport tests use a test receiver. Validate live package metadata or visible bar updates separately in an environment where those operations are intended.

## Compare Performance

Build the revisions under comparison separately with the same compiler, dependencies and optimization settings.

```sh
cmake --preset release
cmake --build --preset release --target statwell
```

1. Record the revision, OS, architecture, toolchain, selected metrics, intervals and provider settings. Use a fresh private runtime directory per run as in the [snapshot examples](Snapshot-Protocol.md#cli-examples).
2. Measure direct sampling and cached reads separately. For the latter, wait for an initial successful reading, then time 30 `snapshot --cached-only` calls against the same daemon. Record failures separately and compare median and tail latency across runs.
3. For a sustained workload, observe the daemon for 60 seconds with a fixed number of clients. For watchers, compare zero, one and several processes, since each one reads the publication independently. Record CPU time, peak resident memory and changes in metric sequences. Check value ages against `max_age_ms` so repeated reads of a stalled publication cannot masquerade as fresh results.
4. Stop the test daemon and verify that a cached-only read returns 1 with empty output. Remove only the runtime directory created for the run.

## Check a Release Candidate

Run the full check on a clean checkout of the same revision on both macOS and Linux. Record the compiler and library versions, test counts and any skipped platform checks. Repeat the [first sample](../README.md#build-and-take-a-sample) with the Release binary and validate a direct snapshot and a cached snapshot against the [protocol](Snapshot-Protocol.md). Check that a second publisher cannot take over an active runtime directory. After shutdown, confirm that a new publisher starts with a different instance ID.

To rehearse an upgrade and rollback, run the old, new and old builds in turn as foreground daemons on one temporary runtime directory. Stop each daemon with SIGTERM before starting the next. A cached-only read should return 1 between runs, and each run should publish a new instance ID. Record the revision of each build. Two builds of the same revision do not test a version change.

Before distributing a build, check that it includes the [license](../LICENSE) and [third-party notices](../Third-Party-Notices.txt) and that its runtime dependencies are available on the target system. Report any live integrations that remain untested.

## Generate the C++ API Reference

From the checkout root, run `mkdir -p builds` and then `doxygen Doxyfile`. Open
`builds/doxygen/html/index.html` to browse the public headers or use
`builds/doxygen/xml/index.xml` for automated inspection. The configuration excludes
implementation details and fails on documentation warnings, including missing
parameter and return descriptions. The macOS CI job installs Doxygen with
Homebrew and checks that both generated indexes are nonempty. Building StatWell
does not require Doxygen.

## Verify System Resume

Run a daemon with a valid network interface and record a cached snapshot
immediately before putting the host to sleep. On macOS, subscribe to two
watch events before sleep. After waking, check that the daemon retains its
`instance_id`, disk and battery sequences advance without a catch-up burst,
and CPU and network return to `ok` after a fresh sampling interval. Confirm
both subscriptions receive events again. An initial unavailable rate is expected.
The `resume` test simulates clock offsets. The `resume_cli` fixture links a test
clock into the CLI to exercise recovery without sleeping. SIGSTOP
exercises scheduling delays and cannot reproduce hardware sleep.
