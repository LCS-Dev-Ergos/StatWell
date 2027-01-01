//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/snapshot_store.hpp
 * @brief Declares publisher leases, validated cache reads and snapshot storage.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "runtime_directory.hpp"
#include "snapshot_decode.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace statwell {
/// Exact published bytes and the owned result of validating those bytes.
struct CachedSnapshot {
  std::string content;
  DecodedSnapshot decoded;
};

/// Own the validated publication and handles for checking its publisher across operations.
struct PinnedSnapshot {
  CachedSnapshot cache;
  detail::RuntimeFd directory;
  detail::RuntimeFd lease;

  /// Check that the same lease is held and a publication still exists. Its contents may change.
  [[nodiscard]] bool active() const;
};

/// Pin the directory and lease while reading a publication. An empty path selects the default.
/// @return An owning snapshot and handles, or no value if the publisher or publication is absent.
/// @throws std::runtime_error On unsafe paths, I/O errors or invalid data under a live lease.
[[nodiscard]] std::optional<PinnedSnapshot> pin_cached_snapshot(std::string_view runtime_dir = {});

/// Read through pin_cached_snapshot() and release the handles before returning.
/// A successful read establishes neither freshness nor continued publisher availability.
[[nodiscard]] std::optional<CachedSnapshot> read_cached_snapshot(std::string_view runtime_dir = {});

/// Retain one validated document between polls without holding files or a lease open.
class SnapshotReader {
public:
  /// Recheck the runtime path, lease and file on every read. Only identical bytes reuse a decode.
  /// If requested, transfer only the validated file to the caller for change notification.
  /// Clear that handle on a miss or error. Never transfer the directory or lease.
  /// @return A view valid until the next read or destruction, or nullptr on a cache miss.
  /// @throws std::runtime_error Under the same conditions as pin_cached_snapshot().
  [[nodiscard]] const DecodedSnapshot* read(std::string_view runtime_dir,
                                            detail::RuntimeFd* observed = nullptr);

private:
  CachedSnapshot cached_{};
};

/// Single publisher owning the directory and lease until destruction.
class SnapshotStore {
public:
  /// Acquire the lease and clear stale publication state before accepting writes.
  /// @param runtime_dir Borrowed directory path, empty for the platform default.
  /// @throws std::runtime_error On a competing publisher, an unsafe path or an I/O failure.
  explicit SnapshotStore(std::string_view runtime_dir = {});

  /// Validate the borrowed document and atomically replace the publication under the lease.
  /// @throws std::runtime_error On lease loss, invalid content or a filesystem failure.
  void publish(std::string_view content) const;
  /// Remove the current publication without releasing the lease. Absence is harmless.
  /// @throws std::runtime_error On lease loss or failure to remove an existing entry.
  void remove_snapshot() const;

  /// Borrowed from the owning store for descriptor-relative operations.
  [[nodiscard]] int directory_fd() const noexcept;

private:
  detail::RuntimeFd directory_;
  detail::RuntimeFd previous_lock_;
  detail::RuntimeFd lock_;
};
} // namespace statwell
