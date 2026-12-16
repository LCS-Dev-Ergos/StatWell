//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/core/cpu.cpp
 * @brief Verifies CPU percentage calculations, baseline handling and procfs parsing.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/cpu.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
using statwell::CpuTicks;
using statwell::ErrorCode;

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

bool nearly_equal(double actual, double expected) { return std::abs(actual - expected) < 1e-10; }

void check_percentages() {
  const auto sample = statwell::derive_cpu({100, 100, 800, 5}, {130, 120, 850, 15});
  expect(sample && nearly_equal(sample->user_percent, 400.0 / 11.0) &&
             nearly_equal(sample->system_percent, 200.0 / 11.0) &&
             nearly_equal(sample->total_percent, 600.0 / 11.0),
         "CPU usage includes nice ticks in user time");

  constexpr auto max_ticks = std::numeric_limits<std::uint64_t>::max();
  const auto large_delta = statwell::derive_cpu({}, {max_ticks, max_ticks, max_ticks, max_ticks});
  expect(large_delta && nearly_equal(large_delta->user_percent, 50.0) &&
             nearly_equal(large_delta->system_percent, 25.0) &&
             nearly_equal(large_delta->total_percent, 75.0),
         "CPU deltas can add up to more than the maximum integer counter");
  const auto small_delta = statwell::derive_cpu({max_ticks - 1, max_ticks, max_ticks, max_ticks},
                                                {max_ticks, max_ticks, max_ticks, max_ticks});
  expect(small_delta && small_delta->total_percent == 100.0,
         "A single tick remains visible at the maximum counter");
  const auto idle_delta = statwell::derive_cpu({}, {0, 0, 1, 0});
  expect(idle_delta && idle_delta->user_percent == 0.0 && idle_delta->system_percent == 0.0 &&
             idle_delta->total_percent == 0.0,
         "An idle interval reports zero utilization");

  constexpr CpuTicks before{1, 1, 1, 1};
  for (const CpuTicks after :
       std::array<CpuTicks, 4>{{{0, 2, 2, 2}, {2, 0, 2, 2}, {2, 2, 0, 2}, {2, 2, 2, 0}}}) {
    expect(has_error(statwell::derive_cpu(before, after), ErrorCode::unavailable),
           "A rollback in any counter invalidates the interval");
  }
}

void check_probe_state() {
  statwell::CpuProbe probe;
  expect(has_error(probe.observe(std::unexpected(statwell::ProbeError{ErrorCode::invalid_input})),
                   ErrorCode::invalid_input),
         "A malformed initial read reports invalid input");
  constexpr CpuTicks first{100, 100, 100, 100};
  expect(has_error(probe.observe(first), ErrorCode::unavailable),
         "The first valid reading sets the baseline");
  expect(has_error(probe.observe(first), ErrorCode::unavailable),
         "Identical counters produce no interval");
  expect(
      has_error(probe.observe(std::unexpected(statwell::ProbeError{ErrorCode::system_failure, 5})),
                ErrorCode::system_failure, 5),
      "A later read error preserves the native code");
  const auto recovered = probe.observe(CpuTicks{120, 100, 120, 100});
  expect(recovered && recovered->total_percent == 50.0, "A read error keeps the baseline");
  expect(has_error(probe.observe(CpuTicks{1, 1, 1, 1}), ErrorCode::unavailable),
         "A counter rollback invalidates the interval");
  const auto after_rollback = probe.observe(CpuTicks{1, 2, 1, 1});
  expect(after_rollback && after_rollback->system_percent == 100.0,
         "A counter rollback starts a new baseline");
}

void check_proc_stat() {
  const auto complete =
      statwell::detail::parse_proc_stat("cpu  100 10 20 200 5 3 2 1 7 11\ncpu0 12 3 4 5\n");
  expect(complete && complete->user == 100 && complete->nice == 10 && complete->system == 25 &&
             complete->idle == 206,
         "The aggregate excludes guest ticks and groups auxiliary states");
  const auto minimum = statwell::detail::parse_proc_stat("cpu\t1 2\t3 4\r\n");
  expect(minimum && minimum->user == 1 && minimum->nice == 2 && minimum->system == 3 &&
             minimum->idle == 4,
         "The aggregate accepts the four base counters");

  constexpr std::array<std::string_view, 8> invalid{"",
                                                    "cpu0 1 2 3 4",
                                                    "cpu 1 2 3",
                                                    "cpu 1 -2 3 4",
                                                    "cpu 1 2 3 4x",
                                                    "cpu 18446744073709551616 0 0 0",
                                                    "cpu 1 2 3 4 0 18446744073709551615 0 0",
                                                    "cpu 1 2 3 18446744073709551615 0 0 0 1"};
  for (const auto text : invalid) {
    expect(has_error(statwell::detail::parse_proc_stat(text), ErrorCode::invalid_input),
           "Invalid Linux counters are rejected");
  }
}
} // namespace

int main() {
  check_percentages();
  check_probe_state();
  check_proc_stat();
}
