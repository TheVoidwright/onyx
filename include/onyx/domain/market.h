#pragma once

#include <cstdint>
#include <string>

#include "onyx/domain/date.h"
#include "onyx/domain/enums.h"

namespace onyx {

struct DailyBar {
  std::string symbol;
  Date date;
  double open;
  double high;
  double low;
  double close;
  double volume;
  double vwap;
};

struct Bar {
  int64_t ts_ms;
  Timespan timespan;
  double open;
  double high;
  double low;
  double close;
  double volume;
  double vwap;
};

struct SymbolMeta {
  std::string symbol;
  std::string name;
  std::string exchange;
  std::string sector;
  std::string figi;
  bool active;
};

struct Split {
  std::string symbol;
  Date ex_date;
  double ratio;
};

struct NewsItem {
  std::string symbol;
  int64_t published_ts_ms;
  std::string title;
  std::string description;
  std::string url;
  std::string source;
};

}  // namespace onyx
