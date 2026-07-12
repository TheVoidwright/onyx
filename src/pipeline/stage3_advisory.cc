#include "onyx/pipeline/stage3_advisory.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "onyx/domain/enums.h"

namespace onyx::pipeline {
namespace {

constexpr std::string_view kMarketSymbol = "_MARKET_";

// Re-validates the advisor response against the pinned Stage-3 contract:
// every pick symbol a real candidate of this run, no duplicate symbols, ranks
// forming a unique 1..N permutation, and a pick count within
// [min_picks, max_picks] (fewer than min_picks accepted only when
// candidates_in itself is below min_picks). Any violation rejects the whole
// response so the caller can fall back.
bool ValidateResponse(const AdviseResultData& response, const std::set<std::string>& valid_symbols,
                      int candidates_in, const Stage3Config& config) {
  std::set<int> ranks_seen;
  std::set<std::string> symbols_seen;
  for (const PickData& pick : response.picks) {
    if (not valid_symbols.contains(pick.symbol) or not symbols_seen.insert(pick.symbol).second) {
      return false;
    }
    ranks_seen.insert(pick.rank);
  }

  const int n = static_cast<int>(response.picks.size());
  if (n == 0 or std::cmp_not_equal(ranks_seen.size(), n)) {
    return false;
  }
  for (int rank = 1; rank <= n; ++rank) {
    if (not ranks_seen.contains(rank)) {
      return false;
    }
  }

  if (n > config.max_picks) {
    return false;
  }
  if (candidates_in >= config.min_picks and n < config.min_picks) {
    return false;
  }
  return true;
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
                          int candidates_in, const AdviseResultData& response) {
  for (const PickData& pick : response.picks) {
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
    advisory.narrative_md = pick.narrative_md;
    advisory.flags_json = flags_json.dump();
    store.InsertAdvisory(advisory);
  }

  Advisory market_note;
  market_note.run_id = run_id;
  market_note.symbol = std::string(kMarketSymbol);
  market_note.final_rank = 0;
  market_note.narrative_md = response.market_note;
  market_note.flags_json = "[]";
  store.InsertAdvisory(market_note);

  return Stage3Result{.candidates_in = candidates_in,
                      .picks_out = static_cast<int>(response.picks.size()),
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

Stage3Result RunStage3(Store& store, AgentGateway& agent, int64_t run_id, Date as_of,
                       const MacroContext& macro, const Stage3Config& config) {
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
  AdviseRequestData request;
  request.run_id = run_id;
  request.as_of = as_of;
  request.macro = macro;
  request.min_picks = config.min_picks;
  request.max_picks = config.max_picks;
  request.allow_tools = config.allow_tools;
  for (const Candidate& candidate : candidates) {
    valid_symbols.insert(candidate.symbol);
    AdviseCandidateData item;
    item.candidate = candidate;
    const auto it = sentiment_by_symbol.find(candidate.symbol);
    if (it != sentiment_by_symbol.end() and it->second->alignment != Alignment::kUnavailable) {
      item.sentiment = *it->second;
    }
    request.candidates.push_back(std::move(item));
  }

  const std::expected<AdviseResultData, std::string> response = agent.Advise(request);
  if (response.has_value() and ValidateResponse(*response, valid_symbols, candidates_in, config)) {
    return PersistPicks(store, run_id, candidates, candidates_in, *response);
  }

  return RunFallback(store, run_id, candidates, config);
}

}  // namespace onyx::pipeline
