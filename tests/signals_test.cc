#include "onyx/quant/signals.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/domain/date.h"
#include "onyx/quant/indicators.h"
#include "onyx/quant/pivots.h"

namespace onyx::quant {
namespace {

const Date kBaseDate{std::chrono::year{2024}, std::chrono::month{1}, std::chrono::day{1}};

Date DateAt(int index) { return Date{std::chrono::sys_days{kBaseDate} + std::chrono::days{index}}; }

std::vector<DailyBar> BarsFromCloses(const std::vector<double>& closes, double volume = 1'000'000.0,
                                     double hl_offset = 1.0) {
  std::vector<DailyBar> bars;
  bars.reserve(closes.size());
  for (size_t i = 0; i < closes.size(); ++i) {
    DailyBar bar{};
    bar.symbol = "TEST";
    bar.date = DateAt(static_cast<int>(i));
    bar.open = closes[i];
    bar.high = closes[i] + hl_offset;
    bar.low = closes[i] - hl_offset;
    bar.close = closes[i];
    bar.volume = volume;
    bars.push_back(bar);
  }
  return bars;
}

// A decline (down_step per bar for n_down bars) followed by a rally (up_step
// per bar for n_up bars), optionally continued for n_extra more bars at
// extra_step. Used to construct SMA/MACD crosses whose recency relative to
// the latest bar can be controlled precisely.
std::vector<double> LinearCloses(int n_down, double start, double down_step, int n_up,
                                 double up_step, int n_extra = 0, double extra_step = 0.0) {
  std::vector<double> closes;
  double c = start;
  for (int i = 0; i < n_down; ++i) {
    closes.push_back(c);
    c -= down_step;
  }
  for (int i = 0; i < n_up; ++i) {
    c += up_step;
    closes.push_back(c);
  }
  for (int i = 0; i < n_extra; ++i) {
    c += extra_step;
    closes.push_back(c);
  }
  return closes;
}

// A noisy decline (net drift down per bar, with an overlaid sine oscillation
// large enough to produce occasional up days, so RSI does not saturate at
// exactly 0) followed by a short rally.
std::vector<double> NoisyDeclineThenRally(int n_down, double start, double drift, double amplitude,
                                          double frequency, int n_up, double up_step) {
  std::vector<double> closes;
  double c = start;
  for (int i = 0; i < n_down; ++i) {
    c += -drift + (amplitude * std::sin(static_cast<double>(i) * frequency));
    closes.push_back(c);
  }
  for (int i = 0; i < n_up; ++i) {
    c += up_step;
    closes.push_back(c);
  }
  return closes;
}

std::vector<DailyBar> VolumeAnomalyFixture(double last_bar_volume) {
  constexpr int kSize = 35;
  std::vector<DailyBar> bars;
  bars.reserve(kSize);
  for (int i = 0; i < kSize; ++i) {
    const double close = 100.0 + (static_cast<double>(i) * 0.5);
    DailyBar bar{};
    bar.symbol = "TEST";
    bar.date = DateAt(i);
    bar.open = close;
    bar.high = close + 1.0;
    bar.low = close - 1.0;
    bar.close = close;
    bar.volume = (i == kSize - 1) ? last_bar_volume : 1'000'000.0;
    bars.push_back(bar);
  }
  return bars;
}

// Piecewise-linear price path through (index, price) keypoints, used to
// build a series with clean, controllable swing highs/lows (for
// ComputeSrZones) leading into a final breakout or bounce bar.
std::vector<double> InterpolatedCloses(const std::vector<std::pair<int, double>>& keypoints) {
  std::vector<double> closes;
  for (size_t k = 0; k + 1 < keypoints.size(); ++k) {
    const int idx0 = keypoints[k].first;
    const double p0 = keypoints[k].second;
    const int idx1 = keypoints[k + 1].first;
    const double p1 = keypoints[k + 1].second;
    for (int i = idx0; i < idx1; ++i) {
      const double frac = static_cast<double>(i - idx0) / static_cast<double>(idx1 - idx0);
      closes.push_back(p0 + ((p1 - p0) * frac));
    }
  }
  closes.push_back(keypoints.back().second);
  return closes;
}

// Three oscillation cycles between a ~95 support band and a ~110 resistance
// band (swing pivots at k=5 merge into two SrZone bands with the default
// zone_merge_atr_mult), followed by a rally that closes above the resistance
// zone. The final bar's volume controls whether rvol clears
// rvol_breakout_threshold.
std::vector<DailyBar> SrBreakoutFixture(double last_bar_volume) {
  const std::vector<std::pair<int, double>> keypoints = {
      {0, 95.0},   {6, 110.0}, {12, 94.7},  {18, 110.3}, {24, 95.2},
      {30, 109.8}, {36, 95.5}, {41, 108.0}, {42, 115.0},
  };
  auto bars = BarsFromCloses(InterpolatedCloses(keypoints), 1'000'000.0, 0.3);
  bars.back().volume = last_bar_volume;
  return bars;
}

// Same oscillation as SrBreakoutFixture but stopping right at the approach
// to the support zone; the final bar's low/high/close are overridden to
// control the touch-and-close-back-above (or not) condition explicitly. The
// second-to-last bar's close (~97.9, well above the support zone) makes this
// a clean bounce: the prior close already sits above the zone before the
// dip-and-recover.
std::vector<DailyBar> SrBounceFixture(double last_close, double last_high, double last_low) {
  const std::vector<std::pair<int, double>> keypoints = {
      {0, 95.0}, {6, 110.0}, {12, 94.7}, {18, 110.3}, {24, 95.2}, {30, 109.8}, {36, 95.5},
  };
  auto bars = BarsFromCloses(InterpolatedCloses(keypoints), 1'000'000.0, 0.3);
  bars.back().close = last_close;
  bars.back().high = last_high;
  bars.back().low = last_low;
  return bars;
}

// Same shape as SrBounceFixture, but additionally overrides the
// second-to-last bar's close to sit at/inside the zone (rather than cleanly
// above it), and the final bar's volume to clear rvol_breakout_threshold.
// This constructs a marginal breakout-shaped bar: the prior close was still
// inside the zone, so this is a genuine sr_breakout, and the final bar's low
// also happens to fall within the touch band that (pre-fix) would make
// sr_bounce fire on the same bar/zone too.
std::vector<DailyBar> SrBreakoutShapedTouchFixture(double prior_close, double last_close,
                                                   double last_high, double last_low,
                                                   double last_bar_volume) {
  auto bars = SrBounceFixture(last_close, last_high, last_low);
  bars[bars.size() - 2].close = prior_close;
  bars.back().volume = last_bar_volume;
  return bars;
}

const Signal* FindSignal(const std::vector<Signal>& signals, const std::string& type) {
  for (const auto& signal : signals) {
    if (signal.type == type) {
      return &signal;
    }
  }
  return nullptr;
}

// --- sma_cross_20_50 --------------------------------------------------------

TEST(DetectSignalsTest, SmaCross20To50TriggersOnRecentCrossUp) {
  const auto bars = BarsFromCloses(LinearCloses(55, 150.0, 0.4, 15, 1.5));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "sma_cross_20_50");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kDaily);
  const double expected = std::clamp(
      std::abs(series.sma20.back() - series.sma50.back()) / (0.5 * series.atr14.back()), 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, SmaCross20To50DoesNotTriggerWhenRecencyExpired) {
  const auto bars = BarsFromCloses(LinearCloses(55, 150.0, 0.4, 15, 1.5, /*n_extra=*/5, 1.5));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "sma_cross_20_50"), nullptr);
}

// --- sma_cross_50_200 --------------------------------------------------------

TEST(DetectSignalsTest, SmaCross50To200TriggersOnRecentCrossUp) {
  const auto bars = BarsFromCloses(LinearCloses(190, 300.0, 0.2, 20, 5.0));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "sma_cross_50_200");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kWeekly);
  const double expected = std::clamp(
      std::abs(series.sma50.back() - series.sma200.back()) / (0.5 * series.atr14.back()), 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, SmaCross50To200DoesNotTriggerWhenRecencyExpired) {
  const auto bars = BarsFromCloses(LinearCloses(190, 300.0, 0.2, 20, 5.0, /*n_extra=*/5, 5.0));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "sma_cross_50_200"), nullptr);
}

// --- rsi_reversal ------------------------------------------------------------

TEST(DetectSignalsTest, RsiReversalTriggersOnOversoldBounceBack) {
  const auto bars = BarsFromCloses(NoisyDeclineThenRally(40, 100.0, 0.8, 2.0, 0.9, 1, 2.0));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "rsi_reversal");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kDaily);

  const int latest = static_cast<int>(series.rsi14.size()) - 1;
  double rsi_min = std::numeric_limits<double>::infinity();
  for (int i = std::max(0, latest - config.rsi_lookback_bars + 1); i <= latest; ++i) {
    rsi_min = std::min(rsi_min, series.rsi14[static_cast<size_t>(i)]);
  }
  const double expected = std::clamp((config.rsi_low - rsi_min) / 15.0, 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, RsiReversalDoesNotTriggerWhenRecencyExpired) {
  const auto bars = BarsFromCloses(NoisyDeclineThenRally(40, 100.0, 0.8, 2.0, 0.9, 8, 2.0));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "rsi_reversal"), nullptr);
}

// --- macd_cross ----------------------------------------------------------

TEST(DetectSignalsTest, MacdCrossTriggersOnRecentCrossWithExpandingHistogram) {
  const auto bars = BarsFromCloses(LinearCloses(40, 150.0, 0.3, 3, 1.0));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "macd_cross");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kDaily);
  const double expected =
      std::clamp(std::abs(series.macd_hist.back()) / (0.25 * series.atr14.back()), 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, MacdCrossDoesNotTriggerWhenRecencyExpired) {
  const auto bars = BarsFromCloses(LinearCloses(40, 150.0, 0.3, 3, 1.0, /*n_extra=*/5, 1.0));
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "macd_cross"), nullptr);
}

// --- volume_anomaly --------------------------------------------------------

TEST(DetectSignalsTest, VolumeAnomalyTriggersOnRvolSpikeWithAgreeingObv) {
  const auto bars = VolumeAnomalyFixture(3'000'000.0);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "volume_anomaly");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kDaily);
  const double expected = std::clamp((series.rvol.back() - 1.0) / 3.0, 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, VolumeAnomalyDoesNotTriggerWhenRvolBelowThreshold) {
  const auto bars = VolumeAnomalyFixture(1'700'000.0);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const std::vector<SrZone> zones;
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "volume_anomaly"), nullptr);
}

// --- sr_breakout -----------------------------------------------------------

TEST(DetectSignalsTest, SrBreakoutTriggersOnCloseBeyondZoneWithRvol) {
  const auto bars = SrBreakoutFixture(2'000'000.0);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const auto zones = ComputeSrZones(bars, config.pivot_k, config.pivot_window,
                                    config.zone_merge_atr_mult, series.atr14.back());
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "sr_breakout");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kDaily);
  const double expected = std::clamp(series.rvol.back() / 3.0, 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, SrBreakoutDoesNotTriggerWhenRvolBelowThreshold) {
  const auto bars = SrBreakoutFixture(1'200'000.0);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const auto zones = ComputeSrZones(bars, config.pivot_k, config.pivot_window,
                                    config.zone_merge_atr_mult, series.atr14.back());
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "sr_breakout"), nullptr);
}

// --- sr_bounce ---------------------------------------------------------------

TEST(DetectSignalsTest, SrBounceTriggersOnTouchAndCloseBackAboveZone) {
  const auto bars = SrBounceFixture(/*last_close=*/97.5, /*last_high=*/98.0, /*last_low=*/95.3);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const auto zones = ComputeSrZones(bars, config.pivot_k, config.pivot_window,
                                    config.zone_merge_atr_mult, series.atr14.back());
  const auto signals = DetectSignals(bars, series, zones, config);

  const Signal* sig = FindSignal(signals, "sr_bounce");
  ASSERT_NE(sig, nullptr);
  EXPECT_EQ(sig->direction, Direction::kLong);
  EXPECT_EQ(sig->timeframe, Timeframe::kDaily);
  const double expected = std::clamp(series.rvol.back() / 3.0, 0.0, 1.0);
  EXPECT_NEAR(sig->strength, expected, 1e-9);
}

TEST(DetectSignalsTest, SrBounceDoesNotTriggerWithoutCloseBackAboveZone) {
  const auto bars = SrBounceFixture(/*last_close=*/94.6, /*last_high=*/95.0, /*last_low=*/94.3);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const auto zones = ComputeSrZones(bars, config.pivot_k, config.pivot_window,
                                    config.zone_merge_atr_mult, series.atr14.back());
  const auto signals = DetectSignals(bars, series, zones, config);
  EXPECT_EQ(FindSignal(signals, "sr_bounce"), nullptr);
}

// Marginal bar: the prior close (94.5) still sits inside the support zone
// [94.4, 94.9], so this is a genuine sr_breakout (prior close <= zone.high,
// current close above it). The same bar's low (94.6) also falls within
// sr_bounce's touch band around the zone, so pre-fix this used to co-fire
// sr_bounce on the same zone/event too. The prior-inside-zone gate must
// suppress sr_bounce here while leaving sr_breakout unaffected.
TEST(DetectSignalsTest, SrBounceDoesNotCoFireWithBreakoutOnMarginalBar) {
  const auto bars = SrBreakoutShapedTouchFixture(/*prior_close=*/94.5, /*last_close=*/96.0,
                                                 /*last_high=*/96.5, /*last_low=*/94.6,
                                                 /*last_bar_volume=*/2'000'000.0);
  const auto series = ComputeIndicators(bars);
  const SignalConfig config;
  const auto zones = ComputeSrZones(bars, config.pivot_k, config.pivot_window,
                                    config.zone_merge_atr_mult, series.atr14.back());
  const auto signals = DetectSignals(bars, series, zones, config);

  EXPECT_EQ(FindSignal(signals, "sr_bounce"), nullptr);
  const Signal* breakout = FindSignal(signals, "sr_breakout");
  ASSERT_NE(breakout, nullptr);
  EXPECT_EQ(breakout->direction, Direction::kLong);
}

}  // namespace
}  // namespace onyx::quant
