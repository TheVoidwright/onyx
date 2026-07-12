#include "onyx/agent/grpc_agent_gateway.h"

#include <filesystem>
#include <memory>
#include <string>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include "onyx/domain/enums.h"
#include "onyx/pipeline/agent_gateway.h"
#include "onyx/v1/agent.grpc.pb.h"

namespace onyx::agent {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

class FakeAgentService final : public onyx::v1::AgentService::Service {
 public:
  double sentiment_polarity = 0.5;

  grpc::Status Ping(grpc::ServerContext* /*context*/, const onyx::v1::PingRequest* /*request*/,
                    onyx::v1::PingResponse* response) override {
    response->set_version("test");
    response->set_model("fake");
    return grpc::Status::OK;
  }

  grpc::Status AnalyzeSentiment(grpc::ServerContext* /*context*/,
                                const onyx::v1::AnalyzeSentimentRequest* request,
                                onyx::v1::AnalyzeSentimentResponse* response) override {
    last_sentiment_request = *request;
    response->set_polarity(sentiment_polarity);
    response->set_confidence(0.7);
    response->add_catalysts("earnings beat");
    response->add_catalysts("upgrade");
    response->set_summary("bullish");
    return grpc::Status::OK;
  }

  grpc::Status Advise(grpc::ServerContext* /*context*/, const onyx::v1::AdviseRequest* request,
                      onyx::v1::AdviseResponse* response) override {
    last_advise_request = *request;
    onyx::v1::Pick* pick = response->add_picks();
    pick->set_symbol("AAPL");
    pick->set_rank(1);
    pick->set_narrative_md("leader");
    pick->add_flags("mixed");
    response->set_market_note("risk-on");
    return grpc::Status::OK;
  }

  double lesson_confidence = 0.6;

  grpc::Status RunPostMortem(grpc::ServerContext* /*context*/,
                             const onyx::v1::PostMortemRequest* request,
                             onyx::v1::PostMortemResponse* response) override {
    last_postmortem_request = *request;
    response->set_report_md("# Post-Mortem\n\nReviewed outcomes.");
    onyx::v1::Lesson* lesson = response->add_lessons();
    lesson->set_category("exit-timing");
    lesson->set_finding("Stops too tight in high-vol regimes.");
    lesson->add_evidence("get_outcomes: run 42, AAPL, stopped after 2 sessions");
    lesson->set_confidence(lesson_confidence);
    return grpc::Status::OK;
  }

  std::string finding_severity = "warning";

  grpc::Status AuditData(grpc::ServerContext* /*context*/,
                         const onyx::v1::AuditDataRequest* request,
                         onyx::v1::AuditDataResponse* response) override {
    last_audit_request = *request;
    response->set_summary_md("# Data Audit\n\nChecked AAPL.");
    onyx::v1::AuditFinding* finding = response->add_findings();
    finding->set_symbol("AAPL");
    finding->set_kind("gap");
    finding->set_detail("missing bar for 2026-06-03");
    finding->set_severity(finding_severity);
    return grpc::Status::OK;
  }

  onyx::v1::AnalyzeSentimentRequest last_sentiment_request;
  onyx::v1::AdviseRequest last_advise_request;
  onyx::v1::PostMortemRequest last_postmortem_request;
  onyx::v1::AuditDataRequest last_audit_request;
};

class GrpcAgentGatewayTest : public ::testing::Test {
 protected:
  void SetUp() override {
    uds_path_ = (std::filesystem::path(::testing::TempDir()) /
                 (std::string("onyx_agent_gw_") +
                  ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".sock"))
                    .string();
    std::filesystem::remove(uds_path_);

    grpc::ServerBuilder builder;
    builder.AddListeningPort("unix:" + uds_path_, grpc::InsecureServerCredentials());
    builder.RegisterService(&service_);
    server_ = builder.BuildAndStart();
    ASSERT_NE(server_, nullptr);
  }

  void TearDown() override {
    if (server_ != nullptr) {
      server_->Shutdown();
      server_->Wait();
    }
    std::filesystem::remove(uds_path_);
  }

  std::string uds_path_;
  FakeAgentService service_;
  std::unique_ptr<grpc::Server> server_;
};

TEST_F(GrpcAgentGatewayTest, AnalyzeSentimentRoundTrips) {
  GrpcAgentGateway gateway(uds_path_);

  pipeline::SentimentRequestData request;
  request.run_id = 42;
  request.as_of = MakeDate(2026, 6, 1);
  request.symbol = "NVDA";
  request.direction = Direction::kLong;
  request.promoting_signal = "sma_cross_20_50";
  request.news_items.push_back(pipeline::NewsItemData{.title = "Launch",
                                                      .publisher = "Reuters",
                                                      .published_at = "2026-05-30",
                                                      .url = "https://x",
                                                      .summary = "new chip"});

  const auto result = gateway.AnalyzeSentiment(request);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_DOUBLE_EQ(result->polarity, 0.5);
  EXPECT_DOUBLE_EQ(result->confidence, 0.7);
  ASSERT_EQ(result->catalysts.size(), 2U);
  EXPECT_EQ(result->catalysts[0], "earnings beat");
  EXPECT_EQ(result->summary, "bullish");

  EXPECT_EQ(service_.last_sentiment_request.run_id(), 42);
  EXPECT_EQ(service_.last_sentiment_request.as_of_date(), "2026-06-01");
  EXPECT_EQ(service_.last_sentiment_request.symbol(), "NVDA");
  EXPECT_EQ(service_.last_sentiment_request.direction(), onyx::v1::DIRECTION_LONG);
  ASSERT_EQ(service_.last_sentiment_request.news_items_size(), 1);
  EXPECT_EQ(service_.last_sentiment_request.news_items(0).publisher(), "Reuters");
}

TEST_F(GrpcAgentGatewayTest, OutOfRangePolarityRejected) {
  service_.sentiment_polarity = 5.0;
  GrpcAgentGateway gateway(uds_path_);

  pipeline::SentimentRequestData request;
  request.run_id = 1;
  request.as_of = MakeDate(2026, 6, 1);
  request.symbol = "NVDA";
  request.direction = Direction::kLong;

  const auto result = gateway.AnalyzeSentiment(request);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("polarity"), std::string::npos);
}

TEST_F(GrpcAgentGatewayTest, AdviseRoundTrips) {
  GrpcAgentGateway gateway(uds_path_);

  pipeline::AdviseRequestData request;
  request.run_id = 7;
  request.as_of = MakeDate(2026, 7, 12);
  request.macro.trend_regime = "risk_on";
  request.macro.vol_regime = "low";
  request.macro.realized_vol_pct = 12.0;
  request.min_picks = 1;
  request.max_picks = 5;
  request.allow_tools = false;

  Candidate candidate{};
  candidate.symbol = "AAPL";
  candidate.rank = 1;
  candidate.direction = Direction::kLong;
  candidate.promoting_signal = "sma_cross_20_50";
  candidate.status = "screened";
  pipeline::AdviseCandidateData item;
  item.candidate = candidate;
  SentimentRecord sentiment;
  sentiment.polarity = 0.4;
  sentiment.confidence = 0.6;
  sentiment.catalysts = {"beat"};
  sentiment.alignment = Alignment::kAligned;
  item.sentiment = sentiment;
  request.candidates.push_back(item);

  const auto result = gateway.Advise(request);
  ASSERT_TRUE(result.has_value()) << result.error();
  ASSERT_EQ(result->picks.size(), 1U);
  EXPECT_EQ(result->picks[0].symbol, "AAPL");
  EXPECT_EQ(result->picks[0].rank, 1);
  EXPECT_EQ(result->picks[0].narrative_md, "leader");
  ASSERT_EQ(result->picks[0].flags.size(), 1U);
  EXPECT_EQ(result->picks[0].flags[0], "mixed");
  EXPECT_EQ(result->market_note, "risk-on");

  EXPECT_EQ(service_.last_advise_request.run_id(), 7);
  EXPECT_EQ(service_.last_advise_request.as_of_date(), "2026-07-12");
  EXPECT_FALSE(service_.last_advise_request.allow_tools());
  ASSERT_EQ(service_.last_advise_request.candidates_size(), 1);
  const onyx::v1::Candidate& proto_candidate = service_.last_advise_request.candidates(0);
  EXPECT_EQ(proto_candidate.symbol(), "AAPL");
  ASSERT_TRUE(proto_candidate.has_sentiment());
  EXPECT_DOUBLE_EQ(proto_candidate.sentiment().polarity(), 0.4);
  EXPECT_EQ(proto_candidate.sentiment().alignment(), "aligned");
  EXPECT_EQ(service_.last_advise_request.macro().trend_regime(), "risk_on");
}

TEST_F(GrpcAgentGatewayTest, PostMortemRoundTripsWithRunId) {
  GrpcAgentGateway gateway(uds_path_);

  pipeline::PostMortemRequestData request;
  request.run_id = 42;
  request.as_of = MakeDate(2026, 7, 12);

  const auto result = gateway.RunPostMortem(request);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(result->report_md, "# Post-Mortem\n\nReviewed outcomes.");
  ASSERT_EQ(result->lessons.size(), 1U);
  EXPECT_EQ(result->lessons[0].category, "exit-timing");
  EXPECT_EQ(result->lessons[0].finding, "Stops too tight in high-vol regimes.");
  ASSERT_EQ(result->lessons[0].evidence.size(), 1U);
  EXPECT_DOUBLE_EQ(result->lessons[0].confidence, 0.6);

  EXPECT_TRUE(service_.last_postmortem_request.has_run_id());
  EXPECT_EQ(service_.last_postmortem_request.run_id(), 42);
  EXPECT_EQ(service_.last_postmortem_request.as_of_date(), "2026-07-12");
}

TEST_F(GrpcAgentGatewayTest, PostMortemRoundTripsNoRunId) {
  GrpcAgentGateway gateway(uds_path_);

  pipeline::PostMortemRequestData request;
  request.as_of = MakeDate(2026, 7, 12);

  const auto result = gateway.RunPostMortem(request);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_FALSE(service_.last_postmortem_request.has_run_id());
}

TEST_F(GrpcAgentGatewayTest, PostMortemBadConfidenceRejected) {
  service_.lesson_confidence = 5.0;
  GrpcAgentGateway gateway(uds_path_);

  pipeline::PostMortemRequestData request;
  request.as_of = MakeDate(2026, 7, 12);

  const auto result = gateway.RunPostMortem(request);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("confidence"), std::string::npos);
}

TEST_F(GrpcAgentGatewayTest, AuditDataRoundTrips) {
  GrpcAgentGateway gateway(uds_path_);

  pipeline::AuditRequestData request;
  request.symbols = {"AAPL", "MSFT"};
  request.from = MakeDate(2026, 6, 1);
  request.to = MakeDate(2026, 7, 1);

  const auto result = gateway.AuditData(request);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(result->summary_md, "# Data Audit\n\nChecked AAPL.");
  ASSERT_EQ(result->findings.size(), 1U);
  EXPECT_EQ(result->findings[0].symbol, "AAPL");
  EXPECT_EQ(result->findings[0].kind, "gap");
  EXPECT_EQ(result->findings[0].severity, "warning");

  ASSERT_EQ(service_.last_audit_request.symbols_size(), 2);
  EXPECT_EQ(service_.last_audit_request.symbols(0), "AAPL");
  EXPECT_EQ(service_.last_audit_request.from_date(), "2026-06-01");
  EXPECT_EQ(service_.last_audit_request.to_date(), "2026-07-01");
}

TEST_F(GrpcAgentGatewayTest, AuditDataBadSeverityRejected) {
  service_.finding_severity = "critical";
  GrpcAgentGateway gateway(uds_path_);

  pipeline::AuditRequestData request;
  request.from = MakeDate(2026, 6, 1);
  request.to = MakeDate(2026, 7, 1);

  const auto result = gateway.AuditData(request);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("severity"), std::string::npos);
}

}  // namespace
}  // namespace onyx::agent
