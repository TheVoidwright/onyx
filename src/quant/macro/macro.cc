#include "onyx/quant/macro.h"

#include <cmath>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace onyx::quant {
namespace {

constexpr int kSpyLookback = 250;
constexpr int kTrendMinBars = 200;
constexpr int kVolReturns = 20;
constexpr int kSectorReturnBars = 21;
constexpr double kTradingDaysPerYear = 252.0;

double SmaLastN(std::span<const DailyBar> bars, int n) {
  double sum = 0.0;
  const auto window = bars.last(static_cast<std::size_t>(n));
  for (const DailyBar& bar : window) {
    sum += bar.close;
  }
  return sum / static_cast<double>(n);
}

// Annualized realized volatility (%) from the last kVolReturns daily log
// returns, using the sample standard deviation (Bessel's correction).
double RealizedVolPct(std::span<const DailyBar> bars) {
  std::vector<double> returns;
  returns.reserve(kVolReturns);
  const std::size_t start = bars.size() - static_cast<std::size_t>(kVolReturns);
  for (std::size_t i = start; i < bars.size(); ++i) {
    returns.push_back(std::log(bars[i].close / bars[i - 1].close));
  }
  double mean = 0.0;
  for (const double r : returns) {
    mean += r;
  }
  mean /= static_cast<double>(returns.size());
  double variance = 0.0;
  for (const double r : returns) {
    variance += (r - mean) * (r - mean);
  }
  variance /= static_cast<double>(returns.size() - 1);
  return std::sqrt(variance) * std::sqrt(kTradingDaysPerYear) * 100.0;
}

// Simple return over the trailing kSectorReturnBars bars.
double TrailingReturn(std::span<const DailyBar> bars) {
  const double last = bars.back().close;
  const double past = bars[bars.size() - 1 - static_cast<std::size_t>(kSectorReturnBars)].close;
  return (last / past) - 1.0;
}

}  // namespace

MacroContext ComputeMacroContext(Store& store, Date as_of, const MacroConfig& config) {
  MacroContext context{.trend_regime = "neutral",
                       .realized_vol_pct = 0.0,
                       .vol_regime = "normal",
                       .sector_relative_strength = {}};

  const std::vector<DailyBar> spy = store.GetDailyBars(config.spy_symbol, as_of, kSpyLookback);

  if (std::cmp_greater_equal(spy.size(), kTrendMinBars)) {
    const double close = spy.back().close;
    const double sma50 = SmaLastN(spy, 50);
    const double sma200 = SmaLastN(spy, 200);
    if (close > sma50 and sma50 > sma200) {
      context.trend_regime = "risk_on";
    } else if (close < sma50 and sma50 < sma200) {
      context.trend_regime = "risk_off";
    } else {
      context.trend_regime = "neutral";
    }

    context.realized_vol_pct = RealizedVolPct(spy);
    if (context.realized_vol_pct < 15.0) {
      context.vol_regime = "low";
    } else if (context.realized_vol_pct > 25.0) {
      context.vol_regime = "high";
    } else {
      context.vol_regime = "normal";
    }
  }

  // Sector relative strength is independent of the trend/vol degrade: it needs
  // only kSectorReturnBars+1 bars for both SPY and the ETF. ETFs with
  // insufficient history are simply omitted.
  if (std::cmp_greater_equal(spy.size(), kSectorReturnBars + 1)) {
    const double spy_return = TrailingReturn(spy);
    for (const std::string& etf : config.sector_etfs) {
      const std::vector<DailyBar> etf_bars = store.GetDailyBars(etf, as_of, kSectorReturnBars + 1);
      if (std::cmp_greater_equal(etf_bars.size(), kSectorReturnBars + 1)) {
        context.sector_relative_strength[etf] = TrailingReturn(etf_bars) - spy_return;
      }
    }
  }

  return context;
}

}  // namespace onyx::quant
