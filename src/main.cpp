#include "daemon.hpp"
#include "sample_cli.hpp"
#include "snapshot.hpp"
#include "snapshot_store.hpp"
#include "statwell/sample.hpp"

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

int run_service(int argc, char **argv, bool daemon) {
  statwell::SampleOptions options;
  std::string runtime_directory;
  auto cadences = statwell::default_cadences;
  bool cached_only = false;
  int index = 2;
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      statwell::cli::write_usage(std::cout);
      return 0;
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
      if (!statwell::configure_cadence(value, cadences)) {
        return invalid_arguments();
      }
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

  if (daemon) {
    try {
      statwell::run_daemon(
          {.probes = options, .runtime_directory = runtime_directory, .cadences = cadences});
      return 0;
    } catch (const std::exception &error) {
      std::cerr << "statwell: daemon failed: " << error.what() << '\n';
      return 1;
    }
  }

  std::optional<statwell::CachedSnapshot> cached;
  try {
    cached = statwell::read_cached_snapshot(runtime_directory);
  } catch (const std::runtime_error &error) {
    std::cerr << "statwell: cannot read snapshot cache: " << error.what() << '\n';
    return 3;
  }
  if (cached) {
    std::cout << cached->content;
  } else if (cached_only) {
    return 1;
  } else {
    options.selected.fill(true);
    std::cout << statwell::render_snapshot(
        statwell::make_oneshot_snapshot(statwell::sample(options), cadences));
  }
  if (!std::cout.flush()) {
    std::cerr << "statwell: cannot write snapshot\n";
    return 1;
  }
  return 0;
}
} // namespace

int main(int argc, char **argv) try {
  if (argc > 1) {
    const std::string_view command = argv[1];
    if (command == "daemon" || command == "snapshot") {
      return run_service(argc, argv, command == "daemon");
    }
  }

  if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h")) {
    statwell::cli::write_usage(std::cout);
    return 0;
  }
  return statwell::cli::run_sample_cli(argc, argv);
} catch (const std::exception &) {
  std::cerr << "statwell: sampling failed\n";
  return 1;
}
