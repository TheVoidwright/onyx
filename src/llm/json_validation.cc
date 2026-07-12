#include "onyx/llm/json_validation.h"

#include <fmt/format.h>

namespace onyx::llm {

std::expected<double, std::string> RequireNumber(const nlohmann::json& body, const char* key,
                                                 double min, double max) {
  if (not body.contains(key)) {
    return std::unexpected(fmt::format("missing required field '{}'", key));
  }
  const auto& field = body.at(key);
  if (not field.is_number()) {
    return std::unexpected(fmt::format("field '{}' must be a number", key));
  }
  const double value = field.get<double>();
  if (value < min or value > max) {
    return std::unexpected(
        fmt::format("field '{}' = {} is out of range [{}, {}]", key, value, min, max));
  }
  return value;
}

std::expected<std::string, std::string> RequireString(const nlohmann::json& body, const char* key) {
  if (not body.contains(key)) {
    return std::unexpected(fmt::format("missing required field '{}'", key));
  }
  const auto& field = body.at(key);
  if (not field.is_string()) {
    return std::unexpected(fmt::format("field '{}' must be a string", key));
  }
  return field.get<std::string>();
}

std::expected<std::vector<std::string>, std::string> RequireStringArray(const nlohmann::json& body,
                                                                        const char* key) {
  if (not body.contains(key)) {
    return std::unexpected(fmt::format("missing required field '{}'", key));
  }
  const auto& field = body.at(key);
  if (not field.is_array()) {
    return std::unexpected(fmt::format("field '{}' must be an array", key));
  }
  std::vector<std::string> values;
  values.reserve(field.size());
  for (size_t i = 0; i < field.size(); ++i) {
    if (not field[i].is_string()) {
      return std::unexpected(fmt::format("field '{}'[{}] must be a string", key, i));
    }
    values.push_back(field[i].get<std::string>());
  }
  return values;
}

}  // namespace onyx::llm
