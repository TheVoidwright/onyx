"""Onyx MCP tool serialization against a fake OnyxService stub."""

from __future__ import annotations

import json

from conftest import FakeOnyxStub
from onyx_sidecar.mcp import onyx_tools


def _tools(stub: FakeOnyxStub):
    return {tool.name: tool for tool in onyx_tools.build_tools(stub)}  # type: ignore[arg-type]


async def test_list_runs_serializes_and_passes_limit():
    stub = FakeOnyxStub()
    result = await _tools(stub)["list_runs"].handler({"limit": 5})

    assert stub.list_runs_limit == 5
    text = result["content"][0]["text"]
    payload = json.loads(text)
    assert payload["runs"][0]["run_id"] == "7"
    assert payload["runs"][0]["as_of_date"] == "2026-07-01"


async def test_analyze_symbol_forwards_optional_date():
    stub = FakeOnyxStub()
    result = await _tools(stub)["analyze_symbol"].handler(
        {"symbol": "AAPL", "as_of_date": "2026-07-01"}
    )

    assert stub.analyze_symbol_request is not None
    assert stub.analyze_symbol_request.symbol == "AAPL"
    assert stub.analyze_symbol_request.as_of_date == "2026-07-01"
    payload = json.loads(result["content"][0]["text"])
    assert payload["symbol"] == "AAPL"
    assert payload["indicators"]["close"] == 123.5


def test_tool_names_are_stable():
    stub = FakeOnyxStub()
    assert set(_tools(stub)) == {
        "list_runs",
        "get_candidates",
        "get_report",
        "analyze_symbol",
        "get_outcomes",
    }
