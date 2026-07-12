#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <vector>

#include "onyx/pipeline/agent_gateway.h"

namespace onyx::pipeline {

// Scripts one response per call, in call order, and records every request for
// inspection. Exhausting the scripted responses yields an error, mirroring a
// sidecar failure.
class FakeAgentGateway : public AgentGateway {
 public:
  std::vector<std::expected<SentimentResultData, std::string>> sentiment_responses;
  std::vector<std::expected<AdviseResultData, std::string>> advise_responses;
  std::vector<std::expected<PostMortemResultData, std::string>> postmortem_responses;
  std::vector<std::expected<AuditResultData, std::string>> audit_responses;
  std::vector<SentimentRequestData> sentiment_requests;
  std::vector<AdviseRequestData> advise_requests;
  std::vector<PostMortemRequestData> postmortem_requests;
  std::vector<AuditRequestData> audit_requests;

  std::expected<SentimentResultData, std::string> AnalyzeSentiment(
      const SentimentRequestData& request) override {
    sentiment_requests.push_back(request);
    if (sentiment_index_ >= sentiment_responses.size()) {
      return std::unexpected("FakeAgentGateway: no more sentiment responses");
    }
    return sentiment_responses[sentiment_index_++];
  }

  std::expected<AdviseResultData, std::string> Advise(const AdviseRequestData& request) override {
    advise_requests.push_back(request);
    if (advise_index_ >= advise_responses.size()) {
      return std::unexpected("FakeAgentGateway: no more advise responses");
    }
    return advise_responses[advise_index_++];
  }

  std::expected<PostMortemResultData, std::string> RunPostMortem(
      const PostMortemRequestData& request) override {
    postmortem_requests.push_back(request);
    if (postmortem_index_ >= postmortem_responses.size()) {
      return std::unexpected("FakeAgentGateway: no more postmortem responses");
    }
    return postmortem_responses[postmortem_index_++];
  }

  std::expected<AuditResultData, std::string> AuditData(const AuditRequestData& request) override {
    audit_requests.push_back(request);
    if (audit_index_ >= audit_responses.size()) {
      return std::unexpected("FakeAgentGateway: no more audit responses");
    }
    return audit_responses[audit_index_++];
  }

 private:
  std::size_t sentiment_index_ = 0;
  std::size_t advise_index_ = 0;
  std::size_t postmortem_index_ = 0;
  std::size_t audit_index_ = 0;
};

}  // namespace onyx::pipeline
