# Package Providers

StatWell can count available Homebrew and Pacman updates. Both providers are opt-in.

## Commands and Options

| Command | Provider Option | Behavior |
| --- | --- | --- |
| `statwell sample` | `--metric homebrew` or `--metric pacman` | Samples selected system metrics first, then runs Homebrew and Pacman in that order. The batch timestamp follows the last check. JSON and KV output include a status for each selected metric. |
| `statwell snapshot` | `--provider homebrew` or `--provider pacman` | Uses the active daemon's snapshot when available. On direct fallback, runs selected providers concurrently once and samples system metrics afterward. `--cached-only` skips fallback. |
| `statwell daemon` | `--provider homebrew` or `--provider pacman` | Starts a background worker for each enabled provider. System sampling continues while package checks run. |
| `statwell refresh` | `--provider homebrew` or `--provider pacman` | Queues a check for one enabled provider in the active daemon. The client runs no package command. |

Repeat `--metric` or `--provider` to select both providers for `sample`, `snapshot`, or `daemon` as shown above. Use the same `--runtime-dir PATH` for the daemon, snapshot readers, and refresh clients if you override the default runtime directory. For cache paths, snapshot fields, and reader behavior, see the [snapshot protocol](Snapshot-Protocol.md). On macOS, [SketchyBar watch](SketchyBar-Integration.md) can subscribe to a provider via `--metric NAME`.

### Executable Paths and Side Effects

| Provider | Default Executable | Override | Command Arguments | Successful Counts |
| --- | --- | --- | --- | --- |
| `homebrew` | `/opt/homebrew/bin/brew` | `--homebrew-bin PATH` | `outdated --json=v2` | `formulae`, `casks`, and their sum `total` |
| `pacman` | `/usr/bin/checkupdates` | `--checkupdates-bin PATH` | `--nocolor` | `total` |

Supply a trusted absolute executable path. The path overrides are accepted by `sample`, `snapshot`, and `daemon`. A relative path is an `invalid_input` metric error when the corresponding provider runs under `sample`. `snapshot` and `daemon` reject a relative override as an argument error.

Commands run with the caller's privileges, working directory, and environment. StatWell sets `HOMEBREW_NO_AUTO_UPDATE=1` for the Homebrew child, so counts can reflect stale metadata. Homebrew must exit with status 0 and return JSON with `formulae` and `casks` arrays. Empty arrays give zero counts. Pacman's `checkupdates` can access the network to synchronize its separate package database. With status 0, each `name current -> available` row contributes one update. Empty output with status 0 or 2 gives a successful zero count. Malformed output and other command failures produce metric errors.

### Deadlines and Cancellation

`--package-timeout-ms N` sets an output collection deadline of 100 to 60000 ms per provider, with a default of 10000 ms. Cleanup and parsing can extend the total runtime. Each check gets its own deadline, including sequential checks in `sample`. Stdout is capped at 4 MiB per command, and stdin and stderr are redirected to `/dev/null`. The metric reports failures through `error` and `native_code`. A timeout reports `system_failure` with `ETIMEDOUT`, and output above the cap reports `system_failure` with `EOVERFLOW`.

The supplied macOS [launch agents](Architecture-Overview.md#user-service-templates) run as `Background` jobs, so macOS can throttle the daemon and its provider commands. If a check times out under launchd but succeeds in a terminal, raise `--package-timeout-ms` in the agent's arguments.

During a package check, SIGINT, SIGQUIT, SIGTERM, or SIGHUP causes a foreground `sample` or direct `snapshot` to cancel its checks, clean up the child process groups, and re-raise the signal before writing output. The daemon handles these signals by canceling and joining its workers, removing its snapshot, and exiting with status 0. Signals inherited as ignored remain ignored.

Cleanup requires StatWell to handle the signal. After SIGKILL or a crash, a provider command can keep running without a deadline. Find and stop it before starting another check.

## Cadence, Freshness, and Refresh

The daemon checks enabled providers at startup. After a successful check, it waits 15 minutes for Homebrew or one hour for Pacman before the next check. Use `--cadence NAME=MS` with an enabled provider to set 100 to 3600000 ms. The wait starts at completion. Consecutive failures retry after 30, 60, 120, and then 300 seconds. A success resets the retry delay. `max_age_ms` is three times the configured cadence, including during retries. On a direct snapshot, a cadence override sets freshness metadata only. Cached snapshots use the daemon's settings.

Before a provider first completes, its record has `status=unavailable` and `sequence=0`. `refreshing` is true while a check runs, and each completed attempt increments the sequence. A failed check updates the status and error fields and keeps the last successful counts and `value_at_unix_ms`, if present. To determine freshness, check for a value and compare its age with `max_age_ms`. The status describes the most recent attempt.

`statwell refresh --provider NAME` makes the provider eligible to run immediately, even during the retry wait. Each provider can have one check running and one follow-up pending. Requests coalesce while a follow-up is pending. A successful request returns immediately with empty stdout. Follow the provider's `sequence` in `statwell snapshot --cached-only` to observe completed attempts. Requests are tied to the daemon's `instance_id` and expire on restart. The runtime directory reserves `refresh.<provider>.<instance-id>` for request files. The exclusive owner cleans up abandoned empty requests with generated instance IDs at startup.

## Exit Status

| Command | `0` | `1` | `2` | `3` |
| --- | --- | --- | --- | --- |
| `sample` | At least one selected metric succeeded and output was written | All selected metrics failed or the output write failed | Invalid arguments | |
| `snapshot` | Snapshot written, including snapshots with individual metric errors | No active snapshot in `--cached-only` mode, or sampling or output failed | Invalid arguments | Unsafe runtime path or invalid active cache |
| `daemon` | Clean shutdown | Startup or publication failure | Invalid arguments | |
| `refresh` | Request queued or coalesced | Daemon absent, provider disabled, unsafe runtime path, or queue error | Invalid arguments | |

## Try Both Providers With Fixtures

Run the following from the checkout root after [building StatWell](../README.md#build-and-take-a-sample). The example uses synthetic executable outputs, a temporary runtime directory, and Python 3 to read snapshots. The first command shows Homebrew and Pacman counts in KV format. The daemon example waits for Homebrew's first successful attempt, queues a refresh, and waits for its next completion.

```sh
(
  set -eu
  work=$(mktemp -d "${TMPDIR:-/tmp}/statwell-example.XXXXXXXX")
  daemon_pid=
  cleanup() {
    if [ -n "$daemon_pid" ]; then
      kill -TERM "$daemon_pid" 2>/dev/null || true
      wait "$daemon_pid" || true
    fi
    rm -rf "$work"
  }
  trap cleanup EXIT

  cat > "$work/brew" <<'EOF'
#!/bin/sh
printf '%s\n' '{"formulae":[{}],"casks":[]}'
EOF
  cat > "$work/checkupdates" <<'EOF'
#!/bin/sh
printf '%s\n' 'example 1.0 -> 1.1'
EOF
  chmod 700 "$work/brew" "$work/checkupdates"

  ./builds/debug/statwell sample --format kv --metric homebrew --metric pacman \
    --homebrew-bin "$work/brew" --checkupdates-bin "$work/checkupdates"

  ./builds/debug/statwell daemon --runtime-dir "$work/runtime" --provider homebrew \
    --homebrew-bin "$work/brew" &
  daemon_pid=$!

  wait_for_check() {
    for attempt in 1 2 3 4 5; do
      if snapshot=$(./builds/debug/statwell snapshot --cached-only --runtime-dir "$work/runtime") &&
         printf '%s\n' "$snapshot" | python3 -c '
import json, sys
record = json.load(sys.stdin)["metrics"]["homebrew"]
if record["status"] != "ok" or record["sequence"] < int(sys.argv[1]):
    sys.exit(1)
print(record["sequence"], record["value"])
' "$1"; then
        return 0
      fi
      sleep 1
    done
    return 1
  }

  wait_for_check 1
  ./builds/debug/statwell refresh --runtime-dir "$work/runtime" --provider homebrew
  wait_for_check 2
)
```
