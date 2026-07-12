"""In-process SDK MCP server backed by the core's ``OnyxService``.

Exposes read-only store access to agents as MCP tools. Each tool calls
``OnyxService`` over the shared gRPC channel to ``--core-uds`` and returns a
compact JSON payload. Provenance for every call is captured by the PostToolUse
hook, not here.
"""

from __future__ import annotations

import json
from typing import Any

from claude_agent_sdk import SdkMcpTool, create_sdk_mcp_server, tool
from claude_agent_sdk.types import McpSdkServerConfig
from google.protobuf import json_format
from google.protobuf.message import Message

from onyx_sidecar.pb.onyx.v1 import onyx_pb2, onyx_pb2_grpc

SERVER_NAME = "onyx"


def _text_result(message: Message) -> dict[str, Any]:
    payload = json_format.MessageToDict(
        message,
        preserving_proto_field_name=True,
    )
    return {"content": [{"type": "text", "text": json.dumps(payload)}]}


def build_tools(stub: onyx_pb2_grpc.OnyxServiceStub) -> list[SdkMcpTool[Any]]:
    """Build the ``onyx`` MCP tools bound to an ``OnyxService`` stub."""

    @tool(
        "list_runs",
        "List recent research runs, most recent first.",
        {
            "type": "object",
            "properties": {
                "limit": {"type": "integer", "description": "Max runs to return."}
            },
        },
    )
    async def list_runs(args: dict[str, Any]) -> dict[str, Any]:
        request = onyx_pb2.ListRunsRequest(limit=int(args.get("limit", 20)))
        return _text_result(await stub.ListRuns(request))

    @tool(
        "get_candidates",
        "Get the ranked candidates for a run.",
        {
            "type": "object",
            "properties": {"run_id": {"type": "integer"}},
            "required": ["run_id"],
        },
    )
    async def get_candidates(args: dict[str, Any]) -> dict[str, Any]:
        request = onyx_pb2.GetCandidatesRequest(run_id=int(args["run_id"]))
        return _text_result(await stub.GetCandidates(request))

    @tool(
        "get_report",
        "Get a run's markdown report and candidates; omit run_id for the latest.",
        {
            "type": "object",
            "properties": {"run_id": {"type": "integer"}},
        },
    )
    async def get_report(args: dict[str, Any]) -> dict[str, Any]:
        request = onyx_pb2.GetReportRequest()
        if args.get("run_id") is not None:
            request.run_id = int(args["run_id"])
        return _text_result(await stub.GetReport(request))

    @tool(
        "analyze_symbol",
        "Compute indicators, signals, and levels for a symbol as of a date.",
        {
            "type": "object",
            "properties": {
                "symbol": {"type": "string"},
                "as_of_date": {"type": "string"},
            },
            "required": ["symbol"],
        },
    )
    async def analyze_symbol(args: dict[str, Any]) -> dict[str, Any]:
        request = onyx_pb2.AnalyzeSymbolRequest(symbol=str(args["symbol"]))
        if args.get("as_of_date") is not None:
            request.as_of_date = str(args["as_of_date"])
        return _text_result(await stub.AnalyzeSymbol(request))

    @tool(
        "get_outcomes",
        "Get resolved candidate outcomes; omit run_id for all resolved outcomes.",
        {
            "type": "object",
            "properties": {"run_id": {"type": "integer"}},
        },
    )
    async def get_outcomes(args: dict[str, Any]) -> dict[str, Any]:
        request = onyx_pb2.GetOutcomesRequest()
        if args.get("run_id") is not None:
            request.run_id = int(args["run_id"])
        return _text_result(await stub.GetOutcomes(request))

    return [list_runs, get_candidates, get_report, analyze_symbol, get_outcomes]


def build_server(stub: onyx_pb2_grpc.OnyxServiceStub) -> McpSdkServerConfig:
    """Build the ``onyx`` MCP server bound to an ``OnyxService`` stub."""
    return create_sdk_mcp_server(SERVER_NAME, tools=build_tools(stub))
