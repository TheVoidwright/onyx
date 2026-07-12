#pragma once

#include <expected>
#include <string>
#include <vector>

#include "onyx/domain/date.h"
#include "onyx/pipeline/agent_gateway.h"

// Audit-data CLI command logic, split out from main.cpp so it can be
// exercised in tests against a FakeAgentGateway (or an in-process fake
// AgentService) without spawning the sidecar. main.cpp owns the
// Store/StartServer/SidecarProcess setup and calls ExecuteAuditData with an
// already-constructed AgentGateway; it writes nothing to the store.
namespace onyx::cli {

// 1 if any finding has severity "error", else 0 — the process exit code rule.
int AuditExitCode(const std::vector<pipeline::AuditFindingData>& findings);

// Findings grouped by severity (error, then warning, then info), followed by
// the summary markdown.
std::string FormatAuditReport(const pipeline::AuditResultData& result);

std::expected<pipeline::AuditResultData, std::string> ExecuteAuditData(
    pipeline::AgentGateway& agent, const std::vector<std::string>& symbols, const Date& from,
    const Date& to);

}  // namespace onyx::cli
