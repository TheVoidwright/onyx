#include "onyx/data/store.h"

#include <algorithm>
#include <array>
#include <unordered_map>
#include <utility>

#include <SQLiteCpp/SQLiteCpp.h>
#include <nlohmann/json.hpp>

namespace onyx {

namespace {

struct Migration {
  int version;
  const char* sql;
};

constexpr std::array<Migration, 3> kMigrations = {{
    {.version = 1, .sql = R"sql(
      CREATE TABLE IF NOT EXISTS symbols (
        symbol TEXT PRIMARY KEY,
        name TEXT NOT NULL,
        exchange TEXT NOT NULL,
        sector TEXT NOT NULL,
        figi TEXT NOT NULL,
        active INTEGER NOT NULL,
        updated_at TEXT NOT NULL
      );

      CREATE TABLE IF NOT EXISTS bars_daily (
        symbol TEXT NOT NULL,
        date TEXT NOT NULL,
        open REAL NOT NULL,
        high REAL NOT NULL,
        low REAL NOT NULL,
        close REAL NOT NULL,
        volume REAL NOT NULL,
        vwap REAL NOT NULL,
        PRIMARY KEY (symbol, date)
      );
      CREATE INDEX IF NOT EXISTS idx_bars_daily_symbol_date ON bars_daily (symbol, date);

      CREATE TABLE IF NOT EXISTS bars_intraday (
        symbol TEXT NOT NULL,
        ts INTEGER NOT NULL,
        timespan TEXT NOT NULL,
        open REAL NOT NULL,
        high REAL NOT NULL,
        low REAL NOT NULL,
        close REAL NOT NULL,
        volume REAL NOT NULL,
        vwap REAL NOT NULL,
        PRIMARY KEY (symbol, ts, timespan)
      );

      CREATE TABLE IF NOT EXISTS splits (
        symbol TEXT NOT NULL,
        ex_date TEXT NOT NULL,
        ratio REAL NOT NULL,
        PRIMARY KEY (symbol, ex_date)
      );

      CREATE TABLE IF NOT EXISTS runs (
        run_id INTEGER PRIMARY KEY AUTOINCREMENT,
        kind TEXT NOT NULL,
        as_of_date TEXT NOT NULL,
        config_hash TEXT NOT NULL,
        code_version TEXT NOT NULL,
        started_at TEXT NOT NULL
      );

      CREATE TABLE IF NOT EXISTS indicator_snapshots (
        run_id INTEGER NOT NULL REFERENCES runs (run_id),
        symbol TEXT NOT NULL,
        close REAL NOT NULL,
        sma20 REAL NOT NULL,
        sma50 REAL NOT NULL,
        sma200 REAL NOT NULL,
        rsi14 REAL NOT NULL,
        macd REAL NOT NULL,
        macd_signal REAL NOT NULL,
        macd_hist REAL NOT NULL,
        atr14 REAL NOT NULL,
        obv REAL NOT NULL,
        rvol REAL NOT NULL,
        avg_dollar_volume_20d REAL NOT NULL,
        PRIMARY KEY (run_id, symbol)
      );

      CREATE TABLE IF NOT EXISTS signals (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        run_id INTEGER NOT NULL REFERENCES runs (run_id),
        symbol TEXT NOT NULL,
        type TEXT NOT NULL,
        direction TEXT NOT NULL,
        strength REAL NOT NULL,
        timeframe TEXT NOT NULL,
        params_json TEXT NOT NULL
      );
      CREATE INDEX IF NOT EXISTS idx_signals_run_symbol ON signals (run_id, symbol);

      CREATE TABLE IF NOT EXISTS candidates (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        run_id INTEGER NOT NULL REFERENCES runs (run_id),
        symbol TEXT NOT NULL,
        rank INTEGER NOT NULL,
        score REAL NOT NULL,
        direction TEXT NOT NULL,
        entry_low REAL NOT NULL,
        entry_high REAL NOT NULL,
        stop REAL NOT NULL,
        targets_json TEXT NOT NULL,
        risk_reward REAL NOT NULL,
        hold_days_min INTEGER NOT NULL,
        hold_days_max INTEGER NOT NULL,
        promoting_signal TEXT NOT NULL,
        status TEXT NOT NULL
      );
      CREATE INDEX IF NOT EXISTS idx_candidates_run_rank ON candidates (run_id, rank);

      CREATE TABLE IF NOT EXISTS sentiment (
        run_id INTEGER NOT NULL REFERENCES runs (run_id),
        symbol TEXT NOT NULL,
        polarity REAL NOT NULL,
        confidence REAL NOT NULL,
        catalysts_json TEXT NOT NULL,
        alignment TEXT NOT NULL,
        raw_response TEXT NOT NULL,
        PRIMARY KEY (run_id, symbol)
      );
      CREATE INDEX IF NOT EXISTS idx_sentiment_run_symbol ON sentiment (run_id, symbol);

      CREATE TABLE IF NOT EXISTS advisories (
        run_id INTEGER NOT NULL REFERENCES runs (run_id),
        symbol TEXT NOT NULL,
        final_rank INTEGER NOT NULL,
        narrative_md TEXT NOT NULL,
        flags_json TEXT NOT NULL,
        PRIMARY KEY (run_id, symbol)
      );

      CREATE TABLE IF NOT EXISTS outcomes (
        candidate_id INTEGER NOT NULL REFERENCES candidates (id),
        result TEXT NOT NULL,
        max_favorable REAL NOT NULL,
        max_adverse REAL NOT NULL,
        days_held INTEGER NOT NULL
      );
    )sql"},
    // idx_bars_daily_symbol_date duplicated the bars_daily PRIMARY KEY index
    // (symbol, date); drop it rather than editing migration 1, which has
    // already run on dev databases.
    {.version = 2, .sql = "DROP INDEX IF EXISTS idx_bars_daily_symbol_date;"},
    {.version = 3, .sql = R"sql(
      CREATE TABLE IF NOT EXISTS agent_provenance (
        id INTEGER PRIMARY KEY AUTOINCREMENT,
        run_id INTEGER REFERENCES runs (run_id),
        stage TEXT NOT NULL,
        tool_name TEXT NOT NULL,
        args_json TEXT NOT NULL,
        result_digest TEXT NOT NULL,
        result_json TEXT NOT NULL,
        created_at TEXT NOT NULL
      );
      CREATE INDEX IF NOT EXISTS idx_agent_provenance_run ON agent_provenance (run_id);
    )sql"},
}};

void ApplyMigrations(SQLite::Database& db) {
  db.exec(
      "CREATE TABLE IF NOT EXISTS schema_version ("
      "version INTEGER PRIMARY KEY, applied_at TEXT NOT NULL)");

  int current_version = 0;
  {
    SQLite::Statement version_query(db, "SELECT MAX(version) FROM schema_version");
    if (version_query.executeStep() and not version_query.getColumn(0).isNull()) {
      current_version = version_query.getColumn(0).getInt();
    }
  }

  for (const auto& migration : kMigrations) {
    if (migration.version <= current_version) {
      continue;
    }
    SQLite::Transaction txn(db);
    db.exec(migration.sql);
    SQLite::Statement insert(db,
                             "INSERT INTO schema_version (version, applied_at) VALUES (?, "
                             "strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))");
    insert.bind(1, migration.version);
    insert.exec();
    txn.commit();
  }
}

std::string EncodeDoubles(const std::vector<double>& values) {
  return nlohmann::json(values).dump();
}

std::vector<double> DecodeDoubles(const std::string& json_text) {
  if (json_text.empty()) {
    return {};
  }
  return nlohmann::json::parse(json_text).get<std::vector<double>>();
}

std::string EncodeStrings(const std::vector<std::string>& values) {
  return nlohmann::json(values).dump();
}

std::vector<std::string> DecodeStrings(const std::string& json_text) {
  if (json_text.empty()) {
    return {};
  }
  return nlohmann::json::parse(json_text).get<std::vector<std::string>>();
}

DailyBar RowToDailyBar(SQLite::Statement& row, const std::string& symbol) {
  DailyBar bar;
  bar.symbol = symbol;
  bar.date = *DateFromIso(row.getColumn(0).getString());
  bar.open = row.getColumn(1).getDouble();
  bar.high = row.getColumn(2).getDouble();
  bar.low = row.getColumn(3).getDouble();
  bar.close = row.getColumn(4).getDouble();
  bar.volume = row.getColumn(5).getDouble();
  bar.vwap = row.getColumn(6).getDouble();
  return bar;
}

Signal RowToSignal(SQLite::Statement& row, int column_offset = 0) {
  Signal signal;
  signal.type = row.getColumn(column_offset).getString();
  signal.direction = *DirectionFromString(row.getColumn(column_offset + 1).getString());
  signal.strength = row.getColumn(column_offset + 2).getDouble();
  signal.timeframe = *TimeframeFromString(row.getColumn(column_offset + 3).getString());
  signal.params_json = row.getColumn(column_offset + 4).getString();
  return signal;
}

}  // namespace

Store::Store(Store&&) noexcept = default;
Store& Store::operator=(Store&&) noexcept = default;
Store::~Store() = default;

Store::Store(std::unique_ptr<SQLite::Database> db) : db_(std::move(db)) {}

std::expected<Store, std::string> Store::Open(const std::filesystem::path& db_path) {
  try {
    auto db = std::make_unique<SQLite::Database>(
        db_path, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE, 5000);
    db->exec("PRAGMA journal_mode=WAL");
    db->exec("PRAGMA foreign_keys=ON");
    ApplyMigrations(*db);
    return Store(std::move(db));
  } catch (const SQLite::Exception& e) {
    return std::unexpected(std::string("failed to open store: ") + e.what());
  }
}

void Store::UpsertDailyBars(std::span<const DailyBar> bars) {
  SQLite::Transaction txn(*db_);
  SQLite::Statement stmt(*db_,
                         "INSERT INTO bars_daily (symbol, date, open, high, low, close, volume, "
                         "vwap) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                         "ON CONFLICT(symbol, date) DO UPDATE SET open=excluded.open, "
                         "high=excluded.high, low=excluded.low, close=excluded.close, "
                         "volume=excluded.volume, vwap=excluded.vwap");
  for (const auto& bar : bars) {
    stmt.reset();
    stmt.bind(1, bar.symbol);
    stmt.bind(2, ToIso(bar.date));
    stmt.bind(3, bar.open);
    stmt.bind(4, bar.high);
    stmt.bind(5, bar.low);
    stmt.bind(6, bar.close);
    stmt.bind(7, bar.volume);
    stmt.bind(8, bar.vwap);
    stmt.exec();
  }
  txn.commit();
}

std::vector<DailyBar> Store::GetDailyBars(const std::string& symbol, Date as_of,
                                          int lookback_bars) {
  SQLite::Statement stmt(*db_,
                         "SELECT date, open, high, low, close, volume, vwap FROM bars_daily "
                         "WHERE symbol = ? AND date <= ? ORDER BY date DESC LIMIT ?");
  stmt.bind(1, symbol);
  stmt.bind(2, ToIso(as_of));
  stmt.bind(3, std::max(0, lookback_bars));

  std::vector<DailyBar> bars;
  while (stmt.executeStep()) {
    bars.push_back(RowToDailyBar(stmt, symbol));
  }
  std::ranges::reverse(bars);
  return bars;
}

std::vector<DailyBar> Store::GetForwardBars(const std::string& symbol, Date after, Date until) {
  SQLite::Statement stmt(*db_,
                         "SELECT date, open, high, low, close, volume, vwap FROM bars_daily "
                         "WHERE symbol = ? AND date > ? AND date <= ? ORDER BY date ASC");
  stmt.bind(1, symbol);
  stmt.bind(2, ToIso(after));
  stmt.bind(3, ToIso(until));

  std::vector<DailyBar> bars;
  while (stmt.executeStep()) {
    bars.push_back(RowToDailyBar(stmt, symbol));
  }
  return bars;
}

std::optional<Date> Store::LatestBarDate() {
  SQLite::Statement stmt(*db_, "SELECT MAX(date) FROM bars_daily");
  if (stmt.executeStep() and not stmt.getColumn(0).isNull()) {
    return *DateFromIso(stmt.getColumn(0).getString());
  }
  return std::nullopt;
}

std::optional<Date> Store::LatestBarDate(const std::string& symbol) {
  SQLite::Statement stmt(*db_, "SELECT MAX(date) FROM bars_daily WHERE symbol = ?");
  stmt.bind(1, symbol);
  if (stmt.executeStep() and not stmt.getColumn(0).isNull()) {
    return *DateFromIso(stmt.getColumn(0).getString());
  }
  return std::nullopt;
}

void Store::DeleteDailyBars(const std::string& symbol) {
  SQLite::Statement stmt(*db_, "DELETE FROM bars_daily WHERE symbol = ?");
  stmt.bind(1, symbol);
  stmt.exec();
}

void Store::UpsertSymbols(std::span<const SymbolMeta> symbols) {
  SQLite::Transaction txn(*db_);
  SQLite::Statement stmt(*db_,
                         "INSERT INTO symbols (symbol, name, exchange, sector, figi, active, "
                         "updated_at) VALUES (?, ?, ?, ?, ?, ?, strftime('%Y-%m-%dT%H:%M:%fZ', "
                         "'now')) "
                         "ON CONFLICT(symbol) DO UPDATE SET name=excluded.name, "
                         "exchange=excluded.exchange, sector=excluded.sector, "
                         "figi=excluded.figi, active=excluded.active, "
                         "updated_at=excluded.updated_at");
  for (const auto& symbol : symbols) {
    stmt.reset();
    stmt.bind(1, symbol.symbol);
    stmt.bind(2, symbol.name);
    stmt.bind(3, symbol.exchange);
    stmt.bind(4, symbol.sector);
    stmt.bind(5, symbol.figi);
    stmt.bind(6, symbol.active ? 1 : 0);
    stmt.exec();
  }
  txn.commit();
}

std::vector<SymbolMeta> Store::GetActiveSymbols() {
  SQLite::Statement stmt(
      *db_,
      "SELECT symbol, name, exchange, sector, figi, active FROM symbols WHERE active = 1 "
      "ORDER BY symbol");
  std::vector<SymbolMeta> result;
  while (stmt.executeStep()) {
    SymbolMeta symbol;
    symbol.symbol = stmt.getColumn(0).getString();
    symbol.name = stmt.getColumn(1).getString();
    symbol.exchange = stmt.getColumn(2).getString();
    symbol.sector = stmt.getColumn(3).getString();
    symbol.figi = stmt.getColumn(4).getString();
    symbol.active = stmt.getColumn(5).getInt() != 0;
    result.push_back(std::move(symbol));
  }
  return result;
}

void Store::UpsertSplits(std::span<const Split> splits) {
  SQLite::Transaction txn(*db_);
  SQLite::Statement stmt(*db_,
                         "INSERT INTO splits (symbol, ex_date, ratio) VALUES (?, ?, ?) "
                         "ON CONFLICT(symbol, ex_date) DO UPDATE SET ratio=excluded.ratio");
  for (const auto& split : splits) {
    stmt.reset();
    stmt.bind(1, split.symbol);
    stmt.bind(2, ToIso(split.ex_date));
    stmt.bind(3, split.ratio);
    stmt.exec();
  }
  txn.commit();
}

std::vector<Split> Store::GetSplits(const std::string& symbol) {
  SQLite::Statement stmt(*db_,
                         "SELECT ex_date, ratio FROM splits WHERE symbol = ? ORDER BY ex_date");
  stmt.bind(1, symbol);
  std::vector<Split> result;
  while (stmt.executeStep()) {
    Split split;
    split.symbol = symbol;
    split.ex_date = *DateFromIso(stmt.getColumn(0).getString());
    split.ratio = stmt.getColumn(1).getDouble();
    result.push_back(split);
  }
  return result;
}

int64_t Store::CreateRun(const std::string& kind, Date as_of, const std::string& config_hash,
                         const std::string& code_version) {
  SQLite::Statement stmt(*db_,
                         "INSERT INTO runs (kind, as_of_date, config_hash, code_version, "
                         "started_at) VALUES (?, ?, ?, ?, strftime('%Y-%m-%dT%H:%M:%fZ', 'now'))");
  stmt.bind(1, kind);
  stmt.bind(2, ToIso(as_of));
  stmt.bind(3, config_hash);
  stmt.bind(4, code_version);
  stmt.exec();
  return db_->getLastInsertRowid();
}

std::vector<Run> Store::ListRuns(int limit) {
  SQLite::Statement stmt(*db_,
                         "SELECT run_id, kind, as_of_date, config_hash, code_version, "
                         "started_at FROM runs ORDER BY run_id DESC LIMIT ?");
  stmt.bind(1, limit);
  std::vector<Run> result;
  while (stmt.executeStep()) {
    Run run;
    run.run_id = stmt.getColumn(0).getInt64();
    run.kind = stmt.getColumn(1).getString();
    run.as_of = *DateFromIso(stmt.getColumn(2).getString());
    run.config_hash = stmt.getColumn(3).getString();
    run.code_version = stmt.getColumn(4).getString();
    run.started_at = stmt.getColumn(5).getString();
    result.push_back(std::move(run));
  }
  return result;
}

void Store::InsertIndicatorSnapshot(int64_t run_id, const std::string& symbol,
                                    const IndicatorSnapshot& snapshot) {
  SQLite::Statement stmt(
      *db_,
      "INSERT INTO indicator_snapshots (run_id, symbol, close, sma20, sma50, "
      "sma200, rsi14, macd, macd_signal, macd_hist, atr14, obv, rvol, "
      "avg_dollar_volume_20d) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  stmt.bind(1, run_id);
  stmt.bind(2, symbol);
  stmt.bind(3, snapshot.close);
  stmt.bind(4, snapshot.sma20);
  stmt.bind(5, snapshot.sma50);
  stmt.bind(6, snapshot.sma200);
  stmt.bind(7, snapshot.rsi14);
  stmt.bind(8, snapshot.macd);
  stmt.bind(9, snapshot.macd_signal);
  stmt.bind(10, snapshot.macd_hist);
  stmt.bind(11, snapshot.atr14);
  stmt.bind(12, snapshot.obv);
  stmt.bind(13, snapshot.rvol);
  stmt.bind(14, snapshot.avg_dollar_volume_20d);
  stmt.exec();
}

std::optional<IndicatorSnapshot> Store::GetIndicatorSnapshot(int64_t run_id,
                                                             const std::string& symbol) {
  SQLite::Statement stmt(*db_,
                         "SELECT close, sma20, sma50, sma200, rsi14, macd, macd_signal, "
                         "macd_hist, atr14, obv, rvol, avg_dollar_volume_20d FROM "
                         "indicator_snapshots WHERE run_id = ? AND symbol = ?");
  stmt.bind(1, run_id);
  stmt.bind(2, symbol);
  if (not stmt.executeStep()) {
    return std::nullopt;
  }
  IndicatorSnapshot snapshot;
  snapshot.close = stmt.getColumn(0).getDouble();
  snapshot.sma20 = stmt.getColumn(1).getDouble();
  snapshot.sma50 = stmt.getColumn(2).getDouble();
  snapshot.sma200 = stmt.getColumn(3).getDouble();
  snapshot.rsi14 = stmt.getColumn(4).getDouble();
  snapshot.macd = stmt.getColumn(5).getDouble();
  snapshot.macd_signal = stmt.getColumn(6).getDouble();
  snapshot.macd_hist = stmt.getColumn(7).getDouble();
  snapshot.atr14 = stmt.getColumn(8).getDouble();
  snapshot.obv = stmt.getColumn(9).getDouble();
  snapshot.rvol = stmt.getColumn(10).getDouble();
  snapshot.avg_dollar_volume_20d = stmt.getColumn(11).getDouble();
  return snapshot;
}

void Store::InsertSignals(int64_t run_id, const std::string& symbol,
                          std::span<const Signal> signals) {
  SQLite::Transaction txn(*db_);
  SQLite::Statement stmt(*db_,
                         "INSERT INTO signals (run_id, symbol, type, direction, strength, "
                         "timeframe, params_json) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (const auto& signal : signals) {
    stmt.reset();
    stmt.bind(1, run_id);
    stmt.bind(2, symbol);
    stmt.bind(3, signal.type);
    stmt.bind(4, ToString(signal.direction));
    stmt.bind(5, signal.strength);
    stmt.bind(6, ToString(signal.timeframe));
    stmt.bind(7, signal.params_json);
    stmt.exec();
  }
  txn.commit();
}

std::vector<Signal> Store::GetSignals(int64_t run_id, const std::string& symbol) {
  SQLite::Statement stmt(*db_,
                         "SELECT type, direction, strength, timeframe, params_json FROM signals "
                         "WHERE run_id = ? AND symbol = ? ORDER BY id");
  stmt.bind(1, run_id);
  stmt.bind(2, symbol);
  std::vector<Signal> result;
  while (stmt.executeStep()) {
    result.push_back(RowToSignal(stmt));
  }
  return result;
}

int64_t Store::InsertCandidate(const Candidate& candidate) {
  SQLite::Statement stmt(*db_,
                         "INSERT INTO candidates (run_id, symbol, rank, score, direction, "
                         "entry_low, entry_high, stop, targets_json, risk_reward, "
                         "hold_days_min, hold_days_max, promoting_signal, status) "
                         "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  stmt.bind(1, candidate.run_id);
  stmt.bind(2, candidate.symbol);
  stmt.bind(3, candidate.rank);
  stmt.bind(4, candidate.score);
  stmt.bind(5, ToString(candidate.direction));
  stmt.bind(6, candidate.levels.entry_low);
  stmt.bind(7, candidate.levels.entry_high);
  stmt.bind(8, candidate.levels.stop);
  stmt.bind(9, EncodeDoubles(candidate.levels.targets));
  stmt.bind(10, candidate.levels.risk_reward);
  stmt.bind(11, candidate.levels.hold_days_min);
  stmt.bind(12, candidate.levels.hold_days_max);
  stmt.bind(13, candidate.promoting_signal);
  stmt.bind(14, candidate.status);
  stmt.exec();

  const int64_t candidate_id = db_->getLastInsertRowid();
  if (not candidate.signals.empty()) {
    InsertSignals(candidate.run_id, candidate.symbol, candidate.signals);
  }
  return candidate_id;
}

std::vector<Candidate> Store::GetCandidates(int64_t run_id) {
  std::unordered_map<std::string, std::vector<Signal>> signals_by_symbol;
  SQLite::Statement signals_stmt(
      *db_,
      "SELECT symbol, type, direction, strength, timeframe, params_json FROM signals "
      "WHERE run_id = ? ORDER BY symbol, id");
  signals_stmt.bind(1, run_id);
  while (signals_stmt.executeStep()) {
    const std::string symbol = signals_stmt.getColumn(0).getString();
    signals_by_symbol[symbol].push_back(RowToSignal(signals_stmt, /*column_offset=*/1));
  }

  SQLite::Statement stmt(*db_,
                         "SELECT id, symbol, rank, score, direction, entry_low, entry_high, "
                         "stop, targets_json, risk_reward, hold_days_min, hold_days_max, "
                         "promoting_signal, status FROM candidates WHERE run_id = ? "
                         "ORDER BY rank ASC");
  stmt.bind(1, run_id);

  std::vector<Candidate> result;
  while (stmt.executeStep()) {
    Candidate candidate;
    candidate.id = stmt.getColumn(0).getInt64();
    candidate.run_id = run_id;
    candidate.symbol = stmt.getColumn(1).getString();
    candidate.rank = stmt.getColumn(2).getInt();
    candidate.score = stmt.getColumn(3).getDouble();
    candidate.direction = *DirectionFromString(stmt.getColumn(4).getString());
    candidate.levels.entry_low = stmt.getColumn(5).getDouble();
    candidate.levels.entry_high = stmt.getColumn(6).getDouble();
    candidate.levels.stop = stmt.getColumn(7).getDouble();
    candidate.levels.targets = DecodeDoubles(stmt.getColumn(8).getString());
    candidate.levels.risk_reward = stmt.getColumn(9).getDouble();
    candidate.levels.hold_days_min = stmt.getColumn(10).getInt();
    candidate.levels.hold_days_max = stmt.getColumn(11).getInt();
    candidate.promoting_signal = stmt.getColumn(12).getString();
    candidate.status = stmt.getColumn(13).getString();
    if (const auto it = signals_by_symbol.find(candidate.symbol); it != signals_by_symbol.end()) {
      candidate.signals = it->second;
    }
    result.push_back(std::move(candidate));
  }
  return result;
}

void Store::UpdateCandidateStatus(int64_t candidate_id, const std::string& status) {
  SQLite::Statement stmt(*db_, "UPDATE candidates SET status = ? WHERE id = ?");
  stmt.bind(1, status);
  stmt.bind(2, candidate_id);
  stmt.exec();
}

void Store::InsertSentiment(const SentimentRecord& record) {
  SQLite::Statement stmt(*db_,
                         "INSERT INTO sentiment (run_id, symbol, polarity, confidence, "
                         "catalysts_json, alignment, raw_response) VALUES (?, ?, ?, ?, ?, ?, ?) "
                         "ON CONFLICT(run_id, symbol) DO UPDATE SET polarity=excluded.polarity, "
                         "confidence=excluded.confidence, catalysts_json=excluded.catalysts_json, "
                         "alignment=excluded.alignment, raw_response=excluded.raw_response");
  stmt.bind(1, record.run_id);
  stmt.bind(2, record.symbol);
  stmt.bind(3, record.polarity);
  stmt.bind(4, record.confidence);
  stmt.bind(5, EncodeStrings(record.catalysts));
  stmt.bind(6, ToString(record.alignment));
  stmt.bind(7, record.raw_response);
  stmt.exec();
}

std::vector<SentimentRecord> Store::GetSentiment(int64_t run_id) {
  SQLite::Statement stmt(*db_,
                         "SELECT symbol, polarity, confidence, catalysts_json, alignment, "
                         "raw_response FROM sentiment WHERE run_id = ? ORDER BY symbol");
  stmt.bind(1, run_id);
  std::vector<SentimentRecord> result;
  while (stmt.executeStep()) {
    SentimentRecord record;
    record.run_id = run_id;
    record.symbol = stmt.getColumn(0).getString();
    record.polarity = stmt.getColumn(1).getDouble();
    record.confidence = stmt.getColumn(2).getDouble();
    record.catalysts = DecodeStrings(stmt.getColumn(3).getString());
    record.alignment = *AlignmentFromString(stmt.getColumn(4).getString());
    record.raw_response = stmt.getColumn(5).getString();
    result.push_back(std::move(record));
  }
  return result;
}

std::vector<std::string> Store::CandidateSymbolsWithoutSentiment(int64_t run_id) {
  SQLite::Statement stmt(*db_,
                         "SELECT c.symbol FROM candidates c WHERE c.run_id = ? AND NOT EXISTS "
                         "(SELECT 1 FROM sentiment s WHERE s.run_id = c.run_id AND s.symbol = "
                         "c.symbol) ORDER BY c.rank");
  stmt.bind(1, run_id);
  std::vector<std::string> result;
  while (stmt.executeStep()) {
    result.push_back(stmt.getColumn(0).getString());
  }
  return result;
}

void Store::InsertAdvisory(const Advisory& advisory) {
  SQLite::Statement stmt(*db_,
                         "INSERT INTO advisories (run_id, symbol, final_rank, narrative_md, "
                         "flags_json) VALUES (?, ?, ?, ?, ?) "
                         "ON CONFLICT(run_id, symbol) DO UPDATE SET "
                         "final_rank=excluded.final_rank, narrative_md=excluded.narrative_md, "
                         "flags_json=excluded.flags_json");
  stmt.bind(1, advisory.run_id);
  stmt.bind(2, advisory.symbol);
  stmt.bind(3, advisory.final_rank);
  stmt.bind(4, advisory.narrative_md);
  stmt.bind(5, advisory.flags_json);
  stmt.exec();
}

std::vector<Advisory> Store::GetAdvisories(int64_t run_id) {
  SQLite::Statement stmt(*db_,
                         "SELECT symbol, final_rank, narrative_md, flags_json FROM advisories "
                         "WHERE run_id = ? ORDER BY final_rank");
  stmt.bind(1, run_id);
  std::vector<Advisory> result;
  while (stmt.executeStep()) {
    Advisory advisory;
    advisory.run_id = run_id;
    advisory.symbol = stmt.getColumn(0).getString();
    advisory.final_rank = stmt.getColumn(1).getInt();
    advisory.narrative_md = stmt.getColumn(2).getString();
    advisory.flags_json = stmt.getColumn(3).getString();
    result.push_back(std::move(advisory));
  }
  return result;
}

std::vector<OpenCandidate> Store::ListOpenCandidates() {
  SQLite::Statement stmt(
      *db_,
      "SELECT c.id, c.run_id, c.symbol, c.rank, c.score, c.direction, c.entry_low, c.entry_high, "
      "c.stop, c.targets_json, c.risk_reward, c.hold_days_min, c.hold_days_max, "
      "c.promoting_signal, c.status, r.as_of_date "
      "FROM candidates c JOIN runs r ON r.run_id = c.run_id "
      "WHERE r.kind = 'scan' "
      "AND c.status NOT IN ('target_hit', 'stopped', 'expired', 'invalidated') "
      "AND NOT EXISTS (SELECT 1 FROM outcomes o WHERE o.candidate_id = c.id) "
      "ORDER BY c.run_id, c.rank");

  std::vector<OpenCandidate> result;
  while (stmt.executeStep()) {
    OpenCandidate open;
    Candidate& candidate = open.candidate;
    candidate.id = stmt.getColumn(0).getInt64();
    candidate.run_id = stmt.getColumn(1).getInt64();
    candidate.symbol = stmt.getColumn(2).getString();
    candidate.rank = stmt.getColumn(3).getInt();
    candidate.score = stmt.getColumn(4).getDouble();
    candidate.direction = *DirectionFromString(stmt.getColumn(5).getString());
    candidate.levels.entry_low = stmt.getColumn(6).getDouble();
    candidate.levels.entry_high = stmt.getColumn(7).getDouble();
    candidate.levels.stop = stmt.getColumn(8).getDouble();
    candidate.levels.targets = DecodeDoubles(stmt.getColumn(9).getString());
    candidate.levels.risk_reward = stmt.getColumn(10).getDouble();
    candidate.levels.hold_days_min = stmt.getColumn(11).getInt();
    candidate.levels.hold_days_max = stmt.getColumn(12).getInt();
    candidate.promoting_signal = stmt.getColumn(13).getString();
    candidate.status = stmt.getColumn(14).getString();
    open.run_as_of = *DateFromIso(stmt.getColumn(15).getString());
    result.push_back(std::move(open));
  }
  return result;
}

void Store::InsertOutcome(int64_t candidate_id, const std::string& result, double max_favorable,
                          double max_adverse, int days_held) {
  SQLite::Statement stmt(*db_,
                         "INSERT INTO outcomes (candidate_id, result, max_favorable, max_adverse, "
                         "days_held) VALUES (?, ?, ?, ?, ?)");
  stmt.bind(1, candidate_id);
  stmt.bind(2, result);
  stmt.bind(3, max_favorable);
  stmt.bind(4, max_adverse);
  stmt.bind(5, days_held);
  stmt.exec();
}

std::vector<Outcome> Store::ListOutcomes(std::optional<int64_t> run_id) {
  const std::string sql =
      "SELECT o.candidate_id, o.result, o.max_favorable, o.max_adverse, o.days_held, "
      "c.promoting_signal, c.symbol, c.run_id, r.as_of_date FROM outcomes o "
      "JOIN candidates c ON c.id = o.candidate_id "
      "JOIN runs r ON r.run_id = c.run_id" +
      std::string(run_id.has_value() ? " WHERE c.run_id = ?" : "") + " ORDER BY o.candidate_id";
  SQLite::Statement stmt(*db_, sql);
  if (run_id.has_value()) {
    stmt.bind(1, *run_id);
  }

  std::vector<Outcome> result;
  while (stmt.executeStep()) {
    Outcome outcome;
    outcome.candidate_id = stmt.getColumn(0).getInt64();
    outcome.result = stmt.getColumn(1).getString();
    outcome.max_favorable = stmt.getColumn(2).getDouble();
    outcome.max_adverse = stmt.getColumn(3).getDouble();
    outcome.days_held = stmt.getColumn(4).getInt();
    outcome.promoting_signal = stmt.getColumn(5).getString();
    outcome.symbol = stmt.getColumn(6).getString();
    outcome.run_id = stmt.getColumn(7).getInt64();
    outcome.run_as_of = *DateFromIso(stmt.getColumn(8).getString());
    result.push_back(std::move(outcome));
  }
  return result;
}

void Store::AppendProvenance(const std::vector<ProvenanceRow>& records) {
  SQLite::Transaction txn(*db_);
  SQLite::Statement stmt(*db_,
                         "INSERT INTO agent_provenance (run_id, stage, tool_name, args_json, "
                         "result_digest, result_json, created_at) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (const auto& record : records) {
    stmt.reset();
    // run_id 0 marks run-less provenance (e.g. research sessions); stored as
    // NULL so the runs foreign key stays enforceable for real runs.
    if (record.run_id == 0) {
      stmt.bind(1);
    } else {
      stmt.bind(1, record.run_id);
    }
    stmt.bind(2, record.stage);
    stmt.bind(3, record.tool_name);
    stmt.bind(4, record.args_json);
    stmt.bind(5, record.result_digest);
    stmt.bind(6, record.result_json);
    stmt.bind(7, record.created_at);
    stmt.exec();
  }
  txn.commit();
}

std::vector<ProvenanceRow> Store::ListProvenance(int64_t run_id) {
  SQLite::Statement stmt(*db_,
                         "SELECT run_id, stage, tool_name, args_json, result_digest, "
                         "result_json, created_at FROM agent_provenance WHERE run_id = ? "
                         "ORDER BY id");
  stmt.bind(1, run_id);
  std::vector<ProvenanceRow> result;
  while (stmt.executeStep()) {
    ProvenanceRow row;
    row.run_id = stmt.getColumn(0).getInt64();
    row.stage = stmt.getColumn(1).getString();
    row.tool_name = stmt.getColumn(2).getString();
    row.args_json = stmt.getColumn(3).getString();
    row.result_digest = stmt.getColumn(4).getString();
    row.result_json = stmt.getColumn(5).getString();
    row.created_at = stmt.getColumn(6).getString();
    result.push_back(std::move(row));
  }
  return result;
}

}  // namespace onyx
