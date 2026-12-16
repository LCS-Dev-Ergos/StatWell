//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/protocol/oneshot_snapshot.cpp
 * @brief Verifies the one-shot schema and value retention after a failed attempt.
 */
//===------------------------------------------------------------------------------------------===//

#include "protocol/snapshot.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string_view>

namespace {
void expect(bool condition, std::string_view description) {
  if (!condition) {
    std::cerr << description << '\n';
    std::exit(EXIT_FAILURE);
  }
}

statwell::SampleBatch fixture_batch() {
  using statwell::ErrorCode;
  using statwell::Metric;
  return {
      200,
      {
          {Metric::cpu, statwell::MetricValue{statwell::CpuSample{10.5, 5, 15.5}}, {2, 195, 21}},
          {Metric::disk,
           std::unexpected(statwell::ProbeError{ErrorCode::system_failure, 5}),
           {1, 197, 8}},
          {Metric::battery,
           std::unexpected(statwell::ProbeError{ErrorCode::unsupported}),
           {1, 199, 3}},
      }};
}

void check_schema() {
  const auto batch = fixture_batch();
  auto snapshot = statwell::make_oneshot_snapshot(batch);
  const auto another = statwell::make_oneshot_snapshot(batch);
  expect(!snapshot.instance_id.empty() && snapshot.instance_id != another.instance_id,
         "Each one-shot publication gets a fresh instance ID");
  snapshot.instance_id = "fixture-instance";
  constexpr std::string_view expected =
      R"({"schema_version":1,"instance_id":"fixture-instance","sequence":1,"captured_at_unix_ms":200,"metrics":{)"
      R"("cpu":{"sequence":2,"sampled_at_unix_ms":195,"value_at_unix_ms":195,"max_age_ms":6000,"sample_duration_us":21,"status":"ok","refreshing":false,"value":{"user_percent":10.500000,"system_percent":5.000000,"total_percent":15.500000}},)"
      R"("memory":{"sequence":0,"sampled_at_unix_ms":0,"value_at_unix_ms":0,"max_age_ms":15000,"sample_duration_us":0,"status":"unavailable","refreshing":false},)"
      R"("load":{"sequence":0,"sampled_at_unix_ms":0,"value_at_unix_ms":0,"max_age_ms":15000,"sample_duration_us":0,"status":"unavailable","refreshing":false},)"
      R"("disk":{"sequence":1,"sampled_at_unix_ms":197,"value_at_unix_ms":0,"max_age_ms":180000,"sample_duration_us":8,"status":"error","refreshing":false,"error":"system_failure","native_code":5},)"
      R"("battery":{"sequence":1,"sampled_at_unix_ms":199,"value_at_unix_ms":0,"max_age_ms":90000,"sample_duration_us":3,"status":"error","refreshing":false,"error":"unsupported","native_code":0},)"
      R"("network":{"sequence":0,"sampled_at_unix_ms":0,"value_at_unix_ms":0,"max_age_ms":6000,"sample_duration_us":0,"status":"unavailable","refreshing":false}}})"
      "\n";
  expect(statwell::render_snapshot(snapshot) == expected,
         "Snapshot v1 preserves all six records, nested values, errors, and timing");
}

void check_retained_value() {
  auto snapshot = statwell::make_oneshot_snapshot(fixture_batch());
  auto& cpu = snapshot.metrics[statwell::metric_index(statwell::Metric::cpu)];
  cpu.record_attempt({3, 205, 9},
                     std::unexpected(statwell::ProbeError{statwell::ErrorCode::unavailable}));
  snapshot.sequence = 2;
  snapshot.captured_at_unix_ms = 207;

  const auto rendered = statwell::render_snapshot(snapshot);
  constexpr std::string_view cpu_entry =
      R"("cpu":{"sequence":3,"sampled_at_unix_ms":205,"value_at_unix_ms":195,"max_age_ms":6000,"sample_duration_us":9,"status":"error","refreshing":false,"error":"unavailable","native_code":0,"value":{"user_percent":10.500000,"system_percent":5.000000,"total_percent":15.500000}})";
  expect(rendered.contains(cpu_entry), "Later errors can retain the previous successful value");
  cpu.record_attempt({4, 215, 8}, statwell::MetricValue{statwell::CpuSample{1, 2, 3}});
  expect(!cpu.error && cpu.value_at_unix_ms == 215, "A fresh reading clears the previous error");
}
} // namespace

int main() try {
  check_schema();
  check_retained_value();
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
