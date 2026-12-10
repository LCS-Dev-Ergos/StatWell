#include "sample_output.hpp"

#include "metric_fields.hpp"

#include <iomanip>
#include <ostream>
#include <string_view>
#include <utility>

namespace statwell::cli {
namespace {
template <class Write> void reading_fields(const Result<MetricValue> &result, Write &write) {
  if (result) {
    write("status", std::string_view{"ok"});
    detail::value_fields(*result, write);
  } else {
    write("status", std::string_view{"error"});
    write("error", error_name(result.error().code));
    write("native_code", result.error().native_code);
  }
}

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
    detail::JsonFields write{out};
    reading_fields(reading.value, write);
    out << '}';
  }
  out << "}}" << '\n';
}
void write_kv(std::ostream &out, const SampleBatch &batch) {
  out << std::fixed << std::setprecision(6) << std::boolalpha;
  out << "schema.version=1\ncaptured_at_unix_ms=" << batch.captured_at_unix_ms << '\n';
  for (const auto &reading : batch.readings) {
    const auto name = metric_name(reading.metric);
    const auto write = [&](std::string_view key, const auto &value) {
      out << name << '.' << key << '=' << value << '\n';
    };
    reading_fields(reading.value, write);
  }
}
} // namespace statwell::cli
