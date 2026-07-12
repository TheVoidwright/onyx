#include "onyx/quant/scoring.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "onyx/quant/levels.h"

namespace onyx::quant {
namespace {

double WeightForType(const WeightsConfig& weights, std::string_view type) {
  if (type == "sma_cross_20_50") {
    return weights.sma_cross_20_50;
  }
  if (type == "sma_cross_50_200") {
    return weights.sma_cross_50_200;
  }
  if (type == "rsi_reversal") {
    return weights.rsi_reversal;
  }
  if (type == "macd_cross") {
    return weights.macd_cross;
  }
  if (type == "volume_anomaly") {
    return weights.volume_anomaly;
  }
  if (type == "sr_breakout") {
    return weights.sr_breakout;
  }
  if (type == "sr_bounce") {
    return weights.sr_bounce;
  }
  return 0.0;
}

double DirSign(Direction direction) { return direction == Direction::kLong ? 1.0 : -1.0; }

bool PassesGates(const SymbolInputs& input, const data::UniverseConfig& universe) {
  if (input.bars.empty() or std::cmp_less(input.bars.size(), universe.min_history_bars)) {
    return false;
  }
  if (input.bars.back().close < universe.min_price) {
    return false;
  }
  return input.snapshot.avg_dollar_volume_20d >= universe.min_avg_dollar_volume;
}

bool FightsMacroTrend(Direction direction, std::string_view trend_regime) {
  return (direction == Direction::kLong and trend_regime == "risk_off") or
         (direction == Direction::kShort and trend_regime == "risk_on");
}

double SectorBonus(const SymbolInputs& input, Direction direction, const MacroContext& macro,
                   const Config& config,
                   const std::map<std::string, std::string>& sector_etf_by_symbol) {
  const auto etf = sector_etf_by_symbol.find(input.symbol);
  if (etf == sector_etf_by_symbol.end()) {
    return 0.0;
  }
  const auto rs = macro.sector_relative_strength.find(etf->second);
  if (rs == macro.sector_relative_strength.end()) {
    return 0.0;
  }
  const bool tailwind = (direction == Direction::kLong and rs->second > 0.0) or
                        (direction == Direction::kShort and rs->second < 0.0);
  return tailwind ? config.macro.sector_tailwind_bonus : 0.0;
}

std::optional<ScoredCandidate> ScoreSymbol(
    SymbolInputs& input, const MacroContext& macro, const Config& config,
    const std::map<std::string, std::string>& sector_etf_by_symbol) {
  if (not PassesGates(input, config.universe)) {
    return std::nullopt;
  }

  // Resolve a single dominant direction from the weighted net of all signals.
  double net = 0.0;
  for (const Signal& signal : input.signals) {
    net += WeightForType(config.weights, signal.type) * signal.strength * DirSign(signal.direction);
  }
  if (net == 0.0) {
    return std::nullopt;
  }
  const Direction direction = net > 0.0 ? Direction::kLong : Direction::kShort;

  // Aligned signals and the promoting (highest weight*strength) one.
  std::vector<Signal> aligned;
  double base_score = 0.0;
  const Signal* promoting = nullptr;
  double best_contribution = -1.0;
  for (const Signal& signal : input.signals) {
    if (signal.direction != direction) {
      continue;
    }
    const double contribution = WeightForType(config.weights, signal.type) * signal.strength;
    base_score += contribution;
    aligned.push_back(signal);
    if (promoting == nullptr or contribution > best_contribution) {
      best_contribution = contribution;
      promoting = &signal;
    }
  }
  if (promoting == nullptr) {
    return std::nullopt;
  }

  // Agreement bonus: +per_signal for each aligned signal beyond the first,
  // capped at cap.
  const double bonus =
      std::min(config.weights.agreement_bonus_cap,
               config.weights.agreement_bonus_per_signal * static_cast<double>(aligned.size() - 1));
  double score = base_score + bonus;

  // Macro modifier: penalize+flag counter-trend setups, then sector tailwind.
  const bool counter_trend = FightsMacroTrend(direction, macro.trend_regime);
  if (counter_trend) {
    score *= config.macro.counter_trend_penalty;
  }
  score += SectorBonus(input, direction, macro, config, sector_etf_by_symbol);

  std::optional<Levels> levels = ComputeLevels(direction, *promoting, input.bars,
                                               input.snapshot.atr14, input.zones, config.levels);
  if (not levels.has_value()) {
    return std::nullopt;
  }

  Candidate candidate{};
  candidate.symbol = input.symbol;
  candidate.score = score;
  candidate.direction = direction;
  candidate.levels = *std::move(levels);
  candidate.promoting_signal = promoting->type;
  candidate.signals = std::move(aligned);
  candidate.status = counter_trend ? "counter_trend" : "screened";
  return ScoredCandidate{.candidate = std::move(candidate), .counter_trend = counter_trend};
}

}  // namespace

std::vector<ScoredCandidate> ScoreAndRank(
    std::vector<SymbolInputs> inputs, const MacroContext& macro, const Config& config,
    const std::map<std::string, std::string>& sector_etf_by_symbol) {
  std::vector<ScoredCandidate> scored;
  scored.reserve(inputs.size());
  for (SymbolInputs& input : inputs) {
    std::optional<ScoredCandidate> candidate =
        ScoreSymbol(input, macro, config, sector_etf_by_symbol);
    if (candidate.has_value()) {
      scored.push_back(*std::move(candidate));
    }
  }

  std::ranges::stable_sort(scored, [](const ScoredCandidate& a, const ScoredCandidate& b) {
    return a.candidate.score > b.candidate.score;
  });

  if (std::cmp_greater(scored.size(), config.screen.promote_top_n)) {
    scored.resize(std::max(config.screen.promote_top_n, 0));
  }

  for (std::size_t i = 0; i < scored.size(); ++i) {
    scored[i].candidate.rank = static_cast<int>(i) + 1;
  }
  return scored;
}

}  // namespace onyx::quant
