#pragma once

#include <cstdint>
#include <filesystem>

#include "onyx/data/store.h"
#include "onyx/domain/analysis.h"
#include "onyx/llm/llm_client.h"

namespace onyx::pipeline {

struct Stage3Config {
  int max_picks = 15;
  int min_picks = 5;
  int llm_attempts = 2;
};

struct Stage3Result {
  int candidates_in;
  int picks_out;
  bool llm_used;
};

// Stage 3 of the weekly funnel: combines every candidate of run_id (joined
// with its sentiment, if any) with the macro context into a single LLM call
// that ranks and narrates the shortlist. All entry/stop/target/level numbers
// come from the store verbatim; the LLM contributes only ranking, narrative,
// and conflict flags.
//
// On successful, validated LLM output, one Advisory row per pick is
// persisted (run_id, symbol, final_rank, narrative_md, flags_json), plus one
// additional row carrying the model's market_note under the reserved symbol
// "_MARKET_" with final_rank 0 (report generation renders this row in the
// Market Context section, not as a pick).
//
// On repeated LLM/validation failure (after config.llm_attempts tries), a
// deterministic fallback persists the top min(max_picks, candidates_in)
// candidates by Stage-1 rank, with a fixed narrative and an
// "llm_unavailable" flag; no "_MARKET_" row is written in this case. Stage 3
// never throws on LLM failure - the weekly pipeline must not die here.
Stage3Result RunStage3(Store& store, LlmClient& llm, int64_t run_id, const MacroContext& macro,
                       const Stage3Config& config,
                       const std::filesystem::path& prompt_template_path);

}  // namespace onyx::pipeline
