#include "ipc/onyx_service.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "onyx/core/config.h"
#include "onyx/data/store.h"
#include "onyx/domain/date.h"
#include "onyx/v1/onyx.grpc.pb.h"

namespace onyx::ipc {
namespace {

constexpr int kThreadCount = 8;
constexpr int kIterationsPerThread = 50;

class OnyxServiceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_path_ = std::filesystem::path(::testing::TempDir()) /
               (std::string("onyx_service_test_") +
                ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".db");
    std::filesystem::remove(db_path_);

    std::expected<Store, std::string> store = Store::Open(db_path_);
    ASSERT_TRUE(store.has_value()) << store.error();
    store_ = std::make_unique<Store>(std::move(*store));

    const Date as_of{std::chrono::year{2026}, std::chrono::month{3}, std::chrono::day{1}};
    const int64_t run_id = store_->CreateRun("scan", as_of, "hash123", "v1.0.0");

    Candidate candidate;
    candidate.run_id = run_id;
    candidate.symbol = "NVDA";
    candidate.rank = 1;
    candidate.score = 0.87;
    candidate.direction = Direction::kLong;
    candidate.levels.entry_low = 100.0;
    candidate.levels.entry_high = 102.0;
    candidate.levels.stop = 95.0;
    candidate.levels.targets = {110.0, 120.0};
    candidate.levels.risk_reward = 2.5;
    candidate.levels.hold_days_min = 3;
    candidate.levels.hold_days_max = 5;
    candidate.promoting_signal = "sma_cross_20_50";
    candidate.status = "pending";
    store_->InsertCandidate(candidate);

    Candidate other = candidate;
    other.symbol = "AMD";
    other.rank = 2;
    other.promoting_signal = "rsi_reversal";
    store_->InsertCandidate(other);

    run_id_ = run_id;
  }

  void TearDown() override { std::filesystem::remove(db_path_); }

  std::filesystem::path db_path_;
  std::unique_ptr<Store> store_;
  Config config_;
  int64_t run_id_ = 0;
};

TEST_F(OnyxServiceTest, ConcurrentListRunsAndGetCandidatesSucceed) {
  OnyxServiceImpl service(*store_, config_);

  std::vector<std::thread> threads;
  threads.reserve(kThreadCount);
  for (int i = 0; i < kThreadCount; ++i) {
    threads.emplace_back([&service, run_id = run_id_] {
      for (int iteration = 0; iteration < kIterationsPerThread; ++iteration) {
        grpc::ServerContext list_context;
        onyx::v1::ListRunsRequest list_request;
        onyx::v1::ListRunsResponse list_response;
        EXPECT_TRUE(service.ListRuns(&list_context, &list_request, &list_response).ok());

        grpc::ServerContext candidates_context;
        onyx::v1::GetCandidatesRequest candidates_request;
        candidates_request.set_run_id(run_id);
        onyx::v1::GetCandidatesResponse candidates_response;
        EXPECT_TRUE(
            service.GetCandidates(&candidates_context, &candidates_request, &candidates_response)
                .ok());
      }
    });
  }
  for (std::thread& thread : threads) {
    thread.join();
  }
}

}  // namespace
}  // namespace onyx::ipc
