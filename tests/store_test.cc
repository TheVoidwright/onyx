#include "onyx/data/store.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace onyx {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

class StoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_store_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);
  }

  void TearDown() override { std::filesystem::remove(db_path_); }

  std::filesystem::path db_path_;
};

TEST_F(StoreTest, OpenCreatesSchemaAndReopenIsIdempotent) {
  {
    auto store = Store::Open(db_path_);
    ASSERT_TRUE(store.has_value()) << store.error();
    EXPECT_EQ(store->LatestBarDate(), std::nullopt);
  }

  auto reopened = Store::Open(db_path_);
  ASSERT_TRUE(reopened.has_value()) << reopened.error();
  EXPECT_EQ(reopened->GetActiveSymbols().size(), 0U);
}

TEST_F(StoreTest, GetDailyBarsNeverReturnsBarsPastAsOf) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  std::vector<DailyBar> bars;
  for (int day = 1; day <= 20; ++day) {
    DailyBar bar;
    bar.symbol = "AAPL";
    bar.date = MakeDate(2026, 1, static_cast<unsigned>(day));
    bar.open = 100.0 + day;
    bar.high = 101.0 + day;
    bar.low = 99.0 + day;
    bar.close = 100.5 + day;
    bar.volume = 1000.0;
    bar.vwap = 100.2 + day;
    bars.push_back(bar);
  }
  store->UpsertDailyBars(bars);

  const Date as_of = MakeDate(2026, 1, 10);
  const auto result = store->GetDailyBars("AAPL", as_of, 5);

  ASSERT_EQ(result.size(), 5U);
  for (const auto& bar : result) {
    EXPECT_LE(bar.date, as_of);
  }
  EXPECT_TRUE(std::ranges::is_sorted(result, {}, &DailyBar::date));
  EXPECT_EQ(result.back().date, as_of);
  EXPECT_EQ(result.front().date, MakeDate(2026, 1, 6));
}

TEST_F(StoreTest, UpsertDailyBarsIsIdempotentOnSymbolDate) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  DailyBar bar;
  bar.symbol = "MSFT";
  bar.date = MakeDate(2026, 2, 1);
  bar.open = 10;
  bar.high = 11;
  bar.low = 9;
  bar.close = 10.5;
  bar.volume = 500;
  bar.vwap = 10.1;
  std::vector<DailyBar> bars{bar};
  store->UpsertDailyBars(bars);

  bar.close = 99.0;
  bars = {bar};
  store->UpsertDailyBars(bars);

  const auto result = store->GetDailyBars("MSFT", MakeDate(2026, 2, 28), 10);
  ASSERT_EQ(result.size(), 1U);
  EXPECT_DOUBLE_EQ(result[0].close, 99.0);
}

TEST_F(StoreTest, CandidateRoundTripWithSignalsAndStatusAndSentimentResumability) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  const int64_t run_id = store->CreateRun("scan", MakeDate(2026, 3, 1), "hash123", "v1.0.0");

  Candidate candidate;
  candidate.run_id = run_id;
  candidate.symbol = "NVDA";
  candidate.rank = 1;
  candidate.score = 0.87;
  candidate.direction = Direction::kLong;
  candidate.levels.entry_low = 100.0;
  candidate.levels.entry_high = 102.0;
  candidate.levels.stop = 95.0;
  candidate.levels.targets = {110.0, 120.0};
  candidate.levels.risk_reward = 2.5;
  candidate.levels.hold_days_min = 3;
  candidate.levels.hold_days_max = 5;
  candidate.promoting_signal = "sma_cross_20_50";
  candidate.status = "pending";

  Signal signal;
  signal.type = "sma_cross_20_50";
  signal.direction = Direction::kLong;
  signal.strength = 0.7;
  signal.timeframe = Timeframe::kDaily;
  signal.params_json = R"({"fast":20,"slow":50})";
  candidate.signals = {signal};

  const int64_t candidate_id = store->InsertCandidate(candidate);

  Candidate other;
  other.run_id = run_id;
  other.symbol = "AMD";
  other.rank = 2;
  other.score = 0.5;
  other.direction = Direction::kShort;
  other.levels = candidate.levels;
  other.promoting_signal = "rsi_reversal";
  other.status = "pending";
  store->InsertCandidate(other);

  const auto candidates = store->GetCandidates(run_id);
  ASSERT_EQ(candidates.size(), 2U);
  EXPECT_EQ(candidates[0].symbol, "NVDA");
  EXPECT_EQ(candidates[0].rank, 1);
  ASSERT_EQ(candidates[0].signals.size(), 1U);
  EXPECT_EQ(candidates[0].signals[0].type, "sma_cross_20_50");
  EXPECT_DOUBLE_EQ(candidates[0].levels.targets[1], 120.0);
  EXPECT_EQ(candidates[1].symbol, "AMD");

  store->UpdateCandidateStatus(candidate_id, "promoted");
  const auto updated = store->GetCandidates(run_id);
  EXPECT_EQ(updated[0].status, "promoted");

  auto missing_sentiment = store->CandidateSymbolsWithoutSentiment(run_id);
  ASSERT_EQ(missing_sentiment.size(), 2U);
  EXPECT_EQ(missing_sentiment[0], "NVDA");
  EXPECT_EQ(missing_sentiment[1], "AMD");

  SentimentRecord sentiment;
  sentiment.run_id = run_id;
  sentiment.symbol = "NVDA";
  sentiment.polarity = 0.6;
  sentiment.confidence = 0.8;
  sentiment.catalysts = {"earnings beat"};
  sentiment.alignment = Alignment::kAligned;
  sentiment.raw_response = "{}";
  store->InsertSentiment(sentiment);

  missing_sentiment = store->CandidateSymbolsWithoutSentiment(run_id);
  ASSERT_EQ(missing_sentiment.size(), 1U);
  EXPECT_EQ(missing_sentiment[0], "AMD");

  const auto sentiments = store->GetSentiment(run_id);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].catalysts.size(), 1U);
  EXPECT_EQ(sentiments[0].catalysts[0], "earnings beat");
}

TEST_F(StoreTest, RunCreationAndListingRoundTrip) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  const int64_t run1 = store->CreateRun("scan", MakeDate(2026, 4, 1), "hashA", "v1.0.0");
  const int64_t run2 = store->CreateRun("refresh", MakeDate(2026, 4, 2), "hashB", "v1.0.1");
  EXPECT_NE(run1, run2);

  const auto runs = store->ListRuns(10);
  ASSERT_EQ(runs.size(), 2U);
  EXPECT_EQ(runs[0].run_id, run2);
  EXPECT_EQ(runs[0].kind, "refresh");
  EXPECT_EQ(runs[1].run_id, run1);
  EXPECT_EQ(runs[1].config_hash, "hashA");

  const auto limited = store->ListRuns(1);
  ASSERT_EQ(limited.size(), 1U);
  EXPECT_EQ(limited[0].run_id, run2);
}

}  // namespace
}  // namespace onyx
