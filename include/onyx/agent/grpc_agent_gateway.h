#pragma once

#include <chrono>
#include <expected>
#include <memory>
#include <string>

#include "onyx/pipeline/agent_gateway.h"
#include "onyx/v1/agent.grpc.pb.h"

namespace onyx::agent {

// AgentGateway implementation over a gRPC stub bound to the sidecar's Unix
// domain socket. Maps the domain request/result structs to and from proto and
// applies per-RPC deadlines. Responses are re-validated at this boundary
// (external input): sentiment polarity/confidence ranges here, Stage-3
// structural checks in the caller.
class GrpcAgentGateway final : public pipeline::AgentGateway {
 public:
  explicit GrpcAgentGateway(const std::string& uds_path,
                            std::chrono::seconds sentiment_deadline = std::chrono::seconds(180),
                            std::chrono::seconds advise_deadline = std::chrono::seconds(600),
                            std::chrono::seconds postmortem_deadline = std::chrono::seconds(900),
                            std::chrono::seconds audit_deadline = std::chrono::seconds(900));

  std::expected<pipeline::SentimentResultData, std::string> AnalyzeSentiment(
      const pipeline::SentimentRequestData& request) override;

  std::expected<pipeline::AdviseResultData, std::string> Advise(
      const pipeline::AdviseRequestData& request) override;

  std::expected<pipeline::PostMortemResultData, std::string> RunPostMortem(
      const pipeline::PostMortemRequestData& request) override;

  std::expected<pipeline::AuditResultData, std::string> AuditData(
      const pipeline::AuditRequestData& request) override;

 private:
  std::unique_ptr<onyx::v1::AgentService::Stub> stub_;
  std::chrono::seconds sentiment_deadline_;
  std::chrono::seconds advise_deadline_;
  std::chrono::seconds postmortem_deadline_;
  std::chrono::seconds audit_deadline_;
};

}  // namespace onyx::agent
