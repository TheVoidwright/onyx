#pragma once

#include <cstdint>

#include "onyx/data/market_data_provider.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/pipeline/agent_gateway.h"

namespace onyx::pipeline {

struct Stage2Config {
  int news_lookback_days = 7;
  int max_news_items = 12;
};

struct Stage2Result {
  int processed = 0;
  int succeeded = 0;
  int unavailable = 0;
};

// Resumable Stage-2 sentiment extraction. Processes
// Store::CandidateSymbolsWithoutSentiment(run_id) — symbols already holding a
// sentiment row for this run are skipped — and writes each result to the
// store as soon as it completes, so a re-run after a partial failure only
// processes the remainder. Never throws for a single symbol's agent/provider
// failure: on an agent error (the sidecar owns retries) a kUnavailable
// SentimentRecord is written and the pipeline continues to the next symbol.
Stage2Result RunStage2(Store& store, MarketDataProvider& provider, AgentGateway& agent,
                       int64_t run_id, Date as_of, const Stage2Config& config);

}  // namespace onyx::pipeline
