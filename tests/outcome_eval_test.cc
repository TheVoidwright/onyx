#include "onyx/pipeline/outcome_eval.h"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/data/store.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/market.h"
#include "onyx/domain/pipeline.h"

namespace onyx::pipeline {
namespace {

DailyBar MakeBar(double open, double high, double low, double close) {
  DailyBar bar{};
  bar.open = open;
  bar.high = high;
  bar.low = low;
  bar.close = close;
  bar.volume = 1000.0;
  bar.vwap = close;
  return bar;
}

// Long setup: entry zone 100-102, stop 95, target1 110, hold window W = 5.
Candidate LongCandidate(int hold_days_max = 5) {
  Candidate candidate{};
  candidate.direction = Direction::kLong;
  candidate.levels.entry_low = 100.0;
  candidate.levels.entry_high = 102.0;
  candidate.levels.stop = 95.0;
  candidate.levels.targets = {110.0};
  candidate.levels.hold_days_min = 3;
  candidate.levels.hold_days_max = hold_days_max;
  return candidate;
}

// Short setup: entry zone 98-100, stop 105, target1 90, hold window W = 5.
Candidate ShortCandidate(int hold_days_max = 5) {
  Candidate candidate{};
  candidate.direction = Direction::kShort;
  candidate.levels.entry_low = 98.0;
  candidate.levels.entry_high = 100.0;
  candidate.levels.stop = 105.0;
  candidate.levels.targets = {90.0};
  candidate.levels.hold_days_min = 3;
  candidate.levels.hold_days_max = 5;
  return candidate;
}

TEST(EvaluateOutcomeTest, LongFillThenTarget) {
  const Candidate candidate = LongCandidate();
  const std::vector<DailyBar> bars = {
      MakeBar(101, 103, 101, 102),  // fill at i=0, fill price 101
      MakeBar(102, 105, 102, 104),
      MakeBar(104, 111, 104, 110),  // high 111 >= target 110
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kTargetHit);
  EXPECT_EQ(eval.days_held, 3);
  EXPECT_DOUBLE_EQ(eval.max_favorable, (111.0 - 101.0) / 101.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, 0.0);
}

TEST(EvaluateOutcomeTest, LongFillThenStop) {
  const Candidate candidate = LongCandidate();
  const std::vector<DailyBar> bars = {
      MakeBar(101, 103, 101, 102),  // fill at i=0, fill price 101
      MakeBar(101, 103, 94, 96),    // low 94 <= stop 95
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kStopped);
  EXPECT_EQ(eval.days_held, 2);
  EXPECT_DOUBLE_EQ(eval.max_favorable, (103.0 - 101.0) / 101.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, (101.0 - 94.0) / 101.0);
}

TEST(EvaluateOutcomeTest, SameBarStopAndTargetResolvesToStopped) {
  const Candidate candidate = LongCandidate();
  const std::vector<DailyBar> bars = {
      MakeBar(101, 103, 101, 102),  // fill at i=0
      MakeBar(101, 111, 94, 100),   // spans stop 95 and target 110 -> stopped
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kStopped);
  EXPECT_EQ(eval.days_held, 2);
}

TEST(EvaluateOutcomeTest, FillBarBreachesStopIntrabar) {
  const Candidate candidate = LongCandidate();
  // Fill bar's own range also touches the stop: it is a fill, and the stop
  // check on the fill bar resolves it as stopped with one session held.
  const std::vector<DailyBar> bars = {MakeBar(100, 101, 94, 96)};
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kStopped);
  EXPECT_EQ(eval.days_held, 1);
  EXPECT_DOUBLE_EQ(eval.max_adverse, (101.0 - 94.0) / 101.0);
}

TEST(EvaluateOutcomeTest, UnfilledFullWindowIsInvalidated) {
  const Candidate candidate = LongCandidate();  // W = 5
  std::vector<DailyBar> bars;
  bars.reserve(5);
  for (int i = 0; i < 5; ++i) {
    bars.push_back(MakeBar(104, 106, 103, 105));  // never touches entry, close above stop
  }
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kInvalidated);
  EXPECT_EQ(eval.days_held, 0);
  EXPECT_DOUBLE_EQ(eval.max_favorable, 0.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, 0.0);
}

TEST(EvaluateOutcomeTest, PreFillCloseBeyondStopIsInvalidated) {
  const Candidate candidate = LongCandidate();
  const std::vector<DailyBar> bars = {
      MakeBar(96, 97, 93, 94),  // no entry intersect (high 97 < entry_low 100), close 94 < stop 95
      MakeBar(101, 103, 101, 102),
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kInvalidated);
  EXPECT_EQ(eval.days_held, 0);
}

TEST(EvaluateOutcomeTest, FillThenExpiredWithExcursions) {
  const Candidate candidate = LongCandidate(/*hold_days_max=*/3);
  const std::vector<DailyBar> bars = {
      MakeBar(101, 103, 101, 102),  // fill at i=0, fill 101
      MakeBar(102, 104, 100, 103),
      MakeBar(103, 105, 99, 104),  // window full, no stop/target hit
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kExpired);
  EXPECT_EQ(eval.days_held, 3);
  EXPECT_DOUBLE_EQ(eval.max_favorable, (105.0 - 101.0) / 101.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, (101.0 - 99.0) / 101.0);
}

TEST(EvaluateOutcomeTest, ShortFillThenTarget) {
  const Candidate candidate = ShortCandidate();
  const std::vector<DailyBar> bars = {
      MakeBar(99, 101, 97, 99),  // fill at i=0, fill 99
      MakeBar(98, 101, 89, 91),  // low 89 <= target 90
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kTargetHit);
  EXPECT_EQ(eval.days_held, 2);
  EXPECT_DOUBLE_EQ(eval.max_favorable, (99.0 - 89.0) / 99.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, (101.0 - 99.0) / 99.0);
}

TEST(EvaluateOutcomeTest, ShortFillThenStop) {
  const Candidate candidate = ShortCandidate();
  const std::vector<DailyBar> bars = {
      MakeBar(99, 101, 97, 99),    // fill at i=0, fill 99
      MakeBar(100, 106, 98, 104),  // high 106 >= stop 105
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kStopped);
  EXPECT_EQ(eval.days_held, 2);
  EXPECT_DOUBLE_EQ(eval.max_favorable, (99.0 - 97.0) / 99.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, (106.0 - 99.0) / 99.0);
}

TEST(EvaluateOutcomeTest, BarsExhaustedMidWindowIsInTrade) {
  const Candidate candidate = LongCandidate();  // W = 5
  const std::vector<DailyBar> bars = {
      MakeBar(101, 103, 101, 102),  // fill at i=0
      MakeBar(102, 104, 100, 103),
      MakeBar(103, 105, 99, 104),  // only 3 of 5 window bars available
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kInTrade);
  EXPECT_FALSE(IsTerminal(eval.status));
  EXPECT_EQ(eval.days_held, 3);
  EXPECT_EQ(eval.sessions_remaining, 2);
  EXPECT_DOUBLE_EQ(eval.max_favorable, (105.0 - 101.0) / 101.0);
  EXPECT_DOUBLE_EQ(eval.max_adverse, (101.0 - 99.0) / 101.0);
}

TEST(EvaluateOutcomeTest, BarsExhaustedBeforeFillIsAwaitingFill) {
  const Candidate candidate = LongCandidate();  // W = 5
  const std::vector<DailyBar> bars = {
      MakeBar(104, 106, 103, 105),  // no entry intersect, close above stop
      MakeBar(104, 106, 103, 105),
  };
  const OutcomeEval eval = EvaluateOutcome(candidate, bars);
  EXPECT_EQ(eval.status, OutcomeStatus::kAwaitingFill);
  EXPECT_FALSE(IsTerminal(eval.status));
  EXPECT_EQ(eval.days_held, 0);
  EXPECT_EQ(eval.sessions_remaining, 3);
}

// --- Store-backed driver and persistence tests ----------------------------

Date MakeDate(int year, unsigned month, unsigned day) {
  return Date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

class OutcomeStoreTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_outcome_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);
  }
  void TearDown() override { std::filesystem::remove(db_path_); }

  static void PutBar(Store& store, const std::string& symbol, Date date, double high, double low,
                     double close) {
    DailyBar bar = MakeBar(close, high, low, close);
    bar.symbol = symbol;
    bar.date = date;
    const std::array<DailyBar, 1> one{bar};
    store.UpsertDailyBars(one);
  }

  static int64_t PutLongCandidate(Store& store, int64_t run_id, const std::string& symbol,
                                  const std::string& promoting_signal) {
    Candidate candidate = LongCandidate();
    candidate.run_id = run_id;
    candidate.symbol = symbol;
    candidate.rank = 1;
    candidate.score = 0.5;
    candidate.levels.risk_reward = 2.0;
    candidate.promoting_signal = promoting_signal;
    candidate.status = "screened";
    return store.InsertCandidate(candidate);
  }

  std::filesystem::path db_path_;
};

TEST_F(OutcomeStoreTest, GetForwardBarsIsStrictlyAfterAndAscending) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();
  for (unsigned day = 1; day <= 5; ++day) {
    PutBar(*store, "AAA", MakeDate(2026, 1, day), 10, 9, 9.5);
  }
  const auto bars = store->GetForwardBars("AAA", MakeDate(2026, 1, 2), MakeDate(2026, 1, 4));
  ASSERT_EQ(bars.size(), 2U);
  EXPECT_EQ(bars.front().date, MakeDate(2026, 1, 3));
  EXPECT_EQ(bars.back().date, MakeDate(2026, 1, 4));
}

TEST_F(OutcomeStoreTest, ListOpenCandidatesExcludesTerminalAndEvaluatedAndNonScan) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  const int64_t scan_run = store->CreateRun("scan", MakeDate(2026, 1, 1), "h", "v");
  const int64_t open_id = PutLongCandidate(*store, scan_run, "AAA", "macd_cross");
  const int64_t terminal_id = PutLongCandidate(*store, scan_run, "BBB", "macd_cross");
  const int64_t evaluated_id = PutLongCandidate(*store, scan_run, "CCC", "macd_cross");
  store->UpdateCandidateStatus(terminal_id, "stopped");
  store->InsertOutcome(evaluated_id, "target_hit", 0.1, 0.02, 3);

  const int64_t refresh_run = store->CreateRun("refresh", MakeDate(2026, 1, 1), "h", "v");
  PutLongCandidate(*store, refresh_run, "DDD", "macd_cross");

  const auto open = store->ListOpenCandidates();
  ASSERT_EQ(open.size(), 1U);
  EXPECT_EQ(open.front().candidate.id, open_id);
  EXPECT_EQ(open.front().candidate.symbol, "AAA");
  EXPECT_EQ(open.front().run_as_of, MakeDate(2026, 1, 1));
}

TEST_F(OutcomeStoreTest, SweepPersistsTerminalAndIsIdempotent) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  const int64_t run_id = store->CreateRun("scan", MakeDate(2026, 1, 1), "h", "v");
  const int64_t candidate_id = PutLongCandidate(*store, run_id, "AAA", "macd_cross");
  PutBar(*store, "AAA", MakeDate(2026, 1, 2), 103, 101, 102);  // fill
  PutBar(*store, "AAA", MakeDate(2026, 1, 3), 111, 104, 110);  // target

  const SweepResult first = RunOutcomeSweep(*store, MakeDate(2026, 1, 10));
  ASSERT_EQ(first.transitions.size(), 1U);
  EXPECT_EQ(first.transitions.front().eval.status, OutcomeStatus::kTargetHit);
  EXPECT_TRUE(first.watchlist.empty());

  const auto outcomes = store->ListOutcomes();
  ASSERT_EQ(outcomes.size(), 1U);
  EXPECT_EQ(outcomes.front().candidate_id, candidate_id);
  EXPECT_EQ(outcomes.front().result, "target_hit");
  EXPECT_EQ(outcomes.front().promoting_signal, "macd_cross");

  const SweepResult second = RunOutcomeSweep(*store, MakeDate(2026, 1, 10));
  EXPECT_TRUE(second.transitions.empty());
  EXPECT_TRUE(second.watchlist.empty());
  EXPECT_EQ(store->ListOutcomes().size(), 1U);
}

TEST_F(OutcomeStoreTest, SweepReportsInFlightCandidateOnWatchlist) {
  auto store = Store::Open(db_path_);
  ASSERT_TRUE(store.has_value()) << store.error();

  const int64_t run_id = store->CreateRun("scan", MakeDate(2026, 1, 1), "h", "v");
  PutLongCandidate(*store, run_id, "AAA", "macd_cross");
  PutBar(*store, "AAA", MakeDate(2026, 1, 2), 103, 101, 102);  // fill, window still open

  const SweepResult sweep = RunOutcomeSweep(*store, MakeDate(2026, 1, 10));
  EXPECT_TRUE(sweep.transitions.empty());
  ASSERT_EQ(sweep.watchlist.size(), 1U);
  EXPECT_EQ(sweep.watchlist.front().eval.status, OutcomeStatus::kInTrade);
  EXPECT_TRUE(sweep.watchlist.front().has_last_close);
  EXPECT_DOUBLE_EQ(sweep.watchlist.front().last_close, 102.0);
  EXPECT_TRUE(store->ListOutcomes().empty());
}

TEST(ComputeOutcomeStatsTest, AggregatesCountsAndFilledAverages) {
  const std::vector<Outcome> rows = {
      {.candidate_id = 1,
       .result = "target_hit",
       .max_favorable = 0.10,
       .max_adverse = 0.02,
       .days_held = 4,
       .promoting_signal = "macd_cross"},
      {.candidate_id = 2,
       .result = "stopped",
       .max_favorable = 0.03,
       .max_adverse = 0.06,
       .days_held = 2,
       .promoting_signal = "macd_cross"},
      {.candidate_id = 3,
       .result = "invalidated",
       .max_favorable = 0.0,
       .max_adverse = 0.0,
       .days_held = 0,
       .promoting_signal = "rsi_reversal"},
  };
  const OutcomeStats stats = ComputeOutcomeStats(rows);
  EXPECT_EQ(stats.total, 3);
  EXPECT_EQ(stats.target_hit, 1);
  EXPECT_EQ(stats.stopped, 1);
  EXPECT_EQ(stats.invalidated, 1);
  EXPECT_EQ(stats.filled, 2);
  EXPECT_DOUBLE_EQ(stats.avg_max_favorable, (0.10 + 0.03) / 2.0);
  EXPECT_DOUBLE_EQ(stats.avg_max_adverse, (0.02 + 0.06) / 2.0);
  EXPECT_DOUBLE_EQ(stats.avg_days_held, (4.0 + 2.0) / 2.0);
  ASSERT_TRUE(stats.by_signal.contains("macd_cross"));
  EXPECT_EQ(stats.by_signal.at("macd_cross").total, 2);
  EXPECT_EQ(stats.by_signal.at("macd_cross").target_hit, 1);
  EXPECT_EQ(stats.by_signal.at("rsi_reversal").invalidated, 1);
}

}  // namespace
}  // namespace onyx::pipeline
