//===------------------------------------------------------------------------------------------===//
/**
 * @file src/watch/sketchybar_mach.hpp
 * @brief Declares bounded event encoding and the SketchyBar Mach sender.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace statwell::watch {
inline constexpr std::size_t max_watch_payload = std::size_t{128} * 1'024;

/// Encode NUL-separated arguments with a final empty argument. Reject empty inputs,
/// embedded terminators and payloads exceeding max_watch_payload bytes.
[[nodiscard]] std::optional<std::vector<char>>
encode_arguments(std::span<const std::string> arguments);

class SketchyBarSender {
public:
  /// Copy the bar name and acquire a send right lazily. Invalid names disable delivery.
  explicit SketchyBarSender(std::string_view bar_name);
  SketchyBarSender(const SketchyBarSender&) = delete;
  SketchyBarSender& operator=(const SketchyBarSender&) = delete;
  /// Release any cached Mach send right.
  ~SketchyBarSender();

  /// Borrow arguments for one send with a 100 ms Mach timeout. True means the kernel
  /// accepted the message, which is still lost if the receiver exits before reading it.
  /// A failed Mach send drops the cached right.
  [[nodiscard]] bool send(std::span<const std::string> arguments);

private:
  void reset() noexcept;

  std::string service_name_;
  std::uint32_t port_{};
};
} // namespace statwell::watch
