#!/usr/bin/env python3
"""KSP HMI in the browser: the Pi's web service (docs/hmi.rst "HMI in the browser").

Serves the WebAssembly HMI (./ci build_hmi_web: index.html, app.js, ksphmi.js/.wasm/.data) over HTTPS with the
headers SharedArrayBuffer needs, and bridges the page's WebSockets to the game PC, which a browser cannot reach:

  /ws/tcp/<port>  one TCP connection to the game PC: kRPC RPC (50000) or stream (50001)
  /ws/udp/<port>  datagrams to and from the game PC: KSPSerialIO's scene context (50002)
  /ws/sim/...     the same, to the simulator on the Pi (kspsim-web.service, --sim-ports: kRPC 50010/50011,
                  context 50012) instead of the game PC: the page asks for it with https://<pi>:8443/?game=sim

Only those ports are bridged, always to the game PC this service picked (the address the page asks for is
ignored). Access is READ-ONLY by default: on the RPC connection every kRPC request is decoded and any call that is
not a known read-only procedure (getters, orbit maths, the KSPHMI reports) is refused with a kRPC error and logged.
A page unlocks control for its own session with the PIN of ``[web] pin`` in the Pi's config.local.toml
(POST /api/unlock); without a PIN control can never be unlocked. A simulator session (?game=sim) is not read-only
and needs no PIN: its commands only reach kspsim, never the game. Standard library only (asyncio, ssl).

  ksphmi_web.py [--host 0.0.0.0] [--port 8443] [--root DIR] [--state DIR] [--game ADDRESS] [--no-tls]
"""

from __future__ import annotations

import argparse
import asyncio
import base64
import hashlib
import hmac
import ipaddress
import json
import logging
import mimetypes
import os
import re
import secrets
import socket
import ssl
import subprocess
import sys
import time
from pathlib import Path

LOG = logging.getLogger("ksphmi-web")
HOME = Path.home()
WS_GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_CLIENT_MESSAGE = 1 << 20  # kRPC requests are small; the replies (server -> page) are not limited
MAX_CALLS = 256                # calls in one kRPC request (the HMI sends one)
MAX_WEBSOCKETS = 48
MAX_CONNECTIONS = 192          # HTTP and WebSocket connections together
BODY_TIMEOUT = 10.0            # seconds to receive the body of a POST
UNLOCK_FAILURES = 5            # wrong PINs per address (IPv6: per /64) before a lockout
UNLOCK_FAILURES_ALL = 20       # the same from all addresses together: many addresses cannot guess a PIN faster
UNLOCK_LOCKOUT = 300.0         # seconds
HMI_CONTEXT_PORT = 50002       # the scene-context port the HMI asks for (scenes.hpp)


class Target:
    """Where a page's sockets go: the game PC (read-only unless unlocked) or the simulator (control allowed)."""

    def __init__(self, host: str, rpc: int, stream: int, context: int, sim: bool = False):
        self.host, self.rpc, self.stream, self.context, self.sim = host, rpc, stream, context, sim

    @property
    def tcp_ports(self) -> set[int]:
        return {self.rpc, self.stream}

    @property
    def udp_ports(self) -> set[int]:
        # The HMI always asks for the context on 50002; it goes to this target's context port.
        return {HMI_CONTEXT_PORT, self.context}

# ---------------------------------------------------------------------------------------------------------------
# Settings


def parse_toml(text: str) -> dict:
    """tomllib when available (Python 3.11+); else the flat `[section]` / `key = value` subset our configs use."""
    try:
        import tomllib  # type: ignore[import-not-found]

        return tomllib.loads(text)
    except ImportError:
        pass
    out: dict = {}
    table = out
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip() if '"' not in raw else raw.strip()
        if not line or line.startswith("#"):
            continue
        m = re.fullmatch(r"\[([A-Za-z0-9_.]+)\]", line)
        if m:
            table = out
            for part in m.group(1).split("."):
                table = table.setdefault(part, {})
            continue
        m = re.fullmatch(r'([A-Za-z0-9_]+)\s*=\s*(?:"([^"]*)"|([^#\s]+))\s*(?:#.*)?', line)
        if not m:
            continue
        if m.group(2) is not None:
            table[m.group(1)] = m.group(2)
        else:
            v = m.group(3)
            table[m.group(1)] = {"true": True, "false": False}.get(v, int(v) if v.lstrip("-").isdigit() else v)
    return out


def read_toml(path: Path) -> dict:
    try:
        return parse_toml(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as e:
        if path.exists():
            LOG.warning("cannot read %s: %s", path, e)
        return {}


class Settings:
    """The HMI's own settings on the Pi: app config.toml, then config.local.toml (kRPC address, ports, [web] pin)."""

    def __init__(self, args: argparse.Namespace):
        self.args = args
        self.app_config = Path(args.app_config).expanduser()
        self.local_config = Path(args.local_config).expanduser()

    def merged(self) -> dict:
        cfg = read_toml(self.app_config)
        for k, v in read_toml(self.local_config).items():
            if isinstance(v, dict):
                cfg.setdefault(k, {}).update(v)
            else:
                cfg[k] = v
        return cfg

    def krpc(self) -> tuple[str, int, int]:
        k = self.merged().get("krpc", {})
        address = self.args.game or os.environ.get("KSPHMI_KRPC_ADDRESS") or str(k.get("address", "localhost"))
        return address, int(k.get("rpc_port", 50000)), int(k.get("stream_port", 50001))

    def pin(self) -> str:
        """[web] pin from config.local.toml only (read at every attempt: a change needs no restart)."""
        pin = read_toml(self.local_config).get("web", {}).get("pin", "")
        pin = str(pin).strip()
        return pin if len(pin) >= 4 else ""


# ---------------------------------------------------------------------------------------------------------------
# Protobuf (only what kRPC's Request / Response / ConnectionRequest need)


def read_varint(data: bytes, at: int) -> tuple[int, int]:
    value = shift = 0
    while True:
        if at >= len(data):
            raise ValueError("truncated varint")
        b = data[at]
        at += 1
        value |= (b & 0x7F) << shift
        if not b & 0x80:
            return value, at
        shift += 7
        if shift > 63:
            raise ValueError("varint too long")


def varint(value: int) -> bytes:
    out = bytearray()
    while True:
        b = value & 0x7F
        value >>= 7
        if value:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def fields(data: bytes):
    """(field number, wire type, value) of a message; bytes for length-delimited fields, int for varints."""
    at = 0
    while at < len(data):
        key, at = read_varint(data, at)
        number, wire = key >> 3, key & 7
        # The game's protobuf reads tags as 32 bits: a longer one would be another field there than here, and the
        # read-only filter would judge a different request from the one KSP runs.
        if key > 0xFFFFFFFF or not number:
            raise ValueError("invalid tag")
        if wire == 0:
            value, at = read_varint(data, at)
        elif wire == 2:
            size, at = read_varint(data, at)
            if at + size > len(data):
                raise ValueError("truncated field")
            value, at = data[at:at + size], at + size
        elif wire == 1:
            value, at = data[at:at + 8], at + 8
        elif wire == 5:
            value, at = data[at:at + 4], at + 4
        else:
            raise ValueError(f"wire type {wire}")
        yield number, wire, value


def field_bytes(number: int, value: bytes) -> bytes:
    return varint(number << 3 | 2) + varint(len(value)) + value


def take_message(buffer: bytearray, limit: int = 64 << 20) -> bytes | None:
    """One varint-length-prefixed message from the front of `buffer`, or None until it is complete."""
    try:
        size, at = read_varint(bytes(buffer[:10]), 0)
    except ValueError:
        if len(buffer) >= 10:
            raise
        return None
    if size > limit:
        raise ValueError("message too large")
    if len(buffer) < at + size:
        return None
    message = bytes(buffer[at:at + size])
    del buffer[:at + size]
    return message


class Call:
    """A kRPC ProcedureCall. Repeated names or argument positions raise ValueError: how the game would merge them
    must not matter for the read-only filter."""

    def __init__(self, data: bytes):
        self.service = self.procedure = ""
        self.ids = False
        self.args: dict[int, bytes] = {}
        for number, wire, value in fields(data):
            if (number == 1 and self.service) or (number == 2 and self.procedure):
                raise ValueError("repeated name")
            if number == 1 and wire == 2:
                self.service = value.decode("utf-8", "replace")
            elif number == 2 and wire == 2:
                self.procedure = value.decode("utf-8", "replace")
            elif number == 3 and wire == 2:
                position, arg = 0, b""
                for n, w, v in fields(value):
                    if n == 1 and w == 0:
                        position = v & 0xFFFFFFFF  # a uint32 in the game
                    elif n == 2 and w == 2:
                        arg = v
                if position in self.args:
                    raise ValueError("repeated argument")
                self.args[position] = arg
            elif number in (4, 5) and wire == 0 and value:
                self.ids = True

    @property
    def name(self) -> str:
        return f"{self.service}.{self.procedure}"


# ---------------------------------------------------------------------------------------------------------------
# Read-only policy: what a locked page may call. Everything else is refused (an allowlist, not a denylist).

READ_ONLY_KRPC = {"GetStatus", "GetServices", "GetClientID", "GetClientName", "AddStream", "StartStream",
                  "SetStreamRate", "RemoveStream", "get_Clients", "get_Paused", "get_CurrentGameScene"}
READ_ONLY_METHODS = {
    "SpaceCenter": re.compile(
        r"(Transform(Position|Direction|Rotation|Velocity)|CanRailsWarpAt|Orbit_\w+|ClosestApproach_\w+|"
        r"CelestialBody_(Position|Velocity|Rotation|Direction|AngularVelocity|SurfaceHeight|BedrockHeight|"
        r"SurfacePosition|BedrockPosition|MSLPosition|AltitudeAtPosition|LatitudeAtPosition|LongitudeAtPosition|"
        r"AtmosphericDensityAtPosition|TemperatureAt|DensityAt|PressureAt|BiomeAt)|"
        r"Vessel_(Flight|Position|Velocity|Rotation|Direction|BoundingBox|ResourcesInDecoupleStage|"
        r"AvailableThrustAt|MaxThrustAt|SpecificImpulseAt)|"
        r"Node_(BurnVector|RemainingBurnVector|Position|Direction)|DockingPort_(Position|Direction|Rotation)|"
        r"Resources_(Amount|Max|HasResource|WithResource|Density|FlowMode)|Control_GetActionGroup|"
        r"Parts_(WithName|WithTitle|WithTag|WithModule|InStage|InDecoupleStage|ModulesWithName)|"
        r"Part_(Position|CenterOfMass|BoundingBox|Direction|Velocity|Rotation)|Flight_SimulateAerodynamicForceAt)"),
    "KSPHMI": re.compile(r"(Revision|ShipReport)"),
    "KSPHMIBodies": re.compile(r"(List|Look|Details|DetailPart|Relief|Revision|Clouds|GameArt|GameArtPart)"),
    "KSPHMIFlight": re.compile(
        r"(Contracts|Descent|MapCamera|MapView|MechJebReport|MechJebRevision|RemoteKeys|SceneSteps|TerrainTile|Throttle|"
        r"VesselModel\w*|VesselShape|VesselState|VesselWire|VesselWireState)"),
}
GETTER = re.compile(r"(\w+_)?get_\w+")


def read_only(call: Call, depth: int = 0) -> bool:
    """True for a call that cannot change the game (a stream of a call is judged by the call it streams)."""
    if call.ids or not call.service or not call.procedure or depth > 2:
        return False  # numeric ids (not names) cannot be judged
    if call.service == "KRPC":
        if call.procedure not in READ_ONLY_KRPC:
            return False
        if call.procedure == "AddStream":
            try:
                return read_only(Call(call.args.get(0, b"")), depth + 1)
            except ValueError:
                return False
        return True
    if GETTER.fullmatch(call.procedure):
        return True
    pattern = READ_ONLY_METHODS.get(call.service)
    return bool(pattern and pattern.fullmatch(call.procedure))


def describe(call: Call) -> str:
    """The call's name for the log; a stream names the call it streams."""
    if call.ids:
        return "a call by id"
    if call.service == "KRPC" and call.procedure == "AddStream":
        try:
            return f"KRPC.AddStream({describe(Call(call.args.get(0, b'')))})"
        except ValueError:
            return "KRPC.AddStream(?)"
    return call.name


def refusal(calls: list[Call]) -> bytes:
    """A kRPC Response with one error per call (Response.results[i].error), as kRPC answers a failed call."""
    results = []
    for c in calls:
        error = (field_bytes(1, c.service.encode()) + field_bytes(2, c.procedure.encode()) +
                 field_bytes(3, f"read-only web session: {c.name} refused (unlock with the PIN)".encode()))
        results.append(field_bytes(2, field_bytes(1, error)))
    return b"".join(results)


# ---------------------------------------------------------------------------------------------------------------
# Sessions and the PIN


class Session:
    def __init__(self, token: str):
        self.token = token
        self.unlocked_until = 0.0
        self.seen = time.time()

    @property
    def unlocked(self) -> bool:
        return time.time() < self.unlocked_until

    @property
    def tag(self) -> str:
        return self.token[:6]


class Sessions:
    def __init__(self, unlock_minutes: float):
        self.by_token: dict[str, Session] = {}
        self.failures: dict[str, list[float]] = {}
        self.unlock_seconds = unlock_minutes * 60

    def get(self, token: str | None) -> Session | None:
        s = self.by_token.get(token or "")
        if s:
            s.seen = time.time()
        return s

    def new(self) -> Session:
        if len(self.by_token) > 500:  # forget the oldest idle ones
            # Never an unlocked one: its page could no longer lock it.
            idle = [s for s in self.by_token.values() if not s.unlocked]
            for old in sorted(idle, key=lambda s: s.seen)[:250]:
                del self.by_token[old.token]
        s = Session(secrets.token_urlsafe(24))
        self.by_token[s.token] = s
        return s

    @staticmethod
    def source(peer: str) -> str:
        """Whom a wrong PIN is counted against: an IPv6 host can pick any address of its /64."""
        try:
            address = ipaddress.ip_address(peer.split("%", 1)[0])
        except ValueError:
            return peer
        if address.version == 6:
            if address.ipv4_mapped:
                return str(address.ipv4_mapped)
            return str(ipaddress.ip_network((address, 64), strict=False))
        return str(address)

    def locked_out(self, peer: str) -> float:
        now = time.time()
        self.failures = {k: recent for k, times in self.failures.items()
                         if (recent := [t for t in times if now - t < UNLOCK_LOCKOUT])}
        everyone = sorted(t for times in self.failures.values() for t in times)
        wait = 0.0
        for times, most in ((self.failures.get(self.source(peer), []), UNLOCK_FAILURES),
                            (everyone, UNLOCK_FAILURES_ALL)):
            if len(times) >= most:
                wait = max(wait, UNLOCK_LOCKOUT - (now - times[-most]))
        return wait

    def failed(self, peer: str) -> None:
        self.failures.setdefault(self.source(peer), []).append(time.time())


# ---------------------------------------------------------------------------------------------------------------
# WebSocket (RFC 6455, server side)


def ws_accept(key: str) -> str:
    """Sec-WebSocket-Accept for a Sec-WebSocket-Key (RFC 6455 section 4.2.2)."""
    return base64.b64encode(hashlib.sha1(key.encode() + WS_GUID).digest()).decode()


class WebSocket:
    def __init__(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
        self.reader, self.writer = reader, writer
        self.closed = False

    async def receive(self) -> bytes | None:
        """The next data message (text or binary), or None when the page closed the connection."""
        message = bytearray()
        while True:
            head = await self.reader.readexactly(2)
            fin, opcode = head[0] & 0x80, head[0] & 0x0F
            masked, size = head[1] & 0x80, head[1] & 0x7F
            if size == 126:
                size = int.from_bytes(await self.reader.readexactly(2), "big")
            elif size == 127:
                size = int.from_bytes(await self.reader.readexactly(8), "big")
            if not masked or size > MAX_CLIENT_MESSAGE or len(message) + size > MAX_CLIENT_MESSAGE:
                await self.close(1009 if masked else 1002)
                return None
            mask = await self.reader.readexactly(4)
            data = await self.reader.readexactly(size)
            if size:  # XOR as one integer: byte by byte, a large message would hold up every other page
                pad = (mask * (size // 4 + 1))[:size]
                data = (int.from_bytes(data, "big") ^ int.from_bytes(pad, "big")).to_bytes(size, "big")
            if opcode == 8:
                await self.close(1000)
                return None
            if opcode == 9:
                await self.send(data, opcode=10)
                continue
            if opcode == 10:
                continue
            message += data
            if fin:
                return bytes(message)

    async def send(self, data: bytes, opcode: int = 2) -> None:
        if self.closed:
            return
        n = len(data)
        if n < 126:
            head = bytes([0x80 | opcode, n])
        elif n < 1 << 16:
            head = bytes([0x80 | opcode, 126]) + n.to_bytes(2, "big")
        else:
            head = bytes([0x80 | opcode, 127]) + n.to_bytes(8, "big")
        self.writer.write(head + data)
        await self.writer.drain()

    async def close(self, code: int = 1000) -> None:
        if self.closed:
            return
        try:
            await self.send(code.to_bytes(2, "big"), opcode=8)
        except (ConnectionError, OSError):
            pass
        self.closed = True


# ---------------------------------------------------------------------------------------------------------------
# The service


class Service:
    def __init__(self, args: argparse.Namespace):
        self.args = args
        self.root = Path(args.root).expanduser().resolve()
        self.settings = Settings(args)
        self.sessions = Sessions(args.unlock_minutes)
        self.sockets = 0
        self.connections = 0
        self.discovered = ""  # the game PC found by a UDP 50002 broadcast after the configured address failed
        self.tls = not args.no_tls

    # --- the game PC -------------------------------------------------------------------------------------------

    def game(self) -> tuple[str, int, int]:
        address, rpc, stream = self.settings.krpc()
        return self.discovered or address, rpc, stream

    def ports(self) -> tuple[set[int], set[int]]:
        t = self.target(False)
        return t.tcp_ports, t.udp_ports

    def target(self, sim: bool) -> Target:
        """The game PC, or the simulator (--sim-address / --sim-ports) for a ?game=sim page."""
        if sim:
            rpc, stream, context = self.args.sim_ports
            return Target(self.args.sim_address, rpc, stream, context, sim=True)
        address, rpc, stream = self.game()
        return Target(address, rpc, stream, self.args.context_port)

    async def discover(self) -> None:
        """Broadcast the scene-context request (as the HMI does) and keep the first PC that answers."""
        loop = asyncio.get_running_loop()
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        sock.setblocking(False)
        try:
            sock.sendto(b"KSPHMI/1", ("255.255.255.255", self.args.context_port))
            deadline = loop.time() + 1.0
            while loop.time() < deadline:
                try:
                    data, (host, port) = await asyncio.wait_for(loop.sock_recvfrom(sock, 256), deadline - loop.time())
                except asyncio.TimeoutError:
                    break
                if data.startswith(b"KSPHMI/1 ") and port == self.args.context_port:
                    if host != self.discovered:
                        LOG.info("game PC found by UDP %d broadcast: %s", self.args.context_port, host)
                    self.discovered = host
                    return
        except OSError as e:
            LOG.debug("discovery: %s", e)
        finally:
            sock.close()

    async def connect_game(self, port: int, target: Target | None = None):
        if target is not None and target.sim:
            return await asyncio.wait_for(asyncio.open_connection(target.host, port), 5)
        host = self.game()[0]
        try:
            return await asyncio.wait_for(asyncio.open_connection(host, port), 5)
        except (OSError, asyncio.TimeoutError) as first:
            if self.args.game:
                raise
            await self.discover()
            if self.discovered and self.discovered != host:
                return await asyncio.wait_for(asyncio.open_connection(self.discovered, port), 5)
            raise first

    # --- HTTP --------------------------------------------------------------------------------------------------

    async def handle(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        peer = (writer.get_extra_info("peername") or ("?", 0))[0]
        self.connections += 1
        try:
            if self.connections > MAX_CONNECTIONS:
                await self.respond(writer, 503, b"busy\n")
                return
            while True:
                try:
                    head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 30)
                except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, asyncio.TimeoutError):
                    return
                lines = head.decode("latin-1").split("\r\n")
                try:
                    method, target, _ = lines[0].split(" ", 2)
                except ValueError:
                    return
                headers = {}
                for line in lines[1:]:
                    if ":" in line:
                        k, v = line.split(":", 1)
                        headers[k.strip().lower()] = v.strip()
                body = b""
                try:
                    length = int(headers.get("content-length", "0") or 0)
                except ValueError:
                    length = -1
                if length < 0:
                    await self.respond(writer, 400, b"bad content-length\n")
                    return
                if length > 4096:
                    await self.respond(writer, 413, b"too large\n")
                    return
                if length:
                    body = await asyncio.wait_for(reader.readexactly(length), BODY_TIMEOUT)
                path, _, query = target.partition("?")
                if headers.get("upgrade", "").lower() == "websocket":
                    await self.websocket(reader, writer, path, headers, peer)
                    return
                keep = await self.http(writer, method, path, headers, body, peer, query)
                if not keep or headers.get("connection", "").lower() == "close":
                    return
        except (ConnectionError, OSError, asyncio.IncompleteReadError, asyncio.TimeoutError, ssl.SSLError):
            pass
        except Exception:  # noqa: BLE001 - one bad request never stops the service
            LOG.exception("request from %s failed", peer)
        finally:
            self.connections -= 1
            try:
                writer.close()
            except (ConnectionError, OSError):
                pass

    def base_headers(self) -> list[tuple[str, str]]:
        # SharedArrayBuffer (pthreads) needs a cross-origin isolated page: COOP + COEP on every response.
        h = [("Cross-Origin-Opener-Policy", "same-origin"), ("Cross-Origin-Embedder-Policy", "require-corp"),
             ("Cross-Origin-Resource-Policy", "same-origin"), ("X-Content-Type-Options", "nosniff"),
             ("Referrer-Policy", "no-referrer")]
        if self.tls:
            h.append(("Strict-Transport-Security", "max-age=86400"))
        return h

    async def respond(self, writer, status: int, body: bytes = b"", content_type: str = "text/plain; charset=utf-8",
                      extra: list[tuple[str, str]] | None = None) -> None:
        reason = {200: "OK", 304: "Not Modified", 400: "Bad Request", 403: "Forbidden", 404: "Not Found",
                  405: "Method Not Allowed", 413: "Payload Too Large", 429: "Too Many Requests",
                  502: "Bad Gateway", 503: "Service Unavailable"}.get(status, "Error")
        headers = self.base_headers() + (extra or [])
        headers += [("Content-Type", content_type), ("Content-Length", str(len(body))), ("Cache-Control", "no-store")]
        writer.write((f"HTTP/1.1 {status} {reason}\r\n" + "".join(f"{k}: {v}\r\n" for k, v in headers) + "\r\n")
                     .encode("latin-1") + body)
        await writer.drain()

    def same_origin(self, headers: dict) -> bool:
        origin = headers.get("origin")
        if not origin:
            return True  # not a browser cross-site request (curl, Node tests)
        return origin == ("https://" if self.tls else "http://") + headers.get("host", "")

    def session_of(self, headers: dict) -> Session | None:
        for part in headers.get("cookie", "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == "ksphmi_web":
                return self.sessions.get(v)
        return None

    async def http(self, writer, method: str, path: str, headers: dict, body: bytes, peer: str, query: str = "") -> bool:
        if path.startswith("/api/"):
            return await self.api(writer, method, path, headers, body, peer, query)
        if method not in ("GET", "HEAD"):
            await self.respond(writer, 405, b"method not allowed\n")
            return True
        rel = "index.html" if path in ("/", "") else path.lstrip("/")
        if ".." in rel.split("/") or not re.fullmatch(r"[A-Za-z0-9_.\-/]+", rel):
            await self.respond(writer, 404, b"not found\n")
            return True
        file = (self.root / rel).resolve()
        if self.root not in file.parents or not file.is_file():
            await self.respond(writer, 404, b"not found\n")
            return True
        send, encoding = file, None
        gz = file.with_name(file.name + ".gz")
        if "gzip" in headers.get("accept-encoding", "") and gz.is_file() and gz.stat().st_mtime >= file.stat().st_mtime:
            send, encoding = gz, "gzip"
        st = send.stat()
        etag = f'"{st.st_mtime_ns:x}-{st.st_size:x}"'
        ctype = {".wasm": "application/wasm", ".js": "text/javascript; charset=utf-8", ".data": "application/octet-stream",
                 ".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8"}.get(
            file.suffix, mimetypes.guess_type(file.name)[0] or "application/octet-stream")
        extra = self.base_headers() + [("Content-Type", ctype), ("ETag", etag), ("Cache-Control", "no-cache"),
                                       ("Vary", "Accept-Encoding")]
        if encoding:
            extra.append(("Content-Encoding", encoding))
        if file.name == "index.html" and not self.session_of(headers):
            s = self.sessions.new()
            extra.append(("Set-Cookie", f"ksphmi_web={s.token}; Path=/; HttpOnly; SameSite=Strict"
                          + ("; Secure" if self.tls else "")))
        if headers.get("if-none-match") == etag:
            writer.write(("HTTP/1.1 304 Not Modified\r\n" + "".join(f"{k}: {v}\r\n" for k, v in extra if k != "Content-Type")
                          + "Content-Length: 0\r\n\r\n").encode("latin-1"))
            await writer.drain()
            return True
        writer.write(("HTTP/1.1 200 OK\r\n" + "".join(f"{k}: {v}\r\n" for k, v in extra)
                      + f"Content-Length: {st.st_size}\r\n\r\n").encode("latin-1"))
        if method == "GET":
            with open(send, "rb") as f:
                while chunk := f.read(1 << 20):
                    writer.write(chunk)
                    await writer.drain()
        await writer.drain()
        return True

    async def api(self, writer, method: str, path: str, headers: dict, body: bytes, peer: str, query: str = "") -> bool:
        session = self.session_of(headers)
        if path == "/api/session" and method == "GET":
            extra = []
            if not session:
                session = self.sessions.new()
                extra.append(("Set-Cookie", f"ksphmi_web={session.token}; Path=/; HttpOnly; SameSite=Strict"
                              + ("; Secure" if self.tls else "")))
            sim = "game=sim" in query.split("&") and self.args.sim_ports is not None
            t = self.target(sim)
            info = {"read_only": not (sim or session.unlocked), "pin_configured": bool(self.settings.pin()),
                    "unlocked_seconds": max(0, int(session.unlocked_until - time.time())),
                    "game": t.host, "rpc_port": t.rpc, "stream_port": t.stream, "context_port": t.context,
                    "simulator": sim}
            if sim:
                host = headers.get("host", "").rsplit(":", 1)[0] if not headers.get("host", "").endswith("]") \
                    else headers.get("host", "")
                info["control_page"] = f"http://{host or 'localhost'}:{self.args.sim_web_port}/"
            await self.respond(writer, 200, json.dumps(info).encode(), "application/json", extra)
            return True
        if method != "POST" or path not in ("/api/unlock", "/api/lock"):
            await self.respond(writer, 404, b"not found\n")
            return True
        # Same-origin JSON only: a cross-site form cannot send it, and the cookie is SameSite=Strict.
        if not self.same_origin(headers) or "application/json" not in headers.get("content-type", ""):
            await self.respond(writer, 403, b"forbidden\n")
            return True
        if not session:
            await self.respond(writer, 403, json.dumps({"error": "no session: reload the page"}).encode(),
                               "application/json")
            return True
        if path == "/api/lock":
            session.unlocked_until = 0
            LOG.info("session %s from %s: locked (read-only)", session.tag, peer)
            await self.respond(writer, 200, json.dumps({"read_only": True}).encode(), "application/json")
            return True
        wait = self.sessions.locked_out(peer)
        if wait > 0:
            LOG.warning("unlock from %s refused: too many wrong PINs (%.0f s left)", peer, wait)
            await self.respond(writer, 429, json.dumps({"error": f"too many attempts, wait {wait:.0f} s"}).encode(),
                               "application/json")
            return True
        pin = self.settings.pin()
        try:
            given = str(json.loads(body or b"{}").get("pin", ""))
        except (ValueError, AttributeError):
            given = ""
        if not pin:
            LOG.warning("unlock from %s refused: no [web] pin in %s", peer, self.settings.local_config)
            await self.respond(writer, 403, json.dumps({"error": "no PIN configured on the Pi"}).encode(),
                               "application/json")
            return True
        if not hmac.compare_digest(hashlib.sha256(given.encode()).digest(), hashlib.sha256(pin.encode()).digest()):
            self.sessions.failed(peer)
            LOG.warning("unlock from %s (session %s): wrong PIN", peer, session.tag)
            await self.respond(writer, 403, json.dumps({"error": "wrong PIN"}).encode(), "application/json")
            return True
        session.unlocked_until = time.time() + self.sessions.unlock_seconds
        LOG.info("session %s from %s: control unlocked for %d min", session.tag, peer, self.args.unlock_minutes)
        await self.respond(writer, 200, json.dumps({"read_only": False,
                                                    "unlocked_seconds": int(self.sessions.unlock_seconds)}).encode(),
                           "application/json")
        return True

    # --- WebSocket bridges -------------------------------------------------------------------------------------

    async def websocket(self, reader, writer, path: str, headers: dict, peer: str) -> None:
        m = re.fullmatch(r"/ws/(sim/)?(tcp|udp)/(\d{1,5})", path)
        key = headers.get("sec-websocket-key", "")
        if not m or not key or headers.get("sec-websocket-version") != "13":
            await self.respond(writer, 400, b"bad websocket request\n")
            return
        if not self.same_origin(headers):
            LOG.warning("websocket from %s refused: origin %s", peer, headers.get("origin"))
            await self.respond(writer, 403, b"forbidden\n")
            return
        if m.group(1) and self.args.sim_ports is None:
            await self.respond(writer, 403, b"no simulator (--no-sim)\n")
            return
        target = self.target(bool(m.group(1)))
        kind, port = m.group(2), int(m.group(3))
        if port not in (target.tcp_ports if kind == "tcp" else target.udp_ports):
            LOG.warning("websocket from %s refused: %s port %d is not bridged", peer, kind, port)
            await self.respond(writer, 403, b"port not bridged\n")
            return
        if self.sockets >= MAX_WEBSOCKETS:
            await self.respond(writer, 503, b"busy\n")
            return
        session = self.session_of(headers)
        game = None
        if kind == "tcp":
            try:
                game = await self.connect_game(port, target)
            except (OSError, asyncio.TimeoutError) as e:
                LOG.info("%s %s:%d unreachable for %s: %s", "simulator" if target.sim else "game", target.host, port,
                         peer, str(e) or "timed out")
                await self.respond(writer, 502, b"simulator unreachable\n" if target.sim else b"game unreachable\n")
                return
        accept = ws_accept(key)
        writer.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      f"Sec-WebSocket-Accept: {accept}\r\n\r\n").encode())
        await writer.drain()
        ws = WebSocket(reader, writer)
        self.sockets += 1
        try:
            if kind == "tcp":
                await self.bridge_tcp(ws, game, port, session, peer, target)
            else:
                await self.bridge_udp(ws, port, session, peer, target)
        finally:
            self.sockets -= 1
            await ws.close()

    def unlocked(self, session: Session | None) -> bool:
        return bool(session and session.unlocked)

    async def bridge_tcp(self, ws: WebSocket, game, port: int, session: Session | None, peer: str,
                         target: Target | None = None) -> None:
        target = target or self.target(False)
        g_reader, g_writer = game
        rpc = port == target.rpc
        free = target.sim  # the simulator: control allowed without the PIN (it never reaches the game)
        who = f"{peer} session {session.tag if session else '-'}" + (" (simulator)" if free else "")
        # Replies must reach the page in request order: refused requests wait behind forwarded ones.
        pending: list[bytes | None] = []  # None = a forwarded request whose reply is due; bytes = our refusal
        lock = asyncio.Lock()

        async def page_to_game() -> None:
            buffer = bytearray()
            handshake = True
            while True:
                data = await ws.receive()
                if data is None:
                    return
                buffer += data
                while True:
                    message = take_message(buffer, MAX_CLIENT_MESSAGE)
                    if message is None:
                        break
                    if handshake:
                        kind = 0
                        for n, w, v in fields(message):
                            if n == 1 and w == 0:
                                kind = v
                        if kind != (0 if rpc else 1):
                            LOG.warning("%s: wrong kRPC connection type %d on port %d", who, kind, port)
                            return
                        handshake = False
                        g_writer.write(varint(len(message)) + message)
                        await g_writer.drain()
                        continue
                    if not rpc:
                        continue  # a stream connection carries nothing from the client after its handshake
                    parts = [v for n, w, v in fields(message) if n == 1 and w == 2]
                    if not 1 <= len(parts) <= MAX_CALLS:
                        raise ValueError(f"{len(parts)} calls in one request")
                    calls = [Call(v) for v in parts]
                    if free or self.unlocked(session) or all(read_only(c) for c in calls):
                        async with lock:
                            pending.append(None)
                        g_writer.write(varint(len(message)) + message)
                        await g_writer.drain()
                        continue
                    refused = [c for c in calls if not read_only(c)]
                    LOG.warning("refused %s%s from %s (read-only)", describe(refused[0])[:200],
                                f" and {len(refused) - 1} more" if len(refused) > 1 else "", who)
                    reply = refusal(calls)
                    async with lock:
                        if pending:
                            pending.append(reply)
                            continue
                    await ws.send(varint(len(reply)) + reply)

        async def game_to_page() -> None:
            buffer = bytearray()
            handshake = True
            while True:
                data = await g_reader.read(1 << 16)
                if not data:
                    return
                if not rpc:
                    await ws.send(data)
                    continue
                buffer += data
                while True:
                    message = take_message(buffer)
                    if message is None:
                        break
                    out = varint(len(message)) + message
                    async with lock:
                        if not handshake and pending and pending[0] is None:
                            pending.pop(0)
                        handshake = False
                        while pending and pending[0] is not None:
                            out += varint(len(pending[0])) + pending.pop(0)
                    await ws.send(out)

        tasks = [asyncio.ensure_future(page_to_game()), asyncio.ensure_future(game_to_page())]
        try:
            done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            for t in done:
                if isinstance(t.exception(), ValueError):
                    LOG.warning("%s: malformed request on port %d: %s", who, port, t.exception())
                elif t.exception() and not isinstance(t.exception(), (ConnectionError, asyncio.IncompleteReadError,
                                                                      OSError)):
                    LOG.warning("%s: bridge to port %d: %r", who, port, t.exception())
        finally:
            for t in tasks:
                t.cancel()
            g_writer.close()

    async def bridge_udp(self, ws: WebSocket, port: int, session: Session | None, peer: str,
                         target: Target | None = None) -> None:
        target = target or self.target(False)
        loop = asyncio.get_running_loop()
        queue: asyncio.Queue[bytes] = asyncio.Queue(maxsize=64)

        class Datagrams(asyncio.DatagramProtocol):
            def datagram_received(self, data, addr):
                if not queue.full():
                    queue.put_nowait(data)

        transport, _ = await loop.create_datagram_endpoint(Datagrams, remote_addr=(target.host, target.context))

        async def page_to_game() -> None:
            while True:
                data = await ws.receive()
                if data is None:
                    return
                # The context channel answers one query; nothing else goes to the plugin from a locked page.
                if data != b"KSPHMI/1" and not (target.sim or self.unlocked(session)):
                    LOG.warning("refused a UDP %d datagram from %s (read-only)", port, peer)
                    continue
                transport.sendto(data)

        async def game_to_page() -> None:
            while True:
                await ws.send(await queue.get())

        tasks = [asyncio.ensure_future(page_to_game()), asyncio.ensure_future(game_to_page())]
        try:
            await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        finally:
            for t in tasks:
                t.cancel()
            transport.close()


# ---------------------------------------------------------------------------------------------------------------
# TLS


def local_names() -> list[str]:
    names = {"localhost", socket.gethostname(), socket.gethostname() + ".local"}
    ips = {"127.0.0.1"}
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.0.2.1", 9))  # no packet is sent: only the route's source address
            ips.add(s.getsockname()[0])
    except OSError:
        pass
    return [f"DNS:{n}" for n in sorted(names) if n] + [f"IP:{ip}" for ip in sorted(ips)]


def tls_context(state: Path) -> ssl.SSLContext:
    """A self-signed certificate made on first start (state/cert.pem, key.pem; openssl, valid 10 years)."""
    cert, key = state / "cert.pem", state / "key.pem"
    if not (cert.is_file() and key.is_file()):
        state.mkdir(parents=True, exist_ok=True)
        os.chmod(state, 0o700)
        san = ",".join(local_names())
        LOG.info("creating a self-signed certificate in %s for %s", state, san)
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-sha256", "-days", "3650",
                        "-keyout", str(key), "-out", str(cert), "-subj", f"/CN={socket.gethostname()} KSP HMI",
                        "-addext", f"subjectAltName={san}"], check=True, capture_output=True)
        os.chmod(key, 0o600)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(cert, key)
    return ctx


async def serve(args: argparse.Namespace) -> None:
    service = Service(args)
    ctx = None if args.no_tls else tls_context(Path(args.state).expanduser())
    # 0.0.0.0 means every interface, IPv6 too (None): Chrome may reach the Pi's .local name over IPv6 first.
    listen_host = None if args.host in ("0.0.0.0", "::", "") else args.host
    server = await asyncio.start_server(service.handle, listen_host, args.port, ssl=ctx, reuse_address=os.name != "nt",
                                        limit=1 << 16)
    address, rpc, stream = service.game()
    LOG.info("serving %s on %s://%s:%d; game PC %s (kRPC %d/%d, context UDP %d); PIN %s; read-only by default",
             service.root, "http" if args.no_tls else "https", args.host, args.port, address, rpc, stream,
             args.context_port, "configured" if service.settings.pin() else "not configured (control stays locked)")
    if args.sim_ports:
        LOG.info("?game=sim pages: the simulator on %s (kRPC %d/%d, context UDP %d), control without the PIN",
                 args.sim_address, *args.sim_ports)
    if not (service.root / "index.html").is_file():
        LOG.warning("%s has no index.html: build and copy the bundle (./ci build_hmi_web, ./ci deploy_hmi_web)",
                    service.root)
    async with server:
        await server.serve_forever()


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--host", default="0.0.0.0")
    p.add_argument("--port", type=int, default=8443)
    p.add_argument("--root", default=str(HOME / ".local/share/ksphmi-web"), help="the web bundle")
    p.add_argument("--state", default=str(HOME / "dev/run/ksphmi/web"), help="certificate and key")
    p.add_argument("--app-config", default=str(HOME / ".local/share/ksphmi/config.toml"))
    p.add_argument("--local-config", default=str(HOME / "dev/run/ksphmi/config.local.toml"))
    p.add_argument("--game", default="", help="game PC address (default: KSPHMI_KRPC_ADDRESS, then the configs)")
    p.add_argument("--context-port", type=int, default=50002)
    p.add_argument("--unlock-minutes", type=float, default=120)
    p.add_argument("--sim-address", default="127.0.0.1", help="the simulator for ?game=sim pages (kspsim-web.service)")
    p.add_argument("--sim-ports", default="50010,50011,50012",
                   help="the simulator's kRPC RPC, stream and context UDP ports (kspsim-web.service)")
    p.add_argument("--sim-web-port", type=int, default=8090, help="the simulator's control page (linked from the page)")
    p.add_argument("--no-sim", action="store_true", help="refuse ?game=sim pages")
    p.add_argument("--no-tls", action="store_true", help="plain HTTP (tests on localhost only)")
    p.add_argument("-v", "--verbose", action="store_true")
    args = p.parse_args(argv)
    if args.no_sim:
        args.sim_ports = None
    else:
        try:
            args.sim_ports = tuple(int(x) for x in args.sim_ports.split(","))
            assert len(args.sim_ports) == 3
        except (ValueError, AssertionError):
            p.error("--sim-ports takes RPC,STREAM,CONTEXT (three port numbers)")
    logging.basicConfig(level=logging.DEBUG if args.verbose else logging.INFO,
                        format="%(asctime)s %(levelname)s %(name)s: %(message)s", stream=sys.stderr)
    if args.no_tls and not ipaddress.ip_address(socket.gethostbyname(args.host)).is_loopback:
        LOG.warning("--no-tls on %s: browsers allow SharedArrayBuffer over plain HTTP only on localhost", args.host)
    try:
        asyncio.run(serve(args))
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
