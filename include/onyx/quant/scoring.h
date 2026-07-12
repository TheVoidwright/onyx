#pragma once

#include <map>
#include <string>
#include <vector>

#include "onyx/core/config.h"
#include "onyx/domain/analysis.h"
#include "onyx/domain/market.h"
#include "onyx/domain/pipeline.h"
#include "onyx/quant/pivots_fwd.h"

namespace onyx::quant {

// Precomputed per-symbol inputs for scoring. bars are ascending (oldest-first)
// and point-in-time <= the run's as_of by construction (caller guarantees).
// snapshot, signals and zones are the W2a outputs for the same symbol/as_of.
struct SymbolInputs {
  std::string symbol;
  IndicatorSnapshot snapshot;
  std::vector<Signal> signals;
  std::vector<SrZone> zones;
  std::vector<DailyBar> bars;
};

struct ScoredCandidate {
  Candidate candidate;
  bool counter_trend;
};

// Two-phase screen: eligibility gates, then rank surviving symbols by composite
// score. Each surviving symbol resolves to exactly one dominant direction and
// emits at most one candidate (never both long and short; exact-zero net
// direction emits nothing). Candidates whose levels cannot be computed are
// dropped before ranking. Ranked by final score descending, truncated to
// config.screen.promote_top_n, with 1-based rank assigned.
//
// sector_etf_by_symbol maps a symbol to its sector ETF (arrives in Wave 3);
// when empty, no sector tailwind bonus is applied.
std::vector<ScoredCandidate> ScoreAndRank(
    std::vector<SymbolInputs> inputs, const MacroContext& macro, const Config& config,
    const std::map<std::string, std::string>& sector_etf_by_symbol = {});

}  // namespace onyx::quant
