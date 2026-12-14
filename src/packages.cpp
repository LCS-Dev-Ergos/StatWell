#include "statwell/packages.hpp"

#include "package_process.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <exception>
#include <expected>
#include <limits>
#include <new>
#include <span>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

namespace statwell {
namespace {
constexpr ProbeError invalid{ErrorCode::invalid_input};
constexpr std::size_t max_package_output = std::size_t{4} * 1024 * 1024;
constexpr int max_homebrew_depth = 32;
constexpr auto max_package_count = std::numeric_limits<std::uint32_t>::max();

Result<detail::ProcessResult> run_provider(const std::string &executable,
                                           std::span<const std::string> arguments,
                                           std::chrono::milliseconds timeout,
                                           const std::stop_token &stop,
                                           const std::string &assignment) {
  if (timeout < min_package_timeout || timeout > max_package_timeout) {
    return std::unexpected(invalid);
  }
  auto command =
      detail::run_package_process(executable, arguments, max_package_output,
                                  std::chrono::steady_clock::now() + timeout, stop, assignment);
  using detail::ProcessStatus;
  switch (command.status) {
  case ProcessStatus::exited:
    return command;
  case ProcessStatus::invalid_input:
    return std::unexpected(invalid);
  case ProcessStatus::timed_out:
    return std::unexpected(ProbeError{ErrorCode::system_failure, ETIMEDOUT});
  case ProcessStatus::cancelled:
    return std::unexpected(ProbeError{ErrorCode::system_failure, ECANCELED});
  case ProcessStatus::output_limit:
    return std::unexpected(ProbeError{ErrorCode::system_failure, EOVERFLOW});
  case ProcessStatus::spawn_failed:
  case ProcessStatus::signaled:
  case ProcessStatus::system_failure:
    return std::unexpected(ProbeError{ErrorCode::system_failure, command.native_code});
  }
  std::unreachable();
}

struct InvalidHomebrewOutput final : std::exception {};

Result<HomebrewSample> parse_homebrew(std::string_view output) try {
  if (output.find('\0') != std::string_view::npos) {
    return std::unexpected(invalid);
  }

  bool seen_formulae = false;
  bool seen_casks = false;
  const auto validate = [&](int depth, nlohmann::json::parse_event_t event,
                            const nlohmann::json &value) {
    if (depth > max_homebrew_depth) {
      throw InvalidHomebrewOutput{};
    }
    if (depth == 1 && event == nlohmann::json::parse_event_t::key) {
      const auto &key = value.get_ref<const std::string &>();
      if ((key == "formulae" && std::exchange(seen_formulae, true)) ||
          (key == "casks" && std::exchange(seen_casks, true))) {
        throw InvalidHomebrewOutput{};
      }
    }
    return true;
  };

  const auto document = nlohmann::json::parse(output.begin(), output.end(), validate, false);
  if (!document.is_object()) {
    return std::unexpected(invalid);
  }

  const auto formulae = document.find("formulae");
  const auto casks = document.find("casks");
  const auto is_object = [](const nlohmann::json &value) { return value.is_object(); };
  if (formulae == document.end() || casks == document.end() || !formulae->is_array() ||
      !casks->is_array() || !std::ranges::all_of(*formulae, is_object) ||
      !std::ranges::all_of(*casks, is_object) || formulae->size() > max_package_count ||
      casks->size() > max_package_count - formulae->size()) {
    return std::unexpected(invalid);
  }
  const auto formula_count = static_cast<std::uint32_t>(formulae->size());
  const auto cask_count = static_cast<std::uint32_t>(casks->size());
  return HomebrewSample{formula_count + cask_count, formula_count, cask_count};
} catch (const InvalidHomebrewOutput &) {
  return std::unexpected(invalid);
} catch (const std::bad_alloc &) {
  return std::unexpected(ProbeError{ErrorCode::system_failure, ENOMEM});
}
} // namespace

Result<HomebrewSample> sample_homebrew(const std::string &executable,
                                       std::chrono::milliseconds timeout,
                                       const std::stop_token &stop) {
  const std::array<std::string, 2> arguments{"outdated", "--json=v2"};
  const auto command =
      run_provider(executable, arguments, timeout, stop, "HOMEBREW_NO_AUTO_UPDATE=1");
  if (!command) {
    return std::unexpected(command.error());
  }
  if (command->exit_code != 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, command->exit_code});
  }
  return parse_homebrew(command->output);
}
} // namespace statwell
