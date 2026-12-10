#include "statwell/load.hpp"

#include <chrono>
#include <iomanip>
#include <iostream>
#include <string_view>

int main(int argc, char **argv) {
  constexpr std::string_view usage = "Usage: statwell [sample] [--metric load] [--format json]\n";
  int index = 1;
  if (index < argc && std::string_view(argv[index]) == "sample") {
    ++index;
  }
  while (index < argc) {
    const std::string_view option = argv[index++];
    if (option == "--help" || option == "-h") {
      std::cout << usage;
      return 0;
    }
    if (index == argc) {
      std::cerr << usage;
      return 2;
    }
    const std::string_view value = argv[index++];
    if (!((option == "--metric" && value == "load") || (option == "--format" && value == "json"))) {
      std::cerr << usage;
      return 2;
    }
  }
  const auto load = statwell::sample_load();
  const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  std::cout << "{\"schema_version\":1,\"captured_at_unix_ms\":" << timestamp.count()
            << ",\"metrics\":{\"load\":{";
  if (!load) {
    std::cout << "\"status\":\"error\",\"error\":\"" << statwell::error_name(load.error().code)
              << "\",\"native_code\":" << load.error().native_code << "}}}\n";
    return 1;
  }
  std::cout << std::fixed << std::setprecision(6)
            << "\"status\":\"ok\",\"one_minute\":" << load->one_minute
            << ",\"five_minutes\":" << load->five_minutes
            << ",\"fifteen_minutes\":" << load->fifteen_minutes << "}}}\n";
  return 0;
}
