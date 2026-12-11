"""Central state of knobd: what the board should show, and the open approval requests."""

from __future__ import annotations

import asyncio
import itertools
import json
import logging
import os
import time
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any, Awaitable, Callable

from . import protocol
from .config import Config, Profile
from .transport import Link

log = logging.getLogger(__name__)

SESSION_STATES = {"idle", "working", "waiting", "done"}
MAX_SESSIONS = 8
SESSION_KEEP_S = 12 * 3600  # sessions quiet this long are not brought back after a restart

# Why the board could not join a network (wifi_err_reason_t of ESP-IDF), in words.
WIFI_REASONS = {
    2: "Anmeldung abgelaufen, Passwort prüfen",
    15: "Passwort falsch",
    201: "Netz nicht gefunden (der Knobbi kann nur 2,4 GHz)",
    202: "Anmeldung abgelehnt, Passwort prüfen",
    204: "Passwort falsch",
    205: "Verbindung fehlgeschlagen",
}

ActionHandler = Callable[[Profile, dict[str, Any]], Awaitable[None]]
RequestHandler = Callable[["Hub", dict[str, Any]], Awaitable[dict[str, Any]]]


@dataclass
class Session:
    id: str
    name: str
    where: str = "local"
    state: str = "idle"
    since: int = field(default_factory=lambda: int(time.time()))
    text: str = ""

    def message(self) -> dict[str, Any]:
        return {"t": "session", **asdict(self)}


class Hub:
    def __init__(self, config: Config, link: Link | None = None) -> None:
        self.config = config
        self.sessions: dict[str, Session] = {}
        self.statuses: dict[str, dict[str, Any]] = {}
        self.upcoming: list[dict[str, Any]] = []
        self.app = ""
        self.meeting = ""
        self.profile: Profile | None = None
        self.pending: dict[str, asyncio.Future[bool]] = {}
        self.on_action: ActionHandler | None = None
        self.on_request: RequestHandler | None = None  # deck editor, relayed by the board (deck.editor)
        self.facts: dict[str, Any] = {}  # what the watchers know: playing, muted (deck key states)
        self.deck_dirty = asyncio.Event()  # check the key states now
        self.context_count = 0
        self.layout: Callable[[str], str] = lambda spec: spec  # US shortcut → this Mac's layout
        # several Macs: the board says whether this one has the knob (activity.py); old firmware never
        # does, so a knobd counts as owner until told otherwise
        self.owner = True
        self.identity: dict[str, str] = {"name": "", "bt": ""}
        self.board: dict[str, Any] = {}
        self.widget_replies: dict[str, asyncio.Future[dict[str, Any]]] = {}
        self.wifi: dict[str, Any] = {}
        self._shot_token: asyncio.Future[str] | None = None
        self._wifi_changed = asyncio.Event()
        self._ids = itertools.count(1)
        self.link: Link | None = None
        self.sessions_file: Path | None = None
        if link:
            self.attach(link)

    # ---- sessions across restarts ---------------------------------------------
    def load_sessions(self, path: Path) -> None:
        """Bring back the sessions of the last run, so a restart of knobd does not empty the list."""
        self.sessions_file = path
        try:
            saved = json.loads(path.read_text())
        except (OSError, ValueError):
            return
        now = time.time()
        for raw in saved if isinstance(saved, list) else []:
            try:
                session = Session(id=str(raw["id"]), name=str(raw["name"]), where=str(raw.get("where", "local")),
                                  state=str(raw.get("state", "idle")), since=int(raw.get("since", 0)),
                                  text=str(raw.get("text", "")))
            except (KeyError, TypeError, ValueError):
                continue
            if now - session.since > SESSION_KEEP_S:
                continue
            if session.state not in SESSION_STATES:
                session.state = "idle"
            if session.state == "waiting":
                session.state = "working"  # the question it waited on went with the old knobd
            self.sessions[session.id] = session
        self._trim_sessions()
        if self.sessions:
            log.info("brought back %d Claude session(s) from the last run", len(self.sessions))

    def _save_sessions(self) -> None:
        if not self.sessions_file:
            return
        try:
            self.sessions_file.parent.mkdir(parents=True, exist_ok=True)
            tmp = self.sessions_file.with_suffix(".tmp")
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)  # prompts can be private
            with os.fdopen(fd, "w") as fh:
                json.dump([asdict(s) for s in self.sessions.values()], fh, ensure_ascii=False)
            os.replace(tmp, self.sessions_file)
        except OSError as exc:
            log.warning("cannot save the sessions: %s", exc)

    # ---- link ---------------------------------------------------------------
    def attach(self, link: Link) -> None:
        self.link = link
        link.on_message = self.handle
        link.on_connect = self.resync
        link.on_disconnect = self._disconnected

    @property
    def connected(self) -> bool:
        """Connected and this Mac has the knob: only then is there anyone to show things to."""
        return bool(self.link and self.link.connected and self.owner)

    async def send(self, msg: dict[str, Any]) -> bool:
        if not self.link:
            return False
        if not self.owner and msg.get("t") not in ("claim", "host", "ping"):
            return False  # another Mac has the knob; the board would drop it anyway
        return await self.link.send(msg)

    async def claim(self) -> bool:
        """The user is at this Mac: ask the board for the knob."""
        return await self.link.send({"t": "claim", **self.identity}) if self.link else False

    async def resync(self) -> None:
        """Send everything the board should show (after connect and after 'hello')."""
        await self.send(sync_message())
        for session in self.sessions.values():
            await self.send(session.message())
        for status in self.statuses.values():
            await self.send({"t": "status", **status})
        await self.send({"t": "timeline", "items": self.upcoming})
        if self.profile:
            await self.send(self._context_message())

    async def _disconnected(self) -> None:
        self.owner = True
        for fut in self.pending.values():
            if not fut.done():
                fut.cancel()

    # ---- messages from the board -------------------------------------------
    async def handle(self, msg: dict[str, Any]) -> None:
        t = msg.get("t")
        if t == "hello":
            self.board = msg
            log.info("board firmware %s", msg.get("fw"))
            await self.resync()
        elif t in ("widget_result", "widget_list"):
            fut = self.widget_replies.get(str(msg.get("ref")))
            if fut and not fut.done():
                fut.set_result(msg)
        elif t == "wifi_status":
            self.wifi = {k: msg.get(k) for k in ("state", "ssid", "ip", "reason")}
            self._wifi_changed.set()
        elif t == "shot_token":
            fut = self._shot_token
            if fut and not fut.done():
                fut.set_result(str(msg.get("token", "")))
        elif t == "decision":
            fut = self.pending.get(str(msg.get("id")))
            if fut and not fut.done():
                fut.set_result(bool(msg.get("allow")))
        elif t == "owner":
            await self._owner(bool(msg.get("you")))
        elif t == "action":
            await self._action(msg)
        elif t == "knobd_req":
            asyncio.create_task(self._request(msg))
        elif t == "log":
            log.log(logging.WARNING if msg.get("level") in ("warn", "error") else logging.INFO, "board: %s", msg.get("msg"))
        elif t == "pong":
            pass
        else:
            log.debug("unknown message from board: %s", t)

    async def _action(self, msg: dict[str, Any]) -> None:
        action = self.profile.action(str(msg.get("id"))) if self.profile else None
        if not action or action.get("kind") not in protocol.MAC_KINDS:
            log.info("board sent %s %s", msg.get("kind"), msg.get("id"))
            if action and action.get("state"):
                self.deck_dirty.set()  # e.g. play/pause typed by the board
            return
        if self.on_action:
            asyncio.create_task(self.on_action(self.profile, action))

    async def _owner(self, you: bool) -> None:
        was, self.owner = self.owner, you
        if you:
            await self.link.send({"t": "host", **self.identity}) if self.link else None
            if not was:
                log.info("this Mac has the knob now")
                await self.resync()
        elif was:
            log.info("another Mac has the knob")

    async def _request(self, msg: dict[str, Any]) -> None:
        req = msg.get("req") if isinstance(msg.get("req"), dict) else {}
        res = await self.on_request(self, req) if self.on_request else {"ok": False, "error": "knobd kann das nicht"}
        await self.send({"t": "knobd_res", "ref": msg.get("ref"), "res": res})

    async def reload_profiles(self) -> None:
        """After the deck editor saved: choose the profile again and send it even if it is the same."""
        self.profile = None
        await self._pick_profile()

    # ---- state changes -------------------------------------------------------
    async def set_session(self, sid: str, **fields: Any) -> Session | None:
        if fields.get("state") == "ended":
            removed = self.sessions.pop(sid, None)
            if removed:
                self._save_sessions()
                await self.send({"t": "session", "id": sid, "state": "ended"})
            return None
        session = self.sessions.get(sid)
        if session is None:
            session = Session(id=sid, name=str(fields.get("name") or sid[:8]))
            self.sessions[sid] = session
            self._trim_sessions()
        state = fields.get("state")
        if state in SESSION_STATES and state != session.state:
            session.state = state
            session.since = int(time.time())
        for key in ("name", "where", "text"):
            if fields.get(key):
                setattr(session, key, str(fields[key]))
        self._save_sessions()
        await self.send(session.message())
        return session

    def _trim_sessions(self) -> None:
        while len(self.sessions) > MAX_SESSIONS:
            victims = sorted(self.sessions.values(), key=lambda s: (s.state not in ("done", "idle"), s.since))
            self.sessions.pop(victims[0].id)

    async def notify(self, title: str, body: str = "", *, kind: str = "info", color: str = "white",
                     cap: str = "", foot: str = "", haptic: int = 1) -> bool:
        return await self.send({"t": "notify", "kind": kind, "color": color, "cap": cap,
                                "title": title, "body": body, "foot": foot, "haptic": haptic})

    async def set_status(self, key: str, label: str, color: str) -> None:
        if color:
            self.statuses[key] = {"key": key, "label": label, "color": color}
        else:
            self.statuses.pop(key, None)
        await self.send({"t": "status", "key": key, "label": label, "color": color})

    async def set_upcoming(self, items: list[dict[str, Any]]) -> None:
        self.upcoming = sorted(items, key=lambda i: i["at"])[:12]
        await self.send({"t": "timeline", "items": self.upcoming})

    async def set_app(self, app: str) -> None:
        self.app = app
        await self._pick_profile()

    async def set_meeting(self, meeting: str) -> None:
        """A meeting runs in `meeting` ("Zoom", "Teams", "Google Meet"), "" when none. While one runs,
        its profile replaces the one of the front app."""
        self.meeting = meeting
        await self._pick_profile()

    async def _pick_profile(self) -> None:
        profile = (self.config.meeting_profile(self.meeting) if self.meeting else None) or \
            self.config.profile_for(self.app)
        if profile is not self.profile:
            self.profile = profile
            why = f"meeting in {self.meeting}" if self.meeting else f"front app {self.app}"
            log.info("%s → deck profile %s", why, profile.name)
            await self.send(self._context_message())

    def _context_message(self) -> dict[str, Any]:
        assert self.profile
        self.context_count += 1
        self.deck_dirty.set()  # the board forgets the key states with a new context
        return {"t": "context", "app": self.profile.name, "actions": self.profile.device_actions(self.layout)}

    async def ask(self, session_id: str, title: str, tool: str, detail: str, timeout: float) -> bool | None:
        """Show an approval card. True/False is the answer, None means no answer (fall back to the terminal)."""
        if not self.connected:
            return None
        ask_id = f"a{next(self._ids)}"
        fut: asyncio.Future[bool] = asyncio.get_running_loop().create_future()
        self.pending[ask_id] = fut
        try:
            sent = await self.send({"t": "ask", "id": ask_id, "session": session_id, "title": title, "tool": tool,
                                    "detail": detail, "timeout_s": int(timeout), "haptic": 12})
            if not sent:
                return None
            return await asyncio.wait_for(fut, timeout)
        except (asyncio.TimeoutError, asyncio.CancelledError):
            await self.send({"t": "ask_cancel", "id": ask_id})
            task = asyncio.current_task()
            if task and task.cancelling():  # we were cancelled ourselves, not the future
                raise
            return None
        finally:
            self.pending.pop(ask_id, None)

    async def widget_call(self, msg: dict[str, Any], timeout: float = 8.0) -> dict[str, Any]:
        """Send a widget_* request and wait for the board's reply (matched by "ref")."""
        if not self.connected:
            return {"ok": False, "error": "Kein Knobbi verbunden."}
        ref = f"w{next(self._ids)}"
        fut: asyncio.Future[dict[str, Any]] = asyncio.get_running_loop().create_future()
        self.widget_replies[ref] = fut
        try:
            if not await self.send({**msg, "ref": ref}):
                return {"ok": False, "error": "Senden an den Knobbi fehlgeschlagen."}
            reply = await asyncio.wait_for(fut, timeout)
            reply.setdefault("ok", True)
            return reply
        except asyncio.TimeoutError:
            return {"ok": False, "error": "Der Knobbi hat nicht geantwortet (Firmware zu alt?)."}
        finally:
            self.widget_replies.pop(ref, None)

    async def shot_token(self, timeout: float = 3.0) -> str | None:
        """A token for the board's /api/screenshot, asked for over the link (USB)."""
        self._shot_token = asyncio.get_running_loop().create_future()
        if not await self.send({"t": "shot_token"}):
            return None
        try:
            return await asyncio.wait_for(self._shot_token, timeout)
        except asyncio.TimeoutError:
            return None

    async def wifi_status(self, timeout: float = 2.0) -> dict[str, Any]:
        """Ask the board for its Wi-Fi state."""
        self._wifi_changed.clear()
        if await self.send({"t": "wifi_status"}):
            try:
                await asyncio.wait_for(self._wifi_changed.wait(), timeout)
            except asyncio.TimeoutError:
                pass
        return self.wifi

    async def set_wifi(self, ssid: str, password: str, timeout: float = 30.0) -> dict[str, Any]:
        """Hand a Wi-Fi network to the board over USB and wait until it is online."""
        if not self.connected:
            return {"ok": False, "error": "Der Knobbi ist nicht verbunden."}
        if self.link and self.link.over_wifi:
            return {"ok": False, "error": "Das WLAN lässt sich nur per USB-Kabel ändern."}
        self.wifi = {}
        self._wifi_changed.clear()
        await self.send({"t": "wifi", "ssid": ssid, "pass": password})
        if not ssid:
            return {"ok": True, "wifi": {"state": "off"}}
        deadline = asyncio.get_running_loop().time() + timeout
        while True:
            left = deadline - asyncio.get_running_loop().time()
            if left <= 0:
                break
            try:
                await asyncio.wait_for(self._wifi_changed.wait(), left)
            except asyncio.TimeoutError:
                break
            self._wifi_changed.clear()
            if self.wifi.get("state") == "online":
                return {"ok": True, "wifi": self.wifi}
        if not self.wifi:
            return {"ok": False, "error": "Der Knobbi hat nicht geantwortet (Firmware zu alt?)."}
        reason = int(self.wifi.get("reason") or 0)
        why = WIFI_REASONS.get(reason, f"Grund {reason}" if reason else "keine Antwort vom Router")
        return {"ok": False, "wifi": self.wifi,
                "error": f"Keine Verbindung zu {ssid!r}: {why}. Der Knobbi versucht es weiter."}

    @property
    def board_has_ntfy(self) -> bool:
        """True when the connected board subscribes to ntfy on its own (standalone setup)."""
        return self.connected and bool(self.board.get("ntfy"))

    def snapshot(self) -> dict[str, Any]:
        return {
            "connected": self.connected,
            "owner": self.owner,
            "board": self.board,
            "wifi": self.wifi,
            "app": self.app,
            "meeting": self.meeting,
            "profile": self.profile.name if self.profile else None,
            "sessions": [asdict(s) for s in self.sessions.values()],
            "statuses": list(self.statuses.values()),
            "upcoming": self.upcoming,
            "pending_asks": list(self.pending),
        }


def sync_message() -> dict[str, Any]:
    now = time.time()
    offset = time.localtime(now).tm_gmtoff or 0
    return {"t": "sync", "v": 1, "epoch": int(now), "tz_min": int(offset // 60)}
