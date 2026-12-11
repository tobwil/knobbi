"""File locations for knobd, overridable through environment variables."""

from __future__ import annotations

import os
import sys
from pathlib import Path


def socket_path() -> Path:
    """Unix socket that knobctl uses to reach knobd."""
    if env := os.environ.get("KNOBBI_SOCKET"):
        return Path(env)
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "Knobbi" / "knobd.sock"
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    base = Path(runtime) / "knobbi" if runtime else Path(f"/tmp/knobbi-{os.getuid()}")
    return base / "knobd.sock"


def config_path() -> Path:
    if env := os.environ.get("KNOBBI_CONFIG"):
        return Path(env)
    return Path.home() / ".config" / "knobbi" / "config.toml"


def net_key_path() -> Path:
    """Where the board's Wi-Fi address and pairing code are kept (only readable by the user)."""
    if env := os.environ.get("KNOBBI_NET_KEY"):
        return Path(env)
    return config_path().parent / "board.json"


def sessions_path() -> Path:
    """The Claude sessions knobd knows, kept across restarts."""
    if env := os.environ.get("KNOBBI_SESSIONS"):
        return Path(env)
    return socket_path().parent / "sessions.json"
