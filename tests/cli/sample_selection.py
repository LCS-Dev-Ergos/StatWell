"""Exercise metric selection, partial results and informational output."""

import json
import os
import subprocess
import sys
import unittest
from pathlib import Path
from typing import Any

DEFAULT_METRICS = {"cpu", "memory", "load", "disk", "battery"}
LOOPBACK = "lo0" if sys.platform == "darwin" else "lo"


class SampleSelection(unittest.TestCase):
    """Check batch membership, output contracts and command exit codes."""

    def invoke(self, *args: str) -> subprocess.CompletedProcess[str]:
        """Run the CLI with a deadline and capture both output streams."""
        return subprocess.run([BINARY, *args], capture_output=True, text=True, timeout=5)

    def metrics(self, result: subprocess.CompletedProcess[str], code: int = 0) -> dict[str, Any]:
        """Check the expected status and extract the JSON metric map."""
        self.assertEqual(result.returncode, code, result.stderr or result.stdout)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertIs(type(document["captured_at_unix_ms"]), int)
        return document["metrics"]

    def test_default_selection(self) -> None:
        """Limit the default batch to the five implicit system metrics."""
        for args in ((), ("sample",), ("sample", "--interface", LOOPBACK)):
            with self.subTest(args=args):
                metrics = self.metrics(self.invoke(*args))
                self.assertEqual(set(metrics), DEFAULT_METRICS)

    def test_repeated_selection_is_explicit_and_deduplicated(self) -> None:
        """Keep each explicitly selected metric once in canonical order."""
        result = self.invoke(
            "sample",
            "--metric",
            "load",
            "--metric",
            "cpu",
            "--metric",
            "load",
            "--interval-ms",
            "50",
        )
        self.assertEqual(list(self.metrics(result)), ["cpu", "load"])

    def test_explicit_cpu_and_network_selection(self) -> None:
        """Include both rate metrics when requested together."""
        result = self.invoke(
            "sample",
            "--metric",
            "network",
            "--metric",
            "cpu",
            "--interface",
            LOOPBACK,
            "--interval-ms",
            "50",
        )
        metrics = self.metrics(result)
        self.assertEqual(list(metrics), ["cpu", "network"])
        self.assertTrue(all(reading["status"] == "ok" for reading in metrics.values()))

    def test_mixed_success_and_failure(self) -> None:
        """Succeed when at least one selected metric has a reading."""
        result = self.invoke("sample", "--metric", "load", "--metric", "disk", "--disk-path", "")
        metrics = self.metrics(result)
        self.assertEqual(set(metrics), {"load", "disk"})
        self.assertEqual(metrics["load"]["status"], "ok")
        self.assertEqual(
            metrics["disk"], {"status": "error", "error": "invalid_input", "native_code": 0}
        )

    def test_every_metric_failed(self) -> None:
        """Return failure and retain each error in the batch."""
        result = self.invoke("sample", "--metric", "disk", "--disk-path", "")
        self.assertEqual(
            self.metrics(result, code=1),
            {"disk": {"status": "error", "error": "invalid_input", "native_code": 0}},
        )

    def test_missing_network_interface_is_an_argument_error(self) -> None:
        """Reject network selection without an interface before producing output."""
        result = self.invoke("sample", "--metric", "load", "--metric", "network")
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")

    def test_version(self) -> None:
        """Check the version command output and success status."""
        for args in (("--version",), ("sample", "--version")):
            with self.subTest(args=args):
                result = self.invoke(*args)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertRegex(result.stdout, r"^statwell \d+\.\d+\.\d+\n$")

    def test_informational_output_failure(self) -> None:
        """Report unsuccessful help and version writes in every command form."""
        commands = [(("--version",), b"version"), (("sample", "--version"), b"version")]
        commands += [
            ((name, "--help"), b"help")
            for name in ("sample", "snapshot", "daemon", "refresh", "watch")
        ]
        for args, content in [*commands, (("--help",), b"help"), (("-h",), b"help")]:
            with self.subTest(args=args), Path(os.devnull).open("rb") as read_only:
                result = subprocess.run(
                    [BINARY, *args], stdout=read_only, stderr=subprocess.PIPE, timeout=5
                )
                self.assertEqual(result.returncode, 1)
                self.assertEqual(result.stderr, b"statwell: cannot write " + content + b"\n")


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
