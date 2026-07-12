# Onyx

Quant screening platform in C++. It scans a universe of symbols against a
point-in-time market data store, scores them with a deterministic
indicator/signal funnel, then hands the survivors to an LLM for sentiment
context and prose — never for numbers. Entries, stops, and targets always
come out of the math, not the model.

Built for a discretionary trader who wants the grunt work automated, not the
decisions. Everything here produces a report; nothing here places a trade.

## Why point-in-time

`Store::GetDailyBars(symbol, as_of, lookback_bars)` is the only bar read path
in the quant layer. There's no way to accidentally see tomorrow's close from
today's screen, which is what makes the same code path usable for both live
scans and backtests later.

## Pipeline

```
fetch     Polygon.io -> point-in-time SQLite store (split-aware)
scan      stage 1: quant screen (indicators, signals, scoring, levels)
          stage 2: LLM sentiment filter on the survivors
          stage 3: LLM advisory synthesis -> markdown report
analyze   same funnel, single symbol, on demand
serve     gRPC over a Unix domain socket
```

The market data provider is swappable (`MarketDataProvider`); Polygon is the
only implementation today.

## Build

Requires C++23 (AppleClang 16+, Clang 17+, or GCC 13+), CMake 3.28+, Ninja.

```sh
cmake --preset default
cmake --build --preset default
ctest --preset default
```

`asan` and `ubsan` presets exist alongside `default` for sanitizer runs.

## Usage

```sh
export POLYGON_API_KEY=...   # never goes in config

onyx fetch --backfill 450    # first run: backfill ~450 calendar days
onyx scan                    # full funnel, writes reports/<date>.md
onyx analyze AAPL            # single-symbol, skips the universe scan
onyx serve --socket /tmp/onyx.sock
```

Config lives in `config/onyx.toml` — universe filters, scoring weights,
level/stop math. The API key is env-only by design; it's never read from
config.

## License

MIT — see [LICENSE](LICENSE).
