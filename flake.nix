{
  description = "StatWell system probes and command-line tools";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  outputs =
    { self, nixpkgs }:
    let
      eachSystem = nixpkgs.lib.genAttrs [
        "aarch64-darwin"
        "x86_64-linux"
      ];
    in
    {
      overlays.default = final: _: {
        statwell = final.callPackage ./nix/package.nix { };
      };

      packages = eachSystem (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          statwell = pkgs.callPackage ./nix/package.nix { };
        in
        {
          inherit statwell;
          default = statwell;
        }
      );

      checks = eachSystem (system: {
        inherit (self.packages.${system}) statwell;
      });

      devShells = eachSystem (
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          llvm = pkgs.llvmPackages_23;
          shell = (pkgs.mkShell.override { stdenv = llvm.libcxxStdenv; }) {
            inputsFrom = [ self.packages.${system}.statwell ];
            packages = [
              llvm.clang-tools
              pkgs.gnumake
              pkgs.python3
            ];
          };
        in
        {
          default = shell;
          ci = shell;
        }
      );

      formatter = eachSystem (system: nixpkgs.legacyPackages.${system}.nixfmt);
    };
}
