#include "data/provider/polygon_parsing.h"

#include <chrono>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace onyx::data::internal {
namespace {

nlohmann::json LoadFixture(const std::string& name) {
  std::ifstream in(std::string(ONYX_TEST_FIXTURES_DIR) + "/" + name);
  return nlohmann::json::parse(in);
}

TEST(ParseGroupedDailyTest, MapsFieldsAndStampsRequestedDate) {
  const auto body = LoadFixture("grouped_daily.json");
  const Date requested{std::chrono::year{2024}, std::chrono::month{1}, std::chrono::day{2}};

  const auto bars = ParseGroupedDaily(body, requested);

  ASSERT_EQ(bars.size(), 2U);
  EXPECT_EQ(bars[0].symbol, "AAPL");
  EXPECT_EQ(bars[0].date, requested);
  EXPECT_DOUBLE_EQ(bars[0].open, 187.15);
  EXPECT_DOUBLE_EQ(bars[0].high, 188.44);
  EXPECT_DOUBLE_EQ(bars[0].low, 183.885);
  EXPECT_DOUBLE_EQ(bars[0].close, 185.64);
  EXPECT_DOUBLE_EQ(bars[0].volume, 45970437);
  EXPECT_DOUBLE_EQ(bars[0].vwap, 185.9364);

  // MSFT's fixture omits "vw" - must default to 0.0, not throw.
  EXPECT_EQ(bars[1].symbol, "MSFT");
  EXPECT_EQ(bars[1].date, requested);
  EXPECT_DOUBLE_EQ(bars[1].vwap, 0.0);
}

TEST(ParseBarsTest, MapsFieldsAndAssignsTimespan) {
  const auto body = LoadFixture("aggs_bars.json");

  const auto bars = ParseBars(body, Timespan::kDay);

  ASSERT_EQ(bars.size(), 2U);
  EXPECT_EQ(bars[0].ts_ms, 1704171600000);
  EXPECT_EQ(bars[0].timespan, Timespan::kDay);
  EXPECT_DOUBLE_EQ(bars[0].close, 185.64);
  EXPECT_EQ(bars[1].ts_ms, 1704258000000);
  EXPECT_DOUBLE_EQ(bars[1].vwap, 182.2477);
}

TEST(ParseTickersPageTest, MapsFieldsAndCapturesNextUrl) {
  const auto body = LoadFixture("tickers.json");

  const auto page = ParseTickersPage(body);

  ASSERT_EQ(page.symbols.size(), 2U);
  const auto& aapl = page.symbols[0];
  EXPECT_EQ(aapl.symbol, "AAPL");
  EXPECT_EQ(aapl.name, "Apple Inc.");
  EXPECT_EQ(aapl.exchange, "XNAS");
  EXPECT_EQ(aapl.sector, "ELECTRONIC COMPUTERS");
  EXPECT_EQ(aapl.figi, "BBG000B9XRY4");
  EXPECT_TRUE(aapl.active);

  // Fixture's second entry omits sic_description - sector must default empty.
  const auto& other = page.symbols[1];
  EXPECT_EQ(other.symbol, "ZZZ_NO_SECTOR");
  EXPECT_EQ(other.sector, "");
  EXPECT_FALSE(other.active);

  EXPECT_EQ(page.next_url, "https://api.polygon.io/v3/reference/tickers?cursor=abc123def");
}

TEST(ParseTickersPageTest, EmptyNextUrlWhenAbsent) {
  const nlohmann::json body = {{"results", nlohmann::json::array()}};
  const auto page = ParseTickersPage(body);
  EXPECT_TRUE(page.symbols.empty());
  EXPECT_EQ(page.next_url, "");
}

TEST(ParseSplitsTest, ComputesRatioAsSplitToOverSplitFrom) {
  const auto body = LoadFixture("splits.json");

  const auto splits = ParseSplits(body);

  ASSERT_EQ(splits.size(), 3U);

  // 1-for-4 style split (from=1, to=4): forward split, ratio 4.0.
  EXPECT_EQ(splits[0].symbol, "AAPL");
  EXPECT_DOUBLE_EQ(splits[0].ratio, 4.0);
  EXPECT_EQ(ToIso(splits[0].ex_date), "2020-08-31");

  EXPECT_DOUBLE_EQ(splits[1].ratio, 7.0);

  // Reverse split (from=20, to=1): ratio 0.05, i.e. shares shrink 20x.
  EXPECT_EQ(splits[2].symbol, "GOOGL");
  EXPECT_DOUBLE_EQ(splits[2].ratio, 0.05);
}

TEST(ParseSplitsPageTest, MapsSplitsAndCapturesNextUrl) {
  const auto body = LoadFixture("splits_page.json");

  const auto page = ParseSplitsPage(body);

  ASSERT_EQ(page.splits.size(), 2U);
  EXPECT_EQ(page.splits[0].symbol, "AAPL");
  EXPECT_DOUBLE_EQ(page.splits[0].ratio, 4.0);
  EXPECT_EQ(page.splits[1].symbol, "GOOGL");
  EXPECT_DOUBLE_EQ(page.splits[1].ratio, 0.05);
  EXPECT_EQ(page.next_url, "https://api.polygon.io/v3/reference/splits?cursor=xyz789");
}

TEST(ParseSplitsPageTest, EmptyNextUrlWhenAbsent) {
  const auto body = LoadFixture("splits.json");

  const auto page = ParseSplitsPage(body);

  ASSERT_EQ(page.splits.size(), 3U);
  EXPECT_EQ(page.next_url, "");
}

TEST(ParseNewsTest, MapsFieldsAndParsesPublishedUtc) {
  const auto body = LoadFixture("news.json");

  const auto items = ParseNews(body, "AAPL");

  ASSERT_EQ(items.size(), 3U);
  EXPECT_EQ(items[0].symbol, "AAPL");
  EXPECT_EQ(items[0].title, "Apple Unveils New Product Line");
  EXPECT_EQ(items[0].description, "Apple announced a new product line at its event today.");
  EXPECT_EQ(items[0].url, "https://www.benzinga.com/apple-new-product");
  EXPECT_EQ(items[0].source, "Benzinga");
  EXPECT_EQ(items[0].published_ts_ms, 1704198896000);

  // Second item has fractional seconds in published_utc.
  EXPECT_EQ(items[1].source, "Reuters");
  EXPECT_EQ(items[1].published_ts_ms, 1704273330500);

  // Third item has a null "publisher" - must not throw, source defaults empty.
  EXPECT_EQ(items[2].source, "");
  EXPECT_EQ(items[2].title, "Apple Files New Patent");
}

TEST(ParseIsoUtcToMillisTest, ParsesWithAndWithoutFractionalSeconds) {
  EXPECT_EQ(ParseIsoUtcToMillis("2024-01-02T12:34:56Z"), 1704198896000);
  EXPECT_EQ(ParseIsoUtcToMillis("2024-01-03T09:15:30.500Z"), 1704273330500);
}

TEST(TimespanMappingTest, MapsMultiplierAndUnitPerTimespan) {
  EXPECT_EQ(TimespanMultiplier(Timespan::kDay), 1);
  EXPECT_EQ(TimespanUnit(Timespan::kDay), "day");
  EXPECT_EQ(TimespanMultiplier(Timespan::kHour), 1);
  EXPECT_EQ(TimespanUnit(Timespan::kHour), "hour");
  EXPECT_EQ(TimespanMultiplier(Timespan::kMinute5), 5);
  EXPECT_EQ(TimespanUnit(Timespan::kMinute5), "minute");
}

TEST(BuildNewsQueryTest, IncludesLowerAndUpperPublishedUtcBounds) {
  const DateRange range{
      .start = Date{std::chrono::year{2026}, std::chrono::month{5}, std::chrono::day{1}},
      .end = Date{std::chrono::year{2026}, std::chrono::month{6}, std::chrono::day{1}}};

  const std::string query = BuildNewsQuery("AAPL", range);

  EXPECT_EQ(query,
            "ticker=AAPL&published_utc.gte=2026-05-01&published_utc.lte=2026-06-01T23:59:59Z"
            "&limit=100&sort=published_utc");
}

TEST(AppendApiKeyTest, AddsQuestionMarkWhenUrlHasNoQueryString) {
  EXPECT_EQ(AppendApiKey("https://api.polygon.io/v3/reference/splits", "KEY123"),
            "https://api.polygon.io/v3/reference/splits?apiKey=KEY123");
}

TEST(AppendApiKeyTest, AddsAmpersandWhenUrlAlreadyHasQueryString) {
  EXPECT_EQ(AppendApiKey("https://api.polygon.io/v3/reference/tickers?cursor=abc", "KEY123"),
            "https://api.polygon.io/v3/reference/tickers?cursor=abc&apiKey=KEY123");
}

TEST(ExtractErrorMessageTest, PrefersJsonErrorField) {
  EXPECT_EQ(ExtractErrorMessage(R"({"status":"ERROR","error":"invalid api key"})"),
            "invalid api key");
}

TEST(ExtractErrorMessageTest, FallsBackToMessageField) {
  EXPECT_EQ(ExtractErrorMessage(R"({"status":"ERROR","message":"not found"})"), "not found");
}

TEST(ExtractErrorMessageTest, FallsBackToRawBodyWhenNotJson) {
  EXPECT_EQ(ExtractErrorMessage("internal server error"), "internal server error");
}

}  // namespace
}  // namespace onyx::data::internal
