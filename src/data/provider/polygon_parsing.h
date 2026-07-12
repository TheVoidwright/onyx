#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "onyx/data/market_data_provider.h"
#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/market.h"

// JSON <-> domain-type mapping for the Polygon.io REST API, isolated as free
// functions so parsing can be exercised against fixture JSON without any
// network or HTTP dependency. Not part of the public interface: internal to
// the Polygon provider translation unit and its tests.
namespace onyx::data::internal {

std::vector<DailyBar> ParseGroupedDaily(const nlohmann::json& body, Date requested_date);

std::vector<Bar> ParseBars(const nlohmann::json& body, Timespan timespan);

struct TickersPage {
  std::vector<SymbolMeta> symbols;
  std::string next_url;  // empty when the response has no next_url
};
TickersPage ParseTickersPage(const nlohmann::json& body);

// Polygon reports splits as `split_from` -> `split_to` share counts (e.g. a
// 4-for-1 split is from=1, to=4). Split::ratio is defined here as
// split_to / split_from, i.e. the multiplier applied to share count (and the
// divisor applied to pre-split prices) going forward through the split.
std::vector<Split> ParseSplits(const nlohmann::json& body);

// One page of the bulk splits-since-date feed (paginated via next_url, same
// shape as ParseTickersPage). Reuses ParseSplits' field mapping.
struct SplitsPage {
  std::vector<Split> splits;
  std::string next_url;  // empty when the response has no next_url
};
SplitsPage ParseSplitsPage(const nlohmann::json& body);

std::vector<NewsItem> ParseNews(const nlohmann::json& body, const std::string& symbol);

// Endpoint/query helpers, factored out for unit testing without HTTP.
int TimespanMultiplier(Timespan timespan);
std::string TimespanUnit(Timespan timespan);
std::string AppendApiKey(std::string_view url, std::string_view api_key);
std::string ExtractErrorMessage(std::string_view body);
int64_t ParseIsoUtcToMillis(std::string_view iso);

// Query string for the news endpoint (everything after "?"). Polygon
// compares full timestamps, so a bare-date published_utc.lte would silently
// drop the entire `range.end` day's news - the upper bound is pinned to that
// day's last second.
std::string BuildNewsQuery(const std::string& symbol, DateRange range);

}  // namespace onyx::data::internal
