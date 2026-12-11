"""The Mac's keyboard layout, for shortcuts the board types.

The board is a USB keyboard and sends key *positions* (HID usages), which macOS turns into characters
with the selected layout. Shortcuts in the deck are written as on a US keyboard; on a QWERTZ layout
(German, Austrian, Swiss, Czech, …) the keys Y and Z trade places, so knobd swaps them before the
board gets them: "alt+y" (Zoom: raise hand) must press the key that says Y there.
"""

from __future__ import annotations

import subprocess
import sys

QWERTZ = ("german", "austrian", "swiss", "czech", "slovak", "hungarian", "slovenian", "croatian", "polish")


def layout_name() -> str:
    """Name of the selected keyboard layout, e.g. "German"; "" when unknown or not on a Mac."""
    if sys.platform != "darwin":
        return ""
    try:
        out = subprocess.run(["defaults", "read", "com.apple.HIToolbox", "AppleSelectedInputSources"],
                             capture_output=True, text=True, timeout=5).stdout
    except (OSError, subprocess.SubprocessError):
        return ""
    for line in out.splitlines():
        if '"KeyboardLayout Name"' in line:
            return line.split("=", 1)[1].strip().strip(";").strip().strip('"')
    return ""


def is_qwertz(name: str) -> bool:
    n = name.lower()
    # "Polish Pro" and "Czech-QWERTY" are QWERTY layouts
    return any(n.startswith(q) for q in QWERTZ) and "qwerty" not in n and "pro" not in n


def mapper(name: str):
    """Function that turns a US shortcut ("alt+y") into the one to press on layout `name`."""
    if not is_qwertz(name):
        return lambda spec: spec

    def swap(spec: str) -> str:
        *mods, key = spec.split("+")
        key = {"y": "z", "z": "y"}.get(key, key)
        return "+".join([*mods, key])

    return swap
