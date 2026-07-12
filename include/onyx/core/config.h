#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

#include "onyx/data/universe.h"

namespace onyx {

struct WeightsConfig {
  double sma_cross_20_50;
  double sma_cross_50_200;
  double rsi_reversal;
  double macd_cross;
  double volume_anomaly;
  double sr_breakout;
  double sr_bounce;
  double agreement_bonus_per_signal;
  double agreement_bonus_cap;
};

struct MacroConfig {
  double counter_trend_penalty;
  double sector_tailwind_bonus;
  std::string spy_symbol = "SPY";
  std::vector<std::string> sector_etfs = {"XLB", "XLC",  "XLE", "XLF", "XLI", "XLK",
                                          "XLP", "XLRE", "XLU", "XLV", "XLY"};
};

struct LevelsConfig {
  double stop_atr_mult;
  double entry_zone_atr_mult;
  double fallback_rr;
};

struct ScreenConfig {
  int promote_top_n;
};

struct AgentConfig {
  std::string sidecar_command = "uv run --project sidecar onyx-sidecar";
  std::string uds_path = ".onyx-agent.sock";
  std::string core_uds_path = ".onyx-core.sock";
  std::string model = "claude-opus-4-8";
  bool allow_tools = true;
};

struct Config {
  data::UniverseConfig universe;
  ScreenConfig screen;
  WeightsConfig weights;
  MacroConfig macro;
  LevelsConfig levels;
  AgentConfig agent;
  std::string provider_name;
};

// Parses the TOML at toml_path into a typed Config. Missing required sections
// or keys yield std::unexpected with a precise message. Within [macro], the
// spy_symbol and sector_etfs keys are optional and fall back to the struct
// defaults above. The entire [agent] section and each of its keys are
// optional, falling back to the AgentConfig defaults. Every other
// section/key is required.
std::expected<Config, std::string> LoadConfig(const std::filesystem::path& toml_path);

// Stable, run-to-run reproducible hash of every Config field. Serializes all
// fields to a canonical string and hashes with an embedded FNV-1a 64, returned
// as 16 lowercase hex digits. Same config => same hash; any field change =>
// different hash. This is the reproducibility anchor stored on each run.
std::string ConfigHash(const Config& config);

}  // namespace onyx
