"""Connection to the board: USB serial (CDC-ACM) with automatic reconnect, plus a fake for tests."""

from __future__ import annotations

import asyncio
import contextlib
import json
import logging
import os
import threading
import time
from pathlib import Path
from typing import Any, Awaitable, Callable

from . import protocol

log = logging.getLogger(__name__)

ESPRESSIF_VID = 0x303A
Handler = Callable[[dict[str, Any]], Awaitable[None]]
Hook = Callable[[], Awaitable[None]]


def find_port() -> str | None:
    """Return the serial device of the first connected Knobbi board."""
    from serial.tools import list_ports  # imported lazily so tests run without pyserial

    for port in list_ports.comports():
        serial_no = port.serial_number or ""
        product = port.product or ""
        if serial_no.startswith("knobbi-") or (port.vid == ESPRESSIF_VID and product.startswith("Knobbi")):
            return port.device
    return None


def request_hello(ser: Any, pause_s: float = 0.1) -> None:
    """Make the board send its hello.

    The board says hello when the host raises DTR. macOS keeps DTR set across closing and
    reopening the port, so the board never sees the edge; drop DTR briefly to create one.
    """
    ser.dtr = False
    time.sleep(pause_s)
    ser.dtr = True


class Link:
    """Common interface of the serial link and the fake link."""

    connected: bool = False
    over_wifi: bool = False

    def __init__(self) -> None:
        self.on_message: Handler | None = None
        self.on_connect: Hook | None = None
        self.on_disconnect: Hook | None = None

    async def send(self, msg: dict[str, Any]) -> bool:
        raise NotImplementedError

    async def run(self) -> None:
        raise NotImplementedError

    async def _deliver(self, msg: dict[str, Any]) -> None:
        if self.on_message:
            try:
                await self.on_message(msg)
            except Exception:  # a bad message must not kill the link
                log.exception("error while handling %s", msg.get("t"))


class SerialLink(Link):
    """Finds the board, keeps the port open and reconnects after unplugging."""

    def __init__(self, port: str | None = None, retry_s: float = 2.0) -> None:
        super().__init__()
        self.port = port
        self.retry_s = retry_s
        self._serial: Any = None
        self._write_lock = asyncio.Lock()

    async def run(self) -> None:
        import serial  # pyserial

        loop = asyncio.get_running_loop()
        announced_missing = False
        while True:
            device = self.port or await loop.run_in_executor(None, find_port)
            if not device:
                if not announced_missing:
                    log.info("waiting for the Knobbi board to be plugged in")
                    announced_missing = True
                await asyncio.sleep(self.retry_s)
                continue
            announced_missing = False
            try:
                # in a thread: opening a port whose board hangs can block, and must not stall
                # knobd's event loop (control socket, Claude Code hooks)
                self._serial = await asyncio.wait_for(
                    loop.run_in_executor(None, lambda: serial.Serial(device, 115200, timeout=0.25, write_timeout=2)),
                    10)
            except Exception as exc:  # also termios.error when the port vanishes while opening
                log.warning("cannot open %s: %s", device, exc or "timed out")
                await asyncio.sleep(self.retry_s)
                continue
            log.info("connected to %s", device)
            self.connected = True
            lost = asyncio.Event()
            reader = threading.Thread(target=self._read_loop, args=(loop, lost), daemon=True)
            reader.start()
            try:
                await loop.run_in_executor(None, request_hello, self._serial)
            except Exception as exc:  # not fatal: knobd sends its state on connect anyway
                log.debug("cannot toggle DTR: %s", exc)
            if self.on_connect:
                await self.on_connect()
            await lost.wait()
            self.connected = False
            try:
                self._serial.close()
            except Exception:
                pass
            self._serial = None
            log.info("board disconnected")
            if self.on_disconnect:
                await self.on_disconnect()
            await asyncio.sleep(self.retry_s)

    def _read_loop(self, loop: asyncio.AbstractEventLoop, lost: asyncio.Event) -> None:
        ser = self._serial
        try:
            while True:
                line = ser.readline()
                if not line:
                    continue
                try:
                    msg = protocol.decode(line)
                except protocol.ProtocolError:
                    log.debug("ignoring line from board: %r", line[:120])
                    continue
                asyncio.run_coroutine_threadsafe(self._deliver(msg), loop)
        except Exception as exc:  # unplugged, port closed, ...
            log.debug("serial read ended: %s", exc)
        finally:
            loop.call_soon_threadsafe(lost.set)

    async def send(self, msg: dict[str, Any]) -> bool:
        if not self.connected or self._serial is None:
            return False
        data = protocol.encode(msg)
        ser = self._serial
        async with self._write_lock:
            try:
                await asyncio.get_running_loop().run_in_executor(None, ser.write, data)
            except Exception as exc:
                log.warning("write failed: %s", exc)
                return False
        return True


NET_PORT = 7180


class AuthFailed(Exception):
    pass


class NetLink(Link):
    """Talks to a board on the Wi-Fi over TCP (port 7180), authenticated with the board's pairing code.

    The board shows the code under Verbindung. Reconnects with backoff; a wrong code is retried slowly
    so that a typo in the config does not hammer the board.
    """

    over_wifi = True  # changing the board's Wi-Fi would cut this very link

    def __init__(self, host: str, pair_code: str, port: int = NET_PORT, retry_s: float = 3.0) -> None:
        super().__init__()
        self.host = host
        self.port = port
        self.pair_code = pair_code
        self.retry_s = retry_s
        self._writer: asyncio.StreamWriter | None = None
        self._write_lock = asyncio.Lock()

    async def run(self) -> None:
        delay = self.retry_s
        while True:
            try:
                await self._session()
                delay = self.retry_s
            except AuthFailed:
                log.error("board at %s rejected the pairing code; check [device] pair_code", self.host)
                delay = 60.0
            except (OSError, asyncio.TimeoutError, asyncio.IncompleteReadError) as exc:
                log.debug("network link to %s: %s", self.host, exc)
                delay = min(delay * 2, 30.0)
            await asyncio.sleep(delay)

    async def _session(self) -> None:
        reader, writer = await asyncio.wait_for(
            asyncio.open_connection(self.host, self.port, limit=protocol.WIDGET_MAX_LINE * 2), timeout=10)
        writer.write(protocol.encode({"t": "auth", "token": self.pair_code}))
        await writer.drain()
        self._writer = writer
        self.connected = True
        log.info("connected to %s:%d over Wi-Fi", self.host, self.port)
        try:
            if self.on_connect:
                await self.on_connect()
            while True:
                line = await reader.readline()
                if not line:
                    break
                try:
                    msg = protocol.decode(line)
                except protocol.ProtocolError:
                    log.debug("ignoring line from board: %r", line[:120])
                    continue
                if msg.get("t") == "auth_failed":
                    raise AuthFailed()
                await self._deliver(msg)
        finally:
            self.connected = False
            self._writer = None
            writer.close()
            log.info("board on %s disconnected", self.host)
            if self.on_disconnect:
                await self.on_disconnect()

    async def send(self, msg: dict[str, Any]) -> bool:
        writer = self._writer
        if not self.connected or writer is None:
            return False
        data = protocol.encode(msg)
        async with self._write_lock:
            try:
                writer.write(data)
                await writer.drain()
            except (OSError, ConnectionError) as exc:
                log.warning("write failed: %s", exc)
                return False
        return True


def load_net_key(path: Path) -> dict[str, str] | None:
    """How to reach the board over the Wi-Fi, as it told us over the cable (see AutoLink)."""
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError):
        return None
    if not isinstance(data, dict) or not data.get("code") or not (data.get("ip") or data.get("host")):
        return None
    return {k: str(data.get(k, "")) for k in ("host", "ip", "code")}


def save_net_key(path: Path, key: dict[str, str]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)  # holds the pairing code
    with os.fdopen(fd, "w") as fh:
        json.dump(key, fh)
    os.replace(tmp, path)


class AutoLink(Link):
    """USB while the cable is in, the Wi-Fi when it is out.

    Over the cable the board tells knobd its address and pairing code ("net_key"); knobd keeps them
    in a file only the user can read. Without the cable it connects over the Wi-Fi with them, so
    sessions, timeline and deck keep running when the knob sits on a power adapter. When the cable
    comes back, the Wi-Fi link is dropped.
    """

    def __init__(self, usb: Link, key_file: Path,
                 net_factory: Callable[[str, str], Link] | None = None) -> None:
        super().__init__()
        self.usb = usb
        self.key_file = key_file
        self.net_factory = net_factory or (lambda host, code: NetLink(host, code))
        self.net: Link | None = None
        self._net_task: asyncio.Task[None] | None = None
        self._usb_changed = asyncio.Event()
        usb.on_message = self._from_usb
        usb.on_connect = self._usb_up
        usb.on_disconnect = self._usb_down

    @property
    def connected(self) -> bool:  # type: ignore[override]
        return self.usb.connected or bool(self.net and self.net.connected)

    @property
    def over_wifi(self) -> bool:  # type: ignore[override]
        return not self.usb.connected and bool(self.net and self.net.connected)

    async def send(self, msg: dict[str, Any]) -> bool:
        if self.usb.connected:
            return await self.usb.send(msg)
        if self.net and self.net.connected:
            return await self.net.send(msg)
        return False

    async def _from_usb(self, msg: dict[str, Any]) -> None:
        if msg.get("t") == "net_key":
            key = {k: str(msg.get(k, "")) for k in ("host", "ip", "code")}
            if key["code"] and (key["ip"] or key["host"]) and key != load_net_key(self.key_file):
                save_net_key(self.key_file, key)
                log.info("the board is on the Wi-Fi at %s; knobd uses that without the cable", key["ip"] or key["host"])
            return
        await self._deliver(msg)

    async def _usb_up(self) -> None:
        await self._stop_net()
        self._usb_changed.set()
        if self.on_connect:
            await self.on_connect()
        await self.usb.send({"t": "net_key"})

    async def _usb_down(self) -> None:
        if self.on_disconnect:
            await self.on_disconnect()
        self._usb_changed.set()

    async def _net_message(self, msg: dict[str, Any]) -> None:
        await self._deliver(msg)

    async def _net_up(self) -> None:
        if self.on_connect:
            await self.on_connect()

    async def _net_down(self) -> None:
        if self.on_disconnect and not self.usb.connected:
            await self.on_disconnect()

    async def _stop_net(self) -> None:
        task, self._net_task = self._net_task, None
        if task:
            net, self.net = self.net, None
            if net:
                net.on_disconnect = None  # the cable takes over; no "disconnected" in between
            task.cancel()
            with contextlib.suppress(asyncio.CancelledError, Exception):
                await task

    def _start_net(self, key: dict[str, str]) -> None:
        host = key["ip"] or key["host"]
        log.info("no cable: connecting to the board over the Wi-Fi at %s", host)
        net = self.net_factory(host, key["code"])
        net.on_message = self._net_message
        net.on_connect = self._net_up
        net.on_disconnect = self._net_down
        self.net = net
        self._net_task = asyncio.create_task(net.run(), name="link-wifi")

    async def run(self) -> None:
        usb_task = asyncio.create_task(self.usb.run(), name="link-usb")
        try:
            while True:
                if not self.usb.connected and self._net_task is None:
                    if key := load_net_key(self.key_file):
                        self._start_net(key)
                elif self.usb.connected and self._net_task is not None:
                    await self._stop_net()
                elif self.usb.connected and not (load_net_key(self.key_file) or {}).get("ip"):
                    await self.usb.send({"t": "net_key"})  # right after a restart it had no address yet
                self._usb_changed.clear()
                with contextlib.suppress(asyncio.TimeoutError):
                    # also wakes up now and then: the key may have arrived while USB was up
                    await asyncio.wait_for(self._usb_changed.wait(), 30)
                if usb_task.done():
                    await usb_task  # raises what killed it
        finally:
            usb_task.cancel()
            await self._stop_net()


class FakeLink(Link):
    """In-memory board for tests and for running knobd without hardware (--fake-device)."""

    def __init__(self, connected: bool = True, echo: bool = False) -> None:
        super().__init__()
        self.connected = connected
        self.echo = echo
        self.sent: list[dict[str, Any]] = []
        self.new_message = asyncio.Event()

    async def run(self) -> None:
        if self.connected and self.on_connect:
            await self.on_connect()
        await asyncio.Event().wait()

    async def send(self, msg: dict[str, Any]) -> bool:
        if not self.connected:
            return False
        protocol.encode(msg)  # same validation as the real link
        self.sent.append(msg)
        self.new_message.set()
        if self.echo:
            log.info("→ board %s", protocol.encode(msg).decode().rstrip())
        return True

    async def inject(self, msg: dict[str, Any]) -> None:
        """Pretend the board sent `msg`."""
        await self._deliver(msg)

    async def wait_for(self, t: str, timeout: float = 2.0) -> dict[str, Any]:
        """Wait until a message of type `t` was sent to the board and return the latest."""

        async def _wait() -> dict[str, Any]:
            while True:
                for msg in reversed(self.sent):
                    if msg["t"] == t:
                        return msg
                self.new_message.clear()
                await self.new_message.wait()

        return await asyncio.wait_for(_wait(), timeout)
