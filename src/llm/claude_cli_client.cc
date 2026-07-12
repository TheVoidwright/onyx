#include "onyx/llm/claude_cli_client.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <vector>

#include <fmt/format.h>
#include <sys/wait.h>
#include <unistd.h>

namespace onyx::llm {

namespace {

std::string_view TrimWhitespace(std::string_view text) {
  const auto begin = text.find_first_not_of(" \t\r\n");
  if (begin == std::string_view::npos) {
    return {};
  }
  const auto end = text.find_last_not_of(" \t\r\n");
  return text.substr(begin, end - begin + 1);
}

// RAII guard removing the temp prompt file regardless of how Complete()
// returns.
class TempFileGuard {
 public:
  explicit TempFileGuard(std::filesystem::path path) : path_(std::move(path)) {}
  ~TempFileGuard() {
    std::error_code ec;
    std::filesystem::remove(path_, ec);
  }
  TempFileGuard(const TempFileGuard&) = delete;
  TempFileGuard& operator=(const TempFileGuard&) = delete;

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

std::expected<std::filesystem::path, LlmError> WritePromptToTempFile(const std::string& prompt) {
  const std::string pattern =
      (std::filesystem::temp_directory_path() / "onyx_prompt_XXXXXX").string();
  std::vector<char> buffer(pattern.begin(), pattern.end());
  buffer.push_back('\0');

  const int fd = mkstemp(buffer.data());
  if (fd == -1) {
    return std::unexpected(LlmError{"failed to create temp file for prompt"});
  }
  std::filesystem::path temp_path(buffer.data());

  const ssize_t written = write(fd, prompt.data(), prompt.size());
  close(fd);
  if (written < 0 or static_cast<size_t>(written) != prompt.size()) {
    std::error_code ec;
    std::filesystem::remove(temp_path, ec);
    return std::unexpected(LlmError{"failed to write prompt to temp file"});
  }
  return temp_path;
}

}  // namespace

std::string StripJsonFences(std::string_view text) {
  std::string_view trimmed = TrimWhitespace(text);
  if (trimmed.starts_with("```")) {
    const size_t newline = trimmed.find('\n');
    trimmed = newline != std::string_view::npos ? trimmed.substr(newline + 1) : trimmed.substr(3);
  }
  if (trimmed.ends_with("```")) {
    trimmed = trimmed.substr(0, trimmed.size() - 3);
  }
  return std::string(TrimWhitespace(trimmed));
}

std::expected<nlohmann::json, LlmError> ParseCliOutput(std::string_view raw_output) {
  nlohmann::json envelope;
  try {
    envelope = nlohmann::json::parse(raw_output);
  } catch (const nlohmann::json::exception& e) {
    return std::unexpected(
        LlmError{fmt::format("failed to parse claude CLI envelope: {}", e.what())});
  }

  if (not envelope.contains("result") or not envelope.at("result").is_string()) {
    return std::unexpected(LlmError{"claude CLI envelope missing string 'result' field"});
  }

  const std::string stripped = StripJsonFences(envelope.at("result").get<std::string>());
  try {
    return nlohmann::json::parse(stripped);
  } catch (const nlohmann::json::exception& e) {
    return std::unexpected(
        LlmError{fmt::format("failed to parse claude CLI result JSON: {}", e.what())});
  }
}

ClaudeCliClient::ClaudeCliClient(std::string cli_command) : cli_command_(std::move(cli_command)) {}

std::expected<nlohmann::json, LlmError> ClaudeCliClient::Complete(const PromptRequest& req) {
  const auto temp_file = WritePromptToTempFile(req.prompt);
  if (not temp_file.has_value()) {
    return std::unexpected(temp_file.error());
  }
  const TempFileGuard guard(*temp_file);

  const std::string command =
      fmt::format("{} -p --output-format json < {}", cli_command_, guard.path().string());

  FILE* pipe = popen(command.c_str(), "r");  // NOLINT(bugprone-command-processor)
  if (pipe == nullptr) {
    return std::unexpected(LlmError{"failed to start claude CLI subprocess"});
  }

  std::string output;
  std::array<char, 4096> buffer{};
  size_t bytes_read = 0;
  while ((bytes_read = fread(buffer.data(), 1, buffer.size(), pipe)) > 0) {
    output.append(buffer.data(), bytes_read);
  }

  const int status = pclose(pipe);
  if (status == -1 or not WIFEXITED(status) or WEXITSTATUS(status) != 0) {
    return std::unexpected(
        LlmError{fmt::format("claude CLI exited abnormally (status {})", status)});
  }

  return ParseCliOutput(output);
}

}  // namespace onyx::llm
