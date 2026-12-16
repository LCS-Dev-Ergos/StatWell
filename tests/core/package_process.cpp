//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/core/package_process.cpp
 * @brief Verifies command execution, descriptor handling and process cleanup limits.
 */
//===------------------------------------------------------------------------------------------===//

#include "core/package_process.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <pthread.h>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using statwell::detail::ProcessStatus;
using statwell::detail::run_package_process;
using Clock = std::chrono::steady_clock;

// Allow instrumented children time to start before testing group cleanup.
constexpr auto group_timeout = 1500ms;
constexpr auto marker_delay = group_timeout + 500ms;

bool check(bool condition, std::string_view problem) {
  if (!condition) {
    std::cerr << problem << '\n';
  }
  return condition;
}

bool write_text(int descriptor, std::string_view text) {
  while (!text.empty()) {
    const auto count = write(descriptor, text.data(), text.size());
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return false;
    }
    text.remove_prefix(static_cast<std::size_t>(count));
  }
  return true;
}

int run_fixture(const char* mode, int argc, char** argv) {
  const std::string_view name(mode);
  if (name == "echo" && argc == 4) {
    return write_text(STDOUT_FILENO, argv[3]) ? 7 : 126;
  }
  if (name == "exit-127") {
    return 127;
  }
  if (name == "streams") {
    struct stat null_device{};
    if (stat("/dev/null", &null_device) != 0) {
      return 126;
    }
    for (const int fd : {STDIN_FILENO, STDERR_FILENO}) {
      struct stat stream{};
      if (fstat(fd, &stream) != 0 || !S_ISCHR(stream.st_mode) ||
          stream.st_rdev != null_device.st_rdev) {
        return 126;
      }
    }
    char byte{};
    if (read(STDIN_FILENO, &byte, 1) != 0 || !write_text(STDERR_FILENO, "discard")) {
      return 126;
    }
    std::raise(SIGHUP);
    return 125;
  }
  if (name == "signal") {
    std::raise(SIGTERM);
    return 126;
  }
  if (name == "inspect-fd" && argc == 4) {
    int descriptor = -1;
    const std::string_view text(argv[3]);
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), descriptor);
    return parsed.ec == std::errc{} && fcntl(descriptor, F_GETFD) == -1 && errno == EBADF ? 0 : 126;
  }
  if (name == "flood") {
    while (write_text(STDOUT_FILENO, "0123456789")) {
    }
    return 126;
  }
  if ((name == "group-timeout" || name == "group-success") && argc == 4) {
    const auto child = fork();
    if (child != 0) {
      return child < 0 ? 126 : 0;
    }

    if (name == "group-success") {
      close(STDOUT_FILENO);
    } else if (!write_text(STDOUT_FILENO, "ready")) {
      _exit(126);
    }
    std::this_thread::sleep_for(marker_delay);
    const int marker = open(argv[3], O_CREAT | O_WRONLY, 0600);
    if (marker >= 0) {
      close(marker);
    }
    _exit(0);
  }
  if (name == "sleep" || name == "close-stdout") {
    if (name == "close-stdout") {
      close(STDOUT_FILENO);
    }
    std::this_thread::sleep_for(2s);
    return 0;
  }
  return 126;
}

class TemporaryDirectory {
public:
  TemporaryDirectory() {
    auto pattern = (std::filesystem::temp_directory_path() / "statwell-command-XXXXXX").string();
    if (mkdtemp(pattern.data()) == nullptr) {
      throw std::system_error(errno, std::generic_category(), "create command test directory");
    }
    path = std::move(pattern);
  }

  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

  ~TemporaryDirectory() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }

  std::filesystem::path path;
};

bool check_exec(const std::string& executable, const TemporaryDirectory& directory) {
  const std::array<std::string, 3> echo{"--child", "echo", "a; b $(false)"};
  const auto echoed = run_package_process(executable, echo, echo.back().size(), Clock::now() + 2s);
  if (echoed.status != ProcessStatus::exited || echoed.exit_code != 7 ||
      echoed.output != echo.back()) {
    std::cerr << "echo result status=" << static_cast<int>(echoed.status)
              << " exit=" << echoed.exit_code << " native=" << echoed.native_code
              << " bytes=" << echoed.output.size() << '\n';
  }
  const auto missing = (std::filesystem::path(directory.path) / "missing").string();
  const auto failed = run_package_process(missing, {}, 10, Clock::now() + 2s);
  const std::array<std::string, 2> exit_args{"--child", "exit-127"};
  const auto exited = run_package_process(executable, exit_args, 0, Clock::now() + 2s);
  const std::array<std::string, 2> signal{"--child", "signal"};
  const auto signaled = run_package_process(executable, signal, 10, Clock::now() + 2s);
  const std::array<std::string, 1> nul_argument{std::string("x\0y", 3)};
  return check(echoed.status == ProcessStatus::exited && echoed.exit_code == 7 &&
                   echoed.output == echo.back(),
               "preserve a literal argv value, exact output limit, and nonzero exit code") &&
         check(failed.status == ProcessStatus::spawn_failed && failed.native_code == ENOENT,
               "a missing executable must report the native spawn error") &&
         check(exited.status == ProcessStatus::exited && exited.exit_code == 127,
               "a real exit 127 must remain distinct from an exec failure") &&
         check(signaled.status == ProcessStatus::signaled && signaled.native_code == SIGTERM,
               "signal exit must preserve the terminating signal") &&
         check(run_package_process(executable, {}, 0, Clock::now() + 2s, {}, "=empty").status ==
                   ProcessStatus::invalid_input,
               "reject empty environment names") &&
         check(run_package_process("./not-absolute", {}, 10, Clock::now() + 2s).status ==
                   ProcessStatus::invalid_input,
               "relative executables must be rejected") &&
         check(run_package_process(executable, nul_argument, 10, Clock::now() + 2s).status ==
                   ProcessStatus::invalid_input,
               "embedded NUL arguments must be rejected");
}

bool check_signal_policy(const std::string& executable) {
  struct sigaction ignored{};
  ignored.sa_handler = SIG_IGN;
  sigemptyset(&ignored.sa_mask);
  struct sigaction previous{};
  const std::array<std::string, 2> args{"--child", "streams"};
  if (sigaction(SIGHUP, &ignored, &previous) != 0) {
    return false;
  }
  const auto child = run_package_process(executable, args, 0, Clock::now() + 2s);
  if (sigaction(SIGHUP, &previous, nullptr) != 0) {
    return false;
  }
  if (!check(child.status == ProcessStatus::signaled && child.native_code == SIGHUP,
             "child must reset ignored signals, receive stdin EOF and discard stderr")) {
    return false;
  }
  for (const int flags : {0, static_cast<int>(SA_NOCLDWAIT)}) {
    ignored.sa_handler = flags == 0 ? SIG_IGN : SIG_DFL;
    ignored.sa_flags = flags;
    if (sigaction(SIGCHLD, &ignored, &previous) != 0) {
      return false;
    }
    const auto rejected = run_package_process(executable, args, 0, Clock::now() + 2s);
    if (sigaction(SIGCHLD, &previous, nullptr) != 0 ||
        !check(rejected.status == ProcessStatus::system_failure && rejected.native_code == ECHILD,
               "automatic reaping must prevent launch")) {
      return false;
    }
  }
  return true;
}

bool check_descriptors(const std::string& executable) {
  const int file = open("/dev/null", O_RDONLY);
  if (file < 0) {
    return check(false, "could not open a synthetic inherited descriptor");
  }
  const int inherited = fcntl(file, F_DUPFD, 197);
  close(file);
  if (inherited < 0) {
    return check(false, "could not allocate a high inherited descriptor");
  }

  const std::array<std::string, 3> flags{"--child", "inspect-fd", std::to_string(inherited)};
  const int saved_stdin = fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3);
  close(STDIN_FILENO);
  const auto result = run_package_process(executable, flags, 0, Clock::now() + 2s);
  const bool stdin_closed = fcntl(STDIN_FILENO, F_GETFD) == -1 && errno == EBADF;
  if (saved_stdin >= 0) {
    dup2(saved_stdin, STDIN_FILENO);
    close(saved_stdin);
  }
  const bool parent_retained = fcntl(inherited, F_GETFD) >= 0;
  close(inherited);

  return check(result.status == ProcessStatus::exited && result.exit_code == 0,
               "a non-CLOEXEC parent descriptor must be closed in the child") &&
         check(parent_retained && stdin_closed,
               "pipe setup must preserve the parent's open and closed descriptors");
}

volatile std::sig_atomic_t interrupted = 0;
void on_interrupt(int) { interrupted = 1; }

bool check_limits(const std::string& executable) {
  std::stop_source stopped;
  stopped.request_stop();
  const auto skipped = run_package_process("/missing/statwell-fixture", {}, 0, Clock::now() + 2s,
                                           stopped.get_token());
  const auto overdue = run_package_process("/missing/statwell-fixture", {}, 0, Clock::now());
  if (!check(skipped.status == ProcessStatus::cancelled &&
                 overdue.status == ProcessStatus::timed_out,
             "pre-cancelled and expired requests must stop before launch")) {
    return false;
  }
  const std::array<std::string, 2> flood{"--child", "flood"};
  const auto limited = run_package_process(executable, flood, 4, Clock::now() + 2s);
  const std::array<std::string, 2> sleep{"--child", "sleep"};
  std::stop_source stop;
  std::jthread cancel([&stop] {
    std::this_thread::sleep_for(80ms);
    stop.request_stop();
  });
  const auto cancelled =
      run_package_process(executable, sleep, 10, Clock::now() + 4s, stop.get_token());
  cancel.join();
  const std::array<std::string, 2> no_output{"--child", "close-stdout"};
  struct sigaction action{};
  struct sigaction previous{};
  action.sa_handler = on_interrupt;
  sigemptyset(&action.sa_mask);
  if (!check(sigaction(SIGUSR1, &action, &previous) == 0,
             "could not install a test signal handler")) {
    return false;
  }
  const auto active_thread = pthread_self();
  std::jthread notify([active_thread] {
    for (int attempt = 0; attempt < 20; ++attempt) {
      std::this_thread::sleep_for(5ms);
      pthread_kill(active_thread, SIGUSR1);
    }
  });
  const auto expired = run_package_process(executable, no_output, 10, Clock::now() + 120ms);
  notify.join();
  const bool restored = sigaction(SIGUSR1, &previous, nullptr) == 0;

  return check(limited.status == ProcessStatus::output_limit && limited.output == "0123",
               "continuous output must stop at the byte limit") &&
         check(cancelled.status == ProcessStatus::cancelled,
               "stop token must cancel a live process") &&
         check(expired.status == ProcessStatus::timed_out && interrupted != 0 && restored,
               "stdout EOF and signal interruptions must preserve the deadline");
}

bool check_descendants(const std::string& executable, const TemporaryDirectory& directory) {
  const std::array<std::string, 3> on_success{"--child", "group-success",
                                              (directory.path / "ok").string()};
  const auto exited = run_package_process(executable, on_success, 16, Clock::now() + 2s);
  const std::array<std::string, 3> on_timeout{"--child", "group-timeout",
                                              (directory.path / "late").string()};
  const auto expired =
      run_package_process(executable, on_timeout, 16, Clock::now() + group_timeout);
  std::this_thread::sleep_for(marker_delay + 50ms);
  return check(exited.status == ProcessStatus::exited && exited.exit_code == 0 &&
                   !std::filesystem::exists(on_success.back()),
               "a successful group leader must not leave grandchild work behind") &&
         check(expired.output == "ready", "descendant did not report readiness before timeout") &&
         check(expired.status == ProcessStatus::timed_out,
               "open descendant stdout must time out") &&
         check(!std::filesystem::exists(on_timeout.back()),
               "timeout must kill descendants even after the group leader exited");
}
} // namespace

int main(int argc, char** argv) try {
  if (argc >= 3 && std::string_view(argv[1]) == "--child") {
    return run_fixture(argv[2], argc, argv);
  }
  const auto executable = std::filesystem::canonical(argv[0]).string();
  const TemporaryDirectory directory;
  return check_exec(executable, directory) && check_signal_policy(executable) &&
                 check_descriptors(executable) && check_limits(executable) &&
                 check_descendants(executable, directory)
             ? EXIT_SUCCESS
             : EXIT_FAILURE;
} catch (const std::exception& error) {
  std::cerr << "process contract failed: " << error.what() << '\n';
  return EXIT_FAILURE;
}
