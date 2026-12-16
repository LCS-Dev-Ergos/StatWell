//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/core/packages.cpp
 * @brief Verifies Homebrew and Pacman output and exit handling with fixture commands.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/packages.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>

namespace {
using namespace std::chrono_literals;
using statwell::ErrorCode;

struct Fixture {
  std::string_view name;
  std::string_view output;
  int exit_code{};
};

constexpr char nul_json[] = "{\"formulae\":[],\"casks\":[]}\0trailing";
constexpr std::array brew_fixtures{
    Fixture{
        "brew-valid",
        R"({"formulae":[{"name":"a","new":{"versions":["2"]}}],"casks":[{},{}],"extra":[null]})"},
    Fixture{"brew-empty", R"({"formulae":[],"casks":[]})"},
    Fixture{"brew-escaped", R"({"f\u006frmulae":[],"casks":[{}]})"},
    Fixture{"brew-bad-item", R"({"formulae":[],"casks":[1]})"},
    Fixture{"brew-missing", R"({"formulae":[]})"},
    Fixture{"brew-bad-type", R"({"formulae":{},"casks":[]})"},
    Fixture{"brew-duplicate", R"({"formulae":[],"f\u006frmulae":[],"casks":[]})"},
    Fixture{"brew-trailing", R"({"formulae":[],"casks":[]} {})"},
    Fixture{"brew-nul", {nul_json, sizeof(nul_json) - 1}},
    Fixture{"brew-failed", R"({"formulae":[],"casks":[]})", 1},
};

constexpr char nul_row[] = "pkg 1 -> 2\0x\n";
constexpr std::array pacman_fixtures{
    Fixture{"pacman-valid", "linux 1:6.12-2 -> 1:6.12-3\npacman 7.0 -> 7.1\r\n"},
    Fixture{"pacman-final", "\texample   1 -> 2\t"},
    Fixture{"pacman-empty", ""},
    Fixture{"pacman-no-updates", "", 2},
    Fixture{"pacman-exit-2-data", "pkg 1 -> 2\n", 2},
    Fixture{"pacman-failed", "", 1},
    Fixture{"pacman-diagnostic", "database sync pending\n"},
    Fixture{"pacman-wrong-arrow", "pkg old => new\n"},
    Fixture{"pacman-missing-new", "pkg old ->\n"},
    Fixture{"pacman-extra-field", "pkg old -> new extra\n"},
    Fixture{"pacman-control", "pkg old -> new\x1b\n"},
    Fixture{"pacman-nul", {nul_row, sizeof(nul_row) - 1}},
    Fixture{"pacman-embedded-cr", "pkg\r1 -> 2\n"},
    Fixture{"pacman-blank", "pkg old -> new\n\n"},
};

class TestDirectory {
public:
  TestDirectory() {
    auto pattern = (std::filesystem::temp_directory_path() / "statwell-providers-XXXXXX").string();
    if (mkdtemp(pattern.data()) == nullptr) {
      throw std::system_error(errno, std::generic_category(), "create provider fixtures");
    }
    directory_ = std::move(pattern);
  }

  ~TestDirectory() {
    std::error_code error;
    std::filesystem::remove_all(directory_, error);
  }

  TestDirectory(const TestDirectory&) = delete;
  TestDirectory& operator=(const TestDirectory&) = delete;

  [[nodiscard]] std::string fixture(const std::filesystem::path& program,
                                    std::string_view name) const {
    const auto link = directory_ / name;
    std::filesystem::create_symlink(program, link);
    return link.string();
  }

  [[nodiscard]] std::string missing() const { return (directory_ / "missing").string(); }

private:
  std::filesystem::path directory_;
};

bool check(bool condition, std::string_view problem) {
  if (!condition) {
    std::cerr << problem << '\n';
  }
  return condition;
}

template <class Sample>
bool error_is(const statwell::Result<Sample>& result, ErrorCode error, int native_code = 0) {
  return !result && result.error().code == error && result.error().native_code == native_code;
}

int emit_fixture(std::string_view name, std::span<const Fixture> fixtures) {
  for (const auto& fixture : fixtures) {
    if (fixture.name == name) {
      if (!fixture.output.empty()) {
        std::cout.write(fixture.output.data(), static_cast<std::streamsize>(fixture.output.size()));
      }
      return fixture.exit_code;
    }
  }

  if (name.ends_with("-deep")) {
    std::cout << R"({"formulae":[],"casks":[],"extra":)" << std::string(40, '[') << "null"
              << std::string(40, ']') << "}";
    return 0;
  }
  if (name.ends_with("-long-line") || name.ends_with("-limit")) {
    std::cout << std::string(name.ends_with("-limit") ? 4089 : 4090, 'x') << " 1 -> 2\n";
    return 0;
  }
  if (name.ends_with("-huge")) {
    const std::string block(65536, 'x');
    for (int index = 0; index < 70; ++index) {
      std::cout << block;
    }
    return 0;
  }
  if (name.ends_with("-slow")) {
    std::this_thread::sleep_for(3s);
    return 0;
  }
  return 126;
}

bool check_homebrew(const std::filesystem::path& program) {
  using statwell::sample_homebrew;
  const TestDirectory directory;

  const char* const variable = "HOMEBREW_NO_AUTO_UPDATE";
  if (setenv(variable, "", 1) != 0) {
    return false;
  }
  const auto valid = sample_homebrew(directory.fixture(program, "brew-valid"), 2s);
  const auto* const inherited = std::getenv(variable);
  if (!check(inherited && *inherited == '\0', "leave the parent environment intact")) {
    return false;
  }
  const auto empty = sample_homebrew(directory.fixture(program, "brew-empty"), 2s);
  const auto escaped = sample_homebrew(directory.fixture(program, "brew-escaped"), 2s);
  if (!check(valid && valid->total == 3 && valid->formulae == 1 && valid->casks == 2,
             "report Homebrew formula and cask totals from JSON v2") ||
      !check(empty && empty->total == 0 && empty->formulae == 0 && empty->casks == 0,
             "empty Homebrew arrays are a successful zero count") ||
      !check(escaped && escaped->total == 1 && escaped->casks == 1,
             "accept valid escaped JSON keys")) {
    return false;
  }

  for (const auto name : {"brew-bad-item", "brew-missing", "brew-bad-type", "brew-duplicate",
                          "brew-trailing", "brew-nul", "brew-deep"}) {
    if (!check(error_is(sample_homebrew(directory.fixture(program, name), 2s),
                        ErrorCode::invalid_input),
               name)) {
      return false;
    }
  }

  const auto slow = directory.fixture(program, "brew-slow");
  const auto timed_out = sample_homebrew(slow, 150ms);
  std::stop_source source;
  std::jthread cancel([&source] {
    std::this_thread::sleep_for(60ms);
    source.request_stop();
  });
  const auto cancelled = sample_homebrew(slow, 2s, source.get_token());
  cancel.join();

  return check(error_is(timed_out, ErrorCode::system_failure, ETIMEDOUT),
               "report Homebrew deadline expiry") &&
         check(error_is(cancelled, ErrorCode::system_failure, ECANCELED),
               "report Homebrew cancellation separately from timeout") &&
         check(error_is(sample_homebrew(directory.fixture(program, "brew-huge"), 2s),
                        ErrorCode::system_failure, EOVERFLOW),
               "report oversized Homebrew output") &&
         check(error_is(sample_homebrew(directory.fixture(program, "brew-failed"), 2s),
                        ErrorCode::system_failure, 1),
               "a failed brew exit must be reported even with valid JSON") &&
         check(
             error_is(sample_homebrew(directory.missing(), 2s), ErrorCode::system_failure, ENOENT),
             "preserve a missing Homebrew executable error") &&
         check(error_is(sample_homebrew("relative/brew", 2s), ErrorCode::invalid_input),
               "require an absolute Homebrew executable") &&
         check(error_is(sample_homebrew(slow, 99ms), ErrorCode::invalid_input) &&
                   error_is(sample_homebrew(slow, 60001ms), ErrorCode::invalid_input),
               "enforce the package timeout bounds");
}

bool check_pacman(const std::filesystem::path& program) {
  using statwell::sample_pacman;
  const TestDirectory directory;

  const auto valid = sample_pacman(directory.fixture(program, "pacman-valid"), 2s);
  const auto limit = sample_pacman(directory.fixture(program, "pacman-limit"), 2s);
  const auto final_line = sample_pacman(directory.fixture(program, "pacman-final"), 2s);
  const auto empty = sample_pacman(directory.fixture(program, "pacman-empty"), 2s);
  const auto no_updates = sample_pacman(directory.fixture(program, "pacman-no-updates"), 2s);
  if (!check(valid && valid->total == 2, "count valid checkupdates rows") ||
      !check(limit && limit->total == 1, "allow a 4096-byte row") ||
      !check(final_line && final_line->total == 1, "allow a final row without a newline") ||
      !check(empty && empty->total == 0, "empty successful checkupdates output counts zero") ||
      !check(no_updates && no_updates->total == 0, "exit 2 with empty stdout counts zero")) {
    return false;
  }

  for (const auto name :
       {"pacman-diagnostic", "pacman-wrong-arrow", "pacman-missing-new", "pacman-extra-field",
        "pacman-control", "pacman-nul", "pacman-embedded-cr", "pacman-blank", "pacman-long-line"}) {
    if (!check(
            error_is(sample_pacman(directory.fixture(program, name), 2s), ErrorCode::invalid_input),
            name)) {
      return false;
    }
  }

  const auto slow = directory.fixture(program, "pacman-slow");
  const auto timed_out = sample_pacman(slow, 150ms);
  std::stop_source source;
  source.request_stop();
  const auto cancelled = sample_pacman(slow, 2s, source.get_token());

  return check(error_is(timed_out, ErrorCode::system_failure, ETIMEDOUT),
               "report checkupdates deadline expiry") &&
         check(error_is(cancelled, ErrorCode::system_failure, ECANCELED),
               "report checkupdates cancellation") &&
         check(error_is(sample_pacman(directory.fixture(program, "pacman-huge"), 2s),
                        ErrorCode::system_failure, EOVERFLOW),
               "report oversized checkupdates output") &&
         check(error_is(sample_pacman(directory.fixture(program, "pacman-exit-2-data"), 2s),
                        ErrorCode::system_failure, 2),
               "checkupdates exit 2 with nonempty stdout must fail") &&
         check(error_is(sample_pacman(directory.fixture(program, "pacman-failed"), 2s),
                        ErrorCode::system_failure, 1),
               "preserve a checkupdates failure exit code") &&
         check(error_is(sample_pacman(directory.missing(), 2s), ErrorCode::system_failure, ENOENT),
               "preserve a missing checkupdates executable error") &&
         check(error_is(sample_pacman("relative/checkupdates", 2s), ErrorCode::invalid_input),
               "require an absolute checkupdates executable");
}
} // namespace

int main(int argc, char** argv) try {
  const std::string name = std::filesystem::path(argv[0]).filename().string();
  if (name.starts_with("brew-")) {
    const auto* const setting = std::getenv("HOMEBREW_NO_AUTO_UPDATE");
    if (!setting || std::string_view(setting) != "1") {
      return 125;
    }
    if (argc != 3 || std::string_view(argv[1]) != "outdated" ||
        std::string_view(argv[2]) != "--json=v2") {
      return 126;
    }
    return emit_fixture(name, brew_fixtures);
  }

  if (name.starts_with("pacman-")) {
    if (argc != 2 || std::string_view(argv[1]) != "--nocolor") {
      return 126;
    }
    return emit_fixture(name, pacman_fixtures);
  }

  const auto program = std::filesystem::canonical(argv[0]);
  if (argc == 1) {
    return check_homebrew(program) && check_pacman(program) ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  if (argc == 2 && std::string_view(argv[1]) == "homebrew") {
    return check_homebrew(program) ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  if (argc == 2 && std::string_view(argv[1]) == "pacman") {
    return check_pacman(program) ? EXIT_SUCCESS : EXIT_FAILURE;
  }
  std::cerr << "expected the homebrew or pacman provider test\n";
  return EXIT_FAILURE;
} catch (const std::exception& error) {
  std::cerr << "provider contract failed: " << error.what() << '\n';
  return EXIT_FAILURE;
}
