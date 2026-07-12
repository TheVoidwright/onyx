#include "data/provider/polygon_parsing.h"

#include <charconv>
#include <chrono>

namespace onyx::data::internal {

namespace {

bool ParseField(std::string_view field, auto& out) {
  auto result = std::from_chars(field.data(), field.data() + field.size(), out);
  return result.ec == std::errc{} and result.ptr == field.data() + field.size();
}

}  // namespace

std::vector<DailyBar> ParseGroupedDaily(const nlohmann::json& body, Date requested_date) {
  std::vector<DailyBar> bars;
  for (const auto& r : body.value("results", nlohmann::json::array())) {
    DailyBar bar{};
    bar.symbol = r.at("T").get<std::string>();
    bar.date = requested_date;
    bar.open = r.at("o").get<double>();
    bar.high = r.at("h").get<double>();
    bar.low = r.at("l").get<double>();
    bar.close = r.at("c").get<double>();
    bar.volume = r.at("v").get<double>();
    bar.vwap = r.value("vw", 0.0);
    bars.push_back(bar);
  }
  return bars;
}

std::vector<Bar> ParseBars(const nlohmann::json& body, Timespan timespan) {
  std::vector<Bar> bars;
  for (const auto& r : body.value("results", nlohmann::json::array())) {
    Bar bar{};
    bar.ts_ms = r.at("t").get<int64_t>();
    bar.timespan = timespan;
    bar.open = r.at("o").get<double>();
    bar.high = r.at("h").get<double>();
    bar.low = r.at("l").get<double>();
    bar.close = r.at("c").get<double>();
    bar.volume = r.at("v").get<double>();
    bar.vwap = r.value("vw", 0.0);
    bars.push_back(bar);
  }
  return bars;
}

TickersPage ParseTickersPage(const nlohmann::json& body) {
  TickersPage page;
  for (const auto& r : body.value("results", nlohmann::json::array())) {
    SymbolMeta meta{};
    meta.symbol = r.at("ticker").get<std::string>();
    meta.name = r.value("name", "");
    meta.exchange = r.value("primary_exchange", "");
    meta.sector = r.value("sic_description", "");
    meta.figi = r.value("composite_figi", "");
    meta.active = r.value("active", false);
    page.symbols.push_back(std::move(meta));
  }
  page.next_url = body.value("next_url", "");
  return page;
}

std::vector<Split> ParseSplits(const nlohmann::json& body) {
  std::vector<Split> splits;
  for (const auto& r : body.value("results", nlohmann::json::array())) {
    Split split{};
    split.symbol = r.at("ticker").get<std::string>();
    split.ex_date = DateFromIso(r.at("execution_date").get<std::string>()).value();
    const double split_from = r.at("split_from").get<double>();
    const double split_to = r.at("split_to").get<double>();
    split.ratio = split_to / split_from;
    splits.push_back(std::move(split));
  }
  return splits;
}

SplitsPage ParseSplitsPage(const nlohmann::json& body) {
  return SplitsPage{.splits = ParseSplits(body), .next_url = body.value("next_url", "")};
}

std::vector<NewsItem> ParseNews(const nlohmann::json& body, const std::string& symbol) {
  std::vector<NewsItem> items;
  for (const auto& r : body.value("results", nlohmann::json::array())) {
    NewsItem item{};
    item.symbol = symbol;
    item.published_ts_ms = ParseIsoUtcToMillis(r.at("published_utc").get<std::string>());
    item.title = r.value("title", "");
    item.description = r.value("description", "");
    item.url = r.value("article_url", "");
    const auto publisher_it = r.find("publisher");
    item.source = (publisher_it != r.end() and not publisher_it->is_null())
                      ? publisher_it->value("name", "")
                      : "";
    items.push_back(std::move(item));
  }
  return items;
}

int TimespanMultiplier(Timespan timespan) {
  switch (timespan) {
    case Timespan::kDay:
    case Timespan::kHour:
      return 1;
    case Timespan::kMinute5:
      return 5;
  }
  return 1;
}

std::string TimespanUnit(Timespan timespan) {
  switch (timespan) {
    case Timespan::kDay:
      return "day";
    case Timespan::kHour:
      return "hour";
    case Timespan::kMinute5:
      return "minute";
  }
  return "day";
}

std::string BuildNewsQuery(const std::string& symbol, DateRange range) {
  return "ticker=" + symbol + "&published_utc.gte=" + ToIso(range.start) +
         "&published_utc.lte=" + ToIso(range.end) + "T23:59:59Z&limit=100&sort=published_utc";
}

std::string AppendApiKey(std::string_view url, std::string_view api_key) {
  const char separator = url.contains('?') ? '&' : '?';
  return std::string(url) + separator + "apiKey=" + std::string(api_key);
}

std::string ExtractErrorMessage(std::string_view body) {
  auto parsed =
      nlohmann::json::parse(std::string(body), /*cb=*/nullptr, /*allow_exceptions=*/false);
  if (parsed.is_discarded() or not parsed.is_object()) {
    return std::string(body);
  }
  if (auto it = parsed.find("error"); it != parsed.end() and it->is_string()) {
    return it->get<std::string>();
  }
  if (auto it = parsed.find("message"); it != parsed.end() and it->is_string()) {
    return it->get<std::string>();
  }
  return std::string(body);
}

int64_t ParseIsoUtcToMillis(std::string_view iso) {
  // Expected shape: YYYY-MM-DDTHH:MM:SS(.fff)?Z
  int year = 0;
  unsigned month = 0;
  unsigned day = 0;
  unsigned hour = 0;
  unsigned minute = 0;
  unsigned second = 0;
  unsigned millis = 0;

  if (iso.size() < 19 or not ParseField(iso.substr(0, 4), year) or
      not ParseField(iso.substr(5, 2), month) or not ParseField(iso.substr(8, 2), day) or
      not ParseField(iso.substr(11, 2), hour) or not ParseField(iso.substr(14, 2), minute) or
      not ParseField(iso.substr(17, 2), second)) {
    return 0;
  }
  if (iso.size() >= 24 and iso[19] == '.') {
    ParseField(iso.substr(20, 3), millis);
  }

  const Date date{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
  const auto midnight = std::chrono::sys_days{date};
  const auto tp = midnight + std::chrono::hours{hour} + std::chrono::minutes{minute} +
                  std::chrono::seconds{second} + std::chrono::milliseconds{millis};
  return std::chrono::duration_cast<std::chrono::milliseconds>(tp.time_since_epoch()).count();
}

}  // namespace onyx::data::internal
