#pragma once

#include <string>
#include <string_view>

#include "onyx/llm/llm_client.h"

namespace onyx::llm {

// Strips a single leading/trailing ```json or ``` fence (and surrounding
// whitespace) from text, if present. Exposed for unit testing; the model is
// instructed to emit raw JSON, but fencing is stripped defensively.
std::string StripJsonFences(std::string_view text);

// Parses the stdout of `claude -p --output-format json`: extracts the
// envelope's `result` field and parses it (after fence-stripping) as JSON.
// Exposed for unit testing on literal strings, without invoking a subprocess.
std::expected<nlohmann::json, LlmError> ParseCliOutput(std::string_view raw_output);

// LlmClient backed by the `claude` CLI: writes the prompt to a secure temp
// file, runs `claude -p --output-format json < promptfile` via popen, and
// parses the envelope JSON's `result` field as the model's JSON response.
// No retry: retry policy lives in the pipeline layer.
class ClaudeCliClient : public LlmClient {
 public:
  explicit ClaudeCliClient(std::string cli_command = "claude");

  std::expected<nlohmann::json, LlmError> Complete(const PromptRequest& req) override;

 private:
  std::string cli_command_;
};

}  // namespace onyx::llm
