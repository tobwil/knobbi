"""The deck on the Mac side: actions knobd carries out, live key states, and the deck editor.

Actions: the board types shortcuts and media keys itself; for the kinds in protocol.MAC_KINDS it
sends {"t": "action", "id": …} and knobd does the work here (open an app or URL, run an Apple
Shortcut, switch the microphone, a sequence of steps, a command or an HTTP request).

States: a key with "state" shows what is true right now. knobd sends
{"t": "deck_state", "states": {"<id>": {"on": bool, "icon"?, "color"?, "label"?}}} whenever that changes.

Editor: the board's web app edits profiles through the board, which relays
{"t": "knobd_req", "ref", "req": {"op": …}} and returns knobd's {"t": "knobd_res", "ref", "res"}.
Edited profiles go to deck.json next to config.toml. The editor cannot create actions that run a
command or call a URL (protocol.WEB_KINDS); such actions from config.toml show up locked.
"""

from __future__ import annotations

import asyncio
import json
import logging
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

from . import config as config_mod
from . import protocol
from .actions import run_action
from .config import Profile
from .hub import Hub

log = logging.getLogger(__name__)

STATE_EVERY = 2.0     # seconds between state checks while the profile has keys with a state
CMD_STATE_EVERY = 10.0  # "cmd:" states run a command: less often
_mic_restore = 75      # input volume to go back to when the microphone is switched on again


# ---- microphone -------------------------------------------------------------------------------

async def _osascript(script: str) -> str | None:
    proc = await asyncio.create_subprocess_exec("osascript", "-e", script, stdout=asyncio.subprocess.PIPE,
                                                stderr=asyncio.subprocess.DEVNULL)
    out, _ = await proc.communicate()
    return out.decode(errors="replace").strip() if proc.returncode == 0 else None


async def mic_level() -> int | None:
    """Input volume 0-100 (0 = microphone off), None if unknown."""
    out = await _osascript("input volume of (get volume settings)")
    try:
        return int(out) if out not in (None, "missing value") else None
    except ValueError:
        return None


async def mic_toggle() -> bool | None:
    """Microphone off if it is on, else back on. Returns True if it is now off."""
    global _mic_restore
    level = await mic_level()
    if level is None:
        return None
    if level > 0:
        _mic_restore = level
        await _osascript("set volume input volume 0")
        return True
    await _osascript(f"set volume input volume {_mic_restore}")
    return False


# ---- actions ----------------------------------------------------------------------------------

async def _exec(*argv: str) -> tuple[int, str]:
    try:
        proc = await asyncio.create_subprocess_exec(*argv, stdout=asyncio.subprocess.PIPE,
                                                    stderr=asyncio.subprocess.STDOUT)
        out, _ = await asyncio.wait_for(proc.communicate(), 60)
    except (OSError, asyncio.TimeoutError) as exc:
        return -1, str(exc)
    return proc.returncode or 0, out.decode(errors="replace").strip()


def open_argv(target: str) -> list[str]:
    """`open` for a URL or a file path, `open -a` for an app name."""
    target = target.strip()
    if "://" in target or target.startswith("/"):
        return ["open", target]
    if target.startswith("~"):
        return ["open", str(Path(target).expanduser())]
    return ["open", "-a", target]


def _http(action: dict[str, Any]) -> tuple[int, str]:
    method = str(action.get("method", "GET")).upper()
    body = action.get("body")
    data = (json.dumps(body) if isinstance(body, (dict, list)) else str(body)).encode() if body is not None else None
    req = urllib.request.Request(str(action["url"]), data=data, method=method,
                                 headers={"Content-Type": "application/json"} if isinstance(body, (dict, list)) else {})
    try:
        with urllib.request.urlopen(req, timeout=10) as r:
            return r.status, r.read(200).decode(errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, ""
    except OSError as e:
        return 0, str(e)


async def _step(hub: Hub, profile: Profile, step: dict[str, Any]) -> str:
    """Do one step of an action; returns an error text or ""."""
    kind = step.get("kind")
    if kind in ("keys", "media"):
        msg = {"t": "press", kind: hub.layout(step[kind]) if kind == "keys" else step[kind]}
        return "" if await hub.send(msg) else "Board nicht verbunden"
    if kind == "delay":
        await asyncio.sleep(float(step.get("seconds", 0.3)))
        return ""
    if kind == "open":
        code, out = await _exec(*open_argv(str(step["open"])))
        return "" if code == 0 else (out or f"open: Fehler {code}")
    if kind == "shortcut":
        code, out = await _exec("shortcuts", "run", str(step["shortcut"]))
        return "" if code == 0 else (out or f"Kurzbefehl: Fehler {code}")
    if kind == "mic":
        return "" if await mic_toggle() is not None else "Mikrofon nicht erreichbar"
    if kind == "http":
        status, out = await asyncio.to_thread(_http, step)
        return "" if 200 <= status < 300 else (f"HTTP {status}" if status else out)
    if kind == "run":
        await run_action(hub, profile, step)
        return ""
    return f"unbekannt: {kind}"


async def run(hub: Hub, profile: Profile, action: dict[str, Any]) -> None:
    """Carry out an action of a kind in protocol.MAC_KINDS; tell the knob only when it failed
    ("run" reports itself, as before)."""
    kind = action.get("kind")
    label = str(action.get("label", action.get("id", "")))
    if kind == "run":
        await run_action(hub, profile, action)
        return
    error = ""
    if kind == "multi":
        for step in action.get("steps", []):
            error = await _step(hub, profile, step)
            if error:
                break
    else:
        error = await _step(hub, profile, action)
    if error:
        log.info("deck action %s failed: %s", action.get("id"), error)
        await hub.notify(f"{label}: ging nicht", protocol.clip(error, 120), kind="run", color="red",
                         cap=profile.name, haptic=14)
    hub.deck_dirty.set()  # a key with a state may have changed


# ---- live states ------------------------------------------------------------------------------

def look(source: str, on: bool) -> dict[str, Any]:
    """How a key with a built-in state source looks."""
    if source == "music":
        return {"on": on, "icon": "pause" if on else "play", "label": "Pause" if on else "Play"}
    if source == "mute":
        return {"on": on, "icon": "mute", "color": "red" if on else "gray",
                "label": "Ton ist aus" if on else "Ton aus"}
    if source == "mic":
        return {"on": on, "icon": "mic-off" if on else "mic", "color": "red" if on else "green",
                "label": "Mikrofon ist aus" if on else "Mikrofon an"}
    return {"on": on}


async def _cmd_state(command: str) -> bool | None:
    try:
        proc = await asyncio.create_subprocess_shell(command, stdout=asyncio.subprocess.DEVNULL,
                                                     stderr=asyncio.subprocess.DEVNULL)
        return await asyncio.wait_for(proc.wait(), 5) == 0
    except (OSError, asyncio.TimeoutError):
        return None


async def states(hub: Hub, profile: Profile, cmd_cache: dict[str, tuple[float, bool | None]],
                 mic=mic_level) -> dict[str, dict[str, Any]]:
    out: dict[str, dict[str, Any]] = {}
    mic_off: bool | None = None
    for a in profile.actions[: protocol.MAX_ACTIONS]:
        source = str(a.get("state", ""))
        if not source:
            continue
        on: bool | None
        if source == "music":
            on = hub.facts.get("playing")
        elif source == "mute":
            on = hub.facts.get("muted")
        elif source == "mic":
            if mic_off is None:
                level = await mic()
                mic_off = None if level is None else level == 0
            on = mic_off
        elif source.startswith("cmd:"):
            at, on = cmd_cache.get(source, (0.0, None))
            if time.monotonic() - at >= CMD_STATE_EVERY:
                on = await _cmd_state(source[4:])
                cmd_cache[source] = (time.monotonic(), on)
        else:
            on = None
        if on is not None:
            out[str(a["id"])] = look(source, bool(on))
    return out


async def watch(hub: Hub) -> None:
    """Send the key states of the current profile when they change (and after every new context)."""
    sent: tuple[str, str] | None = None
    cmd_cache: dict[str, tuple[float, bool | None]] = {}
    while True:
        try:
            await asyncio.wait_for(hub.deck_dirty.wait(), STATE_EVERY)
        except asyncio.TimeoutError:
            pass
        hub.deck_dirty.clear()
        profile = hub.profile
        if not hub.connected or not profile:
            sent = None
            continue
        if not any(a.get("state") for a in profile.actions):
            continue
        now = await states(hub, profile, cmd_cache)
        key = (f"{profile.name}#{hub.context_count}", json.dumps(now, sort_keys=True))
        if key != sent and await hub.send({"t": "deck_state", "states": now}):
            sent = key


# ---- editor (relayed by the board's web app) ----------------------------------------------------

def _source(cfg: config_mod.Config, name: str) -> str:
    if name in cfg.edited_profiles:
        return "editor"
    return "config" if name in cfg.toml_profiles else "builtin"


def _for_editor(profile: Profile) -> dict[str, Any]:
    """A profile as the editor sees it: actions it may not create are shown locked, without the
    command or URL in them."""
    actions = []
    for a in profile.actions:
        a = dict(a, auto_icon=protocol.default_icon(a))  # what the key shows without an own icon
        steps_ok = all(s.get("kind") in protocol.WEB_STEP_KINDS for s in a.get("steps", []))
        state_ok = str(a.get("state", "")) in ("", "music", "mute", "mic")
        if a.get("kind") in protocol.WEB_KINDS and steps_ok and state_ok:
            actions.append(dict(a))
        else:
            actions.append({k: a[k] for k in ("id", "label", "kind", "icon", "color", "auto_icon") if k in a} | {"locked": True})
    return {"name": profile.name, "apps": profile.apps, "actions": actions}


def _from_editor(sent: dict[str, Any], old: Profile | None) -> dict[str, Any]:
    """Check a profile from the editor and put locked actions back as they were configured."""
    name = str(sent.get("name", "")).strip()
    if not name or len(name) > 32:
        raise protocol.ProtocolError("Der Profilname fehlt oder ist zu lang.")
    apps = [str(a).strip() for a in sent.get("apps", []) if str(a).strip()]
    actions = []
    for a in list(sent.get("actions", []))[: protocol.MAX_ACTIONS]:
        if not isinstance(a, dict):
            raise protocol.ProtocolError("Eine Aktion ist kaputt.")
        if a.get("locked"):
            orig = old.action(str(a.get("id"))) if old else None
            if not orig:
                raise protocol.ProtocolError(f"Die gesperrte Aktion {a.get('id')!r} gibt es nicht.")
            actions.append(orig)
            continue
        a = {k: v for k, v in a.items() if v not in ("", None) and k != "auto_icon"}
        protocol.check_action(a, web=True)
        actions.append(a)
    ids = [str(a["id"]) for a in actions]
    if len(set(ids)) != len(ids):
        raise protocol.ProtocolError("Zwei Aktionen haben dieselbe ID.")
    return {"name": name, "apps": apps, "actions": actions}


def _edited_raw(cfg: config_mod.Config) -> list[dict[str, Any]]:
    path = config_mod.deck_file(cfg.path)
    try:
        return list(json.loads(path.read_text()).get("profiles", [])) if path and path.exists() else []
    except (OSError, ValueError, AttributeError):
        return []


async def editor(hub: Hub, req: dict[str, Any]) -> dict[str, Any]:
    """One request from the deck editor. Answers {"ok": True, …} or {"ok": False, "error": text}."""
    cfg = hub.config
    op = req.get("op")
    try:
        if op == "deck_list":
            return {"ok": True, "app": hub.app, "active": hub.profile.name if hub.profile else "",
                    "profiles": [{"name": p.name, "apps": p.apps, "n": len(p.actions), "source": _source(cfg, p.name)}
                                 for p in cfg.profiles],
                    "icons": sorted(protocol.ICONS), "colors": sorted(protocol.COLORS),
                    "kinds": sorted(protocol.WEB_KINDS), "media": sorted(protocol.MEDIA),
                    "max_actions": protocol.MAX_ACTIONS}
        if op == "deck_get":
            p = next((p for p in cfg.profiles if p.name == req.get("name")), None)
            if not p:
                return {"ok": False, "error": "Profil nicht gefunden."}
            return {"ok": True, "source": _source(cfg, p.name), "profile": _for_editor(p)}
        if op in ("deck_put", "deck_reset"):
            path = config_mod.deck_file(cfg.path)
            if not path:
                return {"ok": False, "error": "knobd hat keine Konfigurationsdatei."}
            raw = _edited_raw(cfg)
            if op == "deck_put":
                sent = req.get("profile") or {}
                old_name = str(req.get("old_name") or sent.get("name", ""))
                old = next((p for p in cfg.profiles if p.name == old_name), None)
                profile = _from_editor(sent, old)
                raw = [p for p in raw if p.get("name") not in (old_name, profile["name"])] + [profile]
            else:
                raw = [p for p in raw if p.get("name") != req.get("name")]
            path.parent.mkdir(parents=True, exist_ok=True)
            config_mod.save_edited(path, raw)
            hub.config = config_mod.load(cfg.path)
            await hub.reload_profiles()
            return {"ok": True}
    except (protocol.ProtocolError, ValueError, TypeError, KeyError) as exc:
        return {"ok": False, "error": str(exc)}
    except OSError as exc:
        return {"ok": False, "error": f"Speichern ging nicht: {exc}"}
    return {"ok": False, "error": f"unbekannte Anfrage {op!r}"}
