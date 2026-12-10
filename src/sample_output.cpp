#include "sample_output.hpp"

#include "statwell/sample.hpp"

#include <iomanip>
#include <ostream>
#include <string_view>
#include <utility>
#include <variant>

namespace statwell::cli {
namespace {
template <class Write> void fields(const CpuSample &cpu, const Write &write) {
  write("user_percent", cpu.user_percent);
  write("system_percent", cpu.system_percent);
  write("total_percent", cpu.total_percent);
}

template <class Write> void fields(const MemorySample &memory, const Write &write) {
  write("total_bytes", memory.total_bytes);
  write("used_bytes", memory.used_bytes);
  write("available_bytes", memory.available_bytes);
  write("pressure", pressure_name(memory.pressure));
}

template <class Write> void fields(const LoadSample &load, const Write &write) {
  write("one_minute", load.one_minute);
  write("five_minutes", load.five_minutes);
  write("fifteen_minutes", load.fifteen_minutes);
}

template <class Write> void fields(const DiskSample &disk, const Write &write) {
  write("total_bytes", disk.total_bytes);
  write("available_bytes", disk.available_bytes);
}

template <class Write> void fields(const BatterySample &battery, const Write &write) {
  write("percent", static_cast<unsigned int>(battery.percent));
  write("charging", battery.charging);
  write("external_power", battery.external_power);
}

template <class Write> void fields(const NetworkSample &network, const Write &write) {
  write("download_bytes_per_second", network.download_bytes_per_second);
  write("upload_bytes_per_second", network.upload_bytes_per_second);
}

template <class Write> void reading_fields(const Result<MetricValue> &result, const Write &write) {
  if (result) {
    write("status", std::string_view{"ok"});
    std::visit([&write](const auto &value) { fields(value, write); }, *result);
  } else {
    write("status", std::string_view{"error"});
    write("error", error_name(result.error().code));
    write("native_code", result.error().native_code);
  }
}

template <class T> void write_json_value(std::ostream &out, const T &value) { out << value; }

void write_json_value(std::ostream &out, std::string_view value) { out << '"' << value << '"'; }
} // namespace

void write_json(std::ostream &out, const SampleBatch &batch) {
  out << std::fixed << std::setprecision(6) << std::boolalpha;
  out << R"({"schema_version":1,"captured_at_unix_ms":)" << batch.captured_at_unix_ms
      << R"(,"metrics":{)";

  bool first_metric = true;
  for (const auto &reading : batch.readings) {
    if (!std::exchange(first_metric, false)) {
      out << ',';
    }
    out << '"' << metric_name(reading.metric) << R"(":{)";
    bool first_field = true;
    reading_fields(reading.value, [&](std::string_view key, const auto &value) {
      if (!std::exchange(first_field, false)) {
        out << ',';
      }
      out << '"' << key << R"(":)";
      write_json_value(out, value);
    });
    out << '}';
  }
  out << "}}" << '\n';
}
void write_kv(std::ostream &out, const SampleBatch &batch) {
  out << std::fixed << std::setprecision(6) << std::boolalpha;
  out << "schema.version=1\ncaptured_at_unix_ms=" << batch.captured_at_unix_ms << '\n';
  for (const auto &reading : batch.readings) {
    const auto name = metric_name(reading.metric);
    reading_fields(reading.value, [&](std::string_view key, const auto &value) {
      out << name << '.' << key << '=' << value << '\n';
    });
  }
}
} // namespace statwell::cli
