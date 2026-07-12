#include "onyx/quant/pivots.h"

#include <algorithm>

namespace onyx::quant {

namespace {

std::vector<double> CollectPivotPrices(std::span<const DailyBar> bars_ascending, int k,
                                       int window) {
  std::vector<double> prices;
  const int n = static_cast<int>(bars_ascending.size());
  const int window_start = std::max(0, n - window);
  const int first = std::max(k, window_start);
  const int last = n - k;  // exclusive

  for (int i = first; i < last; ++i) {
    bool is_pivot_high = true;
    bool is_pivot_low = true;
    const double high_i = bars_ascending[static_cast<size_t>(i)].high;
    const double low_i = bars_ascending[static_cast<size_t>(i)].low;
    for (int j = i - k; j <= i + k; ++j) {
      if (j == i) {
        continue;
      }
      if (bars_ascending[static_cast<size_t>(j)].high >= high_i) {
        is_pivot_high = false;
      }
      if (bars_ascending[static_cast<size_t>(j)].low <= low_i) {
        is_pivot_low = false;
      }
    }
    if (is_pivot_high) {
      prices.push_back(high_i);
    }
    if (is_pivot_low) {
      prices.push_back(low_i);
    }
  }
  return prices;
}

}  // namespace

std::vector<SrZone> ComputeSrZones(std::span<const DailyBar> bars_ascending, int k, int window,
                                   double merge_atr_mult, double atr14_latest) {
  std::vector<double> prices = CollectPivotPrices(bars_ascending, k, window);
  std::ranges::sort(prices);

  const double merge_threshold = merge_atr_mult * atr14_latest;

  std::vector<SrZone> zones;
  for (const double price : prices) {
    if (!zones.empty() and (price - zones.back().high) <= merge_threshold) {
      zones.back().high = price;
      zones.back().touch_count += 1;
    } else {
      zones.push_back(SrZone{.low = price, .high = price, .touch_count = 1});
    }
  }
  return zones;
}

}  // namespace onyx::quant
