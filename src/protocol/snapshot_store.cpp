//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/snapshot_store.cpp
 * @brief Manages publisher leases and atomic publication and reads of private snapshots.
 */
//===------------------------------------------------------------------------------------------===//

#include "snapshot_store.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>
#include <utility>

namespace statwell {
namespace {
using detail::DirectoryMode;
using detail::fail_runtime_operation;
using detail::RuntimeFd;
using detail::RuntimeFileKind;

constexpr const char* lock_name = "daemon.lock";
constexpr const char* snapshot_name = "snapshot.json";
constexpr int entry_flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | O_NOCTTY;

RuntimeFd open_directory(std::string_view path, DirectoryMode mode) {
  return path.empty() ? detail::open_runtime_directory(default_runtime_directory(), mode)
                      : detail::open_runtime_directory(path, mode);
}

enum class LockMode : std::uint8_t { shared, exclusive };

bool lock_available(int fd, LockMode mode) {
  const int operation = mode == LockMode::shared ? LOCK_SH | LOCK_NB : LOCK_EX | LOCK_NB;
  while (::flock(fd, operation) != 0) {
    if (errno == EWOULDBLOCK) {
      return false;
    }
    if (errno != EINTR) {
      fail_runtime_operation("check daemon lock", errno);
    }
  }
  return true;
}

bool lock_is_current(const RuntimeFd& directory, int lock_fd) {
  struct stat named{};
  if (::fstatat(directory.get(), lock_name, &named, AT_SYMLINK_NOFOLLOW) != 0) {
    if (errno == ENOENT) {
      return false;
    }
    fail_runtime_operation("recheck daemon lock path", errno);
  }
  const auto pinned = detail::runtime_file_metadata(lock_fd, RuntimeFileKind::pinned);
  return pinned.st_nlink == 1 && named.st_dev == pinned.st_dev && named.st_ino == pinned.st_ino;
}

bool daemon_active(const RuntimeFd& directory, int lock_fd) {
  // A shared probe conflicts only with an exclusive daemon lease. If acquired,
  // it stays held until the read exits and prevents a concurrent start.
  return lock_is_current(directory, lock_fd) && !lock_available(lock_fd, LockMode::shared);
}

RuntimeFd stage_daemon_lock(const RuntimeFd& directory) {
  RuntimeFd lock(
      ::openat(directory.get(), lock_name, O_RDWR | O_CREAT | O_EXCL | entry_flags, 0600));
  if (lock.get() >= 0) {
    if (::fchmod(lock.get(), 0600) != 0) {
      fail_runtime_operation("set daemon lock permissions", errno);
    }
  } else if (errno == EEXIST) {
    lock = RuntimeFd(::openat(directory.get(), lock_name, O_RDWR | entry_flags));
  }
  if (lock.get() < 0) {
    fail_runtime_operation("open daemon lock", errno);
  }

  (void)detail::runtime_file_metadata(lock.get(), RuntimeFileKind::named);
  if (!lock_available(lock.get(), LockMode::shared)) {
    throw std::runtime_error("daemon lock is already held");
  }
  if (!lock_is_current(directory, lock.get())) {
    throw std::runtime_error("daemon lock disappeared while acquiring ownership");
  }
  return lock;
}

std::string read_document(int file) {
  const auto original = detail::runtime_file_metadata(file, RuntimeFileKind::pinned);
  if (original.st_size < 2 || original.st_size > static_cast<off_t>(snapshot_max_bytes)) {
    throw std::runtime_error("snapshot size is outside the 128 KiB limit");
  }

  std::string content;
  content.reserve(static_cast<std::size_t>(original.st_size));
  std::array<char, 8'192> buffer{};
  for (;;) {
    const auto count = ::read(file, buffer.data(), buffer.size());
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      fail_runtime_operation("read snapshot", errno);
    }
    if (count == 0) {
      break;
    }
    const auto bytes = static_cast<std::size_t>(count);
    if (bytes > snapshot_max_bytes - content.size()) {
      throw std::runtime_error("snapshot grew past the 128 KiB limit");
    }
    content.append(buffer.data(), bytes);
  }
  const auto completed = detail::runtime_file_metadata(file, RuntimeFileKind::pinned);
  if (completed.st_size != original.st_size ||
      content.size() != static_cast<std::size_t>(completed.st_size)) {
    throw std::runtime_error("snapshot size changed while reading");
  }
  return content;
}

void sync_file(int fd, const char* description) {
  while (::fsync(fd) != 0) {
    if (errno != EINTR) {
      fail_runtime_operation(description, errno);
    }
  }
}

void write_all(int fd, std::string_view content) {
  while (!content.empty()) {
    const auto count = ::write(fd, content.data(), content.size());
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      fail_runtime_operation("write snapshot", errno);
    }
    if (count == 0) {
      throw std::runtime_error("snapshot write made no progress");
    }
    content.remove_prefix(static_cast<std::size_t>(count));
  }
}

class PendingEntry {
public:
  explicit PendingEntry(int directory) : directory_(directory) {
    static std::atomic<std::uint64_t> next_id{0};
    for (unsigned int attempt = 0; attempt < 64; ++attempt) {
      name_ = ".statwell-" + std::to_string(::getpid()) + "-" +
              std::to_string(next_id.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
      file_ = RuntimeFd(
          ::openat(directory_, name_.c_str(), O_WRONLY | O_CREAT | O_EXCL | entry_flags, 0600));
      if (file_.get() >= 0) {
        return;
      }
      if (errno != EEXIST) {
        fail_runtime_operation("create temporary runtime entry", errno);
      }
    }
    throw std::runtime_error("cannot allocate a unique temporary runtime entry");
  }

  PendingEntry(const PendingEntry&) = delete;
  PendingEntry& operator=(const PendingEntry&) = delete;

  ~PendingEntry() {
    if (!renamed_) {
      ::unlinkat(directory_, name_.c_str(), 0);
    }
  }

  [[nodiscard]] int fd() const noexcept { return file_.get(); }

  void set_private_mode() const {
    if (::fchmod(file_.get(), 0600) != 0) {
      fail_runtime_operation("set runtime entry permissions", errno);
    }
    (void)detail::runtime_file_metadata(file_.get(), RuntimeFileKind::named);
  }

  void replace(const char* destination) {
    if (::renameat(directory_, name_.c_str(), directory_, destination) != 0) {
      fail_runtime_operation("publish runtime entry", errno);
    }
    renamed_ = true;
    sync_file(directory_, "sync snapshot directory");
  }

  [[nodiscard]] RuntimeFd take_fd() && noexcept { return std::move(file_); }

private:
  int directory_;
  std::string name_;
  RuntimeFd file_;
  bool renamed_{};
};
RuntimeFd publish_daemon_lock(int directory) {
  PendingEntry lease(directory);
  lease.set_private_mode();
  if (!lock_available(lease.fd(), LockMode::exclusive)) {
    throw std::runtime_error("cannot acquire the new daemon lease");
  }
  lease.replace(lock_name);
  return std::move(lease).take_fd();
}

bool is_pending_entry(std::string_view name) {
  if (!name.starts_with(".statwell-") || !name.ends_with(".tmp")) {
    return false;
  }
  name.remove_prefix(std::string_view(".statwell-").size());
  name.remove_suffix(std::string_view(".tmp").size());
  const auto separator = name.find('-');
  const auto numeric = [](std::string_view part) {
    return !part.empty() && part.find_first_not_of("0123456789") == std::string_view::npos;
  };
  return separator != std::string_view::npos && numeric(name.substr(0, separator)) &&
         numeric(name.substr(separator + 1));
}

// Only reserve names containing the three hexadecimal fields emitted by snapshot_instance_id.
bool is_abandoned_refresh(int directory, const char* entry) {
  std::string_view name(entry);
  if (!name.starts_with("refresh.")) {
    return false;
  }
  name.remove_prefix(std::string_view("refresh.").size());
  const auto separator = name.find('.');
  if (separator == std::string_view::npos || !parse_package_provider(name.substr(0, separator))) {
    return false;
  }
  name.remove_prefix(separator + 1);
  if (name.empty() || name.size() > 128 || name.front() == '-' || name.back() == '-' ||
      name.contains("--") || std::ranges::count(name, '-') != 2 ||
      name.find_first_not_of("0123456789abcdef-") != std::string_view::npos) {
    return false;
  }
  struct stat metadata{};
  if (::fstatat(directory, entry, &metadata, AT_SYMLINK_NOFOLLOW) != 0) {
    if (errno == ENOENT) {
      return false;
    }
    fail_runtime_operation("inspect abandoned refresh request", errno);
  }
  return S_ISREG(metadata.st_mode) && metadata.st_uid == ::geteuid() &&
         (metadata.st_mode & 07777U) == 0600 && metadata.st_nlink == 1 && metadata.st_size == 0;
}

void clear_abandoned_entries(int directory) {
  const int fd = ::openat(directory, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    fail_runtime_operation("open runtime directory for cleanup", errno);
  }
  const auto close_directory = [](DIR* dir) { ::closedir(dir); };
  std::unique_ptr<DIR, decltype(close_directory)> entries(::fdopendir(fd), close_directory);
  if (!entries) {
    const int error = errno;
    ::close(fd);
    fail_runtime_operation("list runtime entries", error);
  }
  for (;;) {
    errno = 0;
    const auto* entry = ::readdir(entries.get());
    if (entry == nullptr) {
      if (errno != 0) {
        fail_runtime_operation("read runtime entries", errno);
      }
      return;
    }
    if ((is_pending_entry(entry->d_name) || is_abandoned_refresh(directory, entry->d_name)) &&
        ::unlinkat(directory, entry->d_name, 0) != 0 && errno != ENOENT) {
      fail_runtime_operation("remove abandoned runtime entry", errno);
    }
  }
}

void clear_snapshot(int directory) {
  if (::unlinkat(directory, snapshot_name, 0) != 0) {
    if (errno == ENOENT) {
      return;
    }
    fail_runtime_operation("remove snapshot", errno);
  }
  sync_file(directory, "sync snapshot directory after removal");
}
} // namespace

bool PinnedSnapshot::active() const {
  if (!daemon_active(directory, lease.get())) {
    return false;
  }
  struct stat published{};
  if (::fstatat(directory.get(), snapshot_name, &published, AT_SYMLINK_NOFOLLOW) == 0) {
    return S_ISREG(published.st_mode);
  }
  if (errno == ENOENT) {
    return false;
  }
  fail_runtime_operation("recheck snapshot publication", errno);
}

namespace {
struct PublicationHandles {
  RuntimeFd directory;
  RuntimeFd lease;
  RuntimeFd file;
};

std::optional<PublicationHandles> read_publication(std::string_view runtime_dir,
                                                   CachedSnapshot& cached) {
  auto directory = open_directory(runtime_dir, DirectoryMode::existing);
  if (directory.get() < 0) {
    return std::nullopt;
  }

  RuntimeFd lock(::openat(directory.get(), lock_name, O_RDONLY | entry_flags));
  if (lock.get() < 0) {
    if (errno == ENOENT) {
      return std::nullopt;
    }
    fail_runtime_operation("open daemon lock", errno);
  }
  if (!daemon_active(directory, lock.get())) {
    return std::nullopt;
  }

  RuntimeFd file(::openat(directory.get(), snapshot_name, O_RDONLY | entry_flags));
  if (file.get() < 0) {
    if (errno == ENOENT) {
      return std::nullopt;
    }
    fail_runtime_operation("open snapshot", errno);
  }
  auto content = read_document(file.get());
  // read_document rejects empty files, so the initial empty cache always misses.
  if (cached.content != content) {
    auto decoded = decode_snapshot(content);
    if (!decoded) {
      if (!daemon_active(directory, lock.get())) {
        return std::nullopt;
      }
      throw std::runtime_error("snapshot schema is unsupported or invalid");
    }
    cached = CachedSnapshot{std::move(content), std::move(*decoded)};
  }
  if (!daemon_active(directory, lock.get())) {
    return std::nullopt;
  }
  return PublicationHandles{std::move(directory), std::move(lock), std::move(file)};
}
} // namespace

std::optional<PinnedSnapshot> pin_cached_snapshot(std::string_view runtime_dir) {
  CachedSnapshot cached{};
  auto handles = read_publication(runtime_dir, cached);
  if (!handles) {
    return std::nullopt;
  }
  return PinnedSnapshot{std::move(cached), std::move(handles->directory),
                        std::move(handles->lease)};
}

std::optional<CachedSnapshot> read_cached_snapshot(std::string_view runtime_dir) {
  CachedSnapshot cached{};
  if (!read_publication(runtime_dir, cached)) {
    return std::nullopt;
  }
  return cached;
}

const DecodedSnapshot* SnapshotReader::read(std::string_view runtime_dir, RuntimeFd* observed) {
  if (observed) {
    *observed = RuntimeFd{};
  }
  auto handles = read_publication(runtime_dir, cached_);
  if (!handles) {
    return nullptr;
  }
  if (observed) {
    *observed = std::move(handles->file);
  }
  return &cached_.decoded;
}

SnapshotStore::SnapshotStore(std::string_view runtime_dir)
    : directory_(open_directory(runtime_dir, DirectoryMode::create)) {
  if (!lock_available(directory_.get(), LockMode::exclusive)) {
    throw std::runtime_error("runtime directory already has an owner");
  }

  // While we hold the prior lock shared, new readers see no active publication
  // and a legacy writer cannot take it exclusively. Stage a new locked inode
  // only after clearing the previous owner's snapshot.
  previous_lock_ = stage_daemon_lock(directory_);
  clear_abandoned_entries(directory_.get());
  clear_snapshot(directory_.get());
  lock_ = publish_daemon_lock(directory_.get());
}

void SnapshotStore::publish(std::string_view content) const {
  if (!lock_is_current(directory_, lock_.get())) {
    throw std::runtime_error("daemon lease changed before snapshot publication");
  }
  if (!decode_snapshot(content)) {
    throw std::runtime_error("cannot publish an invalid snapshot");
  }

  PendingEntry publication(directory_.get());
  publication.set_private_mode();
  write_all(publication.fd(), content);
  sync_file(publication.fd(), "sync snapshot contents");
  publication.replace(snapshot_name);
}

void SnapshotStore::remove_snapshot() const {
  if (!lock_is_current(directory_, lock_.get())) {
    throw std::runtime_error("daemon lease changed before snapshot removal");
  }
  clear_snapshot(directory_.get());
}

int SnapshotStore::directory_fd() const noexcept { return directory_.get(); }
} // namespace statwell
