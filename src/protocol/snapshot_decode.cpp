//===------------------------------------------------------------------------------------------===//
/**
 * @file src/protocol/snapshot_decode.cpp
 * @brief Decodes cached snapshot JSON and validates its schema and resource limits.
 */
//===------------------------------------------------------------------------------------------===//

#include "snapshot_decode.hpp"

#include <array>
#include <cmath>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

namespace statwell {
namespace {
using Json = nlohmann::json;

constexpr std::size_t max_depth = 32;
constexpr std::unexpected invalid{ProbeError{ErrorCode::invalid_input}};

bool within_limits(std::string_view document) noexcept {
  if (document.empty() || document.size() > snapshot_max_bytes) {
    return false;
  }

  std::size_t depth = 0;
  bool in_string = false;
  bool escaped = false;
  for (const char character : document) {
    if (character == '\0') {
      return false;
    }
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (character == '\\') {
        escaped = true;
      } else if (character == '"') {
        in_string = false;
      }
    } else if (character == '"') {
      in_string = true;
    } else if (character == '{' || character == '[') {
      if (++depth > max_depth) {
        return false;
      }
    } else if (character == '}' || character == ']') {
      if (depth == 0) {
        return false;
      }
      --depth;
    }
  }
  return depth == 0 && !in_string;
}

Json parse_document(std::string_view document) {
  std::array<std::set<std::string>, max_depth + 1> keys;
  bool duplicate = false;
  auto result = Json::parse(
      document,
      [&](int depth, Json::parse_event_t event, Json& parsed) {
        const auto level = static_cast<std::size_t>(depth);
        if (event == Json::parse_event_t::object_start) {
          keys.at(level + 1).clear();
        } else if (event == Json::parse_event_t::key) {
          const auto& key = parsed.get_ref<const std::string&>();
          duplicate |= !keys.at(level).insert(key).second;
        }
        return true;
      },
      false);
  if (duplicate) {
    return Json(Json::value_t::discarded);
  }
  return result;
}

const Json* field(const Json& object, std::string_view key) {
  const auto found = object.find(key);
  return found == object.end() ? nullptr : &*found;
}

template <class Integer> std::optional<Integer> integer(const Json* node) noexcept {
  if (node == nullptr) {
    return std::nullopt;
  }

  // nlohmann classifies unsigned numbers as integers too. Check their type first.
  if (node->is_number_unsigned()) {
    const auto value = *node->get_ptr<const Json::number_unsigned_t*>();
    if (std::in_range<Integer>(value)) {
      return static_cast<Integer>(value);
    }
    return std::nullopt;
  }
  const auto* value = node->get_ptr<const Json::number_integer_t*>();
  if (value != nullptr && std::in_range<Integer>(*value)) {
    return static_cast<Integer>(*value);
  }
  return std::nullopt;
}

template <class Integer> std::optional<Integer> integer(const Json& object, std::string_view key) {
  return integer<Integer>(field(object, key));
}

std::optional<double> nonnegative_number(const Json& object, std::string_view key) {
  const auto* node = field(object, key);
  if (node == nullptr || !node->is_number()) {
    return std::nullopt;
  }
  const auto value = node->get<double>();
  if (!std::isfinite(value) || value < 0) {
    return std::nullopt;
  }
  return value;
}

const bool* boolean(const Json* node) noexcept {
  return node == nullptr ? nullptr : node->get_ptr<const Json::boolean_t*>();
}

const std::string* string_field(const Json& object, std::string_view key) {
  const auto* node = field(object, key);
  return node == nullptr ? nullptr : node->get_ptr<const Json::string_t*>();
}

bool valid_instance_id(std::string_view value) noexcept {
  if (value.empty()) {
    return false;
  }
  for (const unsigned char character : value) {
    if (character < 0x20 || character == 0x7f) {
      return false;
    }
  }
  return true;
}

std::optional<ErrorCode> decode_error(const Json& object) {
  const auto* name = string_field(object, "error");
  if (name != nullptr) {
    for (const auto code : {ErrorCode::unavailable, ErrorCode::unsupported,
                            ErrorCode::invalid_input, ErrorCode::system_failure}) {
      if (*name == error_name(code)) {
        return code;
      }
    }
  }
  return std::nullopt;
}

std::optional<Pressure> decode_pressure(const Json& object) {
  const auto* name = string_field(object, "pressure");
  if (name != nullptr) {
    for (const auto pressure :
         {Pressure::unknown, Pressure::normal, Pressure::warning, Pressure::critical}) {
      if (*name == pressure_name(pressure)) {
        return pressure;
      }
    }
  }
  return std::nullopt;
}

std::optional<MetricValue> decode_system_value(Metric metric, const Json& value) {
  // The numeric checks here are value-specific, so absent fields never become zero.
  switch (metric) {
  case Metric::cpu: {
    const auto user = nonnegative_number(value, "user_percent");
    const auto system = nonnegative_number(value, "system_percent");
    const auto total = nonnegative_number(value, "total_percent");
    if (user && system && total && *user <= 100 && *system <= 100 && *total <= 100) {
      return CpuSample{*user, *system, *total};
    }
    break;
  }
  case Metric::memory: {
    const auto total = integer<std::uint64_t>(value, "total_bytes");
    const auto used = integer<std::uint64_t>(value, "used_bytes");
    const auto available = integer<std::uint64_t>(value, "available_bytes");
    const auto pressure = decode_pressure(value);
    if (total && used && available && pressure && *total > 0 && *used <= *total &&
        *available == *total - *used) {
      return MemorySample{*total, *used, *available, *pressure};
    }
    break;
  }
  case Metric::load: {
    const auto one = nonnegative_number(value, "one_minute");
    const auto five = nonnegative_number(value, "five_minutes");
    const auto fifteen = nonnegative_number(value, "fifteen_minutes");
    if (one && five && fifteen) {
      return LoadSample{*one, *five, *fifteen};
    }
    break;
  }
  case Metric::disk: {
    const auto total = integer<std::uint64_t>(value, "total_bytes");
    const auto available = integer<std::uint64_t>(value, "available_bytes");
    if (total && available && *total > 0 && *available <= *total) {
      return DiskSample{*total, *available};
    }
    break;
  }
  case Metric::battery: {
    const auto percent = integer<std::uint8_t>(value, "percent");
    const auto* charging = boolean(field(value, "charging"));
    const auto* external = boolean(field(value, "external_power"));
    if (percent && *percent <= 100 && charging != nullptr && external != nullptr) {
      return BatterySample{*percent, *charging, *external};
    }
    break;
  }
  case Metric::network: {
    const auto download = nonnegative_number(value, "download_bytes_per_second");
    const auto upload = nonnegative_number(value, "upload_bytes_per_second");
    if (download && upload) {
      return NetworkSample{*download, *upload};
    }
    break;
  }
  case Metric::count:
    break;
  }
  return std::nullopt;
}

std::optional<PackageCounts> decode_package_value(std::string_view name, const Json& value) {
  const auto total = integer<std::uint32_t>(value, "total");
  if (!total) {
    return std::nullopt;
  }
  PackageCounts counts{*total, std::nullopt};
  if (name != "homebrew") {
    return counts;
  }

  const auto* formulae = field(value, "formulae");
  const auto* casks = field(value, "casks");
  if (formulae == nullptr && casks == nullptr) {
    return counts;
  }
  const auto formula_count = integer<std::uint32_t>(formulae);
  const auto cask_count = integer<std::uint32_t>(casks);
  if (!formula_count || !cask_count || *formula_count > *total ||
      *cask_count != *total - *formula_count) {
    return std::nullopt;
  }
  counts.breakdown = PackageCounts::Breakdown{*formula_count, *cask_count};
  return counts;
}

std::optional<SnapshotValue> decode_value(std::string_view name, const Json& value) {
  if (!value.is_object()) {
    return std::nullopt;
  }
  if (const auto metric = parse_metric(name)) {
    return decode_system_value(*metric, value).transform([](const MetricValue& sample) {
      return SnapshotValue{sample};
    });
  }
  return decode_package_value(name, value).transform([](const PackageCounts& counts) {
    return SnapshotValue{counts};
  });
}

std::optional<DecodedSnapshotMetric> decode_metric(std::string_view name, const Json& record) {
  if (!record.is_object()) {
    return std::nullopt;
  }

  const auto sequence = integer<std::uint64_t>(record, "sequence");
  const auto sampled_at = integer<std::int64_t>(record, "sampled_at_unix_ms");
  const auto value_at = integer<std::int64_t>(record, "value_at_unix_ms");
  const auto max_age = integer<std::int64_t>(record, "max_age_ms");
  const auto* duration_node = field(record, "sample_duration_us");
  const auto duration = duration_node == nullptr ? std::optional<std::int64_t>{0}
                                                 : integer<std::int64_t>(duration_node);
  const auto* refreshing_node = field(record, "refreshing");
  const auto* refreshing = boolean(refreshing_node);
  const auto* status = string_field(record, "status");
  if (!sequence || !sampled_at || !value_at || !max_age || !duration || status == nullptr ||
      *sampled_at < 0 || *value_at < 0 || *max_age <= 0 || *duration < 0 ||
      (refreshing_node != nullptr && refreshing == nullptr)) {
    return std::nullopt;
  }

  DecodedSnapshotMetric result{{*sequence, *sampled_at, *duration},  *value_at,    *max_age,
                               refreshing != nullptr && *refreshing, std::nullopt, std::nullopt};
  const auto* value_node = field(record, "value");
  const auto* native_node = field(record, "native_code");
  if ((value_node != nullptr) != (*value_at > 0)) {
    return std::nullopt;
  }

  if (*status == "error") {
    const auto code = decode_error(record);
    const auto native = native_node == nullptr ? std::optional{0} : integer<int>(native_node);
    if (!code || !native || *sequence == 0 || *sampled_at == 0 ||
        (value_node != nullptr && *sequence < 2)) {
      return std::nullopt;
    }
    result.error = ProbeError{*code, *native};
  } else {
    if (field(record, "error") != nullptr || native_node != nullptr) {
      return std::nullopt;
    }
    if (*status == "ok") {
      if (*sequence == 0 || value_node == nullptr || *value_at != *sampled_at) {
        return std::nullopt;
      }
    } else if (*status != "unavailable" || *sequence != 0 || *sampled_at != 0 ||
               value_node != nullptr) {
      return std::nullopt;
    }
  }

  if (value_node != nullptr) {
    result.value = decode_value(name, *value_node);
    if (!result.value) {
      return std::nullopt;
    }
  }
  return result;
}
} // namespace

Result<DecodedSnapshot> decode_snapshot(std::string_view document) {
  if (!within_limits(document)) {
    return invalid;
  }

  const auto parsed = parse_document(document);
  if (!parsed.is_object() || integer<unsigned int>(parsed, "schema_version") != 1) {
    return invalid;
  }

  const auto* instance_id = string_field(parsed, "instance_id");
  const auto sequence = integer<std::uint64_t>(parsed, "sequence");
  const auto captured_at = integer<std::int64_t>(parsed, "captured_at_unix_ms");
  const auto* records = field(parsed, "metrics");
  if (instance_id == nullptr || !valid_instance_id(*instance_id) || !sequence || *sequence == 0 ||
      !captured_at || *captured_at < 0 || records == nullptr || !records->is_object()) {
    return invalid;
  }

  DecodedSnapshot result{*instance_id, *sequence, *captured_at, {}};
  for (std::size_t index = 0; index < metric_count; ++index) {
    const auto name = metric_name(static_cast<Metric>(index));
    const auto* record = field(*records, name);
    if (record == nullptr) {
      return invalid;
    }
    const auto metric = decode_metric(name, *record);
    if (!metric) {
      return invalid;
    }
    result.metrics.emplace(std::string(name), *metric);
  }
  for (const std::string_view name : {"homebrew", "pacman"}) {
    const auto* record = field(*records, name);
    if (record != nullptr) {
      const auto metric = decode_metric(name, *record);
      if (!metric) {
        return invalid;
      }
      result.metrics.emplace(std::string(name), *metric);
    }
  }
  return result;
}
} // namespace statwell
