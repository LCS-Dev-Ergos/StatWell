//===------------------------------------------------------------------------------------------===//
/**
 * @file src/watch/sketchybar_mach.cpp
 * @brief Encodes event arguments and sends them to SketchyBar over Mach on macOS.
 */
//===------------------------------------------------------------------------------------------===//

#include "sketchybar_mach.hpp"

#include "watch_state.hpp"

#if defined(__APPLE__)
#include <bootstrap.h>
#include <mach/mach.h>
#endif

namespace statwell::watch {
std::optional<std::vector<char>> encode_arguments(std::span<const std::string> arguments) {
  if (arguments.empty()) {
    return std::nullopt;
  }

  std::size_t size = 1;
  for (const auto& argument : arguments) {
    if (argument.empty() || argument.find('\0') != std::string::npos ||
        argument.size() >= max_watch_payload - size) {
      return std::nullopt;
    }
    size += argument.size() + 1;
  }

  std::vector<char> payload;
  payload.reserve(size);
  for (const auto& argument : arguments) {
    payload.insert(payload.end(), argument.begin(), argument.end());
    payload.push_back('\0');
  }
  payload.push_back('\0');
  return payload;
}

SketchyBarSender::SketchyBarSender(std::string_view bar_name)
    : service_name_(valid_name(bar_name) ? "git.felix." + std::string(bar_name) : std::string{}) {}

SketchyBarSender::~SketchyBarSender() { reset(); }

void SketchyBarSender::reset() noexcept {
#if defined(__APPLE__)
  if (port_ != MACH_PORT_NULL) {
    ::mach_port_deallocate(::mach_task_self(), port_);
  }
#endif
  port_ = 0;
}

bool SketchyBarSender::send(std::span<const std::string> arguments) {
#if defined(__APPLE__)
  auto payload = encode_arguments(arguments);
  if (!payload || service_name_.empty()) {
    return false;
  }

  if (port_ == MACH_PORT_NULL) {
    mach_port_t looked_up = MACH_PORT_NULL;
    if (::bootstrap_look_up(::bootstrap_port, service_name_.c_str(), &looked_up) != KERN_SUCCESS) {
      return false;
    }
    port_ = looked_up;
  }

  struct Message {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_ool_descriptor_t descriptor;
  } message{};

  message.header.msgh_remote_port = port_;
  message.header.msgh_bits =
      MACH_MSGH_BITS_SET(MACH_MSG_TYPE_COPY_SEND, 0, 0, MACH_MSGH_BITS_COMPLEX);
  message.header.msgh_size = sizeof(message);
  message.body.msgh_descriptor_count = 1;
  message.descriptor.address = payload->data();
  message.descriptor.size = static_cast<mach_msg_size_t>(payload->size());
  message.descriptor.copy = MACH_MSG_VIRTUAL_COPY;
  message.descriptor.deallocate = false;
  message.descriptor.type = MACH_MSG_OOL_DESCRIPTOR;

  const auto status = ::mach_msg(&message.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT,
                                 sizeof(message), 0, MACH_PORT_NULL, 100, MACH_PORT_NULL);
  if (status == MACH_MSG_SUCCESS) {
    return true;
  }
  // Recoverable send failures can return a copied right and an out-of-line mapping.
  if (status == MACH_SEND_TIMED_OUT || status == MACH_SEND_INTERRUPTED ||
      status == MACH_SEND_INVALID_DEST) {
    ::mach_msg_destroy(&message.header);
  }
  reset();
#else
  static_cast<void>(arguments);
#endif
  return false;
}
} // namespace statwell::watch
