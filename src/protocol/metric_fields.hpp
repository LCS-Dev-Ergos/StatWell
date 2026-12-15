//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/metric_fields.hpp
 * @brief Maps typed metric values to named fields for serializers and events.
 */
//===------------------------------------------------------------------------------------------===//

#pragma once

#include "statwell/sample.hpp"

#include <ostream>
#include <string_view>
#include <utility>
#include <variant>

namespace statwell::detail {
template <class Write> void fields(const CpuSample& cpu, Write& write) {
  write("user_percent", cpu.user_percent);
  write("system_percent", cpu.system_percent);
  write("total_percent", cpu.total_percent);
}

template <class Write> void fields(const MemorySample& memory, Write& write) {
  write("total_bytes", memory.total_bytes);
  write("used_bytes", memory.used_bytes);
  write("available_bytes", memory.available_bytes);
  write("pressure", pressure_name(memory.pressure));
}

template <class Write> void fields(const LoadSample& load, Write& write) {
  write("one_minute", load.one_minute);
  write("five_minutes", load.five_minutes);
  write("fifteen_minutes", load.fifteen_minutes);
}

template <class Write> void fields(const DiskSample& disk, Write& write) {
  write("total_bytes", disk.total_bytes);
  write("available_bytes", disk.available_bytes);
}

template <class Write> void fields(const BatterySample& battery, Write& write) {
  write("percent", static_cast<unsigned int>(battery.percent));
  write("charging", battery.charging);
  write("external_power", battery.external_power);
}

template <class Write> void fields(const NetworkSample& network, Write& write) {
  write("download_bytes_per_second", network.download_bytes_per_second);
  write("upload_bytes_per_second", network.upload_bytes_per_second);
}

template <class Write> void value_fields(const MetricValue& value, Write& write) {
  std::visit([&write](const auto& sample) { fields(sample, write); }, value);
}

template <class T> void write_json_value(std::ostream& out, const T& value) { out << value; }

inline void write_json_value(std::ostream& out, std::string_view value) {
  out << '"' << value << '"';
}

struct JsonFields {
  std::ostream& out;
  bool first{true};

  template <class T> void operator()(std::string_view key, const T& value) {
    if (!std::exchange(first, false)) {
      out << ',';
    }
    out << '"' << key << R"(":)";
    write_json_value(out, value);
  }
};
} // namespace statwell::detail
