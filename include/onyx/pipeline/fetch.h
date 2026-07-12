#pragma once

#include <expected>
#include <string>

#include "onyx/core/config.h"
#include "onyx/data/market_data_provider.h"
#include "onyx/data/store.h"

namespace onyx::pipeline {

struct FetchConfig {
  int backfill_calendar_days = 450;
};

struct FetchResult {
  int days_fetched;
  int bars_upserted;
  int symbols_refreshed;
  int splits_invalidated;
};

// Incremental market-data refresh: symbol directory, daily bars (bulk-daily
// walk over weekdays since the last stored bar, or a full backfill on first
// run), and split-driven history invalidation. A single-day provider error is
// logged and skipped (transient gaps heal on the next run); more than 5
// consecutive day failures aborts with an error (likely rate-limit or auth).
std::expected<FetchResult, std::string> RunFetch(Store& store, MarketDataProvider& provider,
                                                 const Config& config,
                                                 const FetchConfig& fetch_config = {});

}  // namespace onyx::pipeline
