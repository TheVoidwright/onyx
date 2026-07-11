#include "onyx/domain/enums.h"

namespace onyx {

std::string ToString(Direction value) {
  switch (value) {
    case Direction::kLong:
      return "long";
    case Direction::kShort:
      return "short";
  }
  return "unknown";
}

std::string ToString(Timeframe value) {
  switch (value) {
    case Timeframe::kDaily:
      return "daily";
    case Timeframe::kWeekly:
      return "weekly";
  }
  return "unknown";
}

std::string ToString(Timespan value) {
  switch (value) {
    case Timespan::kMinute5:
      return "minute5";
    case Timespan::kHour:
      return "hour";
    case Timespan::kDay:
      return "day";
  }
  return "unknown";
}

std::string ToString(Alignment value) {
  switch (value) {
    case Alignment::kAligned:
      return "aligned";
    case Alignment::kMixed:
      return "mixed";
    case Alignment::kOpposed:
      return "opposed";
    case Alignment::kUnavailable:
      return "unavailable";
  }
  return "unknown";
}

std::expected<Direction, std::string> DirectionFromString(std::string_view value) {
  if (value == "long") {
    return Direction::kLong;
  }
  if (value == "short") {
    return Direction::kShort;
  }
  return std::unexpected("unknown Direction: " + std::string(value));
}

std::expected<Timeframe, std::string> TimeframeFromString(std::string_view value) {
  if (value == "daily") {
    return Timeframe::kDaily;
  }
  if (value == "weekly") {
    return Timeframe::kWeekly;
  }
  return std::unexpected("unknown Timeframe: " + std::string(value));
}

std::expected<Timespan, std::string> TimespanFromString(std::string_view value) {
  if (value == "minute5") {
    return Timespan::kMinute5;
  }
  if (value == "hour") {
    return Timespan::kHour;
  }
  if (value == "day") {
    return Timespan::kDay;
  }
  return std::unexpected("unknown Timespan: " + std::string(value));
}

std::expected<Alignment, std::string> AlignmentFromString(std::string_view value) {
  if (value == "aligned") {
    return Alignment::kAligned;
  }
  if (value == "mixed") {
    return Alignment::kMixed;
  }
  if (value == "opposed") {
    return Alignment::kOpposed;
  }
  if (value == "unavailable") {
    return Alignment::kUnavailable;
  }
  return std::unexpected("unknown Alignment: " + std::string(value));
}

}  // namespace onyx
