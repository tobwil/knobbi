"""Load of the Mac (CPU, memory, heat) as data for the "mac" widget. Needs no sudo and no permission.

- CPU: busy share of all cores since the last read, from the kernel's tick counters
  (host_statistics HOST_CPU_LOAD_INFO through ctypes; the same numbers `top` uses, without its
  one-second sample).
- Memory: "memory used" as in Activity Monitor (app memory + wired + compressed), from `vm_stat`,
  relative to the physical memory.
- Heat: the thermal state macOS gives every app (NSProcessInfo.thermalState, read with JXA). Apple
  Silicon has no CPU temperature without root; with a battery, `ioreg` tells its temperature.
"""

from __future__ import annotations

import asyncio
import ctypes
import ctypes.util
import logging
import os
import re
import sys
import time
from typing import Any

from .hub import Hub

log = logging.getLogger(__name__)

WIDGET_ID = "mac"

# NSProcessInfoThermalState: nominal, fair, serious, critical
THERMAL = {0: "normal", 1: "erhöht", 2: "hoch", 3: "kritisch"}
THERMAL_COLOR = {0: "green", 1: "green", 2: "yellow", 3: "red"}

_THERMAL_SCRIPT = 'ObjC.import("Foundation"); $.NSProcessInfo.processInfo.thermalState'
_VM_LINE = re.compile(r'^(?:Pages |")?([^":]+?)"?:\s+(\d+)\.?$')
_PAGE_SIZE = re.compile(r"page size of (\d+) bytes")
_BATTERY_TEMP = re.compile(r'^\s*"Temperature" = (\d+)$', re.M)


# ---- CPU --------------------------------------------------------------------------------------

def cpu_percent(before: tuple[int, ...], after: tuple[int, ...]) -> int | None:
    """Busy share in percent between two readings of (user, system, idle, nice) ticks."""
    delta = [b - a for a, b in zip(before, after)]
    total = sum(delta)
    if total <= 0 or any(d < 0 for d in delta):
        return None
    return round(100 * (total - delta[2]) / total)


class _Mach:
    """host_statistics(HOST_CPU_LOAD_INFO) of libSystem, loaded once."""

    HOST_CPU_LOAD_INFO = 3
    CPU_STATE_MAX = 4

    def __init__(self) -> None:
        libc = ctypes.CDLL(ctypes.util.find_library("c"))
        libc.mach_host_self.restype = ctypes.c_uint
        self._stats = libc.host_statistics
        self._host = libc.mach_host_self()

    def ticks(self) -> tuple[int, ...] | None:
        info = (ctypes.c_uint * self.CPU_STATE_MAX)()
        count = ctypes.c_uint(self.CPU_STATE_MAX)
        if self._stats(self._host, self.HOST_CPU_LOAD_INFO, info, ctypes.byref(count)) != 0:
            return None
        return tuple(info)


_mach: _Mach | None = None


def cpu_ticks() -> tuple[int, ...] | None:
    global _mach
    if sys.platform != "darwin":
        return None
    try:
        _mach = _mach or _Mach()
        return _mach.ticks()
    except (OSError, AttributeError) as exc:
        log.debug("cpu ticks: %s", exc)
        return None


# ---- memory -----------------------------------------------------------------------------------

def parse_vm_stat(text: str) -> dict[str, int]:
    """`vm_stat` as {"page size": bytes, "free": pages, "wired down": pages, ...}."""
    out: dict[str, int] = {}
    size = _PAGE_SIZE.search(text)
    if size:
        out["page size"] = int(size.group(1))
    for line in text.splitlines():
        match = _VM_LINE.match(line.strip())
        if match:
            out[match.group(1).strip().lower()] = int(match.group(2))
    return out


def memory_used(vm: dict[str, int], total_bytes: int) -> tuple[int, float] | None:
    """Activity Monitor's "memory used" (app memory + wired + compressed) as (percent, GB)."""
    try:
        app = vm["anonymous pages"] - vm.get("purgeable", 0)
        pages = app + vm["wired down"] + vm.get("occupied by compressor", 0)
        used = pages * vm["page size"]
    except KeyError:
        return None
    if total_bytes <= 0:
        return None
    return round(100 * used / total_bytes), round(used / 1e9, 1)


def physical_memory() -> int:
    try:
        return os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE")
    except (OSError, ValueError):
        return 0


# ---- heat -------------------------------------------------------------------------------------

def parse_battery_temp(text: str) -> float | None:
    """Battery temperature in °C from `ioreg -rn AppleSmartBattery` (the value is in 1/100 °C)."""
    match = _BATTERY_TEMP.search(text)
    if not match:
        return None
    celsius = int(match.group(1)) / 100
    return round(celsius, 1) if 0 < celsius < 100 else None


def parse_thermal(text: str) -> int | None:
    try:
        state = int(text.strip())
    except ValueError:
        return None
    return state if state in THERMAL else None


# ---- widget data ------------------------------------------------------------------------------

def data(cpu: int | None, mem: tuple[int, float] | None, total_bytes: int, thermal: int | None,
         battery: float | None, now: float) -> dict[str, Any]:
    """Data for the "mac" widget. Missing values are left out (the widget shows "–")."""
    d: dict[str, Any] = {"updated": int(now)}
    if cpu is not None:
        d["cpu"] = cpu
    if mem:
        d["ram"], d["ram_gb"] = mem
        d["ram_total_gb"] = round(total_bytes / 2**30)
    if thermal is not None:
        d["thermal"] = thermal
        d["waerme"] = THERMAL[thermal]
        d["farbe"] = THERMAL_COLOR[thermal]
    if battery is not None:
        d["akku_temp"] = battery
    # the second half of the sub line: battery temperature while all is calm, else the heat
    if battery is not None and not thermal:
        d["temp"] = f"Akku {round(battery)} °C"
    elif thermal is not None:
        d["temp"] = f"Wärme {THERMAL[thermal]}"
    else:
        d["temp"] = ""
    return d


async def _run(*args: str) -> str:
    proc = await asyncio.create_subprocess_exec(*args, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.DEVNULL)
    out, _ = await proc.communicate()
    return out.decode(errors="replace") if proc.returncode == 0 else ""


async def read(last_ticks: tuple[int, ...] | None) -> tuple[dict[str, Any], tuple[int, ...] | None]:
    """One reading. Returns the widget data and the CPU ticks to compare with next time."""
    ticks = cpu_ticks()
    cpu = cpu_percent(last_ticks, ticks) if last_ticks and ticks else None
    total = physical_memory()
    vm, thermal, battery = await asyncio.gather(
        _run("vm_stat"),
        _run("osascript", "-l", "JavaScript", "-e", _THERMAL_SCRIPT),
        _run("ioreg", "-rn", "AppleSmartBattery", "-d", "1"),
    )
    d = data(cpu, memory_used(parse_vm_stat(vm), total), total, parse_thermal(thermal),
             parse_battery_temp(battery), time.time())
    return d, ticks


def _key(d: dict[str, Any]) -> tuple:
    return tuple(d.get(k) for k in ("cpu", "ram", "thermal", "temp"))


async def watch(hub: Hub, interval: float = 5.0, refresh: float = 60.0) -> None:
    """Push the Mac's load to the board when it changes, at least every `refresh` seconds."""
    if sys.platform != "darwin":
        return
    ticks = cpu_ticks()
    last: tuple | None = None
    sent_at = 0.0
    while True:
        await asyncio.sleep(interval)
        if not hub.connected:
            last = None
            ticks = cpu_ticks()
            continue
        try:
            d, ticks = await read(ticks)
        except OSError as exc:
            log.debug("mac stats: %s", exc)
            continue
        now = time.monotonic()
        if "cpu" in d and (_key(d) != last or now - sent_at >= refresh):
            if await hub.send({"t": "widget_data", "id": WIDGET_ID, "data": d}):
                last, sent_at = _key(d), now
