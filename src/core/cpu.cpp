//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/cpu.cpp
 * @brief Reads native CPU ticks and computes utilization from successive counters.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/cpu.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <limits>
#include <system_error>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/processor_info.h>
#elif defined(__linux__)
#include <cerrno>
#include <cstdio>
#include <memory>
#endif

namespace statwell {
namespace {
constexpr ProbeError invalid_input{ErrorCode::invalid_input};
constexpr ProbeError unavailable{ErrorCode::unavailable};

std::string_view next_field(std::string_view& line) noexcept {
  constexpr std::string_view whitespace = " \t\r";
  const auto start = line.find_first_not_of(whitespace);
  if (start == std::string_view::npos) {
    line = {};
    return {};
  }
  line.remove_prefix(start);
  auto field = line;
  if (const auto end = line.find_first_of(whitespace); end != std::string_view::npos) {
    field.remove_suffix(field.size() - end);
  }
  line.remove_prefix(field.size());
  return field;
}

bool add_ticks(std::uint64_t& total, std::uint64_t extra) noexcept {
  if (extra > std::numeric_limits<std::uint64_t>::max() - total) {
    return false;
  }
  total += extra;
  return true;
}

#if defined(__APPLE__)
struct ProcessorLoad {
  ProcessorLoad() = default;
  ProcessorLoad(const ProcessorLoad&) = delete;
  ProcessorLoad& operator=(const ProcessorLoad&) = delete;

  ~ProcessorLoad() {
    if (ticks != nullptr) {
      vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(ticks),
                    static_cast<vm_size_t>(count) * sizeof(*ticks));
    }
    if (host != MACH_PORT_NULL) {
      mach_port_deallocate(mach_task_self(), host);
    }
  }

  host_t host = mach_host_self();
  processor_info_array_t ticks = nullptr;
  mach_msg_type_number_t count = 0;
};
#endif
} // namespace

Result<CpuTicks> detail::parse_proc_stat(std::string_view line) noexcept {
  if (const auto end = line.find('\n'); end != std::string_view::npos) {
    line.remove_suffix(line.size() - end);
  }
  if (next_field(line) != "cpu") {
    return std::unexpected(invalid_input);
  }

  std::array<std::uint64_t, 8> fields{};
  std::size_t populated = 0;
  for (auto field = next_field(line); !field.empty(); field = next_field(line)) {
    std::uint64_t ticks = 0;
    const auto* const begin = field.data();
    const auto* const end = begin + field.size();
    const auto [parsed, error] = std::from_chars(begin, end, ticks);
    if (error != std::errc{} || parsed != end) {
      return std::unexpected(invalid_input);
    }
    if (populated < fields.size()) {
      fields[populated++] = ticks;
    }
  }
  if (populated < 4) {
    return std::unexpected(invalid_input);
  }

  // The guest fields are already included in user and nice. Preserve the aggregate's
  // grouping of interrupt ticks as system and of I/O wait and steal ticks as idle.
  auto [user, nice, system, idle, io_wait, irq, softirq, steal] = fields;
  if (!add_ticks(system, irq) || !add_ticks(system, softirq) || !add_ticks(idle, io_wait) ||
      !add_ticks(idle, steal)) {
    return std::unexpected(invalid_input);
  }
  return CpuTicks{user, system, idle, nice};
}

Result<CpuTicks> read_cpu_ticks() noexcept {
#if defined(__APPLE__)
  ProcessorLoad load;
  if (load.host == MACH_PORT_NULL) {
    return std::unexpected(ProbeError{ErrorCode::system_failure});
  }
  natural_t processors = 0;
  const auto status = host_processor_info(load.host, PROCESSOR_CPU_LOAD_INFO, &processors,
                                          &load.ticks, &load.count);
  if (status != KERN_SUCCESS) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, status});
  }
  if (processors == 0 || load.ticks == nullptr || load.count / CPU_STATE_MAX != processors ||
      load.count % CPU_STATE_MAX != 0) {
    return std::unexpected(invalid_input);
  }

  CpuTicks aggregate{};
  for (natural_t processor = 0; processor < processors; ++processor) {
    const auto* const ticks = load.ticks + static_cast<std::size_t>(processor) * CPU_STATE_MAX;
    aggregate.user += static_cast<std::uint32_t>(ticks[CPU_STATE_USER]);
    aggregate.system += static_cast<std::uint32_t>(ticks[CPU_STATE_SYSTEM]);
    aggregate.idle += static_cast<std::uint32_t>(ticks[CPU_STATE_IDLE]);
    aggregate.nice += static_cast<std::uint32_t>(ticks[CPU_STATE_NICE]);
  }
  return aggregate;
#elif defined(__linux__)
  const std::unique_ptr<std::FILE, decltype(&std::fclose)> file(std::fopen("/proc/stat", "r"),
                                                                &std::fclose);
  if (!file) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }

  // Only the aggregate line is needed. A fixed buffer bounds the read independently
  // of processor count and has ample room for the kernel's 64-bit counters.
  std::array<char, 512> line{};
  errno = 0;
  if (std::fgets(line.data(), static_cast<int>(line.size()), file.get()) == nullptr) {
    if (std::ferror(file.get()) != 0) {
      return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
    }
    return std::unexpected(invalid_input);
  }
  const std::string_view text(line.data());
  if (!text.ends_with('\n')) {
    return std::unexpected(invalid_input);
  }
  return detail::parse_proc_stat(text);
#endif
}

Result<CpuSample> derive_cpu(const CpuTicks& before, const CpuTicks& after) noexcept {
  if (after.user < before.user || after.system < before.system || after.idle < before.idle ||
      after.nice < before.nice) {
    return std::unexpected(unavailable);
  }

  const double user =
      static_cast<double>(after.user - before.user) + static_cast<double>(after.nice - before.nice);
  const double system = static_cast<double>(after.system - before.system);
  const double busy = user + system;
  const double total = busy + static_cast<double>(after.idle - before.idle);
  if (total == 0.0) {
    return std::unexpected(unavailable);
  }

  return CpuSample{100.0 * (user / total), 100.0 * (system / total), 100.0 * (busy / total)};
}

Result<CpuSample> CpuProbe::sample() noexcept { return observe(read_cpu_ticks()); }

Result<CpuSample> CpuProbe::observe(const Result<CpuTicks>& current) noexcept {
  if (!current) {
    return std::unexpected(current.error());
  }
  const auto sample = previous_ ? derive_cpu(*previous_, *current) : std::unexpected(unavailable);
  previous_ = *current;
  return sample;
}
} // namespace statwell
