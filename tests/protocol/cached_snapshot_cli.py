"""Exercise cache reads with simulated leases and unsafe runtime directories."""

import fcntl
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


class CachedSnapshot(unittest.TestCase):
    """Distinguish a missing publication from a cache access error."""

    def setUp(self) -> None:
        """Reserve a private runtime location and register cleanup for the test."""
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.runtime = Path(directory.name) / "runtime"

    def read(self, *args: str) -> subprocess.CompletedProcess[bytes]:
        """Request a snapshot from this test's runtime directory."""
        return subprocess.run(
            [BINARY, "snapshot", "--runtime-dir", str(self.runtime), *args],
            capture_output=True,
            timeout=5,
        )

    def test_absence_and_idle_cache(self) -> None:
        """Treat a missing directory or an idle publisher as a cache miss."""
        missing = self.read("--cached-only")
        self.assertEqual((missing.returncode, missing.stdout, missing.stderr), (1, b"", b""))
        self.assertFalse(self.runtime.exists())
        self.runtime.mkdir(mode=0o700)
        lock = self.runtime / "daemon.lock"
        lock.touch(mode=0o600)
        snapshot = self.runtime / "snapshot.json"
        snapshot.touch(mode=0o600)
        snapshot.write_bytes(b'{"unpublished":true}')
        self.assertEqual(self.read("--cached-only").returncode, 1)
        self.assertEqual(self.read().returncode, 0)

    def test_active_writer_and_validation(self) -> None:
        """Serve a valid active publication and reject malformed cached data."""
        reference = self.read()
        self.assertEqual(reference.returncode, 0, reference.stderr)
        document = json.loads(reference.stdout)
        document["extension"] = {"new_field": 5}
        data = json.dumps(document, indent=2).encode()
        self.runtime.mkdir(mode=0o700)
        lock = self.runtime / "daemon.lock"
        lock.touch(mode=0o600)
        with lock.open("r+") as writer:
            fcntl.flock(writer, fcntl.LOCK_EX)
            snapshot = self.runtime / "snapshot.json"
            snapshot.touch(mode=0o600)
            snapshot.write_bytes(data)
            cached = self.read("--cached-only", "--disk-path", "/missing", "--interface", "missing")
            self.assertEqual(cached.returncode, 0, cached.stderr)
            self.assertEqual(cached.stdout, data)
            with Path(os.devnull).open("rb") as read_only:
                failed = subprocess.run(
                    [BINARY, "snapshot", "--runtime-dir", str(self.runtime), "--cached-only"],
                    stdout=read_only,
                    stderr=subprocess.PIPE,
                    timeout=5,
                )
            self.assertEqual(failed.returncode, 1)
            self.assertIn(b"cannot write snapshot", failed.stderr)
            snapshot.write_bytes(b'{"schema_version":1,"metrics":[]}')
            self.assert_cache_error(b"schema")
            snapshot.chmod(0o644)
            self.assert_cache_error(b"mode 0600")

    def assert_cache_error(self, reason: bytes) -> None:
        """Check that the cache failure reports its cause without emitting data."""
        for options in [(), ("--cached-only",)]:
            result = self.read(*options)
            self.assertEqual((result.returncode, result.stdout), (3, b""))
            self.assertIn(b"cannot read snapshot cache", result.stderr)
            self.assertIn(reason, result.stderr)

    def test_unsafe_directory(self) -> None:
        """Reject a runtime directory with excessive permissions."""
        self.runtime.mkdir()
        self.runtime.chmod(0o755)
        self.assert_cache_error(b"mode 0700")


if __name__ == "__main__":
    BINARY = sys.argv.pop(1)
    unittest.main()
