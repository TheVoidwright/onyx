#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "onyx/domain/analysis.h"
#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"
#include "onyx/domain/pipeline.h"

// Domain-typed interface to the Python Agent SDK sidecar (see
// proto/onyx/v1/agent.proto). onyx_core depends only on this header; the gRPC
// implementation that maps these structs to/from proto lives in the
// ipc/agent layer. Prompt rendering, model selection, tool use, retries, and
// JSON extraction are sidecar concerns - the core sends structured data and
// re-validates the structured response at the gRPC boundary.
namespace onyx::pipeline {

// One news item as sent to the sidecar. Mirrors proto NewsItem: published_at
// is a formatted ISO date, publisher/summary map from the domain NewsItem's
// source/description.
struct NewsItemData {
  std::string title;
  std::string publisher;
  std::string published_at;
  std::string url;
  std::string summary;
};

struct SentimentRequestData {
  int64_t run_id;
  Date as_of;
  std::string symbol;
  Direction direction;
  std::string promoting_signal;
  std::vector<NewsItemData> news_items;
};

struct SentimentResultData {
  double polarity;
  double confidence;
  std::vector<std::string> catalysts;
  std::string summary;
};

// A candidate paired with its sentiment (absent when Stage 2 produced no
// usable sentiment for the symbol), as sent to the advisor.
struct AdviseCandidateData {
  Candidate candidate;
  std::optional<SentimentRecord> sentiment;
};

struct AdviseRequestData {
  int64_t run_id;
  Date as_of;
  std::vector<AdviseCandidateData> candidates;
  MacroContext macro;
  int min_picks;
  int max_picks;
  // When false the advisor runs prompt-only (no market-data tool calls);
  // walk-forward evaluation must never let the agent fetch live data.
  bool allow_tools;
};

struct PickData {
  std::string symbol;
  int rank;
  std::string narrative_md;
  std::vector<std::string> flags;
};

struct AdviseResultData {
  std::vector<PickData> picks;
  std::string market_note;
};

// One resolved-outcome lesson, as sent back from the post-mortem agent.
struct LessonData {
  std::string category;
  std::string finding;
  std::vector<std::string> evidence;
  double confidence;
};

struct PostMortemRequestData {
  // Unset reviews all resolved outcomes; set restricts the review to a
  // single run.
  std::optional<int64_t> run_id;
  Date as_of;
};

struct PostMortemResultData {
  std::string report_md;
  std::vector<LessonData> lessons;
};

// One stored-vs-Massive discrepancy, as sent back from the audit agent.
// severity is one of "info", "warning", "error".
struct AuditFindingData {
  std::string symbol;
  std::string kind;
  std::string detail;
  std::string severity;
};

struct AuditRequestData {
  // Empty means: audit a sidecar-chosen sample of the stored universe.
  std::vector<std::string> symbols;
  Date from;
  Date to;
};

struct AuditResultData {
  std::vector<AuditFindingData> findings;
  std::string summary_md;
};

class AgentGateway {
 public:
  virtual ~AgentGateway() = default;

  virtual std::expected<SentimentResultData, std::string> AnalyzeSentiment(
      const SentimentRequestData& request) = 0;

  virtual std::expected<AdviseResultData, std::string> Advise(const AdviseRequestData& request) = 0;

  virtual std::expected<PostMortemResultData, std::string> RunPostMortem(
      const PostMortemRequestData& request) = 0;

  virtual std::expected<AuditResultData, std::string> AuditData(
      const AuditRequestData& request) = 0;
};

}  // namespace onyx::pipeline
