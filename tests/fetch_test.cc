#include "onyx/pipeline/fetch.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/data/market_data_provider.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"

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

// Mirrors RunFetch's own range walk so tests stay correct regardless of what
// day the suite happens to run on.
std::vector<Date> ExpectedWeekdays(Date start, Date end) {
  std::vector<Date> weekdays;
  for (Date d = start; d <= end; d = AddDays(d, 1)) {
    if (not IsWeekend(d)) {
      weekdays.push_back(d);
    }
  }
  return weekdays;
}

int64_t ToEpochMillis(Date date) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::sys_days{date}.time_since_epoch())
      .count();
}

DailyBar MakeDailyBar(const std::string& symbol, Date date, double close) {
  DailyBar bar{};
  bar.symbol = symbol;
  bar.date = date;
  bar.open = close;
  bar.high = close;
  bar.low = close;
  bar.close = close;
  bar.volume = 1'000.0;
  bar.vwap = close;
  return bar;
}

Bar MakeBar(Date date, double close) {
  Bar bar{};
  bar.ts_ms = ToEpochMillis(date);
  bar.timespan = Timespan::kDay;
  bar.open = close;
  bar.high = close;
  bar.low = close;
  bar.close = close;
  bar.volume = 1'000.0;
  bar.vwap = close;
  return bar;
}

class FakeProvider : public MarketDataProvider {
 public:
  std::function<std::expected<std::vector<DailyBar>, ProviderError>(Date)> bulk_daily_fn =
      [](Date) {
        return std::expected<std::vector<DailyBar>, ProviderError>(std::vector<DailyBar>{});
      };
  std::function<std::expected<std::vector<Bar>, ProviderError>(const std::string&)> fetch_bars_fn =
      [](const std::string&) {
        return std::expected<std::vector<Bar>, ProviderError>(std::vector<Bar>{});
      };
  std::vector<SymbolMeta> active_symbols;
  std::vector<Split> splits_since_result;

  std::vector<Date> bulk_daily_calls;
  std::vector<std::string> refetch_calls;
  std::vector<Date> splits_since_calls;

  [[nodiscard]] Capabilities capabilities() const override {
    return Capabilities{.bulk_daily = true,
                        .intraday = false,
                        .news = false,
                        .splits = true,
                        .requests_per_minute = 1000};
  }

  std::expected<std::vector<DailyBar>, ProviderError> FetchBulkDaily(Date d) override {
    bulk_daily_calls.push_back(d);
    return bulk_daily_fn(d);
  }

  std::expected<std::vector<Bar>, ProviderError> FetchBars(const std::string& symbol,
                                                           Timespan /*timespan*/,
                                                           DateRange /*range*/) override {
    refetch_calls.push_back(symbol);
    return fetch_bars_fn(symbol);
  }

  std::expected<std::vector<SymbolMeta>, ProviderError> FetchActiveSymbols() override {
    return active_symbols;
  }

  std::expected<std::vector<Split>, ProviderError> FetchSplits(
      const std::string& /*symbol*/) override {
    return std::vector<Split>{};
  }

  std::expected<std::vector<Split>, ProviderError> FetchSplitsSince(Date since) override {
    splits_since_calls.push_back(since);
    return splits_since_result;
  }

  std::expected<std::vector<NewsItem>, ProviderError> FetchNews(const std::string& /*symbol*/,
                                                                DateRange /*range*/) override {
    return std::vector<NewsItem>{};
  }
};

Config MakeConfig() {
  Config config;
  config.provider_name = "fake";
  config.universe = data::UniverseConfig{
      .top_n = 100, .min_price = 5.0, .min_avg_dollar_volume = 1.0, .min_history_bars = 1};
  config.screen = ScreenConfig{.promote_top_n = 10};
  config.weights = WeightsConfig{};
  config.macro = MacroConfig{.counter_trend_penalty = 0.5,
                             .sector_tailwind_bonus = 0.1,
                             .spy_symbol = "SPY",
                             .sector_etfs = {"XLK"}};
  config.levels =
      LevelsConfig{.stop_atr_mult = 1.5, .entry_zone_atr_mult = 0.25, .fallback_rr = 2.0};
  config.llm = LlmConfig{.client = "test"};
  return config;
}

SymbolMeta MakeSymbol(const std::string& symbol) {
  return SymbolMeta{.symbol = symbol,
                    .name = symbol,
                    .exchange = "XNAS",
                    .sector = "",
                    .figi = "",
                    .active = true};
}

class FetchTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_fetch_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);
  }
  void TearDown() override { std::filesystem::remove(db_path_); }

  Store OpenStore() {
    auto store = Store::Open(db_path_);
    EXPECT_TRUE(store.has_value()) << store.error();
    return std::move(*store);
  }

  std::filesystem::path db_path_;
};

TEST_F(FetchTest, DateRangeWalkSkipsWeekends) {
  Store store = OpenStore();
  FakeProvider provider;
  provider.active_symbols = {MakeSymbol("AAPL")};

  const FetchConfig fetch_config{.backfill_calendar_days = 12};
  const auto result = RunFetch(store, provider, MakeConfig(), fetch_config);
  ASSERT_TRUE(result.has_value()) << result.error();

  const Date today = Today();
  const Date start = AddDays(today, -fetch_config.backfill_calendar_days);
  const std::vector<Date> expected = ExpectedWeekdays(start, today);

  EXPECT_EQ(provider.bulk_daily_calls, expected);
  EXPECT_EQ(result->days_fetched, static_cast<int>(expected.size()));
}

TEST_F(FetchTest, FiltersToAllowedSetIncludingMacroSymbols) {
  Store store = OpenStore();
  FakeProvider provider;
  provider.active_symbols = {MakeSymbol("AAPL")};
  provider.bulk_daily_fn = [](Date d) {
    return std::expected<std::vector<DailyBar>, ProviderError>(std::vector<DailyBar>{
        MakeDailyBar("AAPL", d, 100.0),
        MakeDailyBar("SPY", d, 400.0),
        MakeDailyBar("XLK", d, 200.0),
        MakeDailyBar("NOTALLOWED", d, 1.0),
    });
  };

  const FetchConfig fetch_config{.backfill_calendar_days = 3};
  const auto result = RunFetch(store, provider, MakeConfig(), fetch_config);
  ASSERT_TRUE(result.has_value()) << result.error();

  const Date today = Today();
  EXPECT_FALSE(store.GetDailyBars("AAPL", today, 10).empty());
  EXPECT_FALSE(store.GetDailyBars("SPY", today, 10).empty());
  EXPECT_FALSE(store.GetDailyBars("XLK", today, 10).empty());
  EXPECT_TRUE(store.GetDailyBars("NOTALLOWED", today, 10).empty());
}

TEST_F(FetchTest, HolidayEmptyResultIsNormal) {
  Store store = OpenStore();
  FakeProvider provider;
  provider.active_symbols = {MakeSymbol("AAPL")};
  // Default bulk_daily_fn returns an empty vector every day - a holiday every
  // day is a degenerate but valid case that must not be treated as failure.

  const FetchConfig fetch_config{.backfill_calendar_days = 10};
  const auto result = RunFetch(store, provider, MakeConfig(), fetch_config);
  ASSERT_TRUE(result.has_value()) << result.error();
  EXPECT_EQ(result->bars_upserted, 0);
  EXPECT_GT(result->days_fetched, 0);
}

TEST_F(FetchTest, AbortsAfterMoreThanFiveConsecutiveFailures) {
  Store store = OpenStore();
  FakeProvider provider;
  provider.active_symbols = {MakeSymbol("AAPL")};
  provider.bulk_daily_fn = [](Date) {
    return std::expected<std::vector<DailyBar>, ProviderError>(
        std::unexpected(ProviderError{.http_status = 500, .message = "rate limited"}));
  };

  const FetchConfig fetch_config{.backfill_calendar_days = 30};
  const auto result = RunFetch(store, provider, MakeConfig(), fetch_config);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("consecutive"), std::string::npos) << result.error();
}

TEST_F(FetchTest, SplitInvalidationDeletesAndRefetchesOnlySymbolsWithStoredBars) {
  Store store = OpenStore();
  const Date old_bar_date = AddDays(Today(), -30);
  store.UpsertDailyBars(std::vector<DailyBar>{MakeDailyBar("AAPL", old_bar_date, 50.0)});

  FakeProvider provider;
  provider.active_symbols = {MakeSymbol("AAPL"), MakeSymbol("NEWCO")};
  provider.splits_since_result = {
      Split{.symbol = "AAPL", .ex_date = Today(), .ratio = 4.0},
      Split{.symbol = "NEWCO", .ex_date = Today(), .ratio = 2.0},
  };
  const Date refetched_date = AddDays(Today(), -5);
  provider.fetch_bars_fn = [&](const std::string& symbol) {
    if (symbol == "AAPL") {
      return std::expected<std::vector<Bar>, ProviderError>(
          std::vector<Bar>{MakeBar(refetched_date, 12.5)});
    }
    return std::expected<std::vector<Bar>, ProviderError>(std::vector<Bar>{});
  };

  const FetchConfig fetch_config{.backfill_calendar_days = 10};
  const auto result = RunFetch(store, provider, MakeConfig(), fetch_config);
  ASSERT_TRUE(result.has_value()) << result.error();

  EXPECT_EQ(result->splits_invalidated, 1);
  EXPECT_NE(std::ranges::find(provider.refetch_calls, "AAPL"), provider.refetch_calls.end());
  EXPECT_EQ(std::ranges::find(provider.refetch_calls, "NEWCO"), provider.refetch_calls.end());

  const auto bars = store.GetDailyBars("AAPL", Today(), 100);
  ASSERT_EQ(bars.size(), 1U);
  EXPECT_EQ(bars[0].date, refetched_date);
  EXPECT_DOUBLE_EQ(bars[0].close, 12.5);
}

}  // namespace
}  // namespace onyx::pipeline
