#pragma once

#include <expected>
#include <string>

#include <nlohmann/json.hpp>

namespace onyx {

struct PromptRequest {
  std::string prompt;
  std::string expected_schema_hint;
};

struct LlmError {
  std::string message;
};

class LlmClient {
 public:
  virtual ~LlmClient() = default;

  virtual std::expected<nlohmann::json, LlmError> Complete(const PromptRequest& req) = 0;
};

}  // namespace onyx
