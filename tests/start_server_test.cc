#include <filesystem>
#include <memory>
#include <string>

#include "ipc/onyx_service.h"
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/v1/onyx.grpc.pb.h"

namespace onyx::ipc {
namespace {

TEST(StartServerTest, StartsServesAndStopsCleanly) {
  const std::filesystem::path db_path =
      std::filesystem::path(::testing::TempDir()) / "onyx_start_server_test.db";
  std::filesystem::remove(db_path);
  const std::string uds_path =
      (std::filesystem::path(::testing::TempDir()) / "onyx_start_server.sock").string();
  std::filesystem::remove(uds_path);

  std::expected<Store, std::string> store = Store::Open(db_path);
  ASSERT_TRUE(store.has_value()) << store.error();
  const Config config{};

  {
    std::expected<ServerHandle, std::string> handle = StartServer(*store, config, uds_path);
    ASSERT_TRUE(handle.has_value()) << handle.error();

    auto channel = grpc::CreateChannel("unix:" + uds_path, grpc::InsecureChannelCredentials());
    auto stub = onyx::v1::OnyxService::NewStub(channel);

    grpc::ClientContext context;
    onyx::v1::ListRunsRequest request;
    onyx::v1::ListRunsResponse response;
    const grpc::Status status = stub->ListRuns(&context, request, &response);
    ASSERT_TRUE(status.ok()) << status.error_message();
    EXPECT_EQ(response.runs_size(), 0);
    // handle destructs here, shutting the server down.
  }

  std::filesystem::remove(db_path);
  std::filesystem::remove(uds_path);
}

}  // namespace
}  // namespace onyx::ipc
