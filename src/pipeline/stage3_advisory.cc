#include "onyx/pipeline/stage3_advisory.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include "onyx/domain/enums.h"
#include "onyx/domain/pipeline.h"

namespace onyx::pipeline {
namespace {

constexpr std::string_view kMarketSymbol = "_MARKET_";

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream in(path);
  if (not in) {
    throw std::runtime_error(fmt::format("failed to open prompt template: {}", path.string()));
  }
  std::ostringstream buf;
  buf << in.rdbuf();
  return buf.str();
}

std::string ReplaceAll(std::string text, std::string_view placeholder, std::string_view value) {
  std::size_t pos = 0;
  while ((pos = text.find(placeholder, pos)) != std::string::npos) {
    text.replace(pos, placeholder.size(), value);
    pos += value.size();
  }
  return text;
}

// Curates the macro context down to trend/vol regime plus the top and bottom
// three sector relative-strength lines (rather than dumping every configured
// sector), matching the prompt's "notable sector RS lines" framing.
std::string BuildMacroContextText(const MacroContext& macro) {
  std::ostringstream out;
  out << "Trend regime: " << macro.trend_regime << "\n";
  out << "Volatility regime: " << macro.vol_regime << " (realized vol "
      << fmt::format("{:.2f}", macro.realized_vol_pct) << "%)\n";

  if (not macro.sector_relative_strength.empty()) {
    std::vector<std::pair<std::string, double>> sectors(macro.sector_relative_strength.begin(),
                                                        macro.sector_relative_strength.end());
    std::ranges::sort(sectors, [](const auto& a, const auto& b) { return a.second > b.second; });

    out << "Notable sector relative strength:\n";
    const std::size_t top_n = std::min<std::size_t>(3, sectors.size());
    for (std::size_t i = 0; i < top_n; ++i) {
      out << "  " << sectors[i].first << ": " << fmt::format("{:.2f}", sectors[i].second) << "\n";
    }
    if (sectors.size() > top_n) {
      const std::size_t bottom_n = std::min<std::size_t>(3, sectors.size() - top_n);
      for (std::size_t i = 0; i < bottom_n; ++i) {
        const auto& [sector, rs] = sectors[sectors.size() - 1 - i];
        out << "  " << sector << ": " << fmt::format("{:.2f}", rs) << "\n";
      }
    }
  }
  return out.str();
}

nlohmann::json SentimentToJson(const SentimentRecord* sentiment) {
  if (sentiment == nullptr or sentiment->alignment == Alignment::kUnavailable) {
    return {{"note", "sentiment unavailable"}};
  }
  return {
      {"polarity", sentiment->polarity},
      {"confidence", sentiment->confidence},
      {"alignment", ToString(sentiment->alignment)},
      {"catalysts", sentiment->catalysts},
  };
}

nlohmann::json CandidateToJson(const Candidate& candidate, const SentimentRecord* sentiment) {
  return {
      {"symbol", candidate.symbol},
      {"direction", ToString(candidate.direction)},
      {"score", candidate.score},
      {"rank", candidate.rank},
      {"promoting_signal", candidate.promoting_signal},
      {"entry_low", candidate.levels.entry_low},
      {"entry_high", candidate.levels.entry_high},
      {"stop", candidate.levels.stop},
      {"targets", candidate.levels.targets},
      {"risk_reward", candidate.levels.risk_reward},
      {"hold_days_min", candidate.levels.hold_days_min},
      {"hold_days_max", candidate.levels.hold_days_max},
      {"sentiment", SentimentToJson(sentiment)},
  };
}

struct ParsedPick {
  std::string symbol;
  int rank = 0;
  std::string narrative;
  std::vector<std::string> flags;
};

struct ParsedResponse {
  std::vector<ParsedPick> picks;
  std::string market_note;
};

// Parses and shape-validates a single pick item; std::nullopt on any
// malformed field (missing/wrong-typed symbol, rank, narrative, or flags).
std::optional<ParsedPick> ParsePick(const nlohmann::json& item) {
  if (not item.is_object() or not item.contains("symbol") or not item.at("symbol").is_string() or
      not item.contains("rank") or not item.at("rank").is_number_integer() or
      not item.contains("narrative") or not item.at("narrative").is_string()) {
    return std::nullopt;
  }

  ParsedPick pick;
  pick.symbol = item.at("symbol").get<std::string>();
  pick.rank = item.at("rank").get<int>();
  pick.narrative = item.at("narrative").get<std::string>();
  if (not item.contains("flags")) {
    return pick;
  }
  if (not item.at("flags").is_array()) {
    return std::nullopt;
  }
  for (const auto& flag : item.at("flags")) {
    if (not flag.is_string()) {
      return std::nullopt;
    }
    pick.flags.push_back(flag.get<std::string>());
  }
  return pick;
}

// Validates the LLM's JSON response against the pinned Stage-3 contract:
// well-formed shape, every pick symbol a real candidate of this run, no
// duplicate symbols, ranks forming a unique 1..N permutation, and a pick
// count within [min_picks, max_picks] (fewer than min_picks accepted only
// when candidates_in itself is below min_picks). Any violation rejects the
// whole response so the caller can retry.
std::optional<ParsedResponse> ValidateResponse(const nlohmann::json& body,
                                               const std::set<std::string>& valid_symbols,
                                               int candidates_in, const Stage3Config& config) {
  if (not body.is_object() or not body.contains("picks") or not body.at("picks").is_array() or
      not body.contains("market_note") or not body.at("market_note").is_string()) {
    return std::nullopt;
  }

  ParsedResponse parsed;
  parsed.market_note = body.at("market_note").get<std::string>();

  std::set<int> ranks_seen;
  std::set<std::string> symbols_seen;
  for (const auto& item : body.at("picks")) {
    std::optional<ParsedPick> pick = ParsePick(item);
    if (not pick.has_value() or not valid_symbols.contains(pick->symbol) or
        not symbols_seen.insert(pick->symbol).second) {
      return std::nullopt;
    }
    ranks_seen.insert(pick->rank);
    parsed.picks.push_back(*std::move(pick));
  }

  const int n = static_cast<int>(parsed.picks.size());
  if (n == 0 or std::cmp_not_equal(ranks_seen.size(), n)) {
    return std::nullopt;
  }
  for (int rank = 1; rank <= n; ++rank) {
    if (not ranks_seen.contains(rank)) {
      return std::nullopt;
    }
  }

  if (n > config.max_picks) {
    return std::nullopt;
  }
  if (candidates_in >= config.min_picks and n < config.min_picks) {
    return std::nullopt;
  }

  return parsed;
}

const Candidate* FindCandidate(const std::vector<Candidate>& candidates,
                               const std::string& symbol) {
  for (const Candidate& candidate : candidates) {
    if (candidate.symbol == symbol) {
      return &candidate;
    }
  }
  return nullptr;
}

Stage3Result PersistPicks(Store& store, int64_t run_id, const std::vector<Candidate>& candidates,
                          int candidates_in, const ParsedResponse& parsed) {
  for (const ParsedPick& pick : parsed.picks) {
    nlohmann::json flags_json = nlohmann::json::array();
    for (const std::string& flag : pick.flags) {
      flags_json.push_back(flag);
    }
    const Candidate* candidate = FindCandidate(candidates, pick.symbol);
    const bool already_flagged = std::ranges::find(pick.flags, "counter_trend") != pick.flags.end();
    if (candidate != nullptr and candidate->status == "counter_trend" and not already_flagged) {
      flags_json.push_back("counter_trend");
    }

    Advisory advisory;
    advisory.run_id = run_id;
    advisory.symbol = pick.symbol;
    advisory.final_rank = pick.rank;
    advisory.narrative_md = pick.narrative;
    advisory.flags_json = flags_json.dump();
    store.InsertAdvisory(advisory);
  }

  Advisory market_note;
  market_note.run_id = run_id;
  market_note.symbol = std::string(kMarketSymbol);
  market_note.final_rank = 0;
  market_note.narrative_md = parsed.market_note;
  market_note.flags_json = "[]";
  store.InsertAdvisory(market_note);

  return Stage3Result{.candidates_in = candidates_in,
                      .picks_out = static_cast<int>(parsed.picks.size()),
                      .llm_used = true};
}

Stage3Result RunFallback(Store& store, int64_t run_id, const std::vector<Candidate>& candidates,
                         const Stage3Config& config) {
  const int candidates_in = static_cast<int>(candidates.size());
  const int n = std::min(config.max_picks, candidates_in);
  for (int i = 0; i < n; ++i) {
    const Candidate& candidate = candidates[static_cast<std::size_t>(i)];

    nlohmann::json flags_json = nlohmann::json::array();
    flags_json.push_back("llm_unavailable");
    if (candidate.status == "counter_trend") {
      flags_json.push_back("counter_trend");
    }

    Advisory advisory;
    advisory.run_id = run_id;
    advisory.symbol = candidate.symbol;
    advisory.final_rank = candidate.rank;
    advisory.narrative_md = "LLM synthesis unavailable; quant ranking shown.";
    advisory.flags_json = flags_json.dump();
    store.InsertAdvisory(advisory);
  }

  return Stage3Result{.candidates_in = candidates_in, .picks_out = n, .llm_used = false};
}

}  // namespace

Stage3Result RunStage3(Store& store, LlmClient& llm, int64_t run_id, const MacroContext& macro,
                       const Stage3Config& config,
                       const std::filesystem::path& prompt_template_path) {
  const std::vector<Candidate> candidates = store.GetCandidates(run_id);
  const int candidates_in = static_cast<int>(candidates.size());
  if (candidates_in == 0) {
    return Stage3Result{.candidates_in = 0, .picks_out = 0, .llm_used = false};
  }

  const std::vector<SentimentRecord> sentiment = store.GetSentiment(run_id);
  std::map<std::string, const SentimentRecord*> sentiment_by_symbol;
  for (const SentimentRecord& record : sentiment) {
    sentiment_by_symbol[record.symbol] = &record;
  }

  std::set<std::string> valid_symbols;
  nlohmann::json candidates_json = nlohmann::json::array();
  for (const Candidate& candidate : candidates) {
    valid_symbols.insert(candidate.symbol);
    const auto it = sentiment_by_symbol.find(candidate.symbol);
    candidates_json.push_back(
        CandidateToJson(candidate, it == sentiment_by_symbol.end() ? nullptr : it->second));
  }

  std::string prompt =
      ReplaceAll(ReadFile(prompt_template_path), "{{MACRO_CONTEXT}}", BuildMacroContextText(macro));
  prompt = ReplaceAll(prompt, "{{CANDIDATES_JSON}}", candidates_json.dump());

  const PromptRequest request{
      .prompt = prompt,
      .expected_schema_hint =
          R"({"picks":[{"symbol":string,"rank":integer,"narrative":string,"flags":[string]}],)"
          R"("market_note":string})",
  };

  for (int attempt = 0; attempt < config.llm_attempts; ++attempt) {
    const std::expected<nlohmann::json, LlmError> response = llm.Complete(request);
    if (not response.has_value()) {
      continue;
    }
    std::optional<ParsedResponse> parsed =
        ValidateResponse(*response, valid_symbols, candidates_in, config);
    if (not parsed.has_value()) {
      continue;
    }
    return PersistPicks(store, run_id, candidates, candidates_in, *parsed);
  }

  return RunFallback(store, run_id, candidates, config);
}

}  // namespace onyx::pipeline
