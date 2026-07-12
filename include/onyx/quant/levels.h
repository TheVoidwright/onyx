#pragma once

#include <optional>
#include <span>

#include "onyx/core/config.h"
#include "onyx/domain/analysis.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/market.h"
#include "onyx/quant/pivots_fwd.h"

namespace onyx::quant {

// Computes entry zone, stop, targets, risk/reward and hold window for a
// candidate. Pure: all market state arrives as arguments. bars_ascending must
// be ordered oldest-first and point-in-time relative to the run (caller
// guarantees). atr14 is the trailing ATR(14). zones are the merged S/R zones.
//
// Returns nullopt when the setup cannot produce a valid level set (atr14 is
// NaN or <= 0, or bars_ascending is empty). A returned Levels never has a stop
// on the wrong side of entry (stop < entry for longs, stop > entry for shorts).
std::optional<Levels> ComputeLevels(Direction direction, const Signal& promoting,
                                    std::span<const DailyBar> bars_ascending, double atr14,
                                    std::span<const SrZone> zones, const LevelsConfig& config);

}  // namespace onyx::quant
