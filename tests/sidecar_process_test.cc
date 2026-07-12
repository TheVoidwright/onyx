#include "onyx/agent/sidecar_process.h"

#include <filesystem>
#include <memory>
#include <string>

#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include "onyx/v1/agent.grpc.pb.h"

namespace onyx::agent {
namespace {

class PingOnlyAgentService final : public onyx::v1::AgentService::Service {
 public:
  grpc::Status Ping(grpc::ServerContext* /*context*/, const onyx::v1::PingRequest* /*request*/,
                    onyx::v1::PingResponse* response) override {
    response->set_version("test");
    response->set_model("fake");
    return grpc::Status::OK;
  }
};

TEST(SidecarProcessTest, ReusesAlreadyRunningSidecarWithoutSpawning) {
  const std::string uds_path =
      (std::filesystem::path(::testing::TempDir()) / "onyx_sidecar_ready.sock").string();
  std::filesystem::remove(uds_path);

  PingOnlyAgentService service;
  grpc::ServerBuilder builder;
  builder.AddListeningPort("unix:" + uds_path, grpc::InsecureServerCredentials());
  builder.RegisterService(&service);
  std::unique_ptr<grpc::Server> server = builder.BuildAndStart();
  ASSERT_NE(server, nullptr);

  {
    SidecarProcess sidecar;
    // The command would fail to exec, proving the fast Ping path returned
    // before any spawn happened. The destructor must also be a no-op since no
    // child was spawned.
    const auto result = sidecar.EnsureStarted("/nonexistent/onyx-sidecar-binary", uds_path,
                                              ".onyx-core.sock", "claude-opus-4-8");
    EXPECT_TRUE(result.has_value()) << result.error();
  }

  server->Shutdown();
  server->Wait();
  std::filesystem::remove(uds_path);
}

TEST(SidecarProcessTest, EmptyCommandFailsWhenNoSidecarRunning) {
  const std::string uds_path =
      (std::filesystem::path(::testing::TempDir()) / "onyx_sidecar_absent.sock").string();
  std::filesystem::remove(uds_path);

  SidecarProcess sidecar;
  const auto result = sidecar.EnsureStarted("   ", uds_path, ".onyx-core.sock", "claude-opus-4-8");
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("empty"), std::string::npos);
}

}  // namespace
}  // namespace onyx::agent
