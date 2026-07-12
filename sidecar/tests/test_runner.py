"""AgentRunner happy path, bounded retry, and tool gating."""

from __future__ import annotations

import json

import pytest

from conftest import FakeBackend
from onyx_sidecar.agents.roles import get_role
from onyx_sidecar.agents.runner import AgentRunner
from onyx_sidecar.schemas import SchemaError

_SCHEMA = {
    "type": "object",
    "required": ["polarity", "confidence"],
    "properties": {
        "polarity": {"type": "number"},
        "confidence": {"type": "number"},
    },
}


def _runner(backend: FakeBackend) -> AgentRunner:
    return AgentRunner(backend=backend, model="test-model")


async def test_run_structured_happy_path():
    payload = {"polarity": 0.4, "confidence": 0.8}
    backend = FakeBackend([f"Here is the result: {json.dumps(payload)}"])
    result = await _runner(backend).run_structured(
        "sentiment", "prompt", schema=_SCHEMA
    )
    assert result == payload
    assert backend.calls == 1


async def test_run_structured_retries_then_succeeds():
    payload = {"polarity": -0.2, "confidence": 0.5}
    backend = FakeBackend(["not json at all", json.dumps(payload)])
    result = await _runner(backend).run_structured(
        "sentiment", "prompt", schema=_SCHEMA
    )
    assert result == payload
    assert backend.calls == 2


async def test_run_structured_exhausts_retries():
    backend = FakeBackend(["nope"])
    with pytest.raises(SchemaError):
        await _runner(backend).run_structured("sentiment", "prompt", schema=_SCHEMA)
    assert backend.calls == 3


async def test_pipeline_role_drops_market_data_when_tools_disallowed():
    runner = _runner(FakeBackend(["{}"]))
    advisor = get_role("advisor")
    options = runner.build_options(advisor, allow_tools=False)
    assert "mcp__massive" not in options.allowed_tools
    assert "mcp__onyx" in options.allowed_tools


async def test_pipeline_roles_have_no_bash_or_file_tools():
    for name in ("sentiment", "advisor"):
        role = get_role(name)
        assert all(tool.startswith("mcp__") for tool in role.allowed_tools)
