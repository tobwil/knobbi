"""Deck actions of kind 'run': shell commands that knobd runs on the Mac."""

from __future__ import annotations

import asyncio
import logging
import os
from pathlib import Path
from typing import Any

from .config import Profile
from .hub import Hub
from .protocol import clip

log = logging.getLogger(__name__)
RUN_TIMEOUT_S = 15 * 60


async def run_action(hub: Hub, profile: Profile, action: dict[str, Any]) -> None:
    command = str(action["run"])
    cwd = Path(os.path.expanduser(str(action.get("cwd", "~"))))
    label = str(action.get("label", command))
    log.info("running %r in %s", command, cwd)
    try:
        proc = await asyncio.create_subprocess_shell(command, cwd=cwd, stdout=asyncio.subprocess.PIPE,
                                                     stderr=asyncio.subprocess.STDOUT)
        out, _ = await asyncio.wait_for(proc.communicate(), RUN_TIMEOUT_S)
        code = proc.returncode
    except asyncio.TimeoutError:
        proc.kill()
        await hub.notify(f"{label}: Zeitüberschreitung", f"Nach {RUN_TIMEOUT_S // 60} Minuten abgebrochen.",
                         kind="run", color="red", cap=profile.name, haptic=14)
        return
    except OSError as exc:
        await hub.notify(f"{label} startet nicht", str(exc), kind="run", color="red", cap=profile.name, haptic=14)
        return
    lines = [ln for ln in out.decode(errors="replace").splitlines() if ln.strip()]
    tail = clip(lines[-1], 120) if lines else ""
    if code == 0:
        await hub.notify(f"{label}: fertig", tail, kind="run", color="green", cap=profile.name, haptic=10)
    else:
        await hub.notify(f"{label}: Fehler {code}", tail, kind="run", color="red", cap=profile.name, haptic=14)
