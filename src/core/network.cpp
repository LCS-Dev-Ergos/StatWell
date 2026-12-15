//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/network.cpp
 * @brief Reads native interface byte counters and derives receive and transmit rates.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/network.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <net/if.h>
#include <system_error>
#include <type_traits>
#include <utility>

#if defined(__APPLE__)
#include <algorithm>
#include <cstring>
#include <limits>
#include <net/if_mib.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <cstdio>
#include <ifaddrs.h>
#include <memory>
#include <sys/socket.h>
#endif

namespace statwell {
namespace {
constexpr ProbeError invalid_input{ErrorCode::invalid_input};
constexpr ProbeError unavailable{ErrorCode::unavailable};
constexpr std::string_view whitespace = " \t\r\n";

std::string_view trim(std::string_view text) noexcept {
  const auto start = text.find_first_not_of(whitespace);
  if (start == std::string_view::npos) {
    return {};
  }
  text.remove_prefix(start);
  text.remove_suffix(text.size() - 1 - text.find_last_not_of(whitespace));
  return text;
}

#if defined(__APPLE__)
Result<NetworkCounters> read_native_counters(std::string_view interface_name) noexcept {
  std::array<char, IF_NAMESIZE> name{};
  std::copy(interface_name.begin(), interface_name.end(), name.begin());
  const unsigned int index = if_nametoindex(name.data());
  if (index == 0) {
    return std::unexpected(unavailable);
  }
  if (index > static_cast<unsigned int>(std::numeric_limits<int>::max())) {
    return std::unexpected(invalid_input);
  }

  std::array mib{CTL_NET,       PF_LINK, NETLINK_GENERIC, IFMIB_IFDATA, static_cast<int>(index),
                 IFDATA_GENERAL};
  ifmibdata data{};
  std::size_t size = sizeof(data);
  if (sysctl(mib.data(), static_cast<unsigned int>(mib.size()), &data, &size, nullptr, 0) != 0) {
    const int code = errno;
    if (code == ENOENT || code == ENXIO) {
      return std::unexpected(unavailable);
    }
    return std::unexpected(ProbeError{ErrorCode::system_failure, code});
  }
  if (size != sizeof(data)) {
    return std::unexpected(invalid_input);
  }
  const auto name_size = strnlen(data.ifmd_name, sizeof(data.ifmd_name));
  if (std::string_view(data.ifmd_name, name_size) != interface_name ||
      (data.ifmd_flags & IFF_UP) == 0) {
    return std::unexpected(unavailable);
  }
  return NetworkCounters{data.ifmd_data.ifi_ibytes, data.ifmd_data.ifi_obytes};
}
#elif defined(__linux__)
Result<NetworkCounters> read_native_counters(std::string_view interface_name) noexcept {
  ifaddrs* raw = nullptr;
  if (getifaddrs(&raw) != 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }
  const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> interfaces(raw, freeifaddrs);
  bool up = false;
  for (const auto* entry = interfaces.get(); entry != nullptr; entry = entry->ifa_next) {
    if (entry->ifa_name != nullptr && entry->ifa_addr != nullptr &&
        entry->ifa_addr->sa_family == AF_PACKET && interface_name == entry->ifa_name) {
      up = (entry->ifa_flags & IFF_UP) != 0;
      break;
    }
  }
  if (!up) {
    return std::unexpected(unavailable);
  }

  const std::unique_ptr<std::FILE, decltype(&std::fclose)> file(std::fopen("/proc/net/dev", "r"),
                                                                &std::fclose);
  if (!file) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }

  // Every row contains a bounded interface name and 16 decimal counters.
  std::array<char, 512> line{};
  errno = 0;
  while (std::fgets(line.data(), static_cast<int>(line.size()), file.get()) != nullptr) {
    const std::string_view text(line.data());
    if (!text.ends_with('\n')) {
      return std::unexpected(invalid_input);
    }
    const auto parsed =
        detail::parse_net_dev_line({.text = text, .interface_name = interface_name});
    if (parsed || parsed.error().code != ErrorCode::unavailable) {
      return parsed;
    }
  }
  if (std::ferror(file.get()) != 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }
  return std::unexpected(unavailable);
}
#endif
} // namespace

Result<NetworkCounters> detail::parse_net_dev_line(NetDevRow row) noexcept {
  auto [line, interface_name] = row;
  if (interface_name.empty()) {
    return std::unexpected(invalid_input);
  }
  const auto separator = line.rfind(':');
  if (separator == std::string_view::npos) {
    return std::unexpected(unavailable);
  }
  auto name = line;
  name.remove_suffix(name.size() - separator);
  if (trim(name) != interface_name) {
    return std::unexpected(unavailable);
  }
  line.remove_prefix(separator + 1);

  std::array<std::uint64_t, 16> fields{};
  for (auto& value : fields) {
    line = trim(line);
    if (line.empty()) {
      return std::unexpected(invalid_input);
    }
    auto token = line;
    if (const auto end = line.find_first_of(whitespace); end != std::string_view::npos) {
      token.remove_suffix(token.size() - end);
    }
    const auto* const begin = token.data();
    const auto* const end = begin + token.size();
    const auto [parsed, error] = std::from_chars(begin, end, value);
    if (error != std::errc{} || parsed != end) {
      return std::unexpected(invalid_input);
    }
    line.remove_prefix(token.size());
  }
  if (!trim(line).empty()) {
    return std::unexpected(invalid_input);
  }
  return NetworkCounters{fields[0], fields[8]};
}

Result<NetworkCounters> read_network_counters(std::string_view interface_name) noexcept {
  if (interface_name.empty() || interface_name.size() >= IF_NAMESIZE ||
      interface_name.find('\0') != std::string_view::npos) {
    return std::unexpected(invalid_input);
  }
  return read_native_counters(interface_name);
}

Result<NetworkSample> derive_network(const NetworkCounters& before, const NetworkCounters& after,
                                     std::chrono::duration<double> elapsed) noexcept {
  const double seconds = elapsed.count();
  if (seconds <= 0.0 || !std::isfinite(seconds) || after.received_bytes < before.received_bytes ||
      after.sent_bytes < before.sent_bytes) {
    return std::unexpected(unavailable);
  }

  const auto download = static_cast<double>(after.received_bytes - before.received_bytes) / seconds;
  const auto upload = static_cast<double>(after.sent_bytes - before.sent_bytes) / seconds;
  if (!std::isfinite(download) || !std::isfinite(upload)) {
    return std::unexpected(unavailable);
  }
  return NetworkSample{download, upload};
}

NetworkProbe::NetworkProbe(std::string interface_name)
    : interface_name_(std::move(interface_name)) {}

Result<NetworkSample> NetworkProbe::sample() noexcept {
  const auto counters = read_network_counters(interface_name_);
  return observe(counters, std::chrono::steady_clock::now());
}

Result<NetworkSample> NetworkProbe::observe(const Result<NetworkCounters>& counters,
                                            std::chrono::steady_clock::time_point now) noexcept {
  if (!counters) {
    return std::unexpected(counters.error());
  }

  const auto before = std::exchange(previous_, Reading{*counters, now});
  if (!before || now <= before->at) {
    return std::unexpected(unavailable);
  }

  // The positive distance between two time points may exceed the signed clock representation.
  using Tick = std::chrono::steady_clock::duration;
  using UnsignedTick = std::make_unsigned_t<Tick::rep>;
  const auto elapsed = static_cast<UnsignedTick>(now.time_since_epoch().count()) -
                       static_cast<UnsignedTick>(before->at.time_since_epoch().count());
  return derive_network(before->counters, *counters,
                        std::chrono::duration<UnsignedTick, Tick::period>(elapsed));
}
} // namespace statwell
