"""AnalyzeSentiment, Advise, RunPostMortem, and AuditData RPC behavior.

Covers prompt construction, JSON-schema and semantic-validation retries, and
provenance context/flush wiring, all offline via ``FakeBackend`` and
``FakeOnyxStub``.
"""

from __future__ import annotations

import contextlib
import json
import uuid
from collections.abc import AsyncIterator
from pathlib import Path

import grpc
import pytest
from claude_agent_sdk import ClaudeAgentOptions

from conftest import FakeBackend, FakeOnyxStub
from onyx_sidecar.agents.runner import AgentRunner
from onyx_sidecar.pb.onyx.v1 import agent_pb2, agent_pb2_grpc, onyx_pb2
from onyx_sidecar.provenance import ProvenanceRecorder, _run_id, _stage
from onyx_sidecar.server import AgentServicer


class _ContextCapturingBackend(FakeBackend):
    """FakeBackend that also records the provenance contextvars per call."""

    def __init__(self, responses: list[str]) -> None:
        super().__init__(responses)
        self.run_ids: list[int] = []
        self.stages: list[str] = []

    async def run(self, prompt: str, options: ClaudeAgentOptions) -> str:
        self.run_ids.append(_run_id.get())
        self.stages.append(_stage.get())
        return await super().run(prompt, options)


class _SpyRecorder(ProvenanceRecorder):
    """ProvenanceRecorder that counts ``flush`` calls."""

    def __init__(self, stub: FakeOnyxStub) -> None:
        super().__init__(stub)  # type: ignore[arg-type]
        self.flush_calls = 0

    async def flush(self) -> None:
        self.flush_calls += 1
        await super().flush()


class _FailingFlushRecorder(ProvenanceRecorder):
    """ProvenanceRecorder whose ``flush`` always raises."""

    async def flush(self) -> None:
        raise RuntimeError("boom")


@contextlib.asynccontextmanager
async def _agent_stub(
    runner: AgentRunner, recorder: ProvenanceRecorder
) -> AsyncIterator[agent_pb2_grpc.AgentServiceStub]:
    servicer = AgentServicer(
        runner, version="test-version", model="test-model", recorder=recorder
    )
    server = grpc.aio.server()
    agent_pb2_grpc.add_AgentServiceServicer_to_server(servicer, server)
    token = uuid.uuid4().hex[:8]
    uds = f"/tmp/onyx-agent-server-test-{token}.sock"
    server.add_insecure_port(f"unix:{uds}")
    await server.start()
    try:
        async with grpc.aio.insecure_channel(f"unix:{uds}") as channel:
            yield agent_pb2_grpc.AgentServiceStub(channel)
    finally:
        await server.stop(0)
        with contextlib.suppress(FileNotFoundError):
            Path(uds).unlink()


def _sentiment_request() -> agent_pb2.AnalyzeSentimentRequest:
    return agent_pb2.AnalyzeSentimentRequest(
        run_id=42,
        as_of_date="2026-07-01",
        symbol="AAPL",
        direction=onyx_pb2.DIRECTION_LONG,
        promoting_signal="breakout",
        news_items=[
            agent_pb2.NewsItem(
                title="AAPL beats earnings estimates",
                publisher="Reuters",
                published_at="2026-06-30",
                summary="Strong iPhone sales drove the beat.",
            )
        ],
    )


_VALID_SENTIMENT_PAYLOAD = {
    "polarity": 0.6,
    "confidence": 0.7,
    "catalysts": ["earnings beat"],
    "summary": "Strong quarter, bullish reaction expected.",
}


async def test_analyze_sentiment_happy_path():
    backend = _ContextCapturingBackend([json.dumps(_VALID_SENTIMENT_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = _SpyRecorder(FakeOnyxStub())

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.AnalyzeSentiment(_sentiment_request())

    assert response.polarity == pytest.approx(0.6)
    assert response.confidence == pytest.approx(0.7)
    assert list(response.catalysts) == ["earnings beat"]
    assert response.summary == _VALID_SENTIMENT_PAYLOAD["summary"]

    assert backend.calls == 1
    prompt = backend.prompts[0]
    assert "AAPL" in prompt
    assert "AAPL beats earnings estimates" in prompt

    assert backend.run_ids == [42]
    assert backend.stages == ["sentiment"]
    assert recorder.flush_calls == 1


async def test_analyze_sentiment_retries_then_succeeds():
    backend = FakeBackend(["not json at all", json.dumps(_VALID_SENTIMENT_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.AnalyzeSentiment(_sentiment_request())

    assert response.polarity == pytest.approx(0.6)
    assert backend.calls == 2


async def test_analyze_sentiment_polarity_out_of_range_rejected():
    bad_payload = dict(_VALID_SENTIMENT_PAYLOAD, polarity=1.5)
    backend = FakeBackend([json.dumps(bad_payload)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        with pytest.raises(grpc.aio.AioRpcError) as excinfo:
            await stub.AnalyzeSentiment(_sentiment_request())

    assert excinfo.value.code() == grpc.StatusCode.INTERNAL
    assert backend.calls == 3


def _candidate(symbol: str, rank: int) -> onyx_pb2.Candidate:
    return onyx_pb2.Candidate(
        symbol=symbol,
        rank=rank,
        score=0.9,
        direction=onyx_pb2.DIRECTION_LONG,
        levels=onyx_pb2.Levels(
            entry_low=100.0,
            entry_high=101.0,
            stop=95.0,
            targets=[110.0, 120.0],
            risk_reward=2.5,
            hold_days_min=5,
            hold_days_max=20,
        ),
        promoting_signal="breakout",
    )


def _advise_request(*, allow_tools: bool = True) -> agent_pb2.AdviseRequest:
    return agent_pb2.AdviseRequest(
        run_id=7,
        as_of_date="2026-07-01",
        candidates=[_candidate("AAPL", 1), _candidate("MSFT", 2)],
        macro=onyx_pb2.MacroContext(
            trend_regime="uptrend",
            realized_vol_pct=12.5,
            vol_regime="low",
            sector_relative_strength={"XLK": 1.2},
        ),
        min_picks=1,
        max_picks=2,
        allow_tools=allow_tools,
    )


_VALID_ADVISE_PAYLOAD = {
    "picks": [
        {
            "symbol": "AAPL",
            "rank": 1,
            "narrative_md": "Strong setup with score 0.9.",
            "flags": [],
        },
        {
            "symbol": "MSFT",
            "rank": 2,
            "narrative_md": "Solid but slightly weaker.",
            "flags": ["counter-trend vs macro regime"],
        },
    ],
    "market_note": "Uptrend regime with low realized vol.",
}


async def test_advise_happy_path():
    backend = _ContextCapturingBackend([json.dumps(_VALID_ADVISE_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = _SpyRecorder(FakeOnyxStub())

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.Advise(_advise_request())

    assert [p.symbol for p in response.picks] == ["AAPL", "MSFT"]
    assert [p.rank for p in response.picks] == [1, 2]
    assert list(response.picks[1].flags) == ["counter-trend vs macro regime"]
    assert response.market_note == _VALID_ADVISE_PAYLOAD["market_note"]

    assert backend.run_ids == [7]
    assert backend.stages == ["advisory"]
    assert recorder.flush_calls == 1


async def test_advise_semantic_failure_retries_then_internal():
    bad_payload = {
        "picks": [
            {"symbol": "AAPL", "rank": 1, "narrative_md": "x", "flags": []},
            {"symbol": "MSFT", "rank": 1, "narrative_md": "y", "flags": []},
        ],
        "market_note": "note",
    }
    backend = FakeBackend([json.dumps(bad_payload)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        with pytest.raises(grpc.aio.AioRpcError) as excinfo:
            await stub.Advise(_advise_request())

    details = excinfo.value.details()
    assert excinfo.value.code() == grpc.StatusCode.INTERNAL
    assert details is not None
    assert "permutation" in details
    assert backend.calls == 3


async def test_advise_allow_tools_false_reaches_build_options():
    backend = FakeBackend([json.dumps(_VALID_ADVISE_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        await stub.Advise(_advise_request(allow_tools=False))

    assert backend.last_options is not None
    assert "mcp__massive" not in backend.last_options.allowed_tools
    assert "mcp__onyx" in backend.last_options.allowed_tools


async def test_provenance_flush_failure_does_not_fail_rpc():
    backend = FakeBackend([json.dumps(_VALID_SENTIMENT_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = _FailingFlushRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.AnalyzeSentiment(_sentiment_request())

    assert response.polarity == pytest.approx(0.6)


def _postmortem_request(*, run_id: int | None = 42) -> agent_pb2.PostMortemRequest:
    request = agent_pb2.PostMortemRequest(as_of_date="2026-07-01")
    if run_id is not None:
        request.run_id = run_id
    return request


_VALID_POSTMORTEM_PAYLOAD = {
    "report_md": "# Post-Mortem\n\nReviewed 3 outcomes.",
    "lessons": [
        {
            "category": "exit-timing",
            "finding": "Stops were too tight during high-vol regimes.",
            "evidence": ["get_outcomes: run 42, AAPL, stopped after 2 sessions"],
            "confidence": 0.6,
        }
    ],
}


async def test_run_post_mortem_happy_path():
    backend = _ContextCapturingBackend([json.dumps(_VALID_POSTMORTEM_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = _SpyRecorder(FakeOnyxStub())

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.RunPostMortem(_postmortem_request())

    assert response.report_md == _VALID_POSTMORTEM_PAYLOAD["report_md"]
    assert len(response.lessons) == 1
    lesson = response.lessons[0]
    assert lesson.category == "exit-timing"
    assert lesson.finding == _VALID_POSTMORTEM_PAYLOAD["lessons"][0]["finding"]
    assert list(lesson.evidence) == _VALID_POSTMORTEM_PAYLOAD["lessons"][0]["evidence"]
    assert lesson.confidence == pytest.approx(0.6)

    assert backend.run_ids == [42]
    assert backend.stages == ["postmortem"]
    assert recorder.flush_calls == 1

    # Backward-looking review: post-entry evidence needs live market data, so
    # the postmortem role must carry massive tools alongside onyx.
    assert backend.last_options is not None
    assert "mcp__massive" in backend.last_options.allowed_tools
    assert "mcp__onyx" in backend.last_options.allowed_tools


async def test_run_post_mortem_all_outcomes_when_run_id_unset():
    backend = _ContextCapturingBackend([json.dumps(_VALID_POSTMORTEM_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        await stub.RunPostMortem(_postmortem_request(run_id=None))

    assert backend.run_ids == [0]
    assert "All resolved outcomes" in backend.prompts[0]


async def test_run_post_mortem_retries_then_succeeds():
    backend = FakeBackend(["not json at all", json.dumps(_VALID_POSTMORTEM_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.RunPostMortem(_postmortem_request())

    assert response.report_md == _VALID_POSTMORTEM_PAYLOAD["report_md"]
    assert backend.calls == 2


async def test_run_post_mortem_confidence_out_of_range_rejected():
    bad_payload = json.loads(json.dumps(_VALID_POSTMORTEM_PAYLOAD))
    bad_payload["lessons"][0]["confidence"] = 1.5
    backend = FakeBackend([json.dumps(bad_payload)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        with pytest.raises(grpc.aio.AioRpcError) as excinfo:
            await stub.RunPostMortem(_postmortem_request())

    assert excinfo.value.code() == grpc.StatusCode.INTERNAL
    assert backend.calls == 3


def _audit_request(*, symbols: list[str] | None = None) -> agent_pb2.AuditDataRequest:
    return agent_pb2.AuditDataRequest(
        symbols=["AAPL", "MSFT"] if symbols is None else symbols,
        from_date="2026-06-01",
        to_date="2026-07-01",
    )


_VALID_AUDIT_PAYLOAD = {
    "summary_md": "# Data Audit\n\nChecked AAPL and MSFT; both mostly clean.",
    "findings": [
        {
            "symbol": "AAPL",
            "kind": "gap",
            "detail": (
                "Our store has no bar for 2026-06-03; Massive shows a regular "
                "trading day (close 191.20, volume 42.1M)."
            ),
            "severity": "warning",
        }
    ],
}


async def test_audit_data_happy_path():
    backend = _ContextCapturingBackend([json.dumps(_VALID_AUDIT_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = _SpyRecorder(FakeOnyxStub())

    async with _agent_stub(runner, recorder) as stub:
        response = await stub.AuditData(_audit_request())

    assert response.summary_md == _VALID_AUDIT_PAYLOAD["summary_md"]
    assert len(response.findings) == 1
    finding = response.findings[0]
    assert finding.symbol == "AAPL"
    assert finding.kind == "gap"
    assert finding.severity == "warning"

    assert backend.run_ids == [0]
    assert backend.stages == ["audit"]
    assert recorder.flush_calls == 1
    assert backend.last_options is not None
    assert "mcp__massive" in backend.last_options.allowed_tools
    assert "mcp__onyx" in backend.last_options.allowed_tools


async def test_audit_data_empty_symbols_prompts_for_sample():
    backend = _ContextCapturingBackend([json.dumps(_VALID_AUDIT_PAYLOAD)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        await stub.AuditData(_audit_request(symbols=[]))

    assert "representative sample" in backend.prompts[0]


async def test_audit_data_severity_enum_enforced():
    bad_payload = json.loads(json.dumps(_VALID_AUDIT_PAYLOAD))
    bad_payload["findings"][0]["severity"] = "critical"
    backend = FakeBackend([json.dumps(bad_payload)])
    runner = AgentRunner(backend=backend, model="test-model")
    recorder = ProvenanceRecorder(FakeOnyxStub())  # type: ignore[arg-type]

    async with _agent_stub(runner, recorder) as stub:
        with pytest.raises(grpc.aio.AioRpcError) as excinfo:
            await stub.AuditData(_audit_request())

    details = excinfo.value.details()
    assert excinfo.value.code() == grpc.StatusCode.INTERNAL
    assert details is not None
    assert "severity" in details
    assert backend.calls == 3
