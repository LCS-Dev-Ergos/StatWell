"""Exercise publisher ownership, retained readings and signal handling."""

import json
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Any


class DaemonLifecycle(unittest.TestCase):
    """Track one publisher and its readers in an isolated directory."""

    def setUp(self) -> None:
        """Reserve a private runtime location and register cleanup for the test."""
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.runtime = str(Path(directory.name) / "runtime")

    def start(self, *args: str) -> subprocess.Popen[bytes]:
        """Launch the publisher and register cleanup in case an assertion fails."""
        proc = subprocess.Popen(
            [BINARY, "daemon", "--runtime-dir", self.runtime, *args],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )

        def stop() -> None:
            """Terminate and reap the child if it is still running."""
            if proc.poll() is None:
                proc.kill()
            proc.communicate(timeout=5)

        self.addCleanup(stop)
        return proc

    def read(self, *args: str) -> subprocess.CompletedProcess[bytes]:
        """Request a snapshot from this test's runtime directory."""
        return subprocess.run(
            [BINARY, "snapshot", "--runtime-dir", self.runtime, *args],
            capture_output=True,
            timeout=3,
        )

    def await_sample(
        self, owner: subprocess.Popen[bytes], previous: int = 0, metric: str = "cpu"
    ) -> dict[str, Any]:
        """Wait for the chosen metric to advance while the publisher stays alive."""
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            self.assertIsNone(owner.poll())
            result = self.read("--cached-only")
            if result.returncode == 0:
                value = json.loads(result.stdout)
                if value["metrics"][metric]["sequence"] > previous:
                    return value
            time.sleep(0.03)
        raise self.failureException("No publication within deadline")

    def test_invalid_option(self) -> None:
        """Reject unsupported daemon arguments before publication."""
        result = subprocess.run(
            [BINARY, "daemon", "--runtime-dir", self.runtime, "--cached-only"],
            capture_output=True,
            timeout=3,
        )
        self.assertEqual((result.returncode, result.stdout), (2, b""))
        self.assertFalse(Path(self.runtime).exists())

    def test_failed_disk_refresh(self) -> None:
        """Retain the previous disk value when a later probe fails."""
        disk = Path(self.runtime).parent / "disk"
        disk.mkdir()
        owner = self.start("--disk-path", str(disk), "--cadence", "disk=100")
        initial = self.await_sample(owner)["metrics"]["disk"]
        self.assertEqual(initial["status"], "ok")
        disk.rmdir()
        # A read already in flight can complete successfully after removal.
        later = self.await_sample(owner, initial["sequence"], "disk")["metrics"]["disk"]
        if later["status"] == "ok":
            initial = later
            later = self.await_sample(owner, initial["sequence"], "disk")["metrics"]["disk"]
        self.assertEqual(later["status"], "error")
        self.assertIn("value", later)
        self.assertGreaterEqual(later["value_at_unix_ms"], initial["value_at_unix_ms"])
        self.assertLess(later["value_at_unix_ms"], later["sampled_at_unix_ms"])
        failed = self.await_sample(owner, later["sequence"], "disk")["metrics"]["disk"]
        self.assertEqual(failed["value"], later["value"])
        self.assertEqual(failed["value_at_unix_ms"], later["value_at_unix_ms"])

    def test_interrupt(self) -> None:
        """Stop the publisher cleanly on SIGINT."""
        owner = self.start()
        self.await_sample(owner)
        owner.send_signal(signal.SIGINT)
        self.assertEqual(owner.wait(timeout=3), 0)
        self.assertFalse((Path(self.runtime) / "snapshot.json").exists())

    def test_owner_lifecycle(self) -> None:
        """Check exclusive ownership, advancing readings and lease release."""
        owner = self.start("--interface", "lo0" if sys.platform == "darwin" else "lo")
        first = self.await_sample(owner)
        other = self.start()
        self.assertEqual(other.wait(timeout=3), 1)
        if other.stderr is None:
            self.fail("Expected the daemon diagnostic pipe")
        self.assertIn(b"daemon failed", other.stderr.read())
        following = self.await_sample(owner, first["metrics"]["cpu"]["sequence"])
        if following["metrics"]["network"]["sequence"] < 2:
            following = self.await_sample(owner, 1, "network")
        self.assertEqual(following["metrics"]["network"]["status"], "ok")
        self.assertEqual(first["instance_id"], following["instance_id"])
        self.assertGreater(
            following["metrics"]["cpu"]["sequence"], first["metrics"]["cpu"]["sequence"]
        )
        self.assertEqual(following["metrics"]["cpu"]["status"], "ok")
        owner.send_signal(signal.SIGTERM)
        self.assertEqual(owner.wait(timeout=3), 0)
        self.assertFalse((Path(self.runtime) / "snapshot.json").exists())
        self.assertEqual(self.read("--cached-only").returncode, 1)
        self.assertEqual(self.read().returncode, 0)
        replacement = self.start()
        new = self.await_sample(replacement)
        self.assertNotEqual(first["instance_id"], new["instance_id"])
        replacement.kill()
        replacement.wait(timeout=3)
        self.assertEqual(self.read("--cached-only").returncode, 1)


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
