#!/usr/bin/env python3
"""Exercise the opt-in package sample CLI with synthetic executables."""

import errno
import json
import os
import signal
import time
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


BINARY = sys.argv.pop(1)
INTERRUPTS = (signal.SIGINT, signal.SIGQUIT, signal.SIGTERM, signal.SIGHUP)
DEFAULT_METRICS = {"cpu", "memory", "load", "disk", "battery"}
HOMEBREW_OK = {"status": "ok", "total": 3, "formulae": 1, "casks": 2}


PACMAN_OK = {"status": "ok", "total": 2}


def fixture(root, name, body):
    path = root / name
    path.write_text("#!/usr/bin/env python3\nimport sys\n" + body, encoding="utf-8")
    path.chmod(0o700)
    return str(path)


class PackageSampleTests(unittest.TestCase):
    def invoke(self, *args):
        return subprocess.run(
            [BINARY, "sample", *args], capture_output=True, text=True, timeout=5
        )

    def metrics(self, result, code=0):
        self.assertEqual(result.returncode, code, result.stderr or result.stdout)
        self.assertEqual(result.stderr, "")
        document = json.loads(result.stdout)
        self.assertEqual(document["schema_version"], 1)
        self.assertIs(type(document["captured_at_unix_ms"]), int)
        return document["metrics"]

    def kv(self, result):
        self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
        self.assertEqual(result.stderr, "")
        rows = [line.split("=", 1) for line in result.stdout.splitlines()]
        fields = dict(rows)
        self.assertEqual(len(fields), len(rows))
        self.assertEqual(fields.pop("schema.version"), "1")
        self.assertGreater(int(fields.pop("captured_at_unix_ms")), 0)
        return fields

    def homebrew(self, root):
        return fixture(
            root,
            "synthetic brew",
            "assert sys.argv[1:] == ['outdated', '--json=v2']\n"
            "print('{\"formulae\":[{}],\"casks\":[{},{}]}')\n",
        )

    def pacman(self, root):
        return fixture(
            root,
            "synthetic checkupdates",
            "assert sys.argv[1:] == ['--nocolor']\n"
            "print('linux 6.12 -> 6.13')\n"
            "print('pacman 7.0 -> 7.1')\n",
        )

    def test_homebrew_is_opt_in(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            marker = root / "invoked"
            executable = fixture(
                root, "unselected brew", f"open({str(marker)!r}, 'w').close()\n"
            )
            result = self.invoke("--interval-ms", "50", "--homebrew-bin", executable)
            self.assertEqual(set(self.metrics(result)), DEFAULT_METRICS)
            self.assertFalse(marker.exists())

    def test_homebrew_json_selection_and_order(self):
        with tempfile.TemporaryDirectory() as temporary:
            executable = self.homebrew(Path(temporary))
            metrics = self.metrics(self.invoke(
                "--metric", "homebrew", "--metric", "load", "--metric", "homebrew",
                "--homebrew-bin", executable, "--package-timeout-ms", "2000",
            ))
            self.assertEqual(list(metrics), ["load", "homebrew"])
            self.assertEqual(metrics["load"]["status"], "ok")
            self.assertEqual(metrics["homebrew"], HOMEBREW_OK)

    def test_homebrew_kv_fields(self):
        with tempfile.TemporaryDirectory() as temporary:
            executable = self.homebrew(Path(temporary))
            fields = self.kv(self.invoke(
                "--metric", "homebrew", "--homebrew-bin", executable, "--format", "kv"
            ))
            self.assertEqual(
                fields, {f"homebrew.{key}": str(value) for key, value in HOMEBREW_OK.items()}
            )

    def test_homebrew_errors_allow_partial_success(self):
        with tempfile.TemporaryDirectory() as temporary:
            executable = str(Path(temporary) / "missing")
            options = ("--metric", "homebrew", "--homebrew-bin", executable)
            missing = {"status": "error", "error": "system_failure", "native_code": errno.ENOENT}
            self.assertEqual(self.metrics(self.invoke(*options), code=1), {"homebrew": missing})
            mixed = self.metrics(self.invoke(*options, "--metric", "load"))
            self.assertEqual(mixed["homebrew"], missing)
            self.assertEqual(mixed["load"]["status"], "ok")
            invalid = self.metrics(self.invoke(
                "--metric", "homebrew", "--homebrew-bin", "relative/brew"
            ), code=1)
            self.assertEqual(invalid["homebrew"], {
                "status": "error", "error": "invalid_input", "native_code": 0
            })

    def test_pacman_is_opt_in(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            marker = root / "invoked"
            executable = fixture(
                root, "unselected checkupdates", f"open({str(marker)!r}, 'w').close()\n"
            )
            result = self.invoke("--interval-ms", "50", "--checkupdates-bin", executable)
            self.assertEqual(set(self.metrics(result)), DEFAULT_METRICS)
            self.assertFalse(marker.exists())

    def test_pacman_json_selection_and_order(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            metrics = self.metrics(self.invoke(
                "--metric", "pacman", "--metric", "homebrew", "--metric", "load",
                "--metric", "pacman", "--checkupdates-bin", self.pacman(root),
                "--homebrew-bin", self.homebrew(root), "--package-timeout-ms", "2000",
            ))
            self.assertEqual(list(metrics), ["load", "homebrew", "pacman"])
            self.assertEqual(metrics["load"]["status"], "ok")
            self.assertEqual(metrics["homebrew"], HOMEBREW_OK)
            self.assertEqual(metrics["pacman"], PACMAN_OK)

    def test_package_kv_preserves_partial_success(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            fields = self.kv(self.invoke(
                "--metric", "pacman", "--checkupdates-bin", self.pacman(root),
                "--metric", "homebrew", "--homebrew-bin", str(root / "missing"),
                "--format", "kv",
            ))
            self.assertEqual(list(fields), [
                "homebrew.status", "homebrew.error", "homebrew.native_code",
                "pacman.status", "pacman.total",
            ])
            self.assertEqual(fields, {
                "pacman.status": "ok",
                "pacman.total": "2",
                "homebrew.status": "error",
                "homebrew.error": "system_failure",
                "homebrew.native_code": str(errno.ENOENT),
            })

    def test_pacman_no_updates_and_failed_exit(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            empty = fixture(root, "no updates", "sys.exit(2)\n")
            result = self.metrics(self.invoke(
                "--metric", "pacman", "--checkupdates-bin", empty
            ))
            self.assertEqual(result["pacman"], {"status": "ok", "total": 0})
            failed = fixture(root, "failed check", "sys.exit(1)\n")
            result = self.metrics(self.invoke(
                "--metric", "pacman", "--checkupdates-bin", failed
            ), code=1)
            self.assertEqual(result["pacman"], {
                "status": "error", "error": "system_failure", "native_code": 1
            })

    def test_batch_timestamp_includes_package_check(self):
        with tempfile.TemporaryDirectory() as temporary:
            stamp = Path(temporary) / "stamp"
            executable = fixture(
                Path(temporary), "timed brew",
                "import time\nfrom pathlib import Path\n"
                f"Path({str(stamp)!r}).write_text(str(time.time_ns() // 1000000))\n"
                """print('{"formulae":[],"casks":[]}')\n""",
            )
            result = self.invoke("--metric", "load", "--metric", "homebrew",
                                 "--homebrew-bin", executable)
            self.assertEqual(self.metrics(result)["homebrew"]["status"], "ok")
            self.assertGreaterEqual(json.loads(result.stdout)["captured_at_unix_ms"],
                                    int(stamp.read_text()))

    def launch(self, executable, sig, disposition, *extra):
        # Control inheritance even when the test runner started in the background.
        previous = signal.signal(sig, disposition)
        try:
            return subprocess.Popen(
                [BINARY, "sample", "--metric", "homebrew", "--homebrew-bin", executable, *extra],
                stdout=subprocess.PIPE,
            )
        finally:
            signal.signal(sig, previous)

    def test_ignored_signals_remain_ignored(self):
        for sig in INTERRUPTS:
            with self.subTest(sig=sig), tempfile.TemporaryDirectory() as temporary:
                executable = fixture(
                    Path(temporary), "notify parent",
                    f"import os\nos.kill(os.getppid(), {int(sig)})\n"
                    """print('{"formulae":[],"casks":[]}')\n""",
                )
                with self.launch(executable, sig, signal.SIG_IGN) as process:
                    output = process.communicate(timeout=5)[0]
                    self.assertEqual(process.returncode, 0)
                    self.assertEqual(json.loads(output)["metrics"]["homebrew"]["total"], 0)

    def test_interruption_reaps_provider(self):
        for sig in INTERRUPTS:
            with self.subTest(sig=sig), tempfile.TemporaryDirectory() as temporary:
                ready = Path(temporary) / "ready"
                executable = fixture(
                    Path(temporary), "slow brew",
                    "import os, time\nfrom pathlib import Path\n"
                    f"Path({str(ready)!r}).write_text(str(os.getpid()))\ntime.sleep(8)\n",
                )
                marker = Path(temporary) / "unexpected"
                checker = fixture(
                    Path(temporary), "unreached checker", f"open({str(marker)!r}, 'w').close()\n"
                )
                with self.launch(executable, sig, signal.SIG_DFL, "--metric", "pacman",
                                 "--checkupdates-bin", checker) as process:
                    deadline = time.monotonic() + 5
                    while not ready.exists() or not ready.read_text():
                        self.assertLess(time.monotonic(), deadline)
                        time.sleep(0.01)
                    process.send_signal(sig)
                    self.assertEqual(process.communicate(timeout=3)[0], b"")
                    self.assertEqual(process.returncode, -sig)
                    self.assertFalse(marker.exists())
                    with self.assertRaises(ProcessLookupError):
                        os.kill(int(ready.read_text()), 0)

    def test_output_failure(self):
        with tempfile.TemporaryDirectory() as temporary, open(__file__, "rb") as readonly:
            executable = self.homebrew(Path(temporary))
            for fmt in ("json", "kv"):
                result = subprocess.run(
                    [BINARY, "sample", "--metric", "homebrew", "--homebrew-bin", executable,
                     "--format", fmt], stdout=readonly, stderr=subprocess.PIPE, timeout=5
                )
                self.assertEqual(result.returncode, 1)
                self.assertIn(b"cannot write sample", result.stderr)

    def test_package_options_usage(self):
        help_result = self.invoke("--help")
        lines = help_result.stdout.splitlines()
        self.assertIn("statwell snapshot", lines[1])
        self.assertIn("statwell daemon", lines[2])
        self.assertEqual(help_result.returncode, 0)
        self.assertIn("--homebrew-bin", help_result.stdout)
        self.assertIn("--checkupdates-bin", help_result.stdout)
        self.assertIn("--package-timeout-ms", help_result.stdout)
        for value in ("", "99", "60001", "100junk"):
            with self.subTest(value=value):
                invalid = self.invoke("--metric", "load", "--package-timeout-ms", value)
                self.assertEqual(invalid.returncode, 2)
                self.assertEqual(invalid.stdout, "")


if __name__ == "__main__":
    unittest.main()
