"""Claude subscription usage (5-hour and weekly limit) as data for the "claude-nutzung" widget.

The only documented machine-readable source is the JSON Claude Code passes on stdin to its
statusLine command (https://code.claude.com/docs/en/statusline): `rate_limits.five_hour` and
`rate_limits.seven_day`, each with `used_percentage` (0-100) and `resets_at` (Unix seconds).
It is there only for Pro/Max subscribers and only after the first API response of a session, and
Claude Code drops a window once it has reset. `knobctl statusline` forwards just this object to
knobd (op "claude_usage"); nothing else of the status line JSON leaves Claude Code.
"""

from __future__ import annotations

import asyncio
import json
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import paths
from .hub import Hub

WIDGET_ID = "claude-nutzung"
WINDOWS = {"five_hour": "fuenf_h", "seven_day": "woche"}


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


async def watch(hub: Hub, interval: float = 60.0) -> None:
    """Zero a window when its reset time passes and send again after a reconnect."""
    usage.load(state_file())
    was_connected = False
    while True:
        await asyncio.sleep(interval)
        if not hub.connected:
            was_connected = False
            continue
        await push(hub, force=not was_connected)
        was_connected = True
