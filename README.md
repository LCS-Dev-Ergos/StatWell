# StatWell

StatWell exposes system load averages through a C++23 library and a command-line tool on macOS and Linux.

## Build and Verify

Use CMake 3.25 or newer, Ninja, a compiler and standard library with C++23 `std::expected`, Python 3.9 or newer, clang-format and clang-tidy. Run `./scripts/check` from the checkout root to build, lint and run the native CLI contract.

```sh
build/statwell sample --metric load --format json
```

The version-1 sample includes a Unix-millisecond timestamp and the one-, five- and fifteen-minute load averages. Exit status 0 indicates a reading, 1 indicates a probe error and 2 indicates invalid arguments.
