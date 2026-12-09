"""knobctl: talk to knobd from the shell and from Claude Code hooks.

Hooks must never get in Claude Code's way: `knobctl hook` always exits 0 and prints
nothing unless the knob answered a permission request.
"""

from __future__ import annotations

import argparse
import json
import socket
import sys
from typing import Any

from . import __version__, paths
from .protocol import COLORS


class NotRunning(Exception):
    pass


def request(req: dict[str, Any], timeout: float = 5.0) -> dict[str, Any]:
    path = str(paths.socket_path())
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
            sock.settimeout(timeout)
            sock.connect(path)
            sock.sendall(json.dumps(req, ensure_ascii=False).encode() + b"\n")
            buf = b""
            while not buf.endswith(b"\n"):
                chunk = sock.recv(65536)
                if not chunk:
                    break
                buf += chunk
    except (FileNotFoundError, ConnectionRefusedError) as exc:
        raise NotRunning(f"knobd is not running ({path})") from exc
    except OSError as exc:  # includes socket.timeout
        raise NotRunning(str(exc)) from exc
    if not buf:
        raise NotRunning("knobd closed the connection")
    return json.loads(buf)


def cmd_hook(args: argparse.Namespace) -> int:
    try:
        payload = json.load(sys.stdin)
    except (json.JSONDecodeError, UnicodeDecodeError):
        return 0
    try:
        reply = request({"op": "hook", "payload": payload, "ask_timeout": args.timeout}, timeout=args.timeout + 5)
    except NotRunning:
        return 0
    output = reply.get("output")
    if output:
        print(json.dumps(output))
    return 0


def _print(reply: dict[str, Any]) -> int:
    print(json.dumps(reply, ensure_ascii=False, indent=2))
    return 0 if reply.get("ok") else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="knobctl", description="Control the Knobbi board through knobd.")
    parser.add_argument("--version", action="version", version=__version__)
    sub = parser.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("hook", help="handle a Claude Code hook event (JSON on stdin)")
    p.add_argument("--timeout", type=float, default=45.0, help="seconds to wait for an answer at the knob")

    p = sub.add_parser("notify", help="show a card on the knob")
    p.add_argument("title")
    p.add_argument("body", nargs="?", default="")
    p.add_argument("--color", choices=sorted(COLORS), default="white")
    p.add_argument("--cap", default="", help="small label in the coloured top band")
    p.add_argument("--haptic", type=int, default=1, help="DRV2605 effect number, 0 for none")

    p = sub.add_parser("status", help="set or clear (--color '') a segment of the status ring")
    p.add_argument("key")
    p.add_argument("--color", default="", help=f"one of {', '.join(sorted(COLORS))}; empty removes it")
    p.add_argument("--label", default="")

    p = sub.add_parser("haptic", help="vibrate")
    p.add_argument("effect", type=int, nargs="?", default=1)

    sub.add_parser("state", help="print what knobd knows")
    sub.add_parser("ping", help="check that knobd runs and the board is connected")

    args = parser.parse_args(argv)
    if args.cmd == "hook":
        return cmd_hook(args)
    try:
        if args.cmd == "notify":
            return _print(request({"op": "notify", "title": args.title, "body": args.body, "color": args.color,
                                   "cap": args.cap, "haptic": args.haptic}))
        if args.cmd == "status":
            if args.color and args.color not in COLORS:
                parser.error(f"unknown color {args.color!r}")
            return _print(request({"op": "status", "key": args.key, "color": args.color, "label": args.label}))
        if args.cmd == "haptic":
            return _print(request({"op": "haptic", "effect": args.effect}))
        if args.cmd == "state":
            return _print(request({"op": "state"}))
        return _print(request({"op": "ping"}))
    except NotRunning as exc:
        print(exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
