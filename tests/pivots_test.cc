#include "onyx/quant/pivots.h"

#include <array>
#include <chrono>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/domain/date.h"

namespace onyx::quant {
namespace {

// Synthetic 15-bar series with exactly two known pivot highs (index 3 = 108,
// index 8 = 109, both with k=2 strict-max neighborhoods) and two known pivot
// lows (index 5 = 70, index 11 = 65, both strict-min). No other bar in the
// series is a pivot at k=2.
constexpr std::array<double, 15> kHigh = {100, 101, 102, 108, 102, 101, 100, 101,
                                          109, 101, 100, 99,  98,  97,  96};
constexpr std::array<double, 15> kLow = {80, 81, 82, 83, 84, 70, 84, 83,
                                         82, 81, 80, 65, 82, 83, 84};

std::vector<DailyBar> BuildFixture() {
  const Date base{std::chrono::year{2024}, std::chrono::month{1}, std::chrono::day{1}};
  std::vector<DailyBar> bars;
  bars.reserve(kHigh.size());
  for (size_t i = 0; i < kHigh.size(); ++i) {
    DailyBar bar{};
    bar.symbol = "TEST";
    bar.date = Date{std::chrono::sys_days{base} + std::chrono::days{static_cast<int>(i)}};
    bar.open = kLow[i];
    bar.high = kHigh[i];
    bar.low = kLow[i];
    bar.close = kLow[i];
    bar.volume = 1'000'000.0;
    bars.push_back(bar);
  }
  return bars;
}

TEST(ComputeSrZonesTest, NoMergeWhenPivotsAreFarApart) {
  // merge threshold = 0.5 * 4.0 = 2.0: 65 and 70 are 5 apart (no merge), 70
  // and 108 are 38 apart (no merge), 108 and 109 are 1 apart (merge).
  const auto zones = ComputeSrZones(BuildFixture(), /*k=*/2, /*window=*/15,
                                    /*merge_atr_mult=*/0.5, /*atr14_latest=*/4.0);
  ASSERT_EQ(zones.size(), 3U);
  EXPECT_DOUBLE_EQ(zones[0].low, 65.0);
  EXPECT_DOUBLE_EQ(zones[0].high, 65.0);
  EXPECT_EQ(zones[0].touch_count, 1);
  EXPECT_DOUBLE_EQ(zones[1].low, 70.0);
  EXPECT_DOUBLE_EQ(zones[1].high, 70.0);
  EXPECT_EQ(zones[1].touch_count, 1);
  EXPECT_DOUBLE_EQ(zones[2].low, 108.0);
  EXPECT_DOUBLE_EQ(zones[2].high, 109.0);
  EXPECT_EQ(zones[2].touch_count, 2);
}

TEST(ComputeSrZonesTest, ChainMergesAllPivotsWithWideThreshold) {
  // merge threshold = 0.5 * 100.0 = 50.0: every consecutive gap (5, 38, 1) is
  // within threshold, so single-linkage merging chains all four pivots into
  // one zone.
  const auto zones = ComputeSrZones(BuildFixture(), /*k=*/2, /*window=*/15,
                                    /*merge_atr_mult=*/0.5, /*atr14_latest=*/100.0);
  ASSERT_EQ(zones.size(), 1U);
  EXPECT_DOUBLE_EQ(zones[0].low, 65.0);
  EXPECT_DOUBLE_EQ(zones[0].high, 109.0);
  EXPECT_EQ(zones[0].touch_count, 4);
}

TEST(ComputeSrZonesTest, WindowExcludesPivotsOutsideTheLookback) {
  // window=5 restricts pivot centers to indices [max(k, n-5), n-k) = [10,
  // 13): only the pivot low at index 11 (65) remains: the pivot highs at
  // indices 3 and 8 fall outside the window, and no bar in [10,12] is a
  // pivot high.
  const auto zones = ComputeSrZones(BuildFixture(), /*k=*/2, /*window=*/5,
                                    /*merge_atr_mult=*/0.5, /*atr14_latest=*/4.0);
  ASSERT_EQ(zones.size(), 1U);
  EXPECT_DOUBLE_EQ(zones[0].low, 65.0);
  EXPECT_DOUBLE_EQ(zones[0].high, 65.0);
  EXPECT_EQ(zones[0].touch_count, 1);
}

TEST(ComputeSrZonesTest, EmptyBarsYieldNoZones) {
  const std::vector<DailyBar> bars;
  const auto zones = ComputeSrZones(bars, /*k=*/2, /*window=*/15, /*merge_atr_mult=*/0.5,
                                    /*atr14_latest=*/4.0);
  EXPECT_TRUE(zones.empty());
}

}  // namespace
}  // namespace onyx::quant
