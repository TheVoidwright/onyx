#include "ipc/proto_mappers.h"

#include <gtest/gtest.h>

#include "onyx/domain/date.h"

namespace onyx::ipc {
namespace {

TEST(ProtoMappersTest, DirectionRoundTrips) {
  EXPECT_EQ(ToProto(Direction::kLong), onyx::v1::DIRECTION_LONG);
  EXPECT_EQ(ToProto(Direction::kShort), onyx::v1::DIRECTION_SHORT);
}

TEST(ProtoMappersTest, TimeframeRoundTrips) {
  EXPECT_EQ(ToProto(Timeframe::kDaily), onyx::v1::TIMEFRAME_DAILY);
  EXPECT_EQ(ToProto(Timeframe::kWeekly), onyx::v1::TIMEFRAME_WEEKLY);
}

TEST(ProtoMappersTest, LevelsMapsAllFields) {
  Levels levels{
      .entry_low = 100.0,
      .entry_high = 102.0,
      .stop = 95.0,
      .targets = {110.0, 120.0},
      .risk_reward = 2.5,
      .hold_days_min = 3,
      .hold_days_max = 5,
  };

  const onyx::v1::Levels proto = ToProto(levels);
  EXPECT_DOUBLE_EQ(proto.entry_low(), 100.0);
  EXPECT_DOUBLE_EQ(proto.entry_high(), 102.0);
  EXPECT_DOUBLE_EQ(proto.stop(), 95.0);
  ASSERT_EQ(proto.targets_size(), 2);
  EXPECT_DOUBLE_EQ(proto.targets(0), 110.0);
  EXPECT_DOUBLE_EQ(proto.targets(1), 120.0);
  EXPECT_DOUBLE_EQ(proto.risk_reward(), 2.5);
  EXPECT_EQ(proto.hold_days_min(), 3);
  EXPECT_EQ(proto.hold_days_max(), 5);
}

TEST(ProtoMappersTest, SignalMapsAllFields) {
  Signal signal{
      .type = "sma_cross_20_50",
      .direction = Direction::kLong,
      .strength = 0.7,
      .timeframe = Timeframe::kDaily,
      .params_json = R"({"fast":20,"slow":50})",
  };

  const onyx::v1::Signal proto = ToProto(signal);
  EXPECT_EQ(proto.type(), "sma_cross_20_50");
  EXPECT_EQ(proto.direction(), onyx::v1::DIRECTION_LONG);
  EXPECT_DOUBLE_EQ(proto.strength(), 0.7);
  EXPECT_EQ(proto.timeframe(), onyx::v1::TIMEFRAME_DAILY);
  EXPECT_EQ(proto.params_json(), R"({"fast":20,"slow":50})");
}

TEST(ProtoMappersTest, IndicatorSnapshotMapsAllFields) {
  IndicatorSnapshot snapshot{
      .close = 100.0,
      .sma20 = 99.0,
      .sma50 = 98.0,
      .sma200 = 97.0,
      .rsi14 = 55.0,
      .macd = 1.0,
      .macd_signal = 0.9,
      .macd_hist = 0.1,
      .atr14 = 2.0,
      .obv = 1000.0,
      .rvol = 1.5,
      .avg_dollar_volume_20d = 5'000'000.0,
  };

  const onyx::v1::IndicatorSnapshot proto = ToProto(snapshot);
  EXPECT_DOUBLE_EQ(proto.close(), 100.0);
  EXPECT_DOUBLE_EQ(proto.sma20(), 99.0);
  EXPECT_DOUBLE_EQ(proto.sma50(), 98.0);
  EXPECT_DOUBLE_EQ(proto.sma200(), 97.0);
  EXPECT_DOUBLE_EQ(proto.rsi14(), 55.0);
  EXPECT_DOUBLE_EQ(proto.macd(), 1.0);
  EXPECT_DOUBLE_EQ(proto.macd_signal(), 0.9);
  EXPECT_DOUBLE_EQ(proto.macd_hist(), 0.1);
  EXPECT_DOUBLE_EQ(proto.atr14(), 2.0);
  EXPECT_DOUBLE_EQ(proto.obv(), 1000.0);
  EXPECT_DOUBLE_EQ(proto.rvol(), 1.5);
  EXPECT_DOUBLE_EQ(proto.avg_dollar_volume_20d(), 5'000'000.0);
}

TEST(ProtoMappersTest, MacroContextMapsSectorMap) {
  MacroContext macro{
      .trend_regime = "risk_on",
      .realized_vol_pct = 18.5,
      .vol_regime = "normal",
      .sector_relative_strength = {{"XLK", 0.05}, {"XLE", -0.02}},
  };

  const onyx::v1::MacroContext proto = ToProto(macro);
  EXPECT_EQ(proto.trend_regime(), "risk_on");
  EXPECT_DOUBLE_EQ(proto.realized_vol_pct(), 18.5);
  EXPECT_EQ(proto.vol_regime(), "normal");
  ASSERT_EQ(proto.sector_relative_strength().size(), 2U);
  EXPECT_DOUBLE_EQ(proto.sector_relative_strength().at("XLK"), 0.05);
  EXPECT_DOUBLE_EQ(proto.sector_relative_strength().at("XLE"), -0.02);
}

TEST(ProtoMappersTest, CandidateMapsFieldsAndLeavesSentimentAndAdvisoryDefault) {
  Candidate candidate{
      .id = 42,
      .run_id = 7,
      .symbol = "AAPL",
      .rank = 1,
      .score = 0.85,
      .direction = Direction::kLong,
      .levels = {.entry_low = 100.0, .entry_high = 101.0, .stop = 95.0},
      .signals = {Signal{.type = "sr_breakout",
                         .direction = Direction::kLong,
                         .strength = 0.9,
                         .timeframe = Timeframe::kDaily}},
      .promoting_signal = "sr_breakout",
      .status = "screened",
  };

  const onyx::v1::Candidate proto = ToProto(candidate);
  EXPECT_EQ(proto.id(), 42);
  EXPECT_EQ(proto.symbol(), "AAPL");
  EXPECT_EQ(proto.rank(), 1);
  EXPECT_DOUBLE_EQ(proto.score(), 0.85);
  EXPECT_EQ(proto.direction(), onyx::v1::DIRECTION_LONG);
  EXPECT_DOUBLE_EQ(proto.levels().entry_low(), 100.0);
  ASSERT_EQ(proto.signals_size(), 1);
  EXPECT_EQ(proto.signals(0).type(), "sr_breakout");
  EXPECT_EQ(proto.promoting_signal(), "sr_breakout");
  EXPECT_EQ(proto.status(), "screened");
  EXPECT_FALSE(proto.has_sentiment());
  EXPECT_EQ(proto.advisory_md(), "");
}

TEST(ProtoMappersTest, RunInfoMapsFields) {
  onyx::Run run{
      .run_id = 7,
      .kind = "scan",
      .as_of = Date{std::chrono::year{2026}, std::chrono::month{3}, std::chrono::day{1}},
      .config_hash = "abc123",
      .code_version = "0.1.0",
      .started_at = "2026-03-01T00:00:00.000Z",
  };

  const onyx::v1::RunInfo proto = ToProto(run);
  EXPECT_EQ(proto.run_id(), 7);
  EXPECT_EQ(proto.kind(), "scan");
  EXPECT_EQ(proto.as_of_date(), "2026-03-01");
  EXPECT_EQ(proto.config_hash(), "abc123");
  EXPECT_EQ(proto.code_version(), "0.1.0");
  EXPECT_EQ(proto.started_at(), "2026-03-01T00:00:00.000Z");
}

}  // namespace
}  // namespace onyx::ipc
