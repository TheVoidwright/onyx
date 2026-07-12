#include "ipc/onyx_service.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/v1/onyx.grpc.pb.h"

namespace onyx::ipc {
namespace {

constexpr int kThreadCount = 8;
constexpr int kIterationsPerThread = 50;

class OnyxServiceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_service_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);

    std::expected<Store, std::string> store = Store::Open(db_path_);
    ASSERT_TRUE(store.has_value()) << store.error();
    store_ = std::make_unique<Store>(std::move(*store));

    const Date as_of{std::chrono::year{2026}, std::chrono::month{3}, std::chrono::day{1}};
    const int64_t run_id = store_->CreateRun("scan", as_of, "hash123", "v1.0.0");

    Candidate candidate;
    candidate.run_id = run_id;
    candidate.symbol = "NVDA";
    candidate.rank = 1;
    candidate.score = 0.87;
    candidate.direction = Direction::kLong;
    candidate.levels.entry_low = 100.0;
    candidate.levels.entry_high = 102.0;
    candidate.levels.stop = 95.0;
    candidate.levels.targets = {110.0, 120.0};
    candidate.levels.risk_reward = 2.5;
    candidate.levels.hold_days_min = 3;
    candidate.levels.hold_days_max = 5;
    candidate.promoting_signal = "sma_cross_20_50";
    candidate.status = "pending";
    store_->InsertCandidate(candidate);

    Candidate other = candidate;
    other.symbol = "AMD";
    other.rank = 2;
    other.promoting_signal = "rsi_reversal";
    store_->InsertCandidate(other);

    run_id_ = run_id;
  }

  void TearDown() override { std::filesystem::remove(db_path_); }

  std::filesystem::path db_path_;
  std::unique_ptr<Store> store_;
  Config config_;
  int64_t run_id_ = 0;
};

TEST_F(OnyxServiceTest, ConcurrentListRunsAndGetCandidatesSucceed) {
  OnyxServiceImpl service(*store_, config_);

  std::vector<std::thread> threads;
  threads.reserve(kThreadCount);
  for (int i = 0; i < kThreadCount; ++i) {
    threads.emplace_back([&service, run_id = run_id_] {
      for (int iteration = 0; iteration < kIterationsPerThread; ++iteration) {
        grpc::ServerContext list_context;
        onyx::v1::ListRunsRequest list_request;
        onyx::v1::ListRunsResponse list_response;
        EXPECT_TRUE(service.ListRuns(&list_context, &list_request, &list_response).ok());

        grpc::ServerContext candidates_context;
        onyx::v1::GetCandidatesRequest candidates_request;
        candidates_request.set_run_id(run_id);
        onyx::v1::GetCandidatesResponse candidates_response;
        EXPECT_TRUE(
            service.GetCandidates(&candidates_context, &candidates_request, &candidates_response)
                .ok());
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
}

TEST_F(OnyxServiceTest, GetOutcomesReturnsAllOrFilteredByRunId) {
  Candidate candidate;
  candidate.run_id = run_id_;
  candidate.symbol = "TSLA";
  candidate.rank = 3;
  candidate.direction = Direction::kLong;
  candidate.levels.entry_low = 200.0;
  candidate.levels.entry_high = 205.0;
  candidate.levels.stop = 190.0;
  candidate.levels.targets = {220.0};
  candidate.levels.risk_reward = 2.0;
  candidate.levels.hold_days_min = 3;
  candidate.levels.hold_days_max = 5;
  candidate.promoting_signal = "macd_cross";
  candidate.status = "pending";
  const int64_t candidate_id = store_->InsertCandidate(candidate);
  store_->InsertOutcome(candidate_id, "target_hit", 0.08, 0.01, 3);

  const Date other_as_of{std::chrono::year{2026}, std::chrono::month{3}, std::chrono::day{8}};
  const int64_t other_run = store_->CreateRun("scan", other_as_of, "hash456", "v1.0.0");
  Candidate other = candidate;
  other.run_id = other_run;
  other.symbol = "GME";
  const int64_t other_candidate_id = store_->InsertCandidate(other);
  store_->InsertOutcome(other_candidate_id, "stopped", 0.02, 0.05, 2);

  OnyxServiceImpl service(*store_, config_);

  grpc::ServerContext all_context;
  onyx::v1::GetOutcomesRequest all_request;
  onyx::v1::GetOutcomesResponse all_response;
  ASSERT_TRUE(service.GetOutcomes(&all_context, &all_request, &all_response).ok());
  EXPECT_EQ(all_response.outcomes_size(), 2);

  grpc::ServerContext filtered_context;
  onyx::v1::GetOutcomesRequest filtered_request;
  filtered_request.set_run_id(run_id_);
  onyx::v1::GetOutcomesResponse filtered_response;
  ASSERT_TRUE(service.GetOutcomes(&filtered_context, &filtered_request, &filtered_response).ok());
  ASSERT_EQ(filtered_response.outcomes_size(), 1);
  EXPECT_EQ(filtered_response.outcomes(0).symbol(), "TSLA");
  EXPECT_EQ(filtered_response.outcomes(0).result(), "target_hit");
  EXPECT_EQ(filtered_response.outcomes(0).run_id(), run_id_);
  EXPECT_EQ(filtered_response.outcomes(0).promoting_signal(), "macd_cross");
}

TEST_F(OnyxServiceTest, RecordProvenanceInsertsRowsRetrievableViaStore) {
  OnyxServiceImpl service(*store_, config_);

  onyx::v1::RecordProvenanceRequest request;
  onyx::v1::ProvenanceRecord* record1 = request.add_records();
  record1->set_run_id(run_id_);
  record1->set_stage("sentiment");
  record1->set_tool_name("web_search");
  record1->set_args_json(R"({"query":"NVDA news"})");
  record1->set_result_digest("sha256:abc");
  record1->set_result_json(R"({"items":[]})");
  record1->set_created_at("2026-03-01T00:00:00.000Z");

  onyx::v1::ProvenanceRecord* record2 = request.add_records();
  record2->set_run_id(run_id_);
  record2->set_stage("advisory");
  record2->set_tool_name("fetch_indicators");
  record2->set_args_json(R"({"symbol":"NVDA"})");
  record2->set_result_digest("sha256:def");
  record2->set_result_json(R"({"rsi14":60.0})");
  record2->set_created_at("2026-03-01T00:05:00.000Z");

  grpc::ServerContext context;
  onyx::v1::RecordProvenanceResponse response;
  ASSERT_TRUE(service.RecordProvenance(&context, &request, &response).ok());

  const auto rows = store_->ListProvenance(run_id_);
  ASSERT_EQ(rows.size(), 2U);
  EXPECT_EQ(rows[0].stage, "sentiment");
  EXPECT_EQ(rows[0].tool_name, "web_search");
  EXPECT_EQ(rows[0].args_json, R"({"query":"NVDA news"})");
  EXPECT_EQ(rows[1].stage, "advisory");
  EXPECT_EQ(rows[1].result_digest, "sha256:def");
}

TEST_F(OnyxServiceTest, GetReportReturnsNonEmptyMarkdownWithSentimentAndAdvisory) {
  SentimentRecord sentiment;
  sentiment.run_id = run_id_;
  sentiment.symbol = "NVDA";
  sentiment.polarity = 0.6;
  sentiment.confidence = 0.8;
  sentiment.catalysts = {"earnings beat"};
  sentiment.alignment = Alignment::kAligned;
  sentiment.raw_response = "{}";
  store_->InsertSentiment(sentiment);

  Advisory advisory;
  advisory.run_id = run_id_;
  advisory.symbol = "NVDA";
  advisory.final_rank = 1;
  advisory.narrative_md = "Strong continuation setup.";
  advisory.flags_json = "[]";
  store_->InsertAdvisory(advisory);

  OnyxServiceImpl service(*store_, config_);
  grpc::ServerContext context;
  onyx::v1::GetReportRequest request;
  request.set_run_id(run_id_);
  onyx::v1::Report response;
  ASSERT_TRUE(service.GetReport(&context, &request, &response).ok());

  EXPECT_FALSE(response.markdown().empty());
  EXPECT_NE(response.markdown().find("Strong continuation setup."), std::string::npos);

  bool found_nvda = false;
  for (const auto& candidate : response.candidates()) {
    if (candidate.symbol() == "NVDA") {
      found_nvda = true;
      ASSERT_TRUE(candidate.has_sentiment());
      EXPECT_DOUBLE_EQ(candidate.sentiment().polarity(), 0.6);
      EXPECT_EQ(candidate.advisory_md(), "Strong continuation setup.");
    } else if (candidate.symbol() == "AMD") {
      EXPECT_FALSE(candidate.has_sentiment());
      EXPECT_EQ(candidate.advisory_md(), "");
    }
  }
  EXPECT_TRUE(found_nvda);
}

}  // namespace
}  // namespace onyx::ipc
