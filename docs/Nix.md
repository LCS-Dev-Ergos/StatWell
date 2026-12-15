# StatWell with Nix

The flake supports Apple Silicon macOS (`aarch64-darwin`) and x86-64 Linux (`x86_64-linux`). Run these commands from a Git checkout with the Nix command and flakes enabled.

## Build and Install

```sh
nix build .#statwell --no-link --print-out-paths
nix run .#statwell -- --version
```

The default package and `statwell` are the same derivation. The build requires the exact nlohmann/json package through CMake. It cannot fall back to downloading sources during compilation. The output includes the CLI, [CMake package](Architecture-Overview.md#install-statwell) and [inactive service files](Architecture-Overview.md#user-service-templates).

For a separate installation, choose an unused profile and invoke the binary by its full path.

```sh
profile="${XDG_STATE_HOME:-$HOME/.local/state}/nix/profiles/statwell"
mkdir -p "$(dirname "$profile")"
nix profile install --profile "$profile" .#statwell
"$profile/bin/statwell" sample --metric load
```

This leaves the default profile and running services unchanged. To remove the package, inspect `nix profile list --profile "$profile"` and run `nix profile remove --profile "$profile" statwell` using the listed name.

## Develop and Verify

Use a fresh build directory when changing toolchains. The default development shell and `ci` share LLVM 23, CMake, Ninja, GNU Make, Python and the package's JSON dependency.

```sh
nix develop -c make check
nix flake check
nix flake check --all-systems --no-build
```

The first command runs the [full verification suite](Verification.md#run-the-full-check). The second builds the checks for the native system. The last evaluates both platforms without building them.

## Use the Overlay

With a flake input named `statwell`, use `statwell.packages.${system}.default` directly or add `statwell.overlays.default` to the overlays passed to nixpkgs and use `pkgs.statwell`. An overlay uses the caller's package set, which must supply the [required toolchain and JSON version](../README.md#build-and-take-a-sample).
