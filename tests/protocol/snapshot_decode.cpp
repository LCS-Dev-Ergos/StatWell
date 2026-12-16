//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/protocol/snapshot_decode.cpp
 * @brief Verifies typed snapshot decoding, schema validation and document limits.
 */
//===------------------------------------------------------------------------------------------===//

#include "protocol/snapshot_decode.hpp"
#include "protocol/snapshot.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>

namespace {
constexpr std::string_view fixture = R"({
  "schema_version": 1,
  "instance_id": "test-instance",
  "sequence": 3,
  "captured_at_unix_ms": 1000,
  "extension": {"brackets": "{[\"text\"]}", "future": [2, true]},
  "metrics": {
    "cpu": {"sequence": 2, "sampled_at_unix_ms": 950, "value_at_unix_ms": 950,
            "max_age_ms": 6000, "sample_duration_us": 12, "status": "ok",
            "refreshing": false,
            "value": {"user_percent": 20, "system_percent": 3.5, "total_percent": 23.5}},
    "memory": {"sequence": 1, "sampled_at_unix_ms": 950, "value_at_unix_ms": 950,
               "max_age_ms": 15000, "status": "ok",
               "value": {"total_bytes": 18446744073709551615, "used_bytes": 5,
                         "available_bytes": 18446744073709551610, "pressure": "normal",
                         "extension": {"future": "field"}}},
    "load": {"sequence": 1, "sampled_at_unix_ms": 950, "value_at_unix_ms": 950,
             "max_age_ms": 15000, "status": "ok",
             "value": {"one_minute": 0.1, "five_minutes": 0.2, "fifteen_minutes": 0.3}},
    "disk": {"sequence": 2, "sampled_at_unix_ms": 980, "value_at_unix_ms": 1010,
             "max_age_ms": 180000, "status": "error", "error": "system_failure",
             "value": {"total_bytes": 100, "available_bytes": 9}},
    "battery": {"sequence": 1, "sampled_at_unix_ms": 950, "value_at_unix_ms": 950,
                "max_age_ms": 90000, "status": "ok",
                "value": {"percent": 100, "charging": false, "external_power": true}},
    "network": {"sequence": 1, "sampled_at_unix_ms": 950, "value_at_unix_ms": 0,
                "max_age_ms": 6000, "status": "error", "error": "invalid_input", "native_code": -3},
    "homebrew": {"sequence": 1, "sampled_at_unix_ms": 950, "value_at_unix_ms": 950,
                 "max_age_ms": 2700000, "refreshing": true, "status": "ok",
                 "value": {"total": 3, "formulae": 2, "casks": 1}},
    "pacman": {"sequence": 0, "sampled_at_unix_ms": 0, "value_at_unix_ms": 0,
               "sample_duration_us": 1, "max_age_ms": 10800000, "status": "unavailable"},
    "future_probe": {"unknown_layout": ["future protocol field"]}
  }
})";

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

struct Replacement {
  std::string_view before;
  std::string_view after;
};

std::string amended(Replacement edit) {
  std::string copy(fixture);
  const auto at = copy.find(edit.before);
  expect(at != std::string::npos, "Malformed test replacement");
  copy.replace(at, edit.before.size(), edit.after);
  return copy;
}

void expect_invalid(std::string_view document) {
  const auto decoded = statwell::decode_snapshot(document);
  expect(!decoded && decoded.error().code == statwell::ErrorCode::invalid_input &&
             decoded.error().native_code == 0,
         "Invalid snapshots expose only the stable error code");
}

void test_typed_fields() {
  const auto decoded = statwell::decode_snapshot(fixture);
  expect(decoded.has_value(), "Schema v1 supports optional original metadata and unknown fields");
  const auto& snapshot = *decoded;
  expect(snapshot.instance_id == "test-instance" && snapshot.sequence == 3 &&
             snapshot.captured_at_unix_ms == 1'000,
         "Top-level fields decoded");
  expect(snapshot.metrics.size() == 8 && !snapshot.metrics.contains("future_probe"),
         "The typed view includes the system and package metrics");
  const auto& cpu = snapshot.metrics.at("cpu");
  expect(cpu.attempt.sequence == 2 && cpu.attempt.duration_us == 12 && !cpu.error && cpu.value,
         "A successful attempt has a value and duration");
  const auto& memory = snapshot.metrics.at("memory");
  expect(memory.value.has_value() && memory.attempt.duration_us == 0 && !memory.refreshing,
         "Older durations and refreshing markers default to zero and false");
  const auto* system_value =
      memory.value ? std::get_if<statwell::MetricValue>(&*memory.value) : nullptr;
  const auto* bytes =
      system_value == nullptr ? nullptr : std::get_if<statwell::MemorySample>(system_value);
  expect(bytes != nullptr && bytes->total_bytes == std::numeric_limits<std::uint64_t>::max() &&
             bytes->available_bytes == std::numeric_limits<std::uint64_t>::max() - 5,
         "Byte counts retain uint64 precision");

  const auto& disk = snapshot.metrics.at("disk");
  expect(disk.error && disk.error->code == statwell::ErrorCode::system_failure &&
             disk.error->native_code == 0 && disk.value && disk.value_at_unix_ms == 1'010,
         "Errors retain the previous value, including across wall-clock rollback");
  const auto& network = snapshot.metrics.at("network");
  expect(network.error && network.error->native_code == -3 && !network.value,
         "Native error codes remain signed");

  const auto& brew = snapshot.metrics.at("homebrew");
  expect(brew.value.has_value() && brew.refreshing, "Homebrew has an accessible typed value");
  const auto* counts = brew.value ? std::get_if<statwell::PackageCounts>(&*brew.value) : nullptr;
  expect(counts != nullptr && counts->total == 3 && counts->breakdown &&
             counts->breakdown->formulae == 2 && counts->breakdown->casks == 1,
         "Homebrew totals and breakdown survive decoding");
  const auto& pacman = snapshot.metrics.at("pacman");
  expect(pacman.attempt.sequence == 0 && !pacman.error && !pacman.value,
         "A provider can be available in the schema before its first completed attempt");
}

void test_optional_package_breakdown() {
  const auto decoded = statwell::decode_snapshot(
      amended({R"("total": 3, "formulae": 2, "casks": 1)", R"("total": 3)"}));
  expect(decoded.has_value(), "An older Homebrew total without a breakdown is accepted");

  const auto completed = statwell::decode_snapshot(amended({
      R"("sequence": 0, "sampled_at_unix_ms": 0, "value_at_unix_ms": 0,
               "sample_duration_us": 1, "max_age_ms": 10800000, "status": "unavailable")",
      R"("sequence": 1, "sampled_at_unix_ms": 950, "value_at_unix_ms": 950,
         "max_age_ms": 10800000, "status": "ok", "value": {"total": 0})",
  }));
  expect(completed.has_value(), "A completed pacman zero is accepted as a real value");
  const auto& pacman = completed->metrics.at("pacman");
  expect(pacman.value.has_value(), "A completed package count has a value");
  const auto* counts =
      pacman.value ? std::get_if<statwell::PackageCounts>(&*pacman.value) : nullptr;
  expect(counts != nullptr && counts->total == 0 && !counts->breakdown, "Pacman preserves a zero");
}

void test_memory_round_trip() {
  statwell::SampleOptions options;
  options.selected.fill(false);
  options.selected[statwell::metric_index(statwell::Metric::memory)] = true;
  const auto batch = statwell::sample(options);
  const auto& reading = batch.readings.at(0);
  expect(reading.value.has_value(), "The native memory probe supplies a sample");
  const auto& source = std::get<statwell::MemorySample>(*reading.value);

  const auto decoded =
      statwell::decode_snapshot(statwell::render_snapshot(statwell::make_oneshot_snapshot(batch)));
  expect(decoded.has_value(), "The decoder accepts a snapshot from the native encoder");
  const auto& record = decoded->metrics.at("memory");
  const auto* system = record.value ? std::get_if<statwell::MetricValue>(&*record.value) : nullptr;
  const auto* memory = system ? std::get_if<statwell::MemorySample>(system) : nullptr;
  expect(memory && memory->total_bytes == source.total_bytes &&
             memory->used_bytes == source.used_bytes &&
             memory->available_bytes == source.available_bytes &&
             memory->pressure == source.pressure,
         "Native memory accounting survives an encoder-to-decoder round trip");
}

void test_invalid_schema() {
  constexpr Replacement edits[] = {
      {R"("schema_version": 1)", R"("schema_version": 2)"},
      {R"("schema_version": 1)", R"("schema_version": 1.0)"},
      {R"("schema_version": 1)", R"("schema_version": 2, "schema_\u0076ersion": 1)"},
      {R"("instance_id": "test-instance")", R"("instance_id": "")"},
      {R"("instance_id": "test-instance")", R"("instance_id": "embedded\u0000null")"},
      {R"("sequence": 3)", R"("sequence": 0)"},
      {R"("captured_at_unix_ms": 1000)", R"("captured_at_unix_ms": 9223372036854775808)"},
      {R"("cpu":)", R"("unrecognized_cpu":)"},
      {R"("user_percent": 20)", R"("user_percent": 20, "user_percent": 20)"},
      {R"("user_percent": 20)", R"("user_percent": 101)"},
      {R"("system_percent": 3.5)", R"("system_percent": "3.5")"},
      {R"("total_percent": 23.5)", R"("total_percent": -0.5)"},
      {R"("sample_duration_us": 12)", R"("sample_duration_us": -1)"},
      {R"("refreshing": false)", R"("refreshing": "false")"},
      {R"("used_bytes": 5)", R"("used_bytes": 6)"},
      {R"("used_bytes": 5)", R"("used_bytes": 18446744073709551616)"},
      {R"("pressure": "normal")", R"("pressure": "unexpected")"},
      {R"("one_minute": 0.1)", R"("one_minute": -1)"},
      {R"("value_at_unix_ms": 1010)", R"("value_at_unix_ms": 0)"},
      {R"("total_bytes": 100, "available_bytes": 9)",
       R"("total_bytes": 100, "available_bytes": 101)"},
      {R"("percent": 100)", R"("percent": 100.0)"},
      {R"("percent": 100)", R"("percent": 101)"},
      {R"("charging": false)", R"("charging": 0)"},
      {R"("status": "error", "error": "invalid_input")", R"("status": "error", "error": "other")"},
      {R"("status": "error", "error": "invalid_input")", R"("status": "error")"},
      {R"("status": "error", "error": "invalid_input")",
       R"("status": "ok", "error": "invalid_input")"},
      {R"("native_code": -3)", R"("native_code": 2147483648)"},
      {R"("value_at_unix_ms": 0,
                "max_age_ms": 6000)",
       R"("value_at_unix_ms": 950, "max_age_ms": 6000)"},
      {R"("max_age_ms": 180000)", R"("max_age_ms": 0)"},
      {R"("formulae": 2, "casks": 1)", R"("formulae": 1)"},
      {R"("formulae": 2, "casks": 1)", R"("formulae": 4, "casks": 1)"},
      {R"("status": "unavailable")", R"("status": "ok")"},
  };
  for (const auto& edit : edits) {
    expect_invalid(amended(edit));
  }
}

void test_document_limits() {
  expect_invalid("[]");
  expect_invalid("{");
  expect_invalid(std::string(fixture) + "{}");
  expect_invalid(std::string(fixture) + '\0' + "trailing");
  expect_invalid(amended({R"("future": [2, true])", R"("future": [2, true,])"}));
  expect_invalid(amended({R"("future": [2, true])", R"("future": [2, /* comment */ true])"}));

  std::string sized(fixture);
  sized.resize(statwell::snapshot_max_bytes, ' ');
  expect(statwell::decode_snapshot(sized).has_value(), "The file size limit is inclusive");
  sized.push_back(' ');
  expect_invalid(sized);
  const auto deep = R"("future": )" + std::string(40, '[') + "0" + std::string(40, ']');
  expect_invalid(amended({R"("future": [2, true])", deep}));
}
} // namespace

int main() try {
  test_typed_fields();
  test_optional_package_breakdown();
  test_memory_round_trip();
  test_invalid_schema();
  test_document_limits();
} catch (const std::exception&) {
  std::cerr << "Unexpected decoder test failure\n";
  return EXIT_FAILURE;
}
