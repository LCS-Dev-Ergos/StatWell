import json
from pathlib import Path
import subprocess
import sys
import unittest


BINARY = sys.argv.pop(1)


def has_internal_battery():
    if sys.platform == "darwin":
        sources = subprocess.check_output(["/usr/bin/pmset", "-g", "batt"], text=True)
        return "InternalBattery-" in sources
    for supply in Path("/sys/class/power_supply").glob("*"):
        attributes = {}
        for name in ("type", "scope", "present"):
            try:
                attributes[name] = (supply / name).read_text(encoding="ascii").strip()
            except FileNotFoundError:
                continue
        if (
            attributes.get("type") == "Battery"
            and attributes.get("scope") != "Device"
            and attributes.get("present") != "0"
        ):
            return True
    return False


class SampleBattery(unittest.TestCase):
    def test_native_reading(self):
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
    unittest.main()
