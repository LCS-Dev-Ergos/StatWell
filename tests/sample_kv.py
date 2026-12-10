import re
import subprocess
import sys
import unittest


BINARY = sys.argv.pop(1)
LOOPBACK = "lo0" if sys.platform == "darwin" else "lo"


class SampleKeyValues(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run(
            [BINARY, "sample", *args, "--format", "kv"],
            capture_output=True,
            text=True,
            timeout=5,
        )

    def fields(self, result, code=0):
        self.assertEqual(result.returncode, code, result.stderr or result.stdout)
        lines = result.stdout.splitlines()
        self.assertEqual(lines[0], "schema.version=1")
        self.assertRegex(lines[1], r"^captured_at_unix_ms=\d+$")
        pairs = [line.split("=", 1) for line in lines[2:]]
        self.assertTrue(all(len(pair) == 2 for pair in pairs))
        fields = dict(pairs)
        self.assertEqual(len(fields), len(pairs))
        return fields

    def metric(self, fields, name):
        prefix = name + "."
        return {key[len(prefix):]: value for key, value in fields.items() if key.startswith(prefix)}

    def assert_decimal(self, text):
        self.assertIsNotNone(re.fullmatch(r"[0-9]+\.[0-9]{6}", text))

    def test_partial_success_and_typed_values(self):
        result = self.invoke(
            "--metric", "memory", "--metric", "load", "--metric", "disk",
            "--metric", "battery", "--disk-path", "",
        )
        fields = self.fields(result)
        self.assertEqual(
            {key.split(".", 1)[0] for key in fields}, {"memory", "load", "disk", "battery"}
        )
        memory = self.metric(fields, "memory")
        self.assertEqual(
            set(memory), {"status", "total_bytes", "used_bytes", "available_bytes", "pressure"}
        )
        self.assertEqual(memory["status"], "ok")
        self.assertIn(memory["pressure"], {"unknown", "normal", "warning", "critical"})
        for key in ("total_bytes", "used_bytes", "available_bytes"):
            self.assertRegex(memory[key], r"^\d+$")
        self.assertEqual(
            int(memory["total_bytes"]), int(memory["used_bytes"]) + int(memory["available_bytes"])
        )

        load = self.metric(fields, "load")
        self.assertEqual(set(load), {"status", "one_minute", "five_minutes", "fifteen_minutes"})
        self.assertEqual(load["status"], "ok")
        for key in ("one_minute", "five_minutes", "fifteen_minutes"):
            self.assert_decimal(load[key])

        self.assertEqual(
            self.metric(fields, "disk"), {"status": "error", "error": "invalid_input", "native_code": "0"}
        )
        battery = self.metric(fields, "battery")
        if battery["status"] == "ok":
            self.assertEqual(set(battery), {"status", "percent", "charging", "external_power"})
            self.assertRegex(battery["percent"], r"^\d+$")
            self.assertLessEqual(int(battery["percent"]), 100)
            self.assertIn(battery["charging"], {"true", "false"})
            self.assertIn(battery["external_power"], {"true", "false"})
        else:
            self.assertEqual(set(battery), {"status", "error", "native_code"})
            self.assertEqual(battery["status"], "error")
            self.assertEqual(battery["error"], "unsupported")
            self.assertRegex(battery["native_code"], r"^\d+$")

    def test_cpu_and_network_are_decimal(self):
        fields = self.fields(
            self.invoke(
                "--metric", "cpu", "--metric", "network", "--interface", LOOPBACK,
                "--interval-ms", "50",
            )
        )
        cpu = self.metric(fields, "cpu")
        self.assertEqual(set(cpu), {"status", "user_percent", "system_percent", "total_percent"})
        self.assertEqual(cpu["status"], "ok")
        for key in ("user_percent", "system_percent", "total_percent"):
            self.assert_decimal(cpu[key])
        network = self.metric(fields, "network")
        self.assertEqual(set(network), {"status", "download_bytes_per_second", "upload_bytes_per_second"})
        self.assertEqual(network["status"], "ok")
        for key in ("download_bytes_per_second", "upload_bytes_per_second"):
            self.assert_decimal(network[key])

    def test_disk_success_and_metric_order(self):
        fields = self.fields(self.invoke("--metric", "disk", "--metric", "load", "--disk-path", "/"))
        groups = [key for key in fields if key.endswith(".status")]
        self.assertEqual(groups, ["load.status", "disk.status"])
        disk = self.metric(fields, "disk")
        self.assertEqual(set(disk), {"status", "total_bytes", "available_bytes"})
        self.assertEqual(disk["status"], "ok")
        for key in ("total_bytes", "available_bytes"):
            self.assertRegex(disk[key], r"^[0-9]+$")
        self.assertGreater(int(disk["total_bytes"]), 0)
        self.assertLessEqual(int(disk["available_bytes"]), int(disk["total_bytes"]))

    def test_total_failure(self):
        fields = self.fields(self.invoke("--metric", "disk", "--disk-path", ""), code=1)
        self.assertEqual(
            fields, {"disk.status": "error", "disk.error": "invalid_input", "disk.native_code": "0"}
        )

    def test_missing_network_interface_is_an_argument_error(self):
        result = self.invoke("--metric", "network")
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
