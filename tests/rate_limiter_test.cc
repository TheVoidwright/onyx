#include "onyx/data/rate_limiter.h"

#include <chrono>
#include <vector>

#include <gtest/gtest.h>

namespace onyx::data {
namespace {

class FakeClock {
 public:
  [[nodiscard]] std::chrono::steady_clock::time_point Now() const { return now_; }
  void Advance(std::chrono::steady_clock::duration d) { now_ += d; }

 private:
  std::chrono::steady_clock::time_point now_;
};

TEST(TokenBucketTest, AllowsBurstUpToCapacityWithoutSleeping) {
  FakeClock clock;
  int sleep_calls = 0;
  TokenBucket bucket(
      /*capacity_per_minute=*/5, [&clock] { return clock.Now(); },
      [&](std::chrono::steady_clock::duration d) {
        ++sleep_calls;
        clock.Advance(d);
      });

  for (int i = 0; i < 5; ++i) {
    bucket.Acquire();
  }
  EXPECT_EQ(sleep_calls, 0);
}

TEST(TokenBucketTest, BlocksAndAdvancesSimulatedClockWhenExhausted) {
  FakeClock clock;
  std::vector<std::chrono::steady_clock::duration> sleeps;
  TokenBucket bucket(
      /*capacity_per_minute=*/5, [&clock] { return clock.Now(); },
      [&](std::chrono::steady_clock::duration d) {
        sleeps.push_back(d);
        clock.Advance(d);
      });

  for (int i = 0; i < 5; ++i) {
    bucket.Acquire();
  }
  ASSERT_TRUE(sleeps.empty());

  bucket.Acquire();  // 6th call: bucket exhausted, needs ~60/5 = 12s for one token
  ASSERT_EQ(sleeps.size(), 1U);
  const auto waited_ms = std::chrono::duration_cast<std::chrono::milliseconds>(sleeps[0]).count();
  EXPECT_NEAR(waited_ms, 12000, 5);
}

TEST(TokenBucketTest, RefillsFromElapsedTimeWithoutSleeping) {
  FakeClock clock;
  int sleep_calls = 0;
  TokenBucket bucket(
      /*capacity_per_minute=*/60, [&clock] { return clock.Now(); },
      [&](std::chrono::steady_clock::duration d) {
        ++sleep_calls;
        clock.Advance(d);
      });

  for (int i = 0; i < 60; ++i) {
    bucket.Acquire();
  }
  EXPECT_EQ(sleep_calls, 0);

  clock.Advance(std::chrono::milliseconds(2500));  // ~2.5 tokens at 1/sec
  bucket.Acquire();
  EXPECT_EQ(sleep_calls, 0);
}

}  // namespace
}  // namespace onyx::data
