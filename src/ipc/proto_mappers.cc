#include "ipc/proto_mappers.h"

#include "onyx/domain/date.h"

namespace onyx::ipc {

onyx::v1::Direction ToProto(Direction direction) {
  switch (direction) {
    case Direction::kLong:
      return onyx::v1::DIRECTION_LONG;
    case Direction::kShort:
      return onyx::v1::DIRECTION_SHORT;
  }
  return onyx::v1::DIRECTION_UNSPECIFIED;
}

onyx::v1::Timeframe ToProto(Timeframe timeframe) {
  switch (timeframe) {
    case Timeframe::kDaily:
      return onyx::v1::TIMEFRAME_DAILY;
    case Timeframe::kWeekly:
      return onyx::v1::TIMEFRAME_WEEKLY;
  }
  return onyx::v1::TIMEFRAME_UNSPECIFIED;
}

onyx::v1::Levels ToProto(const Levels& levels) {
  onyx::v1::Levels proto;
  proto.set_entry_low(levels.entry_low);
  proto.set_entry_high(levels.entry_high);
  proto.set_stop(levels.stop);
  for (const double target : levels.targets) {
    proto.add_targets(target);
  }
  proto.set_risk_reward(levels.risk_reward);
  proto.set_hold_days_min(levels.hold_days_min);
  proto.set_hold_days_max(levels.hold_days_max);
  return proto;
}

onyx::v1::Signal ToProto(const Signal& signal) {
  onyx::v1::Signal proto;
  proto.set_type(signal.type);
  proto.set_direction(ToProto(signal.direction));
  proto.set_strength(signal.strength);
  proto.set_timeframe(ToProto(signal.timeframe));
  proto.set_params_json(signal.params_json);
  return proto;
}

onyx::v1::IndicatorSnapshot ToProto(const IndicatorSnapshot& snapshot) {
  onyx::v1::IndicatorSnapshot proto;
  proto.set_close(snapshot.close);
  proto.set_sma20(snapshot.sma20);
  proto.set_sma50(snapshot.sma50);
  proto.set_sma200(snapshot.sma200);
  proto.set_rsi14(snapshot.rsi14);
  proto.set_macd(snapshot.macd);
  proto.set_macd_signal(snapshot.macd_signal);
  proto.set_macd_hist(snapshot.macd_hist);
  proto.set_atr14(snapshot.atr14);
  proto.set_obv(snapshot.obv);
  proto.set_rvol(snapshot.rvol);
  proto.set_avg_dollar_volume_20d(snapshot.avg_dollar_volume_20d);
  return proto;
}

onyx::v1::MacroContext ToProto(const MacroContext& macro) {
  onyx::v1::MacroContext proto;
  proto.set_trend_regime(macro.trend_regime);
  proto.set_realized_vol_pct(macro.realized_vol_pct);
  proto.set_vol_regime(macro.vol_regime);
  auto& sector_relative_strength = *proto.mutable_sector_relative_strength();
  for (const auto& [etf, relative_strength] : macro.sector_relative_strength) {
    sector_relative_strength[etf] = relative_strength;
  }
  return proto;
}

onyx::v1::Candidate ToProto(const Candidate& candidate, const SentimentRecord* sentiment,
                            const Advisory* advisory) {
  onyx::v1::Candidate proto;
  proto.set_id(candidate.id);
  proto.set_symbol(candidate.symbol);
  proto.set_rank(candidate.rank);
  proto.set_score(candidate.score);
  proto.set_direction(ToProto(candidate.direction));
  *proto.mutable_levels() = ToProto(candidate.levels);
  for (const Signal& signal : candidate.signals) {
    *proto.add_signals() = ToProto(signal);
  }
  proto.set_promoting_signal(candidate.promoting_signal);
  if (sentiment != nullptr) {
    onyx::v1::Sentiment* proto_sentiment = proto.mutable_sentiment();
    proto_sentiment->set_polarity(sentiment->polarity);
    proto_sentiment->set_confidence(sentiment->confidence);
    for (const std::string& catalyst : sentiment->catalysts) {
      proto_sentiment->add_catalysts(catalyst);
    }
    proto_sentiment->set_alignment(ToString(sentiment->alignment));
  }
  proto.set_advisory_md(advisory != nullptr ? advisory->narrative_md : "");
  proto.set_status(candidate.status);
  return proto;
}

onyx::v1::RunInfo ToProto(const Run& run) {
  onyx::v1::RunInfo proto;
  proto.set_run_id(run.run_id);
  proto.set_kind(run.kind);
  proto.set_as_of_date(ToIso(run.as_of));
  proto.set_config_hash(run.config_hash);
  proto.set_code_version(run.code_version);
  proto.set_started_at(run.started_at);
  return proto;
}

onyx::v1::OutcomeRecord ToProto(const Outcome& outcome) {
  onyx::v1::OutcomeRecord proto;
  proto.set_candidate_id(outcome.candidate_id);
  proto.set_symbol(outcome.symbol);
  proto.set_result(outcome.result);
  proto.set_max_favorable(outcome.max_favorable);
  proto.set_max_adverse(outcome.max_adverse);
  proto.set_days_held(outcome.days_held);
  proto.set_promoting_signal(outcome.promoting_signal);
  proto.set_run_id(outcome.run_id);
  proto.set_run_as_of_date(ToIso(outcome.run_as_of));
  return proto;
}

ProvenanceRow FromProto(const onyx::v1::ProvenanceRecord& record) {
  ProvenanceRow row;
  row.run_id = record.run_id();
  row.stage = record.stage();
  row.tool_name = record.tool_name();
  row.args_json = record.args_json();
  row.result_digest = record.result_digest();
  row.result_json = record.result_json();
  row.created_at = record.created_at();
  return row;
}

}  // namespace onyx::ipc
