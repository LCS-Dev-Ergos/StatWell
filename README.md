# ![StatWell](assets/brand/statwell.svg)

StatWell exposes native CPU, memory, load, filesystem, battery and network readings through a C++23 library and a command-line tool on macOS and Linux.

## Build and Verify

Use CMake 3.25 or newer and a C++23 compiler and standard library that support `std::expected` with `and_then` and `transform`, `std::jthread` and `std::stop_token`. CMake checks these features at configuration time. CI uses Clang and clang-tidy from LLVM 20 on Ubuntu 24.04 and macOS 15, with libc++ 20 on Ubuntu.

For `./scripts/check`, install Ninja, Python 3.9 or newer, clang-tidy and the exact clang-format version in [tools/clang-format.version](tools/clang-format.version). Run the script from the checkout root to build, lint and run the tests.

To lint a single translation unit after configuration, run `./scripts/tidy -p build src/main.cpp` from the checkout root. Like `./scripts/check`, this reports header diagnostics under `include/statwell/` and `src/` in this checkout. Running clang-tidy directly uses a path pattern that can also match similarly named directories in dependencies.

CMake uses an installed nlohmann/json 3.12.0 package when available. Otherwise it downloads the matching release archive and verifies its SHA-256 digest. The public C++ headers are independent of this dependency.

```sh
build/statwell sample --metric load --format json
```

The version-1 sample includes a Unix-millisecond timestamp and the one-, five- and fifteen-minute load averages. Exit status 0 indicates a reading, 1 indicates a probe error and 2 indicates invalid arguments.

Use `--metric cpu` to sample utilization over two readings. The interval defaults to 200 ms and can be set with `--interval-ms` from 50 through 5000. User, system and total utilization are percentages.

Use `--metric memory` to read physical memory capacity, used and available bytes, and pressure. An unavailable pressure reading is reported as `unknown`.

Use `--metric disk` to read the capacity and available bytes of the filesystem containing `--disk-path PATH`. The default path is the home directory.

Use `--metric battery` to read internal battery percentage, charging state and external power. Systems without an internal battery report `unsupported`.

Use `--metric network --interface NAME` to read receive and transmit rates in bytes per second over the sampling interval.

## Homebrew Updates

Use `statwell sample --metric homebrew` to count outdated packages. Only explicit selection runs `brew outdated --json=v2`. Supply a trusted absolute path with `--homebrew-bin PATH` to override `/opt/homebrew/bin/brew`. The process inherits the working directory and environment except for `HOMEBREW_NO_AUTO_UPDATE=1`. This prevents a timed check from starting an automatic update. Counts reflect the available metadata, which may be stale. Set `--package-timeout-ms N` to limit collection to 100 through 60000 ms (default 10000 ms). Output is limited to 4 MiB. On SIGINT, SIGQUIT, SIGTERM or SIGHUP the CLI cancels the check and cleans up the process group before propagating the signal. Inherited ignored signals remain ignored.

The timestamp `captured_at_unix_ms` marks batch completion after the package check. In a mixed sample, system readings precede that check and can be older by its duration.

JSON and KV report `formulae`, `casks` and their sum `total`. Empty arrays give a successful zero count. A failed command or malformed response produces a metric error so other readings remain usable.

## Pacman Updates

Use `statwell sample --metric pacman` to count updates with `checkupdates --nocolor`. StatWell runs the checker only on explicit selection and never requests elevated privileges. Use `--checkupdates-bin PATH` to replace `/usr/bin/checkupdates` with a trusted absolute path.

The checker can access the network to synchronize its separate package database. The `total` field counts rows of the form `name current -> available`. Empty output with exit status 0 or 2 means zero updates. Malformed rows, nonempty output with status 2 and other command failures produce a metric error. The same interruption handling and 4 MiB limit apply to both package checks. When both are selected with `sample`, Homebrew runs first and each provider gets its own `--package-timeout-ms` deadline. The batch timestamp follows both checks.

## Selecting Metrics

With no selection, the CLI reads CPU, memory, load, disk and battery. Repeat `--metric` to select a set. Network sampling requires an explicit interface. CPU and network share a single measurement interval. Each selected metric carries its own status. The command succeeds when any selected metric succeeds, returns 1 when all selected probes fail or writing the sample fails and returns 2 for invalid arguments.

Use `--format kv` for line-oriented output. The first two lines are `schema.version=1` and `captured_at_unix_ms=N`, where N is the sample timestamp in Unix milliseconds. Selected metrics follow in CPU, memory, load, disk, battery, network, Homebrew and Pacman order. Each group starts with `NAME.status=ok` or `NAME.status=error`, followed by its value fields on success or by `NAME.error` and `NAME.native_code` on failure.

## One-Shot Snapshot

`statwell snapshot` emits a version-1 snapshot for all six system metrics. Use `--disk-path PATH` to select the filesystem and `--interface NAME` to supply the interface for network readings. Without an interface the network record carries an `invalid_input` error. Each one-shot invocation has a fresh instance identifier and publication sequence 1.

Each metric has its own attempt counter (`sequence`), completion time (`sampled_at_unix_ms`) and duration of the latest attempt (`sample_duration_us`). The duration excludes the wait between counter reads. A successful attempt sets `status` to `ok` and supplies a nested `value` and its timestamp (`value_at_unix_ms`). A failed one-shot reading sets `status` to `error`, supplies `error` and `native_code`, and leaves the value timestamp at zero.

The freshness limit (`max_age_ms`) is 6000 for CPU and network, 15000 for memory and load, 90000 for battery and 180000 for disk. One-shot records always set `refreshing` to false. Writing the complete snapshot succeeds with status 0 even when individual probes fail. A stream write error returns status 1. Invalid arguments exit with status 2 and empty standard output.

## Cached Snapshots

Use `statwell snapshot --cached-only` to read the current publisher's snapshot. Both modes return an active, validated version-1 document byte for byte. The publisher selects its disk and interface. The reader's `--disk-path` and `--interface` options apply only to direct sampling.

When no publication is active, cached-only mode exits with status 1 and empty stdout and stderr. The default mode samples directly. An unsafe runtime path or invalid active cache causes both modes to exit with status 3, empty stdout and a cache diagnostic on stderr. Use `--runtime-dir PATH` to select an isolated owner-only directory. A new publisher creates its directory with mode 0700 and removes temporary entries left by interrupted publications after acquiring ownership.

## Shared Daemon

Run `statwell daemon` in the foreground to serve multiple snapshot readers. Use the same `--runtime-dir PATH` for the daemon and its readers. Only one publisher can own a directory. Set `--disk-path PATH` and `--interface NAME` on the daemon to select the filesystem and network interface.

The daemon samples all six system metrics at startup. After each attempt it waits 2 seconds for CPU and network, 5 for memory and load, 30 for battery and 60 for disk before polling that metric again. Each publication advances the sequence within one daemon instance. A failed attempt records its error and retains the last successful value and timestamp, if any.

CPU and configured network rates initially report `status=error` with `error=unavailable` while the first readings establish their baselines. An active lease can outlast a stalled probe or a suspended daemon. Check that a value exists and compare its age (current Unix milliseconds minus `value_at_unix_ms`) with `max_age_ms` before using it. The status describes the last attempt.

Use `--cadence NAME=MS` with `daemon` or `snapshot` to override a metric period (100 to 3600000 milliseconds inclusive). Repeat the option for multiple metrics. The last setting for each metric wins. After a pause the daemon samples overdue metrics once and schedules the next attempt from completion. The maximum age is three times the period. For direct snapshots the override changes freshness metadata only. Cached snapshots retain the publisher's settings.

The daemon handles SIGINT, SIGTERM, SIGHUP and SIGQUIT by shutting down, removing its snapshot and returning status 0. Signals inherited as ignored remain ignored. Readers ignore the inactive cache after an abrupt exit. Startup or publication failure returns 1 with a diagnostic. Invalid arguments return 2.

## Background Package Checks

Package providers are disabled by default. Repeat `--provider homebrew` or `--provider pacman` on `statwell daemon` to enable either or both. Each runs in a separate worker, so system sampling continues during a slow check. Only one check per provider can run at a time. Shutdown cancels and joins the workers before removing the snapshot.

After success, Homebrew waits 15 minutes and Pacman waits one hour. Override a selected provider's period with `--cadence NAME=MS` in the same range as system metrics. Failed checks retry after 30, 60, 120 and then 300 seconds until a success resets the delay. The freshness limit remains three times the configured period.

A running check sets `refreshing` to true. Before the first completion the record has status `unavailable` and sequence 0. Each completion increments its sequence. An error preserves the previous successful counts and their timestamp.

For a direct `statwell snapshot`, selected providers run concurrently once. System sampling follows the package checks so that slow commands do not make those readings stale before delivery. An active publisher supplies its own provider selection unchanged. Neither a cache hit nor a `--cached-only` miss launches a check. Both commands accept `--homebrew-bin PATH`, `--checkupdates-bin PATH` and `--package-timeout-ms N` with the same deadlines as `sample`. Use trusted absolute paths.

## Refreshing a Provider

Run `statwell refresh --provider homebrew` or `statwell refresh --provider pacman` to queue a check on a running daemon that publishes that provider. If the daemon uses a custom runtime directory, pass the same `--runtime-dir PATH`. The client never launches a package command.

Exit status 0 with empty stdout means the request was queued or coalesced with an existing request. Check the provider sequence in `statwell snapshot --cached-only` for progress. A check already in flight can have one pending follow-up. Requests belong to one daemon instance and do not carry over after a restart. An absent daemon, disabled provider or queue error returns 1 with a diagnostic. Invalid arguments return 2.

The daemon reserves `refresh.<provider>.<instance>` in the runtime directory. At startup, the exclusive owner removes abandoned empty request files with generated instance names. Keep unrelated files outside this directory.

## SketchyBar Watch

On macOS, run `statwell watch --metric cpu --event statwell_cpu` in the foreground to register and trigger an event on SketchyBar. Subscribe a bar item with `sketchybar --subscribe ITEM statwell_cpu` after registration. Set `BAR_NAME` to select a service other than `sketchybar`. Event and bar names accept 1 to 64 ASCII letters, digits, underscores, dots or hyphens and cannot start with `--`.

Select one system metric or an enabled package provider. Use the same `--runtime-dir PATH` as the daemon for an isolated instance. Watch reads the live cache without starting a daemon or sampling directly. It waits for missing metrics, unreadable snapshots or an unavailable bar to recover. Invalid arguments and unsupported platforms return 2. Use `--help` for the command syntax.

Each trigger carries `instance_id`, `captured_at_unix_ms`, the metric's `sequence`, `status`, `sampled_at_unix_ms`, `value_at_unix_ms`, `max_age_ms` and `refreshing`. Value fields such as `total_percent` use the sample field names. Check `error` and `native_code` on failure, since the last successful value can still be present.

Watch sends changes in instance, metric sequence, refresh state or freshness. It allows one extra second for consumers using whole-second clocks before triggering on expiry. Compare the value timestamp with the current time and age limit in the subscriber. The status describes the attempt. When the daemon stops, watch waits silently for a new publication after reporting the outage. No expiry trigger follows shutdown, so subscribers that need to clear stale values must also check age on a timer. Registration repeats every 30 seconds to replay the current value for late subscribers. Failed sends retry with delays from 1 to 30 seconds. Delivery is best effort.

## Artwork

The [vector artwork](assets/brand/statwell.svg) contains the original mark and a wordmark drawn with paths. The macOS icon uses only the mark. Its 16 and 32 pixel standard representations use planar ARGB for native decoding. The remaining standard and high-resolution representations use PNG.

To regenerate the icon, run `python3 tools/render-brand.py assets/brand/statwell.svg assets/brand/statwell.icns`. The checked-in file was rendered with `rsvg-convert` from librsvg 2.63.4, Cairo 1.18.6 and ImageMagick 7.1.2-38. Building and testing StatWell does not require these rendering tools.

## License

StatWell is distributed under the [MIT License](LICENSE).
