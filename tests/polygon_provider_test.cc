#include "onyx/data/polygon_provider.h"

#include <cstdlib>
#include <optional>
#include <string>

#include <gtest/gtest.h>

namespace onyx::data {
namespace {

class ScopedEnvVar {
 public:
  ScopedEnvVar(const char* name, const char* value) : name_(name) {
    if (const char* previous = std::getenv(name_)) {
      previous_ = previous;
    }
    if (value != nullptr) {
      setenv(name_, value, /*overwrite=*/1);
    } else {
      unsetenv(name_);
    }
  }
  ~ScopedEnvVar() {
    if (previous_.has_value()) {
      setenv(name_, previous_->c_str(), /*overwrite=*/1);
    } else {
      unsetenv(name_);
    }
  }

  ScopedEnvVar(const ScopedEnvVar&) = delete;
  ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;

 private:
  const char* name_;
  std::optional<std::string> previous_;
};

TEST(PolygonProviderTest, CapabilitiesReflectFreeTierAndConfiguredRpm) {
  PolygonProvider provider("test-key", /*requests_per_minute=*/5);

  const Capabilities caps = provider.capabilities();
  EXPECT_TRUE(caps.bulk_daily);
  EXPECT_FALSE(caps.intraday);
  EXPECT_TRUE(caps.news);
  EXPECT_TRUE(caps.splits);
  EXPECT_EQ(caps.requests_per_minute, 5);
}

TEST(PolygonProviderFromEnvTest, FailsWhenPolygonApiKeyIsUnset) {
  ScopedEnvVar key("POLYGON_API_KEY", nullptr);
  ASSERT_EQ(std::getenv("POLYGON_API_KEY"), nullptr);

  const auto provider = PolygonProvider::FromEnv();
  ASSERT_FALSE(provider.has_value());
  EXPECT_EQ(provider.error(), "POLYGON_API_KEY is not set");
}

TEST(PolygonProviderFromEnvTest, UsesRequestsPerMinuteFromEnvWhenSet) {
  ScopedEnvVar key("POLYGON_API_KEY", "test-key");
  ScopedEnvVar rpm("POLYGON_REQUESTS_PER_MINUTE", "100");

  const auto provider = PolygonProvider::FromEnv();
  ASSERT_TRUE(provider.has_value());
  EXPECT_EQ(provider->capabilities().requests_per_minute, 100);
}

TEST(PolygonProviderFromEnvTest, FallsBackToFreeTierRpmWhenEnvVarInvalid) {
  ScopedEnvVar key("POLYGON_API_KEY", "test-key");
  ScopedEnvVar rpm("POLYGON_REQUESTS_PER_MINUTE", "not-a-number");

  const auto provider = PolygonProvider::FromEnv();
  ASSERT_TRUE(provider.has_value());
  EXPECT_EQ(provider->capabilities().requests_per_minute, 5);
}

}  // namespace
}  // namespace onyx::data
