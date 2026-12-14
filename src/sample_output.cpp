#include "sample_output.hpp"

#include "metric_fields.hpp"

#include <iomanip>
#include <ostream>
#include <string_view>
#include <utility>

namespace statwell::cli {
namespace {
using detail::value_fields;
template <class Write> void value_fields(const HomebrewSample &sample, Write &write) {
  write("total", sample.total);
  write("formulae", sample.formulae);
  write("casks", sample.casks);
}

template <class Value, class Write> void reading_fields(const Result<Value> &result, Write &write) {
  if (result) {
    write("status", std::string_view{"ok"});
    value_fields(*result, write);
  } else {
    write("status", std::string_view{"error"});
    write("error", error_name(result.error().code));
    write("native_code", result.error().native_code);
  }
}

} // namespace

void write_json(std::ostream &out, const SampleBatch &batch, const HomebrewReading &homebrew) {
  out << std::fixed << std::setprecision(6) << std::boolalpha;
  out << R"({"schema_version":1,"captured_at_unix_ms":)" << batch.captured_at_unix_ms
      << R"(,"metrics":{)";

  bool first_metric = true;
  const auto write_reading = [&](std::string_view name, const auto &result) {
    if (!std::exchange(first_metric, false)) {
      out << ',';
    }
    out << '"' << name << R"(":{)";
    detail::JsonFields write{out};
    reading_fields(result, write);
    out << '}';
  };
  for (const auto &reading : batch.readings) {
    write_reading(metric_name(reading.metric), reading.value);
  }
  if (homebrew) {
    write_reading("homebrew", *homebrew);
  }
  out << "}}" << '\n';
}
void write_kv(std::ostream &out, const SampleBatch &batch, const HomebrewReading &homebrew) {
  out << std::fixed << std::setprecision(6) << std::boolalpha;
  out << "schema.version=1\ncaptured_at_unix_ms=" << batch.captured_at_unix_ms << '\n';
  const auto write_reading = [&](std::string_view name, const auto &result) {
    const auto write = [&](std::string_view key, const auto &value) {
      out << name << '.' << key << '=' << value << '\n';
    };
    reading_fields(result, write);
  };
  for (const auto &reading : batch.readings) {
    write_reading(metric_name(reading.metric), reading.value);
  }
  if (homebrew) {
    write_reading("homebrew", *homebrew);
  }
}
} // namespace statwell::cli
