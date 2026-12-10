"""Claude subscription usage (5-hour and weekly limit) as data for the "claude-nutzung" widget.

The only documented machine-readable source is the JSON Claude Code passes on stdin to its
statusLine command (https://code.claude.com/docs/en/statusline): `rate_limits.five_hour` and
`rate_limits.seven_day`, each with `used_percentage` (0-100) and `resets_at` (Unix seconds).
It is there only for Pro/Max subscribers and only after the first API response of a session, and
Claude Code drops a window once it has reset. `knobctl statusline` forwards just this object to
knobd (op "claude_usage"); nothing else of the status line JSON leaves Claude Code.

The status line runs only in the terminal, not in the desktop app. So knobd also asks
GET https://api.anthropic.com/api/oauth/usage itself every few minutes (what Claude Code's own /usage
shows; not a documented API, so any answer it does not understand is ignored). The token comes from
the Keychain and is only read, never refreshed, stored elsewhere or logged:
  1. "Knobbi Claude-Token": a long-lived token from `claude setup-token` that the user put there;
  2. otherwise Claude Code's own login ("Claude Code-credentials"), while it has not expired.
"""

from __future__ import annotations

import asyncio
import json
import logging
import subprocess
import time
import urllib.error
import urllib.request
from datetime import datetime
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import paths
from .hub import Hub

WIDGET_ID = "claude-nutzung"
WINDOWS = {"five_hour": "fuenf_h", "seven_day": "woche"}
USAGE_URL = "https://api.anthropic.com/api/oauth/usage"
OWN_TOKEN = "Knobbi Claude-Token"  # Keychain service the user fills from `claude setup-token`
CLAUDE_CODE_LOGIN = "Claude Code-credentials"
POLL_EVERY = 300.0  # seconds between API reads; the numbers move slowly

log = logging.getLogger(__name__)


def parse(rate_limits: Any) -> dict[str, tuple[float, int]]:
    """{"five_hour": (used percent, resets_at), ...} for the windows present and well-formed."""
    out: dict[str, tuple[float, int]] = {}
    if not isinstance(rate_limits, dict):
        return out
    for window in WINDOWS:
        w = rate_limits.get(window)
        if not isinstance(w, dict):
            continue
        try:
            used = float(w["used_percentage"])
            resets = int(w.get("resets_at") or 0)
        except (KeyError, TypeError, ValueError):
            continue
        out[window] = (max(0.0, min(100.0, used)), resets)
    return out


def from_api(body: Any) -> dict[str, dict[str, float | int]]:
    """The usage API's {"five_hour": {"utilization": 29.0, "resets_at": "2026-12-14T01:00:00+00:00"}}
    as statusLine `rate_limits` ({"used_percentage", "resets_at" in Unix seconds})."""
    out: dict[str, dict[str, float | int]] = {}
    if not isinstance(body, dict):
        return out
    for window in WINDOWS:
        w = body.get(window)
        if not isinstance(w, dict) or not isinstance(w.get("utilization"), (int, float)):
            continue
        resets: Any = w.get("resets_at") or 0
        if isinstance(resets, str):
            try:
                resets = int(datetime.fromisoformat(resets.replace("Z", "+00:00")).timestamp())
            except ValueError:
                resets = 0
        out[window] = {"used_percentage": float(w["utilization"]), "resets_at": int(resets)}
    return out


def _keychain(service: str) -> str:
    try:
        r = subprocess.run(["security", "find-generic-password", "-s", service, "-w"],
                           capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.SubprocessError):
        return ""
    return r.stdout.strip() if r.returncode == 0 else ""


def token(now: float, read=_keychain) -> str:
    """The token to ask with, or "" if there is none that can work (see the module docstring)."""
    own = read(OWN_TOKEN)
    if own:
        return own
    try:
        login = json.loads(read(CLAUDE_CODE_LOGIN))["claudeAiOauth"]
        if float(login["expiresAt"]) / 1000 > now + 60:
            return str(login["accessToken"])
    except (ValueError, KeyError, TypeError):
        pass
    return ""


def fetch(tok: str) -> tuple[int, Any]:
    """(HTTP status, JSON body or None). Blocking: run it in a thread."""
    req = urllib.request.Request(USAGE_URL, headers={
        "Authorization": f"Bearer {tok}", "anthropic-beta": "oauth-2025-04-20",
        "Accept": "application/json", "User-Agent": "knobbi"})
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, None
    except (OSError, ValueError):
        return 0, None


def color(percent: float) -> str:
    return "red" if percent >= 90 else "yellow" if percent >= 70 else "orange"


@dataclass
class Usage:
    """Last known state of both windows. A window whose reset time has passed counts as 0 %."""

    windows: dict[str, tuple[float, int]] = field(default_factory=dict)
    updated: int = 0
    sent: dict[str, Any] | None = None  # what the board got last (without "updated")

    def update(self, rate_limits: Any, now: float) -> bool:
        """Take a statusLine `rate_limits` object. False if it held no usable window."""
        fresh = parse(rate_limits)
        if not fresh:
            return False
        self.windows.update(fresh)
        self.updated = int(now)
        return True

    def data(self, now: float) -> dict[str, Any]:
        """Without any numbers yet the board still gets an update, so it shows "–" and not old data."""
        d: dict[str, Any] = {"updated": self.updated}
        worst = 0.0
        for window, key in WINDOWS.items():
            if window not in self.windows:
                continue
            used, resets = self.windows[window]
            if resets and resets <= now:  # the window has started over
                used, resets = 0.0, 0
            d[key] = round(used)
            if resets:
                d[f"{key}_reset"] = resets
            worst = max(worst, used)
        d["farbe"] = color(worst)
        return d


    def save(self, path: Path) -> None:
        """Keep the numbers over a knobd restart (Claude Code reports only while it runs)."""
        try:
            path.write_text(json.dumps({"windows": self.windows, "updated": self.updated}))
        except OSError:
            pass

    def load(self, path: Path) -> None:
        try:
            raw = json.loads(path.read_text())
            self.windows = {w: (float(v[0]), int(v[1])) for w, v in raw["windows"].items() if w in WINDOWS}
            self.updated = int(raw.get("updated", 0))
        except (OSError, ValueError, KeyError, TypeError, IndexError):
            pass


usage = Usage()


def state_file() -> Path:
    return paths.socket_path().parent / "claude-usage.json"


async def push(hub: Hub, tracker: Usage | None = None, *, force: bool = False) -> bool:
    """Send the widget data if it changed since the last push (or `force`). True if sent."""
    tracker = tracker or usage
    data = tracker.data(time.time())
    shown = {k: v for k, v in data.items() if k != "updated"}
    if not force and shown == tracker.sent:
        return False
    if await hub.send({"t": "widget_data", "id": WIDGET_ID, "data": data}):
        tracker.sent = shown
        return True
    return False


async def report(hub: Hub, rate_limits: Any, tracker: Usage | None = None) -> bool:
    """New numbers from `knobctl statusline`: remember them and push when they changed."""
    if not (tracker or usage).update(rate_limits, time.time()):
        return False
    if tracker is None:
        usage.save(state_file())
    return await push(hub, tracker)


async def poll(hub: Hub, tracker: Usage | None = None, *, read=_keychain, get=fetch) -> str:
    """Read the usage API once. Returns what happened: "ok", "no-token", "http-<status>", "odd"."""
    tok = await asyncio.to_thread(token, time.time(), read)
    if not tok:
        return "no-token"
    status, body = await asyncio.to_thread(get, tok)
    del tok
    if status != 200:
        return f"http-{status}"
    rate_limits = from_api(body)
    if not rate_limits:
        return "odd"
    await report(hub, rate_limits, tracker)
    return "ok"


async def watch(hub: Hub, interval: float = 60.0) -> None:
    """Read the API every POLL_EVERY seconds, zero a window when its reset time passes and send
    again after a reconnect."""
    usage.load(state_file())
    was_connected = False
    last_poll, last_result = -POLL_EVERY, ""
    while True:
        if time.monotonic() - last_poll >= POLL_EVERY:
            last_poll = time.monotonic()
            result = await poll(hub)
            if result != last_result:  # log changes only; never the token
                log.info("claude usage api: %s", result)
                last_result = result
        await asyncio.sleep(interval)
        if not hub.connected:
            was_connected = False
            continue
        await push(hub, force=not was_connected)
        was_connected = True
