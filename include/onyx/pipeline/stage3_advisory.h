#pragma once

#include <cstdint>

#include "onyx/data/store.h"
#include "onyx/domain/analysis.h"
#include "onyx/domain/date.h"
#include "onyx/pipeline/agent_gateway.h"

namespace onyx::pipeline {

struct Stage3Config {
  int max_picks = 15;
  int min_picks = 5;
  // When false the advisor runs prompt-only (no market-data tool calls);
  // walk-forward evaluation must never let the agent fetch live data.
  bool allow_tools = true;
};

struct Stage3Result {
  int candidates_in;
  int picks_out;
  bool llm_used;
};

// Stage 3 of the weekly funnel: combines every candidate of run_id (joined
// with its sentiment, if any) with the macro context into a single advisor
// call that ranks and narrates the shortlist. All entry/stop/target/level
// numbers come from the store verbatim; the agent contributes only ranking,
// narrative, and conflict flags.
//
// On a validated advisor response, one Advisory row per pick is persisted
// (run_id, symbol, final_rank, narrative_md, flags_json), plus one additional
// row carrying the model's market_note under the reserved symbol "_MARKET_"
// with final_rank 0 (report generation renders this row in the Market Context
// section, not as a pick).
//
// The advisor response is re-validated at this boundary: every pick symbol
// must be a candidate of this run, ranks must form a unique 1..N permutation,
// and the pick count must fall within [min_picks, max_picks]. On an agent
// error or a validation failure, a deterministic fallback persists the top
// min(max_picks, candidates_in) candidates by Stage-1 rank, with a fixed
// narrative and an "llm_unavailable" flag; no "_MARKET_" row is written in
// that case. The sidecar owns retries, so there is a single advisor call.
// Stage 3 never throws on agent failure - the weekly pipeline must not die
// here.
Stage3Result RunStage3(Store& store, AgentGateway& agent, int64_t run_id, Date as_of,
                       const MacroContext& macro, const Stage3Config& config);

}  // namespace onyx::pipeline
