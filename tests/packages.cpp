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

  TestDirectory(const TestDirectory &) = delete;
  TestDirectory &operator=(const TestDirectory &) = delete;

  [[nodiscard]] std::string fixture(const std::filesystem::path &program,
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
bool error_is(const statwell::Result<Sample> &result, ErrorCode error, int native_code = 0) {
  return !result && result.error().code == error && result.error().native_code == native_code;
}

int emit_fixture(std::string_view name, std::span<const Fixture> fixtures) {
  for (const auto &fixture : fixtures) {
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

bool check_homebrew(const std::filesystem::path &program) {
  using statwell::sample_homebrew;
  const TestDirectory directory;

  const char *const variable = "HOMEBREW_NO_AUTO_UPDATE";
  if (setenv(variable, "", 1) != 0) {
    return false;
  }
  const auto valid = sample_homebrew(directory.fixture(program, "brew-valid"), 2s);
  const auto *const inherited = std::getenv(variable);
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
} // namespace

int main(int argc, char **argv) try {
  const std::string name = std::filesystem::path(argv[0]).filename().string();
  if (name.starts_with("brew-")) {
    const auto *const setting = std::getenv("HOMEBREW_NO_AUTO_UPDATE");
    if (!setting || std::string_view(setting) != "1") {
      return 125;
    }
    if (argc != 3 || std::string_view(argv[1]) != "outdated" ||
        std::string_view(argv[2]) != "--json=v2") {
      return 126;
    }
    return emit_fixture(name, brew_fixtures);
  }

  return check(argc == 1 || (argc == 2 && std::string_view(argv[1]) == "homebrew"),
               "expected the homebrew provider test") &&
                 check_homebrew(std::filesystem::canonical(argv[0]))
             ? EXIT_SUCCESS
             : EXIT_FAILURE;
} catch (const std::exception &error) {
  std::cerr << "provider contract failed: " << error.what() << '\n';
  return EXIT_FAILURE;
}
