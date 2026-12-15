//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/memory.cpp
 * @brief Reads macOS and Linux physical memory capacity, usage and pressure.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/memory.hpp"

#include <cerrno>
#include <charconv>
#include <limits>
#include <optional>
#include <ranges>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/vm_statistics.h>
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <unistd.h>

#include <array>
#endif

namespace statwell {
namespace {
constexpr ProbeError invalid{ErrorCode::invalid_input};

std::string_view next_token(std::string_view& line) noexcept {
  constexpr std::string_view whitespace = " \t\r";
  const auto start = line.find_first_not_of(whitespace);
  if (start == std::string_view::npos) {
    line = {};
    return {};
  }

  line.remove_prefix(start);
  auto token = line;
  if (const auto end = line.find_first_of(whitespace); end != std::string_view::npos) {
    token.remove_suffix(token.size() - end);
  }
  line.remove_prefix(token.size());
  return token;
}

std::optional<std::uint64_t> unsigned_number(std::string_view token) noexcept {
  if (token.empty()) {
    return std::nullopt;
  }

  std::uint64_t value = 0;
  const auto* const begin = token.data();
  const auto* const end = begin + token.size();
  const auto [parsed, error] = std::from_chars(begin, end, value);
  if (error != std::errc{} || parsed != end) {
    return std::nullopt;
  }
  return value;
}

Pressure psi_level(std::string_view value) noexcept {
  const auto dot = value.find('.');
  auto integer = value;
  if (dot != std::string_view::npos) {
    integer.remove_suffix(integer.size() - dot);
  }
  const auto whole = unsigned_number(integer);
  if (!whole || *whole > 100) {
    return Pressure::unknown;
  }
  if (dot != std::string_view::npos) {
    value.remove_prefix(dot + 1);
    const auto digits = *whole == 100 ? "0" : "0123456789";
    if (value.empty() || value.find_first_not_of(digits) != std::string_view::npos) {
      return Pressure::unknown;
    }
  }
  if (*whole >= 10) {
    return Pressure::critical;
  }
  if (*whole >= 1) {
    return Pressure::warning;
  }
  return Pressure::normal;
}

Pressure parse_psi(std::string_view psi) noexcept {
  constexpr std::string_view key = "avg10=";
  for (const auto raw_line : psi | std::views::split('\n')) {
    std::string_view line{raw_line};
    if (next_token(line) != "some") {
      continue;
    }
    for (auto token = next_token(line); !token.empty(); token = next_token(line)) {
      if (token.starts_with(key)) {
        token.remove_prefix(key.size());
        return psi_level(token);
      }
    }
  }
  return Pressure::unknown;
}

#if defined(__APPLE__)
class HostPort {
public:
  HostPort() noexcept : port_(mach_host_self()) {}
  HostPort(const HostPort&) = delete;
  HostPort& operator=(const HostPort&) = delete;

  ~HostPort() {
    if (port_ != MACH_PORT_NULL) {
      mach_port_deallocate(mach_task_self(), port_);
    }
  }

  [[nodiscard]] host_t get() const noexcept { return port_; }

private:
  host_t port_;
};
#elif defined(__linux__)
class ProcFile {
public:
  explicit ProcFile(const char* path) noexcept : descriptor_(open(path, O_RDONLY | O_CLOEXEC)) {}
  ProcFile(const ProcFile&) = delete;
  ProcFile& operator=(const ProcFile&) = delete;

  ~ProcFile() {
    if (descriptor_ >= 0) {
      close(descriptor_);
    }
  }

  [[nodiscard]] int get() const noexcept { return descriptor_; }

private:
  int descriptor_;
};

// Read one extra byte to distinguish oversized and exactly full records.
using ProcBuffer = std::array<char, 64 * 1'024 + 1>;

Result<std::string_view> read_procfile(const char* path, ProcBuffer& buffer) noexcept {
  const ProcFile file(path);
  if (file.get() < 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }

  std::size_t used = 0;
  while (used < buffer.size()) {
    const auto count = read(file.get(), buffer.data() + used, buffer.size() - used);
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
    }
    if (count == 0) {
      return std::string_view{buffer.data(), used};
    }
    used += static_cast<std::size_t>(count);
  }
  return std::unexpected(invalid);
}
#endif
} // namespace

std::string_view pressure_name(Pressure pressure) noexcept {
  switch (pressure) {
  case Pressure::normal:
    return "normal";
  case Pressure::warning:
    return "warning";
  case Pressure::critical:
    return "critical";
  case Pressure::unknown:
    return "unknown";
  }
  return "unknown";
}

namespace detail {
Result<MemorySample> derive_memory(const MemoryPages& pages, Pressure pressure) noexcept {
  if (pages.total_bytes == 0 || pages.page_size == 0 || pages.purgeable > pages.internal) {
    return std::unexpected(invalid);
  }

  const auto capacity_pages = pages.total_bytes / pages.page_size;
  const auto anonymous = pages.internal - pages.purgeable;
  if (anonymous > capacity_pages || pages.wired > capacity_pages - anonymous ||
      pages.compressor > capacity_pages - anonymous - pages.wired) {
    return std::unexpected(invalid);
  }

  const auto used = (anonymous + pages.wired + pages.compressor) * pages.page_size;
  return MemorySample{pages.total_bytes, used, pages.total_bytes - used, pressure};
}

Pressure darwin_pressure(int level) noexcept {
  switch (level) {
  case 1:
    return Pressure::normal;
  case 2:
    return Pressure::warning;
  case 4:
    return Pressure::critical;
  default:
    return Pressure::unknown;
  }
}

Result<MemorySample> parse_meminfo(const LinuxMemoryRecords& records) noexcept {
  std::optional<std::uint64_t> total;
  std::optional<std::uint64_t> available;
  constexpr std::uint64_t bytes_per_kib = 1'024;
  for (const auto raw_line : records.meminfo | std::views::split('\n')) {
    std::string_view line{raw_line};
    const auto label = next_token(line);
    if (label != "MemTotal:" && label != "MemAvailable:") {
      continue;
    }

    auto& field = label == "MemTotal:" ? total : available;
    const auto value = unsigned_number(next_token(line));
    if (field || !value || *value > std::numeric_limits<std::uint64_t>::max() / bytes_per_kib ||
        next_token(line) != "kB" || !next_token(line).empty()) {
      return std::unexpected(invalid);
    }
    field = *value * bytes_per_kib;
  }
  if (!total || !available || *total == 0 || *available > *total) {
    return std::unexpected(invalid);
  }
  return MemorySample{*total, *total - *available, *available, parse_psi(records.psi)};
}
} // namespace detail

Result<MemorySample> sample_memory() noexcept {
#if defined(__APPLE__)
  const HostPort host;
  if (host.get() == MACH_PORT_NULL) {
    return std::unexpected(ProbeError{ErrorCode::system_failure});
  }

  vm_statistics64_data_t stats{};
  mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
  const auto stats_status = host_statistics64(host.get(), HOST_VM_INFO64,
                                              reinterpret_cast<host_info64_t>(&stats), &count);
  if (stats_status != KERN_SUCCESS || count < HOST_VM_INFO64_COUNT) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, stats_status});
  }

  vm_size_t page_size = 0;
  const auto page_status = host_page_size(host.get(), &page_size);
  if (page_status != KERN_SUCCESS) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, page_status});
  }

  std::uint64_t total = 0;
  std::size_t total_size = sizeof(total);
  if (sysctlbyname("hw.memsize", &total, &total_size, nullptr, 0) != 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }
  if (total_size != sizeof(total)) {
    return std::unexpected(ProbeError{ErrorCode::system_failure});
  }

  int level = 0;
  std::size_t level_size = sizeof(level);
  auto pressure = Pressure::unknown;
  if (sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &level_size, nullptr, 0) == 0 &&
      level_size == sizeof(level)) {
    pressure = detail::darwin_pressure(level);
  }
  return detail::derive_memory({total, page_size, stats.internal_page_count, stats.purgeable_count,
                                stats.wire_count, stats.compressor_page_count},
                               pressure);
#elif defined(__linux__)
  ProcBuffer buffer{};
  const auto records = read_procfile("/proc/meminfo", buffer);
  if (!records) {
    return std::unexpected(records.error());
  }

  auto sample = detail::parse_meminfo({*records});
  if (sample) {
    const auto psi = read_procfile("/proc/pressure/memory", buffer);
    if (psi) {
      sample->pressure = parse_psi(*psi);
    }
  }
  return sample;
#endif
}
} // namespace statwell
