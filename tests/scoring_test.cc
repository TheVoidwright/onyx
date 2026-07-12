#include "onyx/quant/scoring.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/domain/enums.h"

namespace onyx::quant {
namespace {

Config MakeConfig(int promote_top_n = 100) {
  Config config;
  config.provider_name = "test";
  config.universe = data::UniverseConfig{
      .top_n = 1000, .min_price = 5.0, .min_avg_dollar_volume = 1000.0, .min_history_bars = 3};
  config.screen = ScreenConfig{.promote_top_n = promote_top_n};
  config.weights = WeightsConfig{.sma_cross_20_50 = 0.15,
                                 .sma_cross_50_200 = 0.15,
                                 .rsi_reversal = 0.15,
                                 .macd_cross = 0.10,
                                 .volume_anomaly = 0.20,
                                 .sr_breakout = 0.25,
                                 .sr_bounce = 0.20,
                                 .agreement_bonus_per_signal = 0.10,
                                 .agreement_bonus_cap = 0.30};
  config.macro = MacroConfig{.counter_trend_penalty = 0.5, .sector_tailwind_bonus = 0.10};
  config.levels =
      LevelsConfig{.stop_atr_mult = 1.5, .entry_zone_atr_mult = 0.25, .fallback_rr = 2.0};
  config.llm = LlmConfig{.client = "test"};
  return config;
}

MacroContext Macro(std::string trend) {
  MacroContext macro{};
  macro.trend_regime = std::move(trend);
  macro.vol_regime = "normal";
  return macro;
}

Signal Sig(std::string type, Direction direction, double strength) {
  Signal signal{};
  signal.type = std::move(type);
  signal.direction = direction;
  signal.strength = strength;
  signal.timeframe = Timeframe::kDaily;
  return signal;
}

SymbolInputs Input(std::string symbol, std::vector<Signal> signals, double close = 100.0,
                   double adv = 1'000'000.0, int nbars = 5) {
  SymbolInputs input;
  input.symbol = std::move(symbol);
  input.signals = std::move(signals);
  input.snapshot.atr14 = 1.0;
  input.snapshot.avg_dollar_volume_20d = adv;
  for (int i = 0; i < nbars; ++i) {
    DailyBar bar{};
    bar.close = close;
    input.bars.push_back(bar);
  }
  return input;
}

TEST(ScoreAndRankTest, GateBelowMinPriceExcludes) {
  std::vector<SymbolInputs> inputs = {
      Input("LOW", {Sig("sr_breakout", Direction::kLong, 1.0)}, 4.0)};
  EXPECT_TRUE(ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig()).empty());
}

TEST(ScoreAndRankTest, GateBelowMinAdvExcludes) {
  std::vector<SymbolInputs> inputs = {
      Input("ILLIQ", {Sig("sr_breakout", Direction::kLong, 1.0)}, 100.0, 500.0)};
  EXPECT_TRUE(ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig()).empty());
}

TEST(ScoreAndRankTest, GateBelowMinHistoryExcludes) {
  std::vector<SymbolInputs> inputs = {
      Input("NEW", {Sig("sr_breakout", Direction::kLong, 1.0)}, 100.0, 1'000'000.0, 2)};
  EXPECT_TRUE(ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig()).empty());
}

TEST(ScoreAndRankTest, MixedSignalsResolveToDominantDirection) {
  std::vector<SymbolInputs> inputs = {Input("MIX", {Sig("sma_cross_20_50", Direction::kLong, 1.0),
                                                    Sig("sr_breakout", Direction::kShort, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig());
  ASSERT_EQ(result.size(), 1U);
  EXPECT_EQ(result[0].candidate.direction, Direction::kShort);
  ASSERT_EQ(result[0].candidate.signals.size(), 1U);
  EXPECT_EQ(result[0].candidate.signals[0].type, "sr_breakout");
  EXPECT_EQ(result[0].candidate.promoting_signal, "sr_breakout");
}

TEST(ScoreAndRankTest, ExactZeroNetEmitsNothing) {
  std::vector<SymbolInputs> inputs = {Input("FLAT", {Sig("sma_cross_20_50", Direction::kLong, 1.0),
                                                     Sig("rsi_reversal", Direction::kShort, 1.0)})};
  EXPECT_TRUE(ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig()).empty());
}

TEST(ScoreAndRankTest, AgreementBonusCaps) {
  std::vector<SymbolInputs> inputs = {Input(
      "MANY",
      {Sig("sma_cross_20_50", Direction::kLong, 1.0),
       Sig("sma_cross_50_200", Direction::kLong, 1.0), Sig("rsi_reversal", Direction::kLong, 1.0),
       Sig("macd_cross", Direction::kLong, 1.0), Sig("volume_anomaly", Direction::kLong, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig());
  ASSERT_EQ(result.size(), 1U);
  // base = 0.15+0.15+0.15+0.10+0.20 = 0.75; bonus capped at 0.30.
  EXPECT_DOUBLE_EQ(result[0].candidate.score, 1.05);
}

TEST(ScoreAndRankTest, AgreementBonusBelowCap) {
  std::vector<SymbolInputs> inputs = {Input("TWO", {Sig("sr_breakout", Direction::kLong, 1.0),
                                                    Sig("volume_anomaly", Direction::kLong, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig());
  ASSERT_EQ(result.size(), 1U);
  // base = 0.25+0.20 = 0.45; bonus = 0.10 for one extra aligned signal.
  EXPECT_DOUBLE_EQ(result[0].candidate.score, 0.55);
}

TEST(ScoreAndRankTest, CounterTrendPenaltyAndStatus) {
  std::vector<SymbolInputs> inputs = {Input("CT", {Sig("sr_breakout", Direction::kLong, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("risk_off"), MakeConfig());
  ASSERT_EQ(result.size(), 1U);
  EXPECT_TRUE(result[0].counter_trend);
  EXPECT_EQ(result[0].candidate.status, "counter_trend");
  EXPECT_DOUBLE_EQ(result[0].candidate.score, 0.125);  // 0.25 * 0.5
}

TEST(ScoreAndRankTest, NeutralRegimeNoPenalty) {
  std::vector<SymbolInputs> inputs = {Input("NT", {Sig("sr_breakout", Direction::kLong, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig());
  ASSERT_EQ(result.size(), 1U);
  EXPECT_FALSE(result[0].counter_trend);
  EXPECT_EQ(result[0].candidate.status, "screened");
  EXPECT_DOUBLE_EQ(result[0].candidate.score, 0.25);
}

TEST(ScoreAndRankTest, WithTapeNoPenalty) {
  std::vector<SymbolInputs> inputs = {Input("LONGON", {Sig("sr_breakout", Direction::kLong, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("risk_on"), MakeConfig());
  ASSERT_EQ(result.size(), 1U);
  EXPECT_FALSE(result[0].counter_trend);
  EXPECT_DOUBLE_EQ(result[0].candidate.score, 0.25);
}

TEST(ScoreAndRankTest, SectorTailwindBonusAppliedAfterPenalty) {
  std::vector<SymbolInputs> inputs = {Input("TECH", {Sig("sr_breakout", Direction::kLong, 1.0)})};
  MacroContext macro = Macro("neutral");
  macro.sector_relative_strength["XLK"] = 0.05;  // positive => long tailwind
  const std::map<std::string, std::string> sector_map = {{"TECH", "XLK"}};
  const auto result = ScoreAndRank(std::move(inputs), macro, MakeConfig(), sector_map);
  ASSERT_EQ(result.size(), 1U);
  EXPECT_DOUBLE_EQ(result[0].candidate.score, 0.35);  // 0.25 + 0.10
}

TEST(ScoreAndRankTest, RankingTruncationAndNumbering) {
  std::vector<SymbolInputs> inputs = {Input("A", {Sig("sr_breakout", Direction::kLong, 1.0)}),
                                      Input("B", {Sig("sr_breakout", Direction::kLong, 1.0),
                                                  Sig("volume_anomaly", Direction::kLong, 1.0)}),
                                      Input("C", {Sig("volume_anomaly", Direction::kLong, 0.5)})};
  const auto result =
      ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig(/*promote_top_n=*/2));
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].candidate.symbol, "B");
  EXPECT_EQ(result[0].candidate.rank, 1);
  EXPECT_EQ(result[1].candidate.symbol, "A");
  EXPECT_EQ(result[1].candidate.rank, 2);
}

TEST(ScoreAndRankTest, OneCandidatePerSymbolInvariant) {
  std::vector<SymbolInputs> inputs = {Input("X", {Sig("sr_breakout", Direction::kLong, 1.0),
                                                  Sig("sma_cross_20_50", Direction::kShort, 1.0)}),
                                      Input("Y", {Sig("volume_anomaly", Direction::kLong, 1.0)})};
  const auto result = ScoreAndRank(std::move(inputs), Macro("neutral"), MakeConfig());

  // Each symbol appears at most once.
  std::set<std::string> symbols;
  for (const auto& scored : result) {
    EXPECT_TRUE(symbols.insert(scored.candidate.symbol).second) << scored.candidate.symbol;
  }
  ASSERT_EQ(result.size(), 2U);

  // X had conflicting signals; it must resolve to a single long candidate whose
  // attached signals are all long.
  const auto x =
      std::ranges::find(result, "X", [](const ScoredCandidate& s) { return s.candidate.symbol; });
  ASSERT_NE(x, result.end());
  EXPECT_EQ(x->candidate.direction, Direction::kLong);
  EXPECT_TRUE(std::ranges::all_of(x->candidate.signals,
                                  [](const Signal& s) { return s.direction == Direction::kLong; }));
}

}  // namespace
}  // namespace onyx::quant
