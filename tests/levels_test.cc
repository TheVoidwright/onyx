#include "onyx/quant/levels.h"

#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/domain/analysis.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/market.h"
#include "onyx/quant/pivots_fwd.h"

namespace onyx::quant {
namespace {

LevelsConfig MakeConfig() {
  return LevelsConfig{.stop_atr_mult = 1.5, .entry_zone_atr_mult = 0.25, .fallback_rr = 2.0};
}

std::vector<DailyBar> BarsEndingAt(double last_close) {
  DailyBar bar{};
  bar.close = last_close;
  return {bar};
}

Signal MakeSignal(std::string type, Timeframe timeframe = Timeframe::kDaily) {
  Signal signal{};
  signal.type = std::move(type);
  signal.direction = Direction::kLong;
  signal.strength = 1.0;
  signal.timeframe = timeframe;
  return signal;
}

// Unwraps an expected-present optional, failing the test otherwise. value_or is
// a checked accessor, so this keeps the test body free of optional-access lint.
Levels Must(const std::optional<Levels>& opt) {
  EXPECT_TRUE(opt.has_value());
  return opt.value_or(Levels{});
}

TEST(ComputeLevelsTest, BreakoutLongUsesNearestResistanceAndZoneTargets) {
  const std::vector<SrZone> zones = {{.low = 98.0, .high = 101.0, .touch_count = 2},
                                     {.low = 104.0, .high = 105.0, .touch_count = 2},
                                     {.low = 108.0, .high = 110.0, .touch_count = 2}};
  const Levels levels = Must(ComputeLevels(Direction::kLong, MakeSignal("sr_breakout"),
                                           BarsEndingAt(100.0), 1.0, zones, MakeConfig()));
  EXPECT_DOUBLE_EQ(levels.entry_low, 101.0);
  EXPECT_DOUBLE_EQ(levels.entry_high, 101.25);
  EXPECT_DOUBLE_EQ(levels.stop, 101.125 - 1.5);
  ASSERT_EQ(levels.targets.size(), 2U);
  EXPECT_DOUBLE_EQ(levels.targets[0], 105.0);
  EXPECT_DOUBLE_EQ(levels.targets[1], 110.0);
  EXPECT_LT(levels.stop, levels.entry_low);
  EXPECT_EQ(levels.hold_days_min, 3);
  EXPECT_EQ(levels.hold_days_max, 5);
}

TEST(ComputeLevelsTest, MeanReversionLongCentersOnLastClose) {
  const std::vector<SrZone> zones = {{.low = 102.5, .high = 103.0, .touch_count = 2}};
  const Levels levels = Must(ComputeLevels(Direction::kLong, MakeSignal("rsi_reversal"),
                                           BarsEndingAt(100.0), 1.0, zones, MakeConfig()));
  EXPECT_DOUBLE_EQ(levels.entry_low, 99.75);
  EXPECT_DOUBLE_EQ(levels.entry_high, 100.25);
  EXPECT_DOUBLE_EQ(levels.stop, 100.0 - 1.5);
  ASSERT_EQ(levels.targets.size(), 1U);
  EXPECT_DOUBLE_EQ(levels.targets[0], 103.0);
  EXPECT_DOUBLE_EQ(levels.risk_reward, 2.0);
}

TEST(ComputeLevelsTest, LongFallbackTargetWhenNoZoneAbove) {
  const Levels levels = Must(ComputeLevels(Direction::kLong, MakeSignal("sma_cross_20_50"),
                                           BarsEndingAt(100.0), 1.0, {}, MakeConfig()));
  const double entry_mid = (levels.entry_low + levels.entry_high) / 2.0;
  ASSERT_EQ(levels.targets.size(), 1U);
  EXPECT_DOUBLE_EQ(levels.targets[0], entry_mid + (2.0 * (entry_mid - levels.stop)));
  EXPECT_DOUBLE_EQ(levels.risk_reward, 2.0);
}

TEST(ComputeLevelsTest, ShortMirrorsLongGeometry) {
  Signal signal = MakeSignal("sr_breakout");
  signal.direction = Direction::kShort;
  const std::vector<SrZone> zones = {{.low = 99.0, .high = 100.0, .touch_count = 2},
                                     {.low = 95.0, .high = 96.0, .touch_count = 2},
                                     {.low = 90.0, .high = 91.0, .touch_count = 2}};
  const Levels levels =
      Must(ComputeLevels(Direction::kShort, signal, BarsEndingAt(100.0), 1.0, zones, MakeConfig()));
  EXPECT_DOUBLE_EQ(levels.entry_high, 99.0);
  EXPECT_DOUBLE_EQ(levels.entry_low, 98.75);
  EXPECT_DOUBLE_EQ(levels.stop, 98.875 + 1.5);
  ASSERT_EQ(levels.targets.size(), 2U);
  EXPECT_DOUBLE_EQ(levels.targets[0], 95.0);
  EXPECT_DOUBLE_EQ(levels.targets[1], 90.0);
  EXPECT_GT(levels.stop, levels.entry_high);
}

TEST(ComputeLevelsTest, ShortFallbackTargetWhenNoZoneBelow) {
  Signal signal = MakeSignal("sma_cross_50_200");
  signal.direction = Direction::kShort;
  const Levels levels =
      Must(ComputeLevels(Direction::kShort, signal, BarsEndingAt(100.0), 1.0, {}, MakeConfig()));
  const double entry_mid = (levels.entry_low + levels.entry_high) / 2.0;
  ASSERT_EQ(levels.targets.size(), 1U);
  EXPECT_DOUBLE_EQ(levels.targets[0], entry_mid - (2.0 * (levels.stop - entry_mid)));
  EXPECT_LT(levels.targets[0], levels.entry_low);
  EXPECT_GT(levels.stop, levels.entry_high);
}

TEST(ComputeLevelsTest, WeeklyHoldWindow) {
  const Levels levels =
      Must(ComputeLevels(Direction::kLong, MakeSignal("sr_breakout", Timeframe::kWeekly),
                         BarsEndingAt(100.0), 1.0, {}, MakeConfig()));
  EXPECT_EQ(levels.hold_days_min, 5);
  EXPECT_EQ(levels.hold_days_max, 10);
}

TEST(ComputeLevelsTest, ReturnsNulloptOnInvalidAtr) {
  EXPECT_FALSE(ComputeLevels(Direction::kLong, MakeSignal("sr_breakout"), BarsEndingAt(100.0),
                             std::numeric_limits<double>::quiet_NaN(), {}, MakeConfig())
                   .has_value());
  EXPECT_FALSE(ComputeLevels(Direction::kLong, MakeSignal("sr_breakout"), BarsEndingAt(100.0), 0.0,
                             {}, MakeConfig())
                   .has_value());
  EXPECT_FALSE(ComputeLevels(Direction::kLong, MakeSignal("sr_breakout"), BarsEndingAt(100.0), -1.0,
                             {}, MakeConfig())
                   .has_value());
}

TEST(ComputeLevelsTest, ReturnsNulloptOnEmptyBars) {
  EXPECT_FALSE(ComputeLevels(Direction::kLong, MakeSignal("sr_breakout"), {}, 1.0, {}, MakeConfig())
                   .has_value());
}

}  // namespace
}  // namespace onyx::quant
