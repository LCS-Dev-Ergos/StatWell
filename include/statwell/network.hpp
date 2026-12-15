//===------------------------------------------------------------------------------------------===//
/**
 * @file include/statwell/network.hpp
 * @brief Defines interface counters, rate sampling and Linux counter parsing.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/result.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace statwell {
/// Cumulative receive and transmit byte counters for one interface.
struct NetworkCounters {
  std::uint64_t received_bytes;
  std::uint64_t sent_bytes;
};

/// Receive and transmit rates in bytes per second.
struct NetworkSample {
  double download_bytes_per_second;
  double upload_bytes_per_second;
};

/// Reads counters for an active interface. The name is borrowed for this call.
/// Returns invalid_input for a malformed name or native record, unavailable for a missing
/// or inactive interface, and system_failure when a native read fails.
[[nodiscard]] Result<NetworkCounters>
read_network_counters(std::string_view interface_name) noexcept;

/// Computes rates for the supplied elapsed time in seconds.
/// Returns unavailable for a counter rollback, a nonpositive or nonfinite interval,
/// or a nonfinite rate. A successful interval with no traffic yields zero.
[[nodiscard]] Result<NetworkSample> derive_network(const NetworkCounters& before,
                                                   const NetworkCounters& after,
                                                   std::chrono::duration<double> elapsed) noexcept;

/// Maintains a counter and time baseline for one interface. Serialize calls on each instance.
class NetworkProbe {
public:
  /// Takes ownership of the interface name. Each call to sample validates the name.
  explicit NetworkProbe(std::string interface_name);

  /// Reads counters for the selected interface and applies the baseline rules of observe.
  [[nodiscard]] Result<NetworkSample> sample() noexcept;

  /// Copies each successful observation and its steady-clock time into the baseline.
  /// The first reading, a nonincreasing timestamp or a counter rollback reports unavailable
  /// and establishes a new baseline. A supplied read error preserves the old baseline.
  [[nodiscard]] Result<NetworkSample> observe(const Result<NetworkCounters>& counters,
                                              std::chrono::steady_clock::time_point now) noexcept;

private:
  struct Reading {
    NetworkCounters counters;
    std::chrono::steady_clock::time_point at;
  };

  std::string interface_name_;
  std::optional<Reading> previous_;
};

namespace detail {
/// Borrows one Linux /proc/net/dev row and the interface name for that lookup.
struct NetDevRow {
  std::string_view text;
  std::string_view interface_name;
};

/// Parses 16 counters for the named interface. Returns unavailable for a different row
/// and invalid_input for an empty interface name or malformed selected counters.
[[nodiscard]] Result<NetworkCounters> parse_net_dev_line(NetDevRow row) noexcept;
} // namespace detail
} // namespace statwell
