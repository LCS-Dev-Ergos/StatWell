"""Check battery sampling on hosts with and without a built-in battery."""

import json
import platform
import subprocess
import sys
import unittest
from contextlib import suppress
from pathlib import Path


def has_internal_battery() -> bool:
    """Detect a present system battery independently of StatWell."""
    if platform.system() == "Darwin":
        sources = subprocess.check_output(["/usr/bin/pmset", "-g", "batt"], text=True)
        return "InternalBattery-" in sources
    for supply in Path("/sys/class/power_supply").glob("*"):
        attributes = {}
        for name in ("type", "scope", "present"):
            with suppress(FileNotFoundError):
                attributes[name] = (supply / name).read_text(encoding="ascii").strip()
        if (
            attributes.get("type") == "Battery"
            and attributes.get("scope") != "Device"
            and attributes.get("present") != "0"
        ):
            return True
    return False


class SampleBattery(unittest.TestCase):
    """Compare battery availability with native power-source discovery."""

    def test_native_reading(self) -> None:
        """Match battery fields or an unsupported result to the native inventory."""
        present = has_internal_battery()
        result = subprocess.run(
            [BINARY, "sample", "--metric", "battery", "--format", "json"],
            capture_output=True,
            text=True,
            timeout=5,
        )
        self.assertEqual(result.returncode, 0 if present else 1, result.stderr or result.stdout)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertEqual(set(document["metrics"]), {"battery"})
        battery = document["metrics"]["battery"]
        if present:
            self.assertEqual(set(battery), {"status", "percent", "charging", "external_power"})
            self.assertEqual(battery["status"], "ok")
            self.assertIs(type(battery["percent"]), int)
            self.assertGreaterEqual(battery["percent"], 0)
            self.assertLessEqual(battery["percent"], 100)
            self.assertIs(type(battery["charging"]), bool)
            self.assertIs(type(battery["external_power"]), bool)
        else:
            self.assertEqual(set(battery), {"status", "error", "native_code"})
            self.assertEqual(battery["status"], "error")
            self.assertEqual(battery["error"], "unsupported")
            self.assertIs(type(battery["native_code"]), int)


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
