{
  lib,
  stdenv,
  cmake,
  ninja,
  nlohmann_json,
}:
stdenv.mkDerivation (finalAttrs: {
  pname = "statwell";
  version = "0.1.0";
  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ../CMakeLists.txt
      ../LICENSE
      ../Third-Party-Notices.txt
      ../assets/brand/statwell.icns
      ../cmake
      ../include
      ../services
      ../src
    ];
  };

  nativeBuildInputs = [
    cmake
    ninja
  ];
  buildInputs = [ nlohmann_json ];
  cmakeFlags = [
    "-DBUILD_TESTING=OFF"
    "-DCMAKE_REQUIRE_FIND_PACKAGE_nlohmann_json=ON"
  ];

  doInstallCheck = true;
  installCheckPhase = ''
    runHook preInstallCheck
    test "$("$out/bin/statwell" --version)" = "statwell ${finalAttrs.version}"
    test -f "$out/lib/cmake/StatWell/StatWellConfig.cmake"
    cmp "$src/Third-Party-Notices.txt" "$out/share/licenses/StatWell/Third-Party-Notices.txt"
    runHook postInstallCheck
  '';

  meta = {
    description = "C++23 system probes and a shared status daemon";
    license = lib.licenses.mit;
    mainProgram = "statwell";
    platforms = [
      "aarch64-darwin"
      "x86_64-linux"
    ];
  };
})
