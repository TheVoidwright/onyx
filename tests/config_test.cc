#include "onyx/core/config.h"

#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

namespace onyx {
namespace {

constexpr const char* kValidToml = R"toml(
[provider]
name = "polygon"

[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250

[screen]
promote_top_n = 150

[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30

[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
spy_symbol = "SPY"
sector_etfs = ["XLK", "XLE", "XLF"]

[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0

[agent]
model = "claude-opus-4-8"
)toml";

class ConfigTest : public ::testing::Test {
 protected:
  void SetUp() override {
    path_ = std::filesystem::path(::testing::TempDir()) /
            (std::string("onyx_config_test_") +
             ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".toml");
  }
  void TearDown() override { std::filesystem::remove(path_); }

  void Write(const std::string& contents) {
    std::ofstream out(path_);
    out << contents;
  }

  std::filesystem::path path_;
};

TEST_F(ConfigTest, RoundTripLoadsAllFields) {
  Write(kValidToml);
  auto config = LoadConfig(path_);
  ASSERT_TRUE(config.has_value()) << config.error();

  EXPECT_EQ(config->provider_name, "polygon");
  EXPECT_EQ(config->universe.top_n, 1000);
  EXPECT_DOUBLE_EQ(config->universe.min_price, 5.0);
  EXPECT_DOUBLE_EQ(config->universe.min_avg_dollar_volume, 10000000.0);
  EXPECT_EQ(config->universe.min_history_bars, 250);
  EXPECT_EQ(config->screen.promote_top_n, 150);
  EXPECT_DOUBLE_EQ(config->weights.sr_breakout, 0.25);
  EXPECT_DOUBLE_EQ(config->weights.agreement_bonus_cap, 0.30);
  EXPECT_DOUBLE_EQ(config->macro.counter_trend_penalty, 0.5);
  EXPECT_DOUBLE_EQ(config->macro.sector_tailwind_bonus, 0.10);
  EXPECT_EQ(config->macro.spy_symbol, "SPY");
  ASSERT_EQ(config->macro.sector_etfs.size(), 3U);
  EXPECT_EQ(config->macro.sector_etfs[0], "XLK");
  EXPECT_DOUBLE_EQ(config->levels.stop_atr_mult, 1.5);
  EXPECT_DOUBLE_EQ(config->levels.entry_zone_atr_mult, 0.25);
  EXPECT_DOUBLE_EQ(config->levels.fallback_rr, 2.0);
  EXPECT_EQ(config->agent.model, "claude-opus-4-8");
  // Keys absent from the [agent] block keep the struct defaults.
  EXPECT_EQ(config->agent.sidecar_command, "uv run --project sidecar onyx-sidecar");
  EXPECT_EQ(config->agent.uds_path, ".onyx-agent.sock");
  EXPECT_EQ(config->agent.core_uds_path, ".onyx-core.sock");
  EXPECT_TRUE(config->agent.allow_tools);
}

TEST_F(ConfigTest, AgentSectionIsOptionalAndDefaults) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
)toml");
  auto config = LoadConfig(path_);
  ASSERT_TRUE(config.has_value()) << config.error();
  EXPECT_EQ(config->agent.sidecar_command, "uv run --project sidecar onyx-sidecar");
  EXPECT_EQ(config->agent.model, "claude-opus-4-8");
  EXPECT_TRUE(config->agent.allow_tools);
}

TEST_F(ConfigTest, MacroDefaultsWhenOptionalKeysAbsent) {
  // Remove the optional macro keys; the loader must fall back to defaults.
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_TRUE(config.has_value()) << config.error();
  EXPECT_EQ(config->macro.spy_symbol, "SPY");
  EXPECT_EQ(config->macro.sector_etfs.size(), 11U);
}

TEST_F(ConfigTest, MissingSectionYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("weights"), std::string::npos);
}

TEST_F(ConfigTest, MissingKeyYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("agreement_bonus_cap"), std::string::npos);
}

TEST_F(ConfigTest, LevelsStopMustExceedEntryZoneYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 0.2
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("levels.stop_atr_mult"), std::string::npos);
  EXPECT_NE(config.error().find("levels.entry_zone_atr_mult"), std::string::npos);
}

TEST_F(ConfigTest, LevelsFallbackRrMustBePositiveYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 0.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("levels.fallback_rr"), std::string::npos);
}

TEST_F(ConfigTest, NegativeWeightYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = -0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("weights.sr_breakout"), std::string::npos);
}

TEST_F(ConfigTest, UniverseTopNMustBePositiveYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 0
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("universe.top_n"), std::string::npos);
}

TEST_F(ConfigTest, ScreenPromoteTopNMustBePositiveYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 0
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 0.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("screen.promote_top_n"), std::string::npos);
}

TEST_F(ConfigTest, MacroCounterTrendPenaltyOutOfRangeYieldsError) {
  Write(R"toml(
[provider]
name = "polygon"
[universe]
top_n = 1000
min_price = 5.0
min_avg_dollar_volume = 10000000.0
min_history_bars = 250
[screen]
promote_top_n = 150
[weights]
sma_cross_20_50 = 0.15
sma_cross_50_200 = 0.15
rsi_reversal = 0.15
macd_cross = 0.10
volume_anomaly = 0.20
sr_breakout = 0.25
sr_bounce = 0.20
agreement_bonus_per_signal = 0.10
agreement_bonus_cap = 0.30
[macro]
counter_trend_penalty = 1.5
sector_tailwind_bonus = 0.10
[levels]
stop_atr_mult = 1.5
entry_zone_atr_mult = 0.25
fallback_rr = 2.0
[agent]
model = "claude-opus-4-8"
)toml");
  auto config = LoadConfig(path_);
  ASSERT_FALSE(config.has_value());
  EXPECT_NE(config.error().find("macro.counter_trend_penalty"), std::string::npos);
}

TEST_F(ConfigTest, HashIsStableAndFieldSensitive) {
  Write(kValidToml);
  auto a = LoadConfig(path_);
  auto b = LoadConfig(path_);
  ASSERT_TRUE(a.has_value());
  ASSERT_TRUE(b.has_value());
  EXPECT_EQ(ConfigHash(*a), ConfigHash(*b));

  Config changed = *a;
  changed.weights.sr_breakout += 0.01;
  EXPECT_NE(ConfigHash(*a), ConfigHash(changed));

  Config changed_sector = *a;
  changed_sector.macro.sector_etfs.emplace_back("XLU");
  EXPECT_NE(ConfigHash(*a), ConfigHash(changed_sector));

  Config changed_provider = *a;
  changed_provider.provider_name = "iex";
  EXPECT_NE(ConfigHash(*a), ConfigHash(changed_provider));
}

}  // namespace
}  // namespace onyx
