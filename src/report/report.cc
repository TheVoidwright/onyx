#include "onyx/report/report.h"

#include <algorithm>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/pipeline.h"

namespace onyx::report {
namespace {

constexpr std::string_view kMarketSymbol = "_MARKET_";

std::vector<std::string> DecodeFlags(const std::string& flags_json) {
  std::vector<std::string> flags;
  const nlohmann::json parsed = nlohmann::json::parse(flags_json, nullptr, false);
  if (not parsed.is_array()) {
    return flags;
  }
  for (const auto& flag : parsed) {
    if (flag.is_string()) {
      flags.push_back(flag.get<std::string>());
    }
  }
  return flags;
}

std::string FormatTargets(const std::vector<double>& targets) {
  std::vector<std::string> parts;
  parts.reserve(targets.size());
  for (double target : targets) {
    parts.push_back(fmt::format("{:.2f}", target));
  }
  std::ostringstream out;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) {
      out << " / ";
    }
    out << parts[i];
  }
  return out.str();
}

std::vector<std::pair<std::string, double>> TopSectors(const MacroContext& macro, int n) {
  std::vector<std::pair<std::string, double>> sectors(macro.sector_relative_strength.begin(),
                                                      macro.sector_relative_strength.end());
  std::ranges::sort(sectors, [](const auto& a, const auto& b) { return a.second > b.second; });
  const std::size_t count = std::min(static_cast<std::size_t>(n), sectors.size());
  sectors.resize(count);
  return sectors;
}

std::vector<std::pair<std::string, double>> BottomSectors(const MacroContext& macro, int n) {
  std::vector<std::pair<std::string, double>> sectors(macro.sector_relative_strength.begin(),
                                                      macro.sector_relative_strength.end());
  std::ranges::sort(sectors, [](const auto& a, const auto& b) { return a.second < b.second; });
  const std::size_t count = std::min(static_cast<std::size_t>(n), sectors.size());
  sectors.resize(count);
  return sectors;
}

void WriteMarketContext(std::ostringstream& out, const MacroContext& macro,
                        const Advisory* market_note) {
  out << "## Market Context\n\n";
  out << "- Trend regime: " << macro.trend_regime << "\n";
  out << "- Volatility regime: " << macro.vol_regime << " (realized vol "
      << fmt::format("{:.2f}", macro.realized_vol_pct) << "%)\n";

  if (market_note != nullptr) {
    out << "- Market note: " << market_note->narrative_md << "\n";
  }

  const std::vector<std::pair<std::string, double>> top = TopSectors(macro, 3);
  if (not top.empty()) {
    out << "- Top sector relative strength: ";
    for (std::size_t i = 0; i < top.size(); ++i) {
      if (i > 0) {
        out << ", ";
      }
      out << top[i].first << " " << fmt::format("{:.2f}", top[i].second);
    }
    out << "\n";
  }

  const std::vector<std::pair<std::string, double>> bottom = BottomSectors(macro, 3);
  if (not bottom.empty()) {
    out << "- Bottom sector relative strength: ";
    for (std::size_t i = 0; i < bottom.size(); ++i) {
      if (i > 0) {
        out << ", ";
      }
      out << bottom[i].first << " " << fmt::format("{:.2f}", bottom[i].second);
    }
    out << "\n";
  }
  out << "\n";
}

void WritePick(std::ostringstream& out, int position, const Advisory& advisory,
               const Candidate& candidate, const SentimentRecord* sentiment) {
  out << "### " << position << ". " << advisory.symbol << " ("
      << (candidate.direction == Direction::kLong ? "LONG" : "SHORT") << ")\n\n";

  out << "| Field | Value |\n";
  out << "|---|---|\n";
  out << "| Entry zone | " << fmt::format("{:.2f}", candidate.levels.entry_low) << " - "
      << fmt::format("{:.2f}", candidate.levels.entry_high) << " |\n";
  out << "| Stop | " << fmt::format("{:.2f}", candidate.levels.stop) << " |\n";
  out << "| Target(s) | " << FormatTargets(candidate.levels.targets) << " |\n";
  out << "| R:R | " << fmt::format("{:.2f}", candidate.levels.risk_reward) << " |\n";
  out << "| Hold window | " << candidate.levels.hold_days_min << "-"
      << candidate.levels.hold_days_max << " sessions |\n";
  out << "| Stage-1 score / rank | " << fmt::format("{:.2f}", candidate.score) << " / "
      << candidate.rank << " |\n";
  if (sentiment != nullptr and sentiment->alignment != Alignment::kUnavailable) {
    out << "| Sentiment | polarity " << fmt::format("{:.2f}", sentiment->polarity)
        << ", confidence " << fmt::format("{:.2f}", sentiment->confidence) << ", alignment "
        << ToString(sentiment->alignment) << " |\n";
  } else {
    out << "| Sentiment | unavailable |\n";
  }
  out << "\n";

  out << advisory.narrative_md << "\n\n";

  for (const std::string& flag : DecodeFlags(advisory.flags_json)) {
    out << "**⚠ " << flag << "**\n\n";
  }
}

}  // namespace

std::expected<std::string, std::string> RenderMarkdownReport(Store& store, int64_t run_id,
                                                             const MacroContext& macro) {
  const std::vector<Run> runs = store.ListRuns(std::numeric_limits<int>::max());
  const auto run_it =
      std::ranges::find_if(runs, [run_id](const Run& run) { return run.run_id == run_id; });
  if (run_it == runs.end()) {
    return std::unexpected(fmt::format("run {} not found", run_id));
  }
  const Run& run = *run_it;

  const std::vector<Candidate> candidates = store.GetCandidates(run_id);
  std::map<std::string, const Candidate*> candidates_by_symbol;
  for (const Candidate& candidate : candidates) {
    candidates_by_symbol[candidate.symbol] = &candidate;
  }

  const std::vector<SentimentRecord> sentiment = store.GetSentiment(run_id);
  std::map<std::string, const SentimentRecord*> sentiment_by_symbol;
  for (const SentimentRecord& record : sentiment) {
    sentiment_by_symbol[record.symbol] = &record;
  }

  const std::vector<Advisory> advisories = store.GetAdvisories(run_id);
  const auto market_it = std::ranges::find_if(
      advisories, [](const Advisory& advisory) { return advisory.symbol == kMarketSymbol; });
  const Advisory* market_note = market_it == advisories.end() ? nullptr : &(*market_it);

  const std::string as_of_iso = ToIso(run.as_of);

  std::ostringstream out;
  out << "# Onyx Weekly Report " << as_of_iso << "\n\n";

  WriteMarketContext(out, macro, market_note);

  out << "## Picks\n\n";
  int position = 0;
  for (const Advisory& advisory : advisories) {
    if (advisory.symbol == kMarketSymbol) {
      continue;
    }
    const auto candidate_it = candidates_by_symbol.find(advisory.symbol);
    if (candidate_it == candidates_by_symbol.end()) {
      continue;
    }
    ++position;
    const auto sentiment_it = sentiment_by_symbol.find(advisory.symbol);
    WritePick(out, position, advisory, *candidate_it->second,
              sentiment_it == sentiment_by_symbol.end() ? nullptr : sentiment_it->second);
  }

  out << "## Method Notes\n\n";
  out << "All levels and scores above are computed directly from Stage-1 quant math (ATR/pivot "
         "levels, composite scoring) and are never generated by the LLM - the LLM only ranks, "
         "explains, and flags conflicts. A **counter_trend** flag means the setup's direction "
         "fights the current macro trend regime; it is penalized in scoring but not discarded. A "
         "\"Sentiment: unavailable\" row means Stage 2 sentiment could not be obtained for that "
         "symbol (e.g. no news fetched or an LLM failure), so the pick rests on its technical "
         "signal alone.\n";

  return out.str();
}

std::expected<std::filesystem::path, std::string> WriteMarkdownReport(
    Store& store, int64_t run_id, const MacroContext& macro,
    const std::filesystem::path& output_dir) {
  const std::expected<std::string, std::string> markdown =
      RenderMarkdownReport(store, run_id, macro);
  if (not markdown.has_value()) {
    return std::unexpected(markdown.error());
  }

  const std::vector<Run> runs = store.ListRuns(std::numeric_limits<int>::max());
  const auto run_it =
      std::ranges::find_if(runs, [run_id](const Run& run) { return run.run_id == run_id; });
  const Run& run = *run_it;
  const std::string as_of_iso = ToIso(run.as_of);

  std::error_code ec;
  std::filesystem::create_directories(output_dir, ec);
  if (ec) {
    return std::unexpected(
        fmt::format("failed to create {}: {}", output_dir.string(), ec.message()));
  }

  std::filesystem::path report_path =
      output_dir / fmt::format("onyx_report_{}_run{}.md", as_of_iso, run_id);
  std::ofstream file(report_path);
  if (not file) {
    return std::unexpected(fmt::format("failed to open {} for writing", report_path.string()));
  }
  file << *markdown;
  if (not file) {
    return std::unexpected(fmt::format("failed to write {}", report_path.string()));
  }

  return report_path;
}

}  // namespace onyx::report
