"""Check both exported targets after moving a staged installation."""

import configparser
import os
import plistlib
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any, Union


def run(*args: Union[str, Path], **kwargs: Any) -> None:
    """Run a build or verification command and propagate nonzero exits."""
    subprocess.run(args, check=True, **kwargs)


def check_service(root: Path, stage: Path, source: Path) -> None:
    """Check the final command without loading the staged service."""
    (binary,) = (path for path in stage.rglob("statwell") if path.is_file())
    command = [str(Path("/") / binary.relative_to(root)), "daemon"]
    (services,) = stage.rglob("statwell/services")
    (service,) = services.iterdir()
    if service.stat().st_mode & 0o133:
        raise ValueError("Service file is executable or writable by other users")
    if sys.platform == "darwin":
        run("plutil", "-lint", service)
        agent = plistlib.loads(service.read_bytes())
        if service.name != "dev.lcs.statwell.plist" or agent["Label"] != "dev.lcs.statwell":
            raise ValueError("Unexpected launch agent identifier")
        if agent["ProgramArguments"] != command or not (agent["RunAtLoad"] and agent["KeepAlive"]):
            raise ValueError("Unexpected launch agent command or lifecycle")
        icon = services.parent / "statwell.icns"
        if icon.read_bytes() != (source / "assets/brand/statwell.icns").read_bytes():
            raise ValueError("Installed icon differs from the original")
    else:
        unit = configparser.ConfigParser(interpolation=None)
        unit.read(service)
        if service.name != "statwell.service" or unit["Install"]["WantedBy"] != "default.target":
            raise ValueError("Unexpected systemd user unit")
        args = shlex.split(unit["Service"]["ExecStart"])
        if (
            args != [command[0].replace("%", "%%"), "daemon"]
            or unit["Service"]["Restart"] != "on-failure"
        ):
            raise ValueError("Unexpected systemd command or restart policy")


def main() -> int:
    """Verify a staged installation after relocating it to a new prefix."""
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        prefix = root / "moved prefix"
        build = root / "consumer"
        source = Path(__file__).resolve().parents[2]
        stage = root / "stage & 100% <test>"
        run(
            "cmake",
            "--install",
            sys.argv[1],
            "--prefix",
            "/" + stage.name,
            env=dict(os.environ, DESTDIR=temp),
        )
        check_service(root, stage, source)
        stage.rename(prefix)
        (licenses,) = prefix.rglob("licenses/StatWell")
        for name in ("LICENSE", "Third-Party-Notices.txt"):
            if (licenses / name).read_bytes() != (source / name).read_bytes():
                raise RuntimeError(f"Installed {name} differs from the source file")
        (config,) = prefix.rglob("StatWellConfig.cmake")
        run(
            "cmake",
            "-S",
            Path(__file__).parent / "consumer",
            "-B",
            build,
            "-G",
            "Ninja",
            f"-DStatWell_DIR={config.parent}",
        )
        run("cmake", "--build", build)
        run("ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
