//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/battery.cpp
 * @brief Verifies battery conversion, native status and Linux power-supply parsing.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/battery.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <string_view>

#if defined(__linux__)
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#endif

namespace {
using statwell::BatterySample;
using statwell::ErrorCode;
using statwell::Result;

bool check(bool condition, std::string_view description) {
  if (!condition) {
    std::cerr << description << '\n';
  }
  return condition;
}

bool reports(const Result<BatterySample> &sample, ErrorCode error, int native_code = 0) {
  return !sample && sample.error().code == error && sample.error().native_code == native_code;
}

bool check_capacity() {
  using statwell::detail::derive_battery;

  constexpr auto maximum = std::numeric_limits<std::int32_t>::max();
  const auto half_percent = derive_battery(1, 200, true, true);
  const auto full = derive_battery(maximum, maximum, false, true);
  const auto empty = derive_battery(0, 100, false, false);
  return check(half_percent && half_percent->percent == 1 && half_percent->charging &&
                   half_percent->external_power,
               "half-percent charge must round up and preserve both power states") &&
         check(full && full->percent == 100 && !full->charging && full->external_power,
               "full charge must fit for large native capacities") &&
         check(empty && empty->percent == 0 && !empty->charging && !empty->external_power,
               "zero charge must remain a valid reading") &&
         check(reports(derive_battery(0, 0, false, false), ErrorCode::invalid_input),
               "zero maximum capacity must fail") &&
         check(reports(derive_battery(-1, 100, false, false), ErrorCode::invalid_input),
               "negative current capacity must fail") &&
         check(reports(derive_battery(101, 100, false, false), ErrorCode::invalid_input),
               "current capacity cannot exceed maximum capacity");
}

bool check_native() {
  const auto sample = statwell::sample_battery();
  return check(sample ? sample->percent <= 100 : sample.error().code == ErrorCode::unsupported,
               "native battery must report a bounded percentage or unsupported");
}

#if defined(__linux__)
class TemporarySupplies {
public:
  TemporarySupplies()
      : path_((std::filesystem::temp_directory_path() / "statwell-battery-XXXXXX").string()) {
    if (::mkdtemp(path_.data()) == nullptr) {
      throw std::system_error(errno, std::generic_category(), "create battery test directory");
    }
  }

  ~TemporarySupplies() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }

  TemporarySupplies(const TemporarySupplies &) = delete;
  TemporarySupplies &operator=(const TemporarySupplies &) = delete;

  void write(std::string_view supply, std::string_view attribute, std::string_view value) const {
    const auto directory = std::filesystem::path(path_) / supply;
    std::filesystem::create_directories(directory);
    std::ofstream file(directory / attribute);
    file << value;
    file.close();
    if (!file) {
      throw std::runtime_error("write battery fixture");
    }
  }

  [[nodiscard]] Result<BatterySample> sample() const {
    return statwell::detail::sample_linux_battery(path_.c_str());
  }

  [[nodiscard]] const std::string &path() const { return path_; }

private:
  std::string path_;
};

bool check_sysfs() {
  const TemporarySupplies supplies;
  const auto missing_directory = std::filesystem::path(supplies.path()) / "missing";
  if (!check(reports(statwell::detail::sample_linux_battery(missing_directory.c_str()),
                     ErrorCode::unsupported, ENOENT),
             "a missing power supply class directory must report unsupported")) {
    return false;
  }

  supplies.write("a-device", "type", "Battery\n");
  supplies.write("a-device", "scope", "Device\n");
  supplies.write("b-absent", "type", "Battery\n");
  supplies.write("b-absent", "present", "0\n");
  if (!check(reports(supplies.sample(), ErrorCode::unsupported),
             "device-scoped and absent batteries must not stand in for an internal battery")) {
    return false;
  }

  supplies.write("d-later", "type", "Battery\n");
  supplies.write("d-later", "capacity", "10\n");
  supplies.write("d-later", "status", "Charging\n");
  supplies.write("c-main", "type", "Battery\n");
  supplies.write("c-main", "capacity", " 87 \n");
  supplies.write("c-main", "status", "Discharging\n");
  supplies.write("device-charger", "type", "USB\n");
  supplies.write("device-charger", "scope", "Device\n");
  supplies.write("device-charger", "online", "1\n");
  supplies.write("mains", "type", "Mains\n");
  supplies.write("mains", "online", "0\n");

  const auto discharging = supplies.sample();
  if (!check(discharging && discharging->percent == 87 && !discharging->charging &&
                 !discharging->external_power,
             "select the earliest eligible battery and ignore device-scoped power")) {
    return false;
  }

  supplies.write("mains", "online", "1\n");
  supplies.write("c-main", "status", "Charging\n");
  const auto charging = supplies.sample();
  if (!check(charging && charging->percent == 87 && charging->charging && charging->external_power,
             "report charging and online system power separately")) {
    return false;
  }

  supplies.write("c-main", "capacity", "101\n");
  if (!check(reports(supplies.sample(), ErrorCode::invalid_input),
             "reject capacity above 100 percent")) {
    return false;
  }

  supplies.write("c-main", "capacity", "87" + std::string(256, ' '));
  if (!check(reports(supplies.sample(), ErrorCode::invalid_input),
             "reject oversized records instead of parsing a truncated value")) {
    return false;
  }

  supplies.write("c-main", "capacity", "87\n");
  supplies.write("c-main", "status", "invalid\n");
  if (!check(reports(supplies.sample(), ErrorCode::invalid_input),
             "reject an unrecognized battery status")) {
    return false;
  }

  std::filesystem::remove(std::filesystem::path(supplies.path()) / "c-main" / "status");
  return check(reports(supplies.sample(), ErrorCode::system_failure, ENOENT),
               "preserve errno when an eligible battery is missing a required attribute");
}
#endif
} // namespace

int main() try {
  if (!check_capacity() || !check_native()) {
    return EXIT_FAILURE;
  }
#if defined(__linux__)
  if (!check_sysfs()) {
    return EXIT_FAILURE;
  }
#endif
  return EXIT_SUCCESS;
} catch (const std::exception &error) {
  std::cerr << "battery contract test failed: " << error.what() << '\n';
  return EXIT_FAILURE;
}
