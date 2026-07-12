#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <vector>

#include "ipc/onyx_service.h"
#include <CLI/CLI.hpp>

#include "onyx/agent/grpc_agent_gateway.h"
#include "onyx/agent/sidecar_process.h"
#include "onyx/cli/audit_command.h"
#include "onyx/cli/postmortem_command.h"
#include "onyx/cli/research_repl.h"
#include "onyx/core/config.h"
#include "onyx/data/polygon_provider.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/pipeline/analyze_symbol.h"
#include "onyx/pipeline/fetch.h"
#include "onyx/pipeline/outcome_eval.h"
#include "onyx/pipeline/stage1_screen.h"
#include "onyx/pipeline/stage2_sentiment.h"
#include "onyx/pipeline/stage3_advisory.h"
#include "onyx/quant/macro.h"
#include "onyx/report/report.h"

namespace {

onyx::Date Today() {
  const auto today_days = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
  return std::chrono::year_month_day{today_days};
}

std::vector<std::string> SplitSymbols(const std::string& symbols_str) {
  std::vector<std::string> symbols;
  std::size_t start = 0;
  while (start <= symbols_str.size()) {
    const std::size_t comma = symbols_str.find(',', start);
    const std::string symbol = symbols_str.substr(start, comma - start);
    if (not symbol.empty()) {
      symbols.push_back(symbol);
    }
    if (comma == std::string::npos) {
      break;
    }
    start = comma + 1;
  }
  return symbols;
}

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
                   const std::string& as_of_str, bool stage1_only, const std::string& reports_dir) {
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

  if (stage1_only) {
    return 0;
  }

  // Host OnyxService in-process on our own store so the sidecar's callbacks
  // (provenance writes, store-read MCP tools) work without `onyx serve`
  // running; the service's store mutex preserves single-writer discipline.
  auto core_server = onyx::ipc::StartServer(*store, *config, config->agent.core_uds_path);
  if (not core_server.has_value()) {
    std::println(stderr, "onyx scan: {}", core_server.error());
    return 1;
  }

  onyx::agent::SidecarProcess sidecar;
  auto sidecar_ready = sidecar.EnsureStarted(config->agent.sidecar_command, config->agent.uds_path,
                                             config->agent.core_uds_path, config->agent.model);
  if (not sidecar_ready.has_value()) {
    std::println(stderr, "onyx scan: {}", sidecar_ready.error());
    return 1;
  }
  onyx::agent::GrpcAgentGateway agent(config->agent.uds_path);

  auto provider = onyx::data::PolygonProvider::FromEnv();
  const bool have_provider = provider.has_value();
  if (not have_provider) {
    std::println(stderr,
                 "onyx scan: warning: {} (set POLYGON_API_KEY) — skipping stage 2 sentiment",
                 provider.error());
  }

  const auto macro = onyx::quant::ComputeMacroContext(*store, *as_of, config->macro);

  if (have_provider) {
    const onyx::pipeline::Stage2Result stage2_result =
        onyx::pipeline::RunStage2(*store, *provider, agent, result->run_id, *as_of, {});
    std::println("stage 2: processed {}, succeeded {}, unavailable {}", stage2_result.processed,
                 stage2_result.succeeded, stage2_result.unavailable);
  }

  const onyx::pipeline::Stage3Config stage3_config{.allow_tools = config->agent.allow_tools};
  const onyx::pipeline::Stage3Result stage3_result =
      onyx::pipeline::RunStage3(*store, agent, result->run_id, *as_of, macro, stage3_config);
  std::println("stage 3: candidates {}, picks {}, llm_used {}", stage3_result.candidates_in,
               stage3_result.picks_out, stage3_result.llm_used);

  auto report_path = onyx::report::WriteMarkdownReport(*store, result->run_id, macro, reports_dir);
  if (not report_path.has_value()) {
    std::println(stderr, "onyx scan: {}", report_path.error());
    return 1;
  }
  std::println("report: {}", report_path->string());
  return 0;
}

int RunReportCommand(const std::string& db_path, const std::string& config_path, int64_t run_id,
                     const std::string& reports_dir) {
  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx report: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx report: {}", store.error());
    return 1;
  }

  std::optional<onyx::Run> run;
  if (run_id > 0) {
    for (const onyx::Run& candidate_run : store->ListRuns(std::numeric_limits<int>::max())) {
      if (candidate_run.run_id == run_id) {
        run = candidate_run;
        break;
      }
    }
    if (not run.has_value()) {
      std::println(stderr, "onyx report: no run with id {} found", run_id);
      return 1;
    }
  } else {
    auto runs = store->ListRuns(1);
    if (runs.empty()) {
      std::println(stderr, "onyx report: no runs found — run onyx scan first");
      return 1;
    }
    run = runs.front();
  }

  const auto macro = onyx::quant::ComputeMacroContext(*store, run->as_of, config->macro);

  auto report_path = onyx::report::WriteMarkdownReport(*store, run->run_id, macro, reports_dir);
  if (not report_path.has_value()) {
    std::println(stderr, "onyx report: {}", report_path.error());
    return 1;
  }
  std::println("report: {}", report_path->string());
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

std::atomic<onyx::cli::ResearchRepl*> g_active_repl{nullptr};

void HandleResearchSigint(int /*signum*/) {
  if (onyx::cli::ResearchRepl* repl = g_active_repl.load()) {
    repl->RequestInterrupt();
  }
}

int RunResearchCommand(const std::string& db_path, const std::string& config_path,
                       const std::string& resume_session_id) {
  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx research: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx research: {}", store.error());
    return 1;
  }

  auto core_server = onyx::ipc::StartServer(*store, *config, config->agent.core_uds_path);
  if (not core_server.has_value()) {
    std::println(stderr, "onyx research: {}", core_server.error());
    return 1;
  }

  onyx::agent::SidecarProcess sidecar;
  auto sidecar_ready = sidecar.EnsureStarted(config->agent.sidecar_command, config->agent.uds_path,
                                             config->agent.core_uds_path, config->agent.model);
  if (not sidecar_ready.has_value()) {
    std::println(stderr, "onyx research: {}", sidecar_ready.error());
    return 1;
  }

  const onyx::cli::ResearchReplOptions options{.resume_session_id = resume_session_id,
                                               .color = true};
  onyx::cli::ResearchRepl repl(config->agent.uds_path, std::cin, std::cout, options);

  g_active_repl.store(&repl);
  struct sigaction action{};
  action.sa_handler = HandleResearchSigint;
  action.sa_flags = SA_RESTART;
  sigemptyset(&action.sa_mask);
  struct sigaction previous{};
  sigaction(SIGINT, &action, &previous);

  const int exit_code = repl.Run();

  sigaction(SIGINT, &previous, nullptr);
  g_active_repl.store(nullptr);
  return exit_code;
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

double Percent(double numerator, int denominator) {
  return denominator == 0 ? 0.0 : 100.0 * numerator / denominator;
}

int RunTrackCommand(const std::string& db_path, const std::string& as_of_str) {
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx track: {}", store.error());
    return 1;
  }
  auto as_of = ResolveAsOf(*store, as_of_str);
  if (not as_of.has_value()) {
    std::println(stderr, "onyx track: {}", as_of.error());
    return 1;
  }

  const onyx::pipeline::SweepResult sweep = onyx::pipeline::RunOutcomeSweep(*store, *as_of);
  std::println("evaluated through {}: {} terminal transition(s), {} still open",
               onyx::ToIso(*as_of), sweep.transitions.size(), sweep.watchlist.size());

  const std::vector<onyx::Outcome> rows = store->ListOutcomes();
  const onyx::pipeline::OutcomeStats stats = onyx::pipeline::ComputeOutcomeStats(rows);
  if (stats.total == 0) {
    std::println("no outcomes recorded yet");
    return 0;
  }

  std::println("\noutcomes: {} total", stats.total);
  std::println("  {:<12} {:>4}  ({:>5.1f}%)", "target_hit", stats.target_hit,
               Percent(stats.target_hit, stats.total));
  std::println("  {:<12} {:>4}  ({:>5.1f}%)", "stopped", stats.stopped,
               Percent(stats.stopped, stats.total));
  std::println("  {:<12} {:>4}  ({:>5.1f}%)", "expired", stats.expired,
               Percent(stats.expired, stats.total));
  std::println("  {:<12} {:>4}  ({:>5.1f}%)", "invalidated", stats.invalidated,
               Percent(stats.invalidated, stats.total));
  std::println("fill rate: {:.1f}% ({}/{} filled)", Percent(stats.filled, stats.total),
               stats.filled, stats.total);
  std::println("averages over filled: max_favorable {:.2f}%  max_adverse {:.2f}%  days_held {:.1f}",
               100.0 * stats.avg_max_favorable, 100.0 * stats.avg_max_adverse, stats.avg_days_held);

  std::println("\nby promoting signal:");
  std::println("  {:<22} {:>5} {:>5} {:>5} {:>5} {:>6}", "SIGNAL", "TOTAL", "TGT", "STOP", "EXP",
               "INVAL");
  for (const auto& [signal, breakdown] : stats.by_signal) {
    std::println("  {:<22} {:>5} {:>5} {:>5} {:>5} {:>6}", signal, breakdown.total,
                 breakdown.target_hit, breakdown.stopped, breakdown.expired, breakdown.invalidated);
  }
  return 0;
}

int RunMonitorCommand(const std::string& db_path, const std::string& as_of_str) {
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx monitor: {}", store.error());
    return 1;
  }
  auto as_of = ResolveAsOf(*store, as_of_str);
  if (not as_of.has_value()) {
    std::println(stderr, "onyx monitor: {}", as_of.error());
    return 1;
  }

  const onyx::pipeline::SweepResult sweep = onyx::pipeline::RunOutcomeSweep(*store, *as_of);

  if (sweep.watchlist.empty() and sweep.transitions.empty()) {
    std::println("onyx monitor: no open candidates as of {}", onyx::ToIso(*as_of));
    return 0;
  }

  std::println("watchlist ({} open) as of {}", sweep.watchlist.size(), onyx::ToIso(*as_of));
  std::println("{:<8} {:<6} {:<22} {:<26} {:>10} {:>8} {:>8}", "SYMBOL", "DIR", "SIGNAL", "STATE",
               "LAST", "%STOP", "%TGT1");
  for (const onyx::pipeline::WatchlistEntry& entry : sweep.watchlist) {
    const onyx::Candidate& candidate = entry.candidate;
    std::string state;
    if (entry.eval.status == onyx::pipeline::OutcomeStatus::kAwaitingFill) {
      state = std::format("awaiting_fill ({} left)", entry.eval.sessions_remaining);
    } else {
      state = std::format("in_trade ({} held)", entry.eval.days_held);
    }
    const double target1 =
        candidate.levels.targets.empty() ? 0.0 : candidate.levels.targets.front();
    if (entry.has_last_close and entry.last_close != 0.0) {
      const double dist_stop =
          100.0 * (candidate.levels.stop - entry.last_close) / entry.last_close;
      const double dist_tgt = 100.0 * (target1 - entry.last_close) / entry.last_close;
      std::println("{:<8} {:<6} {:<22} {:<26} {:>10.2f} {:>+8.1f} {:>+8.1f}", candidate.symbol,
                   onyx::ToString(candidate.direction), candidate.promoting_signal, state,
                   entry.last_close, dist_stop, dist_tgt);
    } else {
      std::println("{:<8} {:<6} {:<22} {:<26} {:>10} {:>8} {:>8}", candidate.symbol,
                   onyx::ToString(candidate.direction), candidate.promoting_signal, state, "-", "-",
                   "-");
    }
  }

  if (not sweep.transitions.empty()) {
    std::println("\ntransitions this sweep: {}", sweep.transitions.size());
    std::println("{:<8} {:<6} {:<22} {:<12} {:>5} {:>8} {:>8}", "SYMBOL", "DIR", "SIGNAL", "RESULT",
                 "DAYS", "MFE%", "MAE%");
    for (const onyx::pipeline::TransitionEntry& entry : sweep.transitions) {
      const onyx::Candidate& candidate = entry.candidate;
      std::println("{:<8} {:<6} {:<22} {:<12} {:>5} {:>8.2f} {:>8.2f}", candidate.symbol,
                   onyx::ToString(candidate.direction), candidate.promoting_signal,
                   onyx::pipeline::OutcomeResultString(entry.eval.status), entry.eval.days_held,
                   100.0 * entry.eval.max_favorable, 100.0 * entry.eval.max_adverse);
    }
  }
  return 0;
}

int RunPostMortemCommand(const std::string& db_path, const std::string& config_path,
                         std::optional<int64_t> run_id, const std::string& reports_dir) {
  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx postmortem: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx postmortem: {}", store.error());
    return 1;
  }

  auto core_server = onyx::ipc::StartServer(*store, *config, config->agent.core_uds_path);
  if (not core_server.has_value()) {
    std::println(stderr, "onyx postmortem: {}", core_server.error());
    return 1;
  }

  onyx::agent::SidecarProcess sidecar;
  auto sidecar_ready = sidecar.EnsureStarted(config->agent.sidecar_command, config->agent.uds_path,
                                             config->agent.core_uds_path, config->agent.model);
  if (not sidecar_ready.has_value()) {
    std::println(stderr, "onyx postmortem: {}", sidecar_ready.error());
    return 1;
  }
  onyx::agent::GrpcAgentGateway agent(config->agent.uds_path);

  auto result = onyx::cli::ExecutePostMortem(agent, Today(), run_id, reports_dir);
  if (not result.has_value()) {
    std::println(stderr, "onyx postmortem: {}", result.error());
    return 1;
  }

  std::print("{}", onyx::cli::FormatLessons(result->result.lessons));
  std::println("report: {}", result->report_path.string());
  return 0;
}

int RunAuditDataCommand(const std::string& db_path, const std::string& config_path,
                        const std::vector<std::string>& symbols, const std::string& from_str,
                        const std::string& to_str) {
  auto from = onyx::DateFromIso(from_str);
  if (not from.has_value()) {
    std::println(stderr, "onyx audit-data: {}", from.error());
    return 1;
  }
  auto to = onyx::DateFromIso(to_str);
  if (not to.has_value()) {
    std::println(stderr, "onyx audit-data: {}", to.error());
    return 1;
  }

  auto config = onyx::LoadConfig(config_path);
  if (not config.has_value()) {
    std::println(stderr, "onyx audit-data: {}", config.error());
    return 1;
  }
  auto store = onyx::Store::Open(db_path);
  if (not store.has_value()) {
    std::println(stderr, "onyx audit-data: {}", store.error());
    return 1;
  }

  auto core_server = onyx::ipc::StartServer(*store, *config, config->agent.core_uds_path);
  if (not core_server.has_value()) {
    std::println(stderr, "onyx audit-data: {}", core_server.error());
    return 1;
  }

  onyx::agent::SidecarProcess sidecar;
  auto sidecar_ready = sidecar.EnsureStarted(config->agent.sidecar_command, config->agent.uds_path,
                                             config->agent.core_uds_path, config->agent.model);
  if (not sidecar_ready.has_value()) {
    std::println(stderr, "onyx audit-data: {}", sidecar_ready.error());
    return 1;
  }
  onyx::agent::GrpcAgentGateway agent(config->agent.uds_path);

  auto result = onyx::cli::ExecuteAuditData(agent, symbols, *from, *to);
  if (not result.has_value()) {
    std::println(stderr, "onyx audit-data: {}", result.error());
    return 1;
  }

  std::print("{}", onyx::cli::FormatAuditReport(*result));
  return onyx::cli::AuditExitCode(result->findings);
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

    auto* scan_cmd = app.add_subcommand(
        "scan", "Run the full weekly funnel: screen, sentiment, advisory, and report");
    std::string scan_as_of;
    scan_cmd->add_option("--as-of", scan_as_of,
                         "As-of date (YYYY-MM-DD); default: latest bar date in the store");
    bool scan_stage1_only = false;
    scan_cmd->add_flag("--stage1-only", scan_stage1_only,
                       "Stop after Stage 1 screening; skip sentiment, advisory, and report");
    std::string scan_reports_dir = "reports";
    scan_cmd
        ->add_option("--reports-dir", scan_reports_dir,
                     "Directory to write the markdown report into (created if missing)")
        ->capture_default_str();
    scan_cmd->callback([&] {
      exit_code =
          RunScanCommand(db_path, config_path, scan_as_of, scan_stage1_only, scan_reports_dir);
    });

    auto* analyze_cmd = app.add_subcommand("analyze", "On-demand analysis for a single symbol");
    std::string analyze_symbol;
    analyze_cmd->add_option("symbol", analyze_symbol, "Ticker symbol")->required();
    std::string analyze_as_of;
    analyze_cmd->add_option("--as-of", analyze_as_of,
                            "As-of date (YYYY-MM-DD); default: latest bar date in the store");
    analyze_cmd->callback([&] {
      exit_code = RunAnalyzeCommand(db_path, config_path, analyze_symbol, analyze_as_of);
    });

    auto* report_cmd = app.add_subcommand("report", "Regenerate the markdown shortlist report");
    int64_t report_run_id = 0;
    report_cmd->add_option("--run-id", report_run_id,
                           "Run to report on; default: the latest run in the store");
    std::string report_reports_dir = "reports";
    report_cmd
        ->add_option("--reports-dir", report_reports_dir,
                     "Directory to write the markdown report into (created if missing)")
        ->capture_default_str();
    report_cmd->callback([&] {
      exit_code = RunReportCommand(db_path, config_path, report_run_id, report_reports_dir);
    });

    auto* research_cmd =
        app.add_subcommand("research", "Interactive research chat with the agent sidecar");
    std::string research_resume;
    research_cmd->add_option("--resume", research_resume,
                             "Resume a prior research session by its session id");
    research_cmd->callback(
        [&] { exit_code = RunResearchCommand(db_path, config_path, research_resume); });

    auto* serve_cmd = app.add_subcommand("serve", "Run the gRPC server over a Unix domain socket");
    std::string socket_path = "/tmp/onyx.sock";
    serve_cmd->add_option("--socket", socket_path, "Unix domain socket path")
        ->capture_default_str();
    serve_cmd->callback([&] { exit_code = RunServeCommand(db_path, config_path, socket_path); });

    auto* track_cmd = app.add_subcommand(
        "track", "Evaluate open candidates to terminal outcomes and print hit-rate stats");
    std::string track_as_of;
    track_cmd->add_option("--as-of", track_as_of,
                          "Evaluate using bars up to this date (YYYY-MM-DD); default: latest bar "
                          "date in the store");
    track_cmd->callback([&] { exit_code = RunTrackCommand(db_path, track_as_of); });

    auto* monitor_cmd =
        app.add_subcommand("monitor", "Refresh and print the in-flight candidate watchlist");
    std::string monitor_as_of;
    monitor_cmd->add_option("--as-of", monitor_as_of,
                            "Evaluate using bars up to this date (YYYY-MM-DD); default: latest bar "
                            "date in the store");
    monitor_cmd->callback([&] { exit_code = RunMonitorCommand(db_path, monitor_as_of); });

    auto* postmortem_cmd =
        app.add_subcommand("postmortem", "Review resolved outcomes and extract lessons");
    int64_t postmortem_run_id = 0;
    auto* postmortem_run_opt =
        postmortem_cmd->add_option("--run", postmortem_run_id,
                                   "Restrict the review to this run id; default: all resolved "
                                   "outcomes");
    std::string postmortem_reports_dir = "reports";
    postmortem_cmd
        ->add_option("--reports-dir", postmortem_reports_dir,
                     "Directory to write the markdown report into (created if missing)")
        ->capture_default_str();
    postmortem_cmd->callback([&] {
      const std::optional<int64_t> run_id = postmortem_run_opt->count() > 0
                                                ? std::optional<int64_t>(postmortem_run_id)
                                                : std::nullopt;
      exit_code = RunPostMortemCommand(db_path, config_path, run_id, postmortem_reports_dir);
    });

    auto* audit_cmd =
        app.add_subcommand("audit-data", "Cross-check stored bars against Massive market data");
    std::string audit_from;
    std::string audit_to;
    std::string audit_symbols_str;
    audit_cmd->add_option("--from", audit_from, "Start date (YYYY-MM-DD)")->required();
    audit_cmd->add_option("--to", audit_to, "End date (YYYY-MM-DD)")->required();
    audit_cmd->add_option("--symbols", audit_symbols_str,
                          "Comma-separated symbols; default: sidecar-chosen sample");
    audit_cmd->callback([&] {
      exit_code = RunAuditDataCommand(db_path, config_path, SplitSymbols(audit_symbols_str),
                                      audit_from, audit_to);
    });

    CLI11_PARSE(app, argc, argv);
    return exit_code;
  } catch (const std::exception& e) {
    std::fputs("onyx: ", stderr);
    std::fputs(e.what(), stderr);
    std::fputs("\n", stderr);
    return 1;
  }
}
