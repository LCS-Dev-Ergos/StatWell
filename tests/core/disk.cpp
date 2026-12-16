//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/core/disk.cpp
 * @brief Verifies path validation and filesystem capacity against native readings.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/disk.hpp"

#include <cerrno>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <sys/statvfs.h>
#include <system_error>
#include <unistd.h>

namespace {
bool check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << message << '\n';
  }
  return condition;
}

bool invalid(const statwell::Result<statwell::DiskSample>& result) {
  return !result && result.error().code == statwell::ErrorCode::invalid_input &&
         result.error().native_code == 0;
}

bool check_values() {
  using statwell::derive_disk;

  constexpr auto max_bytes = std::numeric_limits<std::uint64_t>::max();
  const auto ordinary = derive_disk(10, 4, 512);
  const auto full = derive_disk(max_bytes, 0, 1);
  return check(ordinary && ordinary->total_bytes == 5120 && ordinary->available_bytes == 2048,
               "disk bytes must use fragment size and available blocks") &&
         check(full && full->total_bytes == max_bytes && full->available_bytes == 0,
               "a full filesystem at the capacity limit must be representable") &&
         check(invalid(derive_disk(max_bytes / 2 + 1, 1, 2)), "disk capacity overflow must fail") &&
         check(invalid(derive_disk(10, 11, 512)), "available blocks cannot exceed capacity") &&
         check(invalid(derive_disk(10, 1, 0)), "zero fragment size must fail") &&
         check(invalid(derive_disk(0, 0, 512)), "zero capacity must fail");
}

class TemporaryDirectory {
public:
  TemporaryDirectory() {
    auto pattern = (std::filesystem::temp_directory_path() / "statwell-disk-XXXXXX").string();
    if (::mkdtemp(pattern.data()) != nullptr) {
      path = pattern;
    }
  }

  ~TemporaryDirectory() {
    if (!path.empty()) {
      std::error_code error;
      std::filesystem::remove_all(path, error);
    }
  }

  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

  std::filesystem::path path;
};

bool check_paths() {
  using statwell::sample_disk;

  if (!check(invalid(sample_disk("")), "empty disk path must fail validation") ||
      !check(invalid(sample_disk(std::string("/\0ignored", 9))),
             "embedded NUL must fail validation before statvfs truncates the path")) {
    return false;
  }

  const TemporaryDirectory directory;
  if (!check(!directory.path.empty(), "could not create a temporary test directory")) {
    return false;
  }

  const auto missing = sample_disk((directory.path / "missing").native());
  if (!check(!missing && missing.error().code == statwell::ErrorCode::system_failure &&
                 missing.error().native_code == ENOENT,
             "missing path must preserve native ENOENT")) {
    return false;
  }

  const auto file = directory.path / "fixture";
  if (!check(std::ofstream(file).is_open(), "could not create a temporary test file")) {
    return false;
  }

  struct statvfs native{};
  if (!check(::statvfs(directory.path.c_str(), &native) == 0, "could not query native capacity")) {
    return false;
  }
  const auto directory_sample = sample_disk(directory.path.native());
  const auto file_sample = sample_disk(file.native());
  const auto expected_bytes = static_cast<std::uint64_t>(native.f_blocks) * native.f_frsize;
  return check(directory_sample && directory_sample->total_bytes == expected_bytes &&
                   directory_sample->available_bytes <= expected_bytes,
               "directory must report its native filesystem capacity") &&
         check(file_sample && file_sample->total_bytes == expected_bytes &&
                   file_sample->available_bytes <= expected_bytes,
               "regular file must select its containing filesystem");
}
} // namespace

int main() try {
  return check_values() && check_paths() ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
  std::cerr << "disk contract test failed: " << error.what() << '\n';
  return EXIT_FAILURE;
}
