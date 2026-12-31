"""A stand-in for the kRPC server mod, enough for the HMI on the Raspberry Pi.

Speaks the real kRPC wire protocol (protobuf messages with a varint size prefix, an RPC port and a stream
port, protocol version 1 as in the krpc 0.7 client), so the Pi runs exactly the code it runs against KSP.
Only the SpaceCenter members the HMI reads are implemented; anything else is answered with an error naming
it, which shows up in the HMI log instead of failing silently.
"""
from __future__ import annotations

import logging
import math
import os
import socket
import struct
import threading
import time
from dataclasses import dataclass, field

from .krpcproto import K

from . import bodies, docking, physics, terrain, vesselmodel
from .sim import CAMERA_MODES, RAILS_RATES, VESSEL_TYPES

log = logging.getLogger("kspsim.krpc")

PROTOCOL_VERSION = 1
SITUATIONS = list(physics.SITUATIONS)
BODY_KERBIN, FRAME_KERBIN = 1, 2
# The Mun: the target body when the target is enabled (ORBIT draws its orbit, the closest approach and encounters).
BODY_MUN, ORBIT_MUN = 4, 5
MUN_ORBIT_RADIUS, MUN_MU, MUN_RADIUS, MUN_SOI = 12_000_000.0, 6.5138398e10, 200_000.0, 2_429_559.1
MUN_PHASE = 1.7  # rad at UT 0
# Minmus (equatorial here) and the object ids of the bodies kspsim serves; Kerbin is the root (no Sun is modelled).
BODY_MINMUS, ORBIT_MINMUS = 12, 13
FRAME_KERBIN_INERTIAL = 3
CAMERA, CONTRACT_MANAGER = 20, 21
FLEET_BASE = 9_000_000          # synthetic fleet vessel i: FLEET_BASE + 10 i, its orbit + 1 (Tracking Station)
CONTRACT_BASE = 8_000_000
# id: (name, radius, mu, SOI, orbit radius, phase at UT 0, orbit id)
MOONS = {BODY_MUN: ("Mun", MUN_RADIUS, MUN_MU, MUN_SOI, MUN_ORBIT_RADIUS, MUN_PHASE, ORBIT_MUN),
         BODY_MINMUS: ("Minmus", 60_000.0, 1.7658e9, 2_247_428.4, 47_000_000.0, 0.6, ORBIT_MINMUS)}
MOON_ORBITS = {spec[6]: body for body, spec in MOONS.items()}
NULL = b'<null>'  # _targets(): answer a null object (None there means "not a target procedure")


def moon_state(body: int, ut: float):
    """A moon on its circular, equatorial orbit in Kerbin's non-rotating frame (the reported x/z plane)."""
    _, _, _, _, radius, phase, _ = MOONS[body]
    n = math.sqrt(physics.MU / radius ** 3)
    a = phase + n * ut
    speed = n * radius
    return ((radius * math.cos(a), 0.0, radius * math.sin(a)),
            (-speed * math.sin(a), 0.0, speed * math.cos(a)))


def mun_state(ut: float):
    """The Mun on its circular, equatorial orbit in Kerbin's non-rotating frame (the reported x/z plane)."""
    return moon_state(BODY_MUN, ut)


def _distance(a, b) -> float:
    return math.sqrt(sum((a[i] - b[i]) ** 2 for i in range(3)))


def path_events(t0: float, r, v, samples: int = 600) -> dict:
    """Closest approach to the Mun and the first Mun SOI entry of a Kerbin coast from (t0, r, v), searched over one
    orbital period (an open path: until it leaves Kerbin's sphere, at most 2 days), like KSP's patched conics."""
    ap, _, e, a = physics.extremes(r, v)
    if e < 1 and a > 0 and ap + physics.RADIUS < physics.SOI_RADIUS:
        horizon = min(2 * math.pi * math.sqrt(a ** 3 / physics.MU), 4e5)
    else:
        horizon = 1.7e5
    def gap(t):
        p, _ = physics.propagate3(r, v, t - t0)
        return _distance(p, mun_state(t)[0])
    times = [t0 + horizon * i / samples for i in range(samples + 1)]
    gaps = [gap(t) for t in times]
    best = min(range(len(gaps)), key=gaps.__getitem__)
    lo, hi = times[max(0, best - 1)], times[min(samples, best + 1)]
    for _ in range(40):  # golden section around the best sample
        m1, m2 = hi - (hi - lo) * 0.618, lo + (hi - lo) * 0.618
        if gap(m1) < gap(m2):
            hi = m2
        else:
            lo = m1
    events = {'approach': (lo + hi) / 2}
    for i in range(1, len(gaps)):
        if gaps[i] < MUN_SOI <= gaps[i - 1]:
            lo, hi = times[i - 1], times[i]
            for _ in range(50):
                mid = (lo + hi) / 2
                lo, hi = (lo, mid) if gap(mid) < MUN_SOI else (mid, hi)
            events['soi'] = hi
            break
    return events


# ---------------------------------------------------------------------------------------------- encoding
def varint(n: int) -> bytes:
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def read_varint(data: bytes) -> int:
    n = shift = 0
    for b in data:
        n |= (b & 0x7F) << shift
        if not b & 0x80:
            return n
        shift += 7
    raise ValueError("truncated varint")


def read_string(data: bytes) -> str:
    """A protobuf string argument: varint length, then UTF-8 bytes."""
    n = shift = i = 0
    while True:
        if i >= len(data):
            raise ValueError("truncated string")
        b = data[i]
        i += 1
        n |= (b & 0x7F) << shift
        if not b & 0x80:
            break
        shift += 7
    return data[i:i + n].decode("utf-8")


def read_sint32(data: bytes) -> int:
    """A protobuf sint32 argument (zigzag varint)."""
    n = read_varint(data)
    return (n >> 1) ^ -(n & 1)


def descent_fixture() -> str:
    """KSPHMIFlight.Descent's shared fixture (hmi-cpp/tests/data/descent_report_v1.txt)."""
    with open(os.path.join(FIXTURES, "descent_report_v1.txt"), encoding="utf-8") as f:
        return f.read().strip()


def read_float(data: bytes) -> float:
    return struct.unpack("<f", data[:4])[0]


def read_double(data: bytes) -> float:
    return struct.unpack("<d", data[:8])[0]


FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "hmi-cpp", "tests", "data")


def vessel_view_fixture(shape: bool) -> str:
    """The VESSEL panel text KSPSerialIO.Hmi writes (hmi-cpp/tests/data/vessel_*_v1.txt, the shared fixture)."""
    name = "vessel_shape_v1.txt" if shape else "vessel_state_v1.txt"
    with open(os.path.join(FIXTURES, name), encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def vessel_wire_fixture(geometry: bool) -> str:
    """The VESSEL wireframe text KSPSerialIO.Hmi writes, for the stock Kerbal X at launch
    (hmi-cpp/tests/data/vessel_wire_kerbal_x_*v1.txt, the HMI's --demo vessel; tools/craft_wire.py)."""
    name = "vessel_wire_kerbal_x_v1.txt" if geometry else "vessel_wire_kerbal_x_state_v1.txt"
    with open(os.path.join(FIXTURES, name), encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def contracts_fixture() -> str:
    """The CONTRACTS scene's text KSPSerialIO.Hmi writes (hmi-cpp/tests/data/contracts_report_v1.txt, shared)."""
    with open(os.path.join(FIXTURES, "contracts_report_v1.txt"), encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def map_view_fixture(name: str = "map_view_v1.txt") -> str:
    """The MAP VIEW scene's text KSPSerialIO.Hmi writes (hmi-cpp/tests/data/map_view_v1.txt, shared): Kerbol, Kerbin,
    the Mun and Minmus, the vessel with a maneuver node sending it past the Mun, a target station, other vessels.
    The scenarios pick other shared fixtures (map_view_pad_v1.txt, map_view_suborbital_v1.txt, ...)."""
    with open(os.path.join(FIXTURES, name), encoding="utf-8") as f:
        return f.read().replace("\r\n", "\n")


def map_camera_report(name: str = "map_view_v1.txt") -> str:
    """KSPHMIFlight.MapCamera for the fixture: its UT and its camera line (MapViewFormat.CameraReport)."""
    lines = map_view_fixture(name).split("\n")
    ut = next(w[3:] for w in lines[0].split() if w.startswith("ut="))
    camera = next((line for line in lines if line.startswith("camera ")), "camera=-")
    return "v=1 ut=%s\n%s\n" % (ut, camera)


def contracts_report(finished: dict[str, tuple[str, float]], ut_shift: float = 0.0) -> str:
    """The fixture with some of its active contracts finished: {id: (state word, UT)}, and its UT moved on by
    ``ut_shift`` (the Pi's popups, hmi-cpp ContractWatcher: a contract active in one report and completed or failed in
    the next). Without changes it is the fixture byte for byte."""
    text = contracts_fixture()
    if ut_shift:
        lines = text.split("\n")
        lines = ["ut=%s" % format(float(line[3:]) + ut_shift, ".2f").rstrip("0").rstrip(".")
                 if line.startswith("ut=") else line for line in lines]
        text = "\n".join(lines)
    for cid, (state, ut) in finished.items():
        active = " id=%s state=active" % cid
        if active in text:
            text = text.replace(active, " id=%s state=%s finished=%s" % (cid, state, format(ut, ".2f").rstrip("0").rstrip(".")))
    return text


# kRPC SpaceCenter.SASMode per kspsim sas_mode (autopilot mode + 1: hold, pro, ret, N+, N-, radial in, out, ...)
SAS_MODE_KRPC = (0, 2, 3, 4, 5, 7, 6, 8, 9, 1)


def enc_double(v: float) -> bytes:
    return struct.pack("<d", v)


def enc_float(v: float) -> bytes:
    return struct.pack("<f", v)


def enc_bool(v: bool) -> bytes:
    return varint(1 if v else 0)


def enc_string(s: str) -> bytes:
    b = s.encode("utf-8")
    return varint(len(b)) + b


def enc_object(object_id: int) -> bytes:
    return varint(object_id)


def enc_tuple(values):
    return K.Tuple(items=[enc_double(v) for v in values]).SerializeToString()


def enc_list(values):
    return K.List(items=[enc_object(v) for v in values]).SerializeToString()


def enc_enum(v: int) -> bytes:
    return varint((v << 1) ^ (v >> 31))  # zigzag sint32


class RpcFailure(Exception):
    def __init__(self, description: str, service: str = "", name: str = "") -> None:
        super().__init__(description)
        self.description, self.service, self.name = description, service, name


def recv_exact(sock: socket.socket, n: int) -> bytes:
    data = bytearray()
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("connection closed")
        data += chunk
    return bytes(data)


MAX_MESSAGE = 4 << 20  # client requests are small


def recv_message(sock: socket.socket, typ):
    prefix = bytearray()
    while True:
        b = recv_exact(sock, 1)
        prefix += b
        if not b[0] & 0x80:
            break
        if len(prefix) >= 10:
            raise ConnectionError("message length too long")
    size = read_varint(prefix)
    if size > MAX_MESSAGE:
        raise ConnectionError("message of %d bytes refused" % size)
    msg = typ()
    msg.ParseFromString(recv_exact(sock, size))
    return msg


def send_message(sock: socket.socket, msg) -> None:
    data = msg.SerializeToString()
    sock.sendall(varint(len(data)) + data)


# The game scenes KSPSerialIO.Hmi's KSPHMI service is registered for (GameScene.Editor = VAB and SPH)
KSPHMI_SCENES = ("vab", "sph")


def services_message(ksphmi: bool = True) -> K.Services:
    services = K.Services()
    services.services.add(name="KRPC")
    if ksphmi:  # KSPSerialIO.Hmi.dll's service: no generated client stubs, so the procedures carry their types
        hmi = services.services.add(name="KSPHMI")
        for name, code in (("Revision", K.Type.UINT32), ("ShipReport", K.Type.STRING)):
            proc = hmi.procedures.add(name=name)
            proc.return_type.code = code
            proc.game_scenes.extend([K.Procedure.EDITOR_VAB, K.Procedure.EDITOR_SPH])
        press = hmi.procedures.add(name="Press")  # void Press(string button): the HMI keyboard's T / R
        press.parameters.add(name="button").type.code = K.Type.STRING
        press.game_scenes.extend([K.Procedure.EDITOR_VAB, K.Procedure.EDITOR_SPH])
        flight = services.services.add(name="KSPHMIFlight")  # the HMI keyboard in flight (KSPSerialIO.Hmi.dll)
        for name, params in (("SetAxes", ("pitch", "yaw", "roll", "x", "y", "z")), ("SetThrottle", ("value",)),
                             ("NudgeThrottle", ("delta",))):
            proc = flight.procedures.add(name=name)
            for param in params:
                proc.parameters.add(name=param).type.code = K.Type.FLOAT
            proc.game_scenes.append(K.Procedure.FLIGHT)
        for name, code in (("RemoteKeys", K.Type.STRING), ("SceneSteps", K.Type.SINT32)):  # the numpad remote
            proc = flight.procedures.add(name=name)
            proc.return_type.code = code
            proc.game_scenes.append(K.Procedure.FLIGHT)
        # KSPHMIBodies (planet looks, reliefs, clouds, the game's icons): flight and the Tracking Station
        looks = services.services.add(name="KSPHMIBodies")
        for name, code, params in (("Revision", K.Type.UINT32, ()), ("List", K.Type.STRING, ()),
                                   ("Look", K.Type.STRING, (("name", K.Type.STRING),)),
                                   ("Details", K.Type.STRING, ()), ("Clouds", K.Type.STRING, ()),
                                   ("Relief", K.Type.STRING, (("name", K.Type.STRING),)),
                                   ("DetailPart", K.Type.STRING, (("name", K.Type.STRING), ("hash", K.Type.STRING),
                                                                  ("offset", K.Type.SINT32))),
                                   ("GameArt", K.Type.STRING, ()),
                                   ("GameArtPart", K.Type.STRING, (("name", K.Type.STRING), ("hash", K.Type.STRING),
                                                                   ("offset", K.Type.SINT32)))):
            proc = looks.procedures.add(name=name)
            proc.return_type.code = code
            for param, ptype in params:
                proc.parameters.add(name=param).type.code = ptype
            proc.game_scenes.extend([K.Procedure.FLIGHT, K.Procedure.TRACKING_STATION])
        throttle = flight.procedures.add(name="Throttle")  # float Throttle(): the throttle KSP applies
        throttle.return_type.code = K.Type.FLOAT
        throttle.game_scenes.append(K.Procedure.FLIGHT)
        for name in ("VesselShape", "VesselState", "VesselWire", "VesselWireState", "Contracts", "Descent", "MapView",
                     "MapCamera"):  # VESSEL, CONTRACTS, DESCENT, MAP VIEW (shared fixtures)
            proc = flight.procedures.add(name=name)
            proc.return_type.code = K.Type.STRING
            proc.game_scenes.append(K.Procedure.FLIGHT)
        tile = flight.procedures.add(name="TerrainTile")  # string TerrainTile(string body, int level, int x, int y)
        tile.parameters.add(name="body").type.code = K.Type.STRING
        for param in ("level", "x", "y"):
            tile.parameters.add(name=param).type.code = K.Type.SINT32
        tile.return_type.code = K.Type.STRING
        tile.game_scenes.append(K.Procedure.FLIGHT)
        # The VESSEL 3D model (plugin 0.19.13.0): the manifest, then each mesh and texture by its key.
        for name, params in (("VesselModel", ()), ("VesselModelMesh", ("key",)), ("VesselModelTexture", ("key",))):
            proc = flight.procedures.add(name=name)
            proc.return_type.code = K.Type.STRING
            for param in params:
                proc.parameters.add(name=param).type.code = K.Type.STRING
            proc.game_scenes.append(K.Procedure.FLIGHT)
        # The MechJeb scene (report format v1, shared fixture): revision, report, settings and actions.
        for name, code, params in (("MechJebRevision", K.Type.UINT32, ()), ("MechJebReport", K.Type.STRING, ()),
                                   ("MechJebSet", K.Type.STRING, ("key", "value")),
                                   ("MechJebAction", K.Type.STRING, ("action",))):
            proc = flight.procedures.add(name=name)
            proc.return_type.code = code
            for param in params:
                proc.parameters.add(name=param).type.code = K.Type.STRING
            proc.game_scenes.append(K.Procedure.FLIGHT)
        # The SCANSAT scene (report format v1, shared fixture; tools/kspsim/scansat.py): report, site, maps, target.
        for name, code, params in (("ScansatRevision", K.Type.UINT32, ()), ("ScansatReport", K.Type.STRING, ()),
                                   ("ScansatSite", K.Type.STRING, (("lat", K.Type.DOUBLE), ("lon", K.Type.DOUBLE))),
                                   ("ScansatMap", K.Type.STRING, (("request", K.Type.STRING),)),
                                   ("ScansatMapPart", K.Type.STRING, (("hash", K.Type.STRING), ("offset", K.Type.SINT32))),
                                   ("ScansatAction", K.Type.STRING, (("command", K.Type.STRING),))):
            proc = flight.procedures.add(name=name)
            proc.return_type.code = code
            for param, ptype in params:
                proc.parameters.add(name=param).type.code = ptype
            proc.game_scenes.append(K.Procedure.FLIGHT)
    sc = services.services.add(name="SpaceCenter")
    for cls in ("Vessel", "Orbit", "CelestialBody", "Flight", "ReferenceFrame", "Control", "Node", "DockingPort",
                "Resources", "Stage", "Part", "Parts", "Parachute", "Camera", "CrewMember", "ContractManager",
                "Contract"):
        sc.classes.add(name=cls)
    situation = sc.enumerations.add(name="VesselSituation")
    for i, name in enumerate(SITUATIONS):
        situation.values.add(name="".join(p.capitalize() for p in name.split("_")), value=i)
    for enum, names in (('SpeedMode', ('Orbit', 'Surface', 'Target')),
                        ('SASMode', ('StabilityAssist', 'Maneuver', 'Prograde', 'Retrograde', 'Normal',
                                     'AntiNormal', 'Radial', 'AntiRadial', 'Target', 'AntiTarget')),
                        ('ParachuteState', ('Stowed', 'Armed', 'SemiDeployed', 'Deployed', 'Cut')),
                        ('ParachuteSafeState', ('Safe', 'Risky', 'Unsafe', 'None')),
                        ('VesselType', tuple("".join(p.capitalize() for p in t.split("_")).replace("Eva", "EVA")
                                             for t in VESSEL_TYPES)),
                        ('CameraMode', tuple(m.capitalize().replace("Iva", "IVA") for m in CAMERA_MODES)),
                        ('WarpMode', ('Rails', 'Physics', 'None'))):
        item = sc.enumerations.add(name=enum)
        for i, name in enumerate(names):
            item.values.add(name=name, value=i)
    return services


# ---------------------------------------------------------------------------------------------- server
@dataclass
class ClientConn:
    ident: bytes
    name: str
    address: str
    rpc: socket.socket
    stream: socket.socket | None = None
    streams: dict = field(default_factory=dict)  # id -> [ProcedureCall, rate]
    calls: int = 0
    connected_at: float = field(default_factory=time.monotonic)


class KrpcServer:
    """Listens on the kRPC ports while ``sim`` says the game is running; one thread per connection."""

    def __init__(self, sim, address: str = "0.0.0.0", rpc_port: int = 50000, stream_port: int = 50001,
                 max_stream_rate: float = 20.0, context_port: int = 50002) -> None:
        self.sim = sim
        self.address, self.rpc_port, self.stream_port = address, rpc_port, stream_port
        self.max_stream_rate = max_stream_rate
        self.clients: dict[bytes, ClientConn] = {}
        self._lock = threading.Lock()
        self._next_stream = 1
        self._listeners: list[socket.socket] = []
        self.error = ""
        self._context = None
        self._context_thread = None
        self.context_port = context_port
        # KSPHMIFlight.Contracts: the fixture, with the contracts a test or the operator finished ({id: (state, UT)})
        self.contracts_finished: dict[str, tuple[str, float]] = {}
        # KSPHMIFlight.Descent: None answers like a plugin older than 0.19.8.5 (the HMI's sea-level conic); a text
        # (e.g. descent_fixture()) is served as it is. KSPHMIFlight.TerrainTile serves synthetic ground (terrain.py).
        self.descent_report: str | None = None
        self.terrain_tiles = 0
        self.bodies = bodies.Bodies()  # KSPHMIBodies: synthetic looks, reliefs, clouds and icon atlases
        self.contracts_ut_shift = 0.0
        self.stats: dict[str, list] = {}  # "Service.Procedure" -> [calls, errors, last error] (_count)
        self._stats_lock = threading.Lock()

    def finish_contract(self, contract_id: str, state: str = "completed", after: float = 1.0) -> None:
        """Finish one of the fixture's active contracts (2101-2104) ``after`` seconds of game time later: the next
        KSPHMIFlight.Contracts report lists it as ``state`` and the Pi shows its popup."""
        self.contracts_ut_shift += after
        self.contracts_finished[contract_id] = (state, 5012345.67 + self.contracts_ut_shift)

    # -- lifecycle ----------------------------------------------------------------------------------
    @property
    def listening(self) -> bool:
        return bool(self._listeners)

    def start(self) -> None:
        if self._listeners:
            return
        try:
            for port, handler in ((self.rpc_port, self._rpc_conn), (self.stream_port, self._stream_conn)):
                s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):  # Windows: refuse to share the port with a real kRPC
                    s.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                else:  # POSIX: rebind right after stop() although closed connections are still in TIME_WAIT
                    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                s.bind((self.address, port))
                s.listen(8)
                self._listeners.append(s)
                threading.Thread(target=self._accept, args=(s, handler), daemon=True,
                                 name="krpc-accept-%d" % port).start()
                port = s.getsockname()[1]
                if handler == self._rpc_conn:
                    self.rpc_port = port
                else:
                    self.stream_port = port
            context = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self._context = context
            context.bind((self.address, self.context_port))
            self.context_port = context.getsockname()[1]
            context.settimeout(0.2)
            self._context_thread = threading.Thread(target=self._serve_context, args=(context,), daemon=True)
            self._context_thread.start()
            self.error = ""
            log.info("kRPC stand-in listening on %s:%d/%d", self.address, self.rpc_port, self.stream_port)
        except OSError as e:
            self.error = "cannot listen on %s:%d-%d: %s" % (self.address, self.rpc_port, self.stream_port, e)
            log.error(self.error)
            self.stop()

    def context_reply(self) -> str:
        """``KSPHMI/1 <scene>[ skin=<name>]``: the optional skin field is the simulator's own (KSPSerialIO sends none)."""
        reply = "KSPHMI/1 " + self.sim.scene
        return reply + (" skin=" + self.sim.skin if self.sim.skin else "")

    def _serve_context(self, sock):
        while self._context is sock:
            try:
                data, peer = sock.recvfrom(256)
                if data == b"KSPHMI/1":
                    sock.sendto(self.context_reply().encode("ascii"), peer)
                elif data.startswith(b"KSPHMI/1 GO "):  # the HMI's facility command (facility.py)
                    answer = self.sim.facility_command(data.decode("ascii", "replace"), peer)
                    if answer is not None:
                        sock.sendto(answer.encode("ascii"), peer)
            except socket.timeout:
                continue
            except OSError:
                return

    def stop(self) -> None:
        """Close the ports and drop every client, as when KSP quits."""
        if self._context is not None:
            self._context.close()
            self._context = None
        # Linux frees the closed UDP port only when recvfrom() returns (its 0.2 s timeout): wait for it, or an
        # immediate start() fails with "Address already in use".
        thread, self._context_thread = self._context_thread, None
        if thread is not None and thread is not threading.current_thread():
            thread.join(1.0)
        # Linux keeps a listener open (and accepting) while a thread is blocked in accept() on it: shut it down
        # first so the port refuses at once, as on Windows and macOS.
        for s in self._listeners:
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            try:
                s.close()
            except OSError:
                pass
        self._listeners = []
        with self._lock:
            clients, self.clients = list(self.clients.values()), {}
        for c in clients:
            for s in (c.rpc, c.stream):
                if s is not None:
                    try:
                        s.shutdown(socket.SHUT_RDWR)
                        s.close()
                    except OSError:
                        pass

    def _accept(self, listener: socket.socket, handler) -> None:
        while True:
            try:
                sock, addr = listener.accept()
            except OSError:
                return  # listener closed
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=handler, args=(sock, addr), daemon=True).start()

    # -- connections --------------------------------------------------------------------------------
    def _rpc_conn(self, sock: socket.socket, addr) -> None:
        client = None
        try:
            req = recv_message(sock, K.ConnectionRequest)
            if req.type != K.ConnectionRequest.RPC:
                send_message(sock, K.ConnectionResponse(status=K.ConnectionResponse.WRONG_TYPE,
                                                        message="this is the RPC port"))
                return
            client = ClientConn(os.urandom(16), req.client_name or "unnamed", addr[0], sock)
            send_message(sock, K.ConnectionResponse(status=K.ConnectionResponse.OK,
                                                    client_identifier=client.ident,
                                                    protocol_version=PROTOCOL_VERSION))
            with self._lock:
                self.clients[client.ident] = client
            log.info("client '%s' connected from %s", client.name, client.address)
            while True:
                request = recv_message(sock, K.Request)
                response = K.Response()
                for call in request.calls:
                    response.results.append(self._result(client, call))
                    client.calls += 1
                send_message(sock, response)
        except (ConnectionError, OSError) as e:
            if client:
                log.info("client '%s' disconnected (%s)", client.name, e)
        finally:
            if client:
                with self._lock:
                    self.clients.pop(client.ident, None)
                if client.stream:
                    try:
                        client.stream.close()
                    except OSError:
                        pass
            try:
                sock.close()
            except OSError:
                pass

    def _stream_conn(self, sock: socket.socket, addr) -> None:
        try:
            req = recv_message(sock, K.ConnectionRequest)
            with self._lock:
                client = self.clients.get(bytes(req.client_identifier))
            if req.type != K.ConnectionRequest.STREAM or client is None:
                send_message(sock, K.ConnectionResponse(status=K.ConnectionResponse.MALFORMED_MESSAGE,
                                                        message="unknown client identifier"))
                sock.close()
                return
            client.stream = sock
            send_message(sock, K.ConnectionResponse(status=K.ConnectionResponse.OK,
                                                    protocol_version=PROTOCOL_VERSION))
            self._stream_loop(client)
        except (ConnectionError, OSError):
            pass
        finally:
            try:
                sock.close()
            except OSError:
                pass

    def _stream_loop(self, client: ClientConn) -> None:
        while client.ident in self.clients:
            rates = [r for _, r in client.streams.values() if r > 0]
            rate = min(self.max_stream_rate, max(rates)) if rates else self.max_stream_rate
            update = K.StreamUpdate()
            for sid, (call, _) in list(client.streams.items()):
                update.results.add(id=sid).result.CopyFrom(self._result(client, call))
            if update.results:
                send_message(client.stream, update)
            time.sleep(1.0 / rate)

    # -- procedures ---------------------------------------------------------------------------------
    def _result(self, client: ClientConn, call) -> K.ProcedureResult:
        result = K.ProcedureResult()
        name = "%s.%s" % (call.service, call.procedure)
        try:
            value = self._call(client, call.service, call.procedure, {a.position: a.value for a in call.arguments})
            if value is None:
                result.is_null = True
            else:
                result.value = value
            self._count(name, None)
        except RpcFailure as e:
            result.error.CopyFrom(K.Error(service=e.service, name=e.name, description=e.description))
            self._count(name, e.description)
        except Exception as e:  # noqa: BLE001 - a bug in one procedure answers an error, never ends the session
            log.exception("%s failed", name)
            result.error.CopyFrom(K.Error(service="KRPC", name="kspsim", description="%s: %r" % (name, e)))
            self._count(name, "kspsim bug: %r" % e)
        return result

    def _count(self, name: str, error: str | None) -> None:
        """Every procedure the clients call: calls, errors and the last error (the control page's coverage)."""
        with self._stats_lock:
            entry = self.stats.setdefault(name, [0, 0, ""])
            entry[0] += 1
            if error is not None:
                entry[1] += 1
                entry[2] = error

    def _call(self, client: ClientConn, service: str, proc: str, args: dict) -> bytes | None:
        if service == "KRPC":
            return self._krpc(client, proc, args)
        if service == "SpaceCenter":
            with self.sim.lock:
                return self._space_center(proc, args)
        if service == "KSPHMIFlight" and self.sim.ship:
            return self._ksphmi_flight(proc, args)
        if service == "KSPHMI" and self.sim.ship:
            return self._ksphmi(proc, args)
        if service == "KSPHMIBodies" and self.sim.ship:
            return self._bodies(proc, args)
        raise RpcFailure("kspsim does not implement the %s service" % service)

    def _bodies(self, proc: str, args: dict) -> bytes | None:
        """KSPHMIBodies with synthetic art (bodies.py): flight and the Tracking Station, as the plugin's service."""
        sim = self.sim
        if sim.scene not in ("flight", "tracking_station"):
            raise RpcFailure("Procedure not available in game scene '%s'" % sim.scene, "KRPC", "InvalidOperationException")
        b = self.bodies
        if proc == "Revision":
            return varint(b.revision)
        if proc == "List":
            return enc_string(b.list())
        if proc == "Details":
            return enc_string(b.details())
        if proc == "Clouds":
            return enc_string(b.clouds(sim.ut))
        if proc == "GameArt":
            return enc_string(b.game_art())
        name = read_string(args.get(0, b"\x00"))
        if proc == "Look":
            return enc_string(b.look(name))
        if proc == "Relief":
            if sim.scene != "flight":
                raise RpcFailure("Procedure not available in game scene '%s'" % sim.scene, "KRPC",
                                 "InvalidOperationException")
            return enc_string(b.relief(name))
        if proc in ("DetailPart", "GameArtPart"):
            hash_, offset = read_string(args.get(1, b"\x00")), read_sint32(args.get(2, b"\x00"))
            part = b.detail_part if proc == "DetailPart" else b.game_art_part
            return enc_string(part(name, hash_, offset))
        raise RpcFailure("kspsim does not implement KSPHMIBodies.%s" % proc)

    def _ksphmi_flight(self, proc: str, args: dict) -> bytes | None:
        """KSPSerialIO.Hmi's flight keyboard service: held axes are recorded, the throttle is the window's."""
        sim = self.sim
        if sim.scene != "flight":
            raise RpcFailure("Procedure not available in game scene '%s'" % sim.scene, "KRPC", "InvalidOperationException")
        if proc in ("VesselShape", "VesselState"):
            return enc_string(vessel_view_fixture(proc == "VesselShape"))
        if proc in ("VesselWire", "VesselWireState"):  # the wireframe (plugin 0.19.10.0): the Kerbal X fixture
            return enc_string(vessel_wire_fixture(proc == "VesselWire"))
        if proc in ("VesselModel", "VesselModelMesh", "VesselModelTexture"):  # 3D model: the synthetic Kerbal X
            model = vesselmodel.fixture()
            if proc == "VesselModel":
                return enc_string(model.manifest)
            key = read_string(args.get(0, b"\x00"))
            store = model.meshes if proc == "VesselModelMesh" else model.textures
            return enc_string(store.get(key, ""))  # the plugin answers "" for a key it does not hold
        if proc == "MapView":  # the fixture's game (read only); the HMI propagates it from its UT
            return enc_string(map_view_fixture(sim.map_fixture))
        if proc == "MapCamera":
            return enc_string(map_camera_report(sim.map_fixture))
        if proc == "RemoteKeys":
            return enc_string(sim.remote_report())
        if proc == "SceneSteps":
            return enc_enum(sim.remote["steps"])
        if proc == "Contracts":  # the fixture, with finish_contract()'s changes (read only)
            return enc_string(contracts_report(self.contracts_finished, self.contracts_ut_shift))
        if proc == "Descent":
            report = self.descent_report if self.descent_report is not None else sim.descent_report
            if callable(report):  # a live report (scenarios.descent_text)
                with sim.lock:
                    report = report()
            if report is None:
                raise RpcFailure("kspsim does not implement KSPHMIFlight.Descent")
            return enc_string(report)
        if proc == "TerrainTile":
            body = read_string(args.get(0, b"\x00"))
            level, x, y = (read_sint32(args.get(i, b"\x00")) for i in (1, 2, 3))
            if not terrain.valid(level, x, y):
                return enc_string("v1 none error=no%20such%20tile")
            self.terrain_tiles += 1
            return enc_string(terrain.synthetic_tile(body, level, x, y))
        if proc == "Throttle":
            with sim.lock:
                return enc_float(sim.vessel.controls.throttle)
        if proc == "MechJebRevision":
            return varint(sim.mechjeb.revision)
        if proc == "MechJebReport":
            return enc_string(sim.mechjeb.report())
        if proc == "MechJebSet":
            key, value = read_string(args.get(0, b"\x00")), read_string(args.get(1, b"\x00"))
            reply = sim.mechjeb.set(key, value)
            log.info("MechJebSet %s=%s: %s", key, value, reply)
            return enc_string(reply)
        if proc == "MechJebAction":
            action = read_string(args.get(0, b"\x00"))
            reply = sim.mechjeb.action(action)
            log.info("MechJebAction %s: %s", action, reply)
            return enc_string(reply)
        if proc == "ScansatRevision":
            return varint(sim.scansat.revision)
        if proc == "ScansatReport":
            return enc_string(sim.scansat.report())
        if proc == "ScansatSite":
            return enc_string(sim.scansat.site(read_double(args.get(0, b"\x00" * 8)), read_double(args.get(1, b"\x00" * 8))))
        if proc == "ScansatMap":
            return enc_string(sim.scansat.map(read_string(args.get(0, b"\x00"))))
        if proc == "ScansatMapPart":
            return enc_string(sim.scansat.map_part(read_string(args.get(0, b"\x00")), read_sint32(args.get(1, b"\x00"))))
        if proc == "ScansatAction":
            command = read_string(args.get(0, b"\x00"))
            reply = sim.scansat.action(command)
            log.info("ScansatAction %s: %s", command, reply)
            return enc_string(reply)
        values = [read_float(args.get(i, b"\x00" * 4)) for i in range(6)]
        if proc == "SetAxes":
            with sim.lock:
                sim.keyboard_axes = tuple(max(-1.0, min(1.0, v)) for v in values)
            return None
        if proc in ("SetThrottle", "NudgeThrottle"):
            base = 0.0 if proc == "SetThrottle" else sim.manual.throttle
            sim.set_manual(throttle=max(0.0, min(1.0, base + values[0])))
            return None
        raise RpcFailure("kspsim does not implement KSPHMIFlight.%s" % proc)

    def _ksphmi(self, proc: str, args: dict) -> bytes | None:
        """KSPSerialIO.Hmi's editor ship report. kRPC refuses an Editor-scene procedure in any other scene."""
        sim = self.sim
        if sim.scene not in KSPHMI_SCENES:
            raise RpcFailure("Procedure not available in game scene '%s'" % sim.scene, "KRPC", "InvalidOperationException")
        if proc == "Revision":
            return varint(sim.ship_revision)
        if proc == "ShipReport":
            return enc_string(sim.ship_report())
        if proc == "Press":
            button = read_string(args.get(0, b""))
            if button not in ("SAS", "RCS"):
                raise RpcFailure("button must be SAS or RCS, not '%s'" % button, "KRPC", "ArgumentException")
            sim.editor_press(button)
            return None
        raise RpcFailure("kspsim does not implement KSPHMI.%s" % proc)

    def _krpc(self, client: ClientConn, proc: str, args: dict) -> bytes | None:
        if proc == "GetServices":
            return services_message(bool(self.sim.ship)).SerializeToString()
        if proc == "GetStatus":
            return K.Status(version="kspsim", protocol_version=PROTOCOL_VERSION).SerializeToString()
        if proc == "GetClientName":
            return enc_string(client.name)
        if proc == "AddStream":
            call = K.ProcedureCall()
            call.ParseFromString(args.get(0, b""))
            first = self._result(client, call)  # a call that fails now fails at AddStream, as in kRPC
            if first.HasField("error"):
                raise RpcFailure(first.error.description, first.error.service, first.error.name)
            with self._lock:
                sid = self._next_stream
                self._next_stream += 1
            client.streams[sid] = [call, 0.0]
            return K.Stream(id=sid).SerializeToString()
        if proc == "RemoveStream":
            client.streams.pop(read_varint(args[0]), None)
            return None
        if proc == "SetStreamRate":
            sid = read_varint(args[0])
            if sid in client.streams:
                client.streams[sid][1] = struct.unpack("<f", args[1])[0]
            return None
        if proc == "StartStream":
            return None
        if proc == "get_Paused":
            return enc_bool(self.sim.paused)
        raise RpcFailure("kspsim does not implement KRPC.%s" % proc)

    def _vessel(self, args: dict, pos: int = 0) -> physics.Vessel:
        v = self.sim.vessel
        want = read_varint(args[pos]) if pos in args else 0
        if v is None or self.sim.scene != "flight" or want // 10 != self.sim.vessel_uid:
            raise RpcFailure("No such vessel %d" % want, "KRPC", "InvalidOperationException")
        return v

    def _node_orbit(self, proc: str, args: dict) -> bytes:
        """Node.orbit: the post-burn conic, as state vectors in Kerbin's non-rotating frame (any frame argument)."""
        sim = self.sim
        r = sim.reported()
        if not r['node_enabled']:
            raise RpcFailure('The maneuver node was removed', 'KRPC', 'InvalidOperationException')
        pos, vel = physics.maneuver_state(r)
        member = proc.partition('_')[2]
        if member in ('PositionAt', 'VelocityAt'):
            node_ut = sim.ut + r['node_time']
            pos, vel = physics.propagate3(pos, vel, struct.unpack('<d', args[1])[0] - node_ut)
            return enc_tuple(pos if member == 'PositionAt' else vel)
        ap, pe, e, a = physics.extremes(pos, vel)
        values = {'get_Periapsis': pe + physics.RADIUS, 'get_Apoapsis': ap + physics.RADIUS,
                  'get_PeriapsisAltitude': pe, 'get_ApoapsisAltitude': ap, 'get_Eccentricity': e,
                  'get_SemiMajorAxis': a}
        if member in values:
            return enc_double(values[member])
        if member == 'get_Body':
            return enc_object(BODY_KERBIN)
        raise RpcFailure("kspsim does not implement SpaceCenter.%s for a node orbit" % proc)

    def _path(self, orbit_id: int):
        """(t0, r, v) of the vessel's orbit or of the post-burn node orbit, in Kerbin's non-rotating frame."""
        sim = self.sim
        r = sim.reported()
        if orbit_id % 10000 == 6000 or orbit_id % 10000 == 7001 or orbit_id % 10000 == 8001:
            if not r['node_enabled']:
                raise RpcFailure('The maneuver node was removed', 'KRPC', 'InvalidOperationException')
            pos, vel = physics.maneuver_state(r)
            return sim.ut + r['node_time'], pos, vel
        return sim.ut, tuple(r['position_' + a] for a in 'xyz'), tuple(r['velocity_' + a] for a in 'xyz')

    def _events(self, orbit_id: int) -> dict:
        t0, r, v = self._path(orbit_id)
        key = (orbit_id % 2, t0, r, v)
        if getattr(self, '_events_key', None) != key:  # one search per tick and path, whatever the HMI asks
            self._events_key, self._events_value = key, path_events(t0, r, v)
        return self._events_value

    def _targets(self, proc: str, args: dict) -> bytes | None:
        """The Mun, closest approaches and Mun encounters; None when `proc` is not one of them."""
        sim = self.sim
        cls, _, member = proc.partition('_')
        first = read_varint(args[0]) if args.get(0) is not None else -1
        base = sim.vessel_uid * 10000
        vessel_orbit, node_orbit = sim.vessel_uid * 10 + 1, base + 6000
        if cls == 'CelestialBody' and member == 'get_Orbit':
            return enc_object(ORBIT_MUN) if first == BODY_MUN else NULL  # Kerbin orbits the Sun: not modelled
        if cls == 'CelestialBody' and first == BODY_MUN:
            values = {'get_Name': enc_string('Mun'), 'get_EquatorialRadius': enc_double(MUN_RADIUS),
                      'get_HasAtmosphere': enc_bool(False), 'get_AtmosphereDepth': enc_double(0),
                      'get_GravitationalParameter': enc_double(MUN_MU), 'get_SphereOfInfluence': enc_double(MUN_SOI)}
            if member in values:
                return values[member]
            if member != 'Position':
                raise RpcFailure('kspsim does not implement SpaceCenter.%s for the Mun' % proc)
            return None
        if cls == 'Orbit' and first == ORBIT_MUN:
            if member == 'get_Body':
                return enc_object(BODY_KERBIN)
            if member in ('PositionAt', 'VelocityAt'):
                state = mun_state(struct.unpack('<d', args[1])[0])
                return enc_tuple(state[0] if member == 'PositionAt' else state[1])
            raise RpcFailure('kspsim does not implement SpaceCenter.%s for the Mun' % proc)
        if cls == 'Orbit' and first in (base + 7000, base + 7001):  # the patch inside the Mun's sphere
            if member == 'get_Body':
                return enc_object(BODY_MUN)
            raise RpcFailure('kspsim does not implement SpaceCenter.%s for an encounter patch' % proc)
        if cls == 'Orbit' and first in (vessel_orbit, node_orbit):
            if member in ('get_TimeToSOIChange', 'get_NextOrbit'):
                soi = self._events(first).get('soi')
                if member == 'get_TimeToSOIChange':
                    return enc_double(soi - sim.ut if soi is not None else float('nan'))
                return enc_object(base + (7001 if first == node_orbit else 7000)) if soi is not None else NULL
            if member == 'NextClosestApproach':
                if read_varint(args[1]) != ORBIT_MUN:
                    raise RpcFailure('kspsim knows closest approaches to the Mun only', 'KRPC', 'ArgumentException')
                return enc_object(base + (8001 if first == node_orbit else 8000))
            if member in ('PositionAt', 'VelocityAt') and first == vessel_orbit:
                t0, r, v = self._path(first)
                state = physics.propagate3(r, v, struct.unpack('<d', args[1])[0] - t0)
                return enc_tuple(state[0] if member == 'PositionAt' else state[1])
            return None
        if cls == 'ClosestApproach' and first in (base + 8000, base + 8001):
            path = node_orbit if first == base + 8001 else vessel_orbit
            ut = self._events(path)['approach']
            if member == 'get_UT':
                return enc_double(ut)
            t0, r, v = self._path(path)
            vessel = physics.propagate3(r, v, ut - t0)[0]
            mun = mun_state(ut)[0]
            if member == 'Position':
                return enc_tuple(vessel)
            if member == 'TargetPosition':
                return enc_tuple(mun)
            if member == 'get_Distance':
                return enc_double(_distance(vessel, mun))
            raise RpcFailure('kspsim does not implement SpaceCenter.%s' % proc)
        return None

    def contract_count(self) -> int:
        return contracts_report(self.contracts_finished, self.contracts_ut_shift).count(" state=active")

    def _world(self, proc: str, args: dict):
        """SpaceCenter members that do not need the active vessel: UT, career values, the contract manager, the
        Tracking Station's fleet (synthetic vessels), the bodies and their satellites, warp, the camera, the kerbal
        on EVA. None when `proc` is not one of them."""
        sim = self.sim
        cls, _, member = proc.partition("_")
        first = read_varint(args[0]) if args.get(0) is not None and cls else -1
        if proc == "get_UT":
            return enc_double(sim.ut)
        if proc in ("get_Funds",):
            return enc_double(sim.career["funds"])
        if proc in ("get_Science", "get_Reputation"):
            return enc_float(sim.career[proc[4:].lower()])
        if proc == "get_ContractManager":
            return enc_object(CONTRACT_MANAGER)
        if proc == "ContractManager_get_ActiveContracts":
            return enc_list([CONTRACT_BASE + i for i in range(self.contract_count())])
        if proc == "get_Vessels":
            own = [sim.vessel_uid * 10] if sim.scene == "flight" else []
            return enc_list(own + [FLEET_BASE + 10 * i for i in range(len(sim.fleet))])
        if proc == "get_WarpMode":
            return enc_enum(0 if sim.rails_warp else 1 if sim.physics_warp else 2)
        if proc == "get_RailsWarpFactor":
            return enc_enum(sim.rails_warp)
        if proc == "get_PhysicsWarpFactor":
            return enc_enum(sim.physics_warp)
        if proc == "get_MaximumRailsWarpFactor":
            r = sim.reported() if sim.scene == "flight" else None
            in_air = r is not None and r["situation"] in ("flying", "sub_orbital") and r["altitude"] < physics.ATMOSPHERE
            return enc_enum(0 if in_air else len(RAILS_RATES) - 1)
        if proc in ("set_RailsWarpFactor", "set_PhysicsWarpFactor"):
            factor = read_sint32(args.get(0, b"\x00"))
            sim.set_time_warp(**{"rails" if "Rails" in proc else "physics": factor})
            return NULL
        if proc == "get_Camera":
            return enc_object(CAMERA)
        if cls == "Camera" and first == CAMERA:
            if member == "get_Mode":
                return enc_enum(sim.camera_mode)
            if member == "set_Mode":
                sim.camera_mode = max(0, min(len(CAMERA_MODES) - 1, read_sint32(args.get(1, b"\x00"))))
                log.info("camera %s", CAMERA_MODES[sim.camera_mode])
                return NULL
        if cls == "CrewMember":
            i = first - (sim.vessel_uid * 10000 + 9000)
            if not 0 <= i < len(sim.crew):
                raise RpcFailure("No such crew member", "KRPC", "InvalidOperationException")
            k = sim.crew[i]
            if member == "get_Name":
                return enc_string(k["name"])
            if member == "get_Trait":
                return enc_string(k["trait"])
            if member == "get_Experience":
                return enc_float(k["experience"])
        if cls == "CelestialBody" and member == "get_Satellites":
            return enc_list([BODY_MUN, BODY_MINMUS] if first == BODY_KERBIN else [])
        if cls == "CelestialBody" and member == "Position" and read_varint(args.get(1, b"\x00")) == FRAME_KERBIN_INERTIAL:
            return enc_tuple(moon_state(first, sim.ut)[0] if first in MOONS else (0.0, 0.0, 0.0))
        if cls == "CelestialBody" and first == BODY_MINMUS or cls == "Orbit" and first == ORBIT_MINMUS:
            return self._moon(BODY_MINMUS, cls, member, args)
        if cls == "CelestialBody" and first == BODY_KERBIN and member != "Position":
            values = {"get_Name": enc_string("Kerbin"), "get_EquatorialRadius": enc_double(physics.RADIUS),
                      "get_HasAtmosphere": enc_bool(True), "get_AtmosphereDepth": enc_double(physics.ATMOSPHERE),
                      "get_GravitationalParameter": enc_double(physics.MU), "get_ReferenceFrame": enc_object(FRAME_KERBIN),
                      "get_NonRotatingReferenceFrame": enc_object(FRAME_KERBIN_INERTIAL),
                      "get_SphereOfInfluence": enc_double(physics.SOI_RADIUS), "get_Orbit": NULL}
            if member in values:
                return values[member]
        if sim.scene != "flight" and cls == "CelestialBody" and first == BODY_MUN:
            return self._moon(BODY_MUN, cls, member, args)
        if sim.scene != "flight" and cls == "Orbit" and first == ORBIT_MUN:
            return self._moon(BODY_MUN, cls, member, args)
        if cls in ("Vessel", "Orbit") and FLEET_BASE <= first < FLEET_BASE + 10 * len(sim.fleet) + 10:
            return self._fleet(cls, member, first)
        if sim.scene == "flight" and sim.vessel is not None and cls == "Vessel" and first // 10 == sim.vessel_uid:
            if member == "get_Type":
                return enc_enum(VESSEL_TYPES.index(sim.vessel_type))
            if member == "get_Crew":
                return enc_list([sim.vessel_uid * 10000 + 9000 + i for i in range(len(sim.crew))])
            if member == "get_CrewCount":
                return enc_enum(len(sim.crew))
        return None

    def _moon(self, body: int, cls: str, member: str, args: dict):
        name, radius, mu, soi, orbit_radius, _, orbit = MOONS[body]
        if cls == "CelestialBody":
            values = {"get_Name": enc_string(name), "get_EquatorialRadius": enc_double(radius),
                      "get_HasAtmosphere": enc_bool(False), "get_AtmosphereDepth": enc_double(0),
                      "get_GravitationalParameter": enc_double(mu), "get_SphereOfInfluence": enc_double(soi),
                      "get_Orbit": enc_object(orbit)}
            if member in values:
                return values[member]
        else:
            if member == "get_Body":
                return enc_object(BODY_KERBIN)
            if member in ("PositionAt", "VelocityAt"):
                state = moon_state(body, struct.unpack("<d", args[1])[0])
                return enc_tuple(state[0] if member == "PositionAt" else state[1])
            alt = orbit_radius - physics.RADIUS
            values = {"get_ApoapsisAltitude": alt, "get_PeriapsisAltitude": alt, "get_Eccentricity": 0.0,
                      "get_SemiMajorAxis": orbit_radius, "get_Inclination": 0.0,
                      "get_Period": 2 * math.pi * math.sqrt(orbit_radius ** 3 / physics.MU)}
            if member in values:
                return enc_double(values[member])
        raise RpcFailure("kspsim does not implement SpaceCenter.%s_%s for %s" % (cls, member, name))

    def _fleet(self, cls: str, member: str, ident: int):
        """The Tracking Station's other vessels (scenarios.FLEET): name, type, situation, crew, an orbit."""
        sim = self.sim
        i, is_orbit = divmod(ident - FLEET_BASE, 10)
        if i >= len(sim.fleet) or is_orbit > 1 or (cls == "Orbit") != bool(is_orbit):
            raise RpcFailure("No such vessel %d" % ident, "KRPC", "InvalidOperationException")
        v = sim.fleet[i]
        if cls == "Vessel":
            if member == "get_Name":
                return enc_string(v["name"])
            if member == "get_Type":
                return enc_enum(VESSEL_TYPES.index(v["type"]))
            if member == "get_Situation":
                return enc_enum(SITUATIONS.index(v["situation"]))
            if member == "get_CrewCount":
                return enc_enum(v.get("crew", 0))
            if member == "get_Orbit":
                return enc_object(ident + 1)
        else:
            if member == "get_Body":
                return enc_object({"Kerbin": BODY_KERBIN, "Mun": BODY_MUN, "Minmus": BODY_MINMUS}[v.get("body", "Kerbin")])
            if member in ("get_ApoapsisAltitude", "get_PeriapsisAltitude"):
                return enc_double(v["ap" if "Apo" in member else "pe"])
        raise RpcFailure("kspsim does not implement SpaceCenter.%s_%s for a fleet vessel" % (cls, member))

    def _cockpit(self, proc: str, args: dict):
        """The HMI cockpit panel's procedures: Parts lists of the fitted systems, parachutes, the next stage's
        parts, Control properties without a board bit, action group levels, speed mode and the warp rate. Returns
        None when `proc` is not one of them, NULL for a procedure without a value."""
        sim = self.sim
        uid = sim.vessel_uid
        cls, _, member = proc.partition("_")
        if proc == 'get_WarpRate':
            return enc_float(float(sim.warp))
        if cls == 'Parts' and member.startswith('get_') and member[4:] in sim.fitted:
            return enc_list([uid * 10000 + 7100 + i for i in range(1 if sim.fitted[member[4:]] else 0)])
        if proc == 'Parts_get_Parachutes':
            return enc_list([uid * 10000 + 7000 + i for i in range(len(sim.chutes))])
        if cls == 'Parachute':
            ident = read_varint(args[0]) - uid * 10000 - 7000
            if not 0 <= ident < len(sim.chutes):
                raise RpcFailure('Parachute belongs to a previous vessel')
            if member == 'get_State':
                return enc_enum(sim.chutes[ident])
            if member == 'get_SafeState':  # KSP's rule of thumb: slow enough in an atmosphere
                r = sim.reported()
                if r['altitude'] > 70000:
                    return enc_enum(2)
                return enc_enum(0 if r['surface_speed'] < 250 else 1 if r['surface_speed'] < 500 else 2)
            if member == 'Cut':
                if sim.chutes[ident] in (2, 3):
                    sim.chutes[ident] = 4
                return NULL
            if member == 'Deploy':
                sim.chutes[ident] = max(sim.chutes[ident], 2)
                return NULL
        if cls == 'Part' and member in ('get_Stage', 'get_Title'):
            ident = read_varint(args[0]) - uid * 10000 - 5000
            per = max(1, int(sim.reported()['stage_parts']))
            if not 0 <= ident < 10000:
                raise RpcFailure('Part belongs to a previous vessel')
            return enc_enum(ident // per) if member == 'get_Stage' else enc_string("Simulated part %d" % ident)
        if cls == 'Control':
            if member.startswith(('get_', 'set_')) and member[4:] in sim.panel:
                if member.startswith('get_'):
                    return enc_bool(sim.panel[member[4:]])
                sim.panel[member[4:]] = bool(read_varint(args.get(1, b'\x00')))
                return NULL
            if member == 'get_Parachutes':
                return enc_bool(bool(sim.chutes) and all(s in (2, 3) for s in sim.chutes))
            if member == 'set_Parachutes':  # kRPC cannot set it back to false
                sim.chutes = [max(s, 2) if s < 2 else s for s in sim.chutes]
                return NULL
            if member in ('GetActionGroup', 'SetActionGroup'):
                n = read_varint(args.get(1, b'\x00')) or 10
                if member == 'GetActionGroup':
                    return enc_bool(bool(sim.game_groups >> n & 1))
                sim.set_game_group(n, bool(read_varint(args.get(2, b'\x00'))))
                return NULL
            if member == 'set_SpeedMode':
                value = read_varint(args.get(1, b'\x00'))
                sim.speed_mode_set = (value >> 1) ^ -(value & 1)  # zigzag sint32
                return NULL
            if member == 'get_SpeedMode' and sim.speed_mode_set is not None:
                return enc_enum(sim.speed_mode_set)
        return None

    def _docking(self, proc: str, args: dict):
        """The HMI DOCKING scene's procedures while `sim.docking_since` is set (kspsim --docking): one own port (the
        "control from here" part) and a targeted port on "Demo Station" approaching as tools/kspsim/docking.py says,
        in the own port's frame. Without it the vessel has no docking port (the scene says NO TARGET, or names the
        Mun when the window targets it). Returns None when `proc` is not one of them, NULL for a null object."""
        sim = self.sim
        base = sim.vessel_uid * 10000 + 9000
        first = read_varint(args[0]) if args.get(0) is not None else -1
        if proc == 'Vessel_get_ReferenceFrame' and first // 10 == sim.vessel_uid:
            return enc_object(base + 4)
        if sim.docking_since is None:
            if proc == 'Parts_get_Controlling':
                return enc_object(sim.vessel_uid * 10000 + 5000)  # the first simulated part: not a port
            if proc == 'Parts_get_DockingPorts':
                return enc_list([])
            if proc == 'Part_get_DockingPort':
                return NULL
            return None
        own_port, own_part, own_frame = base + 1, base + 2, base + 3
        target_port, target_part, target_frame, station = base + 11, base + 12, base + 13, base + 20
        state = docking.approach(sim.ut - sim.docking_since)
        cls, _, member = proc.partition('_')
        if proc == 'get_TargetDockingPort':
            return NULL if state['docked'] else enc_object(target_port)
        if proc in ('get_TargetBody', 'get_TargetVessel'):
            return NULL
        if proc == 'Parts_get_Controlling':
            return enc_object(own_part)
        if proc == 'Parts_get_DockingPorts':
            return enc_list([own_port])
        if proc == 'TransformDirection' and read_varint(args[1]) == target_frame:
            return enc_tuple(state.get('bottom', (0.0, 0.0, 1.0)))
        if cls == 'Part' and first in (own_part, target_part):
            if member == 'get_Title':
                return enc_string(docking.PORT_TITLE)
            if member == 'get_DockingPort':
                return enc_object(own_port if first == own_part else target_port)
            if member == 'get_Vessel':
                return enc_object(sim.vessel_uid * 10 if first == own_part else station)
            if member == 'Velocity':
                return enc_tuple(state.get('velocity', (0.0, 0.0, 0.0)))
        if cls == 'Vessel' and first == station and member == 'get_Name':
            return enc_string(docking.STATION)
        if cls == 'DockingPort' and first in (own_port, target_port):
            if member == 'get_Part':
                return enc_object(own_part if first == own_port else target_part)
            if member == 'get_State':
                return enc_enum(1 if state['docked'] else 0)
            if member == 'get_DockedPart':
                return enc_object(target_part) if state['docked'] and first == own_port else NULL
            if member == 'get_ReferenceFrame':
                return enc_object(own_frame if first == own_port else target_frame)
            if first == target_port and member in ('Position', 'Direction'):
                if state['docked']:
                    raise RpcFailure('The docking port was docked', 'KRPC', 'InvalidOperationException')
                # In any other frame (the NavBall's surface frame) the own frame's vector stands in.
                return enc_tuple(state['position'] if member == 'Position' else state['facing'])
        return None

    @staticmethod
    def _stage(r: dict, number: int) -> dict:
        """A stage's KSP delta-v readout (Stage TWR, burn time, masses, thrust, Isp): the current stage from the
        flight model, the ones below it full."""
        current = number == int(r['stage_number'])
        dv = r['stage_delta_v'] if current else physics.MAX_ACCEL * physics.BURN_TIME
        isp = r['specific_impulse'] or 300.0
        thrust = r['available_thrust'] if current else 160000.0
        start = r['mass'] if current else 10000.0
        end = start / math.exp(dv / (isp * 9.80665)) if isp > 0 else start
        burn = (start - end) * isp * 9.80665 / thrust if thrust > 0 else 0.0
        return {'TWR': thrust / (start * 9.80665) if start > 0 else 0.0, 'BurnTime': burn, 'StartMass': start,
                'EndMass': end, 'Thrust': thrust, 'SpecificImpulse': isp, 'DryMass': end}

    def _space_center(self, proc: str, args: dict) -> bytes | None:
        sim = self.sim
        if proc == "get_ActiveVessel":  # real kRPC 0.7: null outside flight (seen at the Space Center), not an error
            return enc_object(sim.vessel_uid * 10) if sim.scene == "flight" else None
        world = self._world(proc, args)  # the clock, career, fleet and bodies: every scene, as in kRPC
        if world is not None:
            return None if world is NULL else world
        if sim.scene != "flight":
            raise RpcFailure("Procedure not available in game scene '%s'" % "SpaceCenter")
        dock = self._docking(proc, args)
        if dock is not None:
            return None if dock is NULL else dock
        if proc in ('get_TargetVessel', 'get_TargetDockingPort'):
            return None
        if proc == 'get_TargetBody':
            return enc_object(BODY_MUN) if sim.reported()['target_enabled'] else None
        if proc == 'TransformDirection':
            r = sim.reported()
            frame = read_varint(args[1]) % 10
            mode = {6: 'orbital_speed', 7: 'surface_speed'}.get(frame)
            speed = r[mode] if mode else math.sqrt(sum(r['relative_' + a] ** 2 for a in ('up', 'north', 'east')))
            vertical = r['vertical_speed'] if mode else r['relative_up']
            pro = (vertical, 0, math.sqrt(max(0, speed * speed - vertical * vertical))) if mode else tuple(r['relative_' + a] for a in ('up', 'north', 'east'))
            length = math.sqrt(sum(x*x for x in pro)) or 1
            pro = tuple(x / length for x in pro)
            # A planar orbit has northward anti-normal; radial is perpendicular to velocity.
            horizontal = math.hypot(pro[1], pro[2])
            normal = (0, -pro[2] / horizontal, pro[1] / horizontal) if horizontal > 1e-8 else (0, -1, 0)
            radial = (pro[1]*normal[2] - pro[2]*normal[1], pro[2]*normal[0] - pro[0]*normal[2],
                      pro[0]*normal[1] - pro[1]*normal[0])
            value = K.Tuple()
            value.ParseFromString(args[0])
            x, y, z = (struct.unpack('<d', item)[0] for item in value.items)
            return enc_tuple(tuple(-x * radial[i] + y * pro[i] + z * normal[i] for i in range(3)))

        cockpit = self._cockpit(proc, args)
        if cockpit is not None:
            return None if cockpit is NULL else cockpit
        if proc.startswith(('Resources_', 'Stage_', 'Parts_')):
            ident = read_varint(args[0])
            if ident // 10000 != sim.vessel_uid:
                raise RpcFailure('Resource/stage object belongs to a previous vessel')
            r = sim.reported()
            if proc == 'Parts_get_All':
                count = max(0, min(100, int(r['stage_parts']))) * (max(0, int(r['stage_number'])) + 1)
                return enc_list([sim.vessel_uid * 10000 + 5000 + i for i in range(count)])
            if proc == 'Resources_get_Names':  # the HMI lists every resource the vessel holds (a87412f)
                return K.List(items=[enc_string(n) for n in ('ElectricCharge', 'LiquidFuel', 'Oxidizer', 'MonoPropellant',
                                                               'SolidFuel', 'XenonGas')]).SerializeToString()
            if proc.startswith('Resources_'):
                data = args[1]
                length = read_varint(data)
                offset = len(varint(length))
                name = data[offset:offset + length].decode('utf-8')
                fields = {'ElectricCharge': ('electric_charge', 'electric_capacity'),
                          'LiquidFuel': ('liquid_fuel', 'liquid_capacity'), 'Oxidizer': ('oxidizer', 'oxidizer_capacity'),
                          'MonoPropellant': ('monopropellant', 'monoprop_capacity'),
                          'SolidFuel': ('solid_fuel', 'solid_capacity'), 'XenonGas': ('xenon_gas', 'xenon_capacity')}
                if proc in ('Resources_Amount', 'Resources_Max'):
                    field = fields.get(name)
                    return enc_float(r[field[0 if proc == 'Resources_Amount' else 1]]) if field else enc_float(0)
            else:
                number = ident % 10000 - 2000
                if proc == 'Stage_get_Number':
                    return enc_enum(number)
                if proc == 'Stage_get_DeltaV':
                    return enc_float(r['stage_delta_v'] if number == int(r['stage_number']) else physics.MAX_ACCEL * physics.BURN_TIME)
                if proc == 'Stage_get_Parts':
                    count = max(0, min(100, int(r['stage_parts'])))
                    return enc_list([sim.vessel_uid * 10000 + 3000 + number * 100 + i for i in range(count)])
                stage = self._stage(r, number)
                member = proc[len('Stage_get_'):]
                if member in stage:
                    return enc_float(stage[member])

        extra = self._targets(proc, args)
        if extra is not None:
            return None if extra is NULL else extra
        if proc.startswith('Orbit_') and args.get(0) is not None and read_varint(args[0]) == sim.vessel_uid * 10000 + 6000:
            return self._node_orbit(proc, args)

        cls, _, member = proc.partition("_")
        if cls in ("Vessel", "Orbit", "Flight", "Control", "Node"):
            self._vessel(args)  # a stale object id fails as in kRPC
            r = sim.reported()  # the flight model's values, or the ones typed in manual mode
        if cls == "Vessel":
            if member == "get_Name":
                return enc_string(r["name"])
            if member == "get_Orbit":
                return enc_object(sim.vessel_uid * 10 + 1)
            if member == "get_Situation":
                return enc_enum(SITUATIONS.index(r["situation"]))
            if member == "Flight":
                frame = read_varint(args.get(1, b'\x00'))
                offset = {5: 3, 6: 6, 7: 7, 8: 8}.get(frame % 10, 2)
                return enc_object(sim.vessel_uid * 10 + offset)
            if member == 'get_Control':
                return enc_object(sim.vessel_uid * 10 + 4)
            if member in ('Position', 'Velocity'):
                prefix = member.lower()
                return enc_tuple(tuple(r[prefix + '_' + axis] for axis in ('x', 'y', 'z')))
            if member == 'get_Resources':
                return enc_object(sim.vessel_uid * 10000 + 1000)
            if member == 'get_Parts':
                return enc_object(sim.vessel_uid * 10000 + 4000)
            if member == 'get_Stages':
                current = max(0, min(20, int(r['stage_number'])))
                return enc_list([sim.vessel_uid * 10000 + 2000 + number for number in range(current + 1)])
            frames = {'get_SurfaceReferenceFrame': 5, 'get_OrbitSpeedReferenceFrame': 6,
                      'get_SurfaceSpeedReferenceFrame': 7, 'get_TargetSpeedReferenceFrame': 8}
            if member in frames:
                return enc_object(sim.vessel_uid * 10 + frames[member])
            values = {'get_Mass': r['mass'], 'get_AvailableThrust': r['available_thrust'], 'get_SpecificImpulse': r['specific_impulse']}
            if member in values:
                return enc_float(values[member])
        elif cls == 'Control':
            if member == 'get_CurrentStage':
                return enc_enum(int(r['stage_number']))
            if member == 'get_Nodes':
                return enc_list([sim.vessel_uid * 10 + 9] if r['node_enabled'] else [])
            if member == 'get_SpeedMode':
                return enc_enum(int(r['speed_mode']))
            if member == 'get_SASMode':
                return enc_enum((0, 2, 3, 4, 5, 7, 6, 8, 9, 1)[sim.sas_mode - 1])
            if member in ('set_SAS', 'set_RCS', 'set_Gear', 'set_Lights', 'set_Brakes', 'set_Abort'):  # HMI keys
                sim.set_game(**{member[4:].lower(): bool(read_varint(args.get(1, b'\x00')))})
                return None
            if member in ('get_Gear', 'get_Lights', 'get_Brakes', 'get_Abort'):
                return enc_bool(sim.game[member[4:].lower()])
            if member == 'ActivateNextStage':  # the HMI's STAGE (ksptui :stage): the window's stage key, a short press
                sim.set_manual(stage=True)
                threading.Timer(0.3, lambda: sim.set_manual(stage=False)).start()
                log.info("stage (kRPC ActivateNextStage)")
                return enc_list([])
            if member == 'ToggleActionGroup':  # kRPC group 0-9, 0 = custom group 10
                n = read_varint(args.get(1, b'\x00')) or 10
                sim.set_game_group(n, not (sim.game_groups >> n & 1))
                return None
            if member == 'set_SASMode':
                value = read_varint(args.get(1, b'\x00'))
                sim.sas_mode = SAS_MODE_KRPC.index((value >> 1) ^ -(value & 1)) + 1  # zigzag sint32
                return None
            if member in ('get_SAS', 'get_RCS'):
                return enc_bool(bool(r['action_groups'] & (1 if member == 'get_SAS' else 2)))
            if member == 'get_Throttle':
                return enc_float(sim.vessel.controls.throttle)
        elif cls == 'Node':
            values = {'get_RemainingDeltaV': r['node_remaining'], 'get_DeltaV': r['node_dv'], 'get_TimeTo': r['node_time']}
            if member in values:
                return enc_double(values[member])
            if member == 'BurnVector':
                return enc_tuple(tuple(r['burn_' + a] for a in ('up', 'north', 'east')))
            # The node's own delta-v (prograde only: the model is planar) and the orbit it results in
            if member == 'get_UT':
                return enc_double(sim.ut + r['node_time'])
            if member in ('get_Prograde', 'get_Normal', 'get_Radial'):
                return enc_double(r['node_' + member[4:].lower()])
            if member == 'get_Orbit':
                if not r['node_enabled']:
                    raise RpcFailure('No such node', 'KRPC', 'InvalidOperationException')
                return enc_object(sim.vessel_uid * 10000 + 6000)
        elif cls == "Orbit":
            values = {
                "get_ApoapsisAltitude": r["apoapsis"], "get_PeriapsisAltitude": r["periapsis"],
                "get_TimeToApoapsis": r["time_to_apoapsis"], "get_TimeToPeriapsis": r["time_to_periapsis"],
                "get_Inclination": math.radians(r["inclination"]), "get_Eccentricity": r["eccentricity"],
                "get_Period": r["period"], "get_SemiMajorAxis": r["semi_major_axis"],
                "get_TrueAnomaly": r["true_anomaly"], "get_Speed": r["orbital_speed"],
                "get_Radius": r["altitude"] + physics.RADIUS,
            }
            if member in values:
                return enc_double(values[member])
            if member == "get_Body":
                return enc_object(BODY_KERBIN)
        elif cls == "Flight":
            if member in ('get_Pitch', 'get_Heading', 'get_Roll'):
                return enc_float(r[member[4:].lower()])
            if member == 'get_Rotation':
                return enc_tuple(physics.attitude_rotation(r['pitch'], r['heading'], r['roll']))
            values = {"get_MeanAltitude": r["altitude"], "get_SurfaceAltitude": max(r["altitude"], 0.0),
                      "get_Speed": r["surface_speed"], "get_VerticalSpeed": r["vertical_speed"],
                      "get_GForce": r["g_force"]}
            if member in values:
                if member == 'get_Speed':
                    frame = read_varint(args[0]) % 10
                    if frame == 6:
                        return enc_double(r['orbital_speed'])
                    if frame == 8:
                        return enc_double(math.sqrt(sum(r['relative_' + a] ** 2 for a in ('up', 'north', 'east'))))
                if member == 'get_GForce':
                    return enc_float(values[member])
                return enc_double(values[member])
        elif cls == "CelestialBody":
            if member == 'Position':
                r = sim.reported()
                return enc_tuple(tuple(r['target_' + a] for a in ('up', 'north', 'east')))
            values = {"get_Name": enc_string("Kerbin"), "get_EquatorialRadius": enc_double(physics.RADIUS),
                      "get_HasAtmosphere": enc_bool(True), "get_AtmosphereDepth": enc_double(physics.ATMOSPHERE),
                      "get_GravitationalParameter": enc_double(physics.MU),
                      "get_ReferenceFrame": enc_object(FRAME_KERBIN)}
            values['get_NonRotatingReferenceFrame'] = enc_object(3)
            values['get_SphereOfInfluence'] = enc_double(physics.SOI_RADIUS)
            if member in values:
                return values[member]
        raise RpcFailure("kspsim does not implement SpaceCenter.%s" % proc)
