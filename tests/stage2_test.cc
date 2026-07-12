#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/pipeline/stage2_sentiment.h"

namespace onyx::pipeline {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

// Scripts one response per Complete() call, in call order. A test that wants
// symbol-specific behavior relies on candidates being inserted (and thus
// processed) in a known order.
class FakeLlmClient : public LlmClient {
 public:
  explicit FakeLlmClient(std::vector<std::expected<nlohmann::json, LlmError>> responses)
      : responses_(std::move(responses)) {}

  std::expected<nlohmann::json, LlmError> Complete(const PromptRequest& req) override {
    prompts_.push_back(req.prompt);
    if (call_index_ >= responses_.size()) {
      return std::unexpected(LlmError{"FakeLlmClient: no more scripted responses"});
    }
    return responses_[call_index_++];
  }

  const std::vector<std::string>& prompts() const { return prompts_; }

 private:
  std::vector<std::expected<nlohmann::json, LlmError>> responses_;
  size_t call_index_ = 0;
  std::vector<std::string> prompts_;
};

class FakeProvider : public MarketDataProvider {
 public:
  Capabilities capabilities() const override { return Capabilities{}; }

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

  const std::vector<DateRange>& news_ranges() const { return news_ranges_; }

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

    template_path_ = std::filesystem::path(::testing::TempDir()) /
                     (std::string("onyx_stage2_template_") +
                      ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".md");
    std::ofstream(template_path_) << "SYMBOL={{SYMBOL}}\n"
                                     "DIRECTION={{DIRECTION}}\n"
                                     "PROMOTING_SIGNAL={{PROMOTING_SIGNAL}}\n"
                                     "NEWS:\n"
                                     "{{NEWS_ITEMS}}\n";

    auto store = Store::Open(db_path_);
    store_ = std::make_unique<Store>(std::move(*store));
    run_id_ = store_->CreateRun("scan", MakeDate(2026, 6, 1), "hash", "v1.0.0");
  }

  void TearDown() override {
    std::filesystem::remove(db_path_);
    std::filesystem::remove(template_path_);
  }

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

  static nlohmann::json Response(double polarity, double confidence,
                                 std::vector<std::string> catalysts, std::string summary) {
    return nlohmann::json{
        {"polarity", polarity},
        {"confidence", confidence},
        {"catalysts", std::move(catalysts)},
        {"summary", std::move(summary)},
    };
  }

  std::filesystem::path db_path_;
  std::filesystem::path template_path_;
  std::unique_ptr<Store> store_;
  int64_t run_id_ = 0;
};

TEST_F(Stage2Test, HappyPathLongAligned) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeLlmClient llm({Response(0.6, 0.8, {"earnings beat"}, "Strong quarter.")});

  const Stage2Config config;
  const auto result =
      RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), config, template_path_);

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
  FakeLlmClient llm({Response(0.6, 0.8, {"earnings beat"}, "Strong quarter.")});

  const Date as_of = MakeDate(2026, 6, 1);
  RunStage2(*store_, provider, llm, run_id_, as_of, Stage2Config{}, template_path_);

  ASSERT_EQ(provider.news_ranges().size(), 1U);
  EXPECT_EQ(provider.news_ranges()[0].end, as_of);
}

TEST_F(Stage2Test, ShortAligned) {
  InsertCandidate("AMD", Direction::kShort, "rsi_reversal");
  FakeProvider provider;
  FakeLlmClient llm({Response(-0.6, 0.8, {"downgrade"}, "Bearish outlook.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, OpposedWhenPolaritySignContradictsDirection) {
  InsertCandidate("TSLA", Direction::kLong, "macd_cross");
  FakeProvider provider;
  FakeLlmClient llm({Response(-0.6, 0.8, {"recall"}, "Negative news.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kOpposed);
}

TEST_F(Stage2Test, PolarityAtBoundaryIsNotMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeLlmClient llm({Response(0.2, 0.8, {}, "Marginal.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, PolarityJustBelowBoundaryIsMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeLlmClient llm({Response(0.19, 0.8, {}, "Marginal.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kMixed);
}

TEST_F(Stage2Test, ConfidenceAtBoundaryIsNotMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeLlmClient llm({Response(0.6, 0.3, {}, "Thin but clear.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, ConfidenceJustBelowBoundaryIsMixed) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeLlmClient llm({Response(0.6, 0.29, {}, "Too thin.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kMixed);
}

TEST_F(Stage2Test, InvalidJsonThenRetrySucceeds) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  FakeProvider provider;
  FakeLlmClient llm({
      std::unexpected(LlmError{"invalid json from model"}),
      Response(0.5, 0.7, {"catalyst"}, "Recovered on retry."),
  });

  const auto result = RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1),
                                Stage2Config{}, template_path_);

  EXPECT_EQ(result.succeeded, 1);
  EXPECT_EQ(result.unavailable, 0);
  const auto sentiments = store_->GetSentiment(run_id_);
  ASSERT_EQ(sentiments.size(), 1U);
  EXPECT_EQ(sentiments[0].alignment, Alignment::kAligned);
}

TEST_F(Stage2Test, BothAttemptsFailProducesUnavailableAndContinues) {
  InsertCandidate("NVDA", Direction::kLong, "sma_cross_20_50");
  InsertCandidate("AMD", Direction::kShort, "rsi_reversal");
  FakeProvider provider;
  FakeLlmClient llm({
      std::unexpected(LlmError{"first failure"}),
      std::unexpected(LlmError{"second failure"}),
      Response(-0.6, 0.8, {"downgrade"}, "Bearish."),
  });

  const auto result = RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1),
                                Stage2Config{}, template_path_);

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
      EXPECT_EQ(record.raw_response, "second failure");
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
  FakeLlmClient llm({Response(-0.6, 0.8, {"downgrade"}, "Bearish.")});

  const auto result = RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1),
                                Stage2Config{}, template_path_);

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
  FakeLlmClient llm({Response(0.5, 0.5, {}, "No news available.")});

  const auto result = RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1),
                                Stage2Config{}, template_path_);

  EXPECT_EQ(result.succeeded, 1);
  ASSERT_EQ(llm.prompts().size(), 1U);
  EXPECT_NE(llm.prompts()[0].find("NEWS:\nNO RECENT NEWS"), std::string::npos);
}

TEST_F(Stage2Test, TemplatePlaceholdersAreRendered) {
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
  FakeLlmClient llm({Response(0.5, 0.5, {}, "OK.")});

  RunStage2(*store_, provider, llm, run_id_, MakeDate(2026, 6, 1), Stage2Config{}, template_path_);

  ASSERT_EQ(llm.prompts().size(), 1U);
  const std::string& prompt = llm.prompts()[0];
  EXPECT_NE(prompt.find("SYMBOL=NVDA"), std::string::npos);
  EXPECT_NE(prompt.find("DIRECTION=long"), std::string::npos);
  EXPECT_NE(prompt.find("PROMOTING_SIGNAL=sma_cross_20_50"), std::string::npos);
  EXPECT_NE(prompt.find("[Reuters, 2025-06-01] Big product launch — New chip announced"),
            std::string::npos);
}

}  // namespace
}  // namespace onyx::pipeline
