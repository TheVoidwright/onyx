#include "onyx/data/rate_limiter.h"

#include <algorithm>
#include <thread>

namespace onyx::data {

TokenBucket::TokenBucket(int capacity_per_minute, ClockFn clock, SleepFn sleep)
    : capacity_(capacity_per_minute),
      tokens_per_second_(capacity_per_minute / 60.0),
      tokens_(capacity_per_minute),
      last_refill_(clock()),
      clock_(std::move(clock)),
      sleep_(std::move(sleep)) {}

std::chrono::steady_clock::time_point TokenBucket::DefaultClock() {
  return std::chrono::steady_clock::now();
}

void TokenBucket::DefaultSleep(std::chrono::steady_clock::duration duration) {
  std::this_thread::sleep_for(duration);
}

void TokenBucket::RefillLocked(std::chrono::steady_clock::time_point now) {
  const auto elapsed = std::chrono::duration<double>(now - last_refill_).count();
  if (elapsed <= 0.0) {
    return;
  }
  tokens_ = std::min<double>(capacity_, tokens_ + (elapsed * tokens_per_second_));
  last_refill_ = now;
}

std::chrono::steady_clock::duration TokenBucket::WaitForOneTokenLocked() const {
  const double missing = 1.0 - tokens_;
  const double seconds = missing / tokens_per_second_;
  return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(seconds));
}

void TokenBucket::Acquire() {
  std::unique_lock lock(mutex_);
  RefillLocked(clock_());
  while (tokens_ < 1.0) {
    const auto wait = WaitForOneTokenLocked();
    lock.unlock();
    sleep_(wait);
    lock.lock();
    RefillLocked(clock_());
  }
  tokens_ -= 1.0;
}

}  // namespace onyx::data
