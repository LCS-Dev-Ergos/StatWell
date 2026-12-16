# Snapshot Protocol

StatWell exposes a version 1 JSON snapshot through `statwell snapshot`. The command reads the active publication from `statwell daemon` when one exists. On a cache miss it collects a one-shot snapshot, unless `--cached-only` is set. See the [README](../README.md#build-and-take-a-sample) for build instructions.

## Document Fields

| Field | Type and Meaning |
| --- | --- |
| `schema_version` | Integer `1`. |
| `instance_id` | Opaque nonempty string without ASCII control characters or DEL. A daemon run or a direct invocation generates a new identifier. |
| `sequence` | Positive unsigned 64-bit publication counter scoped to `instance_id`. Each instance starts at `1`. |
| `captured_at_unix_ms` | Nonnegative signed 64-bit Unix milliseconds at batch completion for a direct snapshot or just before publication for a daemon snapshot. |
| `metrics` | Object keyed by metric name. It contains `cpu`, `memory`, `load`, `disk`, `battery` and `network`. The `homebrew` and `pacman` records appear only when selected by the publisher or direct invocation. |

Each metric record has the following fields. Attempt counters are independent of one another and of the publication counter. A single publication can carry changes to several metrics.

| Field | Type and Meaning |
| --- | --- |
| `sequence` | Unsigned 64-bit attempt counter. Zero means no completed attempt. |
| `sampled_at_unix_ms` | Nonnegative signed 64-bit Unix milliseconds at completion of the latest attempt, or zero before the first completion. |
| `value_at_unix_ms` | Nonnegative signed 64-bit Unix milliseconds at completion of the last successful attempt, or zero when `value` is absent. |
| `max_age_ms` | Positive signed 64-bit age limit in milliseconds. Publishers use three times the configured cadence. |
| `sample_duration_us` | Nonnegative signed 64-bit elapsed microseconds for the latest attempt, measured with a monotonic clock. For direct CPU and network readings it describes the latest counter read and its calculations, excluding the wait between reads. Defaults to zero when omitted. |
| `status` | String `ok`, `error` or `unavailable`. |
| `refreshing` | Boolean. True while the publisher has a provider check in flight. Any attempt metadata and value still describe completed checks. Defaults to false when omitted. |
| `error` | Required for `error` status. One of `unavailable`, `unsupported`, `invalid_input` or `system_failure`. |
| `native_code` | Signed native `int` diagnostic for `error` status. Defaults to zero when omitted. Its interpretation depends on the probe. |
| `value` | Metric-specific object present exactly when `value_at_unix_ms` is positive. |

| Status | Required State |
| --- | --- |
| `ok` | Positive attempt counter and equal positive attempt and value timestamps. A value is present. |
| `error` | Positive attempt counter and attempt timestamp. A retained value is possible from attempt `2` onward. With no successful attempt, the value is omitted and its timestamp is zero. |
| `unavailable` | Zero attempt counter and both timestamps zero. The value is omitted. A newly started provider check has this status with `refreshing` set to true. |

Only `error` records carry `error` or `native_code`. Direct snapshots carry no history from earlier invocations. The daemon keeps the last successful value and its timestamp through subsequent failed attempts until a success replaces it or the instance ends.

## Value Fields

Counts and bytes use JSON integers. CPU percentages, load averages and network rates use finite JSON numbers.

| Metric | Fields and Bounds |
| --- | --- |
| `cpu` | `user_percent`, `system_percent` and `total_percent`, each from 0 through 100. |
| `memory` | Unsigned 64-bit `total_bytes`, `used_bytes` and `available_bytes`. The total is positive, used bytes do not exceed it, and available bytes equal total minus used. `pressure` is `unknown`, `normal`, `warning` or `critical`. |
| `load` | Nonnegative `one_minute`, `five_minutes` and `fifteen_minutes` load averages. |
| `disk` | Unsigned 64-bit `total_bytes` and `available_bytes` for the selected filesystem. The total is positive and available bytes do not exceed it. |
| `battery` | Integer `percent` from 0 through 100, and booleans `charging` and `external_power`. |
| `network` | Nonnegative `download_bytes_per_second` and `upload_bytes_per_second` for the selected interface. |
| `homebrew` | Unsigned 32-bit `total`, `formulae` and `casks` counts. StatWell emits both breakdown fields. The decoder accepts an older total-only record. When present, both counts are required and their sum equals `total`. |
| `pacman` | Unsigned 32-bit `total` count. |

## Freshness and Validation

Check for `value` and use `value_at_unix_ms` to calculate its age. A value is fresh while `0 <= now_unix_ms - value_at_unix_ms < max_age_ms`. Handle a future timestamp as a clock discrepancy. The latest status describes the attempt, and a retained value can remain fresh after an error. Recalculate age when displaying previously read values, including after a daemon stops. An active lease can persist while the daemon is stalled or suspended.

Wall-clock timestamps can move backward. Use `instance_id` and the relevant `sequence` to detect progress. A new instance resets both kinds of counter. Consumers that need exact byte counts or counters should use a JSON parser that preserves 64-bit integers.

StatWell's decoder accepts a single JSON object up to 128 KiB inclusive and at most 32 nested containers, counting the root. It rejects duplicate keys, raw NUL bytes, unsupported versions and invalid known fields. Unknown fields and metric names are ignored after parsing, so they must also conform to the JSON and resource limits. A cache hit returns the original bytes after validation.

## Complete Example

This synthetic publication includes a retained disk value, two system errors without values, a provider whose first check is in progress and a successful zero count.

```json
{
  "schema_version": 1,
  "instance_id": "1-a-0",
  "sequence": 3,
  "captured_at_unix_ms": 1700000002000,
  "metrics": {
    "cpu": {"sequence": 2, "sampled_at_unix_ms": 1700000002000, "value_at_unix_ms": 1700000002000, "max_age_ms": 6000, "sample_duration_us": 18, "status": "ok", "refreshing": false, "value": {"user_percent": 9.5, "system_percent": 2.5, "total_percent": 12}},
    "memory": {"sequence": 1, "sampled_at_unix_ms": 1700000000000, "value_at_unix_ms": 1700000000000, "max_age_ms": 15000, "sample_duration_us": 24, "status": "ok", "refreshing": false, "value": {"total_bytes": 8589934592, "used_bytes": 2147483648, "available_bytes": 6442450944, "pressure": "normal"}},
    "load": {"sequence": 1, "sampled_at_unix_ms": 1700000000000, "value_at_unix_ms": 1700000000000, "max_age_ms": 15000, "sample_duration_us": 4, "status": "ok", "refreshing": false, "value": {"one_minute": 0.6, "five_minutes": 0.4, "fifteen_minutes": 0.2}},
    "disk": {"sequence": 2, "sampled_at_unix_ms": 1700000002000, "value_at_unix_ms": 1700000000000, "max_age_ms": 6000, "sample_duration_us": 8, "status": "error", "refreshing": false, "error": "system_failure", "native_code": 2, "value": {"total_bytes": 107374182400, "available_bytes": 42949672960}},
    "battery": {"sequence": 1, "sampled_at_unix_ms": 1700000000000, "value_at_unix_ms": 0, "max_age_ms": 90000, "sample_duration_us": 12, "status": "error", "refreshing": false, "error": "unsupported", "native_code": 0},
    "network": {"sequence": 2, "sampled_at_unix_ms": 1700000002000, "value_at_unix_ms": 0, "max_age_ms": 6000, "sample_duration_us": 1, "status": "error", "refreshing": false, "error": "invalid_input", "native_code": 0},
    "homebrew": {"sequence": 0, "sampled_at_unix_ms": 0, "value_at_unix_ms": 0, "max_age_ms": 2700000, "sample_duration_us": 0, "status": "unavailable", "refreshing": true},
    "pacman": {"sequence": 1, "sampled_at_unix_ms": 1700000000050, "value_at_unix_ms": 1700000000050, "max_age_ms": 10800000, "sample_duration_us": 48000, "status": "ok", "refreshing": false, "value": {"total": 0}}
  }
}
```

## Daemon and Cadence

Run `statwell daemon` in the foreground and give readers the same `--runtime-dir PATH`. The daemon attempts all system metrics at startup. CPU and a configured network interface can report `error` with `error` set to `unavailable` while their first readings establish counter baselines. Direct snapshots take the two CPU and configured network readings across a shared 200 ms interval when a baseline is available. If no interface is supplied, the network record carries `invalid_input`. `--disk-path PATH` chooses a filesystem, with the home directory as the default and `/` as the fallback when `HOME` is unset or empty.

| Metric | Default Cadence | Default `max_age_ms` |
| --- | ---: | ---: |
| `cpu`, `network` | 2 s | 6000 |
| `memory`, `load` | 5 s | 15000 |
| `battery` | 30 s | 90000 |
| `disk` | 60 s | 180000 |
| `homebrew` | 15 min | 2700000 |
| `pacman` | 60 min | 10800000 |

Set `--cadence NAME=MS` on `daemon` or `snapshot` with an integer from 100 through 3600000 milliseconds inclusive. Repeat to set several periods. The last setting for each metric wins. A provider cadence requires the corresponding `--provider NAME`. After a pause, the daemon samples each overdue system metric once and schedules the next attempt from completion. For direct snapshots, cadences set freshness metadata only. For cached reads, the publisher's selections and cadences apply.

Providers are opt-in. The daemon checks each enabled provider on its own worker, with the cadence applying after success and separate retry delays after failure. Direct snapshots run selected providers concurrently before collecting system metrics. See [Package Providers](Package-Providers.md) for deadlines, retries and refresh commands, and [SketchyBar Integration](SketchyBar-Integration.md) for event delivery.

### System Sleep and Resume

The daemon compares elapsed time with awake time on macOS and Linux. A measured
increase of at least 100 ms in accumulated sleep starts a new sweep of all system
metrics on the next loop. The instance and lease stay active. A process pause
alone or a wall-clock adjustment does not trigger a reset.

CPU and network start new counter baselines. Their first successful counter
reads report `status=error` and `error=unavailable`. A previous value can still
be present with its original timestamp. Use the next valid interval for a new
rate. Enabled package workers retain their schedules. Use
[`refresh`](Package-Providers.md) to request an earlier check.

If the clock queries fail or take more than 10 ms together, detection waits
for another observation after one immediate retry. The first valid observation establishes the baseline.

## Runtime Directory and Cache

The default runtime directory is `statwell-<effective-uid>` under `$XDG_RUNTIME_DIR` on Linux or `$TMPDIR` on macOS. macOS also tries its per-user temporary directory when `TMPDIR` is unset or empty. Both platforms fall back to `/tmp` when no base is available. `--runtime-dir PATH` selects an absolute path for isolation.

The leaf must be a real directory owned by the effective user with mode `0700`. Ancestors must belong to root or the effective user and need the sticky bit if writable by the group or others. The daemon can create the leaf under an existing safe parent. It owns the directory exclusively as a publisher and atomically replaces `snapshot.json`. The lock and publication are private regular files with mode `0600`. The daemon removes its snapshot after handling SIGINT, SIGTERM, SIGHUP or SIGQUIT. Inherited ignored signals remain ignored. After an abrupt exit, readers disregard the inactive cache even if a file remains.

Readers use the active lease to distinguish a publication from an abandoned file. Missing directories, inactive leases and missing publications are cache misses. An unsafe runtime path or invalid active cache is an error in both reader modes. Readers validate arguments before accessing the cache. Valid `--disk-path`, `--interface`, `--provider` and `--cadence` choices apply only when the reader samples directly.

A closed pipe can terminate the writer by signal before it returns an exit status. See [output handling](../README.md#read-the-result).

| Command | Exit Status | Meaning |
| --- | ---: | --- |
| `snapshot` | 0 | A full document was written, including any per-metric errors. |
| `snapshot` | 1 | `--cached-only` found no active publication, with empty stdout and stderr, or sampling or writing failed with a diagnostic. |
| `snapshot` | 2 | Invalid arguments, with empty stdout and a diagnostic on stderr. |
| `snapshot` | 3 | Cache validation or access failed, with empty stdout and a diagnostic on stderr. |
| `daemon` | 0 | Graceful shutdown. |
| `daemon` | 1 | Startup, operation or cleanup failed, with a diagnostic on stderr. |
| `daemon` | 2 | Invalid arguments, with a diagnostic on stderr. |

## CLI Examples

Run these examples from the checkout root after building. For a direct snapshot, use a fresh runtime directory and set the load freshness limit to 3 seconds.

```sh
(
  set -e
  runtime=$(mktemp -d /tmp/statwell.XXXXXX)
  trap 'rm -rf "$runtime"' EXIT
  ./builds/debug/statwell snapshot --runtime-dir "$runtime" --disk-path / --cadence load=1000
)
```

Start a temporary publisher, wait for a cached snapshot and clean up on exit. The loop retries a cache miss while the daemon is alive.

```sh
(
  set -e
  runtime=$(mktemp -d /tmp/statwell.XXXXXX)
  ./builds/debug/statwell daemon --runtime-dir "$runtime" --cadence load=1000 &
  publisher=$!
  trap 'kill -TERM "$publisher" 2>/dev/null || :; wait "$publisher" || :; rm -rf "$runtime"' EXIT
  for attempt in 1 2 3 4 5; do
    if ./builds/debug/statwell snapshot --runtime-dir "$runtime" --cached-only; then
      exit 0
    else
      status=$?
    fi
    [ "$status" -eq 1 ] || exit "$status"
    kill -0 "$publisher" || exit 1
    sleep 1
  done
  printf '%s\n' 'Timed out waiting for a StatWell publication.' >&2
  exit 1
)
```
