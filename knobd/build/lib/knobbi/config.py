"""knobd configuration (TOML), with built-in deck profiles for common Mac apps."""

from __future__ import annotations

import json
import tomllib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

from . import protocol

TERMINALS = ["Terminal", "iTerm2", "Ghostty", "Warp", "kitty", "Alacritty", "WezTerm"]
CHROMIUM = ["Brave Browser", "Google Chrome", "Arc", "Microsoft Edge", "Chromium", "Vivaldi"]

# icon: a symbol from protocol.ICONS; color: from protocol.COLORS; state: live state of the key
# (music = playing, mute = sound off, mic = microphone off; in config.toml also "cmd:<shell>",
# on while the command exits 0). Shortcuts are written as on a US keyboard; knobd swaps y and z
# for QWERTZ layouts (keyboard.py).
DEFAULT_PROFILES: list[dict[str, Any]] = [
    {
        "name": "Terminal",
        "apps": TERMINALS,
        "actions": [
            {"id": "enter", "label": "Eingabe bestätigen", "kind": "keys", "keys": "enter", "icon": "enter", "color": "green"},
            {"id": "esc", "label": "Claude unterbrechen", "kind": "keys", "keys": "esc", "icon": "stop", "color": "red"},
            {"id": "ctrlc", "label": "Abbrechen (Ctrl-C)", "kind": "keys", "keys": "ctrl+c", "icon": "close", "color": "red"},
            {"id": "history", "label": "Verlauf", "kind": "dial", "left": "up", "right": "down", "icon": "dial", "color": "blue"},
            {"id": "tab", "label": "Neuer Tab", "kind": "keys", "keys": "cmd+t", "icon": "plus", "color": "orange"},
            {"id": "clear", "label": "Bildschirm leeren", "kind": "keys", "keys": "cmd+k", "icon": "trash", "color": "gray"},
        ],
    },
    {
        "name": "Claude",
        "apps": ["Claude"],
        "actions": [
            {"id": "new", "label": "Neue Sitzung", "kind": "keys", "keys": "cmd+n", "icon": "plus", "color": "orange"},
            {"id": "waiting", "label": "Wartende Sitzung", "kind": "keys", "keys": "cmd+shift+j", "icon": "bell", "color": "yellow"},
            {"id": "send", "label": "Senden", "kind": "keys", "keys": "enter", "icon": "send", "color": "green"},
            {"id": "stop", "label": "Stopp", "kind": "keys", "keys": "esc", "icon": "stop", "color": "red"},
            {"id": "palette", "label": "Befehle", "kind": "keys", "keys": "cmd+k", "icon": "search", "color": "blue"},
            {"id": "sidebar", "label": "Seitenleiste", "kind": "keys", "keys": "cmd+b", "icon": "sidebar", "color": "gray"},
            {"id": "terminal", "label": "Terminal", "kind": "keys", "keys": "cmd+j", "icon": "terminal", "color": "gray"},
            {"id": "diff", "label": "Änderungen", "kind": "keys", "keys": "cmd+shift+d", "icon": "file", "color": "blue"},
        ],
    },
    {
        "name": "Browser",
        "apps": CHROMIUM,
        "actions": [
            {"id": "back", "label": "Zurück", "kind": "keys", "keys": "cmd+left", "icon": "back", "color": "blue"},
            {"id": "forward", "label": "Vorwärts", "kind": "keys", "keys": "cmd+right", "icon": "forward", "color": "blue"},
            {"id": "tabs", "label": "Tabs wechseln", "kind": "dial", "left": "cmd+alt+left", "right": "cmd+alt+right", "icon": "tabs", "color": "orange"},
            {"id": "scroll", "label": "Scrollen", "kind": "dial", "left": "up", "right": "down", "icon": "dial", "color": "blue"},
            {"id": "reload", "label": "Neu laden", "kind": "keys", "keys": "cmd+r", "icon": "reload", "color": "green"},
            {"id": "newtab", "label": "Neuer Tab", "kind": "keys", "keys": "cmd+t", "icon": "plus", "color": "orange"},
            {"id": "close", "label": "Tab schließen", "kind": "keys", "keys": "cmd+w", "icon": "close", "color": "red"},
            {"id": "reopen", "label": "Tab wieder öffnen", "kind": "keys", "keys": "cmd+shift+t", "icon": "reopen", "color": "yellow"},
        ],
    },
    # Meeting profiles: also chosen while a meeting runs in the app, whatever is in front (meeting.py).
    {
        "name": "Zoom",
        "apps": ["zoom.us", "Zoom"],
        "actions": [
            {"id": "mute", "label": "Mikrofon an/aus", "kind": "keys", "keys": "cmd+shift+a", "icon": "mic", "color": "red"},
            {"id": "video", "label": "Kamera an/aus", "kind": "keys", "keys": "cmd+shift+v", "icon": "camera", "color": "blue"},
            {"id": "hand", "label": "Hand heben/senken", "kind": "keys", "keys": "alt+y", "icon": "hand", "color": "yellow"},
            {"id": "share", "label": "Bildschirm teilen", "kind": "keys", "keys": "cmd+shift+s", "icon": "share", "color": "green"},
            # closes the meeting window; Zoom asks whether to leave
            {"id": "leave", "label": "Meeting verlassen", "kind": "keys", "keys": "cmd+w", "icon": "phone", "color": "red"},
        ],
    },
    {
        "name": "Teams",
        "apps": ["Microsoft Teams", "Microsoft Teams classic", "MSTeams"],
        "actions": [
            {"id": "mute", "label": "Mikrofon an/aus", "kind": "keys", "keys": "cmd+shift+m", "icon": "mic", "color": "red"},
            {"id": "video", "label": "Kamera an/aus", "kind": "keys", "keys": "cmd+shift+o", "icon": "camera", "color": "blue"},
            {"id": "hand", "label": "Hand heben/senken", "kind": "keys", "keys": "cmd+shift+k", "icon": "hand", "color": "yellow"},
            {"id": "leave", "label": "Auflegen", "kind": "keys", "keys": "cmd+shift+h", "icon": "phone", "color": "red"},
        ],
    },
    {
        "name": "Google Meet",
        "apps": [],  # runs in a browser: only chosen while a Meet call is open
        "actions": [
            {"id": "mute", "label": "Mikrofon an/aus", "kind": "keys", "keys": "cmd+d", "icon": "mic", "color": "red"},
            {"id": "video", "label": "Kamera an/aus", "kind": "keys", "keys": "cmd+e", "icon": "camera", "color": "blue"},
            {"id": "hand", "label": "Hand heben/senken", "kind": "keys", "keys": "ctrl+cmd+h", "icon": "hand", "color": "yellow"},
            # Meet has no shortcut to leave; closing the tab leaves the call
            {"id": "leave", "label": "Tab schließen (verlassen)", "kind": "keys", "keys": "cmd+w", "icon": "phone", "color": "red"},
        ],
    },
    {
        "name": "Musik",
        "apps": ["Spotify", "Music", "Musik"],
        "actions": [
            {"id": "play", "label": "Play / Pause", "kind": "media", "media": "play_pause", "state": "music", "color": "green"},
            {"id": "next", "label": "Nächster Titel", "kind": "media", "media": "next", "color": "blue"},
            {"id": "volume", "label": "Lautstärke", "kind": "dial", "left": "vol_down", "right": "vol_up", "icon": "volume", "color": "orange"},
            {"id": "prev", "label": "Vorheriger Titel", "kind": "media", "media": "prev", "color": "blue"},
            {"id": "mute", "label": "Ton aus", "kind": "media", "media": "mute", "state": "mute", "color": "gray"},
        ],
    },
    {
        "name": "Mac",
        "apps": ["*"],
        "actions": [
            {"id": "play", "label": "Play / Pause", "kind": "media", "media": "play_pause", "state": "music", "color": "green"},
            {"id": "next", "label": "Nächster Titel", "kind": "media", "media": "next", "color": "blue"},
            {"id": "volume", "label": "Lautstärke", "kind": "dial", "left": "vol_down", "right": "vol_up", "icon": "volume", "color": "orange"},
            {"id": "mic", "label": "Mikrofon", "kind": "mic", "state": "mic", "color": "green"},
            {"id": "mute", "label": "Ton aus", "kind": "media", "media": "mute", "state": "mute", "color": "gray"},
            {"id": "lock", "label": "Bildschirm sperren", "kind": "keys", "keys": "ctrl+cmd+q", "icon": "lock", "color": "gray"},
        ],
    },
]


@dataclass
class Profile:
    name: str
    apps: list[str]
    actions: list[dict[str, Any]]

    def matches(self, app: str) -> bool:
        return "*" in self.apps or app.lower() in (a.lower() for a in self.apps)

    def device_actions(self, layout: Callable[[str], str] = lambda k: k) -> list[dict[str, Any]]:
        """What the board gets; `layout` maps US shortcuts to the Mac's keyboard (keyboard.py)."""
        out = []
        for a in self.actions[: protocol.MAX_ACTIONS]:
            d = protocol.device_action(a)
            for key in ("keys", "left", "right"):
                if key in d and d[key] not in protocol.MEDIA:
                    d[key] = layout(d[key])
            out.append(d)
        return out

    def action(self, action_id: str) -> dict[str, Any] | None:
        return next((a for a in self.actions if str(a["id"]) == action_id), None)


@dataclass
class NtfyConfig:
    server: str = "https://ntfy.sh"
    topic: str = ""
    token: str = ""  # literal token; prefer token_keychain
    token_keychain: str = ""  # macOS Keychain service name holding the token


@dataclass
class Config:
    port: str = ""
    host: str = ""  # board on the Wi-Fi, e.g. "knobbi.local"; empty = USB
    pair_code: str = ""  # shown on the board under Verbindung
    wifi_fallback: bool = True  # USB unplugged: reach the board over the Wi-Fi (learned over USB)
    ask_timeout: float = 45.0
    nowplaying: bool = True  # Spotify/Music track for the "spotify" widget
    meeting: bool = True  # detect Zoom/Teams/Meet meetings (status dot, meeting deck profile)
    profiles: list[Profile] = field(default_factory=list)
    ntfy: NtfyConfig = field(default_factory=NtfyConfig)
    widgets: list[dict[str, Any]] = field(default_factory=list)
    path: Path | None = None  # config.toml; the deck editor's file sits next to it
    toml_profiles: set[str] = field(default_factory=set)
    edited_profiles: set[str] = field(default_factory=set)

    def profile_for(self, app: str) -> Profile:
        for profile in self.profiles:
            if "*" not in profile.apps and profile.matches(app):
                return profile
        for profile in self.profiles:
            if profile.matches(app):
                return profile
        return Profile("Mac", ["*"], [])

    def meeting_profile(self, meeting: str) -> Profile | None:
        """The deck profile for a meeting in `meeting` ("Zoom", "Teams", "Google Meet"), by name."""
        return next((p for p in self.profiles if p.name.lower() == meeting.lower()), None)


def _profiles(raw: list[dict[str, Any]]) -> list[Profile]:
    profiles = []
    for p in raw:
        profile = Profile(name=str(p["name"]), apps=[str(a) for a in p.get("apps", [])], actions=list(p.get("actions", [])))
        profile.device_actions()  # validate early, with a clear error
        profiles.append(profile)
    return profiles


def load(path: Path | None) -> Config:
    """Load the config file; a missing file gives the defaults."""
    data: dict[str, Any] = {}
    if path and path.exists():
        with path.open("rb") as fh:
            data = tomllib.load(fh)
    cfg = Config(
        port=str(data.get("device", {}).get("port", "")),
        host=str(data.get("device", {}).get("host", "")),
        pair_code=str(data.get("device", {}).get("pair_code", "")),
        wifi_fallback=bool(data.get("device", {}).get("wifi_fallback", True)),
        ask_timeout=float(data.get("claude", {}).get("ask_timeout", 45)),
        nowplaying=bool(data.get("spotify", {}).get("enabled", True)),
        meeting=bool(data.get("meeting", {}).get("enabled", True)),
        widgets=list(data.get("widgets", [])),
    )
    # Order of precedence by name: the deck editor (deck.json), config.toml, built-in.
    edited = load_edited(deck_file(path))
    custom = _profiles(data.get("profiles", []))
    cfg.toml_profiles = {p.name for p in custom}
    cfg.edited_profiles = {p.name for p in edited}
    names = cfg.edited_profiles
    custom = edited + [p for p in custom if p.name not in names]
    names = {p.name for p in custom}
    cfg.profiles = custom + [p for p in _profiles(DEFAULT_PROFILES) if p.name not in names]
    cfg.path = path
    n = data.get("ntfy", {})
    cfg.ntfy = NtfyConfig(
        server=str(n.get("server", "https://ntfy.sh")).rstrip("/"),
        topic=str(n.get("topic", "")),
        token=str(n.get("token", "")),
        token_keychain=str(n.get("token_keychain", "")),
    )
    return cfg


def deck_file(config_path: Path | None) -> Path | None:
    """deck.json next to config.toml: the profiles saved by the deck editor in the board's web app."""
    return config_path.with_name("deck.json") if config_path else None


def load_edited(path: Path | None) -> list[Profile]:
    """Profiles from deck.json; a broken file counts as empty (the editor rewrites it whole)."""
    if not path or not path.exists():
        return []
    try:
        raw = json.loads(path.read_text())
        # checked with the full rules: actions the editor could not create came in locked, as
        # copies from config.toml (deck._from_editor), and only knobd writes this file
        return _profiles(list(raw.get("profiles", [])))
    except (OSError, ValueError, KeyError, TypeError, AttributeError, protocol.ProtocolError):
        return []


def save_edited(path: Path, profiles: list[dict[str, Any]]) -> None:
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps({"profiles": profiles}, ensure_ascii=False, indent=1))
    tmp.replace(path)
