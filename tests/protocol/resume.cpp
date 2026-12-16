//===------------------------------------------------------------------------------------------===//
/**
 * @file tests/protocol/resume.cpp
 * @brief Checks wake detection across ordinary pauses and missing clock readings.
 */
//===------------------------------------------------------------------------------------------===//

#include "protocol/resume.hpp"

#include <cstdlib>
#include <iostream>

int main() {
  using namespace std::chrono_literals;
  statwell::detail::ResumeDetector detector;
  if (!statwell::detail::sleep_offset()) {
    std::cerr << "System sleep clocks unavailable\n";
    return EXIT_FAILURE;
  }
  if (detector.resumed(std::nullopt) || detector.resumed(2h) || detector.resumed(2h) ||
      detector.resumed(2h + 5ms) || detector.resumed(2h) || detector.resumed(std::nullopt) ||
      !detector.resumed(2h + 100ms) || detector.resumed(2h + 100ms) || !detector.resumed(7h) ||
      detector.resumed(7h)) {
    std::cerr << "Expected exactly one notification per sleep interval\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
