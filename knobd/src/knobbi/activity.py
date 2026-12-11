"""Several Macs, one knob: the Mac you are using takes it.

Every Mac runs knobd and stays connected to the board (USB or Wi-Fi). The board tells each one whether
it has the knob ({"t": "owner", "you": …}). A knobd without the knob watches its Mac: as soon as the
keyboard, mouse or trackpad is used (macOS HIDIdleTime), it sends {"t": "claim", "name", "bt"} and the
board switches: deck, sessions and widgets come from this Mac, and the keys go to it (USB if it is the
Mac on the cable, else Bluetooth, found by `bt`, the Mac's Bluetooth address).
"""

from __future__ import annotations

import asyncio
import json
import logging
import subprocess
import sys
import time

from .hub import Hub

log = logging.getLogger(__name__)

ACTIVE_S = 2.0    # used within this many seconds = the user is at this Mac
CLAIM_EVERY = 5.0  # at most one claim this often (two Macs used at once would otherwise flip-flop)


def idle_seconds() -> float | None:
    """Seconds since the last keyboard, mouse or trackpad input on this Mac."""
    try:
        out = subprocess.run(["ioreg", "-c", "IOHIDSystem", "-d", "4"], capture_output=True, text=True, timeout=3).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    for line in out.splitlines():
        if '"HIDIdleTime"' in line:
            try:
                return int(line.rsplit("=", 1)[1].strip()) / 1e9
            except ValueError:
                return None
    return None


def computer_name() -> str:
    try:
        return subprocess.run(["scutil", "--get", "ComputerName"], capture_output=True, text=True,
                              timeout=3).stdout.strip()[:31]
    except (OSError, subprocess.SubprocessError):
        return ""


def bluetooth_address() -> str:
    """The Mac's Bluetooth controller address ("A0:9A:…"), "" if unknown."""
    try:
        out = subprocess.run(["system_profiler", "SPBluetoothDataType", "-json"], capture_output=True, text=True,
                             timeout=15).stdout
        info = json.loads(out)["SPBluetoothDataType"][0]
        return str(info.get("controller_properties", {}).get("controller_address", "")).upper()
    except (OSError, subprocess.SubprocessError, ValueError, KeyError, IndexError, TypeError):
        return ""


def identity() -> dict[str, str]:
    return {"name": computer_name(), "bt": bluetooth_address()}


def should_claim(owner: bool, linked: bool, idle: float | None, last_claim: float, now: float) -> bool:
    return linked and not owner and idle is not None and idle < ACTIVE_S and now - last_claim >= CLAIM_EVERY


async def watch(hub: Hub, interval: float = 1.0) -> None:
    if sys.platform != "darwin":
        return
    hub.identity = await asyncio.to_thread(identity)
    log.info("this Mac: %s (Bluetooth %s)", hub.identity["name"] or "?", hub.identity["bt"] or "?")
    last_claim = 0.0
    while True:
        await asyncio.sleep(interval)
        linked = bool(hub.link and hub.link.connected)
        if not linked or hub.owner:
            continue
        idle = await asyncio.to_thread(idle_seconds)
        now = time.monotonic()
        if should_claim(hub.owner, linked, idle, last_claim, now):
            last_claim = now
            log.info("user at this Mac: taking the knob")
            await hub.claim()
