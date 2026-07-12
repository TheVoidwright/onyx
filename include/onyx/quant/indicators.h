#pragma once

#include <span>
#include <vector>

#include "onyx/domain/analysis.h"
#include "onyx/domain/market.h"

namespace onyx::quant {

// One entry per input bar, index-aligned with the input span. Entries before
// an indicator's warm-up period are NaN.
struct IndicatorSeries {
  std::vector<double> sma20;
  std::vector<double> sma50;
  std::vector<double> sma200;
  std::vector<double> rsi14;
  std::vector<double> macd;
  std::vector<double> macd_signal;
  std::vector<double> macd_hist;
  std::vector<double> atr14;
  std::vector<double> obv;
  std::vector<double> rvol;  // volume / SMA20(volume)
};

IndicatorSeries ComputeIndicators(std::span<const DailyBar> bars_ascending);

// Latest-bar snapshot for persistence. Fills close and avg_dollar_volume_20d
// (mean of close * volume over the trailing 20 bars, or fewer if unavailable)
// in addition to the latest values already present in series.
IndicatorSnapshot MakeSnapshot(std::span<const DailyBar> bars_ascending,
                               const IndicatorSeries& series);

}  // namespace onyx::quant
