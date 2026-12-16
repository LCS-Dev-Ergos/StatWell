# Contributing to StatWell

For a bug report, include the StatWell version or commit, operating system, a minimal command or C++ example, and the expected and observed results. Replace machine-specific values with synthetic examples. Follow the [security reporting instructions](SECURITY.md) for suspected vulnerabilities.

## Develop a Change

Start with the [build requirements](README.md#build-and-take-a-sample) and [architecture overview](docs/Architecture-Overview.md). From the checkout root, build and run the Debug suite.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Add regression coverage in the [test directory](tests/) for the affected component. For example, run `ctest --preset debug -R '^sample_network$'` to exercise the network CLI contract. Use temporary runtime directories and synthetic package commands so tests leave personal services and package databases untouched.

Document public C++ declarations in the same change, including units, ownership and failure behavior. Keep the CLI help, [snapshot protocol](docs/Snapshot-Protocol.md) and examples consistent with observable changes.

## Verify and Submit

Run the [full check](docs/Verification.md#run-the-full-check) with the pinned formatter. For Python changes, run the [lint and type checks](docs/Verification.md#check-python-tests-and-tools). For public headers, run `mkdir -p builds && doxygen Doxyfile` and inspect the generated reference.

Keep each commit focused on one responsibility. In the pull request, explain the problem, the chosen behavior and any compatibility impact. List the checks you ran, the platforms covered and any gaps that need review.
