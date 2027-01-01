# SketchyBar Integration

On macOS, `statwell watch` forwards one or more metrics from the active daemon
cache to distinct SketchyBar events. See the
[build instructions](../README.md#build-and-take-a-sample).

## Display CPU Usage

With SketchyBar running under its default service name, start the foreground
daemon from the checkout root.

```sh
./builds/debug/statwell daemon
```

Save this subscriber as `plugins/statwell-cpu.sh` under the SketchyBar configuration directory.

```sh
#!/bin/sh
label='CPU —'
if [ "${status:-}" = ok ] && [ -n "${total_percent:-}" ] &&
   [ "${value_at_unix_ms:-0}" -gt 0 ]; then
    now_ms=$(( $(date +%s) * 1000 ))
    age_ms=$((now_ms - value_at_unix_ms))
    # The clock rounds down to the start of the current second.
    if [ "$age_ms" -ge -999 ] && [ "$age_ms" -lt "${max_age_ms:-0}" ]; then
        label=$(LC_ALL=C printf 'CPU %.0f%%' "$total_percent")
    fi
fi
exec sketchybar --set "$NAME" label="$label"
```

Register the [custom event](https://felixkratz.github.io/SketchyBar/config/events), add the item and subscribe. SketchyBar supplies `CONFIG_DIR` when it runs the script.

```sh
sketchybar --add event statwell_cpu \
    --add item statwell.cpu right \
    --set statwell.cpu label='CPU —' script='/bin/sh "$CONFIG_DIR/plugins/statwell-cpu.sh"' \
    --subscribe statwell.cpu statwell_cpu
```

Run the foreground watcher from the checkout root in a second terminal.

```sh
./builds/debug/statwell watch --metric cpu --event statwell_cpu
```

Set `BAR_NAME` in the watcher's environment when the bar uses a different
service name, and target that bar when configuring its item. Bar and event names
must be 1 to 64 ASCII letters, digits, underscores, dots or hyphens, with no
leading `--`. When using `--runtime-dir PATH`, pass the same absolute, owner-only
path to the daemon and watcher. Watch exits with status 2 if the selected or
default runtime directory is relative.

The system metrics are `cpu`, `memory`, `load`, `disk`, `battery` and `network`.
Select the filesystem or network interface on the daemon with `--disk-path` or
`--interface`. To watch `homebrew` or `pacman`, enable it with `--provider` on the
daemon. See [Package Providers](Package-Providers.md).

## Watch Several Metrics

Repeat the metric and event pair to share one process, one cache read per iteration
and one connection to the bar. Each pair must have a unique metric and a unique
event name. Incomplete pairs and repeated names exit with status 2.

```sh
./builds/debug/statwell watch \
  --metric cpu --event statwell_cpu \
  --metric network --event statwell_network \
  --metric battery --event statwell_battery \
  --metric homebrew --event statwell_homebrew
```

All events in a batch use the same snapshot and clock reading. Each event tracks
changes independently. A missing provider leaves the other feeds active.
After a connection failure, the watcher registers all events again and replays
the available metrics. Subscribers may receive duplicates after a partial send.

## Event Fields

SketchyBar receives registration arguments `--add event NAME` and trigger
arguments `--trigger NAME` followed by `key=value` pairs. Watch sends these
directly to the macOS Mach service `git.felix.<bar-name>`. Arguments are
NUL-delimited with a trailing empty argument. SketchyBar exposes the fields as
strings in the subscriber's environment. Delivery is best effort.

| Field | Meaning |
| --- | --- |
| `instance_id` | Publisher identity. Changes on daemon restart. |
| `captured_at_unix_ms` | Snapshot publication time in Unix milliseconds. |
| `sequence` | Attempt counter for this metric within the publisher instance. Zero means no completed attempt. |
| `status` | `ok`, `error` or `unavailable`. Describes the attempt state. |
| `sampled_at_unix_ms` | Completion time of the latest attempt, or zero before the first completion. |
| `value_at_unix_ms` | Completion time of the last successful attempt, or zero if no value exists. |
| `max_age_ms` | Freshness limit for the value in milliseconds. |
| `refreshing` | `true` or `false`. A package check in progress sets it to `true`. |
| `error`, `native_code` | Present when the record carries a probe error. |

When a value exists, its fields are included by name, such as `total_percent`
for CPU or `total` for package counts. A failed attempt can still carry the
previous successful value. Use the field names and units in the
[Snapshot Protocol](Snapshot-Protocol.md).

## Replay and Freshness

Watch registers on startup and sends the current record as soon as it becomes
available. It sends again when the publisher instance, metric sequence, refresh
state or freshness changes. It registers and replays the current record about
every 30 seconds, including for items that subscribe late. A Mach failure
triggers a reconnect with delays of 1, 2, 4, 8, 16 and then 30 seconds. After
reconnecting, watch registers all events again and replays every available
record, including any delivered before a failure partway through a batch.
Subscribers should handle repeated records idempotently.

During a bar restart, a send to the old service can fail before the new
service becomes available. A surviving watcher logs `delivery recovered` after
a successful batch. If the bar replaces the watcher too, the new process
starts with no error history. Check that events resume before treating the
previous process's last diagnostic as an ongoing failure.

On detecting [system resume](Snapshot-Protocol.md#system-sleep-and-resume),
the watcher registers all events again at the next loop iteration. An existing
retry delay can postpone this check. The first replay can precede the daemon's
new sweep, so subscribers should still check value age.

After a successful read with at least one selected metric, watch uses
`kqueue` to observe the validated snapshot file. Replacing the file wakes the
watcher. It allows two closely spaced publications after an idle period, then
coalesces sustained bursts to one read per 200 ms. Intermediate samples can
be skipped. If notifications fail, watch polls every 200 ms. Freshness
transitions and periodic registration can shorten either wait.

Even without notifications, watch rechecks the publication and the sleep
clock after waiting at most one second during normal operation. Each read validates
the runtime path, lease and file permissions. Only identical bytes reuse a
decoded snapshot. Watch holds no publisher lease while waiting. A missing
or invalid publication, or one lacking all selected metrics, still results
in a two-second retry delay.

Compute age from the value timestamp and the current Unix time. With a
millisecond clock, a value is fresh when it exists and its age is nonnegative
and less than `max_age_ms`. An expiry trigger carries the same value fields
and attempt status. Watch allows an extra second before sending it so
subscribers with whole-second clocks can detect expiration.

When the daemon stops, watch waits for a new publication. Stopping either
process leaves the item in place and sends no clearing event. To clear a label
even when events stop, retain the last value and its freshness fields in the
subscriber and have a periodic update check their age. Recreate the item and
its subscription in your bar configuration if the bar restarts. Stop either
foreground process with Ctrl-C and remove the example item with
`sketchybar --remove statwell.cpu`.

## Troubleshooting

| Diagnostic or Symptom | Check |
| --- | --- |
| `Mach service unavailable` or `Mach delivery failed` | Confirm the bar is running in the same login session and `BAR_NAME` matches its service. Watch retries automatically. It reads the cache only after reaching the bar, so this message can precede a cache error. |
| `snapshot absent` or `snapshot read failed: REASON` | Watch keeps retrying, so correct the reported cause without restarting it. To check the cache separately, run `./builds/debug/statwell snapshot --cached-only` with the same runtime directory. Exit 1 with empty output means no active publication. Exit 3 reports a cache or path error. |
| `selected metric absent` | Check the selected metric against the cached snapshot. Package metrics appear only when their providers are enabled. |
| The watcher runs but the item is blank | Check the event subscription, script path and SketchyBar CLI availability in the script's environment. CPU can report `error=unavailable` while establishing its first baseline. |
| Exit status 2 | Check `./builds/debug/statwell watch --help`, both names, the runtime directory and the platform. |
