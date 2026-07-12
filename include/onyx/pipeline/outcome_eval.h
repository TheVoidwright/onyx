#pragma once

#include <map>
#include <span>
#include <string>
#include <vector>

#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/domain/market.h"
#include "onyx/domain/pipeline.h"

namespace onyx::pipeline {

// Walk-forward status. The first four are terminal and map to the outcomes
// schema enum; the last two are in-flight (the trade is not yet resolved).
enum class OutcomeStatus {
  kTargetHit,
  kStopped,
  kExpired,
  kInvalidated,
  kAwaitingFill,
  kInTrade,
};

bool IsTerminal(OutcomeStatus status);
// Schema enum string for the four terminal statuses; empty for in-flight.
std::string OutcomeResultString(OutcomeStatus status);

struct OutcomeEval {
  OutcomeStatus status;
  double max_favorable;
  double max_adverse;
  int days_held;
  // In-flight only: sessions left in the W-window (fill window for
  // kAwaitingFill, hold window for kInTrade). Zero for terminal results.
  int sessions_remaining;
};

// Pure walk-forward evaluation of a single candidate against forward_bars — the
// daily bars strictly after the candidate's run as_of, ascending. Reads no
// store and no clock; see the M2 evaluator semantics for the full contract.
OutcomeEval EvaluateOutcome(const Candidate& candidate, std::span<const DailyBar> forward_bars);

struct WatchlistEntry {
  Candidate candidate;
  OutcomeEval eval;
  double last_close;
  bool has_last_close;
};

struct TransitionEntry {
  Candidate candidate;
  OutcomeEval eval;
};

struct SweepResult {
  std::vector<WatchlistEntry> watchlist;     // still open after this sweep
  std::vector<TransitionEntry> transitions;  // went terminal in this sweep
};

// Shared driver for `track` and `monitor`: evaluates every open scan candidate
// using bars up to as_of, persists terminal transitions (outcomes row +
// candidate status), and returns the still-open watchlist and the transitions
// made this sweep. Idempotent: candidates with an outcomes row are skipped.
SweepResult RunOutcomeSweep(Store& store, Date as_of);

struct SignalBreakdown {
  int total;
  int target_hit;
  int stopped;
  int expired;
  int invalidated;
};

struct OutcomeStats {
  int total;
  int target_hit;
  int stopped;
  int expired;
  int invalidated;
  int filled;  // total minus invalidated
  double avg_max_favorable;
  double avg_max_adverse;
  double avg_days_held;
  std::map<std::string, SignalBreakdown> by_signal;
};

// Aggregates all persisted outcomes (for `track`). Averages are over filled
// rows (everything except invalidated); zero when no rows are filled.
OutcomeStats ComputeOutcomeStats(std::span<const Outcome> rows);

}  // namespace onyx::pipeline
