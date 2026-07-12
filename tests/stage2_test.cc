#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "fake_agent_gateway.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "onyx/pipeline/stage2_sentiment.h"

namespace onyx::pipeline {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

SentimentResultData Result(double polarity, double confidence, std::vector<std::string> catalysts,
                           std::string summary) {
  return SentimentResultData{.polarity = polarity,
                             .confidence = confidence,
                             .catalysts = std::move(catalysts),
                             .summary = std::move(summary)};
}

class FakeProvider : public MarketDataProvider {
 public:
  [[nodiscard]] Capabilities capabilities() const override { return Capabilities{}; }

  std::expected<std::vector<DailyBar>, ProviderError> FetchBulkDaily(Date /*d*/) override {
    return std::vector<DailyBar>{};
  }

  std::expected<std::vector<Bar>, ProviderError> FetchBars(const std::string& /*symbol*/,
                                                           Timespan /*ts*/,
                                                           DateRange /*range*/) override {
    return std::vector<Bar>{};
  }

  std::expected<std::vector<SymbolMeta>, ProviderError> FetchActiveSymbols() override {
    return std::vector<SymbolMeta>{};
  }

  std::expected<std::vector<Split>, ProviderError> FetchSplits(
      const std::string& /*symbol*/) override {
    return std::vector<Split>{};
  }

  std::expected<std::vector<Split>, ProviderError> FetchSplitsSince(Date /*since*/) override {
    return std::vector<Split>{};
  }

  std::expected<std::vector<NewsItem>, ProviderError> FetchNews(const std::string& symbol,
                                                                DateRange range) override {
    news_ranges_.push_back(range);
    const auto it = news_by_symbol_.find(symbol);
    if (it != news_by_symbol_.end()) {
      return it->second;
    }
    return std::vector<NewsItem>{};
  }

  void SetNews(const std::string& symbol, std::vector<NewsItem> news) {
    news_by_symbol_[symbol] = std::move(news);
  }

  void SetNewsError(const std::string& symbol, const ProviderError& error) {
    news_by_symbol_[symbol] = std::unexpected(error);
  }

  [[nodiscard]] const std::vector<DateRange>& news_ranges() const { return news_ranges_; }

 private:
  std::unordered_map<std::string, std::expected<std::vector<NewsItem>, ProviderError>>
      news_by_symbol_;
  std::vector<DateRange> news_ranges_;
};

class Stage2Test : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_stage2_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);

    auto store = Store::Open(db_path_);
    store_ = std::make_unique<Store>(std::move(*store));
    run_id_ = store_->CreateRun("scan", MakeDate(2026, 6, 1), "hash", "v1.0.0");
  }

  void TearDown() override { std::filesystem::remove(db_path_); }

  int64_t InsertCandidate(const std::string& symbol, Direction direction,
                          const std::string& promoting_signal) {
    Candidate candidate;
    candidate.run_id = run_id_;
    candidate.symbol = symbol;
    candidate.rank = 1;
    candidate.score = 0.5;
    candidate.direction = direction;
    candidate.levels = Levels{};
    candidate.promoting_signal = promoting_signal;
    candidate.status = "pending";
    return store_->InsertCandidate(candidate);
  }

  std::filesystem::path db_path_;
  std::unique_ptr<Store> store_;
  int64_t run_id_ = 0;
};

TEST_F(Stage2Test, HappyPathLongAligned) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.6, 0.8, {"earnings beat"}, "Strong quarter."));

  const auto result = RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  EXPECT_EQ(result.processed, 1);
  EXPECT_EQ(result.succeeded, 1);
  EXPECT_EQ(result.unavailable, 0);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_DOUBLE_EQ(sentiments[0].polarity, 0.6);
  EXPECT_DOUBLE_EQ(sentiments[0].confidence, 0.8);
  ASSERT_EQ(sentiments[0].catalysts.size(), 1U);
  EXPECT_EQ(sentiments[0].catalysts[0], "earnings beat");
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);

  const auto raw = nlohmann::json::parse(sentiments[0].raw_response);
  EXPECT_DOUBLE_EQ(raw.at("polarity").get<double>(), 0.6);
  EXPECT_EQ(raw.at("summary").get<std::string>(), "Strong quarter.");
}

TEST_F(Stage2Test, FetchNewsUpperBoundIsAsOf) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.6, 0.8, {"earnings beat"}, "Strong quarter."));

  const Date as_of = MakeDate(2026, 6, 1);
  RunStage2(*store_, provider, agent, run_id_, as_of, {});

  ASSERT_EQ(provider.news_ranges().size(), 1U);
  EXPECT_EQ(provider.news_ranges()[0].end, as_of);
}

TEST_F(Stage2Test, ShortAligned) {
  InsertCandidate("AMD", Direction::kShort, "rsi_reversal");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(-0.6, 0.8, {"downgrade"}, "Bearish outlook."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, OpposedWhenPolaritySignContradictsDirection) {
  InsertCandidate("TSLA", Direction::kLong, "macd_cross");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(-0.6, 0.8, {"recall"}, "Negative news."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kOpposed);
}

TEST_F(Stage2Test, PolarityAtBoundaryIsNotMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.2, 0.8, {}, "Marginal."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, PolarityJustBelowBoundaryIsMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.19, 0.8, {}, "Marginal."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kMixed);
}

TEST_F(Stage2Test, ConfidenceAtBoundaryIsNotMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.6, 0.3, {}, "Thin but clear."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, ConfidenceJustBelowBoundaryIsMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.6, 0.29, {}, "Too thin."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kMixed);
}

TEST_F(Stage2Test, AgentFailureProducesUnavailableAndContinues) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  InsertCandidate("AMD", Direction::kShort, "rsi_reversal");
  FakeProvider provider;
  FakeAgentGateway agent;
  // NVDA sorts first (inserted first), so it gets the error; AMD succeeds.
  agent.sentiment_responses.emplace_back(std::unexpected("sidecar error"));
  agent.sentiment_responses.emplace_back(Result(-0.6, 0.8, {"downgrade"}, "Bearish."));

  const auto result = RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  EXPECT_EQ(result.processed, 2);
  EXPECT_EQ(result.succeeded, 1);
  EXPECT_EQ(result.unavailable, 1);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 2U);
  for (const auto& record : sentiments) {
    if (record.symbol == "NVDA") {
      EXPECT_EQ(record.alignment, Alignment::kUnavailable);
      EXPECT_DOUBLE_EQ(record.polarity, 0.0);
      EXPECT_DOUBLE_EQ(record.confidence, 0.0);
      EXPECT_TRUE(record.catalysts.empty());
      EXPECT_EQ(record.raw_response, "sidecar error");
    } else if (record.symbol == "AMD") {
      EXPECT_EQ(record.alignment, Alignment::kAligned);
    } else {
      FAIL() << "unexpected symbol: " << record.symbol;
    }
  }
}

TEST_F(Stage2Test, ResumabilitySkipsExistingSentimentRows) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  InsertCandidate("AMD", Direction::kShort, "rsi_reversal");

  SentimentRecord existing;
  existing.run_id = run_id_;
  existing.symbol = "NVDA";
  existing.polarity = 0.9;
  existing.confidence = 0.9;
  existing.catalysts = {"pre-existing"};
  existing.alignment = Alignment::kAligned;
  existing.raw_response = "{}";
  store_->InsertSentiment(existing);

  FakeProvider provider;
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(-0.6, 0.8, {"downgrade"}, "Bearish."));

  const auto result = RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  EXPECT_EQ(result.processed, 1);
  EXPECT_EQ(result.succeeded, 1);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 2U);
  for (const auto& record : sentiments) {
    if (record.symbol == "NVDA") {
      EXPECT_DOUBLE_EQ(record.polarity, 0.9);  // untouched by the re-run
      ASSERT_EQ(record.catalysts.size(), 1U);
      EXPECT_EQ(record.catalysts[0], "pre-existing");
    } else if (record.symbol == "AMD") {
      EXPECT_EQ(record.alignment, Alignment::kAligned);  // short + bearish polarity
    }
  }
}

TEST_F(Stage2Test, ProviderNewsErrorStillProcessesWithNoRecentNews) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  provider.SetNewsError("NVDA",
                        ProviderError{.http_status = 500, .message = "provider unavailable"});
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.5, 0.5, {}, "No news available."));

  const auto result = RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  EXPECT_EQ(result.succeeded, 1);
  ASSERT_EQ(agent.sentiment_requests.size(), 1U);
  EXPECT_TRUE(agent.sentiment_requests[0].news_items.empty());
}

TEST_F(Stage2Test, RequestCarriesStructuredFields) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  NewsItem item;
  item.symbol = "NVDA";
  item.published_ts_ms = 1748736000000;  // 2025-06-01T00:00:00Z
  item.title = "Big product launch";
  item.description = "New chip announced";
  item.url = "https://example.com/a";
  item.source = "Reuters";
  provider.SetNews("NVDA", {item});
  FakeAgentGateway agent;
  agent.sentiment_responses.emplace_back(Result(0.5, 0.5, {}, "OK."));

  RunStage2(*store_, provider, agent, run_id_, MakeDate(2026, 6, 1), {});

  ASSERT_EQ(agent.sentiment_requests.size(), 1U);
  const SentimentRequestData& request = agent.sentiment_requests[0];
  EXPECT_EQ(request.symbol, "NVDA");
  EXPECT_EQ(request.direction, Direction::kLong);
  EXPECT_EQ(request.promoting_signal, "sma_cross_20_50");
  ASSERT_EQ(request.news_items.size(), 1U);
  EXPECT_EQ(request.news_items[0].title, "Big product launch");
  EXPECT_EQ(request.news_items[0].publisher, "Reuters");
  EXPECT_EQ(request.news_items[0].published_at, "2025-06-01");
  EXPECT_EQ(request.news_items[0].summary, "New chip announced");
}

}  // namespace
}  // namespace onyx::pipeline
