"""Check the three load averages against the running system."""

import json
import math
import os
import subprocess
import sys
import time
import unittest


class SampleLoad(unittest.TestCase):
    """Check the load-only JSON response and selection errors."""

    def invoke(self, *args: str) -> subprocess.CompletedProcess[str]:
        """Run the CLI with a deadline and capture both output streams."""
        return subprocess.run([BINARY, *args], capture_output=True, text=True, timeout=5)

    def test_native_reading(self) -> None:
        """Compare all three averages when the host readings stay stable."""
        before = os.getloadavg()
        start = time.time_ns() // 1_000_000
        result = self.invoke("sample", "--metric", "load", "--format", "json")
        end = time.time_ns() // 1_000_000
        after = os.getloadavg()
        self.assertEqual(result.returncode, 0, result.stderr)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertLessEqual(start, document["captured_at_unix_ms"])
        self.assertLessEqual(document["captured_at_unix_ms"], end)
        self.assertEqual(set(document["metrics"]), {"load"})
        load = document["metrics"]["load"]
        self.assertEqual(load["status"], "ok")
        for index, key in enumerate(("one_minute", "five_minutes", "fifteen_minutes")):
            self.assertTrue(math.isfinite(load[key]))
            self.assertGreaterEqual(load[key], 0)
            if before[index] == after[index]:
                self.assertAlmostEqual(load[key], before[index], delta=0.000001)

    def test_invalid_selection(self) -> None:
        """Reject an unknown metric without emitting a document."""
        for args in (("--metric",), ("--metric", "missing"), ("--format", "missing")):
            with self.subTest(args=args):
                result = self.invoke(*args)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
