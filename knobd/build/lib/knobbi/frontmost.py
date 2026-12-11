"""Which app is in front on the Mac. Uses `lsappinfo`, which needs no extra permissions."""

from __future__ import annotations

import asyncio
import logging
import re
import sys

from .hub import Hub

log = logging.getLogger(__name__)
_NAME = re.compile(r'"LSDisplayName"\s*=\s*"([^"]*)"')


async def _run(*args: str) -> str:
    proc = await asyncio.create_subprocess_exec(*args, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.DEVNULL)
    out, _ = await proc.communicate()
    return out.decode(errors="replace").strip()


async def front_app() -> str:
    asn = await _run("lsappinfo", "front")
    if not asn:
        return ""
    match = _NAME.search(await _run("lsappinfo", "info", "-only", "name", asn))
    return match.group(1) if match else ""


async def watch(hub: Hub, interval: float = 1.0) -> None:
    """Tell the hub whenever the front app changes."""
    if sys.platform != "darwin":
        log.info("not on macOS: deck stays on the default profile")
        await hub.set_app("")
        return
    last = None
    while True:
        try:
            app = await front_app()
        except OSError as exc:
            log.warning("lsappinfo failed: %s", exc)
            app = ""
        if app and app != last:
            last = app
            await hub.set_app(app)
        await asyncio.sleep(interval)
