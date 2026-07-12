#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

#include <nlohmann/json_fwd.hpp>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/v1/onyx.grpc.pb.h"

namespace grpc {
class Server;
}  // namespace grpc

namespace onyx::ipc {

class OnyxServiceImpl;

// RAII handle for a running OnyxService gRPC server. Shuts the server down on
// destruction; the caller's Store and Config must outlive it.
class ServerHandle {
 public:
  ServerHandle(std::unique_ptr<OnyxServiceImpl> service, std::unique_ptr<grpc::Server> server);
  ~ServerHandle();

  ServerHandle(ServerHandle&&) noexcept;
  ServerHandle& operator=(ServerHandle&&) noexcept;
  ServerHandle(const ServerHandle&) = delete;
  ServerHandle& operator=(const ServerHandle&) = delete;

 private:
  std::unique_ptr<OnyxServiceImpl> service_;
  std::unique_ptr<grpc::Server> server_;
};

// Starts OnyxService (see proto/onyx/v1/onyx.proto) over a Unix domain socket
// at uds_path, bound to the caller's store and config, and returns without
// blocking. The returned handle keeps the server running until it is
// destroyed. Returns an error if the server fails to bind. store and config
// must outlive the handle.
std::expected<ServerHandle, std::string> StartServer(Store& store, const Config& config,
                                                     const std::string& uds_path);

// Serves OnyxService over a Unix domain socket at uds_path. Blocks until
// SIGINT/SIGTERM requests a clean shutdown. Returns an error if the config or
// store cannot be opened, or the server fails to bind.
std::expected<void, std::string> RunServer(const std::string& uds_path,
                                           const std::filesystem::path& db_path,
                                           const std::filesystem::path& config_path);

class OnyxServiceImpl final : public onyx::v1::OnyxService::Service {
 public:
  OnyxServiceImpl(Store& store, const Config& config) : store_(store), config_(config) {}

  grpc::Status ListRuns(grpc::ServerContext* context, const onyx::v1::ListRunsRequest* request,
                        onyx::v1::ListRunsResponse* response) override;

  grpc::Status GetCandidates(grpc::ServerContext* context,
                             const onyx::v1::GetCandidatesRequest* request,
                             onyx::v1::GetCandidatesResponse* response) override;

  grpc::Status GetReport(grpc::ServerContext* context, const onyx::v1::GetReportRequest* request,
                         onyx::v1::Report* response) override;

  grpc::Status AnalyzeSymbol(grpc::ServerContext* context,
                             const onyx::v1::AnalyzeSymbolRequest* request,
                             onyx::v1::SymbolAnalysis* response) override;

  grpc::Status GetOutcomes(grpc::ServerContext* context,
                           const onyx::v1::GetOutcomesRequest* request,
                           onyx::v1::GetOutcomesResponse* response) override;

  grpc::Status RecordProvenance(grpc::ServerContext* context,
                                const onyx::v1::RecordProvenanceRequest* request,
                                onyx::v1::RecordProvenanceResponse* response) override;

 private:
  static void FillSymbolAnalysis(const nlohmann::json& analysis, onyx::v1::SymbolAnalysis& out);

  std::mutex store_mutex_;
  Store& store_;
  const Config& config_;
};

}  // namespace onyx::ipc
