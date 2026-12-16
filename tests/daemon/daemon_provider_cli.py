"""Exercise package scheduling with private runtime directories and synthetic commands."""

import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path


def check_reaped(pid: int) -> None:
    """Fail if the provider process still exists after shutdown."""
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return
    raise AssertionError(f"Provider process {pid} survived shutdown")


class ProviderCLI(unittest.TestCase):
    """Exercise provider scheduling, cancellation and cache reuse."""

    def setUp(self) -> None:
        """Reserve a private runtime location and register cleanup for the test."""
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.runtime = ["--runtime-dir", str(self.root / "runtime")]

    def script(self, name: str, body: str) -> str:
        """Install an executable shell fixture in the test directory."""
        path = self.root / name
        path.write_text("#!/bin/sh\n" + body, encoding="utf-8")
        path.chmod(0o700)
        return str(path)

    def snapshot(self, *args: str) -> subprocess.CompletedProcess[bytes]:
        """Capture a snapshot command against the private runtime directory."""
        return subprocess.run(
            [BINARY, "snapshot", *self.runtime, *args], capture_output=True, timeout=5
        )

    def test_invalid_options(self) -> None:
        """Reject malformed provider settings before starting a check."""
        for options in (
            ["--provider", "unknown"],
            ["--cadence", "homebrew=200"],
            ["--provider", "pacman", "--cadence", "pacman=99"],
            ["--provider", "homebrew", "--package-timeout-ms", "60001"],
            ["--provider", "homebrew", "--homebrew-bin", "relative"],
        ):
            with self.subTest(options=options):
                result = self.snapshot(*options)
                assert (result.returncode, result.stdout) == (2, b"")

    def test_fallback_once(self) -> None:
        """Run an enabled provider once for a direct snapshot."""
        brew = self.script(
            "brew",
            """
test "$1" = outdated && test "$2" = --json=v2 || exit 7
echo run >> "${0%/*}/calls"
echo '{"formulae":[{}],"casks":[{}]}'
""",
        )
        options = [
            "--cadence",
            "homebrew=500",
            "--provider",
            "homebrew",
            "--provider",
            "homebrew",
            "--homebrew-bin",
            brew,
        ]
        miss = self.snapshot("--cached-only", *options)
        assert (miss.returncode, miss.stdout, miss.stderr) == (1, b"", b"")
        assert not (self.root / "calls").exists()
        result = self.snapshot(*options)
        assert result.returncode == 0, result.stderr
        metrics = json.loads(result.stdout)["metrics"]
        record = metrics["homebrew"]
        assert (record["status"], record["sequence"]) == ("ok", 1)
        assert record["value"] == {"total": 2, "formulae": 1, "casks": 1}
        assert record["max_age_ms"] == 1500
        assert not record["refreshing"]
        assert "pacman" not in metrics
        assert (self.root / "calls").read_text(encoding="utf-8") == "run\n"

    def start_slow(self, command: str, *args: str) -> tuple[subprocess.Popen[bytes], int]:
        """Wait for a slow provider to start and return the process and provider PID."""
        brew = self.script("slow", 'echo $$ > "${0%/*}/pid"\nexec /bin/sleep 15\n')
        proc = subprocess.Popen(
            [
                BINARY,
                command,
                *self.runtime,
                "--provider",
                "homebrew",
                "--homebrew-bin",
                brew,
                *args,
            ],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )

        def stop() -> None:
            """Terminate and reap the child if it is still running."""
            if proc.poll() is None:
                proc.terminate()
            proc.communicate(timeout=5)

        self.addCleanup(stop)
        deadline = time.monotonic() + 5
        pid = self.root / "pid"
        while not pid.exists() or not pid.read_text(encoding="utf-8").strip():
            assert proc.poll() is None
            assert time.monotonic() < deadline
            time.sleep(0.02)
        return proc, int(pid.read_text(encoding="utf-8"))

    def test_daemon_terminal_signals(self) -> None:
        """Check shutdown and provider cleanup for terminal signals."""
        for sig in (signal.SIGHUP, signal.SIGQUIT):
            for disposition in (signal.SIG_DFL, signal.SIG_IGN):
                with self.subTest(sig=sig, disposition=disposition):
                    (self.root / "pid").unlink(missing_ok=True)
                    previous = signal.signal(sig, disposition)
                    try:
                        proc, worker = self.start_slow("daemon")
                    finally:
                        signal.signal(sig, previous)
                    proc.send_signal(sig)
                    if disposition == signal.SIG_IGN:
                        # Wait longer than the daemon's 100 ms signal polling interval.
                        time.sleep(0.35)
                        assert proc.poll() is None
                        os.kill(worker, 0)
                        proc.terminate()
                    assert proc.communicate(timeout=4) == (b"", b"")
                    assert proc.returncode == 0
                    check_reaped(worker)
                    assert not (self.root / "runtime" / "snapshot.json").exists()

    def test_system_sampling_follows_package_checks(self) -> None:
        """Keep system readings fresh when a fallback provider runs slowly."""
        checker = self.script("delayed", 'sleep 0.4\necho "fixture 1 -> 2"\n')
        result = self.snapshot("--provider", "pacman", "--checkupdates-bin", checker)
        assert result.returncode == 0, result.stderr
        metrics = json.loads(result.stdout)["metrics"]
        assert metrics["pacman"]["status"] == "ok"
        completed = metrics["pacman"]["sampled_at_unix_ms"]
        for name in ("cpu", "load", "network"):
            assert metrics[name]["sampled_at_unix_ms"] >= completed

    def test_interrupted_fallback(self) -> None:
        """Reap a slow provider when direct sampling is interrupted."""
        proc, worker = self.start_slow("snapshot")
        proc.terminate()
        assert proc.communicate(timeout=4)[0] == b""
        assert proc.returncode == -signal.SIGTERM
        check_reaped(worker)

    def test_independent_workers_and_cache(self) -> None:
        """Publish independent provider outcomes and serve them from the cache."""
        pacman = self.script("checker", 'echo "fixture 1 -> 2"\n')
        proc, worker = self.start_slow(
            "daemon", "--provider", "pacman", "--checkupdates-bin", pacman
        )
        unused = self.script("unused", 'touch "${0%/*}/unexpected"\n')
        deadline = time.monotonic() + 5
        while True:
            result = self.snapshot(
                "--cached-only", "--provider", "pacman", "--checkupdates-bin", unused
            )
            if result.returncode == 0:
                metrics = json.loads(result.stdout)["metrics"]
                if metrics["pacman"]["sequence"]:
                    break
            assert proc.poll() is None
            assert time.monotonic() < deadline
            time.sleep(0.03)
        assert metrics["homebrew"]["refreshing"]
        assert metrics["homebrew"]["max_age_ms"] == 2700000
        assert metrics["pacman"]["max_age_ms"] == 10800000
        assert metrics["pacman"]["value"] == {"total": 1}
        assert not (self.root / "unexpected").exists()
        proc.terminate()
        assert proc.communicate(timeout=4) == (b"", b"")
        assert proc.returncode == 0
        check_reaped(worker)


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    if not __debug__:
        raise RuntimeError("Run provider tests with Python assertions enabled")
    unittest.main()
