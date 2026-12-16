//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/core/memory.cpp
 * @brief Verifies macOS and Linux memory calculations and pressure classification.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/memory.hpp"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
using statwell::ErrorCode;
using statwell::MemorySample;
using statwell::Pressure;
using statwell::Result;
using statwell::detail::darwin_pressure;
using statwell::detail::derive_memory;
using statwell::detail::parse_meminfo;

constexpr std::string_view meminfo =
    "MemTotal:       16384000 kB\nMemFree:          128000 kB\nMemAvailable:    4096000 kB\n";

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

void expect_invalid(Result<MemorySample> result, std::string_view message) {
  expect(!result && result.error().code == ErrorCode::invalid_input &&
             result.error().native_code == 0,
         message);
}

MemorySample expect_sample(Result<MemorySample> result, std::string_view message) {
  expect(result.has_value(), message);
  return *result;
}

void test_darwin_memory() {
  const auto sample = expect_sample(derive_memory({1'000, 10, 30, 5, 10, 5}, Pressure::warning),
                                    "Valid Darwin pages");
  expect(sample.total_bytes == 1'000, "Darwin total matches physical capacity");
  expect(sample.used_bytes == 400 && sample.available_bytes == 600,
         "Darwin use combines anonymous, wired and compressed pages minus purgeable pages");
  expect(sample.pressure == Pressure::warning, "Darwin sample preserves pressure");

  constexpr auto max = std::numeric_limits<std::uint64_t>::max();
  expect_invalid(derive_memory({100, 10, 1, 2, 0, 0}, Pressure::unknown),
                 "Purgeable pages cannot exceed internal pages");
  expect_invalid(derive_memory({100, 0, 0, 0, 0, 0}, Pressure::unknown),
                 "Page size cannot be zero");
  expect_invalid(derive_memory({0, 10, 0, 0, 0, 0}, Pressure::unknown), "Capacity cannot be zero");
  expect_invalid(derive_memory({100, 10, 5, 0, 5, 1}, Pressure::unknown),
                 "Used bytes cannot exceed capacity");
  expect_invalid(derive_memory({max, 1, max, 0, 1, 0}, Pressure::unknown),
                 "Addition cannot overflow the page count");
  expect_invalid(derive_memory({max, 2, max / 2 + 1, 0, 0, 0}, Pressure::unknown),
                 "Conversion cannot overflow the byte count");
  const auto full =
      expect_sample(derive_memory({100, 10, 6, 1, 4, 1}, Pressure::normal), "Full Darwin memory");
  expect(full.used_bytes == 100 && full.available_bytes == 0, "Used bytes may equal capacity");
}

void test_darwin_pressure() {
  expect(darwin_pressure(1) == Pressure::normal, "Darwin level 1 is normal");
  expect(darwin_pressure(2) == Pressure::warning, "Darwin level 2 is warning");
  expect(darwin_pressure(4) == Pressure::critical, "Darwin level 4 is critical");
  expect(darwin_pressure(0) == Pressure::unknown && darwin_pressure(3) == Pressure::unknown,
         "Unrecognized Darwin levels are unknown");
}

void test_linux_memory() {
  const auto sample = expect_sample(parse_meminfo({meminfo}), "Valid meminfo");
  expect(sample.total_bytes == 16'777'216'000ULL, "MemTotal is converted from KiB to bytes");
  expect(sample.used_bytes == 12'582'912'000ULL && sample.available_bytes == 4'194'304'000ULL,
         "MemAvailable partitions capacity regardless of MemFree");
  const auto full =
      expect_sample(parse_meminfo({"MemAvailable:\t0 kB\r\nMemTotal: 1 kB"}), "Full Linux memory");
  expect(full.total_bytes == 1'024 && full.used_bytes == 1'024 && full.available_bytes == 0,
         "MemAvailable may be zero and listed before MemTotal");

  for (const std::string_view invalid :
       {"", "MemAvailable: 1 kB\n", "MemTotal: 10 kB\n", "MemTotal: 0 kB\nMemAvailable: 0 kB\n",
        "MemTotal: 10 kB\nMemAvailable: 11 kB\n",
        "MemTotal: 18446744073709551615 kB\nMemAvailable: 1 kB\n",
        "MemTotal: 18446744073709551616 kB\nMemAvailable: 1 kB\n",
        "MemTotal: 10 B\nMemAvailable: 1 kB\n", "MemTotal: 10 kB junk\nMemAvailable: 1 kB\n",
        "MemTotal: 10 kB\nMemAvailable: -1 kB\n",
        "MemTotal: 10 kB\nMemTotal: 10 kB\nMemAvailable: 1 kB\n",
        "MemTotal: 10 kB\nMemAvailable: 1 kB\nMemAvailable: 1 kB\n"}) {
    expect_invalid(parse_meminfo({invalid}),
                   invalid.empty() ? "Empty meminfo is invalid" : invalid);
  }
}

void test_psi() {
  struct PressureCase {
    std::string_view record;
    Pressure expected;
  };
  constexpr PressureCase cases[] = {
      {"full avg10=50.00\nsome avg60=2.00 avg10=0.99 total=123456\n", Pressure::normal},
      {"some avg10=1.00", Pressure::warning},
      {"some avg10=9.99 avg60=0.00", Pressure::warning},
      {"some avg10=10.00", Pressure::critical},
      {"some avg10=100.00", Pressure::critical},
      {"", Pressure::unknown},
      {"full avg10=1.00\n", Pressure::unknown},
      {"some avg60=1.00\n", Pressure::unknown},
      {"some avg10=bad", Pressure::unknown},
      {"some avg10=100.01", Pressure::unknown},
      {"some avg10=-1", Pressure::unknown},
      {"some avg10=1.", Pressure::unknown},
      {"some avg10=1.0x", Pressure::unknown},
  };
  for (const auto& test : cases) {
    const auto sample =
        expect_sample(parse_meminfo({meminfo, test.record}), "PSI cannot invalidate memory use");
    expect(sample.pressure == test.expected,
           test.record.empty() ? "Missing PSI reports unknown pressure" : test.record);
  }
}

void test_pressure_names() {
  expect(statwell::pressure_name(Pressure::normal) == "normal", "Normal pressure name");
  expect(statwell::pressure_name(Pressure::warning) == "warning", "Warning pressure name");
  expect(statwell::pressure_name(Pressure::critical) == "critical", "Critical pressure name");
  expect(statwell::pressure_name(Pressure::unknown) == "unknown", "Unknown pressure name");
}
} // namespace

int main() {
  test_darwin_memory();
  test_darwin_pressure();
  test_linux_memory();
  test_psi();
  test_pressure_names();
}
