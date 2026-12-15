"""Check both exported targets after moving a staged installation."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    prefix = root / "moved prefix"
    build = root / "consumer"
    run("cmake", "--install", sys.argv[1], "--prefix", "/stage", env=dict(os.environ, DESTDIR=temp))
    (root / "stage").rename(prefix)
    source = Path(__file__).resolve().parents[1]
    (license_file,) = prefix.rglob("licenses/StatWell/LICENSE")
    if license_file.read_bytes() != (source / "LICENSE").read_bytes():
        raise RuntimeError("Installed license differs from the source license")
    (config,) = prefix.rglob("StatWellConfig.cmake")
    run("cmake", "-S", Path(__file__).parent / "consumer", "-B", build, "-G", "Ninja",
        f"-DStatWell_DIR={config.parent}")
    run("cmake", "--build", build)
    run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error")
