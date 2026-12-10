#!/usr/bin/env python3
"""Add the Knobbi hooks (knobd/claude-hooks.json) to Claude Code's ~/.claude/settings.json.

Keeps everything else, backs the file up first and adds nothing twice, so it can run again after
an update. Removes nothing.

    python3 knobd/scripts/install-hooks.py [--settings PATH]
"""
import argparse
import json
import pathlib
import shutil
import sys

HOOKS = pathlib.Path(__file__).resolve().parent.parent / "claude-hooks.json"


def merge(settings: dict, hooks: dict) -> int:
    """Add each hook entry that is not there yet. Returns how many were added."""
    added = 0
    have = settings.setdefault("hooks", {})
    for event, entries in hooks.items():
        present = have.setdefault(event, [])
        for entry in entries:
            if entry not in present:
                present.append(entry)
                added += 1
    return added


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--settings", default=str(pathlib.Path.home() / ".claude" / "settings.json"))
    args = parser.parse_args(argv)
    path = pathlib.Path(args.settings)
    hooks = json.loads(HOOKS.read_text(encoding="utf-8"))["hooks"]
    settings = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
    if not isinstance(settings, dict):
        print(f"{path} ist kein JSON-Objekt, nichts geändert.", file=sys.stderr)
        return 1
    added = merge(settings, hooks)
    if not added:
        print("Die Knobbi-Hooks sind schon eingetragen.")
        return 0
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        shutil.copy2(path, path.with_name(path.name + ".bak-knobbi"))
    path.write_text(json.dumps(settings, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"{added} Hooks in {path} eingetragen (Sicherung: {path.name}.bak-knobbi). "
          "Sie gelten ab der nächsten Claude-Code-Sitzung.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
