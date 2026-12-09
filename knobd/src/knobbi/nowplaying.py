"""What Spotify or Apple Music plays on the Mac, as data for the "spotify" widget.

Asks the apps with AppleScript, but only apps that are already running ("is running" does not
start them). macOS asks once whether knobd may control Spotify or Music.
"""

from __future__ import annotations

import asyncio
import logging
import sys
import time
from typing import Any

from .hub import Hub

log = logging.getLogger(__name__)

WIDGET_ID = "spotify"
SEP = "\x1f"

# One line per app: state, track, artist, album, position, duration, artwork URL.
_SCRIPT = f"""
set s to ASCII character 31
set out to ""
if application "Spotify" is running then
  tell application "Spotify"
    if player state is not stopped then
      set t to current track
      set out to "Spotify" & s & (player state as text) & s & (name of t) & s & (artist of t) & s & ¬
        (album of t) & s & (player position as integer) & s & ((duration of t) div 1000) & s & (artwork url of t)
    end if
  end tell
end if
if out is "" and application "Music" is running then
  tell application "Music"
    if player state is not stopped then
      set t to current track
      set out to "Music" & s & (player state as text) & s & (name of t) & s & (artist of t) & s & ¬
        (album of t) & s & (player position as integer) & s & ((duration of t) as integer) & s & ""
    end if
  end tell
end if
return out
"""

STATES = {"playing": "spielt", "paused": "Pause"}


def parse(line: str, now: float) -> dict[str, Any]:
    """Widget data from the script's output. Empty output: nothing plays."""
    parts = line.strip("\n").split(SEP)
    if len(parts) < 8:
        return {"playing": False, "state": "aus", "track": "", "artist": "", "album": "", "app": "",
                "artwork": "", "position": 0, "duration": 0, "updated": int(now)}
    app, state, track, artist, album, pos, dur, art = parts[:8]
    try:
        position, duration = int(float(pos)), int(float(dur))
    except ValueError:
        position = duration = 0
    return {
        "playing": state == "playing",
        "state": STATES.get(state, state),
        "track": track, "artist": artist, "album": album, "app": app,
        "artwork": art if art.startswith("https://") else "",
        "position": position, "duration": duration,
        "progress": round(position / duration, 3) if duration > 0 else 0,
        "updated": int(now),
    }


async def read() -> dict[str, Any]:
    proc = await asyncio.create_subprocess_exec("osascript", "-e", _SCRIPT, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.PIPE)
    out, err = await proc.communicate()
    if proc.returncode != 0:
        raise OSError(err.decode(errors="replace").strip() or f"osascript exit {proc.returncode}")
    return parse(out.decode(errors="replace"), time.time())


def _key(d: dict[str, Any]) -> tuple:
    return (d["app"], d["state"], d["track"], d["artist"], d["artwork"])


async def watch(hub: Hub, interval: float = 3.0, refresh: float = 30.0) -> None:
    """Push the playing track to the board when it changes, and every `refresh` seconds while
    something plays (for the progress)."""
    if sys.platform != "darwin":
        return
    last: tuple | None = None
    sent_at = 0.0
    was_connected = False
    while True:
        await asyncio.sleep(interval)
        if not hub.connected:
            was_connected = False
            continue
        try:
            data = await read()
        except OSError as exc:
            log.debug("now playing: %s", exc)
            continue
        now = time.monotonic()
        changed = _key(data) != last or not was_connected
        if changed or (data["playing"] and now - sent_at >= refresh):
            await hub.send({"t": "widget_data", "id": WIDGET_ID, "data": data})
            last, sent_at, was_connected = _key(data), now, True
