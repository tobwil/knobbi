"""The Mac's output volume, so the knob's volume page shows the real level (and follows changes
made on the Mac). The knob itself changes it with the volume keys of its USB keyboard."""

from __future__ import annotations

import asyncio
import logging
import sys

from .hub import Hub

log = logging.getLogger(__name__)

_SCRIPT = 'set v to get volume settings\nreturn ((output volume of v) as text) & "," & ((output muted of v) as text)'


def parse(text: str) -> tuple[int, bool] | None:
    level, _, muted = text.strip().partition(",")
    try:
        return max(0, min(100, int(level))), muted == "true"
    except ValueError:
        return None  # "missing value": an output without volume control (e.g. HDMI)


async def read() -> tuple[int, bool] | None:
    proc = await asyncio.create_subprocess_exec("osascript", "-e", _SCRIPT, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.PIPE)
    out, _ = await proc.communicate()
    return parse(out.decode(errors="replace")) if proc.returncode == 0 else None


async def watch(hub: Hub, interval: float = 1.0) -> None:
    if sys.platform != "darwin":
        return
    last = None
    while True:
        await asyncio.sleep(interval)
        if not hub.connected:
            last = None
            continue
        now = await read()
        if now and hub.facts.get("muted") != now[1]:
            hub.facts["muted"] = now[1]
            hub.deck_dirty.set()
        if now and now != last and await hub.send({"t": "volume", "level": now[0], "muted": now[1]}):
            last = now
