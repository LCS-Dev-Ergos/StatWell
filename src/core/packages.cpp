//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/packages.cpp
 * @brief Runs package update checks and parses Homebrew JSON and Pacman rows.
 */
//===------------------------------------------------------------------------------------------===//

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
constexpr std::size_t max_pacman_line = 4096;
constexpr int max_homebrew_depth = 32;
constexpr auto max_package_count = std::numeric_limits<std::uint32_t>::max();

Result<detail::ProcessResult> run_provider(const std::string& executable,
                                           std::span<const std::string> arguments,
                                           std::chrono::milliseconds timeout,
                                           const std::stop_token& stop,
                                           const std::string& assignment) {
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
                            const nlohmann::json& value) {
    if (depth > max_homebrew_depth) {
      throw InvalidHomebrewOutput{};
    }
    if (depth == 1 && event == nlohmann::json::parse_event_t::key) {
      const auto& key = value.get_ref<const std::string&>();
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
  const auto is_object = [](const nlohmann::json& value) { return value.is_object(); };
  if (formulae == document.end() || casks == document.end() || !formulae->is_array() ||
      !casks->is_array() || !std::ranges::all_of(*formulae, is_object) ||
      !std::ranges::all_of(*casks, is_object) || formulae->size() > max_package_count ||
      casks->size() > max_package_count - formulae->size()) {
    return std::unexpected(invalid);
  }
  const auto formula_count = static_cast<std::uint32_t>(formulae->size());
  const auto cask_count = static_cast<std::uint32_t>(casks->size());
  return HomebrewSample{formula_count + cask_count, formula_count, cask_count};
} catch (const InvalidHomebrewOutput&) {
  return std::unexpected(invalid);
} catch (const std::bad_alloc&) {
  return std::unexpected(ProbeError{ErrorCode::system_failure, ENOMEM});
}

std::string_view next_field(std::string_view& line) noexcept {
  constexpr std::string_view whitespace = " \t";
  const auto start = line.find_first_not_of(whitespace);
  if (start == std::string_view::npos) {
    line = {};
    return {};
  }
  line.remove_prefix(start);
  const auto end = std::min(line.find_first_of(whitespace), line.size());
  auto field = line;
  field.remove_suffix(field.size() - end);
  line.remove_prefix(field.size());
  return field;
}

bool visible_field(std::string_view field) noexcept {
  return !field.empty() &&
         std::ranges::all_of(field, [](unsigned char ch) { return ch >= 0x21 && ch <= 0x7e; });
}

Result<PacmanSample> parse_pacman(std::string_view output) noexcept {
  std::uint32_t count = 0;
  while (!output.empty()) {
    const auto end = std::min(output.find('\n'), output.size());
    auto line = output;
    line.remove_suffix(line.size() - end);
    if (line.size() > max_pacman_line || count == max_package_count) {
      return std::unexpected(invalid);
    }

    if (line.ends_with('\r') && end != output.size()) {
      line.remove_suffix(1);
    }
    const auto name = next_field(line);
    const auto current = next_field(line);
    const auto arrow = next_field(line);
    const auto available = next_field(line);
    if (!visible_field(name) || !visible_field(current) || arrow != "->" ||
        !visible_field(available) || !next_field(line).empty()) {
      return std::unexpected(invalid);
    }
    ++count;

    if (end == output.size()) {
      break;
    }
    output.remove_prefix(end + 1);
  }
  return PacmanSample{count};
}
} // namespace

Result<HomebrewSample> sample_homebrew(const std::string& executable,
                                       std::chrono::milliseconds timeout,
                                       const std::stop_token& stop) {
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

Result<PacmanSample> sample_pacman(const std::string& executable, std::chrono::milliseconds timeout,
                                   const std::stop_token& stop) {
  const std::array<std::string, 1> arguments{"--nocolor"};
  const auto command = run_provider(executable, arguments, timeout, stop, {});
  if (!command) {
    return std::unexpected(command.error());
  }
  if (command->exit_code == 2 && command->output.empty()) {
    return PacmanSample{0};
  }
  if (command->exit_code != 0) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, command->exit_code});
  }
  return parse_pacman(command->output);
}
} // namespace statwell
