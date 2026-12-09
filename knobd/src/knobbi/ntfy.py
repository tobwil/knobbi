"""ntfy subscription: brings Claude Code cloud sessions (and anything else you publish) to the knob."""

from __future__ import annotations

import asyncio
import json
import logging
import subprocess
import threading
import time
import urllib.request
from typing import Any

from . import tls
from .config import NtfyConfig
from .hooks import handle_hook
from .hub import Hub
from .protocol import clip

log = logging.getLogger(__name__)

# Fields the cloud hook script sends, mapped back to Claude Code hook payload fields.
_CLOUD_FIELDS = {"session": "session_id", "name": "session_title", "text": "last_assistant_message",
                 "message": "message", "ntype": "notification_type", "tool": "tool_name"}


def cloud_payload(data: dict[str, Any]) -> dict[str, Any] | None:
    """Rebuild a hook payload from the compact JSON that knobbi-cloud-hook.py publishes."""
    if data.get("knobbi") != 1 or not isinstance(data.get("event"), str):
        return None
    payload: dict[str, Any] = {"hook_event_name": data["event"]}
    for src, dst in _CLOUD_FIELDS.items():
        if data.get(src):
            payload[dst] = data[src]
    if data.get("detail"):
        payload["tool_input"] = {"command": data["detail"]}
    return payload


async def handle_message(hub: Hub, msg: dict[str, Any], topic: str) -> None:
    """Show one ntfy message: Claude cloud events by their meaning, everything else as a card."""
    if hub.board_has_ntfy:
        return  # the board subscribes to ntfy itself; showing it twice would double every card
    tags = msg.get("tags") or []
    text = str(msg.get("message") or "")
    if "knobbi" in tags:
        try:
            payload = cloud_payload(json.loads(text))
        except json.JSONDecodeError:
            payload = None
        if payload:
            await handle_hook(hub, payload, where="cloud")
            return
    priority = int(msg.get("priority") or 3)
    await hub.notify(clip(msg.get("title") or topic, 60), clip(text, 300), kind="ntfy",
                     color="red" if priority >= 4 else "white", cap=f"ntfy · {topic}",
                     haptic=14 if priority >= 4 else 1)


def keychain_token(service: str) -> str:
    """Read a token from the macOS Keychain (`security add-generic-password -s SERVICE -a knobbi -w`)."""
    try:
        out = subprocess.run(["security", "find-generic-password", "-s", service, "-w"],
                             capture_output=True, text=True, timeout=5, check=True)
        return out.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        log.warning("could not read ntfy token %r from the Keychain", service)
        return ""


class NtfySubscriber:
    """Streams https://SERVER/TOPIC/json in a thread, reconnecting with backoff."""

    def __init__(self, hub: Hub, cfg: NtfyConfig) -> None:
        self.hub = hub
        self.cfg = cfg
        self.since = str(int(time.time()))  # only messages from now on
        self._stop = threading.Event()

    async def run(self) -> None:
        loop = asyncio.get_running_loop()
        token = self.cfg.token or (keychain_token(self.cfg.token_keychain) if self.cfg.token_keychain else "")
        thread = threading.Thread(target=self._loop, args=(loop, token), daemon=True)
        thread.start()
        try:
            await asyncio.Event().wait()
        finally:
            self._stop.set()

    def _loop(self, loop: asyncio.AbstractEventLoop, token: str) -> None:
        backoff = 2.0
        while not self._stop.is_set():
            url = f"{self.cfg.server}/{self.cfg.topic}/json?since={self.since}"
            req = urllib.request.Request(url, headers={"User-Agent": "knobd"})
            if token:
                req.add_header("Authorization", f"Bearer {token}")
            try:
                with urllib.request.urlopen(req, timeout=90, context=tls.context()) as resp:
                    log.info("ntfy: subscribed to %s", self.cfg.topic)
                    backoff = 2.0
                    for raw in resp:
                        if self._stop.is_set():
                            return
                        try:
                            msg = json.loads(raw)
                        except json.JSONDecodeError:
                            continue
                        if msg.get("event") != "message":
                            continue
                        self.since = str(msg.get("id") or self.since)
                        asyncio.run_coroutine_threadsafe(handle_message(self.hub, msg, self.cfg.topic), loop)
            except Exception as exc:
                log.warning("ntfy: %s, reconnecting in %.0f s", exc, backoff)
            self._stop.wait(backoff)
            backoff = min(backoff * 2, 60.0)
