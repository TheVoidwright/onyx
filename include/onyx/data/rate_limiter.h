#pragma once

#include <chrono>
#include <functional>
#include <mutex>

namespace onyx::data {

// Token-bucket rate limiter. Capacity and refill rate are both
// `capacity_per_minute`: the bucket holds at most that many tokens and
// refills continuously at capacity_per_minute / 60 tokens per second.
//
// Clock and sleep are both injectable so tests can simulate the passage of
// time without ever calling the real scheduler: pass a `clock` that reads a
// test-controlled time point, and a `sleep` that advances that same time
// point instead of blocking the thread.
class TokenBucket {
 public:
  using ClockFn = std::function<std::chrono::steady_clock::time_point()>;
  using SleepFn = std::function<void(std::chrono::steady_clock::duration)>;

  explicit TokenBucket(int capacity_per_minute, ClockFn clock = DefaultClock,
                       SleepFn sleep = DefaultSleep);

  // Blocks (via `sleep`) until a token is available, then consumes one.
  void Acquire();

 private:
  static std::chrono::steady_clock::time_point DefaultClock();
  static void DefaultSleep(std::chrono::steady_clock::duration duration);

  void RefillLocked(std::chrono::steady_clock::time_point now);
  [[nodiscard]] std::chrono::steady_clock::duration WaitForOneTokenLocked() const;

  int capacity_;
  double tokens_per_second_;
  double tokens_;
  std::chrono::steady_clock::time_point last_refill_;
  ClockFn clock_;
  SleepFn sleep_;
  std::mutex mutex_;
};

}  // namespace onyx::data
