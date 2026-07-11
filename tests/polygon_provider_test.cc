#include "onyx/data/polygon_provider.h"

#include <cstdlib>

#include <gtest/gtest.h>

namespace onyx::data {
namespace {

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
  // This test environment never sets POLYGON_API_KEY (offline-only per the
  // project's testing policy); FromEnv must report the missing key rather
  // than constructing a provider with an empty key.
  ASSERT_EQ(std::getenv("POLYGON_API_KEY"), nullptr);

  const auto provider = PolygonProvider::FromEnv();
  ASSERT_FALSE(provider.has_value());
  EXPECT_EQ(provider.error(), "POLYGON_API_KEY is not set");
}

}  // namespace
}  // namespace onyx::data
