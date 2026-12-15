//===------------------------------------------------------------------------------------------===//
/**
 * @file src/core/sample_sources.hpp
 * @brief Declares injectable probes and clocks for one-shot metric sampling.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/sample.hpp"

namespace statwell::detail {
// Probe and clock inputs for the one-shot sampler. Measurement time records durations
// and rate intervals. Capture time supplies Unix timestamps for attempts and batches.
struct SampleSources {
  Result<CpuTicks> (*read_cpu)() noexcept;
  Result<MemorySample> (*read_memory)() noexcept;
  Result<LoadSample> (*read_load)() noexcept;
  Result<DiskSample> (*read_disk)(const std::string&) noexcept;
  Result<BatterySample> (*read_battery)() noexcept;
  Result<NetworkCounters> (*read_network)(std::string_view) noexcept;
  void (*wait)(std::chrono::milliseconds);
  std::chrono::steady_clock::time_point (*measurement_time)() noexcept;
  std::chrono::system_clock::time_point (*capture_time)() noexcept;
};

[[nodiscard]] SampleBatch sample_with_sources(const SampleOptions& options,
                                              const SampleSources& sources);
} // namespace statwell::detail
