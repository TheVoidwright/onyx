#include "onyx/domain/date.h"

#include <gtest/gtest.h>

namespace onyx {
namespace {

TEST(DateTest, RoundTripsIsoString) {
  const Date date{std::chrono::year{2026}, std::chrono::month{7}, std::chrono::day{11}};
  const std::string iso = ToIso(date);
  EXPECT_EQ(iso, "2026-07-11");

  const auto parsed = DateFromIso(iso);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_EQ(*parsed, date);
}

TEST(DateTest, PadsSingleDigitMonthAndDay) {
  const Date date{std::chrono::year{2026}, std::chrono::month{1}, std::chrono::day{5}};
  EXPECT_EQ(ToIso(date), "2026-01-05");
}

TEST(DateTest, RejectsMalformedIsoString) {
  EXPECT_FALSE(DateFromIso("2026/07/11").has_value());
  EXPECT_FALSE(DateFromIso("not-a-date").has_value());
  EXPECT_FALSE(DateFromIso("2026-13-40").has_value());
}

}  // namespace
}  // namespace onyx
