#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "fake_agent_gateway.h"
#include <gtest/gtest.h>

#include "onyx/data/store.h"
#include "onyx/domain/enums.h"
#include "onyx/pipeline/stage3_advisory.h"

namespace onyx::pipeline {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

Candidate MakeCandidate(int64_t run_id, const std::string& symbol, int rank,
                        const std::string& status = "screened") {
  Candidate candidate{};
  candidate.run_id = run_id;
  candidate.symbol = symbol;
  candidate.rank = rank;
  candidate.score = 1.0 - (static_cast<double>(rank) * 0.01);
  candidate.direction = Direction::kLong;
  candidate.levels = Levels{.entry_low = 100.0 + rank,
                            .entry_high = 102.0 + rank,
                            .stop = 95.0 + rank,
                            .targets = {110.0 + rank, 115.0 + rank},
                            .risk_reward = 2.0,
                            .hold_days_min = 3,
                            .hold_days_max = 5};
  candidate.promoting_signal = "sma_cross_20_50";
  candidate.status = status;
  return candidate;
}

PickData MakePick(const std::string& symbol, int rank, const std::string& narrative,
                  std::vector<std::string> flags = {}) {
  return PickData{
      .symbol = symbol, .rank = rank, .narrative_md = narrative, .flags = std::move(flags)};
}

AdviseResultData MakeResponse(std::vector<PickData> picks, const std::string& market_note) {
  return AdviseResultData{.picks = std::move(picks), .market_note = market_note};
}

class Stage3Test : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_stage3_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);

    auto store = Store::Open(db_path_);
    ASSERT_TRUE(store.has_value()) << store.error();
    store_ = std::make_unique<Store>(std::move(*store));

    run_id_ = store_->CreateRun("scan", MakeDate(2026, 7, 12), "cfg-hash", "v1");

    macro_.trend_regime = "risk_on";
    macro_.realized_vol_pct = 12.34;
    macro_.vol_regime = "low";
    macro_.sector_relative_strength = {{"XLK", 1.5}, {"XLE", -0.8}};
  }

  void TearDown() override { std::filesystem::remove(db_path_); }

  int64_t SeedCandidate(const std::string& symbol, int rank,
                        const std::string& status = "screened") {
    return store_->InsertCandidate(MakeCandidate(run_id_, symbol, rank, status));
  }

  Stage3Result Run(FakeAgentGateway& agent, const Stage3Config& config) {
    return RunStage3(*store_, agent, run_id_, MakeDate(2026, 7, 12), macro_, config);
  }

  std::filesystem::path db_path_;
  std::unique_ptr<Store> store_;
  int64_t run_id_ = 0;
  MacroContext macro_;
};

TEST_F(Stage3Test, HappyPathPersistsPicksAndMarketNote) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);
  SeedCandidate("AMZN", 4);

  FakeAgentGateway agent;
  agent.advise_responses.emplace_back(
      MakeResponse({MakePick("MSFT", 1, "Strong breakout with confirming volume."),
                    MakePick("AAPL", 2, "Reversal setup, sentiment mixed.", {"mixed signal"}),
                    MakePick("GOOG", 3, "Trend continuation.")},
                   "Risk-on tape, tech leading."));
  const Stage3Config config{.max_picks = 3, .min_picks = 2};

  const Stage3Result result = Run(agent, config);

  EXPECT_EQ(result.candidates_in, 4);
  EXPECT_EQ(result.picks_out, 3);
  EXPECT_TRUE(result.llm_used);
  ASSERT_EQ(agent.advise_requests.size(), 1U);
  EXPECT_EQ(agent.advise_requests.front().macro.trend_regime, "risk_on");
  EXPECT_EQ(agent.advise_requests.front().candidates.size(), 4U);

  const std::vector<Advisory> advisories = store_->GetAdvisories(run_id_);
  ASSERT_EQ(advisories.size(), 4U);  // 3 picks + market note

  const Advisory& market = advisories.front();
  EXPECT_EQ(market.symbol, "_MARKET_");
  EXPECT_EQ(market.final_rank, 0);
  EXPECT_EQ(market.narrative_md, "Risk-on tape, tech leading.");

  const auto msft =
      std::ranges::find_if(advisories, [](const Advisory& a) { return a.symbol == "MSFT"; });
  ASSERT_NE(msft, advisories.end());
  EXPECT_EQ(msft->final_rank, 1);
  EXPECT_EQ(msft->narrative_md, "Strong breakout with confirming volume.");

  const auto aapl =
      std::ranges::find_if(advisories, [](const Advisory& a) { return a.symbol == "AAPL"; });
  ASSERT_NE(aapl, advisories.end());
  EXPECT_EQ(aapl->final_rank, 2);
  EXPECT_NE(aapl->flags_json.find("mixed signal"), std::string::npos);
}

TEST_F(Stage3Test, InvalidSymbolFallsBack) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);

  FakeAgentGateway agent;
  agent.advise_responses.emplace_back(
      MakeResponse({MakePick("ZZZZ", 1, "Not a real candidate.")}, "note"));
  const Stage3Config config{.max_picks = 3, .min_picks = 1};

  const Stage3Result result = Run(agent, config);

  EXPECT_EQ(result.candidates_in, 3);
  EXPECT_EQ(result.picks_out, 3);
  EXPECT_FALSE(result.llm_used);
  EXPECT_EQ(agent.advise_requests.size(), 1U);  // single call, no retries

  const std::vector<Advisory> advisories = store_->GetAdvisories(run_id_);
  ASSERT_EQ(advisories.size(), 3U);
  for (const Advisory& advisory : advisories) {
    EXPECT_EQ(advisory.narrative_md, "LLM synthesis unavailable; quant ranking shown.");
    EXPECT_NE(advisory.flags_json.find("llm_unavailable"), std::string::npos);
  }
  EXPECT_EQ(advisories[0].symbol, "AAPL");
  EXPECT_EQ(advisories[0].final_rank, 1);
  EXPECT_EQ(advisories[1].symbol, "MSFT");
  EXPECT_EQ(advisories[2].symbol, "GOOG");
}

TEST_F(Stage3Test, DuplicateRankFallsBack) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);

  FakeAgentGateway agent;
  agent.advise_responses.emplace_back(MakeResponse(
      {MakePick("AAPL", 1, "First."), MakePick("MSFT", 1, "Also first, invalid.")}, "note"));
  const Stage3Config config{.max_picks = 3, .min_picks = 1};

  const Stage3Result result = Run(agent, config);

  EXPECT_EQ(result.candidates_in, 3);
  EXPECT_EQ(result.picks_out, 3);
  EXPECT_FALSE(result.llm_used);
  EXPECT_EQ(agent.advise_requests.size(), 1U);

  const std::vector<Advisory> advisories = store_->GetAdvisories(run_id_);
  ASSERT_EQ(advisories.size(), 3U);
  for (const Advisory& advisory : advisories) {
    EXPECT_NE(advisory.flags_json.find("llm_unavailable"), std::string::npos);
  }
}

TEST_F(Stage3Test, AgentErrorFallsBackDeterministically) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);
  SeedCandidate("AMZN", 4);
  SeedCandidate("META", 5);

  FakeAgentGateway agent;
  agent.advise_responses.emplace_back(std::unexpected("sidecar error"));
  const Stage3Config config{.max_picks = 3, .min_picks = 2};

  const Stage3Result result = Run(agent, config);

  EXPECT_EQ(result.candidates_in, 5);
  EXPECT_EQ(result.picks_out, 3);
  EXPECT_FALSE(result.llm_used);

  const std::vector<Advisory> advisories = store_->GetAdvisories(run_id_);
  ASSERT_EQ(advisories.size(), 3U);
  EXPECT_EQ(advisories[0].symbol, "AAPL");
  EXPECT_EQ(advisories[1].symbol, "MSFT");
  EXPECT_EQ(advisories[2].symbol, "GOOG");
  for (const Advisory& advisory : advisories) {
    EXPECT_NE(advisory.flags_json.find("llm_unavailable"), std::string::npos);
  }
}

TEST_F(Stage3Test, CounterTrendFlagPropagatesFromCandidateStatus) {
  SeedCandidate("CTS", 1, "counter_trend");
  SeedCandidate("NRM", 2, "screened");

  FakeAgentGateway agent;
  agent.advise_responses.emplace_back(
      MakeResponse({MakePick("CTS", 1, "Fighting the tape but strong signal."),
                    MakePick("NRM", 2, "Clean setup.")},
                   "note"));
  const Stage3Config config{.max_picks = 2, .min_picks = 1};

  const Stage3Result result = Run(agent, config);
  EXPECT_TRUE(result.llm_used);

  const std::vector<Advisory> advisories = store_->GetAdvisories(run_id_);
  const auto cts =
      std::ranges::find_if(advisories, [](const Advisory& a) { return a.symbol == "CTS"; });
  ASSERT_NE(cts, advisories.end());
  EXPECT_NE(cts->flags_json.find("counter_trend"), std::string::npos);

  const auto nrm =
      std::ranges::find_if(advisories, [](const Advisory& a) { return a.symbol == "NRM"; });
  ASSERT_NE(nrm, advisories.end());
  EXPECT_EQ(nrm->flags_json.find("counter_trend"), std::string::npos);
}

}  // namespace
}  // namespace onyx::pipeline
