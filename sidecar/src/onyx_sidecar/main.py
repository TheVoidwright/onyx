"""Sidecar entrypoint.

Starts the ``grpc.aio`` ``AgentService`` server on a Unix domain socket, wiring
in the ``OnyxService`` channel, the in-process Onyx MCP tools, the optional
Massive market-data server, and the provenance hook. Shuts down cleanly on
SIGTERM/SIGINT.
"""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import os
import signal
from pathlib import Path

import grpc
from claude_agent_sdk import McpServerConfig

from onyx_sidecar import __version__
from onyx_sidecar.agents.runner import AgentRunner, SdkBackend
from onyx_sidecar.mcp import massive, onyx_tools
from onyx_sidecar.pb.onyx.v1 import agent_pb2_grpc, onyx_pb2_grpc
from onyx_sidecar.provenance import ProvenanceRecorder
from onyx_sidecar.server import AgentServicer

_DEFAULT_MODEL = "claude-opus-4-8"
_SHUTDOWN_GRACE_SECONDS = 5.0


def _parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="onyx-sidecar")
    parser.add_argument(
        "--uds",
        default=os.environ.get("ONYX_SIDECAR_UDS"),
        help="Unix socket path to serve AgentService on.",
    )
    parser.add_argument(
        "--core-uds",
        default=os.environ.get("ONYX_CORE_UDS"),
        help="Unix socket path of the core's OnyxService.",
    )
    parser.add_argument(
        "--model",
        default=os.environ.get("ONYX_AGENT_MODEL", _DEFAULT_MODEL),
        help="Model id passed to the Agent SDK.",
    )
    args = parser.parse_args(argv)
    if not args.uds:
        parser.error("--uds (or ONYX_SIDECAR_UDS) is required")
    if not args.core_uds:
        parser.error("--core-uds (or ONYX_CORE_UDS) is required")
    return args


def _uds_target(path: str) -> str:
    return f"unix:{path}"


def build_server(args: argparse.Namespace) -> tuple[grpc.aio.Server, grpc.aio.Channel]:
    """Wire dependencies and return the server plus the core channel."""
    core_channel = grpc.aio.insecure_channel(_uds_target(args.core_uds))
    onyx_stub = onyx_pb2_grpc.OnyxServiceStub(core_channel)

    servers: dict[str, McpServerConfig] = {
        onyx_tools.SERVER_NAME: onyx_tools.build_server(onyx_stub)
    }
    # Polygon rebranded to Massive; both env vars carry the same key.
    massive_config = massive.build_config(
        os.environ.get("MASSIVE_API_KEY") or os.environ.get("POLYGON_API_KEY")
    )
    if massive_config is not None:
        servers[massive.SERVER_NAME] = massive_config

    recorder = ProvenanceRecorder(onyx_stub)
    runner = AgentRunner(
        backend=SdkBackend(),
        model=args.model,
        mcp_servers=servers,
        provenance_hook=recorder.hook_matcher(),
    )

    server = grpc.aio.server()
    agent_pb2_grpc.add_AgentServiceServicer_to_server(
        AgentServicer(runner, version=__version__, model=args.model, recorder=recorder),
        server,
    )
    with contextlib.suppress(FileNotFoundError):
        Path(args.uds).unlink()
    server.add_insecure_port(_uds_target(args.uds))
    return server, core_channel


async def serve(args: argparse.Namespace) -> None:
    server, core_channel = build_server(args)
    await server.start()

    stop_event = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        with contextlib.suppress(NotImplementedError):
            loop.add_signal_handler(sig, stop_event.set)

    try:
        await stop_event.wait()
    finally:
        await server.stop(_SHUTDOWN_GRACE_SECONDS)
        await core_channel.close()
        with contextlib.suppress(FileNotFoundError):
            Path(args.uds).unlink()


def run() -> None:
    asyncio.run(serve(_parse_args()))


if __name__ == "__main__":
    run()
