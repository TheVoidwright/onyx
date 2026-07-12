"""Shared test fakes. Everything here runs offline with no API key."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path
from typing import Any

from claude_agent_sdk import ClaudeAgentOptions

_SIDECAR_DIR = Path(__file__).resolve().parent.parent
_PB_SENTINEL = (
    _SIDECAR_DIR / "src" / "onyx_sidecar" / "pb" / "onyx" / "v1" / "onyx_pb2.py"
)

# Generated protobuf modules are never committed; regenerate on a fresh clone
# before anything imports onyx_sidecar.pb.
if not _PB_SENTINEL.exists():
    subprocess.run(
        [sys.executable, str(_SIDECAR_DIR / "tools" / "gen_protos.py")], check=True
    )

from onyx_sidecar.pb.onyx.v1 import onyx_pb2  # noqa: E402


class FakeBackend:
    """AgentBackend stub returning canned text per call."""

    def __init__(self, responses: list[str]) -> None:
        self._responses = list(responses)
        self.calls = 0
        self.prompts: list[str] = []
        self.last_options: ClaudeAgentOptions | None = None

    async def run(self, prompt: str, options: ClaudeAgentOptions) -> str:
        self.last_options = options
        self.prompts.append(prompt)
        index = min(self.calls, len(self._responses) - 1)
        self.calls += 1
        return self._responses[index]


class FakeOnyxStub:
    """Records provenance and serves canned responses for the onyx tools."""

    def __init__(self) -> None:
        self.provenance_batches: list[list[onyx_pb2.ProvenanceRecord]] = []
        self.list_runs_limit: int | None = None
        self.analyze_symbol_request: onyx_pb2.AnalyzeSymbolRequest | None = None

    async def RecordProvenance(  # noqa: N802 - matches gRPC method name
        self, request: onyx_pb2.RecordProvenanceRequest
    ) -> onyx_pb2.RecordProvenanceResponse:
        self.provenance_batches.append(list(request.records))
        return onyx_pb2.RecordProvenanceResponse()

    async def ListRuns(  # noqa: N802 - matches gRPC method name
        self, request: onyx_pb2.ListRunsRequest
    ) -> onyx_pb2.ListRunsResponse:
        self.list_runs_limit = request.limit
        return onyx_pb2.ListRunsResponse(
            runs=[onyx_pb2.RunInfo(run_id=7, kind="scan", as_of_date="2026-07-01")]
        )

    async def AnalyzeSymbol(  # noqa: N802 - matches gRPC method name
        self, request: onyx_pb2.AnalyzeSymbolRequest
    ) -> onyx_pb2.SymbolAnalysis:
        self.analyze_symbol_request = request
        return onyx_pb2.SymbolAnalysis(
            symbol=request.symbol,
            as_of_date=request.as_of_date,
            indicators=onyx_pb2.IndicatorSnapshot(close=123.5, rsi14=55.0),
        )


def post_tool_use_event(
    tool_name: str, tool_input: dict[str, Any], tool_response: Any
) -> dict[str, Any]:
    return {
        "hook_event_name": "PostToolUse",
        "tool_name": tool_name,
        "tool_input": tool_input,
        "tool_response": tool_response,
        "tool_use_id": "tool-1",
    }
