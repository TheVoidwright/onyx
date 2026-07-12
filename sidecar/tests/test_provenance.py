"""Provenance hook record shaping and batch flushing."""

from __future__ import annotations

import hashlib
import json

from conftest import FakeOnyxStub, post_tool_use_event
from onyx_sidecar.provenance import ProvenanceRecorder, provenance_context


async def test_record_shaping_and_capping():
    stub = FakeOnyxStub()
    recorder = ProvenanceRecorder(stub)  # type: ignore[arg-type]
    big_response = "x" * (100 * 1024)
    event = post_tool_use_event("mcp__onyx__list_runs", {"limit": 5}, big_response)

    with provenance_context(run_id=42, stage="sentiment"):
        await recorder.record(event)
        await recorder.flush()

    assert len(stub.provenance_batches) == 1
    (record,) = stub.provenance_batches[0]
    assert record.run_id == 42
    assert record.stage == "sentiment"
    assert record.tool_name == "mcp__onyx__list_runs"
    assert json.loads(record.args_json) == {"limit": 5}

    full_json = json.dumps(big_response, sort_keys=True, default=str)
    assert record.result_digest == hashlib.sha256(full_json.encode()).hexdigest()
    assert len(record.result_json.encode()) <= 64 * 1024


async def test_batch_auto_flushes_at_threshold():
    stub = FakeOnyxStub()
    recorder = ProvenanceRecorder(stub, batch_size=2)  # type: ignore[arg-type]
    event = post_tool_use_event("mcp__onyx__get_report", {}, {"ok": True})

    with provenance_context(run_id=1, stage="postmortem"):
        await recorder.record(event)
        assert stub.provenance_batches == []
        await recorder.record(event)

    assert len(stub.provenance_batches) == 1
    assert len(stub.provenance_batches[0]) == 2


async def test_flush_without_records_is_noop():
    stub = FakeOnyxStub()
    recorder = ProvenanceRecorder(stub)  # type: ignore[arg-type]
    await recorder.flush()
    assert stub.provenance_batches == []
