"""Massive market-data MCP server (stdio) configuration.

Launched via the ``mcp_massive`` console script installed with
``uv tool install "mcp_massive @ git+https://github.com/massive-com/mcp_massive"``.
The server is only offered to agents when a key is set (``MASSIVE_API_KEY``,
falling back to ``POLYGON_API_KEY`` — same service after the rebrand); without
one we omit it entirely so no agent can attempt a live market-data call.
"""

from __future__ import annotations

from claude_agent_sdk.types import McpStdioServerConfig

SERVER_NAME = "massive"
_COMMAND = "mcp_massive"


def build_config(api_key: str | None) -> McpStdioServerConfig | None:
    """Return the stdio config for the Massive server, or ``None`` if unkeyed."""
    if not api_key:
        return None
    return {
        "type": "stdio",
        "command": _COMMAND,
        "args": [],
        "env": {"MASSIVE_API_KEY": api_key},
    }
