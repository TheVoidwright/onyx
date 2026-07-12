#include "onyx/agent/grpc_agent_gateway.h"

#include <string>
#include <string_view>

#include <fmt/format.h>
#include <grpcpp/grpcpp.h>

#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/v1/agent.pb.h"
#include "onyx/v1/onyx.pb.h"

namespace onyx::agent {
namespace {

onyx::v1::Direction ToProtoDirection(Direction direction) {
  switch (direction) {
    case Direction::kLong:
      return onyx::v1::DIRECTION_LONG;
    case Direction::kShort:
      return onyx::v1::DIRECTION_SHORT;
  }
  return onyx::v1::DIRECTION_UNSPECIFIED;
}

onyx::v1::Timeframe ToProtoTimeframe(Timeframe timeframe) {
  switch (timeframe) {
    case Timeframe::kDaily:
      return onyx::v1::TIMEFRAME_DAILY;
    case Timeframe::kWeekly:
      return onyx::v1::TIMEFRAME_WEEKLY;
  }
  return onyx::v1::TIMEFRAME_UNSPECIFIED;
}

void FillLevels(const Levels& levels, onyx::v1::Levels& proto) {
  proto.set_entry_low(levels.entry_low);
  proto.set_entry_high(levels.entry_high);
  proto.set_stop(levels.stop);
  for (const double target : levels.targets) {
    proto.add_targets(target);
  }
  proto.set_risk_reward(levels.risk_reward);
  proto.set_hold_days_min(levels.hold_days_min);
  proto.set_hold_days_max(levels.hold_days_max);
}

void FillMacro(const MacroContext& macro, onyx::v1::MacroContext& proto) {
  proto.set_trend_regime(macro.trend_regime);
  proto.set_realized_vol_pct(macro.realized_vol_pct);
  proto.set_vol_regime(macro.vol_regime);
  auto& sector_relative_strength = *proto.mutable_sector_relative_strength();
  for (const auto& [etf, relative_strength] : macro.sector_relative_strength) {
    sector_relative_strength[etf] = relative_strength;
  }
}

void FillCandidate(const pipeline::AdviseCandidateData& item, onyx::v1::Candidate& proto) {
  const Candidate& candidate = item.candidate;
  proto.set_id(candidate.id);
  proto.set_symbol(candidate.symbol);
  proto.set_rank(candidate.rank);
  proto.set_score(candidate.score);
  proto.set_direction(ToProtoDirection(candidate.direction));
  FillLevels(candidate.levels, *proto.mutable_levels());
  for (const Signal& signal : candidate.signals) {
    onyx::v1::Signal* proto_signal = proto.add_signals();
    proto_signal->set_type(signal.type);
    proto_signal->set_direction(ToProtoDirection(signal.direction));
    proto_signal->set_strength(signal.strength);
    proto_signal->set_timeframe(ToProtoTimeframe(signal.timeframe));
    proto_signal->set_params_json(signal.params_json);
  }
  proto.set_promoting_signal(candidate.promoting_signal);
  if (item.sentiment.has_value()) {
    const SentimentRecord& sentiment = *item.sentiment;
    onyx::v1::Sentiment* proto_sentiment = proto.mutable_sentiment();
    proto_sentiment->set_polarity(sentiment.polarity);
    proto_sentiment->set_confidence(sentiment.confidence);
    for (const std::string& catalyst : sentiment.catalysts) {
      proto_sentiment->add_catalysts(catalyst);
    }
    proto_sentiment->set_alignment(ToString(sentiment.alignment));
  }
  proto.set_status(candidate.status);
}

std::string RpcError(std::string_view rpc, const grpc::Status& status) {
  return fmt::format("{} RPC failed: {} (code {})", rpc, status.error_message(),
                     static_cast<int>(status.error_code()));
}

}  // namespace

GrpcAgentGateway::GrpcAgentGateway(const std::string& uds_path,
                                   std::chrono::seconds sentiment_deadline,
                                   std::chrono::seconds advise_deadline,
                                   std::chrono::seconds postmortem_deadline,
                                   std::chrono::seconds audit_deadline)
    : stub_(onyx::v1::AgentService::NewStub(
          grpc::CreateChannel("unix:" + uds_path, grpc::InsecureChannelCredentials()))),
      sentiment_deadline_(sentiment_deadline),
      advise_deadline_(advise_deadline),
      postmortem_deadline_(postmortem_deadline),
      audit_deadline_(audit_deadline) {}

std::expected<pipeline::SentimentResultData, std::string> GrpcAgentGateway::AnalyzeSentiment(
    const pipeline::SentimentRequestData& request) {
  onyx::v1::AnalyzeSentimentRequest proto;
  proto.set_run_id(request.run_id);
  proto.set_as_of_date(ToIso(request.as_of));
  proto.set_symbol(request.symbol);
  proto.set_direction(ToProtoDirection(request.direction));
  proto.set_promoting_signal(request.promoting_signal);
  for (const pipeline::NewsItemData& item : request.news_items) {
    onyx::v1::NewsItem* proto_item = proto.add_news_items();
    proto_item->set_title(item.title);
    proto_item->set_publisher(item.publisher);
    proto_item->set_published_at(item.published_at);
    proto_item->set_url(item.url);
    proto_item->set_summary(item.summary);
  }

  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + sentiment_deadline_);
  onyx::v1::AnalyzeSentimentResponse response;
  const grpc::Status status = stub_->AnalyzeSentiment(&context, proto, &response);
  if (not status.ok()) {
    return std::unexpected(RpcError("AnalyzeSentiment", status));
  }

  if (not(response.polarity() >= -1.0 and response.polarity() <= 1.0)) {
    return std::unexpected(
        fmt::format("sentiment polarity {} out of range [-1, 1]", response.polarity()));
  }
  if (not(response.confidence() >= 0.0 and response.confidence() <= 1.0)) {
    return std::unexpected(
        fmt::format("sentiment confidence {} out of range [0, 1]", response.confidence()));
  }

  pipeline::SentimentResultData result;
  result.polarity = response.polarity();
  result.confidence = response.confidence();
  result.catalysts.assign(response.catalysts().begin(), response.catalysts().end());
  result.summary = response.summary();
  return result;
}

std::expected<pipeline::AdviseResultData, std::string> GrpcAgentGateway::Advise(
    const pipeline::AdviseRequestData& request) {
  onyx::v1::AdviseRequest proto;
  proto.set_run_id(request.run_id);
  proto.set_as_of_date(ToIso(request.as_of));
  FillMacro(request.macro, *proto.mutable_macro());
  proto.set_min_picks(request.min_picks);
  proto.set_max_picks(request.max_picks);
  proto.set_allow_tools(request.allow_tools);
  for (const pipeline::AdviseCandidateData& candidate : request.candidates) {
    FillCandidate(candidate, *proto.add_candidates());
  }

  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + advise_deadline_);
  onyx::v1::AdviseResponse response;
  const grpc::Status status = stub_->Advise(&context, proto, &response);
  if (not status.ok()) {
    return std::unexpected(RpcError("Advise", status));
  }

  pipeline::AdviseResultData result;
  result.market_note = response.market_note();
  for (const onyx::v1::Pick& pick : response.picks()) {
    pipeline::PickData out;
    out.symbol = pick.symbol();
    out.rank = pick.rank();
    out.narrative_md = pick.narrative_md();
    out.flags.assign(pick.flags().begin(), pick.flags().end());
    result.picks.push_back(std::move(out));
  }
  return result;
}

std::expected<pipeline::PostMortemResultData, std::string> GrpcAgentGateway::RunPostMortem(
    const pipeline::PostMortemRequestData& request) {
  onyx::v1::PostMortemRequest proto;
  if (request.run_id.has_value()) {
    proto.set_run_id(*request.run_id);
  }
  proto.set_as_of_date(ToIso(request.as_of));

  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + postmortem_deadline_);
  onyx::v1::PostMortemResponse response;
  const grpc::Status status = stub_->RunPostMortem(&context, proto, &response);
  if (not status.ok()) {
    return std::unexpected(RpcError("RunPostMortem", status));
  }

  pipeline::PostMortemResultData result;
  result.report_md = response.report_md();
  for (const onyx::v1::Lesson& lesson : response.lessons()) {
    if (not(lesson.confidence() >= 0.0 and lesson.confidence() <= 1.0)) {
      return std::unexpected(
          fmt::format("lesson confidence {} out of range [0, 1]", lesson.confidence()));
    }
    pipeline::LessonData out;
    out.category = lesson.category();
    out.finding = lesson.finding();
    out.evidence.assign(lesson.evidence().begin(), lesson.evidence().end());
    out.confidence = lesson.confidence();
    result.lessons.push_back(std::move(out));
  }
  return result;
}

std::expected<pipeline::AuditResultData, std::string> GrpcAgentGateway::AuditData(
    const pipeline::AuditRequestData& request) {
  onyx::v1::AuditDataRequest proto;
  for (const std::string& symbol : request.symbols) {
    proto.add_symbols(symbol);
  }
  proto.set_from_date(ToIso(request.from));
  proto.set_to_date(ToIso(request.to));

  grpc::ClientContext context;
  context.set_deadline(std::chrono::system_clock::now() + audit_deadline_);
  onyx::v1::AuditDataResponse response;
  const grpc::Status status = stub_->AuditData(&context, proto, &response);
  if (not status.ok()) {
    return std::unexpected(RpcError("AuditData", status));
  }

  pipeline::AuditResultData result;
  result.summary_md = response.summary_md();
  for (const onyx::v1::AuditFinding& finding : response.findings()) {
    if (finding.severity() != "info" and finding.severity() != "warning" and
        finding.severity() != "error") {
      return std::unexpected(fmt::format(
          "audit finding severity '{}' is not one of info/warning/error", finding.severity()));
    }
    pipeline::AuditFindingData out;
    out.symbol = finding.symbol();
    out.kind = finding.kind();
    out.detail = finding.detail();
    out.severity = finding.severity();
    result.findings.push_back(std::move(out));
  }
  return result;
}

}  // namespace onyx::agent
