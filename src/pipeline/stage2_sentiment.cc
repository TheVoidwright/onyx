#include "onyx/pipeline/stage2_sentiment.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "onyx/domain/date.h"

namespace onyx::pipeline {
namespace {

std::string FormatIsoDate(int64_t published_ts_ms) {
  const auto time_point =
      std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(published_ts_ms));
  const Date date{std::chrono::floor<std::chrono::days>(time_point)};
  return ToIso(date);
}

std::vector<NewsItem> SelectRecentNews(std::vector<NewsItem> news, int max_items) {
  std::ranges::sort(news, std::ranges::greater{}, &NewsItem::published_ts_ms);
  if (news.size() > static_cast<std::size_t>(max_items)) {
    news.resize(static_cast<std::size_t>(max_items));
  }
  return news;
}

std::vector<NewsItemData> ToNewsItemData(const std::vector<NewsItem>& news) {
  std::vector<NewsItemData> items;
  items.reserve(news.size());
  for (const NewsItem& item : news) {
    items.push_back(NewsItemData{.title = item.title,
                                 .publisher = item.source,
                                 .published_at = FormatIsoDate(item.published_ts_ms),
                                 .url = item.url,
                                 .summary = item.description});
  }
  return items;
}

Alignment ComputeAlignment(double polarity, double confidence, Direction direction) {
  if (confidence < 0.3 or std::abs(polarity) < 0.2) {
    return Alignment::kMixed;
  }
  const bool bullish = polarity > 0.0;
  const bool long_direction = direction == Direction::kLong;
  return bullish == long_direction ? Alignment::kAligned : Alignment::kOpposed;
}

std::string BuildRawResponse(const SentimentResultData& result) {
  const nlohmann::json body{
      {"polarity", result.polarity},
      {"confidence", result.confidence},
      {"catalysts", result.catalysts},
      {"summary", result.summary},
  };
  return body.dump();
}

}  // namespace

Stage2Result RunStage2(Store& store, MarketDataProvider& provider, AgentGateway& agent,
                       int64_t run_id, Date as_of, const Stage2Config& config) {
  std::unordered_map<std::string, const Candidate*> candidates_by_symbol;
  const std::vector<Candidate> candidates = store.GetCandidates(run_id);
  for (const Candidate& candidate : candidates) {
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

    const SentimentRequestData request{.run_id = run_id,
                                       .as_of = as_of,
                                       .symbol = symbol,
                                       .direction = candidate.direction,
                                       .promoting_signal = candidate.promoting_signal,
                                       .news_items = ToNewsItemData(news)};

    SentimentRecord record;
    record.run_id = run_id;
    record.symbol = symbol;

    std::expected<SentimentResultData, std::string> response = agent.AnalyzeSentiment(request);
    if (response.has_value()) {
      record.polarity = response->polarity;
      record.confidence = response->confidence;
      record.catalysts = response->catalysts;
      record.alignment = ComputeAlignment(record.polarity, record.confidence, candidate.direction);
      record.raw_response = BuildRawResponse(*response);
      ++result.succeeded;
    } else {
      record.polarity = 0.0;
      record.confidence = 0.0;
      record.catalysts.clear();
      record.alignment = Alignment::kUnavailable;
      record.raw_response = response.error();
      ++result.unavailable;
    }

    store.InsertSentiment(record);
  }

  return result;
}

}  // namespace onyx::pipeline
