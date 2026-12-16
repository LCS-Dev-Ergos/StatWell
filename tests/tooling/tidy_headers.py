"""Check header filtering and portability diagnostics with the project clang-tidy policy."""

import shutil
import subprocess
import tempfile
from pathlib import Path


def check_headers(checkout: str, working_directory: str) -> None:
    """Compare project and dependency diagnostics for one checkout layout."""
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory).resolve() / checkout
        tidy = root / "scripts/tidy"
        tidy.parent.mkdir(parents=True)
        shutil.copy("scripts/tidy", tidy)
        shutil.copy(".clang-tidy", root)
        (root / "build").mkdir()
        public = "include/statwell/nested/public.hpp"
        private = "src/nested module/private.hpp"
        headers = (public, private, "vendor/src/dependency.hpp")
        for name in headers:
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            if name == private:
                path.write_text(
                    "#pragma once\n"
                    "template <typename T> struct Base { virtual void run() {} };\n"
                    "template void Base<int>::run();\n"
                )
            else:
                path.write_text(
                    f"inline int {path.stem}_probe(int n) {{ return sizeof(sizeof(n)); }}\n",
                    encoding="utf-8",
                )
        source = root / "probe.cpp"
        # Only the checkout-anchored wrapper can distinguish a dependency's src tree.
        # clang-tidy 20 can suppress header diagnostics when launched beside .clang-tidy.
        plain = ["clang-tidy"]
        if working_directory == ".":
            plain.append(f"--config-file={root / '.clang-tidy'}")
        for command, includes in (([tidy], headers), (plain, (public, private))):
            source.write_text(
                "".join(f'#include "{name}"\n' for name in includes), encoding="utf-8"
            )
            result = subprocess.run(
                [*command, source, "--", "-std=c++23"],
                cwd=root / working_directory,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                timeout=30,
            )
            errors = [line for line in result.stdout.splitlines() if "error:" in line]
            expected = {
                public: "bugprone-sizeof-expression",
                private: "portability-template-virtual-member-function",
            }
            if (
                result.returncode != 1
                or len(errors) != len(expected)
                or not all(
                    any(f"{name}:" in line and check in line for line in errors)
                    for name, check in expected.items()
                )
            ):
                raise SystemExit(f"Unexpected {command} header diagnostics:\n{result.stdout}")


if __name__ == "__main__":
    check_headers("statwell", ".")
    check_headers("src/StatWell [test]+1.0", "build")
