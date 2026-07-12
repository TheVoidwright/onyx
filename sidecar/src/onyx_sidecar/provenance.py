"""PostToolUse provenance hook.

Every agent tool call is recorded so the C++ core can audit the evidence behind
an LLM output. The active run id and stage travel through :mod:`contextvars`
set per RPC; the hook digests the tool result, caps the stored payload, and
batch-flushes :class:`ProvenanceRecord` rows to ``OnyxService.RecordProvenance``.
"""

from __future__ import annotations

import asyncio
import contextlib
import hashlib
import json
from collections.abc import Iterator
from contextvars import ContextVar
from datetime import UTC, datetime
from typing import Any

from claude_agent_sdk import HookContext, HookInput, HookJSONOutput, HookMatcher

from onyx_sidecar.pb.onyx.v1 import onyx_pb2, onyx_pb2_grpc

_MAX_RESULT_BYTES = 64 * 1024
_DEFAULT_BATCH_SIZE = 16

_run_id: ContextVar[int] = ContextVar("provenance_run_id", default=0)
_stage: ContextVar[str] = ContextVar("provenance_stage", default="")


@contextlib.contextmanager
def provenance_context(run_id: int, stage: str) -> Iterator[None]:
    """Bind ``run_id`` and ``stage`` for provenance records in this scope."""
    run_token = _run_id.set(run_id)
    stage_token = _stage.set(stage)
    try:
        yield
    finally:
        _run_id.reset(run_token)
        _stage.reset(stage_token)


def _now_iso() -> str:
    return datetime.now(tz=UTC).isoformat()


def _to_json(value: Any) -> str:
    try:
        return json.dumps(value, sort_keys=True, default=str)
    except (TypeError, ValueError):
        return json.dumps(str(value))


class ProvenanceRecorder:
    """Buffers provenance records and flushes them to ``OnyxService``."""

    def __init__(
        self,
        stub: onyx_pb2_grpc.OnyxServiceStub,
        *,
        batch_size: int = _DEFAULT_BATCH_SIZE,
    ) -> None:
        self._stub = stub
        self._batch_size = batch_size
        self._buffer: list[onyx_pb2.ProvenanceRecord] = []
        self._lock = asyncio.Lock()

    def _build_record(self, event: dict[str, Any]) -> onyx_pb2.ProvenanceRecord:
        result_json = _to_json(event.get("tool_response"))
        digest = hashlib.sha256(result_json.encode("utf-8")).hexdigest()
        return onyx_pb2.ProvenanceRecord(
            run_id=_run_id.get(),
            stage=_stage.get(),
            tool_name=event.get("tool_name", ""),
            args_json=_to_json(event.get("tool_input", {})),
            result_digest=digest,
            result_json=result_json[:_MAX_RESULT_BYTES],
            created_at=_now_iso(),
        )

    async def record(self, event: dict[str, Any]) -> None:
        async with self._lock:
            self._buffer.append(self._build_record(event))
            if len(self._buffer) >= self._batch_size:
                await self._flush_locked()

    async def flush(self) -> None:
        async with self._lock:
            await self._flush_locked()

    async def _flush_locked(self) -> None:
        if not self._buffer:
            return
        batch, self._buffer = self._buffer, []
        await self._stub.RecordProvenance(
            onyx_pb2.RecordProvenanceRequest(records=batch)
        )

    def hook_matcher(self) -> HookMatcher:
        async def _hook(
            input_data: HookInput,
            _tool_use_id: str | None,
            _context: HookContext,
        ) -> HookJSONOutput:
            await self.record(dict(input_data))
            return {}

        return HookMatcher(matcher=None, hooks=[_hook])
