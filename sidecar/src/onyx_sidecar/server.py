"""AgentService servicer.

``Ping`` answers with the sidecar version and configured model.
``AnalyzeSentiment``, ``Advise``, ``RunPostMortem``, and ``AuditData`` each
build a per-request prompt, run it through the :class:`AgentRunner`, and map
the validated JSON onto the response message. ``ResearchChat`` is the
streaming multi-turn RPC and is handled separately below.
"""

from __future__ import annotations

import asyncio
import contextlib
import json
import logging
from collections.abc import AsyncIterator, Callable, Iterable, Sequence
from typing import Any

import grpc

from onyx_sidecar.agents.research import (
    ResearchSession,
    ResearchSessionEvent,
    SdkResearchSession,
    SessionError,
    TextDelta,
    ToolEvent,
    TurnComplete,
)
from onyx_sidecar.agents.runner import AgentRunner
from onyx_sidecar.pb.onyx.v1 import agent_pb2, agent_pb2_grpc, onyx_pb2
from onyx_sidecar.provenance import ProvenanceRecorder, provenance_context
from onyx_sidecar.schemas import (
    ADVISE_SCHEMA,
    AUDIT_SCHEMA,
    AUDIT_SEVERITIES,
    POSTMORTEM_SCHEMA,
    SENTIMENT_SCHEMA,
    SchemaError,
)

ResearchSessionFactory = Callable[[], ResearchSession]

_logger = logging.getLogger(__name__)

_DIRECTION_LABELS = {
    onyx_pb2.DIRECTION_LONG: "long",
    onyx_pb2.DIRECTION_SHORT: "short",
}


class AgentServicer(agent_pb2_grpc.AgentServiceServicer):
    """Serves ``AgentService`` over the Unix domain socket."""

    def __init__(
        self,
        runner: AgentRunner,
        *,
        version: str,
        model: str,
        recorder: ProvenanceRecorder,
        research_session_factory: ResearchSessionFactory | None = None,
    ) -> None:
        self._runner = runner
        self._version = version
        self._model = model
        self._recorder = recorder
        self._research_session_factory: ResearchSessionFactory = (
            research_session_factory or (lambda: SdkResearchSession(runner=runner))
        )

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
        prompt = _build_sentiment_prompt(request)
        with provenance_context(request.run_id, "sentiment"):
            try:
                result = await self._runner.run_structured(
                    "sentiment", prompt, schema=SENTIMENT_SCHEMA
                )
            except SchemaError as exc:
                await context.abort(grpc.StatusCode.INTERNAL, str(exc))
                return agent_pb2.AnalyzeSentimentResponse()
            finally:
                await self._flush_provenance()
        return agent_pb2.AnalyzeSentimentResponse(
            polarity=result["polarity"],
            confidence=result["confidence"],
            catalysts=list(result["catalysts"]),
            summary=result["summary"],
        )

    async def Advise(
        self,
        request: agent_pb2.AdviseRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.AdviseResponse:
        prompt = _build_advise_prompt(request)
        candidate_symbols = [candidate.symbol for candidate in request.candidates]
        min_picks, max_picks = request.min_picks, request.max_picks

        def _validate(value: Any) -> None:
            _validate_picks(value, candidate_symbols, min_picks, max_picks)

        with provenance_context(request.run_id, "advisory"):
            try:
                result = await self._runner.run_structured(
                    "advisor",
                    prompt,
                    schema=ADVISE_SCHEMA,
                    allow_tools=request.allow_tools,
                    extra_validate=_validate,
                )
            except SchemaError as exc:
                await context.abort(grpc.StatusCode.INTERNAL, str(exc))
                return agent_pb2.AdviseResponse()
            finally:
                await self._flush_provenance()
        picks = [
            agent_pb2.Pick(
                symbol=pick["symbol"],
                rank=pick["rank"],
                narrative_md=pick["narrative_md"],
                flags=list(pick["flags"]),
            )
            for pick in result["picks"]
        ]
        return agent_pb2.AdviseResponse(picks=picks, market_note=result["market_note"])

    async def RunPostMortem(
        self,
        request: agent_pb2.PostMortemRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.PostMortemResponse:
        prompt = _build_postmortem_prompt(request)
        with provenance_context(request.run_id or 0, "postmortem"):
            try:
                result = await self._runner.run_structured(
                    "postmortem", prompt, schema=POSTMORTEM_SCHEMA
                )
            except SchemaError as exc:
                await context.abort(grpc.StatusCode.INTERNAL, str(exc))
                return agent_pb2.PostMortemResponse()
            finally:
                await self._flush_provenance()
        lessons = [
            agent_pb2.Lesson(
                category=lesson["category"],
                finding=lesson["finding"],
                evidence=list(lesson["evidence"]),
                confidence=lesson["confidence"],
            )
            for lesson in result["lessons"]
        ]
        return agent_pb2.PostMortemResponse(
            report_md=result["report_md"], lessons=lessons
        )

    async def AuditData(
        self,
        request: agent_pb2.AuditDataRequest,
        context: grpc.aio.ServicerContext,
    ) -> agent_pb2.AuditDataResponse:
        prompt = _build_audit_prompt(request)
        with provenance_context(0, "audit"):
            try:
                result = await self._runner.run_structured(
                    "auditor",
                    prompt,
                    schema=AUDIT_SCHEMA,
                    extra_validate=_validate_audit_findings,
                )
            except SchemaError as exc:
                await context.abort(grpc.StatusCode.INTERNAL, str(exc))
                return agent_pb2.AuditDataResponse()
            finally:
                await self._flush_provenance()
        findings = [
            agent_pb2.AuditFinding(
                symbol=finding["symbol"],
                kind=finding["kind"],
                detail=finding["detail"],
                severity=finding["severity"],
            )
            for finding in result["findings"]
        ]
        return agent_pb2.AuditDataResponse(
            findings=findings, summary_md=result["summary_md"]
        )

    async def ResearchChat(
        self,
        request_iterator: AsyncIterator[agent_pb2.ResearchRequest],
        context: grpc.aio.ServicerContext,
    ) -> AsyncIterator[agent_pb2.ResearchEvent]:
        session = self._research_session_factory()
        turns: asyncio.Queue[str | None] = asyncio.Queue()
        started = False

        async def _pump_requests() -> None:
            nonlocal started
            async for request in request_iterator:
                kind = request.WhichOneof("msg")
                if kind == "user_text":
                    if not started:
                        await session.start(request.session_id or None)
                        started = True
                    await turns.put(request.user_text)
                elif kind == "interrupt" and started:
                    await session.interrupt()
            await turns.put(None)

        with provenance_context(0, "research"):
            pump = asyncio.create_task(_pump_requests())
            try:
                while True:
                    text = await turns.get()
                    if text is None:
                        break
                    try:
                        async for event in session.send(text):
                            yield _to_research_event(event)
                    except asyncio.CancelledError:
                        raise
                    except Exception as exc:  # noqa: BLE001 - surface as an event
                        _logger.warning("research turn failed", exc_info=True)
                        yield agent_pb2.ResearchEvent(error=str(exc))
                        break
                    finally:
                        await self._flush_provenance()
            finally:
                pump.cancel()
                with contextlib.suppress(asyncio.CancelledError):
                    await pump
                await session.close()

    async def _flush_provenance(self) -> None:
        try:
            await self._recorder.flush()
        except Exception:
            _logger.warning("provenance flush failed", exc_info=True)


def _to_research_event(event: ResearchSessionEvent) -> agent_pb2.ResearchEvent:
    match event:
        case TextDelta(text=text):
            return agent_pb2.ResearchEvent(text_delta=text)
        case ToolEvent(tool_name=tool_name, summary=summary):
            return agent_pb2.ResearchEvent(
                tool=agent_pb2.ToolActivity(tool_name=tool_name, summary=summary)
            )
        case TurnComplete(session_id=session_id):
            return agent_pb2.ResearchEvent(turn_complete=session_id)
        case SessionError(message=message):
            return agent_pb2.ResearchEvent(error=message)


async def _unimplemented(context: grpc.aio.ServicerContext, name: str) -> None:
    await context.abort(
        grpc.StatusCode.UNIMPLEMENTED,
        f"{name} is not implemented yet",
    )


def _direction_label(direction: onyx_pb2.Direction) -> str:
    return _DIRECTION_LABELS.get(direction, "unspecified")


def _format_news_items(items: Iterable[agent_pb2.NewsItem]) -> str:
    items = list(items)
    if not items:
        return "(no recent news items)"
    lines = []
    for item in items:
        lines.append(
            f"- {item.title}\n"
            f"  publisher: {item.publisher} | published_at: {item.published_at}\n"
            f"  summary: {item.summary}"
        )
    return "\n".join(lines)


def _build_sentiment_prompt(request: agent_pb2.AnalyzeSentimentRequest) -> str:
    return (
        f"Symbol: {request.symbol}\n"
        f"As-of date: {request.as_of_date}\n"
        f"Platform-selected direction: {_direction_label(request.direction)}\n"
        f"Promoting signal: {request.promoting_signal}\n\n"
        f"Recent news (newest first):\n{_format_news_items(request.news_items)}"
    )


def _levels_payload(levels: onyx_pb2.Levels) -> dict[str, Any]:
    return {
        "entry_low": levels.entry_low,
        "entry_high": levels.entry_high,
        "stop": levels.stop,
        "targets": list(levels.targets),
        "risk_reward": levels.risk_reward,
        "hold_days_min": levels.hold_days_min,
        "hold_days_max": levels.hold_days_max,
    }


def _candidate_payload(candidate: onyx_pb2.Candidate) -> dict[str, Any]:
    payload: dict[str, Any] = {
        "symbol": candidate.symbol,
        "rank": candidate.rank,
        "score": candidate.score,
        "direction": _direction_label(candidate.direction),
        "promoting_signal": candidate.promoting_signal,
        "levels": _levels_payload(candidate.levels),
    }
    if candidate.HasField("sentiment"):
        payload["sentiment"] = {
            "polarity": candidate.sentiment.polarity,
            "confidence": candidate.sentiment.confidence,
            "catalysts": list(candidate.sentiment.catalysts),
            "alignment": candidate.sentiment.alignment,
        }
    return payload


def _macro_payload(macro: onyx_pb2.MacroContext) -> dict[str, Any]:
    return {
        "trend_regime": macro.trend_regime,
        "realized_vol_pct": macro.realized_vol_pct,
        "vol_regime": macro.vol_regime,
        "sector_relative_strength": dict(macro.sector_relative_strength),
    }


def _build_advise_prompt(request: agent_pb2.AdviseRequest) -> str:
    candidates_json = json.dumps(
        [_candidate_payload(candidate) for candidate in request.candidates],
        indent=2,
    )
    macro_json = json.dumps(_macro_payload(request.macro), indent=2)
    return (
        f"As-of date: {request.as_of_date}\n"
        f"Select between {request.min_picks} and {request.max_picks} picks "
        "(inclusive) from the candidates below.\n\n"
        f"## Market context\n{macro_json}\n\n"
        f"## Candidates\n{candidates_json}"
    )


def _validate_picks(
    value: Any,
    candidate_symbols: Sequence[str],
    min_picks: int,
    max_picks: int,
) -> None:
    picks = value["picks"]
    if not min_picks <= len(picks) <= max_picks:
        raise SchemaError(
            f"picks length {len(picks)} is not within [{min_picks}, {max_picks}]"
        )
    valid_symbols = set(candidate_symbols)
    seen_symbols: set[str] = set()
    ranks: list[int] = []
    for pick in picks:
        symbol = pick["symbol"]
        if symbol not in valid_symbols:
            raise SchemaError(
                f"pick symbol '{symbol}' is not one of the request candidates"
            )
        if symbol in seen_symbols:
            raise SchemaError(f"pick symbol '{symbol}' appears more than once")
        seen_symbols.add(symbol)
        ranks.append(pick["rank"])
    if sorted(ranks) != list(range(1, len(picks) + 1)):
        raise SchemaError(
            f"pick ranks {ranks} do not form a unique permutation of 1..{len(picks)}"
        )


def _build_postmortem_prompt(request: agent_pb2.PostMortemRequest) -> str:
    if request.HasField("run_id"):
        scope = (
            f"Restricted to run_id {request.run_id}. Call get_outcomes with "
            f"run_id={request.run_id}."
        )
    else:
        scope = "All resolved outcomes. Call get_outcomes with no run_id."
    return (
        f"As-of date: {request.as_of_date}\n"
        f"Scope: {scope}\n\n"
        "Review the resolved outcomes in scope via the onyx MCP tools, joining "
        "each outcome with its originating candidate (get_candidates) to see "
        "what was actually predicted. Gather post-entry evidence (price path "
        "after entry, news around entry and resolution) via the massive MCP "
        "tools for the outcomes most worth explaining, then produce structured "
        "lessons grounded in that evidence."
    )


def _build_audit_prompt(request: agent_pb2.AuditDataRequest) -> str:
    symbols = list(request.symbols)
    if symbols:
        scope = "Symbols: " + ", ".join(symbols)
    else:
        scope = (
            "No symbols were specified. Choose a representative sample of the "
            "stored universe yourself using the onyx MCP tools (prefer symbols "
            "that appear in recent runs)."
        )
    return (
        f"{scope}\n"
        f"Date range: {request.from_date} to {request.to_date}\n\n"
        "Cross-check our stored bars for these symbols over this date range "
        "against Massive market data. Use the onyx MCP tools to inspect what "
        "we have stored and the massive MCP tools to fetch reference data for "
        "comparison. Look for gaps, split/dividend adjustment mismatches, and "
        "suspicious zero-volume runs."
    )


def _validate_audit_findings(value: Any) -> None:
    for index, finding in enumerate(value["findings"]):
        severity = finding["severity"]
        if severity not in AUDIT_SEVERITIES:
            raise SchemaError(
                f"$.findings[{index}].severity: '{severity}' is not one of "
                f"{sorted(AUDIT_SEVERITIES)}"
            )
