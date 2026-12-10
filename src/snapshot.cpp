#include "snapshot.hpp"

#include "metric_fields.hpp"

#include <atomic>
#include <chrono>
#include <iomanip>
#include <locale>
#include <sstream>
#include <unistd.h>
#include <utility>

namespace statwell {
namespace {
constexpr std::array<std::int64_t, metric_count> default_max_ages_ms{6'000,   15'000, 15'000,
                                                                     180'000, 90'000, 6'000};

void write_metric(std::ostream &out, const SnapshotMetric &metric) {
  out << R"({"sequence":)" << metric.attempt.sequence << R"(,"sampled_at_unix_ms":)"
      << metric.attempt.sampled_at_unix_ms << R"(,"value_at_unix_ms":)" << metric.value_at_unix_ms
      << R"(,"max_age_ms":)" << metric.max_age_ms << R"(,"sample_duration_us":)"
      << metric.attempt.duration_us << R"(,"status":")"
      << (metric.attempt.sequence == 0 ? "unavailable"
          : metric.error               ? "error"
                                       : "ok")
      << R"(","refreshing":)" << metric.refreshing;

  if (metric.error) {
    out << R"(,"error":")" << error_name(metric.error->code) << R"(","native_code":)"
        << metric.error->native_code;
  }
  if (metric.value) {
    out << R"(,"value":{)";
    detail::JsonFields write{out};
    detail::value_fields(*metric.value, write);
    out << '}';
  }
  out << '}';
}
} // namespace

std::string snapshot_instance_id() {
  static std::atomic<std::uint64_t> invocation{0};
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::hex << ::getpid() << '-'
      << std::chrono::steady_clock::now().time_since_epoch().count() << '-'
      << invocation.fetch_add(1, std::memory_order_relaxed);
  return std::move(out).str();
}

Snapshot make_oneshot_snapshot(const SampleBatch &batch) {
  Snapshot snapshot{.instance_id = snapshot_instance_id(),
                    .sequence = 1,
                    .captured_at_unix_ms = batch.captured_at_unix_ms};
  for (std::size_t index = 0; index < metric_count; ++index) {
    snapshot.metrics[index].max_age_ms = default_max_ages_ms[index];
  }
  for (const auto &reading : batch.readings) {
    auto &metric = snapshot.metrics.at(metric_index(reading.metric));
    metric.attempt = reading.attempt;
    if (reading.value) {
      metric.value = *reading.value;
      metric.value_at_unix_ms = reading.attempt.sampled_at_unix_ms;
    } else {
      metric.error = reading.value.error();
    }
  }
  return snapshot;
}

std::string render_snapshot(const Snapshot &snapshot) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::fixed << std::setprecision(6) << std::boolalpha;
  out << R"({"schema_version":1,"instance_id":)" << std::quoted(snapshot.instance_id)
      << R"(,"sequence":)" << snapshot.sequence << R"(,"captured_at_unix_ms":)"
      << snapshot.captured_at_unix_ms << R"(,"metrics":{)";
  for (std::size_t index = 0; index < metric_count; ++index) {
    if (index != 0) {
      out << ',';
    }
    out << '"' << metric_name(static_cast<Metric>(index)) << R"(":)";
    write_metric(out, snapshot.metrics[index]);
  }
  out << "}}\n";
  return std::move(out).str();
}
} // namespace statwell
