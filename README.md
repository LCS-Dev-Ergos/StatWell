# StatWell

StatWell exposes system load averages through a C++23 library and a command-line tool on macOS and Linux.

## Build and Verify

Use CMake 3.25 or newer, Ninja, a compiler and standard library with C++23 `std::expected`, Python 3.9 or newer, clang-format and clang-tidy. Run `./scripts/check` from the checkout root to build, lint and run the native CLI contract.

```sh
build/statwell sample --metric load --format json
```

The version-1 sample includes a Unix-millisecond timestamp and the one-, five- and fifteen-minute load averages. Exit status 0 indicates a reading, 1 indicates a probe error and 2 indicates invalid arguments.

Use `--metric cpu` to sample utilization over two readings. The interval defaults to 200 ms and can be set with `--interval-ms` from 50 through 5000. User, system and total utilization are percentages.

Use `--metric memory` to read physical memory capacity, used and available bytes, and pressure. An unavailable pressure reading is reported as `unknown`.

Use `--metric disk` to read the capacity and available bytes of the filesystem containing `--disk-path PATH`. The default path is the home directory.

Use `--metric battery` to read internal battery percentage, charging state and external power. Systems without an internal battery report `unsupported`.

Use `--metric network --interface NAME` to read receive and transmit rates in bytes per second over the sampling interval.
