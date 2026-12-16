//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/watch/watch_state.cpp
 * @brief Verifies event fields, freshness, delivery retries and payload limits.
 */
//===------------------------------------------------------------------------------------------===//

#include "watch/watch_state.hpp"
#include "watch/sketchybar_mach.hpp"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
using namespace std::chrono_literals;
using statwell::watch::DeliveryState;
using statwell::watch::EventIdentity;
using statwell::watch::Freshness;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

statwell::DecodedSnapshot snapshot() {
  return {"fixture",
          4,
          10'100,
          {{"cpu",
            {{2, 10'000, 10},
             10'000,
             6'000,
             false,
             std::nullopt,
             statwell::SnapshotValue{statwell::MetricValue{statwell::CpuSample{20, 10, 30}}}}},
           {"homebrew",
            {{4, 10'000, 100},
             9'000,
             2'700'000,
             true,
             statwell::ProbeError{statwell::ErrorCode::system_failure, 2},
             statwell::SnapshotValue{
                 statwell::PackageCounts{5, statwell::PackageCounts::Breakdown{3, 2}}}}}}};
}

void test_projection() {
  const auto source = snapshot();
  const auto cpu = statwell::watch::project_event(source, {"cpu", "test_event"}, 10'000);
  expect(cpu && cpu->arguments ==
                    std::vector<std::string>{"--trigger", "test_event", "instance_id=fixture",
                                             "captured_at_unix_ms=10100", "status=ok", "sequence=2",
                                             "sampled_at_unix_ms=10000", "value_at_unix_ms=10000",
                                             "max_age_ms=6000", "refreshing=false",
                                             "user_percent=20.000000", "system_percent=10.000000",
                                             "total_percent=30.000000"},
         "Wire arguments match the existing consumer format");
  const auto package = statwell::watch::project_event(source, {"homebrew", "test_event"}, 10'000);
  for (const std::string_view argument : {"status=error", "error=system_failure", "native_code=2",
                                          "refreshing=true", "total=5", "formulae=3", "casks=2"}) {
    expect(package && std::ranges::find(package->arguments, argument) != package->arguments.end(),
           "Package error preserves typed previous counts");
  }
  expect(!statwell::watch::project_event(source, {"network", "test_event"}, 10'000),
         "An absent metric produces no trigger");
  expect(statwell::watch::valid_selection({"pacman", "valid.event_1"}) &&
             !statwell::watch::valid_selection({"unknown", "event"}) &&
             !statwell::watch::valid_selection({"cpu", "invalid name"}),
         "Only supported metrics and safe event names are accepted");
}

void test_freshness_identity() {
  auto source = snapshot();
  const auto identity = [&](std::int64_t now) {
    const auto event = statwell::watch::project_event(source, {"cpu", "test"}, now);
    if (!event) {
      throw std::runtime_error("Fixture lacks CPU");
    }
    return event->identity;
  };
  const auto current = identity(10'000);
  expect(current == identity(16'999), "Delay expiry by one second for Lua wall time");
  const auto expired = identity(17'000);
  expect(expired.freshness == Freshness::expired && expired == identity(30'000),
         "An unchanged value triggers exactly one expiry change");
  const auto future = identity(9'999);
  expect(future.freshness == Freshness::future && future == identity(9'000) && current != future,
         "Clock rollback changes identity and the regular clock recovers it");
  source.metrics.at("cpu").max_age_ms = std::numeric_limits<std::int64_t>::max();
  expect(identity(std::numeric_limits<std::int64_t>::max()).freshness == Freshness::current,
         "Freshness uses overflow-safe age subtraction");
  source.metrics.at("cpu").refreshing = true;
  expect(current != identity(10'000), "Refreshing state changes identity before sequence advances");
  source.metrics.at("cpu").attempt.sequence = 3;
  expect(identity(10'000).sequence == 3, "Identity follows the metric sequence");
  source.instance_id = "new-instance";
  expect(identity(10'000).instance == "new-instance", "Identity follows a new daemon instance");
}

void test_delivery_and_payload() {
  DeliveryState delivery;
  const DeliveryState::Clock::time_point start{};
  const EventIdentity identity{"fixture", 1, Freshness::current, false};
  expect(delivery.registration_due(start), "Register on startup");
  delivery.registered(start);
  expect(delivery.trigger_due("cpu", identity), "Send first value");
  delivery.delivered("cpu", identity);
  expect(!delivery.trigger_due("cpu", identity), "Suppress an unchanged value");
  expect(delivery.trigger_due("load", identity),
         "Equal identities on different events are independent");
  delivery.delivered("load", identity);
  expect(!delivery.trigger_due("load", identity), "Suppress the second unchanged value");
  expect(!delivery.registration_due(start + 29s) && delivery.registration_due(start + 30s),
         "Re-register every 30 seconds for late subscribers");
  delivery.registered(start + 30s);
  expect(delivery.trigger_due("cpu", identity), "Registration replays an unchanged value");
  for (const auto delay : {1s, 2s, 4s, 8s, 16s, 30s, 30s}) {
    delivery.registered(start);
    delivery.delivered("cpu", identity);
    expect(delivery.disconnected() == delay, "Reconnect delay doubles and caps at 30 seconds");
    expect(delivery.registration_due(start) && delivery.trigger_due("cpu", identity) &&
               delivery.trigger_due("load", identity),
           "Failure on the second send requires replay of the entire batch");
  }
  delivery.delivered("cpu", identity);
  delivery.completed();
  expect(delivery.disconnected() == 1s, "A delivered event resets the retry delay");

  const auto registration = statwell::watch::registration_arguments("test");
  const auto bytes = statwell::watch::encode_arguments(registration);
  constexpr std::string_view wire{"--add\0event\0test\0\0", 18};
  expect(bytes && std::string_view(bytes->data(), bytes->size()) == wire,
         "Wire uses NUL separators and a final empty argument");
  const std::vector<std::string> unsafe{std::string("hidden\0argument", 15)};
  const std::vector<std::string> oversized{std::string(statwell::watch::max_watch_payload, 'x')};
  const std::vector<std::string> limit{std::string(statwell::watch::max_watch_payload - 2, 'x')};
  expect(statwell::watch::encode_arguments(limit).has_value(), "The exact wire limit is valid");
  expect(!statwell::watch::encode_arguments(unsafe) &&
             !statwell::watch::encode_arguments(oversized),
         "Embedded terminators and oversized messages are invalid");
#ifndef __APPLE__
  statwell::watch::SketchyBarSender sender("test");
  expect(!sender.send(registration), "The portable build does not claim Mach delivery");
#endif
}
} // namespace

int main() try {
  test_projection();
  test_freshness_identity();
  test_delivery_and_payload();
} catch (const std::exception&) {
  std::cerr << "Unexpected watch state test failure\n";
  return EXIT_FAILURE;
}
