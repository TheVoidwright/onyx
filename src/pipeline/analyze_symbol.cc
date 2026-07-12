#include "onyx/pipeline/analyze_symbol.h"

#include <utility>
#include <vector>

#include "onyx/domain/enums.h"
#include "onyx/quant/indicators.h"
#include "onyx/quant/levels.h"
#include "onyx/quant/macro.h"
#include "onyx/quant/pivots.h"
#include "onyx/quant/scoring.h"

namespace onyx::pipeline {

namespace {

constexpr int kLookbackBars = 460;

nlohmann::json IndicatorsToJson(const IndicatorSnapshot& snapshot) {
  return nlohmann::json{
      {"close", snapshot.close},
      {"sma20", snapshot.sma20},
      {"sma50", snapshot.sma50},
      {"sma200", snapshot.sma200},
      {"rsi14", snapshot.rsi14},
      {"macd", snapshot.macd},
      {"macd_signal", snapshot.macd_signal},
      {"macd_hist", snapshot.macd_hist},
      {"atr14", snapshot.atr14},
      {"obv", snapshot.obv},
      {"rvol", snapshot.rvol},
      {"avg_dollar_volume_20d", snapshot.avg_dollar_volume_20d},
  };
}

nlohmann::json SignalToJson(const Signal& signal) {
  nlohmann::json params = nlohmann::json::object();
  if (not signal.params_json.empty()) {
    params = nlohmann::json::parse(signal.params_json, /*cb=*/nullptr, /*allow_exceptions=*/false);
    if (params.is_discarded()) {
      params = nlohmann::json::object();
    }
  }
  return nlohmann::json{
      {"type", signal.type},
      {"direction", ToString(signal.direction)},
      {"strength", signal.strength},
      {"timeframe", ToString(signal.timeframe)},
      {"params", params},
  };
}

nlohmann::json LevelsToJson(const Levels& levels) {
  return nlohmann::json{
      {"entry_low", levels.entry_low},
      {"entry_high", levels.entry_high},
      {"stop", levels.stop},
      {"targets", levels.targets},
      {"risk_reward", levels.risk_reward},
      {"hold_days_min", levels.hold_days_min},
      {"hold_days_max", levels.hold_days_max},
  };
}

nlohmann::json ZoneToJson(const quant::SrZone& zone) {
  return nlohmann::json{{"low", zone.low}, {"high", zone.high}, {"touch_count", zone.touch_count}};
}

}  // namespace

std::expected<nlohmann::json, std::string> AnalyzeSymbol(Store& store, const Config& config,
                                                         const std::string& symbol, Date as_of,
                                                         const quant::SignalConfig& signal_config) {
  std::vector<DailyBar> bars = store.GetDailyBars(symbol, as_of, kLookbackBars);
  if (bars.empty()) {
    return std::unexpected("no data for " + symbol + " — run onyx fetch");
  }

  const quant::IndicatorSeries series = quant::ComputeIndicators(bars);
  const IndicatorSnapshot snapshot = quant::MakeSnapshot(bars, series);
  const std::vector<quant::SrZone> zones =
      quant::ComputeSrZones(bars, signal_config.pivot_k, signal_config.pivot_window,
                            signal_config.zone_merge_atr_mult, snapshot.atr14);
  const std::vector<Signal> signals = quant::DetectSignals(bars, series, zones, signal_config);

  const MacroContext macro = quant::ComputeMacroContext(store, as_of, config.macro);

  quant::SymbolInputs symbol_inputs;
  symbol_inputs.symbol = symbol;
  symbol_inputs.snapshot = snapshot;
  symbol_inputs.signals = signals;
  symbol_inputs.zones = zones;
  symbol_inputs.bars = bars;
  const std::vector<quant::ScoredCandidate> scored =
      quant::ScoreAndRank({std::move(symbol_inputs)}, macro, config);

  nlohmann::json signals_json = nlohmann::json::array();
  for (const Signal& signal : signals) {
    signals_json.push_back(SignalToJson(signal));
  }

  nlohmann::json zones_json = nlohmann::json::array();
  for (const quant::SrZone& zone : zones) {
    zones_json.push_back(ZoneToJson(zone));
  }

  nlohmann::json result;
  result["symbol"] = symbol;
  result["as_of"] = ToIso(as_of);
  result["indicators"] = IndicatorsToJson(snapshot);
  result["signals"] = std::move(signals_json);
  result["levels"] =
      scored.empty() ? nlohmann::json(nullptr) : LevelsToJson(scored[0].candidate.levels);
  result["macro"] = nlohmann::json{
      {"trend_regime", macro.trend_regime},
      {"realized_vol_pct", macro.realized_vol_pct},
      {"vol_regime", macro.vol_regime},
  };
  result["zones"] = std::move(zones_json);
  return result;
}

}  // namespace onyx::pipeline
