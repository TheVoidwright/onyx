"""Ping over a real UDS grpc.aio server built by the entrypoint wiring."""

from __future__ import annotations

import argparse
import contextlib
import uuid
from collections.abc import Iterator
from pathlib import Path

import grpc
import pytest

from onyx_sidecar import __version__, main
from onyx_sidecar.pb.onyx.v1 import agent_pb2, agent_pb2_grpc


@contextlib.contextmanager
def _short_socket_args() -> Iterator[argparse.Namespace]:
    # Unix socket paths are capped near 104 chars, so avoid deep tmp_path dirs.
    token = uuid.uuid4().hex[:8]
    uds = f"/tmp/onyx-agent-{token}.sock"
    core_uds = f"/tmp/onyx-core-{token}.sock"
    try:
        yield argparse.Namespace(uds=uds, core_uds=core_uds, model="test-model")
    finally:
        for path in (uds, core_uds):
            with contextlib.suppress(FileNotFoundError):
                Path(path).unlink()


async def test_ping_answers_version_and_model():
    with _short_socket_args() as args:
        server, core_channel = main.build_server(args)
        await server.start()
        try:
            async with grpc.aio.insecure_channel(f"unix:{args.uds}") as channel:
                stub = agent_pb2_grpc.AgentServiceStub(channel)
                response = await stub.Ping(agent_pb2.PingRequest())
                assert response.version == __version__
                assert response.model == "test-model"
        finally:
            await server.stop(0)
            await core_channel.close()


async def test_unimplemented_rpc_returns_unimplemented():
    with _short_socket_args() as args:
        server, core_channel = main.build_server(args)
        await server.start()
        try:
            async with grpc.aio.insecure_channel(f"unix:{args.uds}") as channel:
                stub = agent_pb2_grpc.AgentServiceStub(channel)
                with pytest.raises(grpc.aio.AioRpcError) as excinfo:
                    await stub.RunPostMortem(agent_pb2.PostMortemRequest())
                assert excinfo.value.code() == grpc.StatusCode.UNIMPLEMENTED
        finally:
            await server.stop(0)
            await core_channel.close()
