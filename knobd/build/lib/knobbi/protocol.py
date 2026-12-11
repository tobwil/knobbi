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
# Deck actions. The board itself does keys, media and dial (it is the USB keyboard); for every other
# kind it tells knobd, which does the work on the Mac (deck.py).
BOARD_KINDS = {"keys", "media", "dial"}
MAC_KINDS = {"run", "open", "shortcut", "mic", "multi", "http"}
ACTION_KINDS = BOARD_KINDS | MAC_KINDS
# What the deck editor in the board's web app may create: nothing that runs a command or calls a URL
# (run, http, and multi with such steps stay in config.toml), so the web login cannot run code on the Mac.
WEB_KINDS = {"keys", "media", "dial", "open", "shortcut", "mic", "multi"}
WEB_STEP_KINDS = {"keys", "media", "open", "shortcut", "delay"}
MAX_ACTIONS = 8
MAX_LABEL = 32
MAX_STEPS = 8
# Symbols the board can draw on a deck key (firmware ui.c deck_icon); "" = the label's first letters.
ICONS = {
    "play", "pause", "next", "prev", "stop", "mute", "volume", "music", "mic", "mic-off", "camera",
    "phone", "hand", "share", "lock", "plus", "minus", "close", "reload", "back", "forward", "up",
    "down", "reopen", "shuffle", "save", "sidebar", "list", "ok", "send", "enter", "terminal",
    "trash", "home", "bolt", "settings", "bell", "eye", "power", "image", "file", "folder",
    "download", "upload", "edit", "chat", "mail", "copy", "paste", "cut", "warning", "wifi",
    "search", "bookmark", "tabs", "dial", "eject",
}
_MEDIA_ICONS = {"play_pause": "play", "next": "next", "prev": "prev", "vol_up": "volume",
                "vol_down": "volume", "mute": "mute"}
_KIND_ICONS = {"run": "terminal", "open": "home", "shortcut": "bolt", "mic": "mic", "multi": "list",
               "http": "bolt", "dial": "dial"}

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
    if msg["t"].startswith("widget") or msg["t"] == "knobd_res":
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


def press(spec: str) -> dict[str, str] | None:
    """A single key press as the board takes it: {"keys": "cmd+t"} or {"media": "vol_up"}."""
    spec = str(spec).strip().lower().replace(" ", "")
    if spec in MEDIA:
        return {"media": spec}
    if valid_keys(spec):
        return {"keys": spec}
    return None


def default_icon(action: dict[str, Any]) -> str:
    kind = action.get("kind")
    if kind == "media":
        return _MEDIA_ICONS.get(str(action.get("media")), "music")
    if kind == "keys":
        return {"enter": "enter", "esc": "close", "cmd+w": "close", "cmd+t": "plus", "cmd+n": "plus",
                "cmd+r": "reload", "cmd+left": "back", "cmd+right": "forward", "cmd+k": "search",
                "ctrl+cmd+q": "lock", "cmd+shift+t": "reopen"}.get(str(action.get("keys", "")).lower(), "")
    return _KIND_ICONS.get(str(kind), "")


def _check_steps(aid: str, steps: Any, kinds: set[str]) -> list[dict[str, Any]]:
    if not isinstance(steps, list) or not 1 <= len(steps) <= MAX_STEPS:
        raise ProtocolError(f"Taste {aid!r}: Ein Ablauf braucht 1 bis {MAX_STEPS} Schritte.")
    for step in steps:
        kind = step.get("kind") if isinstance(step, dict) else None
        if kind not in kinds:
            raise ProtocolError(f"Taste {aid!r}: Schritt-Art {kind!r} ist hier nicht erlaubt.")
        if kind == "keys" and not valid_keys(str(step.get("keys", ""))):
            raise ProtocolError(f"Taste {aid!r}: Tastenkürzel {step.get('keys')!r} in einem Schritt gibt es nicht.")
        if kind == "media" and step.get("media") not in MEDIA:
            raise ProtocolError(f"Taste {aid!r}: Medientaste {step.get('media')!r} in einem Schritt gibt es nicht.")
        if kind == "delay" and not 0 < float(step.get("seconds", 0)) <= 10:
            raise ProtocolError(f"Taste {aid!r}: Warten geht 0 bis 10 Sekunden.")
        if kind in ("open", "shortcut", "run", "http") and not str(step.get(kind if kind != "http" else "url", "")):
            raise ProtocolError(f"Taste {aid!r}: Dem Schritt {kind!r} fehlt der Wert.")
    return steps


def check_action(action: dict[str, Any], *, web: bool = False) -> None:
    """Validate a configured action; `web` applies the deck editor's narrower rules."""
    aid = str(action.get("id", ""))
    kind = action.get("kind")
    if not aid or not str(action.get("label", "")).strip():
        raise ProtocolError("Jede Taste braucht eine ID und eine Beschriftung.")
    if kind not in (WEB_KINDS if web else ACTION_KINDS):
        raise ProtocolError(f"Taste {aid!r}: Art {kind!r} ist{' im Web-Editor' if web else ''} nicht erlaubt.")
    if action.get("icon") and action["icon"] not in ICONS:
        raise ProtocolError(f"Taste {aid!r}: Symbol {action['icon']!r} gibt es nicht.")
    if action.get("color") and action["color"] not in COLORS:
        raise ProtocolError(f"Taste {aid!r}: Farbe {action['color']!r} gibt es nicht.")
    if kind == "keys" and not valid_keys(str(action.get("keys", ""))):
        raise ProtocolError(f"Taste {aid!r}: Tastenkürzel {action.get('keys')!r} gibt es nicht (Tasten: a–z, 0–9, f1–f12, enter, esc, tab, space, backspace, Pfeile).")
    if kind == "media" and action.get("media") not in MEDIA:
        raise ProtocolError(f"Taste {aid!r}: Medientaste {action.get('media')!r} gibt es nicht.")
    if kind == "dial" and not (press(action.get("left", "")) and press(action.get("right", ""))):
        raise ProtocolError(f"Taste {aid!r}: Ein Drehrad braucht links und rechts je ein Tastenkürzel oder eine Medientaste.")
    if kind in ("run", "open", "shortcut") and not str(action.get(kind, "")).strip():
        raise ProtocolError(f"Taste {aid!r}: Der Art {kind!r} fehlt der Wert.")
    if kind == "http" and not str(action.get("url", "")).startswith(("http://", "https://")):
        raise ProtocolError(f"Taste {aid!r}: Eine Web-Anfrage braucht eine Adresse mit http:// oder https://.")
    if kind == "multi":
        _check_steps(aid, action.get("steps"), WEB_STEP_KINDS if web else WEB_STEP_KINDS | {"run", "http"})
    if web and action.get("state", "") not in ("", "music", "mute", "mic"):
        raise ProtocolError(f"Taste {aid!r}: Zustand {action['state']!r} ist im Web-Editor nicht erlaubt.")


def device_action(action: dict[str, Any]) -> dict[str, Any]:
    """Reduce a configured action to the fields the board needs, validating it."""
    check_action(action)
    kind = action["kind"]
    out = {"id": str(action["id"]), "label": clip(action["label"], MAX_LABEL), "kind": kind,
           "icon": str(action.get("icon") or default_icon(action)), "color": str(action.get("color") or "orange")}
    if kind == "keys":
        out["keys"] = str(action["keys"]).lower().replace(" ", "")
    elif kind == "media":
        out["media"] = action["media"]
    elif kind == "dial":
        left, right = press(action["left"]), press(action["right"])
        out["left"] = left.get("keys") or left["media"]
        out["right"] = right.get("keys") or right["media"]
    return out
