"""Structured single-shot agent runner.

``AgentRunner`` assembles :class:`ClaudeAgentOptions` per role, runs one query
through a pluggable :class:`AgentBackend`, and returns validated JSON. Output is
extracted, schema-checked, and retried a bounded number of times with a
corrective note. Tests inject a fake backend so nothing here touches the network
or the real SDK.
"""

from __future__ import annotations

from collections.abc import Callable
from typing import Any, Protocol

from claude_agent_sdk import (
    AssistantMessage,
    ClaudeAgentOptions,
    HookMatcher,
    McpServerConfig,
    ResultMessage,
    TextBlock,
    query,
)

from onyx_sidecar.agents.roles import Role, get_role
from onyx_sidecar.mcp import massive
from onyx_sidecar.schemas import Schema, SchemaError, extract_json, validate

_DEFAULT_MAX_RETRIES = 2


class AgentBackend(Protocol):
    """Runs one agent query and returns its final text output."""

    async def run(self, prompt: str, options: ClaudeAgentOptions) -> str: ...


class SdkBackend:
    """Real backend: drives ``claude_agent_sdk.query`` to completion."""

    async def run(self, prompt: str, options: ClaudeAgentOptions) -> str:
        result_text: str | None = None
        assistant_text: list[str] = []
        async for message in query(prompt=prompt, options=options):
            if isinstance(message, ResultMessage):
                if message.result is not None:
                    result_text = message.result
            elif isinstance(message, AssistantMessage):
                assistant_text.extend(
                    block.text
                    for block in message.content
                    if isinstance(block, TextBlock)
                )
        if result_text is not None:
            return result_text
        return "\n".join(assistant_text)


class AgentRunner:
    """Assembles per-role options and returns validated structured output."""

    def __init__(
        self,
        *,
        backend: AgentBackend,
        model: str,
        mcp_servers: dict[str, McpServerConfig] | None = None,
        provenance_hook: HookMatcher | None = None,
        max_retries: int = _DEFAULT_MAX_RETRIES,
    ) -> None:
        self._backend = backend
        self._model = model
        self._mcp_servers = mcp_servers or {}
        self._provenance_hook = provenance_hook
        self._max_retries = max_retries

    def build_options(self, role: Role, *, allow_tools: bool) -> ClaudeAgentOptions:
        allowed_tools = list(role.allowed_tools)
        if not allow_tools:
            allowed_tools = [
                name for name in allowed_tools if name != f"mcp__{massive.SERVER_NAME}"
            ]
        servers = {
            name: config
            for name, config in self._mcp_servers.items()
            if any(tool == f"mcp__{name}" for tool in allowed_tools)
        }
        return ClaudeAgentOptions(
            system_prompt=role.system_prompt(),
            allowed_tools=allowed_tools,
            mcp_servers=servers,
            hooks=(
                {"PostToolUse": [self._provenance_hook]}
                if self._provenance_hook is not None
                else None
            ),
            max_turns=role.max_turns,
            model=self._model,
            permission_mode="bypassPermissions",
            setting_sources=None,
        )

    async def run_structured(
        self,
        role_name: str,
        prompt: str,
        *,
        schema: Schema,
        allow_tools: bool = True,
        extra_validate: Callable[[Any], None] | None = None,
    ) -> dict[str, Any]:
        """Run ``role_name`` and return output validated against ``schema``.

        ``extra_validate`` runs after schema validation on each attempt. It
        should raise :class:`SchemaError` to describe a semantic violation
        that plain JSON-Schema checks can't express (e.g. cross-field
        invariants); that error feeds back into the same retry loop as a
        schema failure.
        """
        role = get_role(role_name)
        options = self.build_options(role, allow_tools=allow_tools)
        attempt_prompt = prompt
        last_error: SchemaError | None = None
        for _ in range(self._max_retries + 1):
            text = await self._backend.run(attempt_prompt, options)
            try:
                value = extract_json(text)
                validate(value, schema)
                if extra_validate is not None:
                    extra_validate(value)
                return value
            except SchemaError as exc:
                last_error = exc
                attempt_prompt = (
                    f"{prompt}\n\nYour previous reply was rejected: {exc}. "
                    "Return one JSON object that satisfies the schema, nothing else."
                )
        raise SchemaError(
            f"agent '{role_name}' failed schema validation after "
            f"{self._max_retries + 1} attempts: {last_error}"
        )
