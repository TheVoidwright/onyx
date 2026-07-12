#pragma once

#include <expected>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// Hand-rolled field/type validation for the two fixed Stage-2/3 LLM response
// schemas. A JSON-schema-validator dependency is not justified for two
// schemas; each helper produces a precise, human-readable error message
// naming the offending field.
namespace onyx::llm {

std::expected<double, std::string> RequireNumber(const nlohmann::json& body, const char* key,
                                                 double min, double max);

std::expected<std::string, std::string> RequireString(const nlohmann::json& body, const char* key);

std::expected<std::vector<std::string>, std::string> RequireStringArray(const nlohmann::json& body,
                                                                        const char* key);

}  // namespace onyx::llm
