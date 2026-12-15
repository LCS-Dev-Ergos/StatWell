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
[[nodiscard]] std::string default_runtime_directory();

namespace detail {
class RuntimeFd {
public:
  RuntimeFd() noexcept = default;
  explicit RuntimeFd(int fd) noexcept;
  ~RuntimeFd();

  RuntimeFd(const RuntimeFd&) = delete;
  RuntimeFd& operator=(const RuntimeFd&) = delete;
  RuntimeFd(RuntimeFd&& other) noexcept;
  RuntimeFd& operator=(RuntimeFd&& other) noexcept;

  [[nodiscard]] int get() const noexcept;

private:
  int fd_ = -1;
};

enum class DirectoryMode : std::uint8_t { existing, create };
enum class RuntimeFileKind : std::uint8_t { named, pinned };

[[noreturn]] void fail_runtime_operation(const char* operation, int code);
[[nodiscard]] RuntimeFd open_runtime_directory(std::string_view path, DirectoryMode mode);
[[nodiscard]] struct stat runtime_file_metadata(int fd, RuntimeFileKind kind);
} // namespace detail
} // namespace statwell
