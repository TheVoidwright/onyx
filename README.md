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

## Architecture

The C++ core owns all analysis and data: the point-in-time store, screening,
and outcome evaluation. All LLM work lives in a Python
[Claude Agent SDK](https://docs.claude.com/en/api/agent-sdk) sidecar
(`sidecar/`) that serves `AgentService` over a Unix domain socket. The core
spawns the sidecar on demand — `[agent] sidecar_command` in
`config/onyx.toml`, default `uv run --project sidecar onyx-sidecar` — reusing
one that's already listening instead of spawning a second.

The sidecar calls back into the core's own `OnyxService` (a second Unix
socket) for store reads and to record tool-call provenance in the
`agent_provenance` table. It exposes two MCP servers to the agent: Massive
market data (stdio, keyed by `MASSIVE_API_KEY` with `POLYGON_API_KEY` as a
fallback — Polygon rebranded to Massive, same key; the server is omitted
entirely when neither is set) and an in-process set of Onyx store tools
(list runs, get candidates, get report, analyze symbol, get outcomes).

## Pipeline

```
fetch     Polygon.io -> point-in-time SQLite store (split-aware)
scan      stage 1: quant screen (indicators, signals, scoring, levels)
          stage 2: LLM sentiment filter on the survivors (agent sidecar)
          stage 3: LLM advisory synthesis -> markdown report (agent sidecar)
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

### Agent sidecar

The sidecar needs Python 3.13, managed with `uv`:

```sh
cd sidecar && uv sync
```

If a shell-level `UV_PYTHON` override is set, unset it first — it conflicts
with the sidecar's pinned interpreter. Claude authentication is whatever the
Claude Agent SDK resolves on its own: `ANTHROPIC_API_KEY` in the environment,
or a `claude` CLI login.

## Usage

```sh
export POLYGON_API_KEY=...   # never goes in config

onyx fetch --backfill 450    # first run: backfill ~450 calendar days
onyx scan                    # full funnel, writes reports/<date>.md
onyx analyze AAPL            # single-symbol, skips the universe scan
onyx research [--resume <session-id>]                # interactive chat with the agent sidecar
onyx postmortem [--run <run-id>]                      # review resolved outcomes, extract lessons
onyx audit-data --from <date> --to <date> [--symbols AAPL,MSFT]  # cross-check stored bars vs. Massive
onyx serve --socket /tmp/onyx.sock
```

Config lives in `config/onyx.toml` — universe filters, scoring weights,
level/stop math, and the `[agent]` section:

```
sidecar_command   command the core spawns on demand; default: uv run --project sidecar onyx-sidecar
uds_path          socket the sidecar's AgentService listens on; default: .onyx-agent.sock
core_uds_path     socket the core's OnyxService listens on, for the sidecar's callback; default: .onyx-core.sock
model             model passed to the sidecar; default: claude-opus-4-8
allow_tools       whether the agent may call MCP tools; default: true
```

API keys are env-only by design (`POLYGON_API_KEY`, equivalently
`MASSIVE_API_KEY` — same service after the rebrand); they're never read
from config.

## License

MIT — see [LICENSE](LICENSE).
