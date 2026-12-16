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
nix profile add --profile "$profile" .#statwell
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

## Configure Home Manager

The module is opt-in. Importing it alone leaves the package and service disabled. To manage the CLI and one user daemon together, pass the StatWell flake input to your home configuration and include the following module.

```nix
{ pkgs, ... }:
{
  imports = [ statwell.homeManagerModules.default ];
  services.statwell = {
    enable = true;
    package = statwell.packages.${pkgs.stdenv.hostPlatform.system}.default;
    cadences.cpu = 1000;
  };
}
```

Here `statwell` is the input in the enclosing flake's scope. Omit `package` to build with the Home Manager package set. Enabling the module adds the CLI to the user environment and declares a launch agent for the graphical login session on macOS or a systemd user service on Linux. Do not register the [standalone service](Architecture-Overview.md#user-service-templates) alongside it.

Set `networkInterface` to enable network readings. Use absolute paths for `diskPath`, `runtimeDir`, `homebrewBin` and `checkupdatesBin`. Readers using a custom runtime directory must select the same path. The default `providers` list is empty. Only enabled [package providers](Package-Providers.md) accept provider-specific cadences. Intervals range from 100 to 3600000 milliseconds and `packageTimeoutMs` ranges from 100 to 60000 milliseconds, with a default of 10000. Raise it if package checks [time out under launchd](Package-Providers.md#deadlines-and-cancellation).

Build and inspect the home generation before activating it. To stop managing the service, set `services.statwell.enable = false` and apply the updated home configuration.
