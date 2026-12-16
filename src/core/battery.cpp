//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/battery.cpp
 * @brief Reads internal battery state through macOS IOKit or Linux sysfs.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/battery.hpp"

#include <expected>
#include <memory>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>

#include <optional>
#elif defined(__linux__)
#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <string_view>
#include <unistd.h>
#endif

namespace statwell {
namespace {
constexpr ProbeError invalid{ErrorCode::invalid_input};
constexpr ProbeError unsupported{ErrorCode::unsupported};

#if defined(__APPLE__)
using CfObject = std::unique_ptr<const void, decltype(&CFRelease)>;

bool equal(CFTypeRef value, CFTypeRef expected) noexcept {
  return value != nullptr && CFEqual(value, expected);
}

std::optional<std::int32_t> capacity(CFDictionaryRef description, CFStringRef key) noexcept {
  const auto value = CFDictionaryGetValue(description, key);
  if (value == nullptr || CFGetTypeID(value) != CFNumberGetTypeID()) {
    return std::nullopt;
  }
  std::int32_t number = 0;
  if (!CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt32Type, &number)) {
    return std::nullopt;
  }
  return number;
}
#elif defined(__linux__)
class FileDescriptor {
public:
  explicit FileDescriptor(int descriptor) noexcept : descriptor_(descriptor) {}
  FileDescriptor(const FileDescriptor&) = delete;
  FileDescriptor& operator=(const FileDescriptor&) = delete;

  ~FileDescriptor() {
    if (descriptor_ >= 0) {
      close(descriptor_);
    }
  }

  [[nodiscard]] int get() const noexcept { return descriptor_; }

private:
  int descriptor_;
};

struct DirectoryCloser {
  void operator()(DIR* directory) const noexcept { closedir(directory); }
};

// Every power supply attribute used here is a short scalar. Read one extra byte
// to detect oversized records with a valid-looking prefix.
using AttributeBuffer = std::array<char, 129>;

Result<std::string_view> read_attribute(int supply, const char* name,
                                        AttributeBuffer& buffer) noexcept {
  const FileDescriptor file(openat(supply, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK));
  if (file.get() < 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }

  std::size_t used = 0;
  while (used < buffer.size()) {
    const auto count = read(file.get(), buffer.data() + used, buffer.size() - used);
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
    }
    if (count == 0) {
      constexpr std::string_view whitespace = " \t\r\n";
      const std::string_view text(buffer.data(), used);
      const auto begin = text.find_first_not_of(whitespace);
      if (begin == std::string_view::npos) {
        return std::string_view{};
      }
      return text.substr(begin, text.find_last_not_of(whitespace) - begin + 1);
    }
    used += static_cast<std::size_t>(count);
  }
  return std::unexpected(invalid);
}

bool disappeared(int code) noexcept { return code == ENOENT || code == ENODEV; }

Result<std::string_view> optional_attribute(int supply, const char* name,
                                            AttributeBuffer& buffer) noexcept {
  auto value = read_attribute(supply, name, buffer);
  if (!value && (disappeared(value.error().native_code) || value.error().native_code == ENODATA ||
                 value.error().native_code == EOPNOTSUPP)) {
    return std::string_view{};
  }
  return value;
}

Result<BatterySample> read_linux_battery(int supply, AttributeBuffer& buffer) noexcept {
  const auto capacity = read_attribute(supply, "capacity", buffer);
  if (!capacity) {
    return std::unexpected(capacity.error());
  }
  if (capacity->empty()) {
    return std::unexpected(invalid);
  }

  unsigned int percent = 0;
  const auto begin = capacity->data();
  const auto end = begin + capacity->size();
  const auto parsed = std::from_chars(begin, end, percent);
  if (parsed.ec != std::errc{} || parsed.ptr != end || percent > 100) {
    return std::unexpected(invalid);
  }

  const auto status = read_attribute(supply, "status", buffer);
  if (!status) {
    return std::unexpected(status.error());
  }
  if (*status != "Charging" && *status != "Discharging" && *status != "Full" &&
      *status != "Not charging" && *status != "Unknown") {
    return std::unexpected(invalid);
  }
  return BatterySample{static_cast<std::uint8_t>(percent), *status == "Charging", false};
}
#endif
} // namespace

Result<BatterySample> detail::derive_battery(std::int32_t current, std::int32_t maximum,
                                             bool charging, bool external_power) noexcept {
  if (maximum <= 0 || current < 0 || current > maximum) {
    return std::unexpected(invalid);
  }
  const auto percent = (100 * static_cast<std::int64_t>(current) + maximum / 2) / maximum;
  return BatterySample{static_cast<std::uint8_t>(percent), charging, external_power};
}

#if defined(__linux__)
Result<BatterySample> detail::sample_linux_battery(const char* power_supply_path) noexcept {
  const std::unique_ptr<DIR, DirectoryCloser> directory(opendir(power_supply_path));
  if (!directory) {
    const int native_code = errno;
    return std::unexpected(ProbeError{
        native_code == ENOENT ? ErrorCode::unsupported : ErrorCode::system_failure, native_code});
  }

  const int root = dirfd(directory.get());
  if (root < 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }
  Result<BatterySample> selected = std::unexpected(unsupported);
  std::array<char, NAME_MAX + 1> selected_name{};
  AttributeBuffer buffer{};
  bool external_power = false;
  while (true) {
    errno = 0;
    const auto* entry = readdir(directory.get());
    if (entry == nullptr) {
      if (errno != 0) {
        return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
      }
      break;
    }

    const std::string_view name(entry->d_name);
    if (name == "." || name == "..") {
      continue;
    }

    // Sysfs entries in the class directory are symlinks to the actual devices.
    const FileDescriptor supply(openat(root, entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (supply.get() < 0) {
      if (disappeared(errno) || errno == ENOTDIR) {
        continue;
      }
      return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
    }

    const auto type = optional_attribute(supply.get(), "type", buffer);
    if (!type) {
      return std::unexpected(type.error());
    }
    if (type->empty()) {
      continue;
    }
    const bool battery = *type == "Battery";

    const auto scope = optional_attribute(supply.get(), "scope", buffer);
    if (!scope) {
      return std::unexpected(scope.error());
    }
    if (*scope == "Device") {
      continue;
    }
    if (!battery) {
      const auto online = optional_attribute(supply.get(), "online", buffer);
      if (!online) {
        return std::unexpected(online.error());
      }
      external_power |= *online == "1";
      continue;
    }

    const auto present = optional_attribute(supply.get(), "present", buffer);
    if (!present) {
      return std::unexpected(present.error());
    }
    if (*present == "0" ||
        (selected_name.front() != '\0' && name >= std::string_view(selected_name.data()))) {
      continue;
    }
    if (name.size() >= selected_name.size()) {
      return std::unexpected(invalid);
    }
    std::copy(name.begin(), name.end(), selected_name.begin());
    selected_name[name.size()] = '\0';
    selected = read_linux_battery(supply.get(), buffer);
  }
  if (selected) {
    selected->external_power = external_power;
  }
  return selected;
}
#endif

Result<BatterySample> sample_battery() noexcept {
#if defined(__APPLE__)
  const CfObject info(IOPSCopyPowerSourcesInfo(), &CFRelease);
  if (!info) {
    return std::unexpected(ProbeError{ErrorCode::system_failure});
  }

  const auto list = IOPSCopyPowerSourcesList(info.get());
  const CfObject sources(list, &CFRelease);
  if (!sources) {
    return std::unexpected(ProbeError{ErrorCode::system_failure});
  }

  const CFIndex count = CFArrayGetCount(list);
  for (CFIndex index = 0; index < count; ++index) {
    const auto description =
        IOPSGetPowerSourceDescription(info.get(), CFArrayGetValueAtIndex(list, index));
    if (description == nullptr ||
        !equal(CFDictionaryGetValue(description, CFSTR(kIOPSTransportTypeKey)),
               CFSTR(kIOPSInternalType)) ||
        equal(CFDictionaryGetValue(description, CFSTR(kIOPSIsPresentKey)), kCFBooleanFalse)) {
      continue;
    }

    const auto current = capacity(description, CFSTR(kIOPSCurrentCapacityKey));
    const auto maximum = capacity(description, CFSTR(kIOPSMaxCapacityKey));
    if (!current || !maximum) {
      return std::unexpected(invalid);
    }

    const bool charging =
        equal(CFDictionaryGetValue(description, CFSTR(kIOPSIsChargingKey)), kCFBooleanTrue);
    const bool external = equal(CFDictionaryGetValue(description, CFSTR(kIOPSPowerSourceStateKey)),
                                CFSTR(kIOPSACPowerValue));
    return detail::derive_battery(*current, *maximum, charging, external);
  }
  return std::unexpected(unsupported);
#elif defined(__linux__)
  return detail::sample_linux_battery("/sys/class/power_supply");
#endif
}
} // namespace statwell
