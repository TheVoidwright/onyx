#!/usr/bin/env bash
# Smoke-checks the three free-tier Polygon.io endpoints Onyx depends on:
# grouped-daily (previous weekday), ticker news, and splits.
set -euo pipefail

if [[ -z "${POLYGON_API_KEY:-}" ]]; then
  echo "SKIPPED: POLYGON_API_KEY is not set"
  exit 0
fi

previous_weekday() {
  local d
  d=$(date -v-1d +%Y-%m-%d)
  while [[ "$(date -j -f %Y-%m-%d "$d" +%u)" -ge 6 ]]; do
    d=$(date -j -f %Y-%m-%d -v-1d "$d" +%Y-%m-%d)
  done
  echo "$d"
}

body_file="${TMPDIR:-/tmp}/onyx_polygon_smoke_body.json"

check() {
  local name="$1"
  local url="$2"
  local status
  status=$(curl -sS -o "$body_file" -w '%{http_code}' "$url") || {
    echo "FAIL  $name: curl error"
    return 1
  }
  if [[ "$status" == "200" ]]; then
    echo "OK    $name (HTTP $status)"
  else
    echo "FAIL  $name (HTTP $status): $(cat "$body_file")"
    return 1
  fi
}

as_of="$(previous_weekday)"
overall=0

check "grouped-daily ($as_of)" \
  "https://api.polygon.io/v2/aggs/grouped/locale/us/market/stocks/${as_of}?apiKey=${POLYGON_API_KEY}" \
  || overall=1

check "ticker news (AAPL)" \
  "https://api.polygon.io/v2/reference/news?ticker=AAPL&limit=1&apiKey=${POLYGON_API_KEY}" \
  || overall=1

check "splits (AAPL)" \
  "https://api.polygon.io/v3/reference/splits?ticker=AAPL&limit=1&apiKey=${POLYGON_API_KEY}" \
  || overall=1

rm -f "$body_file"
exit "$overall"
