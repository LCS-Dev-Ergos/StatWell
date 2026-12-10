import json
import math
import subprocess
import sys
import time
import unittest


BINARY = sys.argv.pop(1)


class SampleCpu(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run([BINARY, *args], capture_output=True, text=True, timeout=8)

    def test_native_reading(self):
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

    def test_default_interval(self):
        start = time.monotonic()
        result = self.invoke("--metric", "cpu")
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        self.assertGreaterEqual(time.monotonic() - start, 0.2)
        self.assertEqual(json.loads(result.stdout)["metrics"]["cpu"]["status"], "ok")

    def test_invalid_intervals(self):
        for suffix in (
            (), ("49",), ("5001",), ("-50",), ("50ms",), ("50.0",), (" 50",),
            ("999999999999999999999999999999",),
        ):
            with self.subTest(suffix=suffix):
                result = self.invoke("sample", "--metric", "cpu", "--interval-ms", *suffix)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")

    def test_interval_requires_cpu(self):
        result = self.invoke("sample", "--metric", "load", "--interval-ms", "50")
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")

    def test_conflicting_metrics(self):
        for first, second in (("load", "cpu"), ("cpu", "load")):
            with self.subTest(first=first, second=second):
                result = self.invoke("sample", "--metric", first, "--metric", second)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
