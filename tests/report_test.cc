#include "onyx/report/report.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

#include "onyx/data/store.h"

namespace onyx::report {
namespace {

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream in(path);
  std::ostringstream buf;
  buf << in.rdbuf();
  return buf.str();
}

class ReportTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_report_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);

    output_dir_ = std::filesystem::path(::testing::TempDir()) /
                  (std::string("onyx_report_out_") +
                   ::testing::UnitTest::GetInstance()->current_test_info()->name());
    std::filesystem::remove_all(output_dir_);

    auto store = Store::Open(db_path_);
    ASSERT_TRUE(store.has_value()) << store.error();
    store_ = std::make_unique<Store>(std::move(*store));

    run_id_ = store_->CreateRun("scan", MakeDate(2026, 7, 12), "cfg-hash", "v1");

    macro_.trend_regime = "risk_on";
    macro_.realized_vol_pct = 12.3456;
    macro_.vol_regime = "low";
    macro_.sector_relative_strength = {{"XLK", 1.5}, {"XLE", -0.8}, {"XLF", 0.3}};
  }

  void TearDown() override {
    std::filesystem::remove(db_path_);
    std::filesystem::remove_all(output_dir_);
  }

  std::filesystem::path db_path_;
  std::filesystem::path output_dir_;
  std::unique_ptr<Store> store_;
  int64_t run_id_ = 0;
  MacroContext macro_;
};

Candidate MakeCandidate(int64_t run_id, const std::string& symbol, int rank, Direction direction) {
  Candidate candidate{};
  candidate.run_id = run_id;
  candidate.symbol = symbol;
  candidate.rank = rank;
  candidate.score = 0.876;
  candidate.direction = direction;
  candidate.levels = Levels{.entry_low = 101.111,
                            .entry_high = 103.222,
                            .stop = 96.333,
                            .targets = {110.444, 118.555},
                            .risk_reward = 2.5,
                            .hold_days_min = 3,
                            .hold_days_max = 5};
  candidate.promoting_signal = "sma_cross_20_50";
  candidate.status = "screened";
  return candidate;
}

TEST_F(ReportTest, RendersPicksMarketContextAndMethodNotes) {
  store_->InsertCandidate(MakeCandidate(run_id_, "AAPL", 1, Direction::kLong));
  store_->InsertCandidate(MakeCandidate(run_id_, "MSFT", 2, Direction::kShort));

  SentimentRecord sentiment;
  sentiment.run_id = run_id_;
  sentiment.symbol = "AAPL";
  sentiment.polarity = 0.65;
  sentiment.confidence = 0.8;
  sentiment.catalysts = {"earnings beat"};
  sentiment.alignment = Alignment::kAligned;
  sentiment.raw_response = "{}";
  store_->InsertSentiment(sentiment);

  Advisory market;
  market.run_id = run_id_;
  market.symbol = "_MARKET_";
  market.final_rank = 0;
  market.narrative_md = "Risk-on tape, tech leading the tape.";
  market.flags_json = "[]";
  store_->InsertAdvisory(market);

  Advisory msft_advisory;
  msft_advisory.run_id = run_id_;
  msft_advisory.symbol = "MSFT";
  msft_advisory.final_rank = 1;
  msft_advisory.narrative_md = "Short setup on weakening momentum.";
  msft_advisory.flags_json = R"(["counter-trend vs macro regime"])";
  store_->InsertAdvisory(msft_advisory);

  Advisory aapl_advisory;
  aapl_advisory.run_id = run_id_;
  aapl_advisory.symbol = "AAPL";
  aapl_advisory.final_rank = 2;
  aapl_advisory.narrative_md = "Long continuation, sentiment aligned.";
  aapl_advisory.flags_json = "[]";
  store_->InsertAdvisory(aapl_advisory);

  const auto result = WriteMarkdownReport(*store_, run_id_, macro_, output_dir_);
  ASSERT_TRUE(result.has_value()) << result.error();

  const std::filesystem::path expected_path =
      output_dir_ / ("onyx_report_2026-07-12_run" + std::to_string(run_id_) + ".md");
  EXPECT_EQ(*result, expected_path);
  ASSERT_TRUE(std::filesystem::exists(expected_path));

  const std::string content = ReadFile(expected_path);

  EXPECT_NE(content.find("# Onyx Weekly Report 2026-07-12"), std::string::npos);
  EXPECT_NE(content.find("## Market Context"), std::string::npos);
  EXPECT_NE(content.find("## Picks"), std::string::npos);
  EXPECT_NE(content.find("## Method Notes"), std::string::npos);

  // Market note is rendered in Market Context, not as a numbered pick.
  EXPECT_NE(content.find("Risk-on tape, tech leading the tape."), std::string::npos);
  EXPECT_EQ(content.find("_MARKET_"), std::string::npos);

  // Order by final_rank: MSFT (rank 1) before AAPL (rank 2).
  const std::size_t msft_pos = content.find("### 1. MSFT (SHORT)");
  const std::size_t aapl_pos = content.find("### 2. AAPL (LONG)");
  ASSERT_NE(msft_pos, std::string::npos);
  ASSERT_NE(aapl_pos, std::string::npos);
  EXPECT_LT(msft_pos, aapl_pos);

  // Numbers match seeded levels exactly, formatted to two decimals.
  EXPECT_NE(content.find("101.11 - 103.22"), std::string::npos);
  EXPECT_NE(content.find("96.33"), std::string::npos);
  EXPECT_NE(content.find("110.44 / 118.56"), std::string::npos);
  EXPECT_NE(content.find("2.50"), std::string::npos);
  EXPECT_NE(content.find("3-5 sessions"), std::string::npos);
  EXPECT_NE(content.find("0.88 / 1"), std::string::npos);  // MSFT: score 0.876 / rank 1
  EXPECT_NE(content.find("0.88 / 2"), std::string::npos);  // AAPL: score 0.876 / rank 2

  // Sentiment rendered for AAPL, unavailable for MSFT.
  EXPECT_NE(content.find("polarity 0.65"), std::string::npos);
  EXPECT_NE(content.find("confidence 0.80"), std::string::npos);
  EXPECT_NE(content.find("alignment aligned"), std::string::npos);
  EXPECT_NE(content.find("| Sentiment | unavailable |"), std::string::npos);

  // Flags rendered as warning lines.
  EXPECT_NE(content.find("**⚠ counter-trend vs macro regime**"), std::string::npos);

  // Sector RS present in Market Context.
  EXPECT_NE(content.find("XLK"), std::string::npos);
  EXPECT_NE(content.find("XLE"), std::string::npos);
}

TEST_F(ReportTest, ReturnsErrorWhenRunNotFound) {
  const auto result = WriteMarkdownReport(*store_, run_id_ + 999, macro_, output_dir_);
  EXPECT_FALSE(result.has_value());
}

}  // namespace
}  // namespace onyx::report
