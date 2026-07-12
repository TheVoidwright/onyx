#include "onyx/core/config.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <toml++/toml.hpp>

namespace onyx {
namespace {

// A TOML numeric key may be authored as either a float (5.0) or an integer
// (5); accept both so config authoring stays forgiving.
std::expected<double, std::string> GetDouble(const toml::table& section,
                                             std::string_view section_name, std::string_view key) {
  if (auto v = section[key].value<double>()) {
    return *v;
  }
  if (auto v = section[key].value<std::int64_t>()) {
    return static_cast<double>(*v);
  }
  return std::unexpected(fmt::format("[{}] missing or non-numeric key '{}'", section_name, key));
}

std::expected<int, std::string> GetInt(const toml::table& section, std::string_view section_name,
                                       std::string_view key) {
  if (auto v = section[key].value<std::int64_t>()) {
    return static_cast<int>(*v);
  }
  return std::unexpected(fmt::format("[{}] missing or non-integer key '{}'", section_name, key));
}

std::expected<std::string, std::string> GetString(const toml::table& section,
                                                  std::string_view section_name,
                                                  std::string_view key) {
  if (auto v = section[key].value<std::string>()) {
    return *v;
  }
  return std::unexpected(fmt::format("[{}] missing or non-string key '{}'", section_name, key));
}

std::expected<const toml::table*, std::string> GetSection(const toml::table& root,
                                                          std::string_view name) {
  const toml::node* node = root.get(name);
  if (node == nullptr) {
    return std::unexpected(fmt::format("missing required section [{}]", name));
  }
  const toml::table* table = node->as_table();
  if (table == nullptr) {
    return std::unexpected(fmt::format("[{}] is not a table", name));
  }
  return table;
}

std::expected<std::string, std::string> ParseProvider(const toml::table& root) {
  auto section = GetSection(root, "provider");
  if (not section) {
    return std::unexpected(section.error());
  }
  return GetString(**section, "provider", "name");
}

std::expected<data::UniverseConfig, std::string> ParseUniverse(const toml::table& root) {
  auto section = GetSection(root, "universe");
  if (not section) {
    return std::unexpected(section.error());
  }
  const toml::table& u = **section;
  auto top_n = GetInt(u, "universe", "top_n");
  auto min_price = GetDouble(u, "universe", "min_price");
  auto min_adv = GetDouble(u, "universe", "min_avg_dollar_volume");
  auto min_hist = GetInt(u, "universe", "min_history_bars");
  if (not top_n) {
    return std::unexpected(top_n.error());
  }
  if (not min_price) {
    return std::unexpected(min_price.error());
  }
  if (not min_adv) {
    return std::unexpected(min_adv.error());
  }
  if (not min_hist) {
    return std::unexpected(min_hist.error());
  }
  return data::UniverseConfig{.top_n = *top_n,
                              .min_price = *min_price,
                              .min_avg_dollar_volume = *min_adv,
                              .min_history_bars = *min_hist};
}

std::expected<ScreenConfig, std::string> ParseScreen(const toml::table& root) {
  auto section = GetSection(root, "screen");
  if (not section) {
    return std::unexpected(section.error());
  }
  auto promote_top_n = GetInt(**section, "screen", "promote_top_n");
  if (not promote_top_n) {
    return std::unexpected(promote_top_n.error());
  }
  return ScreenConfig{.promote_top_n = *promote_top_n};
}

std::expected<WeightsConfig, std::string> ParseWeights(const toml::table& root) {
  auto section = GetSection(root, "weights");
  if (not section) {
    return std::unexpected(section.error());
  }
  const toml::table& w = **section;
  auto sma20 = GetDouble(w, "weights", "sma_cross_20_50");
  auto sma50 = GetDouble(w, "weights", "sma_cross_50_200");
  auto rsi = GetDouble(w, "weights", "rsi_reversal");
  auto macd = GetDouble(w, "weights", "macd_cross");
  auto vol = GetDouble(w, "weights", "volume_anomaly");
  auto brk = GetDouble(w, "weights", "sr_breakout");
  auto bounce = GetDouble(w, "weights", "sr_bounce");
  auto bonus = GetDouble(w, "weights", "agreement_bonus_per_signal");
  auto cap = GetDouble(w, "weights", "agreement_bonus_cap");
  for (const std::expected<double, std::string>* field :
       {&sma20, &sma50, &rsi, &macd, &vol, &brk, &bounce, &bonus, &cap}) {
    if (not *field) {
      return std::unexpected(field->error());
    }
  }
  return WeightsConfig{.sma_cross_20_50 = *sma20,
                       .sma_cross_50_200 = *sma50,
                       .rsi_reversal = *rsi,
                       .macd_cross = *macd,
                       .volume_anomaly = *vol,
                       .sr_breakout = *brk,
                       .sr_bounce = *bounce,
                       .agreement_bonus_per_signal = *bonus,
                       .agreement_bonus_cap = *cap};
}

// spy_symbol and sector_etfs are optional; struct defaults are kept when absent.
std::expected<MacroConfig, std::string> ParseMacro(const toml::table& root) {
  auto section = GetSection(root, "macro");
  if (not section) {
    return std::unexpected(section.error());
  }
  const toml::table& m = **section;
  auto penalty = GetDouble(m, "macro", "counter_trend_penalty");
  auto tailwind = GetDouble(m, "macro", "sector_tailwind_bonus");
  if (not penalty) {
    return std::unexpected(penalty.error());
  }
  if (not tailwind) {
    return std::unexpected(tailwind.error());
  }
  MacroConfig config;
  config.counter_trend_penalty = *penalty;
  config.sector_tailwind_bonus = *tailwind;
  if (auto spy = m["spy_symbol"].value<std::string>()) {
    config.spy_symbol = *spy;
  }
  if (const toml::array* etfs = m["sector_etfs"].as_array()) {
    std::vector<std::string> parsed;
    for (const toml::node& entry : *etfs) {
      auto sym = entry.value<std::string>();
      if (not sym) {
        return std::unexpected("[macro] sector_etfs must be an array of strings");
      }
      parsed.push_back(*sym);
    }
    config.sector_etfs = std::move(parsed);
  }
  return config;
}

std::expected<LevelsConfig, std::string> ParseLevels(const toml::table& root) {
  auto section = GetSection(root, "levels");
  if (not section) {
    return std::unexpected(section.error());
  }
  const toml::table& l = **section;
  auto stop = GetDouble(l, "levels", "stop_atr_mult");
  auto entry = GetDouble(l, "levels", "entry_zone_atr_mult");
  auto fallback = GetDouble(l, "levels", "fallback_rr");
  if (not stop) {
    return std::unexpected(stop.error());
  }
  if (not entry) {
    return std::unexpected(entry.error());
  }
  if (not fallback) {
    return std::unexpected(fallback.error());
  }
  return LevelsConfig{
      .stop_atr_mult = *stop, .entry_zone_atr_mult = *entry, .fallback_rr = *fallback};
}

// The entire [agent] section and each of its keys are optional; absent keys
// keep the AgentConfig struct defaults.
std::expected<AgentConfig, std::string> ParseAgent(const toml::table& root) {
  AgentConfig config;
  const toml::node* node = root.get("agent");
  if (node == nullptr) {
    return config;
  }
  const toml::table* section = node->as_table();
  if (section == nullptr) {
    return std::unexpected("[agent] is not a table");
  }
  if (auto v = (*section)["sidecar_command"].value<std::string>()) {
    config.sidecar_command = *v;
  }
  if (auto v = (*section)["uds_path"].value<std::string>()) {
    config.uds_path = *v;
  }
  if (auto v = (*section)["core_uds_path"].value<std::string>()) {
    config.core_uds_path = *v;
  }
  if (auto v = (*section)["model"].value<std::string>()) {
    config.model = *v;
  }
  if (auto v = (*section)["allow_tools"].value<bool>()) {
    config.allow_tools = *v;
  }
  return config;
}

template <typename T>
std::expected<void, std::string> CheckPositive(std::string_view key, T value) {
  if (value > 0) {
    return {};
  }
  return std::unexpected(fmt::format("{} ({}) must be positive", key, value));
}

template <typename T>
std::expected<void, std::string> CheckNonNegative(std::string_view key, T value) {
  if (value >= 0) {
    return {};
  }
  return std::unexpected(fmt::format("{} ({}) must be non-negative", key, value));
}

std::expected<void, std::string> ValidateLevels(const LevelsConfig& levels) {
  if (auto check = CheckPositive("levels.stop_atr_mult", levels.stop_atr_mult); not check) {
    return check;
  }
  if (auto check = CheckNonNegative("levels.entry_zone_atr_mult", levels.entry_zone_atr_mult);
      not check) {
    return check;
  }
  if (levels.stop_atr_mult <= levels.entry_zone_atr_mult) {
    return std::unexpected(
        fmt::format("levels.stop_atr_mult ({}) must exceed levels.entry_zone_atr_mult ({})",
                    levels.stop_atr_mult, levels.entry_zone_atr_mult));
  }
  return CheckPositive("levels.fallback_rr", levels.fallback_rr);
}

std::expected<void, std::string> ValidateWeights(const WeightsConfig& weights) {
  const std::array<std::pair<std::string_view, double>, 9> fields{{
      {"weights.sma_cross_20_50", weights.sma_cross_20_50},
      {"weights.sma_cross_50_200", weights.sma_cross_50_200},
      {"weights.rsi_reversal", weights.rsi_reversal},
      {"weights.macd_cross", weights.macd_cross},
      {"weights.volume_anomaly", weights.volume_anomaly},
      {"weights.sr_breakout", weights.sr_breakout},
      {"weights.sr_bounce", weights.sr_bounce},
      {"weights.agreement_bonus_per_signal", weights.agreement_bonus_per_signal},
      {"weights.agreement_bonus_cap", weights.agreement_bonus_cap},
  }};
  for (const auto& [key, value] : fields) {
    if (auto check = CheckNonNegative(key, value); not check) {
      return check;
    }
  }
  return {};
}

std::expected<void, std::string> ValidateUniverse(const data::UniverseConfig& universe) {
  if (auto check = CheckPositive("universe.top_n", universe.top_n); not check) {
    return check;
  }
  if (auto check = CheckPositive("universe.min_price", universe.min_price); not check) {
    return check;
  }
  if (auto check = CheckPositive("universe.min_avg_dollar_volume", universe.min_avg_dollar_volume);
      not check) {
    return check;
  }
  return CheckPositive("universe.min_history_bars", universe.min_history_bars);
}

std::expected<void, std::string> ValidateScreen(const ScreenConfig& screen) {
  return CheckPositive("screen.promote_top_n", screen.promote_top_n);
}

std::expected<void, std::string> ValidateMacro(const MacroConfig& macro) {
  if (macro.counter_trend_penalty < 0.0 or macro.counter_trend_penalty > 1.0) {
    return std::unexpected(fmt::format("macro.counter_trend_penalty ({}) must be within [0, 1]",
                                       macro.counter_trend_penalty));
  }
  return CheckNonNegative("macro.sector_tailwind_bonus", macro.sector_tailwind_bonus);
}

std::expected<void, std::string> ValidateConfig(const Config& config) {
  if (auto check = ValidateLevels(config.levels); not check) {
    return check;
  }
  if (auto check = ValidateWeights(config.weights); not check) {
    return check;
  }
  if (auto check = ValidateUniverse(config.universe); not check) {
    return check;
  }
  if (auto check = ValidateScreen(config.screen); not check) {
    return check;
  }
  return ValidateMacro(config.macro);
}

std::uint64_t Fnv1a64(std::string_view data) {
  std::uint64_t hash = 0xcbf29ce484222325ULL;
  for (const unsigned char byte : data) {
    hash ^= static_cast<std::uint64_t>(byte);
    hash *= 0x100000001b3ULL;
  }
  return hash;
}

}  // namespace

std::expected<Config, std::string> LoadConfig(const std::filesystem::path& toml_path) {
  toml::table root;
  try {
    root = toml::parse_file(toml_path.string());
  } catch (const toml::parse_error& err) {
    return std::unexpected(
        fmt::format("failed to parse {}: {}", toml_path.string(), std::string(err.description())));
  }

  Config config;

  auto provider = ParseProvider(root);
  if (not provider) {
    return std::unexpected(provider.error());
  }
  config.provider_name = *std::move(provider);

  auto universe = ParseUniverse(root);
  if (not universe) {
    return std::unexpected(universe.error());
  }
  config.universe = *universe;

  auto screen = ParseScreen(root);
  if (not screen) {
    return std::unexpected(screen.error());
  }
  config.screen = *screen;

  auto weights = ParseWeights(root);
  if (not weights) {
    return std::unexpected(weights.error());
  }
  config.weights = *weights;

  auto macro = ParseMacro(root);
  if (not macro) {
    return std::unexpected(macro.error());
  }
  config.macro = *std::move(macro);

  auto levels = ParseLevels(root);
  if (not levels) {
    return std::unexpected(levels.error());
  }
  config.levels = *levels;

  auto agent = ParseAgent(root);
  if (not agent) {
    return std::unexpected(agent.error());
  }
  config.agent = *std::move(agent);

  auto validation = ValidateConfig(config);
  if (not validation) {
    return std::unexpected(validation.error());
  }

  return config;
}

std::string ConfigHash(const Config& config) {
  std::string canonical;
  const auto add_num = [&canonical](std::string_view key, double value) {
    canonical += fmt::format("{}={:.17g}|", key, value);
  };
  const auto add_str = [&canonical](std::string_view key, std::string_view value) {
    canonical += fmt::format("{}={}|", key, value);
  };

  add_str("provider", config.provider_name);

  add_num("universe.top_n", config.universe.top_n);
  add_num("universe.min_price", config.universe.min_price);
  add_num("universe.min_avg_dollar_volume", config.universe.min_avg_dollar_volume);
  add_num("universe.min_history_bars", config.universe.min_history_bars);

  add_num("screen.promote_top_n", config.screen.promote_top_n);

  add_num("weights.sma_cross_20_50", config.weights.sma_cross_20_50);
  add_num("weights.sma_cross_50_200", config.weights.sma_cross_50_200);
  add_num("weights.rsi_reversal", config.weights.rsi_reversal);
  add_num("weights.macd_cross", config.weights.macd_cross);
  add_num("weights.volume_anomaly", config.weights.volume_anomaly);
  add_num("weights.sr_breakout", config.weights.sr_breakout);
  add_num("weights.sr_bounce", config.weights.sr_bounce);
  add_num("weights.agreement_bonus_per_signal", config.weights.agreement_bonus_per_signal);
  add_num("weights.agreement_bonus_cap", config.weights.agreement_bonus_cap);

  add_num("macro.counter_trend_penalty", config.macro.counter_trend_penalty);
  add_num("macro.sector_tailwind_bonus", config.macro.sector_tailwind_bonus);
  add_str("macro.spy_symbol", config.macro.spy_symbol);
  canonical += "macro.sector_etfs=";
  for (const std::string& etf : config.macro.sector_etfs) {
    canonical += etf;
    canonical += ',';
  }
  canonical += '|';

  add_num("levels.stop_atr_mult", config.levels.stop_atr_mult);
  add_num("levels.entry_zone_atr_mult", config.levels.entry_zone_atr_mult);
  add_num("levels.fallback_rr", config.levels.fallback_rr);

  add_str("agent.sidecar_command", config.agent.sidecar_command);
  add_str("agent.uds_path", config.agent.uds_path);
  add_str("agent.core_uds_path", config.agent.core_uds_path);
  add_str("agent.model", config.agent.model);
  add_str("agent.allow_tools", config.agent.allow_tools ? "true" : "false");

  return fmt::format("{:016x}", Fnv1a64(canonical));
}

}  // namespace onyx
