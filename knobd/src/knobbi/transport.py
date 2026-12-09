"""Connection to the board: USB serial (CDC-ACM) with automatic reconnect, plus a fake for tests."""

from __future__ import annotations

import asyncio
import logging
import threading
import time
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
