"""Check the project header filter against real clang-tidy diagnostics."""

from pathlib import Path
import shutil
import subprocess
import tempfile


def check_headers(checkout, working_directory):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory).resolve() / checkout
        tidy = root / "scripts/tidy"
        tidy.parent.mkdir(parents=True)
        shutil.copy("scripts/tidy", tidy)
        (root / "build").mkdir()
        headers = ("include/statwell/public.hpp", "src/private.hpp", "vendor/src/dependency.hpp")
        for name in headers:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(f"inline int {path.stem}_probe(int n) {{ return sizeof(sizeof(n)); }}\n")
        source = root / "probe.cpp"
        source.write_text("".join(f'#include "{name}"\n' for name in headers))
        result = subprocess.run(
            [tidy, "--config={Checks: '-*,bugprone-sizeof-expression', WarningsAsErrors: '*'}",
             source, "--", "-std=c++23"],
            cwd=root / working_directory, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30,
        )
        errors = [line for line in result.stdout.splitlines() if "error:" in line]
        reported = {name for name in headers if any(
            f"{name}:" in line and "bugprone-sizeof-expression" in line for line in errors
        )}
        if result.returncode != 1 or len(errors) != 2 or reported != set(headers[:2]):
            raise SystemExit(f"Unexpected clang-tidy header diagnostics:\n{result.stdout}")


if __name__ == "__main__":
    check_headers("statwell", ".")
    check_headers("src/StatWell [test]+1.0", "build")
