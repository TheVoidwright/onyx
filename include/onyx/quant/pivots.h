#pragma once

#include <span>
#include <vector>

#include "onyx/domain/market.h"

namespace onyx::quant {

// A price band representing a cluster of merged swing pivots. Classification
// relative to the current price (support vs. resistance) is the caller's job.
struct SrZone {
  double low;
  double high;
  int touch_count;
};

// Swing pivots: bar i is a pivot high if its high is the strict max of
// highs[i-k..i+k]; pivot low is the mirrored condition on lows. Pivot prices
// are collected from bars whose index falls within the last `window` bars of
// bars_ascending (neighbors outside that window may still be consulted for
// the k-bar comparison). Pivots within merge_atr_mult * atr14_latest of each
// other (by price) are merged into a single zone: zone low/high are the
// min/max of the merged pivot prices, touch_count is the merged pivot count.
// Returned zones are sorted by zone low ascending.
std::vector<SrZone> ComputeSrZones(std::span<const DailyBar> bars_ascending, int k, int window,
                                   double merge_atr_mult, double atr14_latest);

}  // namespace onyx::quant
