#include "onyx/pipeline/stage1_screen.h"

#include <map>
#include <utility>
#include <vector>

#include "onyx/core/version.h"
#include "onyx/data/universe.h"
#include "onyx/quant/indicators.h"
#include "onyx/quant/levels.h"
#include "onyx/quant/macro.h"
#include "onyx/quant/pivots.h"
#include "onyx/quant/scoring.h"

namespace onyx::pipeline {

namespace {

constexpr int kLookbackBars = 460;

}  // namespace

std::expected<Stage1Result, std::string> RunStage1(Store& store, const Config& config, Date as_of,
                                                   const quant::SignalConfig& signal_config) {
  const int64_t run_id = store.CreateRun("scan", as_of, ConfigHash(config), kOnyxVersion);

  const std::vector<SymbolMeta> active_symbols = store.GetActiveSymbols();

  std::map<std::string, std::vector<DailyBar>> bars_by_symbol;
  std::vector<data::SymbolStats> stats;
  stats.reserve(active_symbols.size());
  for (const SymbolMeta& symbol : active_symbols) {
    std::vector<DailyBar> bars = store.GetDailyBars(symbol.symbol, as_of, kLookbackBars);
    stats.push_back(data::ComputeSymbolStats(bars));
    bars_by_symbol.emplace(symbol.symbol, std::move(bars));
  }

  const std::vector<std::string> universe = data::SelectUniverse(stats, config.universe);

  std::vector<quant::SymbolInputs> inputs_with_signals;
  for (const std::string& symbol : universe) {
    const std::vector<DailyBar>& bars = bars_by_symbol.at(symbol);

    const quant::IndicatorSeries series = quant::ComputeIndicators(bars);
    const IndicatorSnapshot snapshot = quant::MakeSnapshot(bars, series);
    store.InsertIndicatorSnapshot(run_id, symbol, snapshot);

    const std::vector<quant::SrZone> zones =
        quant::ComputeSrZones(bars, signal_config.pivot_k, signal_config.pivot_window,
                              signal_config.zone_merge_atr_mult, snapshot.atr14);
    const std::vector<Signal> signals = quant::DetectSignals(bars, series, zones, signal_config);

    if (signals.empty()) {
      continue;
    }
    store.InsertSignals(run_id, symbol, signals);

    quant::SymbolInputs symbol_inputs;
    symbol_inputs.symbol = symbol;
    symbol_inputs.snapshot = snapshot;
    symbol_inputs.signals = signals;
    symbol_inputs.zones = zones;
    symbol_inputs.bars = bars;
    inputs_with_signals.push_back(std::move(symbol_inputs));
  }

  const MacroContext macro = quant::ComputeMacroContext(store, as_of, config.macro);

  const std::vector<quant::ScoredCandidate> scored =
      quant::ScoreAndRank(std::move(inputs_with_signals), macro, config);

  for (const quant::ScoredCandidate& scored_candidate : scored) {
    Candidate candidate = scored_candidate.candidate;
    candidate.run_id = run_id;
    store.InsertCandidate(candidate);
  }

  return Stage1Result{
      .run_id = run_id,
      .universe_size = static_cast<int>(universe.size()),
      .screened = static_cast<int>(universe.size()),
      .candidates = static_cast<int>(scored.size()),
  };
}

}  // namespace onyx::pipeline
