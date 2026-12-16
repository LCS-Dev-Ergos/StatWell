import errno
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


BINARY = sys.argv.pop(1)


class SampleDisk(unittest.TestCase):
    def invoke(self, *args, env=None):
        return subprocess.run(
            [BINARY, "sample", *args], capture_output=True, text=True, timeout=5, env=env
        )

    def assert_disk(self, arguments, path, env=None):
        filesystem = os.statvfs(path)
        capacity = filesystem.f_blocks * filesystem.f_frsize
        result = self.invoke("--metric", "disk", *arguments, env=env)
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertEqual(set(document["metrics"]), {"disk"})
        disk = document["metrics"]["disk"]
        self.assertEqual(set(disk), {"status", "total_bytes", "available_bytes"})
        self.assertEqual(disk["status"], "ok")
        self.assertIs(type(disk["total_bytes"]), int)
        self.assertIs(type(disk["available_bytes"]), int)
        self.assertEqual(disk["total_bytes"], capacity)
        self.assertGreater(capacity, 0)
        self.assertGreaterEqual(disk["available_bytes"], 0)
        self.assertLessEqual(disk["available_bytes"], capacity)

    def test_explicit_path(self):
        self.assert_disk(("--disk-path", "/", "--format", "json"), "/")

    def test_home_default(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assert_disk((), directory, env={**os.environ, "HOME": directory})
            missing = str(Path(directory) / "missing")
            result = self.invoke("--metric", "disk", env={**os.environ, "HOME": missing})
            self.assertEqual(result.returncode, 1, result.stderr or result.stdout)
            self.assertEqual(
                json.loads(result.stdout)["metrics"]["disk"],
                {"status": "error", "error": "system_failure", "native_code": errno.ENOENT},
            )

    def test_root_default_without_home(self):
        environment = os.environ.copy()
        environment.pop("HOME", None)
        self.assert_disk((), "/", env=environment)
        self.assert_disk((), "/", env={**environment, "HOME": ""})

    def test_probe_errors_have_no_capacity(self):
        with tempfile.TemporaryDirectory() as directory:
            for path, error, code in (
                (str(Path(directory) / "missing"), "system_failure", errno.ENOENT),
                ("", "invalid_input", 0),
            ):
                with self.subTest(path=path):
                    result = self.invoke("--metric", "disk", "--disk-path", path)
                    self.assertEqual(result.returncode, 1, result.stderr or result.stdout)
                    self.assertEqual(
                        json.loads(result.stdout)["metrics"]["disk"],
                        {"status": "error", "error": error, "native_code": code},
                    )


if __name__ == "__main__":
    unittest.main()
