#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "onyx/domain/analysis.h"
#include "onyx/domain/date.h"
#include "onyx/domain/market.h"
#include "onyx/domain/pipeline.h"

namespace SQLite {
class Database;
}

namespace onyx {

// Repository facade over the SQLite-backed M1 schema. Owns the sole
// connection used by a process; the operational rule is one writer at a
// time (see plan: "don't run scan while serve is mid-fetch").
//
// GetDailyBars() is the only bar-read API: point-in-time discipline (no
// lookahead) is enforced structurally here rather than by caller convention.
class Store {
 public:
  Store(Store&&) noexcept;
  Store& operator=(Store&&) noexcept;
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
  ~Store();

  // Opens (creating if absent) the SQLite database at db_path, applies WAL
  // mode, a 5000ms busy_timeout, foreign_keys ON, and runs idempotent
  // migrations.
  static std::expected<Store, std::string> Open(const std::filesystem::path& db_path);

  void UpsertDailyBars(std::span<const DailyBar> bars);

  // Returns up to lookback_bars bars for symbol with date <= as_of, ascending
  // by date (oldest first). Never returns a bar with date > as_of.
  std::vector<DailyBar> GetDailyBars(const std::string& symbol, Date as_of, int lookback_bars);

  // Forward-looking bar read for the outcome-evaluation drivers only: bars for
  // symbol with after < date <= until, ascending. Deliberately kept out of the
  // quant layer, which must never see bars past its own as_of.
  std::vector<DailyBar> GetForwardBars(const std::string& symbol, Date after, Date until);

  std::optional<Date> LatestBarDate();
  std::optional<Date> LatestBarDate(const std::string& symbol);
  void DeleteDailyBars(const std::string& symbol);

  void UpsertSymbols(std::span<const SymbolMeta> symbols);
  std::vector<SymbolMeta> GetActiveSymbols();

  void UpsertSplits(std::span<const Split> splits);
  std::vector<Split> GetSplits(const std::string& symbol);

  int64_t CreateRun(const std::string& kind, Date as_of, const std::string& config_hash,
                    const std::string& code_version);
  std::vector<Run> ListRuns(int limit);

  void InsertIndicatorSnapshot(int64_t run_id, const std::string& symbol,
                               const IndicatorSnapshot& snapshot);
  std::optional<IndicatorSnapshot> GetIndicatorSnapshot(int64_t run_id, const std::string& symbol);

  void InsertSignals(int64_t run_id, const std::string& symbol, std::span<const Signal> signals);
  std::vector<Signal> GetSignals(int64_t run_id, const std::string& symbol);

  // Returns the assigned candidates.id (candidate.id is ignored on input).
  int64_t InsertCandidate(const Candidate& candidate);
  // Ordered by rank; each Candidate is populated with its signals.
  std::vector<Candidate> GetCandidates(int64_t run_id);
  void UpdateCandidateStatus(int64_t candidate_id, const std::string& status);

  void InsertSentiment(const SentimentRecord& record);
  std::vector<SentimentRecord> GetSentiment(int64_t run_id);
  // Resumability query for Stage 2: candidate symbols in run_id with no
  // sentiment row yet.
  std::vector<std::string> CandidateSymbolsWithoutSentiment(int64_t run_id);

  void InsertAdvisory(const Advisory& advisory);
  std::vector<Advisory> GetAdvisories(int64_t run_id);

  // Scan candidates still eligible for evaluation: status is none of the four
  // terminal result strings and no outcomes row exists yet. Each is paired with
  // its run's as_of date.
  std::vector<OpenCandidate> ListOpenCandidates();
  void InsertOutcome(int64_t candidate_id, const std::string& result, double max_favorable,
                     double max_adverse, int days_held);
  // All persisted outcomes joined with their candidate's promoting signal,
  // symbol, run id, and run as-of date. When run_id is set, restricts to
  // outcomes whose candidate belongs to that run.
  std::vector<Outcome> ListOutcomes(std::optional<int64_t> run_id = std::nullopt);

  // Batch-appends provenance rows (order preserved). Records are immutable
  // once written - no update/delete, mirroring the audit-log use case.
  void AppendProvenance(const std::vector<ProvenanceRow>& records);
  // Provenance rows for run_id, oldest first.
  std::vector<ProvenanceRow> ListProvenance(int64_t run_id);

 private:
  explicit Store(std::unique_ptr<SQLite::Database> db);

  std::unique_ptr<SQLite::Database> db_;
};

}  // namespace onyx
