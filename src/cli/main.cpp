#include <algorithm>
#include <cstdio>
#include <exception>
#include <print>
#include <string>

#include "ipc/onyx_service.h"
#include <CLI/CLI.hpp>

#include "onyx/core/config.h"
#include "onyx/data/polygon_provider.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/pipeline/analyze_symbol.h"
#include "onyx/pipeline/fetch.h"
#include "onyx/pipeline/stage1_screen.h"

namespace {

std::expected<onyx::Date, std::string> ResolveAsOf(onyx::Store& store,
                                                   const std::string& as_of_str) {
  if (not as_of_str.empty()) {
    return onyx::DateFromIso(as_of_str);
  }
  auto latest = store.LatestBarDate();
  if (not latest.has_value()) {
    return std::unexpected("no bars in store — run onyx fetch");
  }
  return *latest;
}

int RunFetchCommand(const std::string& db_path, const std::string& config_path, int backfill_days) {
  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx fetch: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx fetch: {}", store.error());
    return 1;
  }
  auto provider = onyx::data::PolygonProvider::FromEnv();
  if (not provider.has_value()) {
    std::println(stderr, "onyx fetch: {} (set the POLYGON_API_KEY environment variable)",
                 provider.error());
    return 1;
  }

  const onyx::pipeline::FetchConfig fetch_config{.backfill_calendar_days = backfill_days};
  auto result = onyx::pipeline::RunFetch(*store, *provider, *config, fetch_config);
  if (not result.has_value()) {
    std::println(stderr, "onyx fetch: {}", result.error());
    return 1;
  }
  std::println(
      "fetched {} day(s), upserted {} bar(s), refreshed {} symbol(s), invalidated {} split(s)",
      result->days_fetched, result->bars_upserted, result->symbols_refreshed,
      result->splits_invalidated);
  return 0;
}

int RunScanCommand(const std::string& db_path, const std::string& config_path,
                   const std::string& as_of_str) {
  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx scan: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx scan: {}", store.error());
    return 1;
  }
  auto as_of = ResolveAsOf(*store, as_of_str);
  if (not as_of.has_value()) {
    std::println(stderr, "onyx scan: {}", as_of.error());
    return 1;
  }

  auto result = onyx::pipeline::RunStage1(*store, *config, *as_of);
  if (not result.has_value()) {
    std::println(stderr, "onyx scan: {}", result.error());
    return 1;
  }
  std::println("run {}: universe {}, screened {}, candidates {}", result->run_id,
               result->universe_size, result->screened, result->candidates);

  const auto candidates = store->GetCandidates(result->run_id);
  const std::size_t top_n = std::min<std::size_t>(10, candidates.size());
  std::println("{:<8} {:<6} {:>8} {:>10} {:>10} {:>10}", "SYMBOL", "DIR", "SCORE", "ENTRY", "STOP",
               "T1");
  for (std::size_t i = 0; i < top_n; ++i) {
    const onyx::Candidate& candidate = candidates[i];
    const double target1 =
        candidate.levels.targets.empty() ? 0.0 : candidate.levels.targets.front();
    std::println("{:<8} {:<6} {:>8.3f} {:>10.2f} {:>10.2f} {:>10.2f}", candidate.symbol,
                 onyx::ToString(candidate.direction), candidate.score, candidate.levels.entry_low,
                 candidate.levels.stop, target1);
  }
  return 0;
}

int RunAnalyzeCommand(const std::string& db_path, const std::string& config_path,
                      const std::string& symbol, const std::string& as_of_str) {
  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx analyze: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx analyze: {}", store.error());
    return 1;
  }
  auto as_of = ResolveAsOf(*store, as_of_str);
  if (not as_of.has_value()) {
    std::println(stderr, "onyx analyze: {}", as_of.error());
    return 1;
  }

  auto result = onyx::pipeline::AnalyzeSymbol(*store, *config, symbol, *as_of);
  if (not result.has_value()) {
    std::println(stderr, "onyx analyze: {}", result.error());
    return 1;
  }
  std::println("{}", result->dump(2));
  return 0;
}

int RunServeCommand(const std::string& db_path, const std::string& config_path,
                    const std::string& socket_path) {
  auto result = onyx::ipc::RunServer(socket_path, db_path, config_path);
  if (not result.has_value()) {
    std::println(stderr, "onyx serve: {}", result.error());
    return 1;
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    CLI::App app{"Onyx trading analysis platform"};

    std::string db_path = "onyx.sqlite";
    std::string config_path = "config/onyx.toml";
    app.add_option("--db", db_path, "Path to the SQLite store")->capture_default_str();
    app.add_option("--config", config_path, "Path to the TOML config")->capture_default_str();
    app.require_subcommand(1);

    int exit_code = 0;

    auto* fetch_cmd = app.add_subcommand("fetch", "Fetch market data into the local store");
    int backfill_days = 450;
    fetch_cmd->add_option("--backfill", backfill_days, "Calendar days to backfill on first run")
        ->capture_default_str();
    fetch_cmd->callback([&] { exit_code = RunFetchCommand(db_path, config_path, backfill_days); });

    auto* scan_cmd = app.add_subcommand("scan", "Run the Stage 1 screening pipeline");
    std::string scan_as_of;
    scan_cmd->add_option("--as-of", scan_as_of,
                         "As-of date (YYYY-MM-DD); default: latest bar date in the store");
    scan_cmd->callback([&] { exit_code = RunScanCommand(db_path, config_path, scan_as_of); });

    auto* analyze_cmd = app.add_subcommand("analyze", "On-demand analysis for a single symbol");
    std::string analyze_symbol;
    analyze_cmd->add_option("symbol", analyze_symbol, "Ticker symbol")->required();
    std::string analyze_as_of;
    analyze_cmd->add_option("--as-of", analyze_as_of,
                            "As-of date (YYYY-MM-DD); default: latest bar date in the store");
    analyze_cmd->callback([&] {
      exit_code = RunAnalyzeCommand(db_path, config_path, analyze_symbol, analyze_as_of);
    });

    auto* report_cmd = app.add_subcommand("report", "Emit the markdown shortlist report");
    report_cmd->callback([&] {
      std::println(stderr, "onyx report: not implemented");
      exit_code = 1;
    });

    auto* serve_cmd = app.add_subcommand("serve", "Run the gRPC server over a Unix domain socket");
    std::string socket_path = "/tmp/onyx.sock";
    serve_cmd->add_option("--socket", socket_path, "Unix domain socket path")
        ->capture_default_str();
    serve_cmd->callback([&] { exit_code = RunServeCommand(db_path, config_path, socket_path); });

    CLI11_PARSE(app, argc, argv);
    return exit_code;
  } catch (const std::exception& e) {
    std::fputs("onyx: ", stderr);
    std::fputs(e.what(), stderr);
    std::fputs("\n", stderr);
    return 1;
  }
}
