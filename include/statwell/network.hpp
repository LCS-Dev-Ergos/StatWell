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
  std::uint64_t received_bytes; ///< Bytes received since the native counter started.
  std::uint64_t sent_bytes;     ///< Bytes transmitted since the native counter started.
};

/// Receive and transmit rates in bytes per second.
struct NetworkSample {
  double download_bytes_per_second; ///< Receive delta divided by elapsed seconds.
  double upload_bytes_per_second;   ///< Transmit delta divided by elapsed seconds.
};

/// Reads counters for an active interface.
/// @param interface_name Borrowed nonempty name shorter than IF_NAMESIZE, without NUL.
/// @return Byte counters, or invalid_input for a malformed name or native record, unavailable for a
/// missing or inactive interface, and system_failure when a native read fails.
[[nodiscard]] Result<NetworkCounters>
read_network_counters(std::string_view interface_name) noexcept;

/// Computes rates for the supplied elapsed time in seconds.
/// @param before Earlier counters for the interface.
/// @param after Later counters for the same interface.
/// @param elapsed Monotonic time between the two observations.
/// @return Rates in bytes per second, or unavailable for a counter rollback, a nonpositive or
/// nonfinite interval, or a nonfinite rate. A successful interval with no traffic yields zero.
[[nodiscard]] Result<NetworkSample> derive_network(const NetworkCounters& before,
                                                   const NetworkCounters& after,
                                                   std::chrono::duration<double> elapsed) noexcept;

/// Maintains a counter and time baseline for one interface. Serialize calls on each instance.
class NetworkProbe {
public:
  /// Binds this probe to one interface.
  /// @param interface_name Owned name validated on each call to sample().
  explicit NetworkProbe(std::string interface_name);

  /// Reads counters for the selected interface and applies the baseline rules of observe().
  /// @return Rates since the previous valid read, unavailable for a new baseline,
  /// or the interface lookup error.
  [[nodiscard]] Result<NetworkSample> sample() noexcept;

  /// Copies each successful observation and its steady-clock time into the baseline.
  /// The first reading, a nonincreasing timestamp or a counter rollback reports unavailable
  /// and establishes a new baseline. A supplied read error preserves the old baseline.
  /// @param counters Borrowed native counters or a failed read for this interface.
  /// @param now Observation time on the same steady clock as the previous reading.
  /// @return Interval rates, unavailable for an unusable interval, or the supplied error.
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
