"""knobd configuration (TOML), with built-in deck profiles for common Mac apps."""

from __future__ import annotations

import tomllib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import protocol

TERMINALS = ["Terminal", "iTerm2", "Ghostty", "Warp", "kitty", "Alacritty", "WezTerm"]

DEFAULT_PROFILES: list[dict[str, Any]] = [
    {
        "name": "Terminal",
        "apps": TERMINALS,
        "actions": [
            {"id": "enter", "label": "Eingabe bestätigen", "kind": "keys", "keys": "enter"},
            {"id": "esc", "label": "Claude unterbrechen", "kind": "keys", "keys": "esc"},
            {"id": "ctrlc", "label": "Abbrechen (Ctrl-C)", "kind": "keys", "keys": "ctrl+c"},
            {"id": "tab", "label": "Neuer Tab", "kind": "keys", "keys": "cmd+t"},
            {"id": "clear", "label": "Bildschirm leeren", "kind": "keys", "keys": "cmd+k"},
        ],
    },
    # Meeting profiles: also chosen while a meeting runs in the app, whatever is in front (meeting.py).
    {
        "name": "Zoom",
        "apps": ["zoom.us", "Zoom"],
        "actions": [
            {"id": "mute", "label": "Mikrofon an/aus", "kind": "keys", "keys": "cmd+shift+a"},
            {"id": "video", "label": "Kamera an/aus", "kind": "keys", "keys": "cmd+shift+v"},
            {"id": "hand", "label": "Hand heben/senken", "kind": "keys", "keys": "alt+y"},
            {"id": "share", "label": "Bildschirm teilen", "kind": "keys", "keys": "cmd+shift+s"},
            # closes the meeting window; Zoom asks whether to leave
            {"id": "leave", "label": "Meeting verlassen", "kind": "keys", "keys": "cmd+w"},
        ],
    },
    {
        "name": "Teams",
        "apps": ["Microsoft Teams", "Microsoft Teams classic", "MSTeams"],
        "actions": [
            {"id": "mute", "label": "Mikrofon an/aus", "kind": "keys", "keys": "cmd+shift+m"},
            {"id": "video", "label": "Kamera an/aus", "kind": "keys", "keys": "cmd+shift+o"},
            {"id": "hand", "label": "Hand heben/senken", "kind": "keys", "keys": "cmd+shift+k"},
            {"id": "leave", "label": "Auflegen", "kind": "keys", "keys": "cmd+shift+h"},
        ],
    },
    {
        "name": "Google Meet",
        "apps": [],  # runs in a browser: only chosen while a Meet call is open
        "actions": [
            {"id": "mute", "label": "Mikrofon an/aus", "kind": "keys", "keys": "cmd+d"},
            {"id": "video", "label": "Kamera an/aus", "kind": "keys", "keys": "cmd+e"},
            {"id": "hand", "label": "Hand heben/senken", "kind": "keys", "keys": "ctrl+cmd+h"},
            # Meet has no shortcut to leave; closing the tab leaves the call
            {"id": "leave", "label": "Tab schließen (verlassen)", "kind": "keys", "keys": "cmd+w"},
        ],
    },
    {
        "name": "Musik",
        "apps": ["Spotify", "Music", "Musik"],
        "actions": [
            {"id": "play", "label": "Play / Pause", "kind": "media", "media": "play_pause"},
            {"id": "next", "label": "Nächster Titel", "kind": "media", "media": "next"},
            {"id": "prev", "label": "Vorheriger Titel", "kind": "media", "media": "prev"},
            {"id": "mute", "label": "Ton aus", "kind": "media", "media": "mute"},
        ],
    },
    {
        "name": "Mac",
        "apps": ["*"],
        "actions": [
            {"id": "play", "label": "Play / Pause", "kind": "media", "media": "play_pause"},
            {"id": "next", "label": "Nächster Titel", "kind": "media", "media": "next"},
            {"id": "mute", "label": "Ton aus", "kind": "media", "media": "mute"},
            {"id": "lock", "label": "Bildschirm sperren", "kind": "keys", "keys": "ctrl+cmd+q"},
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

    def device_actions(self) -> list[dict[str, Any]]:
        return [protocol.device_action(a) for a in self.actions[: protocol.MAX_ACTIONS]]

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
    ask_timeout: float = 45.0
    nowplaying: bool = True  # Spotify/Music track for the "spotify" widget
    meeting: bool = True  # detect Zoom/Teams/Meet meetings (status dot, meeting deck profile)
    profiles: list[Profile] = field(default_factory=list)
    ntfy: NtfyConfig = field(default_factory=NtfyConfig)
    widgets: list[dict[str, Any]] = field(default_factory=list)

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
        ask_timeout=float(data.get("claude", {}).get("ask_timeout", 45)),
        nowplaying=bool(data.get("spotify", {}).get("enabled", True)),
        meeting=bool(data.get("meeting", {}).get("enabled", True)),
        widgets=list(data.get("widgets", [])),
    )
    custom = _profiles(data.get("profiles", []))
    names = {p.name for p in custom}
    cfg.profiles = custom + [p for p in _profiles(DEFAULT_PROFILES) if p.name not in names]
    n = data.get("ntfy", {})
    cfg.ntfy = NtfyConfig(
        server=str(n.get("server", "https://ntfy.sh")).rstrip("/"),
        topic=str(n.get("topic", "")),
        token=str(n.get("token", "")),
        token_keychain=str(n.get("token_keychain", "")),
    )
    return cfg
