#include "onyx/quant/indicators.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

#include <ta-lib/ta_libc.h>

namespace onyx::quant {

namespace {

std::once_flag g_ta_lib_init_flag;

void EnsureTaLibInitialized() {
  std::call_once(g_ta_lib_init_flag, [] { TA_Initialize(); });
}

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Copies a ta-lib output buffer (valid for outReal[0..outNBElement)) into a
// vector of size n, NaN-padded before outBegIdx to stay index-aligned with
// the original input series.
std::vector<double> Align(int n, int out_beg_idx, int out_nb_element,
                          const std::vector<double>& raw) {
  std::vector<double> aligned(static_cast<size_t>(n), kNaN);
  for (int i = 0; i < out_nb_element; ++i) {
    aligned[static_cast<size_t>(out_beg_idx) + static_cast<size_t>(i)] =
        raw[static_cast<size_t>(i)];
  }
  return aligned;
}

std::vector<double> Sma(const std::vector<double>& in, int period) {
  const int n = static_cast<int>(in.size());
  std::vector<double> raw(static_cast<size_t>(n), 0.0);
  int out_beg_idx = 0;
  int out_nb_element = 0;
  TA_SMA(0, n - 1, in.data(), period, &out_beg_idx, &out_nb_element, raw.data());
  return Align(n, out_beg_idx, out_nb_element, raw);
}

}  // namespace

IndicatorSeries ComputeIndicators(std::span<const DailyBar> bars_ascending) {
  EnsureTaLibInitialized();

  const int n = static_cast<int>(bars_ascending.size());
  IndicatorSeries series;
  if (n == 0) {
    return series;
  }

  std::vector<double> closes(static_cast<size_t>(n));
  std::vector<double> highs(static_cast<size_t>(n));
  std::vector<double> lows(static_cast<size_t>(n));
  std::vector<double> volumes(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    closes[static_cast<size_t>(i)] = bars_ascending[static_cast<size_t>(i)].close;
    highs[static_cast<size_t>(i)] = bars_ascending[static_cast<size_t>(i)].high;
    lows[static_cast<size_t>(i)] = bars_ascending[static_cast<size_t>(i)].low;
    volumes[static_cast<size_t>(i)] = bars_ascending[static_cast<size_t>(i)].volume;
  }

  series.sma20 = Sma(closes, 20);
  series.sma50 = Sma(closes, 50);
  series.sma200 = Sma(closes, 200);

  {
    std::vector<double> raw(static_cast<size_t>(n), 0.0);
    int out_beg_idx = 0;
    int out_nb_element = 0;
    TA_RSI(0, n - 1, closes.data(), 14, &out_beg_idx, &out_nb_element, raw.data());
    series.rsi14 = Align(n, out_beg_idx, out_nb_element, raw);
  }

  {
    std::vector<double> raw_macd(static_cast<size_t>(n), 0.0);
    std::vector<double> raw_signal(static_cast<size_t>(n), 0.0);
    std::vector<double> raw_hist(static_cast<size_t>(n), 0.0);
    int out_beg_idx = 0;
    int out_nb_element = 0;
    TA_MACD(0, n - 1, closes.data(), 12, 26, 9, &out_beg_idx, &out_nb_element, raw_macd.data(),
            raw_signal.data(), raw_hist.data());
    series.macd = Align(n, out_beg_idx, out_nb_element, raw_macd);
    series.macd_signal = Align(n, out_beg_idx, out_nb_element, raw_signal);
    series.macd_hist = Align(n, out_beg_idx, out_nb_element, raw_hist);
  }

  {
    std::vector<double> raw(static_cast<size_t>(n), 0.0);
    int out_beg_idx = 0;
    int out_nb_element = 0;
    TA_ATR(0, n - 1, highs.data(), lows.data(), closes.data(), 14, &out_beg_idx, &out_nb_element,
           raw.data());
    series.atr14 = Align(n, out_beg_idx, out_nb_element, raw);
  }

  {
    std::vector<double> raw(static_cast<size_t>(n), 0.0);
    int out_beg_idx = 0;
    int out_nb_element = 0;
    TA_OBV(0, n - 1, closes.data(), volumes.data(), &out_beg_idx, &out_nb_element, raw.data());
    series.obv = Align(n, out_beg_idx, out_nb_element, raw);
  }

  {
    const std::vector<double> sma20_volume = Sma(volumes, 20);
    series.rvol.assign(static_cast<size_t>(n), kNaN);
    for (int i = 0; i < n; ++i) {
      const double denom = sma20_volume[static_cast<size_t>(i)];
      if (std::isnan(denom) or denom == 0.0) {
        continue;
      }
      series.rvol[static_cast<size_t>(i)] = volumes[static_cast<size_t>(i)] / denom;
    }
  }

  return series;
}

IndicatorSnapshot MakeSnapshot(std::span<const DailyBar> bars_ascending,
                               const IndicatorSeries& series) {
  IndicatorSnapshot snapshot{};
  if (bars_ascending.empty()) {
    return snapshot;
  }

  const size_t last = bars_ascending.size() - 1;
  snapshot.close = bars_ascending[last].close;
  snapshot.sma20 = series.sma20[last];
  snapshot.sma50 = series.sma50[last];
  snapshot.sma200 = series.sma200[last];
  snapshot.rsi14 = series.rsi14[last];
  snapshot.macd = series.macd[last];
  snapshot.macd_signal = series.macd_signal[last];
  snapshot.macd_hist = series.macd_hist[last];
  snapshot.atr14 = series.atr14[last];
  snapshot.obv = series.obv[last];
  snapshot.rvol = series.rvol[last];

  const size_t window_size = std::min<size_t>(20, bars_ascending.size());
  const auto window = bars_ascending.last(window_size);
  double dollar_volume_sum = 0.0;
  for (const auto& bar : window) {
    dollar_volume_sum += bar.close * bar.volume;
  }
  snapshot.avg_dollar_volume_20d = dollar_volume_sum / static_cast<double>(window_size);

  return snapshot;
}

}  // namespace onyx::quant
