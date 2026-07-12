#pragma once

#include <expected>
#include <string>

#include <nlohmann/json.hpp>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/quant/signals.h"

namespace onyx::pipeline {

// On-demand quant analysis for a single symbol, independent of whether it
// survives the Stage-1 screen. Returns a JSON object shaped:
//   {symbol, as_of, indicators, signals, levels (or null), macro, zones}
// Errors if the store has no bars for symbol at all.
std::expected<nlohmann::json, std::string> AnalyzeSymbol(
    Store& store, const Config& config, const std::string& symbol, Date as_of,
    const quant::SignalConfig& signal_config = {});

}  // namespace onyx::pipeline
