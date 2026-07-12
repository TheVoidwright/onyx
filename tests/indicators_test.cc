#include "onyx/quant/indicators.h"

#include <array>
#include <chrono>
#include <cmath>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/domain/date.h"

namespace onyx::quant {
namespace {

// 80-session synthetic OHLCV fixture (deterministic, seeded generator) used
// across all golden-value checks below. Golden values are computed
// independently in Python from the textbook formulas (Wilder smoothing for
// RSI/ATR, ta-lib's documented "default compatibility" EMA seeding for
// MACD - see below), never by calling ta-lib itself, then cross-checked
// against a scratch ta-lib run to confirm the smoothing/seeding convention
// (both agreed to ~1e-11, far inside the tolerances asserted here).
constexpr std::array<double, 80> kOpen = {
    100.0,    99.2623,  101.3734, 101.68,   102.9615, 103.704,  104.3707, 105.0595, 106.4963,
    106.5105, 106.0599, 105.4865, 106.0423, 106.2854, 105.4463, 104.7353, 103.4783, 103.585,
    101.5496, 100.7309, 99.7242,  98.6018,  97.6719,  98.4145,  97.5728,  96.6844,  95.5352,
    95.4597,  95.1987,  94.7338,  95.2523,  95.9753,  95.9456,  96.3719,  95.9604,  96.9221,
    99.2036,  99.1354,  99.8445,  100.9505, 102.7446, 103.2826, 104.9653, 105.2296, 105.0848,
    107.2273, 107.0569, 107.2919, 107.9173, 106.6275, 107.1091, 106.6317, 106.9475, 105.0133,
    104.9009, 103.7114, 102.414,  101.9901, 100.9323, 101.1718, 99.3901,  98.8877,  98.1757,
    98.0694,  97.5959,  95.4879,  96.7868,  96.1645,  96.322,   96.7245,  96.2232,  97.3068,
    98.5054,  99.8226,  98.9482,  101.5745, 101.5147, 102.4173, 103.8268, 104.4068,
};
constexpr std::array<double, 80> kHigh = {
    100.3667, 101.8054, 102.0576, 103.6621, 104.3791, 104.7009, 105.5014, 106.687,  107.0803,
    106.9782, 106.3888, 106.5057, 106.6058, 106.8979, 106.0764, 105.1388, 103.8421, 104.1242,
    101.9324, 101.2065, 99.9446,  99.3006,  98.715,   99.0749,  98.1875,  97.1957,  95.7485,
    95.9795,  95.9864,  95.3658,  96.5303,  96.1477,  96.4841,  96.5307,  97.3386,  99.4748,
    99.8438,  100.3812, 101.625,  103.3313, 103.6674, 105.4771, 105.7432, 105.9073, 107.5588,
    107.4643, 107.5771, 108.5577, 108.4346, 107.2755, 107.2742, 107.3933, 107.5024, 105.6785,
    105.2942, 104.0137, 103.1428, 102.1846, 101.506,  101.6243, 100.0079, 99.3636,  98.4727,
    98.7856,  97.8025,  97.2067,  97.4469,  97.1023,  96.9886,  96.9747,  97.801,   98.7018,
    100.1273, 100.2842, 102.3739, 102.1893, 102.9676, 103.9346, 105.0858, 107.0702,
};
constexpr std::array<double, 80> kLow = {
    98.9781,  98.8308,  101.2282, 101.3633, 102.4437, 102.9311, 103.8841, 104.4349, 106.1677,
    105.8214, 105.2376, 104.9943, 105.8518, 105.3389, 103.9989, 103.0696, 103.3739, 101.2075,
    100.4865, 99.34,    98.1298,  97.4232,  96.8914,  97.2932,  96.4468,  95.1235,  94.9172,
    94.8754,  94.4856,  94.374,   94.4892,  95.7355,  95.3551,  95.3686,  95.6537,  96.3895,
    98.7698,  98.6866,  99.2072,  100.5628, 102.1138, 102.7831, 104.4923, 104.4676, 104.6412,
    106.8279, 106.9031, 106.977,  106.4366, 105.9416, 106.3632, 106.2016, 104.4661, 104.7331,
    103.5057, 102.2375, 101.4107, 100.8182, 100.8207, 98.6258,  98.2003,  97.4042,  97.7566,
    97.0612,  95.2804,  95.3747,  95.4187,  95.9933,  96.0727,  95.9198,  95.9918,  96.7688,
    98.18,    98.2629,  98.3928,  101.2501, 101.0267, 101.9237, 103.3971, 103.9775,
};
constexpr std::array<double, 80> kClose = {
    99.2623,  101.3734, 101.68,   102.9615, 103.704,  104.3707, 105.0595, 106.4963, 106.5105,
    106.0599, 105.4865, 106.0423, 106.2854, 105.4463, 104.7353, 103.4783, 103.585,  101.5496,
    100.7309, 99.7242,  98.6018,  97.6719,  98.4145,  97.5728,  96.6844,  95.5352,  95.4597,
    95.1987,  94.7338,  95.2523,  95.9753,  95.9456,  96.3719,  95.9604,  96.9221,  99.2036,
    99.1354,  99.8445,  100.9505, 102.7446, 103.2826, 104.9653, 105.2296, 105.0848, 107.2273,
    107.0569, 107.2919, 107.9173, 106.6275, 107.1091, 106.6317, 106.9475, 105.0133, 104.9009,
    103.7114, 102.414,  101.9901, 100.9323, 101.1718, 99.3901,  98.8877,  98.1757,  98.0694,
    97.5959,  95.4879,  96.7868,  96.1645,  96.322,   96.7245,  96.2232,  97.3068,  98.5054,
    99.8226,  98.9482,  101.5745, 101.5147, 102.4173, 103.8268, 104.4068, 106.6475,
};
constexpr std::array<double, 80> kVolume = {
    2524725.77, 1025959.29, 1012072.99, 1051876.23, 1061859.55, 1038048.96, 1054901.95, 2660546.56,
    1036876.44, 1044699.4,  1049377.88, 1028159.15, 996047.58,  990044.61,  2447627.94, 969325.42,
    943066.09,  971464.83,  961862.97,  954872.57,  942487.85,  2346483.72, 956598.11,  969274.53,
    984353.36,  1008212.94, 1016456.71, 1031623.16, 2563826.6,  1046585.36, 1049104.04, 1032423.31,
    1064844.06, 1037487.4,  1040334.09, 2609746.5,  1014059.05, 1001129.87, 995099.38,  982013.63,
    976733.54,  952043.54,  2352957.87, 951998.73,  963166.95,  949297.13,  937751.63,  945135.35,
    989878.75,  2459824.81, 984341.6,   1019901.51, 1006479.93, 1038038.27, 1023883.13, 1053925.26,
    2614161.52, 1048869.39, 1042694.79, 1059861.06, 1047574.04, 1019552.32, 1004149.23, 2459930.16,
    981582.34,  963124.78,  955851.31,  972306.07,  969402.42,  936658.52,  2359137.81, 960435.75,
    976167.64,  965489.64,  986354.06,  1003574.25, 996855.92,  2553704.67, 1040211.45, 1046502.44,
};
constexpr size_t kFixtureSize = kClose.size();

std::vector<DailyBar> BuildFixture() {
  const Date base{std::chrono::year{2024}, std::chrono::month{1}, std::chrono::day{1}};
  std::vector<DailyBar> bars;
  bars.reserve(kFixtureSize);
  for (size_t i = 0; i < kFixtureSize; ++i) {
    DailyBar bar{};
    bar.symbol = "TEST";
    bar.date = Date{std::chrono::sys_days{base} + std::chrono::days{static_cast<int>(i)}};
    bar.open = kOpen[i];
    bar.high = kHigh[i];
    bar.low = kLow[i];
    bar.close = kClose[i];
    bar.volume = kVolume[i];
    bar.vwap = kClose[i];
    bars.push_back(bar);
  }
  return bars;
}

TEST(ComputeIndicatorsTest, Sma20WarmupAndGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_TRUE(std::isnan(series.sma20[18]));
  EXPECT_NEAR(series.sma20[19], 103.727095, 1e-6);
  EXPECT_NEAR(series.sma20[20], 103.69407, 1e-6);
  EXPECT_NEAR(series.sma20[40], 97.64299, 1e-6);
  EXPECT_NEAR(series.sma20[58], 104.912495, 1e-6);
  EXPECT_NEAR(series.sma20[59], 104.74477, 1e-6);
}

TEST(ComputeIndicatorsTest, Sma50WarmupAndGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_TRUE(std::isnan(series.sma50[48]));
  EXPECT_NEAR(series.sma50[49], 101.690264, 1e-6);
  EXPECT_NEAR(series.sma50[50], 101.837652, 1e-6);
  EXPECT_NEAR(series.sma50[79], 101.26715, 1e-6);
}

TEST(ComputeIndicatorsTest, Sma200NeverWarmsUpOnAnEightyBarFixture) {
  const auto series = ComputeIndicators(BuildFixture());
  for (const double value : series.sma200) {
    EXPECT_TRUE(std::isnan(value));
  }
}

// RSI(14): Wilder smoothing. First average gain/loss is a simple average of
// the first 14 daily changes (indices 1..14); every subsequent bar folds in
// via avg = (avg_prev * 13 + current) / 14. RSI = 100 - 100 / (1 + avg_gain /
// avg_loss). This is ta-lib's documented convention for TA_RSI; tolerance is
// loosened to 1e-3 per the wave brief for smoothing-convention slack even
// though our hand calc agreed with a scratch ta-lib run to ~1e-11.
TEST(ComputeIndicatorsTest, Rsi14WarmupAndGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_TRUE(std::isnan(series.rsi14[13]));
  EXPECT_NEAR(series.rsi14[14], 75.764509, 1e-3);
  EXPECT_NEAR(series.rsi14[15], 67.199769, 1e-3);
  EXPECT_NEAR(series.rsi14[16], 67.535255, 1e-3);
  EXPECT_NEAR(series.rsi14[79], 71.671775, 1e-3);
}

// ATR(14): Wilder smoothing of the true range (max of high-low,
// |high-prevClose|, |low-prevClose|). First ATR is a simple average of the
// first 14 true ranges (indices 1..14); subsequent bars use
// atr = (atr_prev * 13 + tr) / 14, matching ta-lib's TA_ATR.
TEST(ComputeIndicatorsTest, Atr14WarmupAndGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_TRUE(std::isnan(series.atr14[13]));
  EXPECT_NEAR(series.atr14[14], 1.628564, 1e-3);
  EXPECT_NEAR(series.atr14[15], 1.660038, 1e-3);
  EXPECT_NEAR(series.atr14[16], 1.574907, 1e-3);
  EXPECT_NEAR(series.atr14[79], 1.888031, 1e-3);
}

TEST(ComputeIndicatorsTest, ObvHasNoWarmupAndMatchesGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_NEAR(series.obv[0], 2524725.77, 1e-6);
  EXPECT_NEAR(series.obv[1], 3550685.06, 1e-6);
  EXPECT_NEAR(series.obv[2], 4562758.05, 1e-6);
  EXPECT_NEAR(series.obv[3], 5614634.28, 1e-3);
  EXPECT_NEAR(series.obv[79], 5222947.77, 1e-3);
}

// MACD(12,26,9): fast/slow EMA(close) seeded per ta-lib's documented
// "default compatibility" convention - the fast (12) and slow (26) seed
// windows both end on the same bar (index 25): slow seed = SMA(close[0:26]),
// fast seed = SMA(close[14:26]) (the tail of the slow window, not
// close[0:12]). The signal line is a 9-period EMA of the MACD line, seeded
// with a simple average of the first 9 MACD values (indices 25..33). Output
// is only reported once the signal EMA has warmed up (index 33), even though
// the MACD line itself is computable from index 25.
TEST(ComputeIndicatorsTest, MacdWarmupAndGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_TRUE(std::isnan(series.macd[32]));
  EXPECT_TRUE(std::isnan(series.macd_signal[32]));
  EXPECT_TRUE(std::isnan(series.macd_hist[32]));

  EXPECT_NEAR(series.macd[33], -2.406856, 1e-6);
  EXPECT_NEAR(series.macd_signal[33], -2.628757, 1e-6);
  EXPECT_NEAR(series.macd_hist[33], 0.2219, 1e-6);

  EXPECT_NEAR(series.macd[34], -2.221467, 1e-6);
  EXPECT_NEAR(series.macd[35], -1.868903, 1e-6);

  EXPECT_NEAR(series.macd[79], 0.853306, 1e-6);
  EXPECT_NEAR(series.macd_signal[79], -0.226168, 1e-6);
  EXPECT_NEAR(series.macd_hist[79], 1.079474, 1e-6);
}

TEST(ComputeIndicatorsTest, RvolWarmupAndGoldenValues) {
  const auto series = ComputeIndicators(BuildFixture());
  EXPECT_TRUE(std::isnan(series.rvol[18]));
  EXPECT_NEAR(series.rvol[19], 0.769332, 1e-6);
  EXPECT_NEAR(series.rvol[20], 0.81105, 1e-6);
  EXPECT_NEAR(series.rvol[79], 0.864929, 1e-6);
}

TEST(MakeSnapshotTest, PopulatesCloseAndLatestIndicators) {
  const auto bars = BuildFixture();
  const auto series = ComputeIndicators(bars);
  const IndicatorSnapshot snapshot = MakeSnapshot(bars, series);

  EXPECT_DOUBLE_EQ(snapshot.close, bars.back().close);
  EXPECT_DOUBLE_EQ(snapshot.sma20, series.sma20.back());
  EXPECT_DOUBLE_EQ(snapshot.rsi14, series.rsi14.back());
  EXPECT_DOUBLE_EQ(snapshot.macd, series.macd.back());
  EXPECT_DOUBLE_EQ(snapshot.atr14, series.atr14.back());
  EXPECT_DOUBLE_EQ(snapshot.obv, series.obv.back());
}

TEST(MakeSnapshotTest, PopulatesAvgDollarVolumeOverTrailing20Bars) {
  const auto bars = BuildFixture();
  const auto series = ComputeIndicators(bars);
  const IndicatorSnapshot snapshot = MakeSnapshot(bars, series);

  double expected_adv = 0.0;
  for (size_t i = kFixtureSize - 20; i < kFixtureSize; ++i) {
    expected_adv += bars[i].close * bars[i].volume;
  }
  expected_adv /= 20.0;
  EXPECT_NEAR(snapshot.avg_dollar_volume_20d, expected_adv, 1e-6);
}

TEST(MakeSnapshotTest, EmptyBarsYieldsZeroedSnapshot) {
  const std::vector<DailyBar> bars;
  const IndicatorSeries series;
  const IndicatorSnapshot snapshot = MakeSnapshot(bars, series);
  EXPECT_EQ(snapshot.close, 0.0);
  EXPECT_EQ(snapshot.avg_dollar_volume_20d, 0.0);
}

}  // namespace
}  // namespace onyx::quant
