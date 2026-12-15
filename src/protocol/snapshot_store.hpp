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

/// Return no value without a live publication. Invalid paths or snapshot data raise errors.
[[nodiscard]] std::optional<PinnedSnapshot> pin_cached_snapshot(std::string_view runtime_dir = {});

// An empty result means there is no active publication. Invalid paths and files raise errors.
[[nodiscard]] std::optional<CachedSnapshot> read_cached_snapshot(std::string_view runtime_dir = {});

class SnapshotStore {
public:
  // Pins the private directory and holds the exclusive daemon lock for this lifetime.
  explicit SnapshotStore(std::string_view runtime_dir = {});

  void publish(std::string_view content) const;
  void remove_snapshot() const;

  // Borrowed from the owning store for descriptor-relative operations.
  [[nodiscard]] int directory_fd() const noexcept;

private:
  detail::RuntimeFd directory_;
  detail::RuntimeFd previous_lock_;
  detail::RuntimeFd lock_;
};
} // namespace statwell
