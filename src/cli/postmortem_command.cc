#include "onyx/cli/postmortem_command.h"

#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include <fmt/format.h>

namespace onyx::cli {

std::filesystem::path PostMortemReportFilename(const Date& as_of, std::optional<int64_t> run_id) {
  if (run_id.has_value()) {
    return fmt::format("onyx_postmortem_{}_run{}.md", ToIso(as_of), *run_id);
  }
  return fmt::format("onyx_postmortem_{}.md", ToIso(as_of));
}

std::string FormatLessons(const std::vector<pipeline::LessonData>& lessons) {
  std::string out;
  for (const pipeline::LessonData& lesson : lessons) {
    out += fmt::format("- [{}] (confidence {:.0f}%) {}\n", lesson.category,
                       100.0 * lesson.confidence, lesson.finding);
  }
  return out;
}

std::expected<PostMortemCommandResult, std::string> ExecutePostMortem(
    pipeline::AgentGateway& agent, const Date& as_of, std::optional<int64_t> run_id,
    const std::filesystem::path& reports_dir) {
  pipeline::PostMortemRequestData request{.run_id = run_id, .as_of = as_of};
  std::expected<pipeline::PostMortemResultData, std::string> response =
      agent.RunPostMortem(request);
  if (not response.has_value()) {
    return std::unexpected(response.error());
  }

  std::error_code ec;
  std::filesystem::create_directories(reports_dir, ec);
  if (ec) {
    return std::unexpected(
        fmt::format("failed to create {}: {}", reports_dir.string(), ec.message()));
  }

  std::filesystem::path report_path = reports_dir / PostMortemReportFilename(as_of, run_id);
  std::ofstream file(report_path);
  if (not file) {
    return std::unexpected(fmt::format("failed to open {} for writing", report_path.string()));
  }
  file << response->report_md;
  if (not file) {
    return std::unexpected(fmt::format("failed to write {}", report_path.string()));
  }

  return PostMortemCommandResult{.result = std::move(*response),
                                 .report_path = std::move(report_path)};
}

}  // namespace onyx::cli
