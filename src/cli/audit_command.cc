#include "onyx/cli/audit_command.h"

#include <algorithm>

#include <fmt/format.h>

namespace onyx::cli {
namespace {

int SeverityRank(const std::string& severity) {
  if (severity == "error") {
    return 0;
  }
  if (severity == "warning") {
    return 1;
  }
  return 2;
}

}  // namespace

int AuditExitCode(const std::vector<pipeline::AuditFindingData>& findings) {
  const bool has_error = std::ranges::any_of(
      findings,
      [](const pipeline::AuditFindingData& finding) { return finding.severity == "error"; });
  return has_error ? 1 : 0;
}

std::string FormatAuditReport(const pipeline::AuditResultData& result) {
  std::vector<pipeline::AuditFindingData> findings = result.findings;
  std::ranges::stable_sort(
      findings, [](const pipeline::AuditFindingData& a, const pipeline::AuditFindingData& b) {
        return SeverityRank(a.severity) < SeverityRank(b.severity);
      });

  std::string out;
  for (const pipeline::AuditFindingData& finding : findings) {
    out += fmt::format("[{}] {} {}: {}\n", finding.severity, finding.symbol, finding.kind,
                       finding.detail);
  }
  out += "\n";
  out += result.summary_md;
  out += "\n";
  return out;
}

std::expected<pipeline::AuditResultData, std::string> ExecuteAuditData(
    pipeline::AgentGateway& agent, const std::vector<std::string>& symbols, const Date& from,
    const Date& to) {
  pipeline::AuditRequestData request{.symbols = symbols, .from = from, .to = to};
  return agent.AuditData(request);
}

}  // namespace onyx::cli
