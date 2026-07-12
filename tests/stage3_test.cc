#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "onyx/data/store.h"
#include "onyx/domain/enums.h"
#include "onyx/pipeline/stage3_advisory.h"

namespace onyx::pipeline {
namespace {

class FakeLlmClient : public LlmClient {
 public:
  explicit FakeLlmClient(std::vector<std::expected<nlohmann::json, LlmError>> responses)
      : responses_(std::move(responses)) {}

  std::expected<nlohmann::json, LlmError> Complete(const PromptRequest& req) override {
    requests_.push_back(req);
    if (calls_ >= responses_.size()) {
      return std::unexpected(LlmError{"fake client exhausted"});
    }
    return responses_[calls_++];
  }

  [[nodiscard]] int Calls() const { return static_cast<int>(calls_); }
  [[nodiscard]] const std::vector<PromptRequest>& Requests() const { return requests_; }

 private:
  std::vector<std::expected<nlohmann::json, LlmError>> responses_;
  std::vector<PromptRequest> requests_;
  std::size_t calls_ = 0;
};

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

nlohmann::json MakePick(const std::string& symbol, int rank, const std::string& narrative,
                        std::vector<std::string> flags = {}) {
  return {
      {"symbol", symbol}, {"rank", rank}, {"narrative", narrative}, {"flags", std::move(flags)}};
}

nlohmann::json MakeResponse(std::vector<nlohmann::json> picks, const std::string& market_note) {
  nlohmann::json body;
  body["picks"] = std::move(picks);
  body["market_note"] = market_note;
  return body;
}

class Stage3Test : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_stage3_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);

    prompt_path_ = std::filesystem::path(::testing::TempDir()) /
                   (std::string("onyx_stage3_prompt_") +
                    ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".md");
    std::ofstream prompt(prompt_path_);
    prompt << "MACRO:\n{{MACRO_CONTEXT}}\nCANDIDATES:\n{{CANDIDATES_JSON}}\n";

    auto store = Store::Open(db_path_);
    ASSERT_TRUE(store.has_value()) << store.error();
    store_ = std::make_unique<Store>(std::move(*store));

    run_id_ = store_->CreateRun("scan", MakeDate(2026, 7, 12), "cfg-hash", "v1");

    macro_.trend_regime = "risk_on";
    macro_.realized_vol_pct = 12.34;
    macro_.vol_regime = "low";
    macro_.sector_relative_strength = {{"XLK", 1.5}, {"XLE", -0.8}};
  }

  void TearDown() override {
    std::filesystem::remove(db_path_);
    std::filesystem::remove(prompt_path_);
  }

  int64_t SeedCandidate(const std::string& symbol, int rank,
                        const std::string& status = "screened") {
    return store_->InsertCandidate(MakeCandidate(run_id_, symbol, rank, status));
  }

  std::filesystem::path db_path_;
  std::filesystem::path prompt_path_;
  std::unique_ptr<Store> store_;
  int64_t run_id_ = 0;
  MacroContext macro_;
};

TEST_F(Stage3Test, HappyPathPersistsPicksAndMarketNote) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);
  SeedCandidate("AMZN", 4);

  const nlohmann::json response =
      MakeResponse({MakePick("MSFT", 1, "Strong breakout with confirming volume."),
                    MakePick("AAPL", 2, "Reversal setup, sentiment mixed.", {"mixed signal"}),
                    MakePick("GOOG", 3, "Trend continuation.")},
                   "Risk-on tape, tech leading.");

  FakeLlmClient llm({response});
  Stage3Config config{.max_picks = 3, .min_picks = 2, .llm_attempts = 2};

  const Stage3Result result = RunStage3(*store_, llm, run_id_, macro_, config, prompt_path_);

  EXPECT_EQ(result.candidates_in, 4);
  EXPECT_EQ(result.picks_out, 3);
  EXPECT_TRUE(result.llm_used);
  EXPECT_EQ(llm.Calls(), 1);

  ASSERT_FALSE(llm.Requests().empty());
  EXPECT_NE(llm.Requests().front().prompt.find("risk_on"), std::string::npos);
  EXPECT_NE(llm.Requests().front().prompt.find("MSFT"), std::string::npos);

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

TEST_F(Stage3Test, BadSymbolRetriesThenFallsBack) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);

  const nlohmann::json bad_symbol_response =
      MakeResponse({MakePick("ZZZZ", 1, "Not a real candidate.")}, "note");

  FakeLlmClient llm({bad_symbol_response, bad_symbol_response});
  Stage3Config config{.max_picks = 3, .min_picks = 1, .llm_attempts = 2};

  const Stage3Result result = RunStage3(*store_, llm, run_id_, macro_, config, prompt_path_);

  EXPECT_EQ(result.candidates_in, 3);
  EXPECT_EQ(result.picks_out, 3);
  EXPECT_FALSE(result.llm_used);
  EXPECT_EQ(llm.Calls(), 2);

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

TEST_F(Stage3Test, DuplicateRankRetriesThenSucceeds) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);

  const nlohmann::json duplicate_rank_response = MakeResponse(
      {MakePick("AAPL", 1, "First."), MakePick("MSFT", 1, "Also first, invalid.")}, "note");
  const nlohmann::json valid_response =
      MakeResponse({MakePick("AAPL", 1, "Leader."), MakePick("MSFT", 2, "Second.")}, "note two");

  FakeLlmClient llm({duplicate_rank_response, valid_response});
  Stage3Config config{.max_picks = 3, .min_picks = 1, .llm_attempts = 2};

  const Stage3Result result = RunStage3(*store_, llm, run_id_, macro_, config, prompt_path_);

  EXPECT_EQ(result.candidates_in, 3);
  EXPECT_EQ(result.picks_out, 2);
  EXPECT_TRUE(result.llm_used);
  EXPECT_EQ(llm.Calls(), 2);

  const std::vector<Advisory> advisories = store_->GetAdvisories(run_id_);
  const auto aapl =
      std::ranges::find_if(advisories, [](const Advisory& a) { return a.symbol == "AAPL"; });
  ASSERT_NE(aapl, advisories.end());
  EXPECT_EQ(aapl->narrative_md, "Leader.");
}

TEST_F(Stage3Test, TotalLlmFailureFallsBackDeterministically) {
  SeedCandidate("AAPL", 1);
  SeedCandidate("MSFT", 2);
  SeedCandidate("GOOG", 3);
  SeedCandidate("AMZN", 4);
  SeedCandidate("META", 5);

  FakeLlmClient llm(
      {std::unexpected(LlmError{"cli exit 1"}), std::unexpected(LlmError{"cli exit 1"})});
  Stage3Config config{.max_picks = 3, .min_picks = 2, .llm_attempts = 2};

  const Stage3Result result = RunStage3(*store_, llm, run_id_, macro_, config, prompt_path_);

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

  const nlohmann::json response =
      MakeResponse({MakePick("CTS", 1, "Fighting the tape but strong signal."),
                    MakePick("NRM", 2, "Clean setup.")},
                   "note");

  FakeLlmClient llm({response});
  Stage3Config config{.max_picks = 2, .min_picks = 1, .llm_attempts = 1};

  const Stage3Result result = RunStage3(*store_, llm, run_id_, macro_, config, prompt_path_);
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
