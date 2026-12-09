"""What Spotify or Apple Music plays on the Mac, as data for the "spotify" widget.

Asks the apps with AppleScript, but only apps that are already running ("is running" does not
start them). macOS asks once whether knobd may control Spotify or Music. Without the apps, it looks
for the Spotify web player in a running browser: while it plays, its tab is titled "Track • Artist".
macOS asks once per browser whether knobd may control it.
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

# One line: app, state, track, artist, album, position, duration, artwork URL. One script per app,
# run only while the app runs: a script naming an app that is not installed does not even compile.
_APP_SCRIPTS = {
    "Spotify": """
set s to ASCII character 31
tell application "Spotify"
  if player state is stopped then return ""
  set t to current track
  return "Spotify" & s & (player state as text) & s & (name of t) & s & (artist of t) & s & ¬
    (album of t) & s & (player position as integer) & s & ((duration of t) div 1000) & s & (artwork url of t)
end tell
""",
    "Music": """
set s to ASCII character 31
tell application "Music"
  if player state is stopped then return ""
  set t to current track
  return "Music" & s & (player state as text) & s & (name of t) & s & (artist of t) & s & ¬
    (album of t) & s & (player position as integer) & s & ((duration of t) as integer) & s & ""
end tell
""",
}

STATES = {"playing": "spielt", "paused": "Pause"}

# Browsers that can list their tabs over AppleScript: app name and the property holding the title.
BROWSERS = [("Brave Browser", "title"), ("Google Chrome", "title"), ("Arc", "title"),
            ("Microsoft Edge", "title"), ("Safari", "name")]
WEB_PLAYER = "open.spotify.com"


def _tabs_script(app: str, title_prop: str) -> str:
    return f"""
set s to ASCII character 31
set out to ""
tell application "{app}"
  repeat with w in windows
    repeat with t in tabs of w
      if (URL of t as text) contains "{WEB_PLAYER}" then set out to out & ({title_prop} of t) & linefeed
    end repeat
  end repeat
end tell
return out
"""


def parse_web_title(title: str, browser: str, now: float) -> dict[str, Any]:
    """Widget data from the title of a Spotify web player tab ("Track • Artist" while playing)."""
    track, sep, artist = title.strip().partition(" • ")
    playing = bool(sep)
    return {"playing": playing, "state": "spielt" if playing else "Pause",
            "track": track if playing else "", "artist": artist if playing else "", "album": "",
            "app": f"Spotify im {browser}", "artwork": "", "position": 0, "duration": 0, "progress": 0,
            "updated": int(now)}


async def _osascript(script: str) -> str:
    proc = await asyncio.create_subprocess_exec("osascript", "-e", script, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.PIPE)
    out, err = await proc.communicate()
    if proc.returncode != 0:
        raise OSError(err.decode(errors="replace").strip() or f"osascript exit {proc.returncode}")
    return out.decode(errors="replace")


async def read_web(running: list[str]) -> dict[str, Any] | None:
    """The Spotify web player in the first of the running browsers that has it open, or None."""
    paused = None
    for app, prop in BROWSERS:
        if app not in running:
            continue
        try:
            titles = [t for t in (await _osascript(_tabs_script(app, prop))).splitlines() if t.strip()]
        except OSError as exc:  # not allowed to control this browser (yet)
            log.debug("now playing in %s: %s", app, exc)
            continue
        for title in titles:
            data = parse_web_title(title, app, time.time())
            if data["playing"]:
                return data
            paused = paused or data
    return paused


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


async def _running(apps: list[str]) -> list[bool]:
    names = ", ".join(f'(application "{app}" is running)' for app in apps)
    return [x == "true" for x in (await _osascript(f"return {{{names}}}")).strip().split(", ")]


async def read() -> dict[str, Any]:
    apps = list(_APP_SCRIPTS)
    browsers = [b for b, _ in BROWSERS]
    up = dict(zip(apps + browsers, await _running(apps + browsers)))
    data = parse("", time.time())
    for app in apps:
        if up[app]:
            try:
                data = parse(await _osascript(_APP_SCRIPTS[app]), time.time())
            except OSError as exc:
                log.debug("now playing in %s: %s", app, exc)
            if data["playing"]:
                return data
    web = await read_web([b for b in browsers if up[b]])
    if web and (web["playing"] or not data["track"]):
        return web
    return data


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
