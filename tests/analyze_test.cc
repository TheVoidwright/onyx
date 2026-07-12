#include <chrono>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/pipeline/analyze_symbol.h"

namespace onyx::pipeline {
namespace {

constexpr int kBarCount = 300;
const Date kBaseDate{std::chrono::year{2024}, std::chrono::month{1}, std::chrono::day{2}};

Date DateAt(int i) { return Date{std::chrono::sys_days{kBaseDate} + std::chrono::days{i}}; }

// See stage1_test.cc for why a smooth uptrend plus a single volume spike
// deterministically fires exactly the volume_anomaly detector.
std::vector<DailyBar> MakeTrendingBars(const std::string& symbol) {
  std::vector<DailyBar> bars;
  bars.reserve(kBarCount);
  double close = 100.0;
  for (int i = 0; i < kBarCount; ++i) {
    close += 0.05;
    const bool spike = i == kBarCount - 1;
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

std::vector<DailyBar> MakeFlatBars(const std::string& symbol) {
  std::vector<DailyBar> bars;
  bars.reserve(kBarCount);
  for (int i = 0; i < kBarCount; ++i) {
    DailyBar bar{};
    bar.symbol = symbol;
    bar.date = DateAt(i);
    bar.open = 100.0;
    bar.high = 100.3;
    bar.low = 99.7;
    bar.close = 100.0;
    bar.volume = 500'000.0;
    bar.vwap = 100.0;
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

void ExpectHasKeys(const nlohmann::json& object, std::initializer_list<const char*> keys) {
  for (const char* key : keys) {
    EXPECT_TRUE(object.contains(key)) << key;
  }
}

class AnalyzeSymbolTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_analyze_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);
  }
  void TearDown() override { std::filesystem::remove(db_path_); }

  Store OpenStore() {
    auto store = Store::Open(db_path_);
    EXPECT_TRUE(store.has_value()) << store.error();
    return std::move(*store);
  }

  std::filesystem::path db_path_;
};

TEST_F(AnalyzeSymbolTest, ErrorsWithNoDataMessageWhenStoreHasNoBars) {
  Store store = OpenStore();
  const auto result = AnalyzeSymbol(store, MakeConfig(), "GHOST", DateAt(kBarCount - 1));
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("no data for GHOST"), std::string::npos) << result.error();
  EXPECT_NE(result.error().find("onyx fetch"), std::string::npos) << result.error();
}

TEST_F(AnalyzeSymbolTest, ReturnsFullShapeWithSignalsAndLevelsWhenDetected) {
  Store store = OpenStore();
  store.UpsertDailyBars(MakeTrendingBars("GOOD"));

  const auto result = AnalyzeSymbol(store, MakeConfig(), "GOOD", DateAt(kBarCount - 1));
  ASSERT_TRUE(result.has_value()) << result.error();
  const nlohmann::json& j = *result;

  EXPECT_EQ(j.at("symbol").get<std::string>(), "GOOD");
  EXPECT_EQ(j.at("as_of").get<std::string>(), ToIso(DateAt(kBarCount - 1)));

  ExpectHasKeys(j.at("indicators"),
                {"close", "sma20", "sma50", "sma200", "rsi14", "macd", "macd_signal", "macd_hist",
                 "atr14", "obv", "rvol", "avg_dollar_volume_20d"});

  ASSERT_TRUE(j.at("signals").is_array());
  ASSERT_FALSE(j.at("signals").empty());
  const auto& signal = j.at("signals").front();
  EXPECT_EQ(signal.at("type").get<std::string>(), "volume_anomaly");
  EXPECT_EQ(signal.at("direction").get<std::string>(), "long");
  EXPECT_TRUE(signal.contains("strength"));
  EXPECT_EQ(signal.at("timeframe").get<std::string>(), "daily");
  EXPECT_TRUE(signal.at("params").is_object());

  ASSERT_FALSE(j.at("levels").is_null());
  ExpectHasKeys(j.at("levels"), {"entry_low", "entry_high", "stop", "targets", "risk_reward",
                                 "hold_days_min", "hold_days_max"});

  ExpectHasKeys(j.at("macro"), {"trend_regime", "realized_vol_pct", "vol_regime"});
  EXPECT_TRUE(j.at("zones").is_array());
}

TEST_F(AnalyzeSymbolTest, LevelsNullWhenNoSignalsDetected) {
  Store store = OpenStore();
  store.UpsertDailyBars(MakeFlatBars("FLAT"));

  const auto result = AnalyzeSymbol(store, MakeConfig(), "FLAT", DateAt(kBarCount - 1));
  ASSERT_TRUE(result.has_value()) << result.error();
  const nlohmann::json& j = *result;

  EXPECT_TRUE(j.at("signals").empty());
  EXPECT_TRUE(j.at("levels").is_null());
}

}  // namespace
}  // namespace onyx::pipeline
