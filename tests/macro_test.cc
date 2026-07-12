#include "onyx/quant/macro.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/domain/market.h"

namespace onyx::quant {
namespace {

Date DatePlus(int n) {
  const auto base = std::chrono::sys_days{std::chrono::year{2022} / std::chrono::January / 1};
  return std::chrono::year_month_day{base + std::chrono::days{n}};
}

MacroConfig MakeConfig(std::vector<std::string> etfs = {}) {
  MacroConfig config;
  config.counter_trend_penalty = 0.5;
  config.sector_tailwind_bonus = 0.10;
  config.spy_symbol = "SPY";
  config.sector_etfs = std::move(etfs);
  return config;
}

class MacroTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_macro_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);
  }
  void TearDown() override { std::filesystem::remove(db_path_); }

  Store OpenStore() {
    auto store = Store::Open(db_path_);
    EXPECT_TRUE(store.has_value()) << store.error();
    return std::move(*store);
  }

  static void Seed(Store& store, const std::string& symbol, const std::vector<double>& closes,
                   int start) {
    std::vector<DailyBar> bars;
    bars.reserve(closes.size());
    for (std::size_t i = 0; i < closes.size(); ++i) {
      DailyBar bar{};
      bar.symbol = symbol;
      bar.date = DatePlus(start + static_cast<int>(i));
      bar.open = closes[i];
      bar.high = closes[i];
      bar.low = closes[i];
      bar.close = closes[i];
      bar.volume = 1'000'000.0;
      bar.vwap = closes[i];
      bars.push_back(bar);
    }
    store.UpsertDailyBars(bars);
  }

  std::filesystem::path db_path_;
};

TEST_F(MacroTest, RiskOnWhenPriceAboveRisingSmas) {
  Store store = OpenStore();
  std::vector<double> closes;
  closes.reserve(250);
  for (int i = 0; i < 250; ++i) {
    closes.push_back(100.0 + i);
  }
  Seed(store, "SPY", closes, 0);
  const MacroContext macro = ComputeMacroContext(store, DatePlus(249), MakeConfig());
  EXPECT_EQ(macro.trend_regime, "risk_on");
}

TEST_F(MacroTest, RiskOffWhenPriceBelowFallingSmas) {
  Store store = OpenStore();
  std::vector<double> closes;
  closes.reserve(250);
  for (int i = 0; i < 250; ++i) {
    closes.push_back(349.0 - i);
  }
  Seed(store, "SPY", closes, 0);
  const MacroContext macro = ComputeMacroContext(store, DatePlus(249), MakeConfig());
  EXPECT_EQ(macro.trend_regime, "risk_off");
}

TEST_F(MacroTest, NeutralWhenFlat) {
  Store store = OpenStore();
  const std::vector<double> closes(250, 100.0);
  Seed(store, "SPY", closes, 0);
  const MacroContext macro = ComputeMacroContext(store, DatePlus(249), MakeConfig());
  EXPECT_EQ(macro.trend_regime, "neutral");
}

TEST_F(MacroTest, InsufficientHistoryDegradesToNeutral) {
  Store store = OpenStore();
  const std::vector<double> closes(10, 100.0);
  Seed(store, "SPY", closes, 0);
  const MacroContext macro = ComputeMacroContext(store, DatePlus(9), MakeConfig({"XLK"}));
  EXPECT_EQ(macro.trend_regime, "neutral");
  EXPECT_EQ(macro.vol_regime, "normal");
  EXPECT_DOUBLE_EQ(macro.realized_vol_pct, 0.0);
  EXPECT_TRUE(macro.sector_relative_strength.empty());
}

// Builds a 220-bar SPY series whose last 20 daily log returns alternate +/-r,
// giving an exactly-known annualized realized volatility.
std::vector<double> VolSeries(double target_vol_pct) {
  const double r = target_vol_pct / (std::sqrt(20.0 / 19.0) * std::sqrt(252.0) * 100.0);
  std::vector<double> closes(200, 100.0);
  closes.reserve(220);
  double c = 100.0;
  for (int k = 1; k <= 20; ++k) {
    const double sign = (k % 2 == 1) ? 1.0 : -1.0;
    c *= std::exp(sign * r);
    closes.push_back(c);
  }
  return closes;
}

TEST_F(MacroTest, VolRegimeBands) {
  struct Case {
    double target;
    const char* regime;
  };
  const std::array<Case, 4> cases = {{{.target = 12.0, .regime = "low"},
                                      {.target = 15.5, .regime = "normal"},
                                      {.target = 24.5, .regime = "normal"},
                                      {.target = 30.0, .regime = "high"}}};
  for (const Case& c : cases) {
    Store store = OpenStore();
    store.DeleteDailyBars("SPY");
    Seed(store, "SPY", VolSeries(c.target), 0);
    const MacroContext macro = ComputeMacroContext(store, DatePlus(219), MakeConfig());
    EXPECT_NEAR(macro.realized_vol_pct, c.target, 1e-6) << "target " << c.target;
    EXPECT_EQ(macro.vol_regime, c.regime) << "target " << c.target;
  }
}

TEST_F(MacroTest, SectorRelativeStrengthArithmetic) {
  Store store = OpenStore();
  std::vector<double> spy(220, 100.0);
  spy[219] = 110.0;  // 21-bar return vs spy[198]=100 => +0.10
  Seed(store, "SPY", spy, 0);

  std::vector<double> xlk(22, 100.0);
  xlk[21] = 115.0;  // 21-bar return vs xlk[0]=100 => +0.15
  Seed(store, "XLK", xlk, 198);

  const MacroContext macro = ComputeMacroContext(store, DatePlus(219), MakeConfig({"XLK", "XLE"}));
  ASSERT_TRUE(macro.sector_relative_strength.contains("XLK"));
  EXPECT_NEAR(macro.sector_relative_strength.at("XLK"), 0.05, 1e-9);
  EXPECT_FALSE(macro.sector_relative_strength.contains("XLE"));
}

}  // namespace
}  // namespace onyx::quant
