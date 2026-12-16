"""Check interface selection and loopback throughput over timed intervals."""

import json
import math
import socket
import subprocess
import sys
import time
import unittest
from collections.abc import Sequence

LOOPBACK = "lo0" if sys.platform == "darwin" else "lo"


class SampleNetwork(unittest.TestCase):
    """Exercise successful and unavailable network readings."""

    def invoke(self, *args: str) -> subprocess.CompletedProcess[str]:
        """Run the CLI with a deadline and capture both output streams."""
        return subprocess.run(
            [BINARY, "sample", "--metric", "network", *args],
            capture_output=True,
            text=True,
            timeout=5,
        )

    def assert_rates(self, arguments: Sequence[str], seconds: float) -> None:
        """Check loopback rate fields and the minimum elapsed sampling time."""
        start = time.monotonic()
        result = self.invoke("--interface", LOOPBACK, *arguments)
        elapsed = time.monotonic() - start
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        self.assertGreaterEqual(elapsed, seconds)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertEqual(set(document["metrics"]), {"network"})
        network = document["metrics"]["network"]
        fields = {"download_bytes_per_second", "upload_bytes_per_second"}
        self.assertEqual(set(network), {"status", *fields})
        self.assertEqual(network["status"], "ok")
        for field in fields:
            self.assertIn(type(network[field]), (int, float))
            self.assertTrue(math.isfinite(network[field]))
            self.assertGreaterEqual(network[field], 0)

    def test_explicit_interval(self) -> None:
        """Honor the requested loopback sampling interval."""
        self.assert_rates(("--interval-ms", "50", "--format", "json"), 0.05)

    def test_default_interval(self) -> None:
        """Verify that rate sampling waits for the default interval."""
        self.assert_rates((), 0.2)

    def test_interface_is_required(self) -> None:
        """Reject missing or empty interface names."""
        for arguments in ((), ("--interface",), ("--interface", "")):
            with self.subTest(arguments=arguments):
                result = self.invoke(*arguments)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")

    def test_unknown_interface_is_unavailable(self) -> None:
        """Report an absent interface as a probe failure."""
        names = {name for _, name in socket.if_nameindex()}
        missing = next(
            f"swtest{index}" for index in range(len(names) + 1) if f"swtest{index}" not in names
        )
        result = self.invoke("--interface", missing, "--interval-ms", "50")
        self.assertEqual(result.returncode, 1, result.stderr or result.stdout)
        self.assertEqual(
            json.loads(result.stdout)["metrics"]["network"],
            {"status": "error", "error": "unavailable", "native_code": 0},
        )

    def test_invalid_interval(self) -> None:
        """Reject invalid network sampling intervals before reading counters."""
        for interval in ("49", "5001", "50ms"):
            with self.subTest(interval=interval):
                result = self.invoke("--interface", LOOPBACK, "--interval-ms", interval)
                self.assertEqual(result.returncode, 2)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
