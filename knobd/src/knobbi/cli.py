"""knobctl: talk to knobd from the shell and from Claude Code hooks.

Hooks must never get in Claude Code's way: `knobctl hook` always exits 0 and prints
nothing unless the knob answered a permission request.
"""

from __future__ import annotations

import argparse
import getpass
import json
import socket
import subprocess
import sys
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

from . import __version__, config, paths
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


def status_text(payload: dict[str, Any]) -> str:
    """The status line knobctl prints itself: model and usage of the 5-hour and weekly limit."""
    from . import claude_usage  # only here: keeps the other commands quick to start

    parts = []
    model = payload.get("model")
    if isinstance(model, dict) and model.get("display_name"):
        parts.append(str(model["display_name"]))
    names = {"five_hour": "5 h", "seven_day": "Woche"}
    for window, (used, _) in claude_usage.parse(payload.get("rate_limits")).items():
        parts.append(f"{names[window]} {round(used)} %")
    return " · ".join(parts)


def cmd_statusline(args: argparse.Namespace) -> int:
    """statusLine command for Claude Code: hand `rate_limits` to knobd, print a status line.

    With --then, the user's own status line command gets the same input and its output is shown
    instead. Like `knobctl hook`, this never fails and never waits long for knobd.
    """
    raw = sys.stdin.buffer.read()
    try:
        payload = json.loads(raw)
    except (json.JSONDecodeError, UnicodeDecodeError):
        payload = None
    if not isinstance(payload, dict):
        payload = {}
    if isinstance(payload.get("rate_limits"), dict):
        try:
            request({"op": "claude_usage", "rate_limits": payload["rate_limits"]}, timeout=1.0)
        except (NotRunning, ValueError):
            pass
    if args.then:
        try:
            res = subprocess.run(args.then, shell=True, input=raw, capture_output=True, timeout=10)
            sys.stdout.buffer.write(res.stdout)
        except (OSError, subprocess.TimeoutExpired):
            pass
        return 0
    print(status_text(payload))
    return 0


def load_widget(path: str, sets: list[str]) -> dict[str, Any]:
    """Read a widget file and merge --set key=value into its "values"."""
    with (sys.stdin if path == "-" else open(path, encoding="utf-8")) as fh:
        spec = json.load(fh)
    if not isinstance(spec, dict) or spec.get("knobbi_widget") != 1:
        raise ValueError(f"{path}: kein Knobbi-Widget (\"knobbi_widget\": 1 fehlt)")
    keys = {s.get("key") for s in spec.get("settings", []) if isinstance(s, dict)}
    values = dict(spec.get("values") or {})
    for item in sets:
        key, sep, value = item.partition("=")
        if not sep:
            raise ValueError(f"--set erwartet key=wert, nicht {item!r}")
        if keys and key not in keys:
            raise ValueError(f"unbekannte Einstellung {key!r}; vorhanden: {', '.join(sorted(k for k in keys if k))}")
        values[key] = value
    if values:
        spec["values"] = values
    return spec


def cmd_widget(args: argparse.Namespace) -> int:
    if args.wcmd == "add":
        try:
            spec = load_widget(args.file, args.set or [])
        except (OSError, ValueError) as exc:
            print(f"knobctl: {exc}", file=sys.stderr)
            return 1
        reply = request({"op": "widget_add", "spec": spec}, timeout=12)
        if reply.get("ok"):
            print(f"Installiert: {spec.get('name', spec.get('id'))}")
            return 0
    elif args.wcmd == "remove":
        reply = request({"op": "widget_remove", "id": args.id}, timeout=12)
        if reply.get("ok"):
            print(f"Entfernt: {args.id}")
            return 0
    elif args.wcmd == "list":
        reply = request({"op": "widget_list"}, timeout=12)
        if reply.get("ok"):
            widgets = reply.get("widgets") or []
            for w in widgets:
                print(f"{w.get('id', ''):<16} {w.get('type', ''):<6} {w.get('name', ''):<24} {w.get('status', '')}")
            if not widgets:
                print("Keine Widgets installiert.")
            return 0
    else:  # data
        try:
            data = json.load(sys.stdin) if args.json == "-" else json.loads(args.json)
        except json.JSONDecodeError as exc:
            print(f"knobctl: kein gültiges JSON: {exc}", file=sys.stderr)
            return 1
        reply = request({"op": "widget_data", "id": args.id, "data": data})
        if reply.get("ok") and reply.get("delivered"):
            return 0
        reply.setdefault("error", "Kein Knobbi verbunden.")
    print(f"knobctl: {reply.get('error', 'fehlgeschlagen')}", file=sys.stderr)
    return 1


def _print(reply: dict[str, Any]) -> int:
    print(json.dumps(reply, ensure_ascii=False, indent=2))
    return 0 if reply.get("ok") else 1


def cmd_screenshot(args: argparse.Namespace) -> int:
    """Save what the display shows as a BMP (token over USB, picture over Wi-Fi)."""
    reply = request({"op": "shot_token"}, timeout=8)
    if not reply.get("ok"):
        print(f"knobctl: {reply.get('error')}", file=sys.stderr)
        return 1
    url = f"http://{reply['ip']}/api/screenshot?token={reply['token']}"
    try:
        with urllib.request.urlopen(url, timeout=20) as resp:
            Path(args.file).write_bytes(resp.read())
    except OSError as exc:
        print(f"knobctl: Screenshot ging nicht: {exc}", file=sys.stderr)
        return 1
    print(f"Gespeichert: {args.file}")
    return 0


def cmd_ota(args: argparse.Namespace) -> int:
    """Send a firmware image to the board over Wi-Fi (POST /ota, pairing code in a header)."""
    image = Path(args.file).read_bytes()
    if not image or image[0] != 0xE9:
        print(f"knobctl: {args.file} ist kein ESP-App-Image (build/knobbi.bin erwartet)", file=sys.stderr)
        return 1
    cfg = config.load(paths.config_path())
    host = args.host or cfg.host or "knobbi.local"
    code = args.code or cfg.pair_code or input("Kopplungscode (am Knobbi unter Einstellungen → Info): ").strip()
    req = urllib.request.Request(f"http://{host}/ota", data=image, method="POST",
                                 headers={"Content-Type": "application/octet-stream", "X-Knobbi-Code": code})
    print(f"Sende {len(image) / 1e6:.1f} MB an {host} …")
    try:
        with urllib.request.urlopen(req, timeout=180) as resp:
            print(resp.read().decode(errors="replace").strip())
    except urllib.error.HTTPError as exc:
        print(f"knobctl: {exc.code} {exc.read().decode(errors='replace').strip()}", file=sys.stderr)
        return 1
    except OSError as exc:
        print(f"knobctl: {host} nicht erreichbar ({exc}). Ist der Knobbi im WLAN? knobctl wifi", file=sys.stderr)
        return 1
    return 0


def current_ssid() -> str:
    """The Mac's Wi-Fi network, or "" when macOS does not tell (not on Wi-Fi, or hidden by privacy)."""
    for dev in ("en0", "en1"):
        try:
            out = subprocess.run(["networksetup", "-getairportnetwork", dev], capture_output=True, text=True,
                                 timeout=5).stdout
        except (OSError, subprocess.TimeoutExpired):
            continue
        if ": " in out and "not associated" not in out:
            return out.split(": ", 1)[1].strip()
    return ""


def keychain_password(ssid: str) -> str | None:
    """The Wi-Fi password macOS stored for ssid. macOS asks the user before it hands it out."""
    try:
        res = subprocess.run(["security", "find-generic-password", "-D", "AirPort network password", "-a", ssid, "-w"],
                             capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return res.stdout.rstrip("\n") if res.returncode == 0 else None


def cmd_wifi(args: argparse.Namespace) -> int:
    if args.forget:
        ssid, password = "", ""
    elif not args.ssid and not args.keychain:
        reply = request({"op": "wifi_status"})
        if not reply.get("ok"):
            print(f"knobctl: {reply.get('error')}", file=sys.stderr)
            return 1
        wifi = reply.get("wifi") or {}
        if wifi.get("state") == "online":
            print(f"Verbunden: {wifi.get('ssid')} · {wifi.get('ip')} · knobbi.local")
        elif wifi.get("state") == "connecting":
            print(f"Verbindet mit {wifi.get('ssid')} …")
        elif wifi:
            print("Kein WLAN eingerichtet. Einrichten: knobctl wifi \"Netzname\"")
        else:
            print("Der Knobbi meldet keinen WLAN-Zustand (Firmware zu alt?).")
        return 0
    elif args.keychain:
        ssid = args.ssid or current_ssid()
        if not ssid:
            print("knobctl: Netzname unbekannt. So angeben: knobctl wifi --keychain \"Netzname\"", file=sys.stderr)
            return 1
        print(f"Hole das Passwort für {ssid} aus dem Schlüsselbund (macOS fragt nach) …")
        password = keychain_password(ssid)
        if password is None:
            print(f"knobctl: Kein Passwort für {ssid} im Schlüsselbund, oder abgelehnt.", file=sys.stderr)
            return 1
        print(f"Der Knobbi verbindet sich mit {ssid} …")
    else:
        ssid = args.ssid
        # never as an argument: it would end up in the shell history and the process list
        password = getpass.getpass(f"Passwort für {ssid} (leer bei offenem Netz): ")
        if password and not 8 <= len(password) <= 64:
            print("knobctl: Ein WLAN-Passwort hat 8 bis 64 Zeichen.", file=sys.stderr)
            return 1
        print(f"Der Knobbi verbindet sich mit {ssid} …")
    reply = request({"op": "wifi", "ssid": ssid, "pass": password, "timeout": 30}, timeout=40)
    if not reply.get("ok"):
        print(f"knobctl: {reply.get('error')}", file=sys.stderr)
        return 1
    wifi = reply.get("wifi") or {}
    if wifi.get("state") == "online":
        print(f"Verbunden: {wifi.get('ssid')} · {wifi.get('ip')} · knobbi.local")
    else:
        print("WLAN am Knobbi vergessen.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="knobctl", description="Control the Knobbi board through knobd.")
    parser.add_argument("--version", action="version", version=__version__)
    sub = parser.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("hook", help="handle a Claude Code hook event (JSON on stdin)")
    p.add_argument("--timeout", type=float, default=45.0, help="seconds to wait for an answer at the knob")

    p = sub.add_parser("statusline", help="Claude Code statusLine command: send the plan usage to the knob")
    p.add_argument("--then", metavar="CMD", help="your own status line command; gets the same input, its output is shown")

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

    p = sub.add_parser("widget", help="install, remove and feed widgets (docs/widgets.md)")
    wsub = p.add_subparsers(dest="wcmd", required=True)
    w = wsub.add_parser("add", help="install or replace a widget")
    w.add_argument("file", help="widget JSON file, - for stdin")
    w.add_argument("--set", action="append", metavar="KEY=VALUE", help="fill in a setting (repeatable)")
    w = wsub.add_parser("remove", help="remove a widget")
    w.add_argument("id")
    wsub.add_parser("list", help="list installed widgets")
    w = wsub.add_parser("data", help='send data to a widget with "source": {"push": true}')
    w.add_argument("id")
    w.add_argument("json", help="JSON text, - for stdin")

    p = sub.add_parser("wifi", help="put the knob on your Wi-Fi over USB (asks for the password)")
    p.add_argument("ssid", nargs="?", help="network name; without it, show the board's Wi-Fi state")
    p.add_argument("--forget", action="store_true", help="forget the stored network")
    p.add_argument("--keychain", action="store_true",
                   help="take the password from the macOS keychain (default network: the Mac's current one)")

    p = sub.add_parser("ota", help="install a firmware image over Wi-Fi (firmware/build/knobbi.bin)")
    p.add_argument("file", nargs="?", default="firmware/build/knobbi.bin")
    p.add_argument("--host", help="default: [device] host from the config, else knobbi.local")
    p.add_argument("--code", help="pairing code; default: [device] pair_code from the config, else asked")

    p = sub.add_parser("energie", help="set the Sungrow inverters and the go-e wallbox the knob reads itself")
    p.add_argument("--wr1", default="", help="inverter with battery and meter, IP or IP:port")
    p.add_argument("--wr2", default="", help="second inverter (PV only)")
    p.add_argument("--goe", default="", help="go-e wallbox, IP")
    p.add_argument("--unit", type=int, default=1, help="Modbus unit id (default 1)")

    p = sub.add_parser("screenshot", help="save what the display shows (BMP); the knob on USB and Wi-Fi")
    p.add_argument("file", nargs="?", default="knobbi.bmp")
    p = sub.add_parser("einstellung", help="set the standby (minutes, 0 = never) or the brightness (percent)")
    p.add_argument("--standby", type=int, metavar="MIN")
    p.add_argument("--helligkeit", type=int, metavar="PROZENT")
    p = sub.add_parser("input", help="simulate the knob: rotate N, tap X Y, back, standby, wake, page N")
    p.add_argument("what", choices=["rotate", "tap", "back", "standby", "wake", "page"])
    p.add_argument("args", nargs="*", type=int)

    sub.add_parser("bootloader", help="get the knob ready for flashing over USB (USB-JTAG); a power cycle undoes it")

    sub.add_parser("state", help="print what knobd knows")
    sub.add_parser("ping", help="check that knobd runs and the board is connected")

    args = parser.parse_args(argv)
    if args.cmd == "hook":
        return cmd_hook(args)
    if args.cmd == "statusline":
        return cmd_statusline(args)
    if args.cmd == "ota":
        try:
            return cmd_ota(args)
        except OSError as exc:
            print(f"knobctl: {exc}", file=sys.stderr)
            return 1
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
        if args.cmd == "widget":
            return cmd_widget(args)
        if args.cmd == "wifi":
            return cmd_wifi(args)
        if args.cmd == "energie":
            reply = request({"op": "energy", "wr1": args.wr1, "wr2": args.wr2, "goe": args.goe, "unit": args.unit})
            if not reply.get("ok"):
                print(f"knobctl: {reply.get('error')}", file=sys.stderr)
                return 1
            print("Eingetragen. Die ersten Werte kommen in wenigen Sekunden (Web-App: Gerät → Energie).")
            return 0
        if args.cmd == "screenshot":
            return cmd_screenshot(args)
        if args.cmd == "einstellung":
            req = {"op": "settings"}
            if args.standby is not None:
                req["standby_min"] = args.standby
            if args.helligkeit is not None:
                req["brightness"] = args.helligkeit
            return _print(request(req))
        if args.cmd == "input":
            a = args.args
            req = {"op": "input", "what": args.what, "n": a[0] if a and args.what in ("rotate", "page") else 1}
            if args.what == "tap":
                req.update(x=a[0] if a else 180, y=a[1] if len(a) > 1 else 180)
            return _print(request(req))
        if args.cmd == "bootloader":
            reply = request({"op": "bootloader"})
            if not reply.get("ok"):
                print(f"knobctl: {reply.get('error')}", file=sys.stderr)
                return 1
            print("Der Knobbi ist bereit zum Flashen (USB-JTAG). Jetzt z. B. idf.py -p <port> flash")
            return 0
        if args.cmd == "state":
            return _print(request({"op": "state"}))
        return _print(request({"op": "ping"}))
    except NotRunning as exc:
        print(exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
