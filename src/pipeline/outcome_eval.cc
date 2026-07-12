#include "onyx/pipeline/outcome_eval.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>

namespace onyx::pipeline {

namespace {

double FavorableExcursion(bool is_long, double fill, double max_high, double min_low) {
  const double raw = is_long ? (max_high - fill) : (fill - min_low);
  return std::max(0.0, raw / fill);
}

double AdverseExcursion(bool is_long, double fill, double max_high, double min_low) {
  const double raw = is_long ? (fill - min_low) : (max_high - fill);
  return std::max(0.0, raw / fill);
}

struct FillSearchResult {
  int fill_index = -1;
  bool invalidated_before_fill = false;
};

// Scans the first `min(window, forward_bars.size())` bars for the first one
// whose range intersects the entry zone. A non-filling bar that closes beyond
// the stop invalidates the setup before it ever triggers.
FillSearchResult FindFill(std::span<const DailyBar> forward_bars, bool is_long, double entry_low,
                          double entry_high, double stop, int window) {
  const int n = static_cast<int>(forward_bars.size());
  const int fill_search_end = std::min(window, n);
  for (int i = 0; i < fill_search_end; ++i) {
    const DailyBar& bar = forward_bars[i];
    if (bar.low <= entry_high and bar.high >= entry_low) {
      return {.fill_index = i, .invalidated_before_fill = false};
    }
    if ((is_long and bar.close < stop) or (not is_long and bar.close > stop)) {
      return {.fill_index = -1, .invalidated_before_fill = true};
    }
  }
  return {};
}

struct Resolution {
  OutcomeStatus status = OutcomeStatus::kExpired;
  int index = -1;
};

// Scans bars from fill through scan_end for a stop or target touch, updating
// the running high/low envelope as it goes. Conservative ordering: a bar
// whose range spans both stop and target is scored as a loss, so the stop is
// checked before the target.
Resolution ScanForResolution(std::span<const DailyBar> forward_bars, bool is_long, double stop,
                             bool has_target, double target1, int fill_index, int scan_end,
                             double& max_high, double& min_low) {
  for (int j = fill_index; j <= scan_end; ++j) {
    const DailyBar& bar = forward_bars[j];
    max_high = std::max(max_high, bar.high);
    min_low = std::min(min_low, bar.low);
    if (is_long) {
      if (bar.low <= stop) {
        return {.status = OutcomeStatus::kStopped, .index = j};
      }
      if (has_target and bar.high >= target1) {
        return {.status = OutcomeStatus::kTargetHit, .index = j};
      }
    } else {
      if (bar.high >= stop) {
        return {.status = OutcomeStatus::kStopped, .index = j};
      }
      if (has_target and bar.low <= target1) {
        return {.status = OutcomeStatus::kTargetHit, .index = j};
      }
    }
  }
  return {};
}

}  // namespace

bool IsTerminal(OutcomeStatus status) {
  switch (status) {
    case OutcomeStatus::kTargetHit:
    case OutcomeStatus::kStopped:
    case OutcomeStatus::kExpired:
    case OutcomeStatus::kInvalidated:
      return true;
    case OutcomeStatus::kAwaitingFill:
    case OutcomeStatus::kInTrade:
      return false;
  }
  return false;
}

std::string OutcomeResultString(OutcomeStatus status) {
  switch (status) {
    case OutcomeStatus::kTargetHit:
      return "target_hit";
    case OutcomeStatus::kStopped:
      return "stopped";
    case OutcomeStatus::kExpired:
      return "expired";
    case OutcomeStatus::kInvalidated:
      return "invalidated";
    case OutcomeStatus::kAwaitingFill:
    case OutcomeStatus::kInTrade:
      return "";
  }
  return "";
}

OutcomeEval EvaluateOutcome(const Candidate& candidate, std::span<const DailyBar> forward_bars) {
  const bool is_long = candidate.direction == Direction::kLong;
  const double entry_low = candidate.levels.entry_low;
  const double entry_high = candidate.levels.entry_high;
  const double stop = candidate.levels.stop;
  const bool has_target = not candidate.levels.targets.empty();
  const double target1 = has_target ? candidate.levels.targets.front() : 0.0;
  const int window = candidate.levels.hold_days_max;
  const int n = static_cast<int>(forward_bars.size());

  const FillSearchResult fill_search =
      FindFill(forward_bars, is_long, entry_low, entry_high, stop, window);
  if (fill_search.invalidated_before_fill) {
    return {.status = OutcomeStatus::kInvalidated,
            .max_favorable = 0.0,
            .max_adverse = 0.0,
            .days_held = 0,
            .sessions_remaining = 0};
  }
  const int fill_index = fill_search.fill_index;

  if (fill_index < 0) {
    // Full window seen without a trigger: the setup never fired. Fewer than W
    // bars available: the fill window is still open, so this is in-flight.
    if (n >= window) {
      return {.status = OutcomeStatus::kInvalidated,
              .max_favorable = 0.0,
              .max_adverse = 0.0,
              .days_held = 0,
              .sessions_remaining = 0};
    }
    return {.status = OutcomeStatus::kAwaitingFill,
            .max_favorable = 0.0,
            .max_adverse = 0.0,
            .days_held = 0,
            .sessions_remaining = window - n};
  }

  const DailyBar& fill_bar = forward_bars[fill_index];
  const double fill = std::clamp((entry_low + entry_high) / 2.0, fill_bar.low, fill_bar.high);

  const int window_end = fill_index + window - 1;
  const int last = n - 1;
  const int scan_end = std::min(window_end, last);

  double max_high = -std::numeric_limits<double>::infinity();
  double min_low = std::numeric_limits<double>::infinity();
  const Resolution resolution = ScanForResolution(forward_bars, is_long, stop, has_target, target1,
                                                  fill_index, scan_end, max_high, min_low);

  const double mfe = FavorableExcursion(is_long, fill, max_high, min_low);
  const double mae = AdverseExcursion(is_long, fill, max_high, min_low);

  if (resolution.index >= 0) {
    return {.status = resolution.status,
            .max_favorable = mfe,
            .max_adverse = mae,
            .days_held = resolution.index - fill_index + 1,
            .sessions_remaining = 0};
  }

  if (window_end <= last) {
    return {.status = OutcomeStatus::kExpired,
            .max_favorable = mfe,
            .max_adverse = mae,
            .days_held = window,
            .sessions_remaining = 0};
  }

  return {.status = OutcomeStatus::kInTrade,
          .max_favorable = mfe,
          .max_adverse = mae,
          .days_held = last - fill_index + 1,
          .sessions_remaining = window_end - last};
}

SweepResult RunOutcomeSweep(Store& store, Date as_of) {
  SweepResult result;
  for (const OpenCandidate& open : store.ListOpenCandidates()) {
    const std::vector<DailyBar> forward =
        store.GetForwardBars(open.candidate.symbol, open.run_as_of, as_of);
    const OutcomeEval eval = EvaluateOutcome(open.candidate, forward);

    if (IsTerminal(eval.status)) {
      const std::string result_string = OutcomeResultString(eval.status);
      store.InsertOutcome(open.candidate.id, result_string, eval.max_favorable, eval.max_adverse,
                          eval.days_held);
      store.UpdateCandidateStatus(open.candidate.id, result_string);
      result.transitions.push_back({.candidate = open.candidate, .eval = eval});
      continue;
    }

    WatchlistEntry entry;
    entry.candidate = open.candidate;
    entry.eval = eval;
    if (not forward.empty()) {
      entry.last_close = forward.back().close;
      entry.has_last_close = true;
    } else if (const std::vector<DailyBar> recent =
                   store.GetDailyBars(open.candidate.symbol, as_of, 1);
               not recent.empty()) {
      entry.last_close = recent.back().close;
      entry.has_last_close = true;
    } else {
      entry.last_close = 0.0;
      entry.has_last_close = false;
    }
    result.watchlist.push_back(std::move(entry));
  }
  return result;
}

OutcomeStats ComputeOutcomeStats(std::span<const Outcome> rows) {
  OutcomeStats stats{};
  stats.total = static_cast<int>(rows.size());

  double sum_favorable = 0.0;
  double sum_adverse = 0.0;
  int64_t sum_days = 0;

  for (const Outcome& row : rows) {
    SignalBreakdown& breakdown = stats.by_signal[row.promoting_signal];
    ++breakdown.total;
    if (row.result == "target_hit") {
      ++stats.target_hit;
      ++breakdown.target_hit;
    } else if (row.result == "stopped") {
      ++stats.stopped;
      ++breakdown.stopped;
    } else if (row.result == "expired") {
      ++stats.expired;
      ++breakdown.expired;
    } else if (row.result == "invalidated") {
      ++stats.invalidated;
      ++breakdown.invalidated;
    }

    if (row.result != "invalidated") {
      ++stats.filled;
      sum_favorable += row.max_favorable;
      sum_adverse += row.max_adverse;
      sum_days += row.days_held;
    }
  }

  if (stats.filled > 0) {
    stats.avg_max_favorable = sum_favorable / stats.filled;
    stats.avg_max_adverse = sum_adverse / stats.filled;
    stats.avg_days_held = static_cast<double>(sum_days) / stats.filled;
  }
  return stats;
}

}  // namespace onyx::pipeline
