#include "onyx/pipeline/fetch.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <print>
#include <set>
#include <string>
#include <vector>

namespace onyx::pipeline {

namespace {

Date Today() {
  const auto now = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
  return Date{now};
}

Date AddDays(Date date, int n) { return Date{std::chrono::sys_days{date} + std::chrono::days{n}}; }

bool IsWeekend(Date date) {
  const std::chrono::weekday day{std::chrono::sys_days{date}};
  return day == std::chrono::Saturday or day == std::chrono::Sunday;
}

// Polygon's per-symbol aggs endpoint reports timestamps as epoch millis at
// (UTC) session start; the calendar day is what bars_daily keys on.
Date DateFromEpochMillis(int64_t ts_ms) {
  const auto tp =
      std::chrono::sys_time<std::chrono::milliseconds>{std::chrono::milliseconds{ts_ms}};
  return Date{std::chrono::floor<std::chrono::days>(tp)};
}

std::set<std::string> BuildAllowedSymbols(const std::vector<SymbolMeta>& active_symbols,
                                          const Config& config) {
  std::set<std::string> allowed;
  for (const SymbolMeta& symbol : active_symbols) {
    allowed.insert(symbol.symbol);
  }
  allowed.insert(config.macro.spy_symbol);
  for (const std::string& etf : config.macro.sector_etfs) {
    allowed.insert(etf);
  }
  return allowed;
}

std::vector<DailyBar> FilterToAllowed(std::vector<DailyBar> bars,
                                      const std::set<std::string>& allowed) {
  std::vector<DailyBar> filtered;
  filtered.reserve(bars.size());
  for (DailyBar& bar : bars) {
    if (allowed.contains(bar.symbol)) {
      filtered.push_back(std::move(bar));
    }
  }
  return filtered;
}

std::vector<DailyBar> BarsToDailyBars(const std::string& symbol, const std::vector<Bar>& bars) {
  std::vector<DailyBar> daily;
  daily.reserve(bars.size());
  for (const Bar& bar : bars) {
    daily.push_back(DailyBar{
        .symbol = symbol,
        .date = DateFromEpochMillis(bar.ts_ms),
        .open = bar.open,
        .high = bar.high,
        .low = bar.low,
        .close = bar.close,
        .volume = bar.volume,
        .vwap = bar.vwap,
    });
  }
  return daily;
}

constexpr int kMaxConsecutiveFailures = 5;
constexpr int kProgressIntervalDays = 20;

}  // namespace

std::expected<FetchResult, std::string> RunFetch(Store& store, MarketDataProvider& provider,
                                                 const Config& config,
                                                 const FetchConfig& fetch_config) {
  auto active_symbols = provider.FetchActiveSymbols();
  if (not active_symbols) {
    return std::unexpected("failed to fetch active symbols: " + active_symbols.error().message);
  }
  store.UpsertSymbols(*active_symbols);
  const int symbols_refreshed = static_cast<int>(active_symbols->size());

  const std::set<std::string> allowed = BuildAllowedSymbols(*active_symbols, config);

  const Date today = Today();
  const Date backfill_start = AddDays(today, -fetch_config.backfill_calendar_days);
  const std::optional<Date> latest_before_fetch = store.LatestBarDate();
  const Date range_start =
      latest_before_fetch.has_value() ? AddDays(*latest_before_fetch, 1) : backfill_start;

  int days_fetched = 0;
  int bars_upserted = 0;
  int consecutive_failures = 0;

  for (Date d = range_start; d <= today; d = AddDays(d, 1)) {
    if (IsWeekend(d)) {
      continue;
    }

    auto bars = provider.FetchBulkDaily(d);
    if (not bars) {
      std::println(stderr, "onyx fetch: {} failed: {}", ToIso(d), bars.error().message);
      ++consecutive_failures;
      if (consecutive_failures > kMaxConsecutiveFailures) {
        return std::unexpected("aborting after " + std::to_string(consecutive_failures) +
                               " consecutive daily-fetch failures (last: " + ToIso(d) +
                               "): " + bars.error().message);
      }
      continue;
    }
    consecutive_failures = 0;

    std::vector<DailyBar> filtered = FilterToAllowed(*std::move(bars), allowed);
    if (not filtered.empty()) {
      bars_upserted += static_cast<int>(filtered.size());
      store.UpsertDailyBars(filtered);
    }
    ++days_fetched;

    if (days_fetched % kProgressIntervalDays == 0) {
      std::println(stderr, "onyx fetch: fetched through {}, {} bars", ToIso(d), bars_upserted);
    }
  }

  const Date split_since =
      latest_before_fetch.has_value() ? AddDays(*latest_before_fetch, -7) : backfill_start;
  auto splits = provider.FetchSplitsSince(split_since);
  if (not splits) {
    return std::unexpected("failed to fetch splits: " + splits.error().message);
  }
  store.UpsertSplits(*splits);

  int splits_invalidated = 0;
  for (const Split& split : *splits) {
    if (not store.LatestBarDate(split.symbol).has_value()) {
      continue;
    }
    store.DeleteDailyBars(split.symbol);
    ++splits_invalidated;

    auto refetched = provider.FetchBars(split.symbol, Timespan::kDay,
                                        DateRange{.start = backfill_start, .end = today});
    if (not refetched) {
      std::println(stderr, "onyx fetch: split refetch for {} failed: {}", split.symbol,
                   refetched.error().message);
      continue;
    }
    std::vector<DailyBar> daily = BarsToDailyBars(split.symbol, *refetched);
    if (not daily.empty()) {
      store.UpsertDailyBars(daily);
    }
  }

  return FetchResult{
      .days_fetched = days_fetched,
      .bars_upserted = bars_upserted,
      .symbols_refreshed = symbols_refreshed,
      .splits_invalidated = splits_invalidated,
  };
}

}  // namespace onyx::pipeline
