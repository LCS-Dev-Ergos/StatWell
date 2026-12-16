"""Verify CPU percentages and the shared sampling interval."""

import json
import math
import subprocess
import sys
import time
import unittest


class SampleCpu(unittest.TestCase):
    """Check CPU readings, timing and argument validation."""

    def invoke(self, *args: str) -> subprocess.CompletedProcess[str]:
        """Run the CLI with a deadline and capture both output streams."""
        return subprocess.run([BINARY, *args], capture_output=True, text=True, timeout=8)

    def test_native_reading(self) -> None:
        """Bound each percentage and check that user and system add up to total."""
        start = time.time_ns() // 1_000_000
        monotonic_start = time.monotonic()
        result = self.invoke("sample", "--interval-ms", "50", "--metric", "cpu", "--format", "json")
        duration = time.monotonic() - monotonic_start
        end = time.time_ns() // 1_000_000

        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        self.assertGreaterEqual(duration, 0.05)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertLessEqual(start, document["captured_at_unix_ms"])
        self.assertLessEqual(document["captured_at_unix_ms"], end)
        self.assertEqual(set(document["metrics"]), {"cpu"})
        cpu = document["metrics"]["cpu"]
        self.assertEqual(set(cpu), {"status", "user_percent", "system_percent", "total_percent"})
        self.assertEqual(cpu["status"], "ok")
        for field in ("user_percent", "system_percent", "total_percent"):
            self.assertTrue(math.isfinite(cpu[field]))
            self.assertGreaterEqual(cpu[field], 0)
            self.assertLessEqual(cpu[field], 100)
        self.assertAlmostEqual(
            cpu["user_percent"] + cpu["system_percent"], cpu["total_percent"], delta=0.000002
        )

    def test_default_interval(self) -> None:
        """Verify that rate sampling waits for the default interval."""
        start = time.monotonic()
        result = self.invoke("--metric", "cpu")
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        self.assertGreaterEqual(time.monotonic() - start, 0.2)
        self.assertEqual(json.loads(result.stdout)["metrics"]["cpu"]["status"], "ok")

    def test_invalid_intervals(self) -> None:
        """Reject invalid CPU intervals without writing a sample."""
        for suffix in (
            (),
            ("49",),
            ("5001",),
            ("-50",),
            ("50ms",),
            ("50.0",),
            (" 50",),
            ("999999999999999999999999999999",),
        ):
            with self.subTest(suffix=suffix):
                result = self.invoke("sample", "--metric", "cpu", "--interval-ms", *suffix)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")

    def test_interval_is_ignored_for_load(self) -> None:
        """Allow a load reading without a rate measurement."""
        result = self.invoke("sample", "--metric", "load", "--interval-ms", "50")
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        self.assertEqual(json.loads(result.stdout)["metrics"]["load"]["status"], "ok")


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
