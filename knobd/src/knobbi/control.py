"""Local control socket: knobctl and hook scripts talk to knobd through it (one JSON line each way)."""

from __future__ import annotations

import asyncio
import json
import logging
import os
from pathlib import Path
from typing import Any

from . import claude_usage
from .hooks import handle_hook
from .hub import Hub

log = logging.getLogger(__name__)

MAX_REQUEST = 1_000_000


async def dispatch(hub: Hub, req: dict[str, Any]) -> dict[str, Any]:
    op = req.get("op")
    if op == "ping":
        return {"ok": True, "connected": hub.connected}
    if op == "state":
        return {"ok": True, "state": hub.snapshot()}
    if op == "hook":
        payload = req.get("payload")
        if not isinstance(payload, dict):
            return {"ok": False, "error": "payload must be an object"}
        timeout = req.get("ask_timeout")
        output = await handle_hook(hub, payload, where=str(req.get("where", "local")),
                                   ask_timeout=float(timeout) if timeout else None)
        return {"ok": True, "output": output}
    if op == "notify":
        delivered = await hub.notify(str(req.get("title", "")), str(req.get("body", "")),
                                     kind=str(req.get("kind", "info")), color=str(req.get("color", "white")),
                                     cap=str(req.get("cap", "")), foot=str(req.get("foot", "")),
                                     haptic=int(req.get("haptic", 1)))
        return {"ok": True, "delivered": delivered}
    if op == "status":
        await hub.set_status(str(req["key"]), str(req.get("label", "")), str(req.get("color", "")))
        return {"ok": True}
    if op == "timeline":
        await hub.set_upcoming(list(req.get("items", [])))
        return {"ok": True}
    if op == "widget_add":
        spec = req.get("spec")
        if not isinstance(spec, dict):
            return {"ok": False, "error": "spec must be an object"}
        return await hub.widget_call({"t": "widget_install", "spec": spec})
    if op == "widget_remove":
        return await hub.widget_call({"t": "widget_remove", "id": str(req.get("id", ""))})
    if op == "widget_list":
        return await hub.widget_call({"t": "widget_list"})
    if op == "widget_data":
        if not isinstance(req.get("data"), (dict, list)):
            return {"ok": False, "error": "data must be JSON object or array"}
        return {"ok": True, "delivered": await hub.send({"t": "widget_data", "id": str(req.get("id", "")),
                                                         "data": req["data"]})}
    if op == "claude_usage":
        return {"ok": True, "delivered": await claude_usage.report(hub, req.get("rate_limits"))}
    if op == "bootloader":
        if not hub.connected or (hub.link and hub.link.over_wifi):
            return {"ok": False, "error": "Nur mit dem Knobbi am USB-Kabel."}
        return {"ok": True, "delivered": await hub.send({"t": "bootloader"})}
    if op == "energy":
        if not hub.connected:
            return {"ok": False, "error": "Der Knobbi ist nicht verbunden."}
        msg = {"t": "energy_cfg", **{k: str(req.get(k, "")) for k in ("wr1", "wr2", "goe")},
               "unit": int(req.get("unit", 1))}
        return {"ok": True, "delivered": await hub.send(msg)}
    if op == "input":  # simulated knob and touch, for layout checks with screenshots
        msg = {"t": "input", "what": str(req.get("what", "")), "n": int(req.get("n", 1)),
               "x": int(req.get("x", 180)), "y": int(req.get("y", 180))}
        return {"ok": True, "delivered": await hub.send(msg)}
    if op == "settings":
        msg = {"t": "settings", **{k: int(req[k]) for k in ("standby_min", "brightness") if k in req}}
        return {"ok": True, "delivered": await hub.send(msg)}
    if op == "shot_token":
        if hub.link and hub.link.over_wifi:
            return {"ok": False, "error": "Screenshots nur mit dem Knobbi am USB-Kabel."}
        token = await hub.shot_token()
        ip = (hub.wifi or {}).get("ip") or (await hub.wifi_status()).get("ip")
        if not token or not ip:
            return {"ok": False, "error": "Der Knobbi gibt kein Token oder ist nicht im WLAN."}
        return {"ok": True, "token": token, "ip": ip}
    if op == "wifi_status":
        if not hub.connected:
            return {"ok": False, "error": "Der Knobbi ist nicht verbunden."}
        return {"ok": True, "wifi": await hub.wifi_status()}
    if op == "wifi":
        return await hub.set_wifi(str(req.get("ssid", "")), str(req.get("pass", "")),
                                  float(req.get("timeout", 30)))
    if op == "haptic":
        return {"ok": True, "delivered": await hub.send({"t": "haptic", "effect": int(req.get("effect", 1))})}
    return {"ok": False, "error": f"unknown op {op!r}"}


async def serve(hub: Hub, path: Path) -> asyncio.base_events.Server:
    path.parent.mkdir(parents=True, exist_ok=True)
    os.chmod(path.parent, 0o700)
    if path.exists():
        path.unlink()

    async def client(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        try:
            line = await reader.readline()
            if not line or len(line) > MAX_REQUEST:
                return
            try:
                req = json.loads(line)
                reply = await dispatch(hub, req) if isinstance(req, dict) else {"ok": False, "error": "not an object"}
            except (ValueError, KeyError, TypeError) as exc:
                reply = {"ok": False, "error": str(exc)}
            writer.write(json.dumps(reply, ensure_ascii=False).encode() + b"\n")
            await writer.drain()
        except (ConnectionError, asyncio.IncompleteReadError):
            pass
        finally:
            writer.close()

    server = await asyncio.start_unix_server(client, path=str(path), limit=MAX_REQUEST + 1)
    os.chmod(path, 0o600)
    log.info("control socket at %s", path)
    return server
