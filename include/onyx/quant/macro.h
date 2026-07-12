#pragma once

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/analysis.h"
#include "onyx/domain/date.h"

namespace onyx::quant {

// Computes the once-per-run market regime from SPY (and sector-ETF) bars read
// point-in-time from the store at as_of. Trend regime from SPY vs its 50/200
// SMA; volatility regime from SPY 20-day annualized realized volatility; sector
// relative strength from 21-bar ETF-vs-SPY return spreads. Degrades to a
// neutral/normal/zero regime on insufficient SPY history; never throws.
MacroContext ComputeMacroContext(Store& store, Date as_of, const MacroConfig& config);

}  // namespace onyx::quant
