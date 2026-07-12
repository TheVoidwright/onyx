"""Agent role registry.

Each role fixes a system prompt, an MCP tool allowlist, and a turn budget.
Pipeline roles (``sentiment``, ``advisor``) run on walk-forward data and must
never touch Bash or the filesystem, so their allowlists carry MCP tools only.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path

from onyx_sidecar.mcp import massive, onyx_tools

_PROMPTS_DIR = Path(__file__).resolve().parent.parent / "prompts"

_ONYX_TOOLS = f"mcp__{onyx_tools.SERVER_NAME}"
_MASSIVE_TOOLS = f"mcp__{massive.SERVER_NAME}"


@dataclass(frozen=True)
class Role:
    """A named agent configuration."""

    name: str
    prompt_file: str
    allowed_tools: list[str] = field(default_factory=list)
    max_turns: int = 6

    def system_prompt(self) -> str:
        return (_PROMPTS_DIR / self.prompt_file).read_text()


ROLES: dict[str, Role] = {
    "sentiment": Role(
        name="sentiment",
        prompt_file="sentiment.md",
        allowed_tools=[_ONYX_TOOLS],
        max_turns=4,
    ),
    "advisor": Role(
        name="advisor",
        prompt_file="advisor.md",
        allowed_tools=[_ONYX_TOOLS, _MASSIVE_TOOLS],
        max_turns=6,
    ),
    "postmortem": Role(
        name="postmortem",
        prompt_file="postmortem.md",
        # Backward-looking: reviewing resolved outcomes against what actually
        # happened afterward is exactly what massive's post-entry price/news
        # data is for, unlike the forward-looking pipeline roles.
        allowed_tools=[_ONYX_TOOLS, _MASSIVE_TOOLS],
        max_turns=8,
    ),
    "auditor": Role(
        name="auditor",
        prompt_file="auditor.md",
        allowed_tools=[_ONYX_TOOLS, _MASSIVE_TOOLS],
        max_turns=8,
    ),
    "researcher": Role(
        name="researcher",
        prompt_file="researcher.md",
        allowed_tools=[_ONYX_TOOLS, _MASSIVE_TOOLS],
        max_turns=12,
    ),
}


def get_role(name: str) -> Role:
    try:
        return ROLES[name]
    except KeyError:
        raise KeyError(f"unknown agent role: {name}") from None
