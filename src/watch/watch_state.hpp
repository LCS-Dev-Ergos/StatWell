//===------------------------------------------------------------------------------------------===//
/**
 * @file src/watch/watch_state.hpp
 * @brief Defines event arguments, freshness identity and delivery state.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "protocol/snapshot_decode.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace statwell {
/// Borrow both names from the caller for the duration of a watch.
struct WatchSelection {
  std::string_view metric;
  std::string_view event;
};

namespace watch {
enum class Freshness : std::uint8_t { current, future, expired };

/// Delivery key for a single watch. A freshness transition can occur without a new sample.
struct EventIdentity {
  std::string instance;
  std::uint64_t sequence;
  Freshness freshness;
  bool refreshing;

  /// Compare the publisher, attempt sequence, freshness and refresh flag.
  bool operator==(const EventIdentity&) const = default;
};

struct Event {
  EventIdentity identity;
  std::vector<std::string> arguments;
  /// Time until the next freshness transition, capped to recheck the lease and sleep clock.
  std::chrono::milliseconds recheck_after;
};

/// Accept 1 to 64 ASCII letters, digits, dots, underscores or hyphens without a leading double
/// hyphen.
[[nodiscard]] bool valid_name(std::string_view name) noexcept;
/// Require a known metric or package provider and a valid event name.
[[nodiscard]] bool valid_selection(const WatchSelection& selection) noexcept;
/// Build an owning event registration for a validated name.
[[nodiscard]] std::vector<std::string> registration_arguments(std::string_view event);
/// Build an owning trigger for a validated selection at Unix time in milliseconds.
/// Return no event if the publication omits this metric.
[[nodiscard]] std::optional<Event> project_event(const DecodedSnapshot& snapshot,
                                                 const WatchSelection& selection,
                                                 std::int64_t now_ms);

class DeliveryState {
public:
  using Clock = std::chrono::steady_clock;

  /// Check whether startup, a disconnect or the periodic replay requires registration.
  [[nodiscard]] bool registration_due(Clock::time_point now) const noexcept;
  /// Bound a connected wait by the next periodic replay.
  [[nodiscard]] Clock::time_point next_registration() const noexcept { return next_registration_; }
  /// Schedule registration in 30 seconds and allow the current value to replay.
  void registered(Clock::time_point now) noexcept;
  /// Compare instance, metric sequence, freshness and refresh state with the last delivery.
  [[nodiscard]] bool trigger_due(std::string_view event,
                                 const EventIdentity& identity) const noexcept;
  /// Remember a successful send for this event only.
  void delivered(std::string_view event, EventIdentity identity);
  /// Reset the reconnect delay after all due events have been sent.
  void completed() noexcept;
  /// Forget the connection and return the delay before retrying, capped at 30 seconds.
  [[nodiscard]] std::chrono::seconds disconnected() noexcept;

private:
  std::map<std::string, EventIdentity, std::less<>> delivered_;
  Clock::time_point next_registration_{Clock::time_point::min()};
  std::chrono::seconds reconnect_delay_{1};
};
} // namespace watch
} // namespace statwell
