"""Simulate sleep in isolated daemon and watcher processes with a test-only clock."""

import json
import os
import platform
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path
from typing import Any

from watch_cli import ReceiverMessages, event_fields, process


def await_rates(runtime: Path, status: str) -> dict[str, Any]:
    """Wait for both rate probes to reach the expected state in one publication."""
    deadline = time.monotonic() + 6
    while time.monotonic() < deadline:
        path = runtime / "snapshot.json"
        if path.exists():
            snapshot: dict[str, Any] = json.loads(path.read_text(encoding="utf-8"))
            if all(snapshot["metrics"][m]["status"] == status for m in ("cpu", "network")):
                return snapshot
        time.sleep(0.02)
    raise AssertionError(f"Rate probes did not reach {status}")


def check_replay(binary: str, receiver: str, runtime: Path, marker: Path) -> None:
    """Wake only the watcher and require registration and replay of both unchanged feeds."""
    name = "statwell_test_" + uuid.uuid4().hex
    env = {**os.environ, "BAR_NAME": name, "STATWELL_TEST_WAKE": str(marker)}
    feeds = ("disk", "battery")
    command = [binary, "watch", "--runtime-dir", str(runtime)]
    for metric in feeds:
        command.extend(["--metric", metric, "--event", metric])
    with process([receiver, name], stdout=subprocess.PIPE) as bar:
        messages = ReceiverMessages(bar)
        messages.wait(lambda line: line == "READY")

        def wait_for_batch() -> None:
            """Check registrations precede both event deliveries."""
            messages.wait(lambda line: line == "--add|event|disk||")
            messages.wait(lambda line: line == "--add|event|battery||")
            messages.wait(lambda line: bool(event_fields(line, "disk")))
            messages.wait(lambda line: bool(event_fields(line, "battery")))

        with process(command, env=env):
            wait_for_batch()
            marker.touch()
            wait_for_batch()


def main() -> int:
    """Check that the same daemon resamples once and rebuilds its rate baselines."""
    binary = sys.argv[1]
    macos = platform.system() == "Darwin"
    with tempfile.TemporaryDirectory() as directory:
        runtime = Path(directory) / "runtime"
        marker = Path(directory) / "daemon-wake"
        command = [
            binary,
            "daemon",
            "--runtime-dir",
            str(runtime),
            "--interface",
            "lo0" if macos else "lo",
        ]
        env = {**os.environ, "STATWELL_TEST_WAKE": str(marker)}
        with process(command, env=env):
            before = await_rates(runtime, "ok")
            if macos:
                check_replay(binary, sys.argv[2], runtime, marker.with_name("watch-wake"))
            marker.touch()
            awake = await_rates(runtime, "error")
            assert awake["instance_id"] == before["instance_id"]
            for metric in ("cpu", "network"):
                assert awake["metrics"][metric]["error"] == "unavailable"
            recovered = await_rates(runtime, "ok")
            for metric in ("disk", "battery"):
                expected = before["metrics"][metric]["sequence"] + 1
                assert awake["metrics"][metric]["sequence"] == expected
                assert recovered["metrics"][metric]["sequence"] == expected
    return 0


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Resume checks require assertions")
    raise SystemExit(main())
