//===------------------------------------------------------------------------------------------===//
/**
 * @file src/daemon/foreground_signals.hpp
 * @brief Temporarily installs foreground signal handlers and preserves inherited ignores.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include <cerrno>
#include <csignal>
#include <system_error>

namespace statwell {
/// Temporarily handle terminal and shutdown signals without overriding inherited ignores.
/// Construct on the main thread before workers start and destroy after joining them.
class ForegroundSignals {
private:
  class ScopedSignal {
  public:
    ScopedSignal(int signal, void (*handler)(int)) : signal_(signal) {
      if (sigaction(signal_, nullptr, &previous_) != 0) {
        throw std::system_error(errno, std::generic_category());
      }
      if (previous_.sa_handler == SIG_IGN) {
        return;
      }
      struct sigaction action{};
      action.sa_handler = handler;
      sigemptyset(&action.sa_mask);
      if (sigaction(signal_, &action, nullptr) != 0) {
        throw std::system_error(errno, std::generic_category());
      }
    }
    ~ScopedSignal() { sigaction(signal_, &previous_, nullptr); }
    ScopedSignal(const ScopedSignal&) = delete;
    ScopedSignal& operator=(const ScopedSignal&) = delete;

  private:
    int signal_;
    struct sigaction previous_{};
  };

  ScopedSignal interrupt_;
  ScopedSignal terminate_;
  ScopedSignal quit_;
  ScopedSignal hangup_;

public:
  /// Install an async-signal-safe handler and restore prior dispositions on scope exit.
  explicit ForegroundSignals(void (*handler)(int))
      : interrupt_(SIGINT, handler), terminate_(SIGTERM, handler), quit_(SIGQUIT, handler),
        hangup_(SIGHUP, handler) {}
};
} // namespace statwell
