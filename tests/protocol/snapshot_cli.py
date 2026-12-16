"""Validate direct snapshot records in an isolated runtime directory."""

import json
import math
import os
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Any

LOOPBACK = "lo0" if sys.platform == "darwin" else "lo"
MAX_AGE_MS = {
    "cpu": 6_000,
    "memory": 15_000,
    "load": 15_000,
    "disk": 180_000,
    "battery": 90_000,
    "network": 6_000,
}
METADATA = {
    "sequence",
    "sampled_at_unix_ms",
    "value_at_unix_ms",
    "max_age_ms",
    "sample_duration_us",
    "status",
    "refreshing",
}


class SnapshotCli(unittest.TestCase):
    """Check snapshot schema, metric failures and output errors."""

    def invoke(self, *args: str) -> subprocess.CompletedProcess[str]:
        """Run the CLI with a deadline and capture both output streams."""
        with tempfile.TemporaryDirectory() as parent:
            return subprocess.run(
                [BINARY, "snapshot", "--runtime-dir", f"{parent}/runtime", *args],
                capture_output=True,
                text=True,
                timeout=5,
            )

    def snapshot(self, *args: str) -> dict[str, Any]:
        """Decode and check a direct snapshot before returning its document."""
        start = time.time_ns() // 1_000_000
        result = self.invoke(*args)
        end = time.time_ns() // 1_000_000
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        document = json.loads(result.stdout)
        self.assertEqual(
            set(document),
            {"schema_version", "instance_id", "sequence", "captured_at_unix_ms", "metrics"},
        )
        self.assertEqual(document["schema_version"], 1)
        self.assertEqual(document["sequence"], 1)
        self.assertIsInstance(document["instance_id"], str)
        self.assertTrue(document["instance_id"])
        captured_at = document["captured_at_unix_ms"]
        self.assertIs(type(captured_at), int)
        self.assertLessEqual(start, captured_at)
        self.assertLessEqual(captured_at, end)
        self.assertEqual(set(document["metrics"]), set(MAX_AGE_MS))
        for name, reading in document["metrics"].items():
            with self.subTest(metric=name):
                self.assertEqual(reading["max_age_ms"], MAX_AGE_MS[name])
                self.assertIs(reading["refreshing"], False)
                for key in (
                    "sequence",
                    "sampled_at_unix_ms",
                    "value_at_unix_ms",
                    "sample_duration_us",
                ):
                    self.assertIs(type(reading[key]), int)
                self.assertGreaterEqual(reading["sample_duration_us"], 0)
                self.assertLessEqual(start, reading["sampled_at_unix_ms"])
                self.assertLessEqual(reading["sampled_at_unix_ms"], captured_at)
                if reading["status"] == "ok":
                    self.assertEqual(set(reading), METADATA | {"value"})
                    self.assertEqual(reading["value_at_unix_ms"], reading["sampled_at_unix_ms"])
                    self.assertIsInstance(reading["value"], dict)
                else:
                    self.assertEqual(set(reading), METADATA | {"error", "native_code"})
                    self.assertEqual(reading["status"], "error")
                    self.assertEqual(reading["value_at_unix_ms"], 0)
                    self.assertIs(type(reading["native_code"]), int)
        return document

    def test_fresh_snapshot(self) -> None:
        """Check initial identity, sequence and metric freshness metadata."""
        first = self.snapshot()
        second = self.snapshot()
        self.assertNotEqual(first["instance_id"], second["instance_id"])
        metrics = first["metrics"]
        self.assertEqual(metrics["cpu"]["sequence"], 2)
        self.assertEqual(metrics["cpu"]["status"], "ok")
        self.assertEqual(
            set(metrics["cpu"]["value"]), {"user_percent", "system_percent", "total_percent"}
        )
        self.assertEqual(metrics["memory"]["sequence"], 1)
        self.assertEqual(metrics["memory"]["status"], "ok")
        memory = metrics["memory"]["value"]
        self.assertEqual(memory["used_bytes"] + memory["available_bytes"], memory["total_bytes"])
        self.assertIn(memory["pressure"], {"unknown", "normal", "warning", "critical"})
        self.assertEqual(metrics["load"]["sequence"], 1)
        self.assertEqual(metrics["load"]["status"], "ok")
        self.assertEqual(
            set(metrics["load"]["value"]), {"one_minute", "five_minutes", "fifteen_minutes"}
        )
        self.assertEqual(metrics["disk"]["sequence"], 1)
        self.assertEqual(metrics["disk"]["status"], "ok")
        self.assertEqual(set(metrics["disk"]["value"]), {"total_bytes", "available_bytes"})
        self.assertEqual(metrics["battery"]["sequence"], 1)
        if metrics["battery"]["status"] == "ok":
            battery = metrics["battery"]["value"]
            self.assertEqual(set(battery), {"percent", "charging", "external_power"})
            self.assertIs(type(battery["percent"]), int)
            self.assertIs(type(battery["charging"]), bool)
            self.assertIs(type(battery["external_power"]), bool)
        else:
            self.assertEqual(metrics["battery"]["error"], "unsupported")
        self.assertEqual(metrics["network"]["sequence"], 1)
        self.assertEqual(metrics["network"]["status"], "error")
        self.assertEqual(metrics["network"]["error"], "invalid_input")
        self.assertEqual(metrics["network"]["native_code"], 0)

    def test_explicit_interface_and_disk_error(self) -> None:
        """Keep the selected interface reading alongside a disk probe error."""
        metrics = self.snapshot("--interface", LOOPBACK, "--disk-path", "")["metrics"]
        self.assertEqual(metrics["disk"]["status"], "error")
        self.assertEqual(metrics["disk"]["error"], "invalid_input")
        self.assertEqual(metrics["disk"]["native_code"], 0)
        network = metrics["network"]
        self.assertEqual(network["sequence"], 2)
        self.assertEqual(network["status"], "ok")
        values = network["value"]
        self.assertEqual(set(values), {"download_bytes_per_second", "upload_bytes_per_second"})
        self.assertTrue(all(math.isfinite(value) and value >= 0 for value in values.values()))

    def test_output_failure(self) -> None:
        """Report failure when the destination cannot accept the output."""
        with tempfile.TemporaryDirectory() as parent, Path(os.devnull).open("rb") as read_only:
            result = subprocess.run(
                [BINARY, "snapshot", "--runtime-dir", f"{parent}/runtime"],
                stdout=read_only,
                stderr=subprocess.PIPE,
                timeout=5,
            )
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"cannot write snapshot", result.stderr)

    def test_invalid_arguments(self) -> None:
        """Reject malformed snapshot requests with empty stdout."""
        for args in (("--interface",), ("--disk-path",), ("--metric", "load"), ("--format", "kv")):
            with self.subTest(args=args):
                result = self.invoke(*args)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
