"""Running meetings in Zoom, Microsoft Teams and Google Meet.

While a meeting runs, the watch face shows a red status dot and the deck switches to the meeting
profile of that app (even if another app is in front). Signals, cheapest first:

- Zoom: the process "CptHost" runs only while in a meeting (it hosts the meeting's media).
- Zoom and Teams: the app records from a microphone. CoreAudio (macOS 14+) tells per process
  whether it uses audio input; asking needs no permission and does not touch the audio.
- Google Meet: a browser tab on meet.google.com/abc-defg-hij. Asked over AppleScript like the
  Spotify web player (nowplaying.py), only in browsers that run, one script per browser.
"""

from __future__ import annotations

import asyncio
import ctypes
import logging
import os
import re
import sys

from .hub import Hub
from .nowplaying import BROWSERS, _osascript

log = logging.getLogger(__name__)

STATUS_KEY = "meeting"

# meeting (= name of its deck profile) -> name on the card
NAMES = {"Zoom": "Zoom", "Teams": "Microsoft Teams", "Google Meet": "Google Meet"}

ZOOM_MEETING_PROCESS = "CptHost"
# who records from the microphone: bundle id prefix or folder of the app, per meeting app
MIC_OWNERS = {
    "Zoom": (("us.zoom.",), "/zoom.us.app/"),
    "Teams": (("com.microsoft.teams",), "/Microsoft Teams.app/"),
}
MEET_URL = re.compile(r"\bmeet\.google\.com/[a-z]{3}-[a-z]{4}-[a-z]{3}(?![a-z-])")


# ---- parsing (pure) ---------------------------------------------------------------------------

def parse_ps(text: str) -> dict[int, str]:
    """`ps -Ao pid=,comm=` as {pid: executable path}."""
    procs = {}
    for line in text.splitlines():
        pid, _, path = line.strip().partition(" ")
        if pid.isdigit() and path:
            procs[int(pid)] = path.strip()
    return procs


def names(procs: dict[int, str]) -> set[str]:
    return {os.path.basename(path) for path in procs.values()}


def mic_users(inputs: list[tuple[int, str]], procs: dict[int, str]) -> set[str]:
    """Meeting apps among the processes that record from a microphone ((pid, bundle id) pairs)."""
    found = set()
    for pid, bundle in inputs:
        path = procs.get(pid, "")
        for app, (prefixes, folder) in MIC_OWNERS.items():
            if bundle.startswith(prefixes) or folder in path:
                found.add(app)
    return found


def meet_open(urls: str) -> bool:
    """True if one of the tab addresses (one per line) is a Meet call, not Meet's start page."""
    return any(MEET_URL.search(line) for line in urls.splitlines())


def detect(running: set[str], mic: set[str], meet: bool) -> str:
    """The app with a running meeting, "" if none. Zoom before Teams before Meet."""
    if ZOOM_MEETING_PROCESS in running or "Zoom" in mic:
        return "Zoom"
    if "Teams" in mic:
        return "Teams"
    return "Google Meet" if meet else ""


class Debounce:
    """A meeting starts at once and ends only after `misses` polls in a row without it, so a
    short gap (e.g. the microphone reopening) does not flap the deck."""

    def __init__(self, misses: int = 2) -> None:
        self.misses = misses
        self.current = ""
        self._gone = 0

    def update(self, found: str) -> str:
        if found:
            self.current, self._gone = found, 0
        elif self.current:
            self._gone += 1
            if self._gone >= self.misses:
                self.current, self._gone = "", 0
        return self.current


# ---- reading the Mac --------------------------------------------------------------------------

class _CoreAudio:
    """Per-process audio input state from CoreAudio (kAudioHardwarePropertyProcessObjectList)."""

    class Address(ctypes.Structure):
        _fields_ = [("selector", ctypes.c_uint32), ("scope", ctypes.c_uint32), ("element", ctypes.c_uint32)]

    def __init__(self) -> None:
        self.ca = ctypes.CDLL("/System/Library/Frameworks/CoreAudio.framework/CoreAudio")
        self.cf = ctypes.CDLL("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation")
        self.cf.CFStringGetCString.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_long, ctypes.c_uint32]
        self.cf.CFRelease.argtypes = [ctypes.c_void_p]

    @staticmethod
    def _code(s: str) -> int:
        return int.from_bytes(s.encode(), "big")

    def _get(self, obj: int, selector: str, value: ctypes._SimpleCData) -> int:
        addr = self.Address(self._code(selector), self._code("glob"), 0)
        size = ctypes.c_uint32(ctypes.sizeof(value))
        return self.ca.AudioObjectGetPropertyData(obj, ctypes.byref(addr), 0, None, ctypes.byref(size),
                                                  ctypes.byref(value))

    def inputs(self) -> list[tuple[int, str]] | None:
        """(pid, bundle id) of every process that records audio now; None without the API (macOS < 14)."""
        addr = self.Address(self._code("prs#"), self._code("glob"), 0)
        size = ctypes.c_uint32(0)
        if self.ca.AudioObjectGetPropertyDataSize(1, ctypes.byref(addr), 0, None, ctypes.byref(size)) != 0:
            return None
        objs = (ctypes.c_uint32 * (size.value // 4))()
        if self.ca.AudioObjectGetPropertyData(1, ctypes.byref(addr), 0, None, ctypes.byref(size), objs) != 0:
            return None
        out = []
        for obj in objs:
            running = ctypes.c_uint32(0)
            if self._get(obj, "piri", running) != 0 or not running.value:
                continue
            pid, ref = ctypes.c_int32(0), ctypes.c_void_p()
            self._get(obj, "ppid", pid)
            bundle = ""
            if self._get(obj, "pbid", ref) == 0 and ref.value:
                buf = ctypes.create_string_buffer(256)
                if self.cf.CFStringGetCString(ref.value, buf, 256, 0x08000100):  # UTF-8
                    bundle = buf.value.decode(errors="replace")
                self.cf.CFRelease(ref.value)
            out.append((pid.value, bundle))
        return out


_audio: _CoreAudio | None = None


def audio_inputs() -> list[tuple[int, str]] | None:
    global _audio
    try:
        _audio = _audio or _CoreAudio()
        return _audio.inputs()
    except (OSError, AttributeError) as exc:
        log.debug("CoreAudio: %s", exc)
        return None


def _urls_script(app: str) -> str:
    return f"""
set out to ""
tell application "{app}"
  repeat with w in windows
    repeat with t in tabs of w
      set u to (URL of t) as text
      if u contains "meet.google.com/" then set out to out & u & linefeed
    end repeat
  end repeat
end tell
return out
"""


async def _ps() -> dict[int, str]:
    proc = await asyncio.create_subprocess_exec("ps", "-Ao", "pid=,comm=", stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.DEVNULL)
    out, _ = await proc.communicate()
    return parse_ps(out.decode(errors="replace"))


async def read() -> str:
    procs = await _ps()
    running = names(procs)
    inputs = await asyncio.get_running_loop().run_in_executor(None, audio_inputs)
    found = detect(running, mic_users(inputs or [], procs), False)
    if found:
        return found
    for app, _ in BROWSERS:
        if app not in running:
            continue
        try:
            if meet_open(await _osascript(_urls_script(app))):
                return "Google Meet"
        except OSError as exc:  # not allowed to control this browser (yet)
            log.debug("meet tabs in %s: %s", app, exc)
    return ""


async def announce(hub: Hub, meeting: str) -> None:
    """Status dot, card and deck profile for a meeting that started (or "" for one that ended)."""
    if meeting:
        await hub.set_status(STATUS_KEY, "Meeting läuft", "red")
        await hub.notify("Meeting läuft", NAMES.get(meeting, meeting), kind="meeting", color="red",
                         cap="Meeting", haptic=1)
    else:
        await hub.set_status(STATUS_KEY, "", "")
    await hub.set_meeting(meeting)


async def watch(hub: Hub, interval: float = 3.0) -> None:
    if sys.platform != "darwin":
        return
    debounce = Debounce()
    current = ""
    while True:
        try:
            now = debounce.update(await read())
        except OSError as exc:
            log.debug("meeting: %s", exc)
            now = current
        if now != current:
            log.info("meeting %s", f"in {now}" if now else "ended")
            current = now
            await announce(hub, now)
        await asyncio.sleep(interval)
