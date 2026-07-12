#include <gtest/gtest.h>

#include "onyx/llm/json_validation.h"

namespace onyx::llm {
namespace {

TEST(RequireNumberTest, ReturnsValueWithinRange) {
  const auto body = nlohmann::json::parse(R"({"polarity": 0.4})");
  const auto result = RequireNumber(body, "polarity", -1.0, 1.0);
  ASSERT_TRUE(result.has_value());
  EXPECT_DOUBLE_EQ(*result, 0.4);
}

TEST(RequireNumberTest, MissingFieldFails) {
  const auto body = nlohmann::json::parse(R"({})");
  const auto result = RequireNumber(body, "polarity", -1.0, 1.0);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("polarity"), std::string::npos);
}

TEST(RequireNumberTest, WrongTypeFails) {
  const auto body = nlohmann::json::parse(R"({"polarity": "high"})");
  const auto result = RequireNumber(body, "polarity", -1.0, 1.0);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("must be a number"), std::string::npos);
}

TEST(RequireNumberTest, OutOfRangeFails) {
  const auto body = nlohmann::json::parse(R"({"polarity": 1.5})");
  const auto result = RequireNumber(body, "polarity", -1.0, 1.0);
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("out of range"), std::string::npos);
}

TEST(RequireNumberTest, BoundaryValuesAreAccepted) {
  const auto body = nlohmann::json::parse(R"({"confidence": 0.0})");
  EXPECT_TRUE(RequireNumber(body, "confidence", 0.0, 1.0).has_value());
  const auto body_high = nlohmann::json::parse(R"({"confidence": 1.0})");
  EXPECT_TRUE(RequireNumber(body_high, "confidence", 0.0, 1.0).has_value());
}

TEST(RequireStringTest, ReturnsValue) {
  const auto body = nlohmann::json::parse(R"({"summary": "hello"})");
  const auto result = RequireString(body, "summary");
  ASSERT_TRUE(result.has_value());
  EXPECT_EQ(*result, "hello");
}

TEST(RequireStringTest, MissingFieldFails) {
  const auto body = nlohmann::json::parse(R"({})");
  const auto result = RequireString(body, "summary");
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("summary"), std::string::npos);
}

TEST(RequireStringTest, WrongTypeFails) {
  const auto body = nlohmann::json::parse(R"({"summary": 42})");
  const auto result = RequireString(body, "summary");
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("must be a string"), std::string::npos);
}

TEST(RequireStringArrayTest, ReturnsValues) {
  const auto body = nlohmann::json::parse(R"({"catalysts": ["earnings", "guidance"]})");
  const auto result = RequireStringArray(body, "catalysts");
  ASSERT_TRUE(result.has_value());
  ASSERT_EQ(result->size(), 2U);
  EXPECT_EQ((*result)[0], "earnings");
  EXPECT_EQ((*result)[1], "guidance");
}

TEST(RequireStringArrayTest, EmptyArrayIsValid) {
  const auto body = nlohmann::json::parse(R"({"catalysts": []})");
  const auto result = RequireStringArray(body, "catalysts");
  ASSERT_TRUE(result.has_value());
  EXPECT_TRUE(result->empty());
}

TEST(RequireStringArrayTest, MissingFieldFails) {
  const auto body = nlohmann::json::parse(R"({})");
  const auto result = RequireStringArray(body, "catalysts");
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("catalysts"), std::string::npos);
}

TEST(RequireStringArrayTest, WrongTypeFails) {
  const auto body = nlohmann::json::parse(R"({"catalysts": "earnings"})");
  const auto result = RequireStringArray(body, "catalysts");
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("must be an array"), std::string::npos);
}

TEST(RequireStringArrayTest, NonStringElementFails) {
  const auto body = nlohmann::json::parse(R"({"catalysts": ["earnings", 42]})");
  const auto result = RequireStringArray(body, "catalysts");
  ASSERT_FALSE(result.has_value());
  EXPECT_NE(result.error().find("catalysts"), std::string::npos);
}

}  // namespace
}  // namespace onyx::llm
