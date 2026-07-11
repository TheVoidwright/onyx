#pragma once

#include <chrono>
#include <expected>
#include <string>
#include <string_view>

namespace onyx {

using Date = std::chrono::year_month_day;

std::string ToIso(Date date);
std::expected<Date, std::string> DateFromIso(std::string_view iso);

}  // namespace onyx
