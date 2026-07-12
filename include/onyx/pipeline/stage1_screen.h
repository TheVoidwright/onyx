#pragma once

#include <cstdint>
#include <expected>
#include <string>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/quant/signals.h"

namespace onyx::pipeline {

struct Stage1Result {
  int64_t run_id;
  int universe_size;
  int screened;
  int candidates;
};

// Stage 1 of the screening funnel: universe selection, indicators/signals,
// macro regime, and composite scoring/ranking, all persisted under a single
// run row keyed by config_hash + code_version for reproducibility.
std::expected<Stage1Result, std::string> RunStage1(Store& store, const Config& config, Date as_of,
                                                   const quant::SignalConfig& signal_config = {});

}  // namespace onyx::pipeline
