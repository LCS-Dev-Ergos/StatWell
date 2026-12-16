//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/runtime_directory.hpp
 * @brief Declares runtime path operations, file validation and descriptor ownership.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace statwell {
/// Compose a per-user path from the platform runtime or temporary directory.
/// The result is neither opened nor validated until the caller requests access.
[[nodiscard]] std::string default_runtime_directory();

namespace detail {
/// Unique ownership of a runtime descriptor. Moving leaves the source empty.
class RuntimeFd {
public:
  /// Start empty, with no descriptor to close.
  RuntimeFd() noexcept = default;
  /// Adopt the supplied descriptor without duplicating it.
  explicit RuntimeFd(int fd) noexcept;
  /// Close the descriptor if still owned.
  ~RuntimeFd();

  RuntimeFd(const RuntimeFd&) = delete;
  RuntimeFd& operator=(const RuntimeFd&) = delete;
  /// Transfer ownership from the source.
  RuntimeFd(RuntimeFd&& other) noexcept;
  /// Release the current descriptor before taking ownership from a distinct source.
  RuntimeFd& operator=(RuntimeFd&& other) noexcept;

  /// Borrow the descriptor until reset by move or destruction. Return -1 when empty.
  [[nodiscard]] int get() const noexcept;

private:
  int fd_ = -1;
};

enum class DirectoryMode : std::uint8_t { existing, create };
enum class RuntimeFileKind : std::uint8_t { named, pinned };

/// Throw a system error carrying the operation name and saved error number.
[[noreturn]] void fail_runtime_operation(const char* operation, int code);
/// Open a validated, owner-only runtime directory using descriptor-relative traversal.
/// @param path Borrowed absolute path with a private leaf directory.
/// @param mode Create only the leaf in create mode. Existing mode never creates entries.
/// @return An owning descriptor, or an empty handle for a missing component in existing mode.
/// @throws std::runtime_error On unsafe paths, failed validation or filesystem errors.
[[nodiscard]] RuntimeFd open_runtime_directory(std::string_view path, DirectoryMode mode);
/// Validate a borrowed regular file descriptor for owner-only access and mode 0600.
/// Named files must have one link. Pinned files may already have been unlinked.
/// @return Metadata for the checked descriptor.
/// @throws std::runtime_error On unsafe metadata or a failed system operation.
[[nodiscard]] struct stat runtime_file_metadata(int fd, RuntimeFileKind kind);
} // namespace detail
} // namespace statwell
