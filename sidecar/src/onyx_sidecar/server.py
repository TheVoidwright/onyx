"""AgentService servicer.

``Ping`` answers with the sidecar version and configured model. Every other RPC
returns ``UNIMPLEMENTED`` for now — later waves fill them in — but the servicer
already holds an :class:`AgentRunner` so the wiring pattern is in place.
"""

from __future__ import annotations

from collections.abc import AsyncIterator

import grpc

from onyx_sidecar.agents.runner import AgentRunner
from onyx_sidecar.pb.onyx.v1 import agent_pb2, agent_pb2_grpc


class AgentServicer(agent_pb2_grpc.AgentServiceServicer):
    """Serves ``AgentService`` over the Unix domain socket."""

    def __init__(self, runner: AgentRunner, *, version: str, model: str) -> None:
        self._runner = runner
        self._version = version
        self._model = model

    async def Ping(
        self,
        request: agent_pb2.PingRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.PingResponse:
        return agent_pb2.PingResponse(version=self._version, model=self._model)

    async def AnalyzeSentiment(
        self,
        request: agent_pb2.AnalyzeSentimentRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.AnalyzeSentimentResponse:
        await _unimplemented(context, "AnalyzeSentiment")
        return agent_pb2.AnalyzeSentimentResponse()

    async def Advise(
        self,
        request: agent_pb2.AdviseRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.AdviseResponse:
        await _unimplemented(context, "Advise")
        return agent_pb2.AdviseResponse()

    async def RunPostMortem(
        self,
        request: agent_pb2.PostMortemRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.PostMortemResponse:
        await _unimplemented(context, "RunPostMortem")
        return agent_pb2.PostMortemResponse()

    async def AuditData(
        self,
        request: agent_pb2.AuditDataRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.AuditDataResponse:
        await _unimplemented(context, "AuditData")
        return agent_pb2.AuditDataResponse()

    async def ResearchChat(
        self,
        request_iterator: AsyncIterator[agent_pb2.ResearchRequest],
        context: grpc.aio.ServicerContext,
    ) -> AsyncIterator[agent_pb2.ResearchEvent]:
        await _unimplemented(context, "ResearchChat")
        return
        yield  # pragma: no cover - marks this an async generator


async def _unimplemented(context: grpc.aio.ServicerContext, name: str) -> None:
    await context.abort(
        grpc.StatusCode.UNIMPLEMENTED,
        f"{name} is not implemented yet",
    )
