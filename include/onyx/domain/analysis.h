#pragma once

#include <map>
#include <string>
#include <vector>

#include "onyx/domain/enums.h"

namespace onyx {

struct IndicatorSnapshot {
  double close;
  double sma20;
  double sma50;
  double sma200;
  double rsi14;
  double macd;
  double macd_signal;
  double macd_hist;
  double atr14;
  double obv;
  double rvol;
  double avg_dollar_volume_20d;
};

// Signal type ids are stable strings referenced by config and storage:
// sma_cross_20_50, sma_cross_50_200, rsi_reversal, macd_cross,
// volume_anomaly, sr_breakout, sr_bounce.
struct Signal {
  std::string type;
  Direction direction;
  double strength;
  Timeframe timeframe;
  std::string params_json;
};

struct Levels {
  double entry_low;
  double entry_high;
  double stop;
  std::vector<double> targets;
  double risk_reward;
  int hold_days_min;
  int hold_days_max;
};

struct MacroContext {
  std::string trend_regime;
  double realized_vol_pct;
  std::string vol_regime;
  std::map<std::string, double> sector_relative_strength;
};

}  // namespace onyx
