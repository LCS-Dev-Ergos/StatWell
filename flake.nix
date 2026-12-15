{
  description = "StatWell system probes and command-line tools";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  inputs.home-manager = {
    url = "github:nix-community/home-manager";
    inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs =
    {
      self,
      nixpkgs,
      home-manager,
    }:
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

      homeManagerModules.default = import ./nix/home-manager.nix;

      checks = eachSystem (
        system:
        {
          inherit (self.packages.${system}) statwell;
        }
        // import ./nix/module-check.nix {
          inherit home-manager;
          pkgs = nixpkgs.legacyPackages.${system};
          module = self.homeManagerModules.default;
        }
      );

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
