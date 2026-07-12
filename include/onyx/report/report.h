#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>

#include "onyx/data/store.h"
#include "onyx/domain/analysis.h"

namespace onyx::report {

// Renders the weekly markdown report for run_id into output_dir, using only
// data already persisted in the store (candidates, sentiment, advisories)
// plus the given macro context - no LLM calls happen here.
//
// Filename: onyx_report_<as_of ISO>_run<run_id>.md
//
// Advisories are rendered as Picks, ordered by final_rank, except the
// reserved symbol "_MARKET_" (see onyx::pipeline::RunStage3), which is
// rendered as the market_note in the Market Context section instead.
std::expected<std::filesystem::path, std::string> WriteMarkdownReport(
    Store& store, int64_t run_id, const MacroContext& macro,
    const std::filesystem::path& output_dir);

}  // namespace onyx::report
