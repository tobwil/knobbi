"""What Spotify or Apple Music plays on the Mac, as data for the "spotify" widget.

Asks the apps with AppleScript, but only apps that are already running ("is running" does not
start them). macOS asks once whether knobd may control Spotify or Music. Without the apps, it looks
for the Spotify web player in a running browser: while it plays, its tab is titled "Track • Artist".
macOS asks once per browser whether knobd may control it.
"""

from __future__ import annotations

import asyncio
import json
import logging
import sys
import time
import urllib.parse
import urllib.request
from typing import Any

from . import tls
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
    return with_time({
        "playing": state == "playing",
        "state": STATES.get(state, state),
        "track": track, "artist": artist, "album": album, "app": app,
        "artwork": art if art.startswith("https://") else "",
        "position": position, "duration": duration,
        "updated": int(now),
    })


def clock(seconds: int) -> str:
    seconds = max(0, int(seconds))
    return f"{seconds // 3600}:{seconds // 60 % 60:02d}:{seconds % 60:02d}" if seconds >= 3600 else \
        f"{seconds // 60}:{seconds % 60:02d}"


def with_time(d: dict[str, Any]) -> dict[str, Any]:
    """Add "progress" (0-1) and "time" ("1:23 / 3:45") from position and duration."""
    pos, dur = d.get("position", 0), d.get("duration", 0)
    d["progress"] = round(min(1.0, pos / dur), 3) if dur > 0 else 0
    d["time"] = f"{clock(pos)} / {clock(dur)}" if dur > 0 else (clock(pos) if pos > 0 else "")
    return d


# ---- web player: cover and length from the iTunes Search API, position counted here ------------

_covers: dict[str, tuple[str, int]] = {}  # "track|artist" -> (artwork URL, duration in s)


def _itunes(track: str, artist: str) -> tuple[str, int]:
    query = urllib.parse.urlencode({"term": f"{track} {artist}", "entity": "song", "limit": 5, "country": "DE"})
    with urllib.request.urlopen(f"https://itunes.apple.com/search?{query}", timeout=8, context=tls.context()) as resp:
        results = json.load(resp).get("results", [])
    want = artist.lower()
    best = next((r for r in results if want and want.split(",")[0].strip() in r.get("artistName", "").lower()),
                results[0] if results else None)
    if not best:
        return "", 0
    art = str(best.get("artworkUrl100", "")).replace("100x100bb", "360x360bb")
    return (art if art.startswith("https://") else ""), int(best.get("trackTimeMillis", 0)) // 1000


async def cover(track: str, artist: str) -> tuple[str, int]:
    """Cover (360 px JPEG) and length of a track, looked up once per track. ("", 0) if unknown."""
    key = f"{track}|{artist}"
    if key not in _covers:
        try:
            _covers[key] = await asyncio.get_running_loop().run_in_executor(None, _itunes, track, artist)
        except (OSError, ValueError) as exc:
            log.debug("cover for %s: %s", key, exc)
            return "", 0  # try again with the next poll
        if len(_covers) > 200:
            _covers.pop(next(iter(_covers)))
    return _covers[key]


class Clock:
    """Position in the web player's track: counted from when the title appeared, held while paused.
    The tab does not tell where in the track it is, so jumping around in the player is not seen."""

    def __init__(self) -> None:
        self.key = ""
        self.played = 0.0
        self.since: float | None = None

    def position(self, key: str, playing: bool, now: float) -> int:
        if key and key != self.key:
            self.key, self.played, self.since = key, 0.0, None
        if playing and self.since is None:
            self.since = now
        elif not playing and self.since is not None:
            self.played += now - self.since
            self.since = None
        return int(self.played + (now - self.since if self.since is not None else 0))


_web_clock = Clock()
_last_web: dict[str, Any] = {}  # last playing title, shown with "Pause" while the tab says nothing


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
        return await enrich_web(web)
    return data


async def enrich_web(web: dict[str, Any]) -> dict[str, Any]:
    """Cover, length and position for the web player, which only shows "Track • Artist"."""
    global _last_web
    if web["playing"]:
        _last_web = dict(web)
    elif _last_web:  # paused: the tab title no longer names the track, keep the last one
        web = dict(_last_web, playing=False, state="Pause", updated=web["updated"])
    if not web["track"]:
        return web
    web["artwork"], web["duration"] = await cover(web["track"], web["artist"])
    web["position"] = _web_clock.position(f"{web['track']}|{web['artist']}", web["playing"], time.monotonic())
    if web["duration"]:
        web["position"] = min(web["position"], web["duration"])
    return with_time(web)


def _key(d: dict[str, Any]) -> tuple:
    return (d["app"], d["state"], d["track"], d["artist"], d["artwork"], d.get("time", ""))


async def watch(hub: Hub, interval: float = 2.0, refresh: float = 30.0) -> None:
    """Push the playing track to the board when it changes (the time counts every second, so
    while something plays that is every poll), else every `refresh` seconds."""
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
        if hub.facts.get("playing") != data["playing"]:
            hub.facts["playing"] = data["playing"]
            hub.deck_dirty.set()
        now = time.monotonic()
        changed = _key(data) != last or not was_connected
        if changed or (data["playing"] and now - sent_at >= refresh):
            await hub.send({"t": "widget_data", "id": WIDGET_ID, "data": data})
            last, sent_at, was_connected = _key(data), now, True
