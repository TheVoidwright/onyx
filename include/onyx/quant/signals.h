#pragma once

#include <span>
#include <vector>

#include "onyx/domain/analysis.h"
#include "onyx/domain/market.h"
#include "onyx/quant/indicators.h"
#include "onyx/quant/pivots.h"

namespace onyx::quant {

// Pinned trigger-rule parameters (see plan "Quant engine" item 2). Defaults
// are the plan's pinned values; all are config-tunable at call sites.
struct SignalConfig {
  int cross_recency_bars = 3;
  int rsi_lookback_bars = 5;
  double rsi_low = 30.0;
  double rsi_high = 70.0;
  int macd_hist_expansion_bars = 2;
  double rvol_anomaly_threshold = 2.0;
  double rvol_breakout_threshold = 1.5;
  int obv_slope_bars = 10;
  int pivot_k = 5;
  int pivot_window = 60;
  double zone_merge_atr_mult = 0.5;
  double zone_touch_atr_mult = 0.25;
};

// Runs all seven detectors (sma_cross_20_50, sma_cross_50_200, rsi_reversal,
// macd_cross, volume_anomaly, sr_breakout, sr_bounce) and returns at most one
// Signal per detector: the strongest/most recent qualifying occurrence.
// zones must already reflect pivot_k/pivot_window/zone_merge_atr_mult (see
// ComputeSrZones) - this function only consumes them, it does not recompute
// them.
std::vector<Signal> DetectSignals(std::span<const DailyBar> bars_ascending,
                                  const IndicatorSeries& series, std::span<const SrZone> zones,
                                  const SignalConfig& config);

}  // namespace onyx::quant
