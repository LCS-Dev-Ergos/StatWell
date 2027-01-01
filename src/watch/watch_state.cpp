//===------------------------------------------------------------------------------------------===//
/**
 * @file src/watch/watch_state.cpp
 * @brief Projects readings into events and tracks freshness, replay and reconnects.
 */
//===------------------------------------------------------------------------------------------===//

#include "watch_state.hpp"

#include "protocol/metric_fields.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <sstream>
#include <utility>

namespace statwell::watch {
namespace {
using namespace std::chrono_literals;

struct FreshnessCheck {
  Freshness state;
  std::chrono::milliseconds delay;
};

FreshnessCheck freshness(const DecodedSnapshotMetric& metric, std::int64_t now_ms) noexcept {
  if (metric.value_at_unix_ms <= 0 || metric.max_age_ms <= 0) {
    return {Freshness::current, 1s};
  }
  if (now_ms < metric.value_at_unix_ms) {
    const auto delay =
        now_ms < 0 ? 1'000 : std::min<std::int64_t>(metric.value_at_unix_ms - now_ms, 1'000);
    return {Freshness::future, std::chrono::milliseconds{delay}};
  }
  // Subtract before adding the Lua grace period to avoid overflowing large timestamps.
  const auto age = now_ms - metric.value_at_unix_ms;
  if (age < metric.max_age_ms) {
    return {Freshness::current, 1s};
  }
  const auto overdue = std::chrono::milliseconds{age - metric.max_age_ms};
  if (overdue >= 1s) {
    return {Freshness::expired, 1s};
  }
  return {Freshness::current, 1s - overdue};
}

template <class T>
void add_argument(std::vector<std::string>& arguments, std::string_view name, T number) {
  auto field = std::string(name);
  field += '=';
  field += std::to_string(number);
  arguments.push_back(std::move(field));
}

void append_value(std::vector<std::string>& arguments, const SnapshotValue& value) {
  if (const auto* system = std::get_if<MetricValue>(&value)) {
    const auto write = [&](std::string_view key, const auto& datum) {
      std::ostringstream field;
      field.imbue(std::locale::classic());
      field << std::fixed << std::setprecision(6) << std::boolalpha << key << '=' << datum;
      arguments.push_back(std::move(field).str());
    };
    detail::value_fields(*system, write);
  } else if (const auto* packages = std::get_if<PackageCounts>(&value)) {
    add_argument(arguments, "total", packages->total);
    if (packages->breakdown) {
      add_argument(arguments, "formulae", packages->breakdown->formulae);
      add_argument(arguments, "casks", packages->breakdown->casks);
    }
  }
}
} // namespace

bool valid_name(std::string_view name) noexcept {
  return !name.empty() && !name.starts_with("--") && name.size() <= 64 &&
         name.find_first_not_of(
             "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
             std::string_view::npos;
}

bool valid_selection(const WatchSelection& selection) noexcept {
  return valid_name(selection.event) && (parse_metric(selection.metric).has_value() ||
                                         parse_package_provider(selection.metric).has_value());
}

std::vector<std::string> registration_arguments(std::string_view event) {
  return {"--add", "event", std::string(event)};
}

std::optional<Event> project_event(const DecodedSnapshot& snapshot, const WatchSelection& selection,
                                   std::int64_t now_ms) {
  const auto found = snapshot.metrics.find(selection.metric);
  if (found == snapshot.metrics.end()) {
    return std::nullopt;
  }

  const auto& metric = found->second;
  const auto check = freshness(metric, now_ms);
  Event event{{snapshot.instance_id, metric.attempt.sequence, check.state, metric.refreshing},
              {"--trigger", std::string(selection.event), "instance_id=" + snapshot.instance_id},
              check.delay};
  auto& arguments = event.arguments;
  add_argument(arguments, "captured_at_unix_ms", snapshot.captured_at_unix_ms);
  arguments.emplace_back(metric.attempt.sequence == 0 ? "status=unavailable"
                         : metric.error               ? "status=error"
                                                      : "status=ok");
  add_argument(arguments, "sequence", metric.attempt.sequence);
  add_argument(arguments, "sampled_at_unix_ms", metric.attempt.sampled_at_unix_ms);
  add_argument(arguments, "value_at_unix_ms", metric.value_at_unix_ms);
  add_argument(arguments, "max_age_ms", metric.max_age_ms);
  arguments.emplace_back(metric.refreshing ? "refreshing=true" : "refreshing=false");
  if (metric.error) {
    arguments.emplace_back(std::string("error=") + std::string(error_name(metric.error->code)));
    add_argument(arguments, "native_code", metric.error->native_code);
  }
  if (metric.value) {
    append_value(arguments, *metric.value);
  }
  return event;
}

bool DeliveryState::registration_due(Clock::time_point now) const noexcept {
  return now >= next_registration_;
}

void DeliveryState::registered(Clock::time_point now) noexcept {
  delivered_.clear();
  next_registration_ = now + std::chrono::seconds{30};
}

bool DeliveryState::trigger_due(std::string_view event,
                                const EventIdentity& identity) const noexcept {
  const auto previous = delivered_.find(event);
  return previous == delivered_.end() || previous->second != identity;
}

void DeliveryState::delivered(std::string_view event, EventIdentity identity) {
  delivered_.insert_or_assign(std::string(event), std::move(identity));
}

void DeliveryState::completed() noexcept { reconnect_delay_ = std::chrono::seconds{1}; }

std::chrono::seconds DeliveryState::disconnected() noexcept {
  next_registration_ = Clock::time_point::min();
  delivered_.clear();
  const auto delay = reconnect_delay_;
  reconnect_delay_ = std::min(reconnect_delay_ * 2, std::chrono::seconds{30});
  return delay;
}
} // namespace statwell::watch
