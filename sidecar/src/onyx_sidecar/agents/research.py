"""Interactive research session abstraction.

A :class:`ResearchSession` drives one multi-turn conversation. ``start`` opens
the session (optionally resuming a prior one), ``send`` runs a single user turn
and streams typed events back, ``interrupt`` cancels the in-flight turn, and
``close`` tears the session down. The SDK implementation wraps
:class:`ClaudeSDKClient` with the ``researcher`` role's options; tests supply a
fake session so nothing here touches the network.
"""

from __future__ import annotations

from collections.abc import AsyncIterator
from dataclasses import dataclass, replace
from typing import Protocol

from claude_agent_sdk import (
    AssistantMessage,
    ClaudeSDKClient,
    ResultMessage,
    TextBlock,
    ToolUseBlock,
)

from onyx_sidecar.agents.roles import get_role
from onyx_sidecar.agents.runner import AgentRunner

_MAX_SUMMARY_CHARS = 160


@dataclass(frozen=True)
class TextDelta:
    """A chunk of assistant-authored text."""

    text: str


@dataclass(frozen=True)
class ToolEvent:
    """A tool invocation, surfaced for visibility."""

    tool_name: str
    summary: str


@dataclass(frozen=True)
class TurnComplete:
    """End of a turn, carrying the (possibly newly assigned) session id."""

    session_id: str


@dataclass(frozen=True)
class SessionError:
    """A turn-level error message; the session stays usable."""

    message: str


ResearchSessionEvent = TextDelta | ToolEvent | TurnComplete | SessionError


class ResearchSession(Protocol):
    """One interactive research conversation."""

    async def start(self, session_id: str | None) -> None:
        """Open the session, resuming ``session_id`` when provided."""
        ...

    def send(self, text: str) -> AsyncIterator[ResearchSessionEvent]:
        """Run one user turn, streaming typed events until it completes."""
        ...

    async def interrupt(self) -> None:
        """Cancel the in-flight turn, if any."""
        ...

    async def close(self) -> None:
        """Release the session's resources."""
        ...


def summarize_tool_input(tool_name: str, tool_input: dict[str, object]) -> str:
    """Render a one-line summary of a tool call's input."""
    if not tool_input:
        return tool_name
    parts = [f"{key}={_render_value(value)}" for key, value in tool_input.items()]
    summary = ", ".join(parts)
    if len(summary) > _MAX_SUMMARY_CHARS:
        summary = summary[: _MAX_SUMMARY_CHARS - 1] + "…"
    return summary


def _render_value(value: object) -> str:
    text = str(value)
    text = " ".join(text.split())
    if len(text) > 60:
        text = text[:59] + "…"
    return text


class SdkResearchSession:
    """Drives :class:`ClaudeSDKClient` for the ``researcher`` role."""

    def __init__(self, *, runner: AgentRunner, role_name: str = "researcher") -> None:
        self._runner = runner
        self._role = get_role(role_name)
        self._client: ClaudeSDKClient | None = None
        self._session_id: str | None = None

    async def start(self, session_id: str | None) -> None:
        options = self._runner.build_options(self._role, allow_tools=True)
        if session_id:
            options = replace(options, resume=session_id)
        self._session_id = session_id
        client = ClaudeSDKClient(options)
        await client.connect()
        self._client = client

    async def send(self, text: str) -> AsyncIterator[ResearchSessionEvent]:
        if self._client is None:
            raise RuntimeError("send() called before start()")
        await self._client.query(text)
        async for message in self._client.receive_response():
            if isinstance(message, AssistantMessage):
                for block in message.content:
                    if isinstance(block, TextBlock):
                        if block.text:
                            yield TextDelta(block.text)
                    elif isinstance(block, ToolUseBlock):
                        yield ToolEvent(
                            block.name, summarize_tool_input(block.name, block.input)
                        )
            elif isinstance(message, ResultMessage):
                self._session_id = message.session_id
                if message.is_error:
                    yield SessionError(
                        message.result or message.subtype or "agent turn failed"
                    )
                yield TurnComplete(message.session_id)
                return

    async def interrupt(self) -> None:
        if self._client is not None:
            await self._client.interrupt()

    async def close(self) -> None:
        if self._client is not None:
            await self._client.disconnect()
            self._client = None
