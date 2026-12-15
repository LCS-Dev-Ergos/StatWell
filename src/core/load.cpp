//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/load.cpp
 * @brief Reads and validates one-, five- and fifteen-minute native load averages.
 */
//===------------------------------------------------------------------------------------------===//

#include "statwell/load.hpp"

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>

namespace statwell {
Result<LoadSample> sample_load() noexcept {
  std::array<double, 3> averages{};
  errno = 0;
  if (::getloadavg(averages.data(), 3) != 3) {
    return std::unexpected(ProbeError{ErrorCode::system_failure, errno});
  }
  for (const double average : averages) {
    if (!std::isfinite(average) || average < 0) {
      return std::unexpected(ProbeError{ErrorCode::invalid_input});
    }
  }
  return LoadSample{averages[0], averages[1], averages[2]};
}
} // namespace statwell
