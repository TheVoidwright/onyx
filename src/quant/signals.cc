#include "onyx/quant/signals.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include <nlohmann/json.hpp>

namespace onyx::quant {

namespace {

double Clamp01(double value) { return std::clamp(value, 0.0, 1.0); }

bool IsUsable(double value) { return std::isfinite(value); }

// Cross detectors (SMA cross, MACD cross) scan backward from the latest bar
// over the last `recency_bars` sessions and return on the first (i.e. most
// recent) qualifying cross - "within last N sessions" means the crossing bar
// is one of the last N bars (bars_since_cross in [0, recency_bars)).

std::optional<Signal> DetectSmaCross(const std::vector<double>& fast,
                                     const std::vector<double>& slow,
                                     const std::vector<double>& atr14, int recency_bars,
                                     Timeframe timeframe, const std::string& type) {
  const int n = static_cast<int>(fast.size());
  const int latest = n - 1;
  if (latest < 1) {
    return std::nullopt;
  }
  if (not IsUsable(atr14[static_cast<size_t>(latest)]) or
      atr14[static_cast<size_t>(latest)] <= 0.0) {
    return std::nullopt;
  }

  for (int bars_since = 0; bars_since < recency_bars; ++bars_since) {
    const int j = latest - bars_since;
    const int prev = j - 1;
    if (prev < 0) {
      break;
    }
    if (not IsUsable(fast[static_cast<size_t>(j)]) or not IsUsable(slow[static_cast<size_t>(j)]) or
        not IsUsable(fast[static_cast<size_t>(prev)]) or
        not IsUsable(slow[static_cast<size_t>(prev)])) {
      break;  // further back is warm-up NaN too.
    }

    const bool cross_up = fast[static_cast<size_t>(prev)] <= slow[static_cast<size_t>(prev)] and
                          fast[static_cast<size_t>(j)] > slow[static_cast<size_t>(j)];
    const bool cross_down = fast[static_cast<size_t>(prev)] >= slow[static_cast<size_t>(prev)] and
                            fast[static_cast<size_t>(j)] < slow[static_cast<size_t>(j)];
    if (not cross_up and not cross_down) {
      continue;
    }

    const double fast_latest = fast[static_cast<size_t>(latest)];
    const double slow_latest = slow[static_cast<size_t>(latest)];
    const double strength =
        Clamp01(std::abs(fast_latest - slow_latest) / (0.5 * atr14[static_cast<size_t>(latest)]));

    nlohmann::json params;
    params["fast"] = fast_latest;
    params["slow"] = slow_latest;
    params["bars_since_cross"] = bars_since;

    return Signal{.type = type,
                  .direction = cross_up ? Direction::kLong : Direction::kShort,
                  .strength = strength,
                  .timeframe = timeframe,
                  .params_json = params.dump()};
  }
  return std::nullopt;
}

std::optional<Signal> DetectRsiReversal(std::span<const DailyBar> bars_ascending,
                                        const std::vector<double>& rsi14, int lookback_bars,
                                        double rsi_low, double rsi_high) {
  const int n = static_cast<int>(bars_ascending.size());
  const int latest = n - 1;
  if (latest < 1 or not IsUsable(rsi14[static_cast<size_t>(latest)])) {
    return std::nullopt;
  }

  const double close_latest = bars_ascending[static_cast<size_t>(latest)].close;
  const double close_prev = bars_ascending[static_cast<size_t>(latest - 1)].close;
  const bool up_day = close_latest > close_prev;
  const bool down_day = close_latest < close_prev;

  const int window_start = std::max(0, latest - lookback_bars + 1);
  double rsi_min = std::numeric_limits<double>::infinity();
  double rsi_max = -std::numeric_limits<double>::infinity();
  for (int i = window_start; i <= latest; ++i) {
    const double value = rsi14[static_cast<size_t>(i)];
    if (not IsUsable(value)) {
      continue;
    }
    rsi_min = std::min(rsi_min, value);
    rsi_max = std::max(rsi_max, value);
  }

  const double rsi_latest = rsi14[static_cast<size_t>(latest)];
  constexpr double kRsiStrengthDivisor = 15.0;

  if (up_day and rsi_min < rsi_low and rsi_latest > rsi_low) {
    nlohmann::json params;
    params["rsi_min"] = rsi_min;
    params["rsi_latest"] = rsi_latest;
    params["rsi_low"] = rsi_low;
    return Signal{.type = "rsi_reversal",
                  .direction = Direction::kLong,
                  .strength = Clamp01((rsi_low - rsi_min) / kRsiStrengthDivisor),
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  if (down_day and rsi_max > rsi_high and rsi_latest < rsi_high) {
    nlohmann::json params;
    params["rsi_max"] = rsi_max;
    params["rsi_latest"] = rsi_latest;
    params["rsi_high"] = rsi_high;
    return Signal{.type = "rsi_reversal",
                  .direction = Direction::kShort,
                  .strength = Clamp01((rsi_max - rsi_high) / kRsiStrengthDivisor),
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  return std::nullopt;
}

// True if macd_hist has expanded (grown in magnitude, in the cross's
// direction) for expansion_bars consecutive steps ending at latest.
bool HistogramExpanding(const std::vector<double>& macd_hist, int latest, int expansion_bars,
                        bool cross_up) {
  for (int i = 0; i < expansion_bars; ++i) {
    const int a = latest - i;
    const int b = a - 1;
    if (b < 0 or not IsUsable(macd_hist[static_cast<size_t>(a)]) or
        not IsUsable(macd_hist[static_cast<size_t>(b)])) {
      return false;
    }
    const bool step_ok =
        cross_up ? macd_hist[static_cast<size_t>(a)] > macd_hist[static_cast<size_t>(b)]
                 : macd_hist[static_cast<size_t>(a)] < macd_hist[static_cast<size_t>(b)];
    if (not step_ok) {
      return false;
    }
  }
  return true;
}

std::optional<Signal> DetectMacdCross(const std::vector<double>& macd,
                                      const std::vector<double>& macd_signal,
                                      const std::vector<double>& macd_hist,
                                      const std::vector<double>& atr14, int recency_bars,
                                      int expansion_bars) {
  const int n = static_cast<int>(macd.size());
  const int latest = n - 1;
  if (latest < 1) {
    return std::nullopt;
  }
  if (not IsUsable(atr14[static_cast<size_t>(latest)]) or
      atr14[static_cast<size_t>(latest)] <= 0.0) {
    return std::nullopt;
  }

  for (int bars_since = 0; bars_since < recency_bars; ++bars_since) {
    const int j = latest - bars_since;
    const int prev = j - 1;
    if (prev < 0) {
      break;
    }
    if (not IsUsable(macd[static_cast<size_t>(j)]) or
        not IsUsable(macd_signal[static_cast<size_t>(j)]) or
        not IsUsable(macd[static_cast<size_t>(prev)]) or
        not IsUsable(macd_signal[static_cast<size_t>(prev)])) {
      break;
    }

    const bool cross_up =
        macd[static_cast<size_t>(prev)] <= macd_signal[static_cast<size_t>(prev)] and
        macd[static_cast<size_t>(j)] > macd_signal[static_cast<size_t>(j)];
    const bool cross_down =
        macd[static_cast<size_t>(prev)] >= macd_signal[static_cast<size_t>(prev)] and
        macd[static_cast<size_t>(j)] < macd_signal[static_cast<size_t>(j)];
    if (not cross_up and not cross_down) {
      continue;
    }

    if (not HistogramExpanding(macd_hist, latest, expansion_bars, cross_up)) {
      continue;
    }

    const double hist_latest = macd_hist[static_cast<size_t>(latest)];
    const double strength =
        Clamp01(std::abs(hist_latest) / (0.25 * atr14[static_cast<size_t>(latest)]));

    nlohmann::json params;
    params["macd_hist"] = hist_latest;
    params["bars_since_cross"] = bars_since;

    return Signal{.type = "macd_cross",
                  .direction = cross_up ? Direction::kLong : Direction::kShort,
                  .strength = strength,
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  return std::nullopt;
}

std::optional<Signal> DetectVolumeAnomaly(std::span<const DailyBar> bars_ascending,
                                          const std::vector<double>& rvol,
                                          const std::vector<double>& obv, double threshold,
                                          int slope_bars) {
  const int n = static_cast<int>(bars_ascending.size());
  const int latest = n - 1;
  if (latest < 1) {
    return std::nullopt;
  }
  if (not IsUsable(rvol[static_cast<size_t>(latest)]) or
      rvol[static_cast<size_t>(latest)] < threshold) {
    return std::nullopt;
  }

  const double close_latest = bars_ascending[static_cast<size_t>(latest)].close;
  const double close_prev = bars_ascending[static_cast<size_t>(latest - 1)].close;
  const bool up_day = close_latest > close_prev;
  const bool down_day = close_latest < close_prev;
  if (not up_day and not down_day) {
    return std::nullopt;
  }

  const int slope_start = latest - slope_bars;
  if (slope_start < 0 or not IsUsable(obv[static_cast<size_t>(slope_start)]) or
      not IsUsable(obv[static_cast<size_t>(latest)])) {
    return std::nullopt;
  }
  const double obv_slope = obv[static_cast<size_t>(latest)] - obv[static_cast<size_t>(slope_start)];

  std::optional<Direction> direction;
  if (up_day and obv_slope > 0.0) {
    direction = Direction::kLong;
  } else if (down_day and obv_slope < 0.0) {
    direction = Direction::kShort;
  } else {
    return std::nullopt;
  }

  const double rvol_latest = rvol[static_cast<size_t>(latest)];
  nlohmann::json params;
  params["rvol"] = rvol_latest;
  params["obv_slope"] = obv_slope;

  return Signal{.type = "volume_anomaly",
                .direction = *direction,
                .strength = Clamp01((rvol_latest - 1.0) / 3.0),
                .timeframe = Timeframe::kDaily,
                .params_json = params.dump()};
}

std::optional<Signal> DetectSrBreakout(std::span<const DailyBar> bars_ascending,
                                       std::span<const SrZone> zones,
                                       const std::vector<double>& rvol, double threshold) {
  const int n = static_cast<int>(bars_ascending.size());
  const int latest = n - 1;
  if (latest < 1) {
    return std::nullopt;
  }
  if (not IsUsable(rvol[static_cast<size_t>(latest)]) or
      rvol[static_cast<size_t>(latest)] < threshold) {
    return std::nullopt;
  }

  const double close_latest = bars_ascending[static_cast<size_t>(latest)].close;
  const double close_prev = bars_ascending[static_cast<size_t>(latest - 1)].close;

  const SrZone* best_long = nullptr;
  const SrZone* best_short = nullptr;
  for (const auto& zone : zones) {
    if (close_latest > zone.high and close_prev <= zone.high) {
      if (best_long == nullptr or zone.high > best_long->high) {
        best_long = &zone;
      }
    }
    if (close_latest < zone.low and close_prev >= zone.low) {
      if (best_short == nullptr or zone.low > best_short->low) {
        best_short = &zone;
      }
    }
  }

  const double rvol_latest = rvol[static_cast<size_t>(latest)];
  const double strength = Clamp01(rvol_latest / 3.0);

  if (best_long != nullptr) {
    nlohmann::json params;
    params["zone_low"] = best_long->low;
    params["zone_high"] = best_long->high;
    params["rvol"] = rvol_latest;
    return Signal{.type = "sr_breakout",
                  .direction = Direction::kLong,
                  .strength = strength,
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  if (best_short != nullptr) {
    nlohmann::json params;
    params["zone_low"] = best_short->low;
    params["zone_high"] = best_short->high;
    params["rvol"] = rvol_latest;
    return Signal{.type = "sr_breakout",
                  .direction = Direction::kShort,
                  .strength = strength,
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  return std::nullopt;
}

std::optional<Signal> DetectSrBounce(std::span<const DailyBar> bars_ascending,
                                     std::span<const SrZone> zones, const std::vector<double>& rvol,
                                     double touch_atr_mult, double atr14_latest) {
  const int n = static_cast<int>(bars_ascending.size());
  const int latest = n - 1;
  if (latest < 1) {
    return std::nullopt;
  }
  if (not IsUsable(rvol[static_cast<size_t>(latest)])) {
    return std::nullopt;
  }
  if (not IsUsable(atr14_latest) or atr14_latest <= 0.0) {
    return std::nullopt;
  }

  const double tolerance = touch_atr_mult * atr14_latest;
  const double low_latest = bars_ascending[static_cast<size_t>(latest)].low;
  const double high_latest = bars_ascending[static_cast<size_t>(latest)].high;
  const double close_latest = bars_ascending[static_cast<size_t>(latest)].close;
  const double close_prev = bars_ascending[static_cast<size_t>(latest - 1)].close;

  const SrZone* best_long = nullptr;
  const SrZone* best_short = nullptr;
  for (const auto& zone : zones) {
    const bool touched_low =
        low_latest <= zone.high + tolerance and low_latest >= zone.low - tolerance;
    if (touched_low and close_latest > zone.high and close_prev > zone.high) {
      if (best_long == nullptr or zone.high > best_long->high) {
        best_long = &zone;
      }
    }
    const bool touched_high =
        high_latest >= zone.low - tolerance and high_latest <= zone.high + tolerance;
    if (touched_high and close_latest < zone.low and close_prev < zone.low) {
      if (best_short == nullptr or zone.low < best_short->low) {
        best_short = &zone;
      }
    }
  }

  const double rvol_latest = rvol[static_cast<size_t>(latest)];
  const double strength = Clamp01(rvol_latest / 3.0);

  if (best_long != nullptr) {
    nlohmann::json params;
    params["zone_low"] = best_long->low;
    params["zone_high"] = best_long->high;
    params["rvol"] = rvol_latest;
    return Signal{.type = "sr_bounce",
                  .direction = Direction::kLong,
                  .strength = strength,
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  if (best_short != nullptr) {
    nlohmann::json params;
    params["zone_low"] = best_short->low;
    params["zone_high"] = best_short->high;
    params["rvol"] = rvol_latest;
    return Signal{.type = "sr_bounce",
                  .direction = Direction::kShort,
                  .strength = strength,
                  .timeframe = Timeframe::kDaily,
                  .params_json = params.dump()};
  }
  return std::nullopt;
}

}  // namespace

std::vector<Signal> DetectSignals(std::span<const DailyBar> bars_ascending,
                                  const IndicatorSeries& series, std::span<const SrZone> zones,
                                  const SignalConfig& config) {
  std::vector<Signal> signals;

  if (auto s = DetectSmaCross(series.sma20, series.sma50, series.atr14, config.cross_recency_bars,
                              Timeframe::kDaily, "sma_cross_20_50")) {
    signals.push_back(*std::move(s));
  }
  if (auto s = DetectSmaCross(series.sma50, series.sma200, series.atr14, config.cross_recency_bars,
                              Timeframe::kWeekly, "sma_cross_50_200")) {
    signals.push_back(*std::move(s));
  }
  if (auto s = DetectRsiReversal(bars_ascending, series.rsi14, config.rsi_lookback_bars,
                                 config.rsi_low, config.rsi_high)) {
    signals.push_back(*std::move(s));
  }
  if (auto s = DetectMacdCross(series.macd, series.macd_signal, series.macd_hist, series.atr14,
                               config.cross_recency_bars, config.macd_hist_expansion_bars)) {
    signals.push_back(*std::move(s));
  }
  if (auto s = DetectVolumeAnomaly(bars_ascending, series.rvol, series.obv,
                                   config.rvol_anomaly_threshold, config.obv_slope_bars)) {
    signals.push_back(*std::move(s));
  }
  if (auto s =
          DetectSrBreakout(bars_ascending, zones, series.rvol, config.rvol_breakout_threshold)) {
    signals.push_back(*std::move(s));
  }
  const int latest = static_cast<int>(bars_ascending.size()) - 1;
  const double atr14_latest = latest >= 0 ? series.atr14[static_cast<size_t>(latest)]
                                          : std::numeric_limits<double>::quiet_NaN();
  if (auto s = DetectSrBounce(bars_ascending, zones, series.rvol, config.zone_touch_atr_mult,
                              atr14_latest)) {
    signals.push_back(*std::move(s));
  }

  return signals;
}

}  // namespace onyx::quant
