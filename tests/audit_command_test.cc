#include "onyx/cli/audit_command.h"

#include <chrono>
#include <string>
#include <vector>

#include "fake_agent_gateway.h"
#include <gtest/gtest.h>

#include "onyx/pipeline/agent_gateway.h"

namespace onyx::cli {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

pipeline::AuditFindingData MakeFinding(const std::string& symbol, const std::string& severity) {
  return pipeline::AuditFindingData{
      .symbol = symbol, .kind = "gap", .detail = "detail for " + symbol, .severity = severity};
}

TEST(AuditExitCodeTest, ZeroWhenNoErrors) {
  const std::vector<pipeline::AuditFindingData> findings = {
      MakeFinding("AAPL", "warning"),
      MakeFinding("MSFT", "info"),
  };
  EXPECT_EQ(AuditExitCode(findings), 0);
}

TEST(AuditExitCodeTest, OneWhenAnyError) {
  const std::vector<pipeline::AuditFindingData> findings = {
      MakeFinding("AAPL", "warning"),
      MakeFinding("MSFT", "error"),
  };
  EXPECT_EQ(AuditExitCode(findings), 1);
}

TEST(AuditExitCodeTest, ZeroWhenEmpty) { EXPECT_EQ(AuditExitCode({}), 0); }

TEST(FormatAuditReportTest, GroupsErrorFirst) {
  pipeline::AuditResultData result;
  result.findings = {
      MakeFinding("MSFT", "info"),
      MakeFinding("NVDA", "error"),
      MakeFinding("AAPL", "warning"),
  };
  result.summary_md = "# Data Audit\n\nsummary";

  const std::string formatted = FormatAuditReport(result);
  const auto error_pos = formatted.find("[error] NVDA");
  const auto warning_pos = formatted.find("[warning] AAPL");
  const auto info_pos = formatted.find("[info] MSFT");
  ASSERT_NE(error_pos, std::string::npos);
  ASSERT_NE(warning_pos, std::string::npos);
  ASSERT_NE(info_pos, std::string::npos);
  EXPECT_LT(error_pos, warning_pos);
  EXPECT_LT(warning_pos, info_pos);
  EXPECT_NE(formatted.find("# Data Audit\n\nsummary"), std::string::npos);
}

TEST(ExecuteAuditDataTest, BuildsRequestAndReturnsResult) {
  pipeline::FakeAgentGateway gateway;
  gateway.audit_responses.emplace_back(pipeline::AuditResultData{
      .findings = {MakeFinding("AAPL", "warning")}, .summary_md = "summary"});

  const std::vector<std::string> symbols = {"AAPL", "MSFT"};
  const Date from = MakeDate(2026, 6, 1);
  const Date to = MakeDate(2026, 7, 1);
  auto result = ExecuteAuditData(gateway, symbols, from, to);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(result->summary_md, "summary");

  ASSERT_EQ(gateway.audit_requests.size(), 1U);
  EXPECT_EQ(gateway.audit_requests[0].symbols, symbols);
  EXPECT_EQ(gateway.audit_requests[0].from, from);
  EXPECT_EQ(gateway.audit_requests[0].to, to);
}

TEST(ExecuteAuditDataTest, EmptySymbolsRequestsSidecarChosenSample) {
  pipeline::FakeAgentGateway gateway;
  gateway.audit_responses.emplace_back(
      pipeline::AuditResultData{.findings = {}, .summary_md = "s"});

  auto result = ExecuteAuditData(gateway, {}, MakeDate(2026, 6, 1), MakeDate(2026, 7, 1));
  ASSERT_TRUE(result.has_value()) << result.error();
  ASSERT_EQ(gateway.audit_requests.size(), 1U);
  EXPECT_TRUE(gateway.audit_requests[0].symbols.empty());
}

TEST(ExecuteAuditDataTest, PropagatesGatewayFailure) {
  pipeline::FakeAgentGateway gateway;
  gateway.audit_responses.emplace_back(std::unexpected(std::string("sidecar unavailable")));

  auto result = ExecuteAuditData(gateway, {}, MakeDate(2026, 6, 1), MakeDate(2026, 7, 1));
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error(), "sidecar unavailable");
}

}  // namespace
}  // namespace onyx::cli
