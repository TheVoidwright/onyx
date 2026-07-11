#include "onyx/domain/date.h"

#include <array>
#include <charconv>
#include <cstdio>

namespace onyx {

std::string ToIso(Date date) {
  std::array<char, 11> buf{};
  std::snprintf(buf.data(), buf.size(), "%04d-%02u-%02u", static_cast<int>(date.year()),
                static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
  return std::string(buf.data());
}

std::expected<Date, std::string> DateFromIso(std::string_view iso) {
  if (iso.size() != 10 or iso[4] != '-' or iso[7] != '-') {
    return std::unexpected("invalid ISO date: " + std::string(iso));
  }

  int year = 0;
  unsigned month = 0;
  unsigned day = 0;

  auto parse_field = [](std::string_view field, auto& out) {
    auto result = std::from_chars(field.data(), field.data() + field.size(), out);
    return result.ec == std::errc{} and result.ptr == field.data() + field.size();
  };

  if (not parse_field(iso.substr(0, 4), year) or not parse_field(iso.substr(5, 2), month) or
      not parse_field(iso.substr(8, 2), day)) {
    return std::unexpected("invalid ISO date: " + std::string(iso));
  }

  Date date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
  if (not date.ok()) {
    return std::unexpected("invalid calendar date: " + std::string(iso));
  }

  return date;
}

}  // namespace onyx
