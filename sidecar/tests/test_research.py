"""ResearchChat streaming RPC behavior.

Covers the happy turn, resume, interrupt routing, session-failure error events,
per-turn provenance flush, and client-disconnect teardown — all offline with a
fake :class:`ResearchSession`.
"""

from __future__ import annotations

import asyncio
import contextlib
import uuid
from collections.abc import AsyncIterator, Iterable
from pathlib import Path

import grpc

from conftest import FakeOnyxStub
from onyx_sidecar.agents.research import (
    ResearchSessionEvent,
    TextDelta,
    ToolEvent,
    TurnComplete,
)
from onyx_sidecar.agents.runner import AgentRunner
from onyx_sidecar.pb.onyx.v1 import agent_pb2, agent_pb2_grpc
from onyx_sidecar.provenance import ProvenanceRecorder
from onyx_sidecar.server import AgentServicer, ResearchSessionFactory


class FakeResearchSession:
    """Scripted ResearchSession that records how it was driven."""

    def __init__(
        self,
        *,
        deltas: Iterable[str] = ("hello ", "world"),
        tools: Iterable[tuple[str, str]] = (),
        session_id: str = "sess-1",
        fail: bool = False,
        wait_for_interrupt: bool = False,
    ) -> None:
        self._deltas = list(deltas)
        self._tools = list(tools)
        self._session_id = session_id
        self._fail = fail
        self._wait_for_interrupt = wait_for_interrupt
        self.start_calls: list[str | None] = []
        self.interrupts = 0
        self.closed = False
        self.closed_event = asyncio.Event()
        self.started_event = asyncio.Event()
        self._interrupt_event = asyncio.Event()

    async def start(self, session_id: str | None) -> None:
        self.start_calls.append(session_id)
        self.started_event.set()

    async def send(self, text: str) -> AsyncIterator[ResearchSessionEvent]:
        if self._fail:
            raise RuntimeError("session boom")
        for delta in self._deltas:
            yield TextDelta(delta)
        for tool_name, summary in self._tools:
            yield ToolEvent(tool_name, summary)
        if self._wait_for_interrupt:
            await self._interrupt_event.wait()
        yield TurnComplete(self._session_id)

    async def interrupt(self) -> None:
        self.interrupts += 1
        self._interrupt_event.set()

    async def close(self) -> None:
        self.closed = True
        self.closed_event.set()


class _SpyRecorder(ProvenanceRecorder):
    """ProvenanceRecorder that counts ``flush`` calls."""

    def __init__(self, stub: FakeOnyxStub) -> None:
        super().__init__(stub)  # type: ignore[arg-type]
        self.flush_calls = 0

    async def flush(self) -> None:
        self.flush_calls += 1
        await super().flush()


@contextlib.asynccontextmanager
async def _research_stub(
    factory: ResearchSessionFactory,
    recorder: ProvenanceRecorder | None = None,
) -> AsyncIterator[agent_pb2_grpc.AgentServiceStub]:
    runner = AgentRunner(backend=_UnusedBackend(), model="test-model")
    servicer = AgentServicer(
        runner,
        version="test-version",
        model="test-model",
        recorder=recorder or ProvenanceRecorder(FakeOnyxStub()),  # type: ignore[arg-type]
        research_session_factory=factory,
    )
    server = grpc.aio.server()
    agent_pb2_grpc.add_AgentServiceServicer_to_server(servicer, server)
    token = uuid.uuid4().hex[:8]
    uds = f"/tmp/onyx-research-test-{token}.sock"
    server.add_insecure_port(f"unix:{uds}")
    await server.start()
    try:
        async with grpc.aio.insecure_channel(f"unix:{uds}") as channel:
            yield agent_pb2_grpc.AgentServiceStub(channel)
    finally:
        await server.stop(0)
        with contextlib.suppress(FileNotFoundError):
            Path(uds).unlink()


class _UnusedBackend:
    async def run(self, prompt: str, options: object) -> str:  # pragma: no cover
        raise AssertionError("research tests never invoke the runner backend")


def _user_text(text: str, session_id: str = "") -> agent_pb2.ResearchRequest:
    return agent_pb2.ResearchRequest(user_text=text, session_id=session_id)


def _interrupt() -> agent_pb2.ResearchRequest:
    return agent_pb2.ResearchRequest(interrupt=True)


async def _requests(
    *messages: agent_pb2.ResearchRequest,
) -> AsyncIterator[agent_pb2.ResearchRequest]:
    for message in messages:
        yield message


async def test_happy_turn_streams_deltas_then_turn_complete():
    fake = FakeResearchSession(deltas=["Hello, ", "there."], session_id="sess-42")
    async with _research_stub(lambda: fake) as stub:
        events = [
            event async for event in stub.ResearchChat(_requests(_user_text("hi")))
        ]

    deltas = [e.text_delta for e in events if e.WhichOneof("event") == "text_delta"]
    completes = [
        e.turn_complete for e in events if e.WhichOneof("event") == "turn_complete"
    ]
    assert deltas == ["Hello, ", "there."]
    assert completes == ["sess-42"]
    assert fake.start_calls == [None]


async def test_tool_activity_forwarded():
    fake = FakeResearchSession(
        deltas=["ok"], tools=[("mcp__onyx__analyze_symbol", "symbol=AAPL")]
    )
    async with _research_stub(lambda: fake) as stub:
        events = [
            event async for event in stub.ResearchChat(_requests(_user_text("go")))
        ]

    tools = [e.tool for e in events if e.WhichOneof("event") == "tool"]
    assert len(tools) == 1
    assert tools[0].tool_name == "mcp__onyx__analyze_symbol"
    assert tools[0].summary == "symbol=AAPL"


async def test_resume_passes_session_id_into_start():
    fake = FakeResearchSession()
    async with _research_stub(lambda: fake) as stub:
        async for _ in stub.ResearchChat(_requests(_user_text("hi", "resume-me"))):
            pass
    assert fake.start_calls == ["resume-me"]


async def test_interrupt_routed_to_session():
    fake = FakeResearchSession(deltas=["thinking"], wait_for_interrupt=True)
    async with _research_stub(lambda: fake) as stub:
        events = [
            event
            async for event in stub.ResearchChat(
                _requests(_user_text("go"), _interrupt())
            )
        ]

    assert fake.interrupts == 1
    assert events[-1].WhichOneof("event") == "turn_complete"


async def test_session_failure_emits_error_event_and_closes():
    fake = FakeResearchSession(fail=True)
    async with _research_stub(lambda: fake) as stub:
        events = [
            event async for event in stub.ResearchChat(_requests(_user_text("go")))
        ]

    errors = [e.error for e in events if e.WhichOneof("event") == "error"]
    assert errors == ["session boom"]
    assert fake.closed


async def test_provenance_flushed_per_turn():
    fake = FakeResearchSession(deltas=["x"], session_id="s")
    recorder = _SpyRecorder(FakeOnyxStub())
    async with _research_stub(lambda: fake, recorder) as stub:
        completes = 0
        async for event in stub.ResearchChat(
            _requests(_user_text("a"), _user_text("b"))
        ):
            if event.WhichOneof("event") == "turn_complete":
                completes += 1
    assert completes == 2
    assert recorder.flush_calls == 2


async def test_client_disconnect_tears_down_session():
    fake = FakeResearchSession(deltas=["partial"], wait_for_interrupt=True)
    async with _research_stub(lambda: fake) as stub:
        call = stub.ResearchChat(_requests(_user_text("go")))
        first = await call.read()
        assert first.WhichOneof("event") == "text_delta"
        call.cancel()
        await asyncio.wait_for(fake.closed_event.wait(), timeout=5.0)

    assert fake.closed
