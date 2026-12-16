//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/core/network.cpp
 * @brief Verifies rate calculation, baseline handling, parsing and native counters.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/network.hpp"

#if defined(__linux__)
#include "core/network_linux.hpp"
#endif

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <ifaddrs.h>
#include <iostream>
#include <limits>
#include <memory>
#include <net/if.h>
#include <string>
#include <string_view>
#include <sys/socket.h>

namespace {
using statwell::ErrorCode;
using statwell::NetworkCounters;
using namespace std::chrono_literals;

void expect(bool condition, std::string_view description) {
  if (!condition) {
    std::cerr << description << '\n';
    std::exit(EXIT_FAILURE);
  }
}

template <class T>
bool has_error(const statwell::Result<T>& result, ErrorCode code, int native_code = 0) {
  return !result && result.error().code == code && result.error().native_code == native_code;
}

void check_rates() {
  const auto result = statwell::derive_network({100, 200}, {300, 500}, 2s);
  expect(result && result->download_bytes_per_second == 100.0 &&
             result->upload_bytes_per_second == 150.0,
         "Network throughput uses the elapsed seconds for both counters");
  const auto no_traffic = statwell::derive_network({100, 200}, {100, 200}, 1s);
  expect(no_traffic && no_traffic->download_bytes_per_second == 0.0 &&
             no_traffic->upload_bytes_per_second == 0.0,
         "A valid quiet interval reports zero throughput");
  constexpr auto max = std::numeric_limits<std::uint64_t>::max();
  const auto near_limit = statwell::derive_network({max - 2, max - 3}, {max, max}, 1s);
  expect(near_limit && near_limit->download_bytes_per_second == 2.0 &&
             near_limit->upload_bytes_per_second == 3.0,
         "Small byte deltas remain accurate near the counter limit");
  expect(has_error(statwell::derive_network({}, {}, 0s), ErrorCode::unavailable) &&
             has_error(statwell::derive_network({}, {}, -1s), ErrorCode::unavailable),
         "A nonpositive interval reports unavailable");
  expect(has_error(statwell::derive_network({2, 1}, {1, 2}, 1s), ErrorCode::unavailable) &&
             has_error(statwell::derive_network({1, 2}, {2, 1}, 1s), ErrorCode::unavailable),
         "Rollback of either direction invalidates the interval");
}

void check_probe_state() {
  using Clock = std::chrono::steady_clock;
  const Clock::time_point start{};
  statwell::NetworkProbe probe("fixture");
  expect(has_error(probe.observe(NetworkCounters{100, 200}, start), ErrorCode::unavailable),
         "The first valid reading sets the baseline");
  expect(
      has_error(probe.observe(std::unexpected(statwell::ProbeError{ErrorCode::system_failure, 5}),
                              start + 1s),
                ErrorCode::system_failure, 5),
      "A read failure keeps its native diagnostic");
  const auto recovered = probe.observe(NetworkCounters{200, 300}, start + 2s);
  expect(recovered && recovered->download_bytes_per_second == 50.0 &&
             recovered->upload_bytes_per_second == 50.0,
         "Read failure preserves the previous counters and timestamp");
  expect(has_error(probe.observe(NetworkCounters{1, 1}, start + 3s), ErrorCode::unavailable),
         "Counter rollback reports unavailable");
  const auto reset = probe.observe(NetworkCounters{3, 5}, start + 4s);
  expect(reset && reset->download_bytes_per_second == 2.0 && reset->upload_bytes_per_second == 4.0,
         "A reading after rollback uses the new baseline");
  expect(has_error(probe.observe(NetworkCounters{4, 6}, start + 4s), ErrorCode::unavailable),
         "An unchanged timestamp reports unavailable");
  const auto after_equal = probe.observe(NetworkCounters{5, 7}, start + 5s);
  expect(after_equal && after_equal->download_bytes_per_second == 1.0,
         "An unchanged time still records the newly read counters");

  statwell::NetworkProbe spanning("fixture");
  expect(has_error(spanning.observe(NetworkCounters{}, Clock::time_point::min()),
                   ErrorCode::unavailable),
         "A time point at the clock minimum can establish a baseline");
  const auto longest = spanning.observe(NetworkCounters{1, 1}, Clock::time_point::max());
  expect(longest && std::isfinite(longest->download_bytes_per_second) &&
             longest->download_bytes_per_second > 0.0,
         "The full clock interval can be measured without signed overflow");
}

void check_proc_parser() {
  const auto row = statwell::detail::parse_net_dev_line(
      {.text = " fixture:\t18446744073709551615 0 0 0 0 0 0 0 321 0 0 0 0 0 0 0\n",
       .interface_name = "fixture"});
  expect(row && row->received_bytes == std::numeric_limits<std::uint64_t>::max() &&
             row->sent_bytes == 321,
         "The Linux parser reads unsigned 64-bit receive and transmit byte counters");
  expect(has_error(statwell::detail::parse_net_dev_line(
                       {.text = "fixture-a: 1 2 3", .interface_name = "fixture"}),
                   ErrorCode::unavailable),
         "A name prefix does not match");
  expect(has_error(statwell::detail::parse_net_dev_line(
                       {.text = "fixture: 1 2 3", .interface_name = "fixture"}),
                   ErrorCode::invalid_input),
         "A truncated row for the requested interface is invalid");
  expect(has_error(statwell::detail::parse_net_dev_line(
                       {.text = "fixture: 18446744073709551616 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0",
                        .interface_name = "fixture"}),
                   ErrorCode::invalid_input),
         "A counter greater than uint64_t is invalid");
  expect(has_error(statwell::detail::parse_net_dev_line(
                       {.text = "fixture: 1 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0 5",
                        .interface_name = "fixture"}),
                   ErrorCode::invalid_input),
         "Unexpected extra tokens invalidate a matching row");
}

#if defined(__linux__)
void check_addressless_interface() {
  char name[] = "tunnel0";
  ifaddrs tunnel{};
  tunnel.ifa_name = name;
  tunnel.ifa_flags = IFF_UP;
  ifaddrs unnamed{};
  unnamed.ifa_next = &tunnel;
  using statwell::detail::interface_is_up;
  expect(interface_is_up(&unnamed, name), "An active tunnel needs no link address");
  expect(!interface_is_up(&unnamed, "missing"), "A missing interface is unavailable");
  tunnel.ifa_flags = 0;
  expect(!interface_is_up(&unnamed, name), "An inactive tunnel is unavailable");
}
#endif

void check_native_counters() {
  expect(has_error(statwell::read_network_counters(""), ErrorCode::invalid_input),
         "An empty interface name is invalid");
  expect(has_error(statwell::read_network_counters(std::string(IF_NAMESIZE, 'x')),
                   ErrorCode::invalid_input),
         "An oversized interface name is invalid");
  expect(has_error(statwell::read_network_counters(std::string_view("fixture\0suffix", 14)),
                   ErrorCode::invalid_input),
         "An embedded null cannot truncate an interface name");
  expect(has_error(statwell::read_network_counters("zz-sw-missing"), ErrorCode::unavailable),
         "A missing interface reports unavailable");

  ifaddrs* raw = nullptr;
  expect(getifaddrs(&raw) == 0, "The host can enumerate its interfaces");
  const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> interfaces(raw, freeifaddrs);
  unsigned int highest_index = 0;
  std::string_view highest_name;
  for (const auto* entry = interfaces.get(); entry != nullptr; entry = entry->ifa_next) {
    if (entry->ifa_name == nullptr || (entry->ifa_flags & IFF_UP) == 0) {
      continue;
    }
#if defined(__APPLE__)
    if (entry->ifa_addr == nullptr || entry->ifa_addr->sa_family != AF_LINK) {
      continue;
    }
#elif defined(__linux__)
    if (entry->ifa_addr == nullptr) {
      expect(statwell::read_network_counters(entry->ifa_name).has_value(),
             "An active interface without a link address still exposes byte counters");
    }
#endif
    const auto index = if_nametoindex(entry->ifa_name);
    if (index > highest_index) {
      highest_index = index;
      highest_name = entry->ifa_name;
    }
  }
  expect(highest_index != 0, "The host has an active interface");
  expect(statwell::read_network_counters(highest_name).has_value(),
         "The probe reads the active interface with the highest index");
}
} // namespace

int main() try {
  check_rates();
  check_probe_state();
  check_proc_parser();
#if defined(__linux__)
  check_addressless_interface();
#endif
  check_native_counters();
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
