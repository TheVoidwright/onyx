#include "onyx/data/polygon_provider.h"

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

#include "data/provider/polygon_parsing.h"
#include <cpr/cpr.h>
#include <nlohmann/json.hpp>

#include "onyx/domain/date.h"

namespace onyx::data {

namespace {

constexpr std::string_view kBaseUrl = "https://api.polygon.io";
constexpr int kMaxRetries = 3;
constexpr auto kInitialBackoff = std::chrono::milliseconds(500);

template <typename Parser>
auto ParseOrError(const std::string& body, Parser&& parser)
    -> std::expected<std::invoke_result_t<Parser, const nlohmann::json&>, ProviderError> {
  try {
    return parser(nlohmann::json::parse(body));
  } catch (const nlohmann::json::exception& e) {
    return std::unexpected(ProviderError{
        .http_status = 200, .message = std::string("malformed Polygon response: ") + e.what()});
  }
}

}  // namespace

PolygonProvider::PolygonProvider(std::string api_key, int requests_per_minute)
    : api_key_(std::move(api_key)),
      requests_per_minute_(requests_per_minute),
      rate_limiter_(std::make_unique<TokenBucket>(requests_per_minute)) {}

std::expected<PolygonProvider, std::string> PolygonProvider::FromEnv() {
  const char* key = std::getenv("POLYGON_API_KEY");
  if (key == nullptr or std::string_view(key).empty()) {
    return std::unexpected("POLYGON_API_KEY is not set");
  }
  int requests_per_minute = 5;
  if (const char* rpm = std::getenv("POLYGON_REQUESTS_PER_MINUTE"); rpm != nullptr) {
    const std::string_view rpm_view(rpm);
    int parsed = 0;
    auto result = std::from_chars(rpm_view.data(), rpm_view.data() + rpm_view.size(), parsed);
    if (result.ec == std::errc{} and parsed > 0) {
      requests_per_minute = parsed;
    }
  }
  return PolygonProvider(key, requests_per_minute);
}

Capabilities PolygonProvider::capabilities() const {
  return Capabilities{
      .bulk_daily = true,
      .intraday = false,
      .news = true,
      .splits = true,
      .requests_per_minute = requests_per_minute_,
  };
}

std::expected<std::string, ProviderError> PolygonProvider::Get(const std::string& url) {
  const std::string full_url = internal::AppendApiKey(url, api_key_);
  auto backoff = kInitialBackoff;

  for (int attempt = 0; attempt <= kMaxRetries; ++attempt) {
    rate_limiter_->Acquire();
    cpr::Response resp = cpr::Get(cpr::Url{full_url});

    if (resp.status_code == 200) {
      return resp.text;
    }
    if (resp.status_code == 429 and attempt < kMaxRetries) {
      std::this_thread::sleep_for(backoff);
      backoff *= 2;
      continue;
    }
    if (resp.status_code == 0) {
      return std::unexpected(ProviderError{.http_status = 0, .message = resp.error.message});
    }
    return std::unexpected(ProviderError{.http_status = static_cast<int>(resp.status_code),
                                         .message = internal::ExtractErrorMessage(resp.text)});
  }
  std::unreachable();
}

std::expected<std::vector<DailyBar>, ProviderError> PolygonProvider::FetchBulkDaily(Date d) {
  const std::string url = std::string(kBaseUrl) + "/v2/aggs/grouped/locale/us/market/stocks/" +
                          ToIso(d) + "?adjusted=true";
  auto body = Get(url);
  if (not body) {
    return std::unexpected(body.error());
  }
  return ParseOrError(*body,
                      [d](const nlohmann::json& j) { return internal::ParseGroupedDaily(j, d); });
}

std::expected<std::vector<Bar>, ProviderError> PolygonProvider::FetchBars(const std::string& symbol,
                                                                          Timespan ts,
                                                                          DateRange range) {
  const std::string url = std::string(kBaseUrl) + "/v2/aggs/ticker/" + symbol + "/range/" +
                          std::to_string(internal::TimespanMultiplier(ts)) + "/" +
                          internal::TimespanUnit(ts) + "/" + ToIso(range.start) + "/" +
                          ToIso(range.end) + "?adjusted=true&sort=asc&limit=50000";
  auto body = Get(url);
  if (not body) {
    return std::unexpected(body.error());
  }
  return ParseOrError(*body, [ts](const nlohmann::json& j) { return internal::ParseBars(j, ts); });
}

std::expected<std::vector<SymbolMeta>, ProviderError> PolygonProvider::FetchActiveSymbols() {
  std::vector<SymbolMeta> symbols;
  std::string url =
      std::string(kBaseUrl) + "/v3/reference/tickers?market=stocks&active=true&type=CS&limit=1000";

  while (not url.empty()) {
    auto body = Get(url);
    if (not body) {
      return std::unexpected(body.error());
    }
    auto page =
        ParseOrError(*body, [](const nlohmann::json& j) { return internal::ParseTickersPage(j); });
    if (not page) {
      return std::unexpected(page.error());
    }
    symbols.insert(symbols.end(), std::make_move_iterator(page->symbols.begin()),
                   std::make_move_iterator(page->symbols.end()));
    url = page->next_url;
  }
  return symbols;
}

std::expected<std::vector<Split>, ProviderError> PolygonProvider::FetchSplits(
    const std::string& symbol) {
  const std::string url =
      std::string(kBaseUrl) + "/v3/reference/splits?ticker=" + symbol + "&limit=1000";
  auto body = Get(url);
  if (not body) {
    return std::unexpected(body.error());
  }
  return ParseOrError(*body, internal::ParseSplits);
}

std::expected<std::vector<Split>, ProviderError> PolygonProvider::FetchSplitsSince(Date since) {
  std::vector<Split> splits;
  std::string url = std::string(kBaseUrl) +
                    "/v3/reference/splits?execution_date.gte=" + ToIso(since) + "&limit=1000";

  while (not url.empty()) {
    auto body = Get(url);
    if (not body) {
      return std::unexpected(body.error());
    }
    auto page =
        ParseOrError(*body, [](const nlohmann::json& j) { return internal::ParseSplitsPage(j); });
    if (not page) {
      return std::unexpected(page.error());
    }
    splits.insert(splits.end(), std::make_move_iterator(page->splits.begin()),
                  std::make_move_iterator(page->splits.end()));
    url = page->next_url;
  }
  return splits;
}

std::expected<std::vector<NewsItem>, ProviderError> PolygonProvider::FetchNews(
    const std::string& symbol, Date since) {
  const std::string url = std::string(kBaseUrl) + "/v2/reference/news?ticker=" + symbol +
                          "&published_utc.gte=" + ToIso(since) + "&limit=100&sort=published_utc";
  auto body = Get(url);
  if (not body) {
    return std::unexpected(body.error());
  }
  return ParseOrError(
      *body, [&symbol](const nlohmann::json& j) { return internal::ParseNews(j, symbol); });
}

}  // namespace onyx::data
