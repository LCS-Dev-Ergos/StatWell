//===------------------------------------------------------------------------------------------===//
/**
 * @file src/watch/snapshot_wait.cpp
 * @brief Waits for snapshot replacement on macOS with a bounded polling fallback.
 */
//===------------------------------------------------------------------------------------------===//

#include "snapshot_wait.hpp"

#if defined(__APPLE__)
#include "protocol/runtime_directory.hpp"

#include <algorithm>
#include <sys/event.h>
#include <sys/stat.h>
#include <thread>

namespace statwell::watch {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

bool wait_for_change(int file, Clock::time_point deadline) {
  const detail::RuntimeFd queue(::kqueue());
  if (queue.get() < 0) {
    return false;
  }
  struct kevent change{};
  EV_SET(&change, file, EVFILT_VNODE, EV_ADD | EV_ONESHOT,
         NOTE_DELETE | NOTE_RENAME | NOTE_WRITE | NOTE_ATTRIB | NOTE_REVOKE, 0, nullptr);
  if (::kevent(queue.get(), &change, 1, nullptr, 0, nullptr) < 0) {
    return false;
  }

  // An atomic replacement before registration has already unlinked the observed inode.
  struct stat metadata{};
  if (::fstat(file, &metadata) != 0) {
    return false;
  }
  if (metadata.st_nlink != 1) {
    return true;
  }
  const auto remaining = deadline - Clock::now();
  if (remaining <= Clock::duration::zero()) {
    return false;
  }
  const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(remaining);
  const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(remaining - seconds);
  const timespec timeout{static_cast<time_t>(seconds.count()), static_cast<long>(nanos.count())};
  struct kevent event{};
  return ::kevent(queue.get(), nullptr, 0, &event, 1, &timeout) == 1 &&
         (event.flags & EV_ERROR) == 0;
}
} // namespace

void SnapshotWait::wait(int file, Clock::time_point deadline) {
  constexpr auto interval = 200ms;
  const auto start = Clock::now();
  if (deadline <= start) {
    return;
  }
  if (!wait_for_change(file, deadline)) {
    // Includes timeouts, interruptions and unavailable kernel notifications.
    std::this_thread::sleep_until(std::min(deadline, start + interval));
    return;
  }

  // After an idle interval, allow two adjacent publications (e.g. CPU and network).
  // Each additional notification consumes one 200 ms slot until the burst subsides.
  std::this_thread::sleep_until(std::min(deadline, next_));
  const auto now = Clock::now();
  next_ = std::max(now, std::min(next_, now) + interval);
}
} // namespace statwell::watch
#endif
