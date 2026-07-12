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

// A persisted walk-forward outcome joined with its candidate's promoting
// signal, symbol, run id, and run as-of date.
struct Outcome {
  int64_t candidate_id;
  std::string result;
  double max_favorable;
  double max_adverse;
  int days_held;
  std::string promoting_signal;
  std::string symbol;
  int64_t run_id;
  Date run_as_of;
};

// A candidate still eligible for outcome evaluation, paired with its run's
// as_of date (the anchor for the strictly-forward bar read).
struct OpenCandidate {
  Candidate candidate;
  Date run_as_of;
};

// One agent tool invocation recorded by the sidecar's PostToolUse hook,
// mirroring proto.ProvenanceRecord (see proto/onyx/v1/onyx.proto).
struct ProvenanceRow {
  int64_t run_id;
  std::string stage;
  std::string tool_name;
  std::string args_json;
  std::string result_digest;
  std::string result_json;
  std::string created_at;
};

}  // namespace onyx
