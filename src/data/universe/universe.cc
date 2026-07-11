#include "onyx/data/universe.h"

#include <algorithm>
#include <utility>

namespace onyx::data {

SymbolStats ComputeSymbolStats(std::span<const DailyBar> bars_ascending) {
  if (bars_ascending.empty()) {
    return SymbolStats{
        .symbol = "", .last_close = 0.0, .avg_dollar_volume_20d = 0.0, .bar_count = 0};
  }

  const auto window_size = std::min<size_t>(20, bars_ascending.size());
  const auto window = bars_ascending.last(window_size);

  double dollar_volume_sum = 0.0;
  for (const auto& bar : window) {
    dollar_volume_sum += bar.close * bar.volume;
  }

  return SymbolStats{
      .symbol = bars_ascending.back().symbol,
      .last_close = bars_ascending.back().close,
      .avg_dollar_volume_20d = dollar_volume_sum / static_cast<double>(window_size),
      .bar_count = static_cast<int>(bars_ascending.size()),
  };
}

std::vector<std::string> SelectUniverse(std::vector<SymbolStats> stats,
                                        const UniverseConfig& config) {
  std::vector<SymbolStats> survivors;
  survivors.reserve(stats.size());
  for (auto& s : stats) {
    if (s.last_close >= config.min_price and
        s.avg_dollar_volume_20d >= config.min_avg_dollar_volume and
        s.bar_count >= config.min_history_bars) {
      survivors.push_back(std::move(s));
    }
  }

  std::ranges::sort(survivors, [](const SymbolStats& a, const SymbolStats& b) {
    return a.avg_dollar_volume_20d > b.avg_dollar_volume_20d;
  });

  if (std::cmp_greater(survivors.size(), config.top_n)) {
    survivors.resize(std::max(config.top_n, 0));
  }

  std::vector<std::string> result;
  result.reserve(survivors.size());
  for (auto& s : survivors) {
    result.push_back(std::move(s.symbol));
  }
  return result;
}

}  // namespace onyx::data
