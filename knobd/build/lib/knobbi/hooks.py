"""Turn Claude Code hook events into what the board shows.

Local sessions call `knobctl hook` from their hooks; cloud sessions arrive through ntfy
(see ntfy.py) and use the same mapping with where="cloud".
"""

from __future__ import annotations

import json
import logging
from pathlib import Path
from typing import Any

from .hub import Hub
from .protocol import clip

log = logging.getLogger(__name__)

WHERE_LABEL = {"local": "lokal", "cloud": "Cloud"}


def session_name(payload: dict[str, Any]) -> str:
    title = payload.get("session_title")
    if isinstance(title, str) and title.strip():
        return clip(title, 40)
    cwd = payload.get("cwd") or ""
    return Path(str(cwd)).name or "Claude"


def tool_detail(tool: str, tool_input: Any) -> str:
    """The one line a person needs to decide on a permission request."""
    if not isinstance(tool_input, dict):
        return clip(str(tool_input or ""), 200)
    for key in ("command", "file_path", "url", "pattern", "query", "path", "prompt", "description"):
        value = tool_input.get(key)
        if isinstance(value, str) and value.strip():
            return clip(value, 200)
    return clip(json.dumps(tool_input, ensure_ascii=False), 200)


def last_assistant_text(payload: dict[str, Any], limit: int = 160) -> str:
    """Last assistant message: from the Stop payload, or else from the end of the transcript."""
    text = payload.get("last_assistant_message")
    if isinstance(text, str) and text.strip():
        return clip(text, limit)
    path = payload.get("transcript_path")
    if not path:
        return ""
    try:
        with open(path, "rb") as fh:
            fh.seek(0, 2)
            fh.seek(max(0, fh.tell() - 256_000))
            lines = fh.read().decode("utf-8", errors="replace").splitlines()
    except OSError:
        return ""
    for line in reversed(lines):
        try:
            entry = json.loads(line)
        except json.JSONDecodeError:
            continue
        if entry.get("type") != "assistant":
            continue
        content = (entry.get("message") or {}).get("content")
        if isinstance(content, str):
            return clip(content, limit)
        if isinstance(content, list):
            parts = [c.get("text", "") for c in content if isinstance(c, dict) and c.get("type") == "text"]
            if any(parts):
                return clip(" ".join(parts), limit)
    return ""


def _decision(allow: bool) -> dict[str, Any]:
    decision: dict[str, Any] = {"behavior": "allow" if allow else "deny"}
    if not allow:
        decision["message"] = "Am Knobbi abgelehnt."
    return {"hookSpecificOutput": {"hookEventName": "PermissionRequest", "decision": decision}}


async def handle_hook(hub: Hub, payload: dict[str, Any], *, where: str = "local",
                      ask_timeout: float | None = None) -> dict[str, Any] | None:
    """Apply one hook event. Returns the JSON the hook should print, or None for no output."""
    event = payload.get("hook_event_name")
    sid = str(payload.get("session_id") or "unknown")
    name = session_name(payload)
    cap = f"Claude Code · {WHERE_LABEL.get(where, where)}"
    common = {"name": name, "where": where}

    if event == "SessionStart":
        await hub.set_session(sid, state="idle", text="Bereit.", **common)

    elif event == "UserPromptSubmit":
        prompt = payload.get("prompt")
        await hub.set_session(sid, state="working", text=clip(prompt, 80) if isinstance(prompt, str) else "", **common)

    elif event == "PermissionRequest":
        tool = str(payload.get("tool_name") or "Tool")
        detail = tool_detail(tool, payload.get("tool_input"))
        await hub.set_session(sid, state="waiting", text=f"{tool}: {detail}", **common)
        if where != "local":
            await hub.notify(f"{name} wartet", "Antworten in der Claude-App.", kind="claude_wait",
                             color="blue", cap=cap, haptic=12)
            return None
        answer = await hub.ask(sid, name, tool, detail, ask_timeout or hub.config.ask_timeout)
        if answer is None:
            return None  # no answer at the knob: Claude Code shows its normal prompt
        await hub.set_session(sid, state="working",
                              text=(f"Führt aus: {detail}" if answer else "Abgelehnt, sucht einen anderen Weg."), **common)
        return _decision(answer)

    elif event == "PostToolUse":
        session = hub.sessions.get(sid)
        if session and session.state == "waiting":
            await hub.set_session(sid, state="working", **common)

    elif event == "Notification":
        ntype = payload.get("notification_type")
        if ntype == "idle_prompt":
            return None  # the Stop notification already told the user
        if ntype == "permission_prompt" and hub.pending:
            return None  # the approval card is already on the knob
        message = str(payload.get("message") or "Claude braucht dich.")
        await hub.set_session(sid, state="waiting", text=message, **common)
        await hub.notify(f"{name} wartet", message, kind="claude_wait", color="blue", cap=cap, haptic=12)

    elif event == "Stop":
        text = last_assistant_text(payload) or "Fertig."
        await hub.set_session(sid, state="done", text=text, **common)
        await hub.notify(f"{name} ist fertig", text, kind="claude_done", color="orange", cap=cap, haptic=10)

    elif event == "StopFailure":
        await hub.set_session(sid, state="done", text="Abgebrochen: API-Fehler.", **common)
        await hub.notify(f"{name}: Fehler", "Der Durchlauf ist wegen eines API-Fehlers abgebrochen.",
                         kind="claude_done", color="red", cap=cap, haptic=14)

    elif event == "SessionEnd":
        await hub.set_session(sid, state="ended")

    else:
        log.debug("ignoring hook event %s", event)
    return None
