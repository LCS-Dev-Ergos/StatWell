import json
import math
import os
import subprocess
import sys
import time
import unittest


BINARY = sys.argv.pop(1)


class SampleLoad(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run([BINARY, *args], capture_output=True, text=True, timeout=5)

    def test_native_reading(self):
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

    def test_invalid_selection(self):
        for args in (("--metric",), ("--metric", "missing"), ("--format", "missing")):
            with self.subTest(args=args):
                result = self.invoke(*args)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
