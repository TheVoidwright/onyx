#include "ipc/onyx_service.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <print>
#include <thread>
#include <unordered_map>

#include "ipc/proto_mappers.h"
#include <grpcpp/grpcpp.h>
#include <nlohmann/json.hpp>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/pipeline/analyze_symbol.h"
#include "onyx/quant/macro.h"
#include "onyx/report/report.h"
#include "onyx/v1/onyx.grpc.pb.h"

namespace onyx::ipc {

namespace {

std::atomic<bool> g_shutdown_requested{false};

void HandleShutdownSignal(int /*signal*/) { g_shutdown_requested.store(true); }

// Store only exposes ListRuns(limit), not a get-by-id query; a generous limit
// stands in for a dedicated lookup rather than modifying Store's interface.
std::optional<Run> FindRun(Store& store, int64_t run_id) {
  for (Run& run : store.ListRuns(std::numeric_limits<int>::max())) {
    if (run.run_id == run_id) {
      return run;
    }
  }
  return std::nullopt;
}

std::unordered_map<std::string, const SentimentRecord*> IndexSentimentBySymbol(
    const std::vector<SentimentRecord>& records) {
  std::unordered_map<std::string, const SentimentRecord*> result;
  for (const SentimentRecord& record : records) {
    result[record.symbol] = &record;
  }
  return result;
}

std::unordered_map<std::string, const Advisory*> IndexAdvisoryBySymbol(
    const std::vector<Advisory>& advisories) {
  std::unordered_map<std::string, const Advisory*> result;
  for (const Advisory& advisory : advisories) {
    result[advisory.symbol] = &advisory;
  }
  return result;
}

}  // namespace

grpc::Status OnyxServiceImpl::ListRuns(grpc::ServerContext* /*context*/,
                                       const onyx::v1::ListRunsRequest* request,
                                       onyx::v1::ListRunsResponse* response) {
  const std::lock_guard<std::mutex> lock(store_mutex_);
  // proto3 leaves an unset limit at 0, which would otherwise mean "no
  // rows" once forwarded to Store::ListRuns' SQL LIMIT clause.
  const int limit = request->limit() > 0 ? request->limit() : std::numeric_limits<int>::max();
  for (const Run& run : store_.ListRuns(limit)) {
    *response->add_runs() = ToProto(run);
  }
  return grpc::Status::OK;
}

grpc::Status OnyxServiceImpl::GetCandidates(grpc::ServerContext* /*context*/,
                                            const onyx::v1::GetCandidatesRequest* request,
                                            onyx::v1::GetCandidatesResponse* response) {
  const std::lock_guard<std::mutex> lock(store_mutex_);
  const std::vector<SentimentRecord> sentiment = store_.GetSentiment(request->run_id());
  const std::vector<Advisory> advisories = store_.GetAdvisories(request->run_id());
  const auto sentiment_by_symbol = IndexSentimentBySymbol(sentiment);
  const auto advisory_by_symbol = IndexAdvisoryBySymbol(advisories);
  for (const Candidate& candidate : store_.GetCandidates(request->run_id())) {
    const auto sentiment_it = sentiment_by_symbol.find(candidate.symbol);
    const auto advisory_it = advisory_by_symbol.find(candidate.symbol);
    *response->add_candidates() = ToProto(
        candidate, sentiment_it == sentiment_by_symbol.end() ? nullptr : sentiment_it->second,
        advisory_it == advisory_by_symbol.end() ? nullptr : advisory_it->second);
  }
  return grpc::Status::OK;
}

grpc::Status OnyxServiceImpl::GetReport(grpc::ServerContext* /*context*/,
                                        const onyx::v1::GetReportRequest* request,
                                        onyx::v1::Report* response) {
  const std::lock_guard<std::mutex> lock(store_mutex_);
  int64_t run_id = 0;
  if (request->has_run_id()) {
    run_id = request->run_id();
  } else {
    std::vector<Run> latest = store_.ListRuns(1);
    if (latest.empty()) {
      return {grpc::StatusCode::NOT_FOUND, "no runs recorded yet"};
    }
    run_id = latest.front().run_id;
  }

  std::optional<Run> run = FindRun(store_, run_id);
  if (not run.has_value()) {
    return {grpc::StatusCode::NOT_FOUND, "run not found: " + std::to_string(run_id)};
  }

  *response->mutable_run() = ToProto(*run);

  const MacroContext macro = quant::ComputeMacroContext(store_, run->as_of, config_.macro);
  const std::expected<std::string, std::string> markdown =
      report::RenderMarkdownReport(store_, run_id, macro);
  response->set_markdown(markdown.value_or(""));

  const std::vector<SentimentRecord> sentiment = store_.GetSentiment(run_id);
  const std::vector<Advisory> advisories = store_.GetAdvisories(run_id);
  const auto sentiment_by_symbol = IndexSentimentBySymbol(sentiment);
  const auto advisory_by_symbol = IndexAdvisoryBySymbol(advisories);
  for (const Candidate& candidate : store_.GetCandidates(run_id)) {
    const auto sentiment_it = sentiment_by_symbol.find(candidate.symbol);
    const auto advisory_it = advisory_by_symbol.find(candidate.symbol);
    *response->add_candidates() = ToProto(
        candidate, sentiment_it == sentiment_by_symbol.end() ? nullptr : sentiment_it->second,
        advisory_it == advisory_by_symbol.end() ? nullptr : advisory_it->second);
  }
  return grpc::Status::OK;
}

grpc::Status OnyxServiceImpl::AnalyzeSymbol(grpc::ServerContext* /*context*/,
                                            const onyx::v1::AnalyzeSymbolRequest* request,
                                            onyx::v1::SymbolAnalysis* response) {
  const std::lock_guard<std::mutex> lock(store_mutex_);
  Date as_of;
  if (request->has_as_of_date()) {
    std::expected<Date, std::string> parsed = DateFromIso(request->as_of_date());
    if (not parsed.has_value()) {
      return {grpc::StatusCode::INVALID_ARGUMENT, parsed.error()};
    }
    as_of = *parsed;
  } else {
    std::optional<Date> latest = store_.LatestBarDate();
    if (not latest.has_value()) {
      return {grpc::StatusCode::FAILED_PRECONDITION, "store has no bars yet"};
    }
    as_of = *latest;
  }

  std::expected<nlohmann::json, std::string> result =
      pipeline::AnalyzeSymbol(store_, config_, request->symbol(), as_of);
  if (not result.has_value()) {
    return {grpc::StatusCode::NOT_FOUND, result.error()};
  }
  FillSymbolAnalysis(*result, *response);
  return grpc::Status::OK;
}

void OnyxServiceImpl::FillSymbolAnalysis(const nlohmann::json& analysis,
                                         onyx::v1::SymbolAnalysis& out) {
  out.set_symbol(analysis.at("symbol").get<std::string>());
  out.set_as_of_date(analysis.at("as_of").get<std::string>());

  const nlohmann::json& indicators = analysis.at("indicators");
  onyx::v1::IndicatorSnapshot* proto_indicators = out.mutable_indicators();
  proto_indicators->set_close(indicators.at("close").get<double>());
  proto_indicators->set_sma20(indicators.at("sma20").get<double>());
  proto_indicators->set_sma50(indicators.at("sma50").get<double>());
  proto_indicators->set_sma200(indicators.at("sma200").get<double>());
  proto_indicators->set_rsi14(indicators.at("rsi14").get<double>());
  proto_indicators->set_macd(indicators.at("macd").get<double>());
  proto_indicators->set_macd_signal(indicators.at("macd_signal").get<double>());
  proto_indicators->set_macd_hist(indicators.at("macd_hist").get<double>());
  proto_indicators->set_atr14(indicators.at("atr14").get<double>());
  proto_indicators->set_obv(indicators.at("obv").get<double>());
  proto_indicators->set_rvol(indicators.at("rvol").get<double>());
  proto_indicators->set_avg_dollar_volume_20d(indicators.at("avg_dollar_volume_20d").get<double>());

  for (const nlohmann::json& signal : analysis.at("signals")) {
    onyx::v1::Signal* proto_signal = out.add_signals();
    proto_signal->set_type(signal.at("type").get<std::string>());
    proto_signal->set_direction(signal.at("direction").get<std::string>() == "long"
                                    ? onyx::v1::DIRECTION_LONG
                                    : onyx::v1::DIRECTION_SHORT);
    proto_signal->set_strength(signal.at("strength").get<double>());
    proto_signal->set_timeframe(signal.at("timeframe").get<std::string>() == "daily"
                                    ? onyx::v1::TIMEFRAME_DAILY
                                    : onyx::v1::TIMEFRAME_WEEKLY);
    proto_signal->set_params_json(signal.at("params").dump());
  }

  if (not analysis.at("levels").is_null()) {
    const nlohmann::json& levels = analysis.at("levels");
    onyx::v1::Levels* proto_levels = out.mutable_levels();
    proto_levels->set_entry_low(levels.at("entry_low").get<double>());
    proto_levels->set_entry_high(levels.at("entry_high").get<double>());
    proto_levels->set_stop(levels.at("stop").get<double>());
    for (const nlohmann::json& target : levels.at("targets")) {
      proto_levels->add_targets(target.get<double>());
    }
    proto_levels->set_risk_reward(levels.at("risk_reward").get<double>());
    proto_levels->set_hold_days_min(levels.at("hold_days_min").get<int>());
    proto_levels->set_hold_days_max(levels.at("hold_days_max").get<int>());
  }

  const nlohmann::json& macro = analysis.at("macro");
  onyx::v1::MacroContext* proto_macro = out.mutable_macro();
  proto_macro->set_trend_regime(macro.at("trend_regime").get<std::string>());
  proto_macro->set_realized_vol_pct(macro.at("realized_vol_pct").get<double>());
  proto_macro->set_vol_regime(macro.at("vol_regime").get<std::string>());
}

grpc::Status OnyxServiceImpl::GetOutcomes(grpc::ServerContext* /*context*/,
                                          const onyx::v1::GetOutcomesRequest* request,
                                          onyx::v1::GetOutcomesResponse* response) {
  const std::lock_guard<std::mutex> lock(store_mutex_);
  const std::optional<int64_t> run_id =
      request->has_run_id() ? std::optional<int64_t>(request->run_id()) : std::nullopt;
  for (const Outcome& outcome : store_.ListOutcomes(run_id)) {
    *response->add_outcomes() = ToProto(outcome);
  }
  return grpc::Status::OK;
}

grpc::Status OnyxServiceImpl::RecordProvenance(grpc::ServerContext* /*context*/,
                                               const onyx::v1::RecordProvenanceRequest* request,
                                               onyx::v1::RecordProvenanceResponse* /*response*/) {
  const std::lock_guard<std::mutex> lock(store_mutex_);
  std::vector<ProvenanceRow> rows;
  rows.reserve(static_cast<std::size_t>(request->records_size()));
  for (const onyx::v1::ProvenanceRecord& record : request->records()) {
    rows.push_back(FromProto(record));
  }
  store_.AppendProvenance(rows);
  return grpc::Status::OK;
}

ServerHandle::ServerHandle(std::unique_ptr<OnyxServiceImpl> service,
                           std::unique_ptr<grpc::Server> server)
    : service_(std::move(service)), server_(std::move(server)) {}

ServerHandle::ServerHandle(ServerHandle&&) noexcept = default;
ServerHandle& ServerHandle::operator=(ServerHandle&&) noexcept = default;

ServerHandle::~ServerHandle() {
  if (server_ != nullptr) {
    server_->Shutdown();
  }
}

std::expected<ServerHandle, std::string> StartServer(Store& store, const Config& config,
                                                     const std::string& uds_path) {
  auto service = std::make_unique<OnyxServiceImpl>(store, config);

  grpc::ServerBuilder builder;
  builder.AddListeningPort("unix:" + uds_path, grpc::InsecureServerCredentials());
  builder.RegisterService(service.get());
  std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
  if (server == nullptr) {
    return std::unexpected("failed to start gRPC server on unix:" + uds_path);
  }
  return ServerHandle(std::move(service), std::move(server));
}

std::expected<void, std::string> RunServer(const std::string& uds_path,
                                           const std::filesystem::path& db_path,
                                           const std::filesystem::path& config_path) {
  std::expected<Config, std::string> config = LoadConfig(config_path);
  if (not config.has_value()) {
    return std::unexpected(config.error());
  }
  std::expected<Store, std::string> store = Store::Open(db_path);
  if (not store.has_value()) {
    return std::unexpected(store.error());
  }

  std::expected<ServerHandle, std::string> handle = StartServer(*store, *config, uds_path);
  if (not handle.has_value()) {
    return std::unexpected(handle.error());
  }

  g_shutdown_requested.store(false);
  std::signal(SIGINT, HandleShutdownSignal);
  std::signal(SIGTERM, HandleShutdownSignal);

  std::println(stderr, "onyx serve: listening on unix:{}", uds_path);
  while (not g_shutdown_requested.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  // handle's destructor shuts the server down as this scope exits.
  return {};
}

}  // namespace onyx::ipc
