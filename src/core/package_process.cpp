//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/package_process.cpp
 * @brief Runs provider commands with bounded output, cancellation and process cleanup.
 */
//===------------------------------------------------------------------------------------------===//

#include "package_process.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <new>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#if defined(__APPLE__)
#include <crt_externs.h>
#include <libproc.h>
#include <spawn.h>
#include <sys/proc.h>
#elif defined(__linux__)
#include <climits>
#include <cstring>
#include <pthread.h>
#include <sys/syscall.h>

extern char** environ;
#endif

namespace statwell::detail {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

class FileDescriptor {
public:
  FileDescriptor() = default;
  FileDescriptor(const FileDescriptor&) = delete;
  FileDescriptor& operator=(const FileDescriptor&) = delete;
  ~FileDescriptor() { reset(); }

  [[nodiscard]] int get() const noexcept { return value_; }

  void reset(int replacement = -1) noexcept {
    if (value_ >= 0) {
      close(value_);
    }
    value_ = replacement;
  }

private:
  int value_{-1};
};

struct OutputPipe {
  FileDescriptor reader;
  FileDescriptor writer;
};

int make_pipe(FileDescriptor& read_end, FileDescriptor& write_end) noexcept {
  int descriptors[2];
#if defined(__APPLE__)
  // Darwin sets close-on-exec separately. Concurrent launches here use CLOEXEC_DEFAULT.
  if (pipe(descriptors) < 0) {
#else
  if (pipe2(descriptors, O_CLOEXEC) < 0) {
#endif
    return errno;
  }
  read_end.reset(descriptors[0]);
  write_end.reset(descriptors[1]);

  // Redirections have to work even if the caller initially has a standard fd closed.
  for (auto* endpoint : {&read_end, &write_end}) {
    if (endpoint->get() < 3) {
      const int moved = fcntl(endpoint->get(), F_DUPFD_CLOEXEC, 3);
      if (moved < 0) {
        return errno;
      }
      endpoint->reset(moved);
    }
#if defined(__APPLE__)
    if (fcntl(endpoint->get(), F_SETFD, FD_CLOEXEC) < 0) {
      return errno;
    }
#endif
  }

  if (fcntl(read_end.get(), F_SETFL, O_NONBLOCK) < 0) {
    return errno;
  }
  return 0;
}

#if defined(__APPLE__)
bool group_has_live_members(pid_t group) noexcept {
  // Darwin can return EPERM when the only members are zombies.
  const auto group_id = static_cast<std::uint32_t>(group);
  std::array<pid_t, 64> members{};
  errno = 0;
  const auto bytes =
      proc_listpids(PROC_PGRP_ONLY, group_id, members.data(), static_cast<int>(sizeof(members)));
  if (bytes < 0 || (bytes == 0 && errno != 0) ||
      static_cast<std::size_t>(bytes) >= sizeof(members)) {
    return true;
  }
  const auto count = static_cast<std::size_t>(bytes) / sizeof(pid_t);
  for (std::size_t index = 0; index < count; ++index) {
    proc_bsdinfo info{};
    errno = 0;
    const auto read = proc_pidinfo(members[index], PROC_PIDTBSDINFO, 0, &info, sizeof(info));
    if (read == 0 && errno == ESRCH) {
      continue;
    }
    if (read != sizeof(info) || (info.pbi_pgid == group_id && info.pbi_status != SZOMB)) {
      return true;
    }
  }
  return false;
}
#endif

class ChildProcess {
public:
  ChildProcess() = default;
  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;
  ~ChildProcess() { finish(); }

  [[nodiscard]] pid_t pid() const noexcept { return pid_; }

  void track(pid_t pid, bool owns_group) noexcept {
    pid_ = pid;
    owns_group_ = owns_group;
  }

  void already_reaped() noexcept { pid_ = -1; }

  int finish() noexcept {
    if (pid_ <= 0) {
      return 0;
    }
    int error = 0;
    // Leave the leader unreaped until after the group signal. Its PID reserves the PGID.
    if (owns_group_ && kill(-pid_, SIGKILL) < 0 && errno != ESRCH) {
      error = errno;
#if defined(__APPLE__)
      if (error == EPERM && !group_has_live_members(pid_)) {
        error = 0;
      }
#endif
    }
    const bool signaled = kill(pid_, SIGKILL) == 0 || errno == ESRCH;
    if (!signaled && error == 0) {
      error = errno;
    }
    int status = 0;
    pid_t waited;
    do {
      waited = waitpid(pid_, &status, signaled ? 0 : WNOHANG);
    } while (waited < 0 && errno == EINTR);
    pid_ = -1;
    return error != 0 ? error : waited < 0 ? errno : 0;
  }

private:
  pid_t pid_{-1};
  bool owns_group_{false};
};

#if defined(__APPLE__)
struct SpawnOptions {
  SpawnOptions() = default;
  SpawnOptions(const SpawnOptions&) = delete;
  SpawnOptions& operator=(const SpawnOptions&) = delete;

  ~SpawnOptions() {
    if (actions_ready) {
      posix_spawn_file_actions_destroy(&actions);
    }
    if (attributes_ready) {
      posix_spawnattr_destroy(&attributes);
    }
  }

  int configure(int stdout_read, int stdout_write) noexcept {
    if (const int code = posix_spawn_file_actions_init(&actions); code != 0) {
      return code;
    }
    actions_ready = true;
    if (const int code = posix_spawnattr_init(&attributes); code != 0) {
      return code;
    }
    attributes_ready = true;

    sigset_t empty;
    sigset_t defaults;
    sigemptyset(&empty);
    sigfillset(&defaults);
    sigdelset(&defaults, SIGKILL);
    sigdelset(&defaults, SIGSTOP);
    constexpr short flags = POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP |
                            POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
    const std::array codes{
        posix_spawnattr_setflags(&attributes, flags),
        posix_spawnattr_setpgroup(&attributes, 0),
        posix_spawnattr_setsigmask(&attributes, &empty),
        posix_spawnattr_setsigdefault(&attributes, &defaults),
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0),
        posix_spawn_file_actions_adddup2(&actions, stdout_write, STDOUT_FILENO),
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0),
        posix_spawn_file_actions_addclose(&actions, stdout_read),
        posix_spawn_file_actions_addclose(&actions, stdout_write)};
    const auto error = std::ranges::find_if(codes, [](int code) { return code != 0; });
    return error == codes.end() ? 0 : *error;
  }

  posix_spawn_file_actions_t actions{};
  posix_spawnattr_t attributes{};
  bool actions_ready{false};
  bool attributes_ready{false};
};

int launch(const char* executable, char* const* argv, char* const* environment,
           const OutputPipe& output, FileDescriptor&, ChildProcess& child) noexcept {
  SpawnOptions options;
  if (const int code = options.configure(output.reader.get(), output.writer.get()); code != 0) {
    return code;
  }
  pid_t pid = -1;
  const int code =
      posix_spawn(&pid, executable, &options.actions, &options.attributes, argv, environment);
  if (code == 0) {
    child.track(pid, true);
  }
  return code;
}
#elif defined(__linux__)
constexpr int child_error_fd = 3;

[[noreturn]] void child_failed(int descriptor, int code) noexcept {
  ssize_t written;
  do {
    written = write(descriptor, &code, sizeof(code));
  } while (written < 0 && errno == EINTR);
  _exit(127);
}

// The fork child cannot use opendir/readdir because libc may allocate or take locks.
// Linux procfs enumerates descriptors by their number, so closing an earlier entry
// does not disturb the scan of later entries.
int close_inherited() noexcept {
#ifdef SYS_close_range
  if (syscall(SYS_close_range, child_error_fd + 1U, UINT_MAX, 0U) == 0) {
    return 0;
  }
#endif
  struct DirectoryEntry {
    std::uint64_t inode;
    std::int64_t offset;
    unsigned short length;
    unsigned char type;
    char name[1];
  };

  const int directory = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory < 0) {
    return errno;
  }
  char buffer[4096];
  while (true) {
    const auto bytes = syscall(SYS_getdents64, directory, buffer, sizeof(buffer));
    if (bytes < 0) {
      if (errno == EINTR) {
        continue;
      }
      return errno;
    }
    if (bytes == 0) {
      close(directory);
      return 0;
    }

    std::size_t offset = 0;
    const auto end = static_cast<std::size_t>(bytes);
    while (offset < end) {
      constexpr auto name_offset = offsetof(DirectoryEntry, name);
      unsigned short length = 0;
      if (end - offset <= name_offset) {
        return EIO;
      }
      std::memcpy(&length, buffer + offset + offsetof(DirectoryEntry, length), sizeof(length));
      if (length <= name_offset || length > end - offset) {
        return EIO;
      }

      int descriptor = 0;
      const auto limit = offset + length;
      auto cursor = offset + name_offset;
      for (; cursor < limit && buffer[cursor] >= '0' && buffer[cursor] <= '9'; ++cursor) {
        const int digit = buffer[cursor] - '0';
        if (descriptor > (INT_MAX - digit) / 10) {
          return EIO;
        }
        descriptor = descriptor * 10 + digit;
      }
      if (cursor < limit && buffer[cursor] == '\0' && descriptor > child_error_fd &&
          descriptor != directory) {
        close(descriptor);
      }
      offset = limit;
    }
  }
}

struct ChildStreams {
  int output;
  int error;
};

[[noreturn]] void exec_child(const char* executable, char* const* argv, char* const* environment,
                             ChildStreams streams) noexcept {
  const auto [output_fd, error_fd] = streams;
  if (setpgid(0, 0) < 0 || dup2(output_fd, STDOUT_FILENO) < 0) {
    child_failed(error_fd, errno);
  }
  if (error_fd != child_error_fd && dup3(error_fd, child_error_fd, O_CLOEXEC) < 0) {
    child_failed(error_fd, errno);
  }

  const int null = open("/dev/null", O_RDWR);
  if (null < 0 || dup2(null, STDIN_FILENO) < 0 || dup2(null, STDERR_FILENO) < 0) {
    child_failed(child_error_fd, errno);
  }
  if (const int error = close_inherited(); error != 0) {
    child_failed(child_error_fd, error);
  }

  // Signals stay blocked until the post-fork code has removed inherited handlers.
  struct sigaction action{};
  action.sa_handler = SIG_DFL;
  sigemptyset(&action.sa_mask);
  for (int signal = 1; signal < NSIG; ++signal) {
    if (signal != SIGKILL && signal != SIGSTOP && sigaction(signal, &action, nullptr) < 0 &&
        errno != EINVAL) {
      child_failed(child_error_fd, errno);
    }
  }
  if (sigprocmask(SIG_SETMASK, &action.sa_mask, nullptr) < 0) {
    child_failed(child_error_fd, errno);
  }
  execve(executable, argv, environment);
  child_failed(child_error_fd, errno);
}

int launch(const char* executable, char* const* argv, char* const* environment,
           const OutputPipe& output, FileDescriptor& error_read, ChildProcess& child) noexcept {
  FileDescriptor error_write;
  if (const int code = make_pipe(error_read, error_write); code != 0) {
    return code;
  }

  sigset_t blocked;
  sigset_t original;
  sigfillset(&blocked);
  const int mask_code = pthread_sigmask(SIG_SETMASK, &blocked, &original);
  if (mask_code != 0) {
    return mask_code;
  }

  const ChildStreams streams{.output = output.writer.get(), .error = error_write.get()};
  const auto pid = fork();
  if (pid == 0) {
    exec_child(executable, argv, environment, streams);
  }
  const int fork_code = pid < 0 ? errno : 0;
  int group_code = 0;
  if (pid > 0) {
    group_code = setpgid(pid, pid) < 0 ? errno : 0;
    // EACCES means exec already happened. The child sets its own group before exec.
    const bool owns_group = group_code == 0 || group_code == EACCES || getpgid(pid) == pid;
    child.track(pid, owns_group);
    if (group_code == EACCES || group_code == ESRCH) {
      group_code = 0;
    }
  }
  const int restore_code = pthread_sigmask(SIG_SETMASK, &original, nullptr);
  if (fork_code != 0) {
    return fork_code;
  }
  return group_code != 0 ? group_code : restore_code;
}
#endif

void collect(ChildProcess& child, std::size_t max_output, Clock::time_point deadline,
             const std::stop_token& stop, ProcessResult& result, int output, int exec_error) {
  siginfo_t terminal{};
  std::size_t error_bytes = 0;
  int launch_code = 0;
  std::array<char, 8192> buffer;
  while (true) {
    const auto now = Clock::now();
    if (stop.stop_requested()) {
      result.status = ProcessStatus::cancelled;
      return;
    }
    if (now >= deadline) {
      result.status = ProcessStatus::timed_out;
      return;
    }

    if (terminal.si_pid == 0 &&
        waitid(P_PID, static_cast<id_t>(child.pid()), &terminal, WEXITED | WNOHANG | WNOWAIT) < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == ECHILD) {
        child.already_reaped();
      }
      result.native_code = errno;
      return;
    }
    if (terminal.si_pid != 0 && output < 0 && exec_error < 0) {
      if (terminal.si_code == CLD_EXITED) {
        result.status = ProcessStatus::exited;
        result.exit_code = terminal.si_status;
      } else {
        result.status = ProcessStatus::signaled;
        result.native_code = terminal.si_status;
      }
      return;
    }

    const auto next_check = std::min(deadline, now + 20ms);
    const auto delay = std::chrono::ceil<std::chrono::milliseconds>(next_check - now);
    std::array<pollfd, 2> descriptors{{{output, POLLIN, 0}, {exec_error, POLLIN, 0}}};
    if (poll(descriptors.data(), descriptors.size(), static_cast<int>(delay.count())) < 0) {
      if (errno == EINTR) {
        continue;
      }
      result.native_code = errno;
      return;
    }

    if (descriptors[1].revents != 0) {
      auto* const data = reinterpret_cast<char*>(&launch_code);
      const auto count = read(exec_error, data + error_bytes, sizeof(launch_code) - error_bytes);
      if (count > 0) {
        error_bytes += static_cast<std::size_t>(count);
        if (error_bytes == sizeof(launch_code)) {
          result.status = ProcessStatus::spawn_failed;
          result.native_code = launch_code;
          return;
        }
      } else if (count == 0) {
        if (error_bytes != 0) {
          result.native_code = EIO;
          return;
        }
        exec_error = -1;
      } else if (errno != EAGAIN && errno != EINTR) {
        result.native_code = errno;
        return;
      }
    }

    if (descriptors[0].revents != 0) {
      const auto count = read(output, buffer.data(), buffer.size());
      if (count > 0) {
        const auto copied =
            std::min(static_cast<std::size_t>(count), max_output - result.output.size());
        result.output.append(buffer.data(), copied);
        if (copied != static_cast<std::size_t>(count)) {
          result.status = ProcessStatus::output_limit;
          return;
        }
      } else if (count == 0) {
        output = -1;
      } else if (errno != EAGAIN && errno != EINTR) {
        result.native_code = errno;
        return;
      }
    }
  }
}

ProcessResult failure(ProcessStatus status, int native_code = 0) {
  return {status, {}, -1, native_code};
}

bool contains_nul(const std::string& text) noexcept { return text.find('\0') != std::string::npos; }
} // namespace

ProcessResult run_package_process(const std::string& executable,
                                  std::span<const std::string> arguments, std::size_t max_output,
                                  Clock::time_point deadline, const std::stop_token& stop,
                                  const std::string& assignment) try {
  const auto separator = assignment.find('=');
  if (!assignment.empty() &&
      (separator == std::string::npos || separator == 0 || contains_nul(assignment))) {
    return failure(ProcessStatus::invalid_input);
  }
  if (!executable.starts_with('/') || contains_nul(executable) ||
      std::ranges::any_of(arguments, contains_nul)) {
    return failure(ProcessStatus::invalid_input);
  }
  if (stop.stop_requested()) {
    return failure(ProcessStatus::cancelled);
  }
  if (Clock::now() >= deadline) {
    return failure(ProcessStatus::timed_out);
  }

  struct sigaction sigchld{};
  if (sigaction(SIGCHLD, nullptr, &sigchld) < 0) {
    return failure(ProcessStatus::system_failure, errno);
  }
  if (sigchld.sa_handler == SIG_IGN || (static_cast<unsigned int>(sigchld.sa_flags) &
                                        static_cast<unsigned int>(SA_NOCLDWAIT)) != 0) {
    return failure(ProcessStatus::system_failure, ECHILD);
  }

  // The POSIX exec interfaces take mutable pointers but never modify these strings.
  std::vector<char*> argv{const_cast<char*>(executable.c_str())};
  for (const auto& argument : arguments) {
    argv.push_back(const_cast<char*>(argument.c_str()));
  }
  argv.push_back(nullptr);

#if defined(__APPLE__)
  auto* environment = *_NSGetEnviron();
#else
  auto* environment = environ;
#endif
  std::vector<char*> child_environment;
  if (!assignment.empty()) {
    const std::string_view prefix(assignment.data(), separator + 1);
    for (auto entry = environment; entry && *entry; ++entry) {
      if (!std::string_view(*entry).starts_with(prefix)) {
        child_environment.push_back(*entry);
      }
    }
    child_environment.push_back(const_cast<char*>(assignment.c_str()));
    child_environment.push_back(nullptr);
    environment = child_environment.data();
  }

  OutputPipe output;
  FileDescriptor error_read;
  if (const int code = make_pipe(output.reader, output.writer); code != 0) {
    return failure(ProcessStatus::system_failure, code);
  }

  if (stop.stop_requested()) {
    return failure(ProcessStatus::cancelled);
  }
  if (Clock::now() >= deadline) {
    return failure(ProcessStatus::timed_out);
  }

  ChildProcess child;
  if (const int code =
          launch(executable.c_str(), argv.data(), environment, output, error_read, child);
      code != 0) {
    return failure(ProcessStatus::spawn_failed, code);
  }
  output.writer.reset();

  ProcessResult result{ProcessStatus::system_failure, {}};
  collect(child, max_output, deadline, stop, result, output.reader.get(), error_read.get());
  if (const int code = child.finish(); code != 0) {
    result.status = ProcessStatus::system_failure;
    result.exit_code = -1;
    result.native_code = code;
  }
  return result;
} catch (const std::bad_alloc&) {
  return failure(ProcessStatus::system_failure, ENOMEM);
} catch (const std::length_error&) {
  return failure(ProcessStatus::system_failure, EOVERFLOW);
}
} // namespace statwell::detail
