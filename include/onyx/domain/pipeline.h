#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "onyx/domain/analysis.h"
#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"

namespace onyx {

struct Run {
  int64_t run_id;
  std::string kind;
  Date as_of;
  std::string config_hash;
  std::string code_version;
  std::string started_at;
};

struct Candidate {
  int64_t id;
  int64_t run_id;
  std::string symbol;
  int rank;
  double score;
  Direction direction;
  Levels levels;
  std::vector<Signal> signals;
  std::string promoting_signal;
  std::string status;
};

struct SentimentRecord {
  int64_t run_id;
  std::string symbol;
  double polarity;
  double confidence;
  std::vector<std::string> catalysts;
  Alignment alignment;
  std::string raw_response;
};

struct Advisory {
  int64_t run_id;
  std::string symbol;
  int final_rank;
  std::string narrative_md;
  std::string flags_json;
};

}  // namespace onyx
