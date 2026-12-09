"""Knobbi line protocol: one JSON object per line over USB CDC (see docs/protocol.md)."""

from __future__ import annotations

import json
from typing import Any

VERSION = 1
MAX_LINE = 2048
WIDGET_MAX_LINE = 8192  # widget_* messages carry a whole widget (docs/widgets.md)

COLORS = {"orange", "blue", "green", "red", "yellow", "gray", "white"}
MODIFIERS = {"cmd", "shift", "alt", "ctrl"}
KEYS = (
    set("abcdefghijklmnopqrstuvwxyz0123456789")
    | {f"f{i}" for i in range(1, 13)}
    | {"space", "enter", "esc", "tab", "backspace", "up", "down", "left", "right"}
)
MEDIA = {"play_pause", "next", "prev", "vol_up", "vol_down", "mute"}
ACTION_KINDS = {"keys", "media", "run"}
MAX_ACTIONS = 8
MAX_LABEL = 32

# Text fields that may be shortened when a message would exceed MAX_LINE, in order.
_SHRINKABLE = ("body", "text", "detail", "title", "foot", "cap")


class ProtocolError(ValueError):
    """A message that cannot be encoded or decoded."""


def clip(text: str, limit: int) -> str:
    """Shorten text to at most `limit` characters, ending with an ellipsis."""
    text = " ".join(str(text).split())
    if len(text) <= limit:
        return text
    return text[: max(0, limit - 1)].rstrip() + "…"


def _dump(msg: dict[str, Any]) -> bytes:
    return json.dumps(msg, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"


def encode(msg: dict[str, Any]) -> bytes:
    """Serialise a message to one line, shortening long text fields if needed."""
    if not isinstance(msg.get("t"), str):
        raise ProtocolError("message needs a string field 't'")
    data = _dump(msg)
    if msg["t"].startswith("widget"):
        if len(data) > WIDGET_MAX_LINE:
            raise ProtocolError(f"widget message too long ({len(data)} bytes)")
        return data
    if len(data) <= MAX_LINE:
        return data
    msg = dict(msg)
    for field in _SHRINKABLE:
        value = msg.get(field)
        if not isinstance(value, str):
            continue
        overflow = len(data) - MAX_LINE
        keep = max(8, len(value) - overflow // 2 - 8)
        while len(data) > MAX_LINE and keep >= 8:
            msg[field] = clip(value, keep)
            data = _dump(msg)
            keep -= 16
        if len(data) <= MAX_LINE:
            return data
    raise ProtocolError(f"message too long ({len(data)} bytes)")


def decode(line: bytes | str) -> dict[str, Any]:
    """Parse one line from the board."""
    if isinstance(line, bytes):
        line = line.decode("utf-8", errors="replace")
    line = line.strip()
    if not line:
        raise ProtocolError("empty line")
    try:
        msg = json.loads(line)
    except json.JSONDecodeError as exc:
        raise ProtocolError(f"not JSON: {exc.msg}") from exc
    if not isinstance(msg, dict) or not isinstance(msg.get("t"), str):
        raise ProtocolError("not a message object")
    return msg


def valid_keys(spec: str) -> bool:
    """True for a shortcut such as 'cmd+shift+a' that the board can send."""
    parts = [p.strip() for p in spec.lower().split("+")]
    if not parts or any(not p for p in parts):
        return False
    *mods, key = parts
    return key in KEYS and all(m in MODIFIERS for m in mods) and len(set(mods)) == len(mods)


def device_action(action: dict[str, Any]) -> dict[str, Any]:
    """Reduce a configured action to the fields the board needs, validating it."""
    kind = action.get("kind")
    if kind not in ACTION_KINDS:
        raise ProtocolError(f"action {action.get('id')!r}: unknown kind {kind!r}")
    out = {"id": str(action["id"]), "label": clip(action["label"], MAX_LABEL), "kind": kind}
    if kind == "keys":
        if not valid_keys(str(action.get("keys", ""))):
            raise ProtocolError(f"action {out['id']!r}: invalid keys {action.get('keys')!r}")
        out["keys"] = str(action["keys"]).lower().replace(" ", "")
    elif kind == "media":
        if action.get("media") not in MEDIA:
            raise ProtocolError(f"action {out['id']!r}: invalid media {action.get('media')!r}")
        out["media"] = action["media"]
    elif not action.get("run"):
        raise ProtocolError(f"action {out['id']!r}: kind 'run' needs a 'run' command")
    return out
