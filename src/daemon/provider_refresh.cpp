//===------------------------------------------------------------------------------------------===//
/**
 * @file src/daemon/provider_refresh.cpp
 * @brief Queues and consumes refresh requests for one active daemon instance.
 */
//===------------------------------------------------------------------------------------------===//

#include "provider_refresh.hpp"

#include "protocol/snapshot_store.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace statwell {
namespace {
constexpr int request_flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | O_NOCTTY;

std::string request_name(PackageProvider provider, std::string_view instance_id) {
  if (instance_id.empty() || instance_id.size() > 128 ||
      !std::ranges::all_of(instance_id, [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
               ch == '-' || ch == '_';
      })) {
    throw std::runtime_error("daemon instance ID cannot identify a refresh request");
  }
  return "refresh." + std::string(provider_name(provider)) + "." + std::string(instance_id);
}

struct stat validate_request(int fd) {
  const auto metadata = detail::runtime_file_metadata(fd, detail::RuntimeFileKind::pinned);
  if (metadata.st_size != 0) {
    throw std::runtime_error("refresh request must be empty");
  }
  return metadata;
}

bool remove_current_request(int directory, const std::string& name, const struct stat& pinned) {
  struct stat named{};
  if (::fstatat(directory, name.c_str(), &named, AT_SYMLINK_NOFOLLOW) != 0) {
    if (errno == ENOENT) {
      return false;
    }
    detail::fail_runtime_operation("recheck refresh request", errno);
  }
  if (named.st_dev != pinned.st_dev || named.st_ino != pinned.st_ino) {
    return false;
  }
  if (::unlinkat(directory, name.c_str(), 0) != 0) {
    if (errno == ENOENT) {
      return false;
    }
    detail::fail_runtime_operation("remove refresh request", errno);
  }
  return true;
}
} // namespace

void request_provider_refresh(std::string_view runtime_dir, PackageProvider provider) {
  auto pinned = pin_cached_snapshot(runtime_dir);
  if (!pinned || !pinned->cache.decoded.metrics.contains(provider_name(provider)) ||
      !pinned->active()) {
    throw std::runtime_error("refresh requires an active daemon with this provider enabled");
  }
  const int directory = pinned->directory.get();
  const auto name = request_name(provider, pinned->cache.decoded.instance_id);
  const detail::RuntimeFd request(
      ::openat(directory, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | request_flags, 0600));
  if (request.get() >= 0) {
    if (::fchmod(request.get(), 0600) != 0) {
      const int code = errno;
      struct stat owned{};
      if (::fstat(request.get(), &owned) == 0) {
        (void)remove_current_request(directory, name, owned);
      }
      detail::fail_runtime_operation("set refresh request permissions", code);
    }
    const auto metadata = validate_request(request.get());
    if (!pinned->active()) {
      (void)remove_current_request(directory, name, metadata);
      throw std::runtime_error("daemon stopped before acknowledging the refresh request");
    }
    return;
  }
  if (errno != EEXIST) {
    detail::fail_runtime_operation("create refresh request", errno);
  }

  const detail::RuntimeFd existing(::openat(directory, name.c_str(), O_RDONLY | request_flags));
  if (existing.get() >= 0) {
    (void)validate_request(existing.get());
  } else if (errno != ENOENT) {
    detail::fail_runtime_operation("open queued refresh request", errno);
  }
  if (!pinned->active()) {
    throw std::runtime_error("daemon stopped before acknowledging the refresh request");
  }
}

bool consume_provider_refresh(int directory, PackageProvider provider,
                              std::string_view instance_id) {
  const auto name = request_name(provider, instance_id);
  const detail::RuntimeFd request(::openat(directory, name.c_str(), O_RDONLY | request_flags));
  if (request.get() < 0) {
    if (errno == ENOENT) {
      return false;
    }
    detail::fail_runtime_operation("open refresh request", errno);
  }

  const auto metadata = validate_request(request.get());
  return remove_current_request(directory, name, metadata);
}
} // namespace statwell
