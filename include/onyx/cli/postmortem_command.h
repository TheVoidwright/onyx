#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "onyx/domain/date.h"
#include "onyx/pipeline/agent_gateway.h"

// Post-mortem CLI command logic, split out from main.cpp so it can be
// exercised in tests against a FakeAgentGateway (or an in-process fake
// AgentService) without spawning the sidecar or touching the store's UDS
// wiring. main.cpp owns the Store/StartServer/SidecarProcess setup and calls
// ExecutePostMortem with an already-constructed AgentGateway.
namespace onyx::cli {

// Report filename: onyx_postmortem_<as_of ISO>[_run<id>].md
std::filesystem::path PostMortemReportFilename(const Date& as_of, std::optional<int64_t> run_id);

// Renders lessons as a compact list: "- [category] (confidence NN%) finding"
std::string FormatLessons(const std::vector<pipeline::LessonData>& lessons);

struct PostMortemCommandResult {
  pipeline::PostMortemResultData result;
  std::filesystem::path report_path;
};

// Runs RunPostMortem via `agent` and writes report_md to `reports_dir`
// (created if missing) under PostMortemReportFilename(as_of, run_id).
std::expected<PostMortemCommandResult, std::string> ExecutePostMortem(
    pipeline::AgentGateway& agent, const Date& as_of, std::optional<int64_t> run_id,
    const std::filesystem::path& reports_dir);

}  // namespace onyx::cli
