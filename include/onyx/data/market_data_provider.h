#pragma once

#include <expected>
#include <string>
#include <vector>

#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/market.h"

namespace onyx {

struct ProviderError {
  int http_status;
  std::string message;
};

struct DateRange {
  Date start;
  Date end;
};

struct Capabilities {
  bool bulk_daily;
  bool intraday;
  bool news;
  bool splits;
  int requests_per_minute;
};

class MarketDataProvider {
 public:
  virtual ~MarketDataProvider() = default;

  [[nodiscard]] virtual Capabilities capabilities() const = 0;

  virtual std::expected<std::vector<DailyBar>, ProviderError> FetchBulkDaily(Date d) = 0;

  virtual std::expected<std::vector<Bar>, ProviderError> FetchBars(const std::string& symbol,
                                                                   Timespan ts,
                                                                   DateRange range) = 0;

  virtual std::expected<std::vector<SymbolMeta>, ProviderError> FetchActiveSymbols() = 0;

  virtual std::expected<std::vector<Split>, ProviderError> FetchSplits(
      const std::string& symbol) = 0;

  // Bulk split feed: every split with execution date >= since, across all
  // symbols. Lets weekly refresh discover new splits without a per-symbol
  // call for each of ~1000 universe symbols.
  virtual std::expected<std::vector<Split>, ProviderError> FetchSplitsSince(Date since) = 0;

  virtual std::expected<std::vector<NewsItem>, ProviderError> FetchNews(const std::string& symbol,
                                                                        DateRange range) = 0;
};

}  // namespace onyx
