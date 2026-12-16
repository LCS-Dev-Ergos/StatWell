# ![StatWell](assets/brand/statwell.svg)

StatWell is a C++23 library and command-line tool for reading system metrics on macOS and Linux. A script can take a single sample. Several clients can share one foreground daemon and read its latest snapshot without repeating the probes.

## Build and Take a Sample

Use CMake 3.25 or newer, Ninja, Python 3.9 or newer for the tests, and a C++23 toolchain with thread support. The project builds with Clang or GCC on macOS and Linux. CMake checks for `std::jthread`, `std::stop_token` and the `and_then` and `transform` operations on `std::expected`.

Run these commands from the checkout root. CMake looks for nlohmann/json 3.12.0 and otherwise downloads the release archive and verifies its SHA-256 digest.

```sh
cmake --preset debug
cmake --build --preset debug
./builds/debug/statwell sample --metric load
```

The default output is JSON. This example shows a successful load sample.

```json
{
  "schema_version": 1,
  "captured_at_unix_ms": 1735689600000,
  "metrics": {
    "load": {
      "status": "ok",
      "one_minute": 0.62,
      "five_minutes": 0.71,
      "fifteen_minutes": 0.84
    }
  }
}
```

Run `ctest --preset debug` to test the build. See [Build Profiles](docs/Verification.md#build-profiles) for other configurations and compilers and [Verification](docs/Verification.md) for the full check.

See [Install StatWell](docs/Architecture-Overview.md#install-statwell) to install the CLI and link the core library from a separate CMake project.

The [user service templates](docs/Architecture-Overview.md#user-service-templates) support launchd on macOS and systemd on Linux. Installation leaves both inactive.

Use the [Nix flake](docs/Nix.md) for a packaged installation or a development shell.

## Choose a Command

| Task | Command | Behavior |
| --- | --- | --- |
| Read selected metrics now | `sample` | Collects a fresh batch and writes JSON or key-value lines. |
| Read a complete document | [`snapshot`](docs/Snapshot-Protocol.md) | Uses the active publication or samples directly when none exists. Add `--cached-only` to prevent direct sampling. |
| Share readings across clients | [`daemon`](docs/Snapshot-Protocol.md) | Runs in the foreground and publishes each metric on its own schedule. |
| Request a package check | [`refresh`](docs/Package-Providers.md) | Queues work for a provider enabled by the running daemon. |
| Send metric changes to a bar | [`watch`](docs/SketchyBar-Integration.md) | On macOS, forwards one or more published metrics to SketchyBar. |

Use `./builds/debug/statwell --help` for option syntax. For the C++ API and build targets, see the [architecture overview](docs/Architecture-Overview.md).

## Select Metrics

With no arguments, StatWell samples CPU, memory, load, disk and battery. The first `--metric` replaces that selection. Repeat the option to add metrics. Duplicate names produce one reading.

```sh
./builds/debug/statwell sample --metric cpu --metric memory --interval-ms 500
./builds/debug/statwell sample --metric disk --disk-path . --format kv
```

| Metric | Reading |
| --- | --- |
| `cpu` | User, system and total CPU utilization in percent. |
| `memory` | Total, used and available physical bytes. Pressure can be `unknown` even when the byte counts are valid. |
| `load` | System load averages over one, five and fifteen minutes. |
| `disk` | Total and available bytes on the filesystem containing `--disk-path`. The default is the home directory, falling back to `/` when `HOME` is unset or empty. |
| `battery` | Charge percentage, charging state and external power. A system without an internal battery reports `unsupported`. |
| `network` | Receive and transmit rates in bytes per second. Select `--metric network` and supply `--interface NAME`. |
| `homebrew`, `pacman` | Update counts from [optional external commands](docs/Package-Providers.md). Neither runs by default. |

CPU and network share one interval between counter reads. The default is 200 ms. Set `--interval-ms` to a value from 50 through 5000. For a loopback sample, use `lo0` on macOS or `lo` on Linux.

## Read the Result

**Check each metric's status.** A sample exits with 0 if at least one selected metric succeeds and output is written. For example, a load reading can succeed even when a disk path is invalid. Exit 1 indicates that all readings failed or the command could not complete, including a reported write error. This also applies to `--help` and `--version`. Invalid arguments return 2.

When a pipeline reader closes early, the default `SIGPIPE` action can terminate StatWell before it reports a write error. If the process inherits an ignored `SIGPIPE`, a failed write returns 1 with a diagnostic on stderr.

JSON places each metric's fields directly under `metrics.NAME`. A failure carries `status: "error"`, an `error` category and a `native_code`. Zero means no native diagnostic was supplied.

For line-oriented consumers, `--format kv` starts with `schema.version=1` and `captured_at_unix_ms=N`, where N is the batch completion time in Unix milliseconds. Metrics follow in table order, with Homebrew before Pacman. Each group starts with `NAME.status=ok` followed by value fields, or `NAME.status=error` followed by `NAME.error` and `NAME.native_code`.

A [snapshot](docs/Snapshot-Protocol.md) has a different shape. It separates the outcome of the latest attempt from the last successful value. Check the value timestamp and freshness limit before displaying a cached reading.

## Artwork

The [vector artwork](assets/brand/statwell.svg) contains the original mark and a wordmark drawn with paths. The macOS icon uses only the mark. Its 16 and 32 pixel standard representations use planar ARGB for native decoding. The remaining standard and high-resolution representations use PNG.

To regenerate the icon, run `python3 tools/render-brand.py assets/brand/statwell.svg assets/brand/statwell.icns`. The checked-in file was rendered with `rsvg-convert` from librsvg 2.63.4, Cairo 1.18.6 and ImageMagick 7.1.2-38. Building and testing StatWell does not require these rendering tools.

## Contributing

See the [contribution guide](CONTRIBUTING.md) for development and testing instructions,
the [security policy](SECURITY.md) for private reporting guidance and the
[changelog](CHANGELOG.md) for release notes.

## License

StatWell is distributed under the [MIT License](LICENSE). The core library and CLI also include components listed in the [third-party notices](Third-Party-Notices.txt).
