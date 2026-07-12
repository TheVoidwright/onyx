#include "onyx/pipeline/stage2_sentiment.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

#include "onyx/llm/json_validation.h"

namespace onyx::pipeline {
namespace {

constexpr std::string_view kSchemaHint =
    R"({"polarity": "number, -1..1", "confidence": "number, 0..1", )"
    R"("catalysts": "array of strings", "summary": "string"})";

struct ValidatedSentiment {
  double polarity;
  double confidence;
  std::vector<std::string> catalysts;
};

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream file(path);
  if (not file) {
    throw std::runtime_error(fmt::format("failed to open prompt template: {}", path.string()));
  }
  std::stringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

void ReplaceAll(std::string& text, std::string_view placeholder, std::string_view value) {
  size_t pos = 0;
  while ((pos = text.find(placeholder, pos)) != std::string::npos) {
    text.replace(pos, placeholder.size(), value);
    pos += value.size();
  }
}

std::string FormatIsoDate(int64_t published_ts_ms) {
  const auto time_point =
      std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(published_ts_ms));
  const Date date{std::chrono::floor<std::chrono::days>(time_point)};
  return ToIso(date);
}

std::string RenderNewsItems(const std::vector<NewsItem>& news) {
  if (news.empty()) {
    return "NO RECENT NEWS";
  }
  std::string lines;
  for (const auto& item : news) {
    if (not lines.empty()) {
      lines += "\n";
    }
    lines += fmt::format("- [{}, {}] {} — {}", item.source, FormatIsoDate(item.published_ts_ms),
                         item.title, item.description);
  }
  return lines;
}

std::string RenderPrompt(const std::string& template_text, const std::string& symbol,
                         Direction direction, const std::string& promoting_signal,
                         const std::vector<NewsItem>& news) {
  std::string rendered = template_text;
  ReplaceAll(rendered, "{{SYMBOL}}", symbol);
  ReplaceAll(rendered, "{{DIRECTION}}", ToString(direction));
  ReplaceAll(rendered, "{{PROMOTING_SIGNAL}}", promoting_signal);
  ReplaceAll(rendered, "{{NEWS_ITEMS}}", RenderNewsItems(news));
  return rendered;
}

std::vector<NewsItem> SelectRecentNews(std::vector<NewsItem> news, int max_items) {
  std::ranges::sort(news, std::ranges::greater{}, &NewsItem::published_ts_ms);
  if (news.size() > static_cast<size_t>(max_items)) {
    news.resize(static_cast<size_t>(max_items));
  }
  return news;
}

std::expected<ValidatedSentiment, std::string> ValidateResponse(const nlohmann::json& body) {
  auto polarity = llm::RequireNumber(body, "polarity", -1.0, 1.0);
  if (not polarity.has_value()) {
    return std::unexpected(polarity.error());
  }
  auto confidence = llm::RequireNumber(body, "confidence", 0.0, 1.0);
  if (not confidence.has_value()) {
    return std::unexpected(confidence.error());
  }
  auto catalysts = llm::RequireStringArray(body, "catalysts");
  if (not catalysts.has_value()) {
    return std::unexpected(catalysts.error());
  }
  auto summary = llm::RequireString(body, "summary");
  if (not summary.has_value()) {
    return std::unexpected(summary.error());
  }
  return ValidatedSentiment{
      .polarity = *polarity, .confidence = *confidence, .catalysts = *catalysts};
}

Alignment ComputeAlignment(double polarity, double confidence, Direction direction) {
  if (confidence < 0.3 or std::abs(polarity) < 0.2) {
    return Alignment::kMixed;
  }
  const bool bullish = polarity > 0.0;
  const bool long_direction = direction == Direction::kLong;
  return bullish == long_direction ? Alignment::kAligned : Alignment::kOpposed;
}

}  // namespace

Stage2Result RunStage2(Store& store, MarketDataProvider& provider, LlmClient& llm, int64_t run_id,
                       Date as_of, const Stage2Config& config,
                       const std::filesystem::path& prompt_template_path) {
  const std::string template_text = ReadFile(prompt_template_path);

  std::unordered_map<std::string, const Candidate*> candidates_by_symbol;
  const std::vector<Candidate> candidates = store.GetCandidates(run_id);
  for (const auto& candidate : candidates) {
    candidates_by_symbol.emplace(candidate.symbol, &candidate);
  }

  const Date since{std::chrono::sys_days{as_of} - std::chrono::days{config.news_lookback_days}};

  Stage2Result result;
  for (const std::string& symbol : store.CandidateSymbolsWithoutSentiment(run_id)) {
    ++result.processed;

    const auto candidate_it = candidates_by_symbol.find(symbol);
    assert(candidate_it != candidates_by_symbol.end());
    const Candidate& candidate = *candidate_it->second;

    std::vector<NewsItem> news;
    auto news_result = provider.FetchNews(symbol, DateRange{.start = since, .end = as_of});
    if (news_result.has_value()) {
      news = std::move(*news_result);
    } else {
      std::cerr << "stage2: FetchNews(" << symbol << ") failed: " << news_result.error().message
                << " - continuing with no news\n";
    }
    news = SelectRecentNews(std::move(news), config.max_news_items);

    PromptRequest request;
    request.prompt =
        RenderPrompt(template_text, symbol, candidate.direction, candidate.promoting_signal, news);
    request.expected_schema_hint = std::string(kSchemaHint);

    SentimentRecord record;
    record.run_id = run_id;
    record.symbol = symbol;

    std::string last_error;
    bool succeeded = false;
    for (int attempt = 0; attempt < config.llm_attempts and not succeeded; ++attempt) {
      auto response = llm.Complete(request);
      if (not response.has_value()) {
        last_error = response.error().message;
        continue;
      }
      auto validated = ValidateResponse(*response);
      if (not validated.has_value()) {
        last_error = validated.error();
        continue;
      }
      record.polarity = validated->polarity;
      record.confidence = validated->confidence;
      record.catalysts = validated->catalysts;
      record.alignment = ComputeAlignment(record.polarity, record.confidence, candidate.direction);
      record.raw_response = response->dump();
      succeeded = true;
    }

    if (succeeded) {
      ++result.succeeded;
    } else {
      record.polarity = 0.0;
      record.confidence = 0.0;
      record.catalysts.clear();
      record.alignment = Alignment::kUnavailable;
      record.raw_response = last_error;
      ++result.unavailable;
    }

    store.InsertSentiment(record);
  }

  return result;
}

}  // namespace onyx::pipeline
