"""knobd: keeps the Knobbi board in sync with Claude Code, ntfy and the front app on the Mac."""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import logging
import signal
from pathlib import Path

from . import __version__, activity, config as config_mod, control, deck, keyboard, frontmost, macstats, meeting, nowplaying, paths, volume
from .hub import Hub, sync_message
from .ntfy import NtfySubscriber
from .transport import AutoLink, FakeLink, Link, NetLink, SerialLink

log = logging.getLogger("knobd")


async def hourly_sync(hub: Hub) -> None:
    while True:
        await asyncio.sleep(3600)
        await hub.send(sync_message())


def make_link(args: argparse.Namespace, cfg: config_mod.Config) -> Link:
    if args.fake_device:
        return FakeLink(echo=True)
    host = args.host or cfg.host
    if host:
        if not cfg.pair_code:
            raise SystemExit("knobd: [device] host is set but pair_code is missing (shown on the board under Verbindung)")
        return NetLink(host, cfg.pair_code)
    usb = SerialLink(port=args.port or cfg.port or None)
    if not cfg.wifi_fallback:
        return usb
    return AutoLink(usb, paths.net_key_path())  # without the cable: over the Wi-Fi


async def amain(args: argparse.Namespace) -> None:
    cfg = config_mod.load(Path(args.config) if args.config else paths.config_path())
    link = make_link(args, cfg)
    hub = Hub(cfg, link)
    hub.load_sessions(paths.sessions_path())
    hub.on_action = lambda profile, action: deck.run(hub, profile, action)
    hub.on_request = deck.editor
    layout = keyboard.layout_name()
    hub.layout = keyboard.mapper(layout)
    log.info("keyboard layout %s%s", layout or "unknown", " (QWERTZ: y and z swapped)" if keyboard.is_qwertz(layout) else "")

    server = await control.serve(hub, Path(args.socket) if args.socket else paths.socket_path())
    tasks = [asyncio.create_task(link.run(), name="link"),
             asyncio.create_task(frontmost.watch(hub), name="frontmost"),
             asyncio.create_task(hourly_sync(hub), name="sync")]
    if cfg.nowplaying:
        tasks.append(asyncio.create_task(nowplaying.watch(hub), name="nowplaying"))
    tasks.append(asyncio.create_task(volume.watch(hub), name="volume"))
    tasks.append(asyncio.create_task(deck.watch(hub), name="deck"))
    tasks.append(asyncio.create_task(activity.watch(hub), name="activity"))
    tasks.append(asyncio.create_task(macstats.watch(hub), name="macstats"))
    if cfg.meeting:
        tasks.append(asyncio.create_task(meeting.watch(hub), name="meeting"))
    if cfg.ntfy.topic:
        tasks.append(asyncio.create_task(NtfySubscriber(hub, cfg.ntfy).run(), name="ntfy"))
    else:
        log.info("no ntfy topic configured: cloud sessions are not shown")

    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        with contextlib.suppress(NotImplementedError):
            loop.add_signal_handler(sig, stop.set)
    log.info("knobd %s running", __version__)
    stopper = asyncio.create_task(stop.wait())
    running = {stopper, *tasks}
    while stopper in running:
        done, running = await asyncio.wait(running, return_when=asyncio.FIRST_COMPLETED)
        failed = [t for t in done if t is not stopper and t.exception()]
        for task in failed:
            log.error("task %s failed", task.get_name(), exc_info=task.exception())
        if failed:
            break  # launchd restarts knobd
    for task in tasks:
        task.cancel()
    server.close()
    log.info("knobd stopped")


def main(argv: list[str] | None = None) -> None:
    parser = argparse.ArgumentParser(prog="knobd", description=__doc__)
    parser.add_argument("--config", help=f"config file (default {paths.config_path()})")
    parser.add_argument("--port", help="serial port of the board (default: detect)")
    parser.add_argument("--host", help="board on the Wi-Fi, e.g. knobbi.local (default: USB)")
    parser.add_argument("--socket", help=f"control socket (default {paths.socket_path()})")
    parser.add_argument("--fake-device", action="store_true", help="run without a board, log what would be sent")
    parser.add_argument("-v", "--verbose", action="store_true")
    parser.add_argument("--version", action="version", version=__version__)
    args = parser.parse_args(argv)
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    asyncio.run(amain(args))


if __name__ == "__main__":
    main()
