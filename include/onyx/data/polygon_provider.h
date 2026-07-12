#pragma once

#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "onyx/data/market_data_provider.h"
#include "onyx/data/rate_limiter.h"

namespace onyx::data {

// MarketDataProvider backed by the Polygon.io REST API
// (https://api.polygon.io). Every outgoing request acquires a token from an
// internal token-bucket rate limiter sized to `requests_per_minute`, so
// callers never need to reason about Polygon's rate limits themselves.
class PolygonProvider : public MarketDataProvider {
 public:
  PolygonProvider(std::string api_key, int requests_per_minute);

  // Reads POLYGON_API_KEY from the environment; defaults to 5 requests/min
  // (the free-tier limit) if the caller doesn't override it. Config plumbing
  // for the rpm value happens in a later wave.
  static std::expected<PolygonProvider, std::string> FromEnv();

  [[nodiscard]] Capabilities capabilities() const override;

  std::expected<std::vector<DailyBar>, ProviderError> FetchBulkDaily(Date d) override;

  std::expected<std::vector<Bar>, ProviderError> FetchBars(const std::string& symbol, Timespan ts,
                                                           DateRange range) override;

  std::expected<std::vector<SymbolMeta>, ProviderError> FetchActiveSymbols() override;

  std::expected<std::vector<Split>, ProviderError> FetchSplits(const std::string& symbol) override;

  std::expected<std::vector<Split>, ProviderError> FetchSplitsSince(Date since) override;

  std::expected<std::vector<NewsItem>, ProviderError> FetchNews(const std::string& symbol,
                                                                Date since) override;

 private:
  std::expected<std::string, ProviderError> Get(const std::string& url);

  std::string api_key_;
  int requests_per_minute_;
  std::unique_ptr<TokenBucket> rate_limiter_;
};

}  // namespace onyx::data
