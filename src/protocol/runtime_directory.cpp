//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/runtime_directory.cpp
 * @brief Resolves private runtime directories and validates their paths and files.
 */
//===------------------------------------------------------------------------------------------===//

#include "runtime_directory.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <deque>
#include <fcntl.h>
#include <stdexcept>
#include <system_error>
#include <unistd.h>
#include <utility>

#if defined(__APPLE__)
#include <membership.h>
#include <memory>
#include <sys/acl.h>
#endif

namespace statwell {
namespace {
using detail::fail_runtime_operation;
using detail::RuntimeFd;

#if defined(__APPLE__)
constexpr int traversal_flags = O_SEARCH | O_NOFOLLOW | O_CLOEXEC;
#else
constexpr int traversal_flags = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
#endif

enum class AclScope : std::uint8_t { ancestry, owner_only };

bool trusted_owner(uid_t owner) noexcept { return owner == 0 || owner == ::geteuid(); }

struct stat metadata_for(int fd) {
  struct stat metadata{};
  if (::fstat(fd, &metadata) != 0) {
    fail_runtime_operation("stat runtime entry", errno);
  }
  return metadata;
}

bool same_inode(const struct stat& left, const struct stat& right) noexcept {
  return left.st_dev == right.st_dev && left.st_ino == right.st_ino;
}

void validate_acl(int fd, AclScope scope) {
#if defined(__APPLE__)
  const std::unique_ptr<void, decltype(&::acl_free)> acl(::acl_get_fd_np(fd, ACL_TYPE_EXTENDED),
                                                         &::acl_free);
  if (!acl) {
    if (errno == ENOENT || errno == ENOTSUP) {
      return;
    }
    fail_runtime_operation("read runtime ACL", errno);
  }

  auto selector = ACL_FIRST_ENTRY;
  acl_entry_t entry{};
  while (::acl_get_entry(static_cast<acl_t>(acl.get()), selector, &entry) == 0) {
    selector = ACL_NEXT_ENTRY;
    acl_tag_t tag{};
    if (::acl_get_tag_type(entry, &tag) != 0) {
      fail_runtime_operation("read runtime ACL tag", errno);
    }
    if (tag != ACL_EXTENDED_ALLOW) {
      continue;
    }

    if (scope == AclScope::ancestry) {
      acl_permset_t permissions{};
      if (::acl_get_permset(entry, &permissions) != 0) {
        fail_runtime_operation("read runtime ACL permissions", errno);
      }
      bool mutating = false;
      for (const auto permission :
           {ACL_WRITE_DATA, ACL_APPEND_DATA, ACL_DELETE, ACL_DELETE_CHILD, ACL_WRITE_ATTRIBUTES,
            ACL_WRITE_EXTATTRIBUTES, ACL_WRITE_SECURITY, ACL_CHANGE_OWNER}) {
        const int permitted = ::acl_get_perm_np(permissions, permission);
        if (permitted < 0) {
          fail_runtime_operation("read runtime ACL permission", errno);
        }
        mutating |= permitted != 0;
      }
      if (!mutating) {
        continue;
      }
    }

    const std::unique_ptr<void, decltype(&::acl_free)> principal(::acl_get_qualifier(entry),
                                                                 &::acl_free);
    if (!principal) {
      fail_runtime_operation("read runtime ACL principal", errno);
    }
    id_t identity{};
    int kind{};
    if (::mbr_uuid_to_id(static_cast<const unsigned char*>(principal.get()), &identity, &kind) !=
            0 ||
        kind != ID_TYPE_UID || !trusted_owner(identity)) {
      throw std::runtime_error("runtime ACL grants access to an untrusted user or group");
    }
  }
  if (errno != EINVAL) {
    fail_runtime_operation("iterate runtime ACL", errno);
  }
#else
  // Linux POSIX access ACLs cannot grant access beyond the mode's group mask.
  static_cast<void>(fd);
  static_cast<void>(scope);
#endif
}

void validate_ancestor(int fd) {
  const auto metadata = metadata_for(fd);
  if (!S_ISDIR(metadata.st_mode) || !trusted_owner(metadata.st_uid) ||
      ((metadata.st_mode & 0022U) != 0 && (metadata.st_mode & static_cast<mode_t>(S_ISVTX)) == 0)) {
    throw std::runtime_error(
        "runtime ancestors require trusted ownership and protected write access");
  }
  validate_acl(fd, AclScope::ancestry);
}

std::deque<std::string> components_of(std::string_view path) {
  std::deque<std::string> components;
  while (!path.empty()) {
    const auto separator = path.find('/');
    const auto component = path.substr(0, separator);
    if (!component.empty() && component != ".") {
      components.emplace_back(component);
    }
    if (separator == std::string_view::npos) {
      break;
    }
    path.remove_prefix(separator + 1);
  }
  return components;
}

RuntimeFd open_root() {
  RuntimeFd root(::open("/", traversal_flags));
  if (root.get() < 0) {
    fail_runtime_operation("open runtime root", errno);
  }
  return root;
}

void expand_alias(RuntimeFd& directory, const std::string& name, const struct stat& metadata,
                  std::deque<std::string>& components) {
#if defined(__APPLE__)
  RuntimeFd link(::openat(directory.get(), name.c_str(), O_RDONLY | O_SYMLINK | O_CLOEXEC));
#else
  RuntimeFd link(::openat(directory.get(), name.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC));
#endif
  if (link.get() < 0) {
    fail_runtime_operation("open runtime alias", errno);
  }
  const auto pinned = metadata_for(link.get());
  if (!S_ISLNK(pinned.st_mode) || !same_inode(metadata, pinned)) {
    throw std::runtime_error("runtime alias changed while opening");
  }
  validate_acl(link.get(), AclScope::ancestry);

  std::array<char, 4'096> target{};
#if defined(__APPLE__)
  const auto length = ::readlinkat(directory.get(), name.c_str(), target.data(), target.size());
#else
  const auto length = ::readlinkat(link.get(), "", target.data(), target.size());
#endif
  if (length < 0) {
    fail_runtime_operation("read runtime alias", errno);
  }
  if (length == 0 || static_cast<std::size_t>(length) >= target.size()) {
    throw std::runtime_error("runtime alias target is empty or too long");
  }

#if defined(__APPLE__)
  struct stat current{};
  if (::fstatat(directory.get(), name.c_str(), &current, AT_SYMLINK_NOFOLLOW) != 0) {
    fail_runtime_operation("recheck runtime alias", errno);
  }
  if (!same_inode(pinned, current)) {
    throw std::runtime_error("runtime alias changed while reading");
  }
#endif

  if (target.front() == '/') {
    directory = open_root();
  }
  const auto expansion =
      components_of(std::string_view(target.data(), static_cast<std::size_t>(length)));
  components.insert(components.begin(), expansion.begin(), expansion.end());
}
} // namespace

std::string default_runtime_directory() {
#if defined(__APPLE__)
  const char* base = std::getenv("TMPDIR");
  std::array<char, 4'096> user_temp{};
  if (base == nullptr || *base == '\0') {
    const auto size = ::confstr(_CS_DARWIN_USER_TEMP_DIR, user_temp.data(), user_temp.size());
    if (size > 0 && size <= user_temp.size()) {
      base = user_temp.data();
    }
  }
#else
  const char* base = std::getenv("XDG_RUNTIME_DIR");
#endif
  if (base == nullptr || *base == '\0') {
    base = "/tmp";
  }
  std::string directory(base);
  if (directory.back() != '/') {
    directory += '/';
  }
  return directory + "statwell-" + std::to_string(::geteuid());
}

namespace detail {
RuntimeFd::RuntimeFd(int fd) noexcept : fd_(fd) {}

RuntimeFd::~RuntimeFd() {
  if (fd_ >= 0) {
    ::close(fd_);
  }
}

RuntimeFd::RuntimeFd(RuntimeFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

RuntimeFd& RuntimeFd::operator=(RuntimeFd&& other) noexcept {
  if (this != &other) {
    if (fd_ >= 0) {
      ::close(fd_);
    }
    fd_ = std::exchange(other.fd_, -1);
  }
  return *this;
}

int RuntimeFd::get() const noexcept { return fd_; }

void fail_runtime_operation(const char* operation, int code) {
  throw std::system_error(code, std::generic_category(), operation);
}

RuntimeFd open_runtime_directory(std::string_view path, DirectoryMode mode) {
  if (path.empty() || path.front() != '/' || path.find('\0') != std::string_view::npos) {
    throw std::runtime_error("runtime directory requires an absolute path");
  }
  auto components = components_of(path);
  if (components.empty()) {
    throw std::runtime_error("runtime directory requires a leaf directory");
  }

  auto directory = open_root();
  unsigned int alias_count = 0;
  while (!components.empty()) {
    validate_ancestor(directory.get());
    const auto name = std::move(components.front());
    components.pop_front();
    const bool is_leaf = components.empty();
    if (is_leaf && name != ".." && mode == DirectoryMode::create) {
      if (::mkdirat(directory.get(), name.c_str(), 0700) == 0) {
        // The validated parent protects the new entry from untrusted replacement.
        if (::fchmodat(directory.get(), name.c_str(), 0700, AT_SYMLINK_NOFOLLOW) != 0) {
          fail_runtime_operation("set new runtime directory permissions", errno);
        }
      } else if (errno != EEXIST) {
        fail_runtime_operation("create runtime directory", errno);
      }
    }

    struct stat metadata{};
    if (::fstatat(directory.get(), name.c_str(), &metadata, AT_SYMLINK_NOFOLLOW) != 0) {
      if (mode == DirectoryMode::existing && errno == ENOENT) {
        return {};
      }
      fail_runtime_operation("stat runtime component", errno);
    }
    if (S_ISLNK(metadata.st_mode)) {
      if (is_leaf || !trusted_owner(metadata.st_uid) || ++alias_count > 40) {
        throw std::runtime_error("runtime path contains an untrusted, final, or looping alias");
      }
      expand_alias(directory, name, metadata, components);
      continue;
    }

    RuntimeFd next(::openat(directory.get(), name.c_str(), traversal_flags));
    if (next.get() < 0) {
      fail_runtime_operation("open runtime component", errno);
    }
    if (!same_inode(metadata, metadata_for(next.get()))) {
      throw std::runtime_error("runtime component changed while opening");
    }
    directory = std::move(next);
  }

  const auto leaf = metadata_for(directory.get());
  if (!S_ISDIR(leaf.st_mode) || leaf.st_uid != ::geteuid() || (leaf.st_mode & 07777U) != 0700) {
    throw std::runtime_error("runtime directory requires current-user ownership and mode 0700");
  }
  validate_acl(directory.get(), AclScope::owner_only);
  RuntimeFd readable(
      ::openat(directory.get(), ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
  if (readable.get() < 0) {
    fail_runtime_operation("open runtime directory", errno);
  }
  return readable;
}

struct stat runtime_file_metadata(int fd, RuntimeFileKind kind) {
  const auto metadata = metadata_for(fd);
  const bool valid_links =
      kind == RuntimeFileKind::named ? metadata.st_nlink == 1 : metadata.st_nlink <= 1;
  if (!S_ISREG(metadata.st_mode) || metadata.st_uid != ::geteuid() ||
      (metadata.st_mode & 07777U) != 0600 || !valid_links) {
    throw std::runtime_error("runtime files require current-user ownership and mode 0600");
  }
  validate_acl(fd, AclScope::owner_only);
  return metadata;
}
} // namespace detail
} // namespace statwell
