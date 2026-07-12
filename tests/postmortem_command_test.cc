#include "onyx/cli/postmortem_command.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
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

TEST(PostMortemReportFilenameTest, WithRunId) {
  EXPECT_EQ(PostMortemReportFilename(MakeDate(2026, 7, 12), 42).string(),
            "onyx_postmortem_2026-07-12_run42.md");
}

TEST(PostMortemReportFilenameTest, WithoutRunId) {
  EXPECT_EQ(PostMortemReportFilename(MakeDate(2026, 7, 12), std::nullopt).string(),
            "onyx_postmortem_2026-07-12.md");
}

TEST(FormatLessonsTest, RendersCompactList) {
  const std::vector<pipeline::LessonData> lessons = {
      {.category = "exit-timing",
       .finding = "Stops too tight.",
       .evidence = {"e1"},
       .confidence = 0.75},
      {.category = "regime-fit",
       .finding = "Counter-trend picks underperform.",
       .evidence = {},
       .confidence = 0.4},
  };
  const std::string formatted = FormatLessons(lessons);
  EXPECT_NE(formatted.find("[exit-timing] (confidence 75%) Stops too tight."), std::string::npos);
  EXPECT_NE(formatted.find("[regime-fit] (confidence 40%) Counter-trend picks underperform."),
            std::string::npos);
}

TEST(FormatLessonsTest, EmptyLessonsProducesEmptyString) { EXPECT_EQ(FormatLessons({}), ""); }

class ExecutePostMortemTest : public ::testing::Test {
 protected:
  void SetUp() override {
    reports_dir_ = std::filesystem::temp_directory_path() /
                   (std::string("onyx_postmortem_cmd_test_") +
                    ::testing::UnitTest::GetInstance()->current_test_info()->name());
    std::filesystem::remove_all(reports_dir_);
  }

  void TearDown() override { std::filesystem::remove_all(reports_dir_); }

  std::filesystem::path reports_dir_;
};

TEST_F(ExecutePostMortemTest, WritesReportAndReturnsLessons) {
  pipeline::FakeAgentGateway gateway;
  gateway.postmortem_responses.emplace_back(pipeline::PostMortemResultData{
      .report_md = "# Post-Mortem\n\nfindings",
      .lessons =
          {{.category = "exit-timing", .finding = "f", .evidence = {"e"}, .confidence = 0.5}},
  });

  const Date as_of = MakeDate(2026, 7, 12);
  auto result = ExecutePostMortem(gateway, as_of, 42, reports_dir_);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(result->report_path, reports_dir_ / "onyx_postmortem_2026-07-12_run42.md");
  ASSERT_TRUE(std::filesystem::exists(result->report_path));

  std::ifstream file(result->report_path);
  std::ostringstream contents;
  contents << file.rdbuf();
  EXPECT_EQ(contents.str(), "# Post-Mortem\n\nfindings");

  ASSERT_EQ(result->result.lessons.size(), 1U);
  EXPECT_EQ(result->result.lessons[0].category, "exit-timing");

  ASSERT_EQ(gateway.postmortem_requests.size(), 1U);
  const std::optional<int64_t>& run_id = gateway.postmortem_requests[0].run_id;
  ASSERT_TRUE(run_id.has_value());
  if (run_id.has_value()) {
    EXPECT_EQ(run_id.value(), 42);
  }
  EXPECT_EQ(gateway.postmortem_requests[0].as_of, as_of);
}

TEST_F(ExecutePostMortemTest, OmittedRunIdReviewsAllOutcomes) {
  pipeline::FakeAgentGateway gateway;
  gateway.postmortem_responses.emplace_back(
      pipeline::PostMortemResultData{.report_md = "body", .lessons = {}});

  auto result = ExecutePostMortem(gateway, MakeDate(2026, 7, 12), std::nullopt, reports_dir_);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(result->report_path, reports_dir_ / "onyx_postmortem_2026-07-12.md");

  ASSERT_EQ(gateway.postmortem_requests.size(), 1U);
  EXPECT_FALSE(gateway.postmortem_requests[0].run_id.has_value());
}

TEST_F(ExecutePostMortemTest, PropagatesGatewayFailureAndWritesNothing) {
  pipeline::FakeAgentGateway gateway;
  gateway.postmortem_responses.emplace_back(std::unexpected(std::string("sidecar unavailable")));

  auto result = ExecutePostMortem(gateway, MakeDate(2026, 7, 12), std::nullopt, reports_dir_);
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error(), "sidecar unavailable");
  EXPECT_FALSE(std::filesystem::exists(reports_dir_ / "onyx_postmortem_2026-07-12.md"));
}

}  // namespace
}  // namespace onyx::cli
