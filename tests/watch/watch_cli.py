"""Exercise watcher arguments and event delivery using a synthetic Mach service."""

import json
import os
import platform
import select
import subprocess
import sys
import tempfile
import time
import uuid
from collections.abc import Iterator, Sequence
from contextlib import contextmanager
from pathlib import Path
from typing import Any, Callable


@contextmanager
def process(arguments: Sequence[str], **options: Any) -> Iterator[subprocess.Popen[bytes]]:
    """Keep a child alive for the test and reap it on context exit."""
    child = subprocess.Popen(arguments, stderr=subprocess.PIPE, **options)
    try:
        yield child
    finally:
        if child.poll() is None:
            child.terminate()
        try:
            child.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            child.kill()
            child.communicate(timeout=5)


class ReceiverMessages:
    """Buffer partial receiver output until a complete matching line arrives."""

    def __init__(self, process: subprocess.Popen[bytes]) -> None:
        """Attach to the synthetic receiver with an empty byte buffer."""
        if process.stdout is None:
            raise ValueError("Receiver stdout must be piped")
        self.output = process.stdout
        self.process = process
        self.pending = b""

    def wait(self, predicate: Callable[[str], bool], timeout: float = 7) -> str:
        """Return the first matching line before the deadline or fail on receiver exit."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            while b"\n" in self.pending:
                raw, self.pending = self.pending.split(b"\n", 1)
                line = raw.decode("utf-8")
                if predicate(line):
                    return line
            if self.process.poll() is not None:
                raise AssertionError("Synthetic Mach receiver exited")
            if select.select([self.output], [], [], 0.1)[0]:
                self.pending += os.read(self.output.fileno(), 65_536)
        raise AssertionError("Expected Mach message was not received")


def event_fields(line: str, name: str = "test_event") -> dict[str, str]:
    """Decode a test event or return an empty mapping for unrelated messages."""
    tokens = line.split("|")
    if tokens[:2] != ["--trigger", name] or tokens[-2:] != ["", ""]:
        return {}
    return dict(token.split("=", 1) for token in tokens[2:-2])


def wait_snapshot(runtime: Path, daemon: subprocess.Popen[bytes]) -> dict[str, Any]:
    """Wait until the publisher produces a successful CPU reading."""
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        if daemon.poll() is not None:
            raise AssertionError("Daemon exited before the watch test")
        try:
            doc = json.loads((runtime / "snapshot.json").read_text(encoding="utf-8"))
            if doc["metrics"]["cpu"]["status"] == "ok":
                return doc
        except FileNotFoundError:
            pass
        time.sleep(0.02)
    raise AssertionError("Daemon did not publish CPU data")


def wait_diagnostic(watcher: subprocess.Popen[bytes], expected: bytes, timeout: float = 5) -> None:
    """Accumulate stderr until the expected diagnostic arrives or time runs out."""
    if watcher.stderr is None:
        raise ValueError("Watcher stderr must be piped")
    received = b""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if expected in received:
            return
        assert watcher.poll() is None, received
        if select.select([watcher.stderr], [], [], 0.1)[0]:
            received += os.read(watcher.stderr.fileno(), 65_536)
    raise AssertionError(f"Expected {expected!r} in {received!r}")


def check_cache_recovery(binary: str, receiver_binary: str, parent: Path) -> None:
    """A fixable cache failure names its cause and watching resumes after the repair."""
    runtime = parent / "unsafe"
    runtime.mkdir()
    runtime.chmod(0o755)
    name = "statwell_test_" + uuid.uuid4().hex
    with process([receiver_binary, name], stdout=subprocess.PIPE) as receiver:
        messages = ReceiverMessages(receiver)
        messages.wait(lambda message: message == "READY")
        watcher_command = [binary, "watch", "--metric", "cpu", "--event", "test_event"]
        with process(
            [*watcher_command, "--runtime-dir", str(runtime)],
            env={**os.environ, "BAR_NAME": name},
            stdout=subprocess.DEVNULL,
        ) as watcher:
            wait_diagnostic(watcher, b"snapshot read failed: runtime directory requires")
            runtime.chmod(0o700)
            with process(
                [binary, "daemon", "--runtime-dir", str(runtime)], stdout=subprocess.DEVNULL
            ):
                messages.wait(lambda message: event_fields(message).get("status") == "ok")
                wait_diagnostic(watcher, b"delivery recovered")


def check_partial_delivery(binary: str, receiver: str, runtime: Path) -> None:
    """Fill the queue mid-batch and require registration and replay in order."""
    name = "statwell_test_" + uuid.uuid4().hex
    feeds = ("disk", "load", "cpu")
    command = [binary, "watch", "--runtime-dir", str(runtime)]
    for metric in feeds:
        command.extend(["--metric", metric, "--event", metric])
    with process([receiver, name, "--pause"], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as bar:
        messages = ReceiverMessages(bar)
        messages.wait(lambda line: line == "READY")
        with process(
            command, env={**os.environ, "BAR_NAME": name}, stdout=subprocess.DEVNULL
        ) as watcher:
            wait_diagnostic(watcher, b"Mach delivery failed")
            assert bar.stdin is not None
            bar.stdin.write(b"g")
            bar.stdin.flush()
            for batch in (feeds[:1], feeds):
                for metric in feeds:
                    assert messages.wait(bool) == f"--add|event|{metric}||"
                for metric in batch:
                    assert event_fields(messages.wait(bool), metric)
            wait_diagnostic(watcher, b"delivery recovered")


def check_missing_provider(binary: str, receiver: str, runtime: Path) -> None:
    """Stop the publisher after a missing metric and observe the slower cache retry."""
    name = "statwell_test_" + uuid.uuid4().hex
    command = [
        binary,
        "watch",
        "--metric",
        "pacman",
        "--event",
        "missing",
        "--runtime-dir",
        str(runtime),
    ]
    with process([receiver, name], stdout=subprocess.PIPE) as bar:
        ReceiverMessages(bar).wait(lambda line: line == "READY")
        with process(
            [binary, "daemon", "--runtime-dir", str(runtime)], stdout=subprocess.DEVNULL
        ) as daemon:
            wait_snapshot(runtime, daemon)
            with process(
                command, env={**os.environ, "BAR_NAME": name}, stdout=subprocess.DEVNULL
            ) as watcher:
                wait_diagnostic(
                    watcher, b"selected metric absent; waiting for publication (pacman)"
                )
                start = time.monotonic()
                daemon.terminate()
                wait_diagnostic(watcher, b"snapshot absent")
                assert time.monotonic() - start >= 1.5


def main() -> int:
    """Check watch argument errors and platform-specific delivery behavior."""
    binary = sys.argv[1]
    command = [binary, "watch", "--metric", "cpu", "--event", "test_event"]
    isolated = {**os.environ, "BAR_NAME": "statwell_test_" + uuid.uuid4().hex}
    for options in (
        [],
        ["--event", "test"],
        ["--metric", "cpu"],
        ["--metric", "bad", "--event", "test"],
        ["--metric", "load", "--event", "--trigger"],
        [*command[2:], "--runtime-dir", ""],
        [*command[2:], "--metric", "load"],
        [*command[2:], "--metric", "cpu", "--event", "other"],
        [*command[2:], "--metric", "load", "--event", "test_event"],
        ["--metric", "cpu", "--metric", "load", "--event", "a", "--event", "b"],
    ):
        invalid = subprocess.run(
            [binary, "watch", *options], env=isolated, capture_output=True, timeout=3
        )
        assert invalid.returncode == 2
        assert not invalid.stdout
    # No service exists under this name, so the path has to be rejected before any lookup.
    for options, environment in (
        (["--runtime-dir", "relative"], {}),
        ([], {"TMPDIR": "relative", "XDG_RUNTIME_DIR": "relative"}),
    ):
        relative = subprocess.run(
            [*command, *options], env={**isolated, **environment}, capture_output=True, timeout=3
        )
        assert (relative.returncode, relative.stdout) == (2, b"")
        assert relative.stderr == b"statwell: runtime directory requires an absolute path\n"
    if platform.system() != "Darwin":
        result = subprocess.run(command, capture_output=True, text=True, timeout=3)
        assert result.returncode == 2
        assert not result.stdout
        assert "available on macOS only" in result.stderr
        return 0

    invalid_bar = subprocess.run(
        command, env={**isolated, "BAR_NAME": "invalid name"}, capture_output=True, timeout=3
    )
    assert invalid_bar.returncode == 2
    receiver_binary = sys.argv[2]
    saturated = subprocess.run(
        [receiver_binary, "statwell_test_" + uuid.uuid4().hex, "--test-timeout"],
        capture_output=True,
        timeout=5,
        check=True,
    )
    assert saturated.stdout == b"--add|event|test_event||\n" * 2
    name = isolated["BAR_NAME"]
    with tempfile.TemporaryDirectory(prefix="statwell-watch-") as directory:
        check_cache_recovery(binary, receiver_binary, Path(directory))
        check_missing_provider(binary, receiver_binary, Path(directory) / "missing")
        runtime = Path(directory) / "runtime"
        daemon_command = [binary, "daemon", "--runtime-dir", str(runtime)]
        command.extend(["--runtime-dir", str(runtime)])
        # An absent provider must not block either system metric.
        command.extend(["--metric", "pacman", "--event", "missing_event"])
        command.extend(["--metric", "load", "--event", "load_event"])
        with process(daemon_command, stdout=subprocess.DEVNULL) as daemon:
            snapshot = wait_snapshot(runtime, daemon)
            check_partial_delivery(binary, receiver_binary, runtime)
            with process(command, env=isolated, stdout=subprocess.DEVNULL) as watcher:
                time.sleep(0.2)
                assert watcher.poll() is None, "Watcher exited before the receiver registered"
                for _ in range(2):
                    with process([receiver_binary, name], stdout=subprocess.PIPE) as receiver:
                        messages = ReceiverMessages(receiver)
                        messages.wait(lambda message: message == "READY")
                        messages.wait(lambda message: message == "--add|event|test_event||")
                        messages.wait(lambda message: message == "--add|event|missing_event||")
                        messages.wait(lambda message: message == "--add|event|load_event||")
                        event = event_fields(
                            messages.wait(
                                lambda message: event_fields(message).get("status") == "ok"
                            )
                        )
                        assert event["instance_id"] == snapshot["instance_id"]
                        assert int(event["sequence"]) >= snapshot["metrics"]["cpu"]["sequence"]
                        assert event["refreshing"] == "false"
                        assert 0 <= float(event["total_percent"]) <= 100
                        load = event_fields(
                            messages.wait(lambda line: bool(event_fields(line, "load_event"))),
                            "load_event",
                        )
                        assert load["instance_id"] == event["instance_id"]
                        assert load["captured_at_unix_ms"] == event["captured_at_unix_ms"]
                        assert float(load["one_minute"]) >= 0
                assert watcher.poll() is None, "Watcher exited during receiver recovery"

    return 0


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Watch checks require assertions")
    raise SystemExit(main())
