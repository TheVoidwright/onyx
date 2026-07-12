#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/core/version.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/pipeline/stage1_screen.h"

namespace onyx::pipeline {
namespace {

constexpr int kBarCount = 300;
const Date kBaseDate{std::chrono::year{2024}, std::chrono::month{1}, std::chrono::day{2}};

Date DateAt(int i) { return Date{std::chrono::sys_days{kBaseDate} + std::chrono::days{i}}; }

// A smooth, strictly monotonic uptrend produces no SMA/MACD crosses (fast
// stays above slow throughout), no RSI reversal (RSI never dips), and no
// swing-pivot zones (no interior local max/min in monotonic highs/lows) - so
// the only detector that can fire is volume anomaly, on a single spiked day.
std::vector<DailyBar> MakeTrendingBars(const std::string& symbol, bool volume_spike_on_last_day) {
  std::vector<DailyBar> bars;
  bars.reserve(kBarCount);
  double close = 100.0;
  for (int i = 0; i < kBarCount; ++i) {
    close += 0.05;
    const bool spike = volume_spike_on_last_day and i == kBarCount - 1;
    DailyBar bar{};
    bar.symbol = symbol;
    bar.date = DateAt(i);
    bar.open = close - 0.02;
    bar.high = close + 0.3;
    bar.low = close - 0.3;
    bar.close = close;
    bar.volume = spike ? 5'000'000.0 : 500'000.0;
    bar.vwap = close;
    bars.push_back(bar);
  }
  return bars;
}

std::vector<DailyBar> MakeFlatBars(const std::string& symbol, double price, double volume) {
  std::vector<DailyBar> bars;
  bars.reserve(kBarCount);
  for (int i = 0; i < kBarCount; ++i) {
    DailyBar bar{};
    bar.symbol = symbol;
    bar.date = DateAt(i);
    bar.open = price;
    bar.high = price + 0.3;
    bar.low = price - 0.3;
    bar.close = price;
    bar.volume = volume;
    bar.vwap = price;
    bars.push_back(bar);
  }
  return bars;
}

Config MakeConfig() {
  Config config;
  config.provider_name = "test";
  config.universe = data::UniverseConfig{.top_n = 100,
                                         .min_price = 5.0,
                                         .min_avg_dollar_volume = 1'000'000.0,
                                         .min_history_bars = 250};
  config.screen = ScreenConfig{.promote_top_n = 10};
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

class Stage1Test : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_stage1_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);
  }
  void TearDown() override { std::filesystem::remove(db_path_); }

  Store OpenAndSeedStore() {
    auto store = Store::Open(db_path_);
    EXPECT_TRUE(store.has_value()) << store.error();

    store->UpsertSymbols(std::vector<SymbolMeta>{
        SymbolMeta{.symbol = "GOOD",
                   .name = "Good Co",
                   .exchange = "XNAS",
                   .sector = "",
                   .figi = "",
                   .active = true},
        SymbolMeta{.symbol = "FLAT",
                   .name = "Flat Co",
                   .exchange = "XNAS",
                   .sector = "",
                   .figi = "",
                   .active = true},
        SymbolMeta{.symbol = "BAD",
                   .name = "Bad Co",
                   .exchange = "XNAS",
                   .sector = "",
                   .figi = "",
                   .active = true},
    });
    store->UpsertDailyBars(MakeTrendingBars("GOOD", /*volume_spike_on_last_day=*/true));
    store->UpsertDailyBars(MakeFlatBars("FLAT", 100.0, 500'000.0));
    store->UpsertDailyBars(MakeFlatBars("BAD", 2.0, 500'000.0));
    return std::move(*store);
  }

  std::filesystem::path db_path_;
};

TEST_F(Stage1Test, CreatesRunWithConfigHashAndCodeVersion) {
  Store store = OpenAndSeedStore();
  const Config config = MakeConfig();
  const auto result = RunStage1(store, config, DateAt(kBarCount - 1));
  ASSERT_TRUE(result.has_value()) << result.error();

  const auto runs = store.ListRuns(1);
  ASSERT_EQ(runs.size(), 1U);
  EXPECT_EQ(runs[0].run_id, result->run_id);
  EXPECT_EQ(runs[0].kind, "scan");
  EXPECT_EQ(runs[0].config_hash, ConfigHash(config));
  EXPECT_EQ(runs[0].code_version, kOnyxVersion);
}

TEST_F(Stage1Test, UniverseExcludesSymbolBelowMinPrice) {
  Store store = OpenAndSeedStore();
  const auto result = RunStage1(store, MakeConfig(), DateAt(kBarCount - 1));
  ASSERT_TRUE(result.has_value()) << result.error();

  // GOOD and FLAT clear all eligibility gates; BAD fails min_price.
  EXPECT_EQ(result->universe_size, 2);
  EXPECT_EQ(result->screened, 2);
}

TEST_F(Stage1Test, SnapshotsPersistedForAllUniverseSymbolsSignalsOnlyWhereDetected) {
  Store store = OpenAndSeedStore();
  const auto result = RunStage1(store, MakeConfig(), DateAt(kBarCount - 1));
  ASSERT_TRUE(result.has_value()) << result.error();

  EXPECT_TRUE(store.GetIndicatorSnapshot(result->run_id, "GOOD").has_value());
  EXPECT_TRUE(store.GetIndicatorSnapshot(result->run_id, "FLAT").has_value());
  EXPECT_FALSE(store.GetIndicatorSnapshot(result->run_id, "BAD").has_value());

  EXPECT_FALSE(store.GetSignals(result->run_id, "GOOD").empty());
  EXPECT_TRUE(store.GetSignals(result->run_id, "FLAT").empty());
}

TEST_F(Stage1Test, OnlySymbolsWithSignalsBecomeCandidates) {
  Store store = OpenAndSeedStore();
  const auto result = RunStage1(store, MakeConfig(), DateAt(kBarCount - 1));
  ASSERT_TRUE(result.has_value()) << result.error();

  EXPECT_EQ(result->candidates, 1);
  const auto candidates = store.GetCandidates(result->run_id);
  ASSERT_EQ(candidates.size(), 1U);
  EXPECT_EQ(candidates[0].symbol, "GOOD");
  EXPECT_EQ(candidates[0].rank, 1);
  EXPECT_EQ(candidates[0].direction, Direction::kLong);
  EXPECT_EQ(candidates[0].promoting_signal, "volume_anomaly");
}

TEST_F(Stage1Test, DeterministicAcrossRepeatedRunsWithNewRunIdEachTime) {
  Store store = OpenAndSeedStore();
  const Config config = MakeConfig();
  const Date as_of = DateAt(kBarCount - 1);

  const auto first = RunStage1(store, config, as_of);
  ASSERT_TRUE(first.has_value()) << first.error();
  const auto second = RunStage1(store, config, as_of);
  ASSERT_TRUE(second.has_value()) << second.error();

  EXPECT_NE(first->run_id, second->run_id);

  const auto first_candidates = store.GetCandidates(first->run_id);
  const auto second_candidates = store.GetCandidates(second->run_id);
  ASSERT_EQ(first_candidates.size(), second_candidates.size());
  for (std::size_t i = 0; i < first_candidates.size(); ++i) {
    EXPECT_EQ(first_candidates[i].symbol, second_candidates[i].symbol);
    EXPECT_DOUBLE_EQ(first_candidates[i].score, second_candidates[i].score);
    EXPECT_EQ(first_candidates[i].direction, second_candidates[i].direction);
  }
}

}  // namespace
}  // namespace onyx::pipeline
