//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/watch/watch_mach_receiver.cpp
 * @brief Provides an isolated Mach receiver for the SketchyBar watch contract.
 */
//===------------------------------------------------------------------------------------------===//

#if defined(__APPLE__)
#include "watch/sketchybar_mach.hpp"

#include <bootstrap.h>
#include <mach/mach.h>

#include <array>
#include <csignal>
#include <cstddef>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
volatile std::sig_atomic_t stopped = 0;

void stop(int) { stopped = 1; }

// The synthetic service has no launchd job. The product sender only looks services up.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
kern_return_t register_service(std::string& name, mach_port_t port) {
  return ::bootstrap_register(::bootstrap_port, name.data(), port);
}
#pragma GCC diagnostic pop

class Receiver {
public:
  explicit Receiver(std::string_view suffix) : name_("git.felix." + std::string(suffix)) {}
  Receiver(const Receiver&) = delete;
  Receiver& operator=(const Receiver&) = delete;

  ~Receiver() {
    if (registered_) {
      register_service(name_, MACH_PORT_NULL);
    }
    if (port_ != MACH_PORT_NULL) {
      if (send_right_) {
        ::mach_port_deallocate(::mach_task_self(), port_);
      }
      ::mach_port_mod_refs(::mach_task_self(), port_, MACH_PORT_RIGHT_RECEIVE, -1);
    }
  }

  bool start() {
    auto status = ::mach_port_allocate(::mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port_);
    if (status == KERN_SUCCESS) {
      status = ::mach_port_insert_right(::mach_task_self(), port_, port_, MACH_MSG_TYPE_MAKE_SEND);
      send_right_ = status == KERN_SUCCESS;
    }
    if (status == KERN_SUCCESS) {
      status = register_service(name_, port_);
    }
    registered_ = status == KERN_SUCCESS;
    return registered_;
  }

  bool set_queue_limit(mach_port_msgcount_t limit) const {
    mach_port_limits_t limits{limit};
    return ::mach_port_set_attributes(::mach_task_self(), port_, MACH_PORT_LIMITS_INFO,
                                      reinterpret_cast<mach_port_info_t>(&limits),
                                      MACH_PORT_LIMITS_INFO_COUNT) == KERN_SUCCESS;
  }

  bool check_timeout(std::string_view suffix) const {
    if (!set_queue_limit(1)) {
      return false;
    }
    const auto references = [this] {
      mach_port_urefs_t count{};
      if (::mach_port_get_refs(::mach_task_self(), port_, MACH_PORT_RIGHT_SEND, &count) !=
          KERN_SUCCESS) {
        throw std::runtime_error("Cannot count synthetic send rights");
      }
      return count;
    };
    const auto baseline = references();
    statwell::watch::SketchyBarSender sender(suffix);
    const std::array<std::string, 3> registration{"--add", "event", "test_event"};
    if (!sender.send(registration) || sender.send(registration)) {
      return false;
    }
    // A timed-out send must release both the returned right and the cached lookup.
    return references() == baseline && receive() && sender.send(registration) && receive();
  }

  bool receive() const {
    struct Message {
      mach_msg_header_t header;
      mach_msg_body_t body;
      mach_msg_ool_descriptor_t descriptor;
      std::array<char, 1'024> trailer;
    } message{};
    const auto status = ::mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0,
                                   sizeof(message), port_, 100, MACH_PORT_NULL);
    if (status == MACH_RCV_TIMED_OUT || status == MACH_RCV_INTERRUPTED) {
      return true;
    }
    if (status != MACH_MSG_SUCCESS) {
      return false;
    }

    struct Cleanup {
      mach_msg_header_t& header;
      ~Cleanup() { ::mach_msg_destroy(&header); }
    } cleanup{message.header};

    if ((message.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) == 0 ||
        message.header.msgh_size < offsetof(Message, trailer) ||
        message.body.msgh_descriptor_count != 1 ||
        message.descriptor.type != MACH_MSG_OOL_DESCRIPTOR ||
        message.descriptor.address == nullptr || message.descriptor.size < 2 ||
        message.descriptor.size > 128 * 1'024) {
      return false;
    }
    const std::string_view payload(static_cast<const char*>(message.descriptor.address),
                                   message.descriptor.size);
    if (payload.back() != '\0' || payload[payload.size() - 2] != '\0') {
      return false;
    }
    for (const char byte : payload) {
      std::cout << (byte == '\0' ? '|' : byte);
    }
    std::cout << '\n' << std::flush;
    return true;
  }

private:
  std::string name_;
  mach_port_t port_{MACH_PORT_NULL};
  bool send_right_{};
  bool registered_{};
};
} // namespace

int main(int argc, char** argv) try {
  const std::string_view mode = argc == 3 ? argv[2] : "";
  if (argc != 2 && mode != "--test-timeout" && mode != "--pause") {
    return 2;
  }
  const std::string_view name(argv[1]);
  if (!name.starts_with("statwell_test_") || name.size() > 64 ||
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string_view::npos) {
    return 2;
  }
  Receiver fixture(name);
  if (!fixture.start()) {
    std::cerr << "Synthetic Mach service registration failed\n";
    return 1;
  }
  if (mode == "--test-timeout") {
    return fixture.check_timeout(name) ? 0 : 1;
  }
  // Hold three registrations and one trigger until the next send times out.
  if (mode == "--pause" && !fixture.set_queue_limit(4)) {
    return 1;
  }
  std::signal(SIGINT, stop);
  std::signal(SIGTERM, stop);
  std::cout << "READY\n" << std::flush;
  if (mode == "--pause" && std::cin.get() != 'g') {
    return 1;
  }
  while (stopped == 0) {
    if (!fixture.receive()) {
      std::cerr << "Synthetic Mach receiver failed\n";
      return 1;
    }
  }
  return 0;
} catch (const std::exception&) {
  return 1;
}
#endif
