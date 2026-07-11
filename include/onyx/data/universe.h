#pragma once

#include <span>
#include <string>
#include <vector>

#include "onyx/domain/market.h"

// Deviation from the brainstorming plan's `domain::DailyBar` spelling: the
// committed domain headers (include/onyx/domain/*.h) place DailyBar and
// friends directly in `namespace onyx`, not `onyx::domain`. This header
// follows the committed headers.
namespace onyx::data {

struct SymbolStats {
  std::string symbol;
  double last_close;
  double avg_dollar_volume_20d;
  int bar_count;
};

// Computes stats for a symbol from its ascending-by-date daily bars.
// avg_dollar_volume_20d is the average of close * volume over the trailing
// 20 bars (or all bars if fewer than 20 are given). Returns a zeroed
// SymbolStats with bar_count == 0 if `bars_ascending` is empty.
SymbolStats ComputeSymbolStats(std::span<const DailyBar> bars_ascending);

struct UniverseConfig {
  int top_n;
  double min_price;
  double min_avg_dollar_volume;
  int min_history_bars;
};

// Applies eligibility gates (last_close >= min_price, avg_dollar_volume_20d
// >= min_avg_dollar_volume, bar_count >= min_history_bars), then ranks
// survivors by avg_dollar_volume_20d descending and truncates to top_n.
std::vector<std::string> SelectUniverse(std::vector<SymbolStats> stats,
                                        const UniverseConfig& config);

}  // namespace onyx::data
