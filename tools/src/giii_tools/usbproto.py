"""GiiiCon USB management protocol, companion side (#20).

The same client serves the CLI (`giii usb ...`), the GUI (`giii usb gui`) and
the tests. It speaks the framing of components/giii_usb/include/giii/usb/proto.h
over any byte transport: a serial port (USB CDC on the device) or a pipe to the
host simulator (`build/host/giii_usb_sim`).

Only the standard library is needed (pyserial for real ports), so the tool runs
the same way on Windows, macOS and Linux.
"""

from __future__ import annotations

import binascii
import hashlib
import json
import os
import platform
import subprocess
import threading
import time
import zlib
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

SOF = b"\xa5\x47"
FRAMING = 1
HDR = 12
TRAILER = 4
MAX_PAYLOAD = 4096
PROTO = (1, 1)

REQ, RESP, EVT, DATA = 1, 2, 3, 4

CMD = {
    "ping": 0x00,
    "hello": 0x01,
    "info": 0x02,
    "pair": 0x03,
    "dev": 0x04,
    "bye": 0x05,
    "cancel": 0x06,
    "list": 0x10,
    "install": 0x11,
    "uninstall": 0x12,
    "run": 0x13,
    "logs": 0x14,
    "backup": 0x15,
    "restore": 0x16,
    "os_update": 0x17,
    "os_key": 0x18,
    "settings_export": 0x19,
    "upload": 0x20,
    "data": 0x21,
    "read": 0x22,
    "close": 0x23,
}
EV_PENDING, EV_LOG, EV_STATE, EV_LOG_LOST = 0x80, 0x81, 0x82, 0x83

# Commands that change something: the device de-duplicates retries by request id.
NOT_IDEMPOTENT = {
    "pair",
    "dev",
    "install",
    "uninstall",
    "run",
    "backup",
    "restore",
    "upload",
    "os_update",
    "os_key",
}


def crc16(data: bytes) -> int:
    return binascii.crc_hqx(data, 0xFFFF)


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def encode(kind: int, rid: int, cmd: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too long")
    head = SOF + bytes([FRAMING, kind])
    head += rid.to_bytes(2, "little") + cmd.to_bytes(2, "little")
    head += len(payload).to_bytes(2, "little")
    head += crc16(head).to_bytes(2, "little")
    return head + payload + crc32(payload).to_bytes(4, "little")


@dataclass
class Frame:
    kind: int
    rid: int
    cmd: int
    payload: bytes

    def json(self) -> dict:
        return json.loads(self.payload.decode("utf-8")) if self.payload else {}


class Decoder:
    """Mirror of giii_usbp_dec_t: resyncs one byte after a false start."""

    def __init__(self, max_payload: int = MAX_PAYLOAD) -> None:
        self.buf = bytearray()
        self.max_payload = max_payload
        self.noise = bytearray()
        self.bad = 0

    def feed(self, data: bytes) -> list[Frame]:
        self.buf += data
        out: list[Frame] = []
        while True:
            i = self.buf.find(SOF[:1])
            while i >= 0 and i + 1 < len(self.buf) and self.buf[i + 1] != SOF[1]:
                i = self.buf.find(SOF[:1], i + 1)
            if i < 0:
                self.noise += self.buf
                self.buf.clear()
                return out
            self.noise += self.buf[:i]
            del self.buf[:i]
            if len(self.buf) < HDR:
                return out
            h = bytes(self.buf[:HDR])
            n = int.from_bytes(h[8:10], "little")
            ok = (
                int.from_bytes(h[10:12], "little") == crc16(h[:10])
                and h[2] == FRAMING
                and REQ <= h[3] <= DATA
                and n <= self.max_payload
            )
            if not ok:
                self.bad += 1
                self.noise += self.buf[:1]
                del self.buf[:1]
                continue
            total = HDR + n + TRAILER
            if len(self.buf) < total:
                return out
            payload = bytes(self.buf[HDR : HDR + n])
            if int.from_bytes(self.buf[HDR + n : total], "little") != crc32(payload):
                self.bad += 1
                self.noise += self.buf[:1]
                del self.buf[:1]
                continue
            out.append(
                Frame(
                    h[3],
                    int.from_bytes(h[4:6], "little"),
                    int.from_bytes(h[6:8], "little"),
                    payload,
                )
            )
            del self.buf[:total]

    def take_noise(self) -> bytes:
        n = bytes(self.noise)
        self.noise.clear()
        return n


# --- transports ------------------------------------------------------------------------------


class Transport:
    def write(self, data: bytes) -> None:
        raise NotImplementedError

    def read(self, timeout: float) -> bytes:
        raise NotImplementedError

    def close(self) -> None:
        pass


class SerialTransport(Transport):
    def __init__(self, port: str, baud: int = 115200) -> None:
        try:
            import serial  # type: ignore[import-not-found]
        except ImportError as e:  # pragma: no cover - depends on the host
            raise SystemExit(
                "pyserial is needed for a real device: uv sync --project tools --extra hw"
            ) from e
        self.s = serial.Serial(port, baud, timeout=0.05)
        self.s.dtr = True  # the device treats a DTR drop as "PC gone"

    def write(self, data: bytes) -> None:
        self.s.write(data)

    def read(self, timeout: float) -> bytes:
        self.s.timeout = timeout
        first = self.s.read(1)
        return first + self.s.read(self.s.in_waiting) if first else b""

    def close(self) -> None:
        self.s.dtr = False
        self.s.close()


class ProcessTransport(Transport):
    """Talks to the host simulator over its stdin / stdout."""

    def __init__(self, argv: list[str]) -> None:
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        self.chunks: list[bytes] = []
        self.cv = threading.Condition()
        self.t = threading.Thread(target=self._pump, daemon=True)
        self.t.start()

    def _pump(self) -> None:
        assert self.p.stdout is not None
        while True:
            b = os.read(self.p.stdout.fileno(), 65536)
            with self.cv:
                if not b:
                    self.chunks.append(b"")
                    self.cv.notify_all()
                    return
                self.chunks.append(b)
                self.cv.notify_all()

    def write(self, data: bytes) -> None:
        assert self.p.stdin is not None
        self.p.stdin.write(data)
        self.p.stdin.flush()

    def read(self, timeout: float) -> bytes:
        with self.cv:
            if not self.chunks:
                self.cv.wait(timeout)
            out = b"".join(self.chunks)
            self.chunks.clear()
            return out

    def close(self) -> None:
        if self.p.stdin:
            self.p.stdin.close()
        try:
            self.p.wait(timeout=5)
        except subprocess.TimeoutExpired:  # pragma: no cover
            self.p.kill()


# --- client ------------------------------------------------------------------------------------


class DeviceError(Exception):
    def __init__(self, cmd: str, reply: dict) -> None:
        self.err = reply.get("err", "?")
        self.why = reply.get("why", "")
        self.reply = reply
        super().__init__(f"{cmd}: {self.err}: {self.why}")


@dataclass
class Client:
    transport: Transport
    on_log: Callable[[dict], None] | None = None
    on_noise: Callable[[bytes], None] | None = None
    on_state: Callable[[dict], None] | None = None
    on_pending: Callable[[str], None] | None = None
    timeout: float = 2.0
    prompt_timeout: float = 75.0  # the device gives the owner 60 s
    retries: int = 3
    dec: Decoder = field(default_factory=Decoder)
    next_id: int = 0
    max_payload: int = MAX_PAYLOAD
    lock: threading.Lock = field(default_factory=threading.Lock)

    def _id(self) -> int:
        self.next_id = self.next_id % 0xFFFF + 1
        return self.next_id

    def _dispatch(self, f: Frame) -> bool:
        """Handles events; True if the frame is an answer someone waits for."""
        if f.kind != EVT:
            return True
        try:
            body = f.json()
        except ValueError:
            body = {}
        if f.cmd == EV_LOG and self.on_log:
            self.on_log(body)
        elif f.cmd == EV_LOG_LOST and self.on_log:
            self.on_log({"lvl": "W", "tag": "usb", "msg": f"{body.get('lost')} log lines lost"})
        elif f.cmd == EV_STATE and self.on_state:
            self.on_state(body)
        elif f.cmd == EV_PENDING:
            return True
        return False

    def pump(self, timeout: float) -> list[Frame]:
        frames = self.dec.feed(self.transport.read(timeout))
        noise = self.dec.take_noise()
        if noise and self.on_noise:
            self.on_noise(noise)
        return [f for f in frames if self._dispatch(f)]

    def _wait(self, rid: int, kinds: tuple[int, ...]) -> Frame | None:
        deadline = time.monotonic() + self.timeout
        while time.monotonic() < deadline:
            # requests are serialised: frames for other ids are late duplicates
            for f in self.pump(min(0.2, max(0.0, deadline - time.monotonic()))):
                if f.rid != rid:
                    continue
                if f.kind == EVT and f.cmd == EV_PENDING:
                    if self.on_pending:
                        self.on_pending("confirm on the device")
                    deadline = time.monotonic() + self.prompt_timeout
                    continue
                if f.kind in kinds:
                    return f
        return None

    def request(self, name: str, body: dict | None = None, raw: bool = False) -> dict | Frame:
        payload = json.dumps(body or {}, separators=(",", ":")).encode()
        with self.lock:
            rid = self._id()
            for _ in range(self.retries + 1):
                self.transport.write(encode(REQ, rid, CMD[name], payload))
                f = self._wait(rid, (RESP, DATA))
                if f is not None:
                    break
            else:
                raise TimeoutError(f"{name}: no answer from the device")
        if raw and f.kind == DATA:
            return f
        reply = f.json()
        if not reply.get("ok", False):
            raise DeviceError(name, reply)
        return reply

    # --- commands ---

    def hello(self) -> dict:
        r = self.request(
            "hello", {"proto": list(PROTO), "max_payload": MAX_PAYLOAD, "client": "giii-tools/0.1"}
        )
        self.max_payload = int(r["max_payload"])
        return r

    def pair(self, host: str | None = None) -> dict:
        return self.request("pair", {"host": (host or platform.node() or "PC")[:39]})

    def connect(self) -> dict:
        self.hello()
        self.pair()
        return self.info()

    def info(self) -> dict:
        return self.request("info")

    def dev(self, minutes: int = 30, native: bool = False) -> dict:
        return self.request("dev", {"minutes": minutes, "native": native})

    def packages(self) -> list[dict]:
        out: list[dict] = []
        nxt: int | None = 0
        while nxt is not None:
            r = self.request("list", {"from": nxt})
            out += r["packages"]
            nxt = r["next"]
        return out

    def upload(self, blob: bytes, progress: Callable[[int, int], None] | None = None) -> int:
        sha = hashlib.sha256(blob).hexdigest()
        r = self.request("upload", {"size": len(blob), "sha256": sha})
        self._stream(int(r["xfer"]), int(r["chunk"]), blob, progress)
        return int(r["xfer"])

    def _stream(
        self, xfer: int, chunk: int, blob: bytes, progress: Callable[[int, int], None] | None
    ) -> dict:
        off = 0
        stalls = 0
        while True:
            piece = blob[off : off + chunk]
            with self.lock:
                rid = self._id()
                self.transport.write(encode(DATA, rid, xfer, off.to_bytes(4, "little") + piece))
                f = self._wait(rid, (RESP,))
            if f is None:  # lost chunk or answer: send the same offset again
                stalls += 1
                if stalls > self.retries:
                    raise TimeoutError("upload stalled")
                continue
            rep = f.json()
            if not rep.get("ok", False):
                raise DeviceError("data", rep)
            stalls = 0
            off = int(rep["next"])  # the device says where to continue (rewinds after a loss)
            if progress:
                progress(off, len(blob))
            if rep.get("done"):
                return rep

    def os_update(self, blob: bytes, progress: Callable[[int, int], None] | None = None) -> dict:
        """A signed OS image (.gos, #28). The device checks the header, asks its owner, writes
        the inactive slot, verifies it and restarts into the new OS (which then has to pass
        its health check, or the previous OS comes back)."""
        sha = hashlib.sha256(blob).hexdigest()
        r = self.request(
            "os_update", {"size": len(blob), "sha256": sha, "header": blob[:224].hex()}
        )
        return self._stream(int(r["xfer"]), int(r["chunk"]), blob, progress)

    def settings_export(self) -> dict:
        """The device's portable settings as a profile.json (#24), after the owner agrees."""
        return self.request("settings_export", {})["profile"]

    def os_key(self, pub_hex: str, revoke: bool = False) -> dict:
        return self.request("os_key", {"pub": pub_hex.lower(), "revoke": revoke})

    def install(
        self, blob: bytes, replace: bool = False, progress: Callable[[int, int], None] | None = None
    ) -> dict:
        xfer = self.upload(blob, progress)
        try:
            return self.request("install", {"xfer": xfer, "replace": replace})
        except DeviceError:
            self.request("close", {"xfer": xfer})
            raise

    def uninstall(self, pkg: str, keep_data: bool = False) -> dict:
        return self.request("uninstall", {"id": pkg, "keep_data": keep_data})

    def run(self, pkg: str) -> dict:
        return self.request("run", {"id": pkg})

    def logs(self, on: bool = True) -> dict:
        return self.request("logs", {"on": on})

    def backup(self, pkg: str) -> bytes:
        r = self.request("backup", {"id": pkg})
        xfer, size = int(r["xfer"]), int(r["size"])
        data = bytearray()
        while len(data) < size:
            f = self.request("read", {"xfer": xfer, "offset": len(data)}, raw=True)
            assert isinstance(f, Frame)
            off = int.from_bytes(f.payload[:4], "little")
            if off != len(data):
                continue
            data += f.payload[4:]
        self.request("close", {"xfer": xfer})
        if hashlib.sha256(data).hexdigest() != r["sha256"]:
            raise DeviceError("backup", {"err": "GIII_ERR_CORRUPT", "why": "hash mismatch"})
        return bytes(data)

    def restore(self, pkg: str, blob: bytes, replace: bool = False) -> dict:
        xfer = self.upload(blob)
        return self.request("restore", {"xfer": xfer, "id": pkg, "replace": replace})

    def bye(self) -> None:
        try:
            self.request("bye")
        except (TimeoutError, DeviceError):
            pass


def open_transport(port: str | None, sim: str | None) -> Transport:
    if sim:
        return ProcessTransport(sim.split())
    if not port:
        raise SystemExit("give --port (e.g. COM5, /dev/ttyACM0, /dev/cu.usbmodem1101) or --sim")
    return SerialTransport(port)


def read_file(path: str) -> bytes:
    return Path(path).read_bytes()
