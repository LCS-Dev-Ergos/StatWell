import json
import subprocess
import sys
import time
import unittest


BINARY = sys.argv.pop(1)


def native_capacity():
    if sys.platform == "darwin":
        output = subprocess.check_output(["/usr/sbin/sysctl", "-n", "hw.memsize"], text=True)
        return int(output)
    with open("/proc/meminfo", encoding="ascii") as records:
        total = next(line for line in records if line.startswith("MemTotal:"))
    return int(total.split()[1]) * 1024


class SampleMemory(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run([BINARY, *args], capture_output=True, text=True, timeout=5)

    def test_native_reading(self):
        capacity = native_capacity()
        start = time.time_ns() // 1_000_000
        result = self.invoke("sample", "--metric", "memory", "--format", "json")
        end = time.time_ns() // 1_000_000

        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertLessEqual(start, document["captured_at_unix_ms"])
        self.assertLessEqual(document["captured_at_unix_ms"], end)
        self.assertEqual(set(document["metrics"]), {"memory"})
        memory = document["metrics"]["memory"]
        self.assertEqual(
            set(memory), {"status", "total_bytes", "used_bytes", "available_bytes", "pressure"}
        )
        self.assertEqual(memory["status"], "ok")
        for field in ("total_bytes", "used_bytes", "available_bytes"):
            self.assertIs(type(memory[field]), int)
        self.assertEqual(memory["total_bytes"], capacity)
        self.assertGreater(memory["total_bytes"], 0)
        self.assertGreaterEqual(memory["used_bytes"], 0)
        self.assertGreaterEqual(memory["available_bytes"], 0)
        self.assertEqual(memory["used_bytes"] + memory["available_bytes"], capacity)
        self.assertIn(memory["pressure"], {"unknown", "normal", "warning", "critical"})

    def test_interval_requires_cpu(self):
        result = self.invoke("sample", "--metric", "memory", "--interval-ms", "50")
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
