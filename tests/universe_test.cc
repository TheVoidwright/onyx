#include "onyx/data/universe.h"

#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/domain/date.h"

namespace onyx::data {
namespace {

DailyBar MakeBar(const std::string& symbol, int day, double close, double volume) {
  DailyBar bar{};
  bar.symbol = symbol;
  bar.date = Date{std::chrono::year{2024}, std::chrono::month{1},
                  std::chrono::day{static_cast<unsigned>(day)}};
  bar.open = close;
  bar.high = close;
  bar.low = close;
  bar.close = close;
  bar.volume = volume;
  bar.vwap = close;
  return bar;
}

TEST(ComputeSymbolStatsTest, EmptySpanYieldsZeroedStats) {
  const std::vector<DailyBar> bars;
  const SymbolStats stats = ComputeSymbolStats(bars);
  EXPECT_EQ(stats.symbol, "");
  EXPECT_EQ(stats.last_close, 0.0);
  EXPECT_EQ(stats.avg_dollar_volume_20d, 0.0);
  EXPECT_EQ(stats.bar_count, 0);
}

TEST(ComputeSymbolStatsTest, UsesAllBarsWhenFewerThan20) {
  std::vector<DailyBar> bars;
  for (int i = 1; i <= 5; ++i) {
    bars.push_back(MakeBar("AAA", i, 10.0, 100.0));  // dollar volume 1000 each
  }
  const SymbolStats stats = ComputeSymbolStats(bars);
  EXPECT_EQ(stats.symbol, "AAA");
  EXPECT_EQ(stats.bar_count, 5);
  EXPECT_EQ(stats.last_close, 10.0);
  EXPECT_DOUBLE_EQ(stats.avg_dollar_volume_20d, 1000.0);
}

TEST(ComputeSymbolStatsTest, AdvUsesExactlyTrailing20Bars) {
  std::vector<DailyBar> bars;
  // First 5 bars have a huge dollar volume that must NOT be included in the
  // trailing-20 average.
  for (int i = 1; i <= 5; ++i) {
    bars.push_back(MakeBar("AAA", i, 1000.0, 1000000.0));
  }
  // Next 20 bars all have a known, constant dollar volume of 2000.
  for (int i = 6; i <= 25; ++i) {
    bars.push_back(MakeBar("AAA", i, 20.0, 100.0));
  }

  const SymbolStats stats = ComputeSymbolStats(bars);
  EXPECT_EQ(stats.bar_count, 25);
  EXPECT_EQ(stats.last_close, 20.0);
  EXPECT_DOUBLE_EQ(stats.avg_dollar_volume_20d, 2000.0);
}

UniverseConfig MakeConfig(int top_n = 10) {
  return UniverseConfig{
      .top_n = top_n,
      .min_price = 5.0,
      .min_avg_dollar_volume = 1'000'000.0,
      .min_history_bars = 250,
  };
}

SymbolStats MakeStats(std::string symbol, double last_close, double adv, int bar_count) {
  return SymbolStats{.symbol = std::move(symbol),
                     .last_close = last_close,
                     .avg_dollar_volume_20d = adv,
                     .bar_count = bar_count};
}

TEST(SelectUniverseTest, ExcludesSymbolsBelowMinPrice) {
  std::vector<SymbolStats> stats = {
      MakeStats("CHEAP", 1.0, 10'000'000.0, 300),
      MakeStats("OK", 10.0, 10'000'000.0, 300),
  };
  const auto universe = SelectUniverse(stats, MakeConfig());
  EXPECT_EQ(universe, std::vector<std::string>{"OK"});
}

TEST(SelectUniverseTest, ExcludesSymbolsBelowMinAvgDollarVolume) {
  std::vector<SymbolStats> stats = {
      MakeStats("ILLIQUID", 10.0, 500.0, 300),
      MakeStats("OK", 10.0, 10'000'000.0, 300),
  };
  const auto universe = SelectUniverse(stats, MakeConfig());
  EXPECT_EQ(universe, std::vector<std::string>{"OK"});
}

TEST(SelectUniverseTest, ExcludesSymbolsBelowMinHistoryBars) {
  std::vector<SymbolStats> stats = {
      MakeStats("TOONEW", 10.0, 10'000'000.0, 10),
      MakeStats("OK", 10.0, 10'000'000.0, 300),
  };
  const auto universe = SelectUniverse(stats, MakeConfig());
  EXPECT_EQ(universe, std::vector<std::string>{"OK"});
}

TEST(SelectUniverseTest, RanksSurvivorsByAdvDescending) {
  std::vector<SymbolStats> stats = {
      MakeStats("LOW", 10.0, 2'000'000.0, 300),
      MakeStats("HIGH", 10.0, 8'000'000.0, 300),
      MakeStats("MID", 10.0, 5'000'000.0, 300),
  };
  const auto universe = SelectUniverse(stats, MakeConfig());
  const std::vector<std::string> expected = {"HIGH", "MID", "LOW"};
  EXPECT_EQ(universe, expected);
}

TEST(SelectUniverseTest, TruncatesToTopN) {
  std::vector<SymbolStats> stats = {
      MakeStats("A", 10.0, 9'000'000.0, 300),
      MakeStats("B", 10.0, 8'000'000.0, 300),
      MakeStats("C", 10.0, 7'000'000.0, 300),
  };
  const auto universe = SelectUniverse(stats, MakeConfig(/*top_n=*/2));
  const std::vector<std::string> expected = {"A", "B"};
  EXPECT_EQ(universe, expected);
}

}  // namespace
}  // namespace onyx::data
