"""A stand-in for KSPSerialIO.Hmi's camera channel (CameraFormat v1, docs/hmi.rst "CAMERAS scene"): TCP 50004, the
camera list of a synthetic vessel and, while the HMI asks for a camera ("v1 want ..."), synthetic RGB565 frames at the
asked rate and size (zlib-wrapped when asked). The text formats must equal hmi-cpp/tests/data/camera_stream_v1.txt,
the fixture the plugin's tests and the HMI's parser read too.
"""
from __future__ import annotations

import logging
import math
import socket
import struct
import threading
import time
import zlib
from urllib.parse import quote, unquote

CAMERA_PORT = 50004
MIN_FPS, MAX_FPS, MIN_W, MAX_W, MIN_H, MAX_H = 1, 15, 64, 960, 36, 540

# The fixture's cameras (CameraFormat.Sample in the plugin).
SAMPLE = [
    {"id": "4100200300:dock:0", "kind": "dock", "name": "Docking port", "part": "Clamp-O-Tron Docking Port", "fov": 60.0},
    {"id": "4100200301:claw:0", "kind": "claw", "name": "Claw", "part": "Advanced Grabbing Unit", "fov": 60.0},
    {"id": "4100200302:rpm:0", "kind": "rpm", "name": "ExtCam1", "part": "JSI External Radial-mount Camera", "fov": 60.0},
]

log = logging.getLogger("kspsim.cameras")


def escape(s: str) -> str:
    """ShipReportFormat.Escape: every byte but A-Z a-z 0-9 . _ ~ - as %XX."""
    return quote(s, safe="._~-")


def number(v: float, decimals: int) -> str:
    return "%.*f" % (decimals, v) if math.isfinite(v) else "nan"


def list_text(vessel: str, cameras: list) -> str:
    out = "v1 cameras=%d vessel=%s\n" % (len(cameras), escape(vessel))
    for c in cameras:
        out += "cam id=%s kind=%s fov=%s name=%s part=%s\n" % (escape(c["id"]), c["kind"], number(c["fov"], 1),
                                                               escape(c["name"]), escape(c["part"]))
    return out


def frame_header(cam_id: str, seq: int, w: int, h: int, compressed: bool, render_ms: float, age_ms: int, size: int) -> str:
    return "v1 frame id=%s seq=%d w=%d h=%d fmt=%s render=%s age=%d bytes=%d" % (
        escape(cam_id), seq, w, h, "rgb565z" if compressed else "rgb565", number(render_ms, 2), age_ms, size)


COLOUR_BAR = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0), (255, 255, 255), (128, 128, 128), (0, 0, 0), (0, 255, 255)]


def colour_bar_hex() -> str:
    """The fixture's 4 x 2 colour bar as RGB565 little-endian hex (the plugin's Rgb565, top row first)."""
    return "".join(rgb565(*c).hex() for c in COLOUR_BAR)


def status(state: str, reason: str = "") -> str:
    return "v1 status " + state + (" reason=" + escape(reason) if reason else "")


def message(kind: str, payload: bytes) -> bytes:
    return b"KC" + kind.encode("ascii") + struct.pack("<I", len(payload)) + payload


def parse_request(line: str):
    """{"stop": True} or {"id", "fps", "w", "h", "z"} clamped like the plugin; None for anything else."""
    words = line.split()
    if len(words) < 2 or words[0] != "v1":
        return None
    if words[1] == "stop":
        return {"stop": True}
    if words[1] != "want":
        return None
    r = {"stop": False, "id": "", "fps": 8, "w": 640, "h": 360, "z": True}
    for w in words[2:]:
        key, _, value = w.partition("=")
        if key == "id":
            r["id"] = unquote(value)
        elif key in ("fps", "w", "h", "z") and value.lstrip("-").isdigit():
            r[key] = int(value) if key != "z" else int(value) != 0
    r["fps"] = min(MAX_FPS, max(MIN_FPS, r["fps"]))
    r["w"] = min(MAX_W, max(MIN_W, r["w"])) & ~1
    r["h"] = min(MAX_H, max(MIN_H, r["h"])) & ~1
    return r


def rgb565(r: int, g: int, b: int) -> bytes:
    return struct.pack("<H", (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3)


class Picture:
    """A synthetic picture (space, a planet's limb, a docking target for ports and claws) built once per size and
    kind; each frame moves a target square across it, cheaply (row slices)."""

    def __init__(self, w: int, h: int, kind: str):
        self.w, self.h, self.kind = w, h, kind
        space, glow, sea, land = rgb565(2, 4, 10), rgb565(60, 130, 230), rgb565(20, 80, 190), rgb565(70, 120, 60)
        rows = []
        cx, radius = w * 0.5, w * 1.6
        cy = h + radius - h * (0.55 if kind == "rpm" else 0.28)
        for y in range(h):
            row = bytearray(space * w)
            dy = (y - cy) ** 2
            for x in range(0, w):
                d = math.sqrt((x - cx) ** 2 + dy) - radius
                if d < 0:
                    px = land if math.sin(x * 0.021 + math.sin(y * 0.03) * 2) * math.sin(y * 0.045) > 0.35 else sea
                elif d < h * 0.06:
                    px = glow
                else:
                    continue
                row[2 * x:2 * x + 2] = px
            rows.append(bytes(row))
        self.rows = rows

    def frame(self, t: float) -> bytes:
        if self.kind not in ("dock", "claw"):
            return b"".join(self.rows)
        size = max(4, self.h // 6)
        x0 = int(self.w * (0.5 + 0.12 * math.sin(t * 0.37)) - size / 2)
        y0 = int(self.h * (0.45 + 0.1 * math.cos(t * 0.29)) - size / 2)
        grey = rgb565(184, 188, 192) * size
        out = []
        for y, row in enumerate(self.rows):
            if y0 <= y < y0 + size and 0 <= x0 and x0 + size <= self.w:
                row = row[:2 * x0] + grey + row[2 * (x0 + size):]
            out.append(row)
        return b"".join(out)


class CameraServer:
    """Every HMI client on `port` (a thread each); frames only while a client asks for one."""

    def __init__(self, address: str = "0.0.0.0", port: int = CAMERA_PORT, vessel: str = "Kerbal X", cameras=None):
        self.address, self.port, self.vessel = address, port, vessel
        self.cameras = list(SAMPLE if cameras is None else cameras)
        self.frames_sent = 0
        self._stop = threading.Event()
        self._sock = None
        self._thread = None
        self._pictures: dict = {}

    def start(self) -> None:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind((self.address, self.port))
        s.listen(4)
        s.settimeout(0.5)
        self.port = s.getsockname()[1]
        self._sock = s
        self._thread = threading.Thread(target=self._run, name="CameraServer", daemon=True)
        self._thread.start()
        log.info("camera channel on TCP %d (%d cameras)", self.port, len(self.cameras))

    def stop(self) -> None:
        self._stop.set()
        if self._sock:
            self._sock.close()
        if self._thread:
            self._thread.join(2)

    def _run(self) -> None:
        while not self._stop.is_set():
            try:
                conn, peer = self._sock.accept()
            except (socket.timeout, OSError):
                continue
            log.info("camera client %s", peer)
            # Several HMIs at once, each with its own camera (the plugin serves up to 4 since 0.19.28.0).
            threading.Thread(target=self._client, args=(conn,), name="CameraClient", daemon=True).start()

    def _client(self, conn: socket.socket) -> None:
        try:
            self._serve(conn)
        except OSError as e:
            log.info("camera client gone: %s", e)
        finally:
            conn.close()

    def _serve(self, conn: socket.socket) -> None:
        conn.settimeout(0.02)
        conn.sendall(message("L", list_text(self.vessel, self.cameras).encode()))
        conn.sendall(message("S", status("idle").encode()))
        inbox, want, seq, last = b"", None, 0, 0.0
        while not self._stop.is_set():
            try:
                data = conn.recv(4096)
                if not data:
                    return
                inbox += data
            except socket.timeout:
                pass
            while b"\n" in inbox:
                line, inbox = inbox.split(b"\n", 1)
                r = parse_request(line.decode("utf-8", "replace"))
                if r is not None:
                    want = None if r["stop"] else r
                    conn.sendall(message("S", status("streaming" if want else "idle").encode()))
            if not want or time.monotonic() - last < 1.0 / want["fps"]:
                continue
            cam = next((c for c in self.cameras if c["id"] == want["id"]), None)
            if cam is None:
                conn.sendall(message("S", status("paused", "unknown camera").encode()))
                want = None
                continue
            last = time.monotonic()
            key = (want["w"], want["h"], cam["kind"])
            if key not in self._pictures:
                self._pictures[key] = Picture(*key)
            pixels = self._pictures[key].frame(last)
            if want["z"]:
                pixels = zlib.compress(pixels, 1)
            seq += 1
            head = frame_header(cam["id"], seq, want["w"], want["h"], want["z"], 1.0, 2, len(pixels))
            conn.settimeout(5)
            conn.sendall(message("F", head.encode() + b"\n" + pixels))
            conn.settimeout(0.02)
            self.frames_sent += 1
