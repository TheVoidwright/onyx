#include "onyx/quant/levels.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <string_view>
#include <vector>

namespace onyx::quant {
namespace {

// Mean-reversion promoting signals enter around the last close; every other
// signal type is treated as a breakout/momentum entry.
bool IsMeanReversion(std::string_view type) {
  return type == "rsi_reversal" or type == "sr_bounce";
}

double RoundRr(double value) { return std::round(value * 100.0) / 100.0; }

// Nearest resistance zone at/above last_close (smallest such high), or nullptr.
const SrZone* NearestResistance(std::span<const SrZone> zones, double last_close) {
  const SrZone* nearest = nullptr;
  for (const SrZone& zone : zones) {
    if (zone.high >= last_close and (nearest == nullptr or zone.high < nearest->high)) {
      nearest = &zone;
    }
  }
  return nearest;
}

// Nearest support zone at/below last_close (largest such low), or nullptr.
const SrZone* NearestSupport(std::span<const SrZone> zones, double last_close) {
  const SrZone* nearest = nullptr;
  for (const SrZone& zone : zones) {
    if (zone.low <= last_close and (nearest == nullptr or zone.low > nearest->low)) {
      nearest = &zone;
    }
  }
  return nearest;
}

void FillLong(Levels& levels, double last_close, bool mean_reversion, double entry_band,
              double stop_distance, double fallback_rr, std::span<const SrZone> zones) {
  if (mean_reversion) {
    levels.entry_low = last_close - entry_band;
    levels.entry_high = last_close + entry_band;
  } else {
    const SrZone* zone = NearestResistance(zones, last_close);
    const double base = zone != nullptr ? zone->high : last_close;
    levels.entry_low = base;
    levels.entry_high = base + entry_band;
  }
  const double entry_mid = (levels.entry_low + levels.entry_high) / 2.0;
  levels.stop = entry_mid - stop_distance;

  std::vector<double> above;
  for (const SrZone& zone : zones) {
    if (zone.high > levels.entry_high) {
      above.push_back(zone.high);
    }
  }
  std::ranges::sort(above);
  if (above.empty()) {
    const double fallback = entry_mid + (fallback_rr * (entry_mid - levels.stop));
    if (fallback > levels.entry_high) {
      levels.targets.push_back(fallback);
    }
  } else {
    levels.targets.push_back(above[0]);
    if (above.size() >= 2) {
      levels.targets.push_back(above[1]);
    }
  }
  if (not levels.targets.empty()) {
    levels.risk_reward = RoundRr((levels.targets.front() - entry_mid) / (entry_mid - levels.stop));
  }
  assert(levels.stop < levels.entry_low);
}

void FillShort(Levels& levels, double last_close, bool mean_reversion, double entry_band,
               double stop_distance, double fallback_rr, std::span<const SrZone> zones) {
  if (mean_reversion) {
    levels.entry_low = last_close - entry_band;
    levels.entry_high = last_close + entry_band;
  } else {
    const SrZone* zone = NearestSupport(zones, last_close);
    const double base = zone != nullptr ? zone->low : last_close;
    levels.entry_high = base;
    levels.entry_low = base - entry_band;
  }
  const double entry_mid = (levels.entry_low + levels.entry_high) / 2.0;
  levels.stop = entry_mid + stop_distance;

  std::vector<double> below;
  for (const SrZone& zone : zones) {
    if (zone.low < levels.entry_low) {
      below.push_back(zone.low);
    }
  }
  std::ranges::sort(below, std::ranges::greater{});
  if (below.empty()) {
    const double fallback = entry_mid - (fallback_rr * (levels.stop - entry_mid));
    if (fallback < levels.entry_low) {
      levels.targets.push_back(fallback);
    }
  } else {
    levels.targets.push_back(below[0]);
    if (below.size() >= 2) {
      levels.targets.push_back(below[1]);
    }
  }
  if (not levels.targets.empty()) {
    levels.risk_reward = RoundRr((entry_mid - levels.targets.front()) / (levels.stop - entry_mid));
  }
  assert(levels.stop > levels.entry_high);
}

}  // namespace

std::optional<Levels> ComputeLevels(Direction direction, const Signal& promoting,
                                    std::span<const DailyBar> bars_ascending, double atr14,
                                    std::span<const SrZone> zones, const LevelsConfig& config) {
  if (bars_ascending.empty() or std::isnan(atr14) or atr14 <= 0.0) {
    return std::nullopt;
  }

  const double last_close = bars_ascending.back().close;
  const double entry_band = config.entry_zone_atr_mult * atr14;
  const double stop_distance = config.stop_atr_mult * atr14;
  const bool mean_reversion = IsMeanReversion(promoting.type);

  Levels levels{};
  if (direction == Direction::kLong) {
    FillLong(levels, last_close, mean_reversion, entry_band, stop_distance, config.fallback_rr,
             zones);
  } else {
    FillShort(levels, last_close, mean_reversion, entry_band, stop_distance, config.fallback_rr,
              zones);
  }

  if (promoting.timeframe == Timeframe::kWeekly) {
    levels.hold_days_min = 5;
    levels.hold_days_max = 10;
  } else {
    levels.hold_days_min = 3;
    levels.hold_days_max = 5;
  }

  return levels;
}

}  // namespace onyx::quant
