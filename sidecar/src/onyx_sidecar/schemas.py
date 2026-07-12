"""JSON extraction and lightweight schema validation for agent outputs.

The runner asks agents for a single JSON object. Model output often wraps that
object in prose or a fenced code block, so :func:`extract_json` recovers the
first balanced object, and :func:`validate` checks it against a minimal
JSON-Schema subset (``type``, ``properties``, ``required``, ``items``).
"""

from __future__ import annotations

import json
from typing import Any

Schema = dict[str, Any]

_JSON_TYPES: dict[str, type | tuple[type, ...]] = {
    "object": dict,
    "array": list,
    "string": str,
    "number": (int, float),
    "integer": int,
    "boolean": bool,
    "null": type(None),
}


class SchemaError(Exception):
    """Raised when agent output cannot be extracted or fails validation."""


def extract_json(text: str) -> Any:
    """Return the first balanced JSON object or array found in ``text``."""
    start = _first_json_start(text)
    if start is None:
        raise SchemaError("no JSON object or array found in output")
    decoder = json.JSONDecoder()
    try:
        value, _ = decoder.raw_decode(text[start:])
    except json.JSONDecodeError as exc:
        raise SchemaError(f"invalid JSON in output: {exc}") from exc
    return value


def _first_json_start(text: str) -> int | None:
    candidates = [pos for pos in (text.find("{"), text.find("[")) if pos != -1]
    return min(candidates) if candidates else None


def validate(value: Any, schema: Schema, path: str = "$") -> None:
    """Validate ``value`` against ``schema``; raise :class:`SchemaError`."""
    expected = schema.get("type")
    if expected is not None:
        py_type = _JSON_TYPES[expected]
        if expected == "number" and isinstance(value, bool):
            raise SchemaError(f"{path}: expected number, got boolean")
        if expected == "integer" and isinstance(value, bool):
            raise SchemaError(f"{path}: expected integer, got boolean")
        if not isinstance(value, py_type):
            raise SchemaError(
                f"{path}: expected {expected}, got {type(value).__name__}"
            )
        if expected in ("number", "integer"):
            minimum = schema.get("minimum")
            if minimum is not None and value < minimum:
                raise SchemaError(f"{path}: {value} is below minimum {minimum}")
            maximum = schema.get("maximum")
            if maximum is not None and value > maximum:
                raise SchemaError(f"{path}: {value} is above maximum {maximum}")

    if expected == "object":
        for key in schema.get("required", []):
            if key not in value:
                raise SchemaError(f"{path}: missing required property '{key}'")
        properties: Schema = schema.get("properties", {})
        for key, subschema in properties.items():
            if key in value:
                validate(value[key], subschema, f"{path}.{key}")
    elif expected == "array":
        item_schema = schema.get("items")
        if item_schema is not None:
            for index, item in enumerate(value):
                validate(item, item_schema, f"{path}[{index}]")


SENTIMENT_SCHEMA: Schema = {
    "type": "object",
    "required": ["polarity", "confidence", "catalysts", "summary"],
    "properties": {
        "polarity": {"type": "number", "minimum": -1.0, "maximum": 1.0},
        "confidence": {"type": "number", "minimum": 0.0, "maximum": 1.0},
        "catalysts": {"type": "array", "items": {"type": "string"}},
        "summary": {"type": "string"},
    },
}

ADVISE_SCHEMA: Schema = {
    "type": "object",
    "required": ["picks", "market_note"],
    "properties": {
        "picks": {
            "type": "array",
            "items": {
                "type": "object",
                "required": ["symbol", "rank", "narrative_md", "flags"],
                "properties": {
                    "symbol": {"type": "string"},
                    "rank": {"type": "integer"},
                    "narrative_md": {"type": "string"},
                    "flags": {"type": "array", "items": {"type": "string"}},
                },
            },
        },
        "market_note": {"type": "string"},
    },
}

POSTMORTEM_SCHEMA: Schema = {
    "type": "object",
    "required": ["report_md", "lessons"],
    "properties": {
        "report_md": {"type": "string"},
        "lessons": {
            "type": "array",
            "items": {
                "type": "object",
                "required": ["category", "finding", "evidence", "confidence"],
                "properties": {
                    "category": {"type": "string"},
                    "finding": {"type": "string"},
                    "evidence": {"type": "array", "items": {"type": "string"}},
                    "confidence": {"type": "number", "minimum": 0.0, "maximum": 1.0},
                },
            },
        },
    },
}

AUDIT_SCHEMA: Schema = {
    "type": "object",
    "required": ["summary_md", "findings"],
    "properties": {
        "summary_md": {"type": "string"},
        "findings": {
            "type": "array",
            "items": {
                "type": "object",
                "required": ["symbol", "kind", "detail", "severity"],
                "properties": {
                    "symbol": {"type": "string"},
                    "kind": {"type": "string"},
                    "detail": {"type": "string"},
                    "severity": {"type": "string"},
                },
            },
        },
    },
}

AUDIT_SEVERITIES = frozenset({"info", "warning", "error"})
