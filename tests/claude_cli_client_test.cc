#include "onyx/llm/claude_cli_client.h"

#include <gtest/gtest.h>

// Tests exercise StripJsonFences() and ParseCliOutput() on literal strings
// only — no subprocess is ever invoked, per the constraint that tests must
// not shell out to the real `claude` CLI.
namespace onyx::llm {
namespace {

TEST(StripJsonFencesTest, PassesThroughUnfencedJson) {
  EXPECT_EQ(StripJsonFences(R"({"a": 1})"), R"({"a": 1})");
}

TEST(StripJsonFencesTest, StripsJsonLanguageFence) {
  const std::string fenced = "```json\n{\"a\": 1}\n```";
  EXPECT_EQ(StripJsonFences(fenced), R"({"a": 1})");
}

TEST(StripJsonFencesTest, StripsBareFence) {
  const std::string fenced = "```\n{\"a\": 1}\n```";
  EXPECT_EQ(StripJsonFences(fenced), R"({"a": 1})");
}

TEST(StripJsonFencesTest, TrimsSurroundingWhitespace) {
  const std::string fenced = "  \n```json\n{\"a\": 1}\n```\n  ";
  EXPECT_EQ(StripJsonFences(fenced), R"({"a": 1})");
}

TEST(StripJsonFencesTest, HandlesMultilineBody) {
  const std::string fenced = "```json\n{\n  \"a\": 1,\n  \"b\": 2\n}\n```";
  EXPECT_EQ(StripJsonFences(fenced), "{\n  \"a\": 1,\n  \"b\": 2\n}");
}

TEST(ParseCliOutputTest, ParsesEnvelopeAndResultJson) {
  const std::string raw = R"({"result": "{\"polarity\": 0.5}"})";
  const auto parsed = ParseCliOutput(raw);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_DOUBLE_EQ(parsed->at("polarity").get<double>(), 0.5);
}

TEST(ParseCliOutputTest, StripsFencesInsideResultField) {
  const std::string raw = R"({"result": "```json\n{\"polarity\": 0.5}\n```"})";
  const auto parsed = ParseCliOutput(raw);
  ASSERT_TRUE(parsed.has_value());
  EXPECT_DOUBLE_EQ(parsed->at("polarity").get<double>(), 0.5);
}

TEST(ParseCliOutputTest, InvalidEnvelopeJsonFails) {
  const auto parsed = ParseCliOutput("not json at all");
  ASSERT_FALSE(parsed.has_value());
}

TEST(ParseCliOutputTest, MissingResultFieldFails) {
  const auto parsed = ParseCliOutput(R"({"other": "field"})");
  ASSERT_FALSE(parsed.has_value());
}

TEST(ParseCliOutputTest, ResultFieldNotStringFails) {
  const auto parsed = ParseCliOutput(R"({"result": 42})");
  ASSERT_FALSE(parsed.has_value());
}

TEST(ParseCliOutputTest, InvalidResultJsonFails) {
  const std::string raw = R"({"result": "not valid json"})";
  const auto parsed = ParseCliOutput(raw);
  ASSERT_FALSE(parsed.has_value());
}

}  // namespace
}  // namespace onyx::llm
