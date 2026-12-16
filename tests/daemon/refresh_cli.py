"""Verify provider refresh routing and coalescing during an active check."""

import json
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def main() -> int:
    """Run the refresh scenarios against a private publisher and mock provider."""
    if not __debug__:
        raise RuntimeError("Refresh checks require assertions")

    binary = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix="statwell-refresh-cli-") as directory:
        root = Path(directory)
        runtime = root / "runtime"
        executable = root / "synthetic-brew"
        executable.write_text(
            "#!/bin/sh\n"
            'd="${0%/*}"\n'
            'if test -f "$d/hold"; then touch "$d/started"; fi\n'
            'while test -f "$d/hold"; do sleep 0.02; done\n'
            "printf '%s\\n' '{\"formulae\":[],\"casks\":[]}'\n",
            encoding="utf-8",
        )
        executable.chmod(0o700)
        common = ["--runtime-dir", str(runtime)]
        refresh = [binary, "refresh", *common]
        for options in (
            [],
            ["--provider", "unknown"],
            ["--provider", "homebrew", "--provider", "pacman"],
        ):
            result = subprocess.run(refresh + options, capture_output=True, timeout=5)
            assert result.returncode == 2, result
        result = subprocess.run(
            [*refresh, "--provider", "homebrew"], capture_output=True, timeout=5
        )
        assert result.returncode == 1, result
        assert not runtime.exists()
        assert not result.stdout
        assert b"cannot queue refresh" in result.stderr
        daemon = subprocess.Popen(
            [
                binary,
                "daemon",
                *common,
                "--provider",
                "homebrew",
                "--homebrew-bin",
                str(executable),
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

        def await_sequence(sequence: int) -> None:
            """Wait for the requested successful Homebrew attempt while the daemon runs."""
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline:
                result = subprocess.run(
                    [binary, "snapshot", "--cached-only", *common],
                    text=True,
                    capture_output=True,
                    timeout=5,
                )
                if result.returncode == 0:
                    record = json.loads(result.stdout)["metrics"]["homebrew"]
                    if record["sequence"] == sequence and record["status"] == "ok":
                        return
                assert daemon.poll() is None
                time.sleep(0.02)
            raise AssertionError(f"Provider did not reach sequence {sequence}")

        try:
            await_sequence(1)
            disabled = subprocess.run(
                [*refresh, "--provider", "pacman"], capture_output=True, timeout=5
            )
            assert disabled.returncode == 1, disabled
            hold = root / "hold"
            hold.touch()
            queued = subprocess.run(
                [*refresh, "--provider", "homebrew"], capture_output=True, timeout=5
            )
            assert queued.returncode == 0, queued
            assert not queued.stdout
            deadline = time.monotonic() + 5
            while not (root / "started").exists():
                assert time.monotonic() < deadline
                time.sleep(0.02)
            for _ in range(3):
                subprocess.run([*refresh, "--provider", "homebrew"], check=True, timeout=5)
            while list(runtime.glob("refresh.homebrew.*")):
                assert time.monotonic() < deadline
                time.sleep(0.02)
            hold.unlink()
            await_sequence(3)
        finally:
            if daemon.poll() is None:
                daemon.terminate()
            output, error = daemon.communicate(timeout=5)
            assert not output
            assert daemon.returncode == 0, error
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
