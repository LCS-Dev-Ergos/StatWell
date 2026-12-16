//===------------------------------------------------------------------------------------------===//
/**
 * @file src/cli/main.cpp
 * @brief Dispatches CLI commands and handles shared snapshot and refresh requests.
 */
//===------------------------------------------------------------------------------------------===//

#include "daemon/daemon.hpp"
#include "daemon/provider_refresh.hpp"
#include "protocol/snapshot_store.hpp"
#include "sample_cli.hpp"
#include "statwell/sample.hpp"
#include "watch.hpp"

#include <array>
#include <chrono>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
int invalid_arguments() {
  std::cerr << "statwell: invalid arguments (see --help)\n";
  return 2;
}

int run_service(int argc, char** argv, bool daemon) {
  statwell::SampleOptions options;
  std::string runtime_directory;
  auto cadences = statwell::default_cadences;
  statwell::PackageDaemonOptions packages;
  std::array<bool, statwell::package_providers.size()> provider_cadence_overrides{};
  bool cached_only = false;
  int index = 2;
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      statwell::cli::write_usage(std::cout);
      return statwell::cli::finish_output("help");
    }
    if (!daemon && option == "--cached-only") {
      cached_only = true;
      continue;
    }
    if (index == argc) {
      return invalid_arguments();
    }

    const std::string_view value = argv[index++];
    if (option == "--cadence") {
      if (statwell::configure_cadence(value, cadences)) {
        continue;
      }
      const auto separator = value.find('=');
      if (separator == std::string_view::npos) {
        return invalid_arguments();
      }
      const auto provider = statwell::parse_package_provider(value.substr(0, separator));
      const auto cadence = statwell::cli::parse_duration(
          value.substr(separator + 1), {std::chrono::milliseconds(100), std::chrono::hours(1)});
      if (!provider || !cadence) {
        return invalid_arguments();
      }
      const auto slot = statwell::provider_index(*provider);
      packages.cadences[slot] = *cadence;
      provider_cadence_overrides[slot] = true;
    } else if (option == "--provider") {
      const auto provider = statwell::parse_package_provider(value);
      if (!provider) {
        return invalid_arguments();
      }
      packages.enabled[statwell::provider_index(*provider)] = true;
    } else if (option == "--homebrew-bin" || option == "--checkupdates-bin") {
      if (!value.starts_with('/')) {
        return invalid_arguments();
      }
      (option == "--homebrew-bin" ? packages.homebrew_bin : packages.pacman_bin) = value;
    } else if (option == "--package-timeout-ms") {
      const auto timeout = statwell::cli::parse_duration(
          value, {statwell::min_package_timeout, statwell::max_package_timeout});
      if (!timeout) {
        return invalid_arguments();
      }
      packages.timeout = *timeout;
    } else if (option == "--runtime-dir") {
      if (value.empty()) {
        return invalid_arguments();
      }
      runtime_directory = value;
    } else if (option == "--disk-path") {
      options.disk_path = value;
    } else if (option == "--interface") {
      options.interface_name = value;
    } else {
      return invalid_arguments();
    }
  }

  for (const auto provider : statwell::package_providers) {
    const auto slot = statwell::provider_index(provider);
    if (provider_cadence_overrides[slot] && !packages.enabled[slot]) {
      return invalid_arguments();
    }
  }
  if (daemon) {
    try {
      statwell::run_daemon({.probes = options,
                            .runtime_directory = runtime_directory,
                            .cadences = cadences,
                            .packages = packages});
      return 0;
    } catch (const std::exception& error) {
      std::cerr << "statwell: daemon failed: " << error.what() << '\n';
      return 1;
    }
  }

  std::optional<statwell::CachedSnapshot> cached;
  try {
    cached = statwell::read_cached_snapshot(runtime_directory);
  } catch (const std::runtime_error& error) {
    std::cerr << "statwell: cannot read snapshot cache: " << error.what() << '\n';
    return 3;
  }
  if (cached) {
    std::cout << cached->content;
  } else if (cached_only) {
    return 1;
  } else {
    options.selected.fill(true);
    std::cout << statwell::cli::direct_snapshot(options, cadences, packages);
  }
  return statwell::cli::finish_output("snapshot");
}
int run_refresh(int argc, char** argv) {
  std::optional<statwell::PackageProvider> provider;
  std::string_view runtime_directory;
  int index = 2;
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      statwell::cli::write_usage(std::cout);
      return statwell::cli::finish_output("help");
    }
    if (index == argc) {
      return invalid_arguments();
    }

    const std::string_view value = argv[index++];
    if (option == "--provider") {
      const auto requested = statwell::parse_package_provider(value);
      if (!requested || (provider && provider != requested)) {
        return invalid_arguments();
      }
      provider = requested;
    } else if (option == "--runtime-dir" && !value.empty()) {
      runtime_directory = value;
    } else {
      return invalid_arguments();
    }
  }
  if (!provider) {
    return invalid_arguments();
  }
  try {
    statwell::request_provider_refresh(runtime_directory, *provider);
  } catch (const std::runtime_error& error) {
    std::cerr << "statwell: cannot queue refresh: " << error.what() << '\n';
    return 1;
  }
  return 0;
}

} // namespace

int main(int argc, char** argv) try {
  if (argc > 1) {
    const std::string_view command = argv[1];
    if (command == "watch") {
      return statwell::cli::run_watch_command(argc, argv);
    }
    if (command == "refresh") {
      return run_refresh(argc, argv);
    }
    if (command == "daemon" || command == "snapshot") {
      return run_service(argc, argv, command == "daemon");
    }
  }

  if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h")) {
    statwell::cli::write_usage(std::cout);
    return statwell::cli::finish_output("help");
  }
  return statwell::cli::run_sample_cli(argc, argv);
} catch (const std::exception&) {
  std::cerr << "statwell: sampling failed\n";
  return 1;
}
