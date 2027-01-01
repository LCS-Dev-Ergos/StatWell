# Changelog

## 0.2.0 - 2027-01-01

### Added

- Watch several SketchyBar events in one process by repeating `--metric NAME --event NAME`. All feeds share one snapshot read per batch and reuse the decoded data while the bytes remain unchanged.

### Changed

- Wake the macOS watcher on snapshot replacement with `kqueue`, coalesce rapid updates and fall back to polling if notifications fail.
- Resample system metrics, rebuild CPU and network baselines and replay SketchyBar subscriptions after detected system sleep.
- Each `watch` pair requires a distinct metric and event name. Version 0.1.0 used the last value of each repeated option. Incomplete pairs and duplicate names now exit with status 2.

## 0.1.0 - 2026-12-16

### Added

- Sample CPU, memory, load, disk, battery and network metrics on macOS and Linux through the C++23 library or the CLI. Read per-metric results as JSON or key-value lines.
- Share versioned snapshots through a foreground daemon with independent sampling intervals. Readers can use the active publication, request a cached result only or sample directly when no publication exists.
- Check Homebrew and Pacman updates on demand or in background workers. Request a refresh without waiting for the next scheduled check.
- Deliver metric changes to SketchyBar on macOS with `statwell watch`.
- Install the CLI and core library with CMake, or use the Nix flake. User service templates are available for launchd and systemd.
