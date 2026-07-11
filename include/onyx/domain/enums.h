#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace onyx {

enum class Direction { kLong, kShort };
enum class Timeframe { kDaily, kWeekly };
enum class Timespan { kMinute5, kHour, kDay };
enum class Alignment { kAligned, kMixed, kOpposed, kUnavailable };

std::string ToString(Direction value);
std::string ToString(Timeframe value);
std::string ToString(Timespan value);
std::string ToString(Alignment value);

std::expected<Direction, std::string> DirectionFromString(std::string_view value);
std::expected<Timeframe, std::string> TimeframeFromString(std::string_view value);
std::expected<Timespan, std::string> TimespanFromString(std::string_view value);
std::expected<Alignment, std::string> AlignmentFromString(std::string_view value);

}  // namespace onyx
