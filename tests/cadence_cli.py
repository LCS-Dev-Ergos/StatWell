import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import unittest

BINARY = sys.argv.pop(1)


class Cadence(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.runtime = str(Path(temporary.name) / "runtime")

    def snapshot(self, *args):
        return subprocess.run([BINARY, "snapshot", "--runtime-dir", self.runtime, *args],
                              capture_output=True, timeout=5)

    def test_one_shot_max_age_and_validation(self):
        result = self.snapshot("--cadence", "memory=200", "--cadence", "memory=100")
        self.assertEqual(result.returncode, 0, result.stderr)
        metrics = json.loads(result.stdout)["metrics"]
        self.assertEqual(metrics["memory"]["max_age_ms"], 300)
        self.assertEqual(metrics["load"]["max_age_ms"], 15000)
        for option in ("load=99", "load=3600001", "load=", "missing=200", "load=200ms", "load"):
            with self.subTest(option=option):
                self.assertEqual(self.snapshot("--cadence", option).returncode, 2)

    def test_independent_publication_after_resume(self):
        period_ms = 100
        command = [BINARY, "daemon", "--runtime-dir", self.runtime, "--cadence", f"load={period_ms}",
                   "--cadence", "cpu=3600000"]
        proc = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            def read_after(sequence):
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    self.assertIsNone(proc.poll())
                    read = self.snapshot("--cached-only")
                    if read.returncode == 0:
                        latest = json.loads(read.stdout)["metrics"]
                        if latest["load"]["sequence"] > sequence:
                            return latest
                    time.sleep(0.01)
                self.fail("Timed out waiting for selected metric")
            first = read_after(0)
            second = read_after(first["load"]["sequence"])
            self.assertEqual(second["cpu"]["sequence"], first["cpu"]["sequence"])
            cached = self.snapshot("--cached-only", "--cadence", "load=800")
            self.assertEqual(json.loads(cached.stdout)["metrics"]["load"]["max_age_ms"], 300)
            proc.send_signal(signal.SIGSTOP)
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                pid, status = os.waitpid(proc.pid, os.WUNTRACED | os.WNOHANG)
                if pid:
                    self.assertTrue(os.WIFSTOPPED(status))
                    break
                time.sleep(0.01)
            else:
                self.fail("Daemon did not stop")
            paused = json.loads(self.snapshot("--cached-only").stdout)["metrics"]["load"]["sequence"]
            time.sleep(0.5)
            self.assertEqual(json.loads(self.snapshot("--cached-only").stdout)["metrics"]["load"]["sequence"], paused)
            start = time.monotonic_ns()
            proc.send_signal(signal.SIGCONT)
            # Allow time for a catch-up burst to show up even with a fast reader.
            time.sleep(period_ms / 1000)
            resumed = read_after(paused)
            # A publication may be in flight at SIGSTOP. Count one overdue read
            # plus the full periods elapsed while the reader starts and runs.
            periods = (time.monotonic_ns() - start) // (period_ms * 1_000_000)
            self.assertLessEqual(resumed["load"]["sequence"] - paused, 2 + periods)
            self.assertEqual(resumed["load"]["max_age_ms"], 300)
        finally:
            proc.kill()
            proc.communicate(timeout=3)


if __name__ == "__main__":
    unittest.main()
