"""A simulated SCANsat behind KSPHMIFlight.Scansat* (KSPSerialIO.Hmi.dll's ScansatBridge, docs/hmi.rst "SCANSAT
scene"): report format v1 from the shared fixture hmi-cpp/tests/data/scansat_report_v1.txt, a synthetic site
readout, maps drawn as SCANsat frames them (its projections and centerAround) from made-up terrain, served in
GameArtPart-sized parts, and the plugin's target actions. Never game data. Thread safe: kRPC connections call it from
their own threads, and each map is drawn on a worker thread while ScansatMap answers "v1 pending", as the plugin
does while SCANsat draws over several frames."""
from __future__ import annotations

import math
import os
import re
import threading
import urllib.parse

from .bodies import _part, fnv1a, png

FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "hmi-cpp", "tests", "data",
                       "scansat_report_v1.txt")

MAP_TYPES = ("altimetry", "slope", "biome", "visual")
PROJECTIONS = ("rect", "kavrayskiy", "polar")
MAX_SIDE = 1440
MAPS_KEPT = 4
# SCANsat's default terrain palette (the fixture's legend) and the fixture's range.
PALETTE = (0x35063e, 0x0485d1, 0x4b5d16, 0xffff14, 0xe50000, 0xc20078, 0xffffff)
LOW, HIGH, CLAMP = -1500.0, 6500.0, 0.0
# Longitudes no scanner has passed over yet (grey on the maps, uncovered at a site).
MISSED = ((30.0, 42.0), (-130.0, -118.0))


def _num(v: float, digits: int) -> str:
    """ScansatFormat.N: invariant, at most `digits` decimals, never "-0"."""
    s = ("%.*f" % (digits, round(v, digits) + 0.0)).rstrip("0").rstrip(".")
    return "0" if s in ("-0", "", "-") else s


def height(lat: float, lon: float) -> float:
    """Made-up terrain in metres (smooth continents, a few ranges)."""
    a, o = math.radians(lat), math.radians(lon)
    z = 2600 * math.sin(2.1 * o + 0.7) * math.cos(1.7 * a) + 1400 * math.sin(3.3 * a + 1.1 * o)
    z += 700 * math.sin(7.0 * o - 2.0 * a) * math.cos(5.0 * a) + 300 * math.sin(17.0 * o + 11.0 * a)
    return z + 300


def covered(lat: float, lon: float) -> bool:
    lon = (lon + 180) % 360 - 180
    return abs(lat) <= 86 and not any(lo <= lon <= hi for lo, hi in MISSED)


def biome(z: float) -> str:
    return ("Deep Water" if z <= -600 else "Water" if z <= 0 else "Shores" if z <= 120 else "Grasslands" if z <= 900
            else "Highlands" if z <= 1800 else "Mountains" if z <= 3000 else "Ice Caps")


def _lerp(a: int, b: int, t: float) -> int:
    return sum(int(round(((a >> s) & 255) + (((b >> s) & 255) - ((a >> s) & 255)) * t)) << s for s in (16, 8, 0))


def terrain_colour(z: float) -> int:
    if z <= CLAMP:
        return _lerp(PALETTE[0], PALETTE[1], min(1.0, max(0.0, (z - LOW) / (CLAMP - LOW))))
    v = min(1.0, max(0.0, (z - CLAMP) / (HIGH - CLAMP))) * (len(PALETTE) - 3)
    i = min(int(v), len(PALETTE) - 4)
    return _lerp(PALETTE[2 + i], PALETTE[3 + i], v - i)


def _grey(c: int) -> int:
    g = int(0.299 * (c >> 16 & 255) + 0.587 * (c >> 8 & 255) + 0.114 * (c & 255))
    return g << 16 | g << 8 | g


def unproject(projection: str, x: float, y: float) -> tuple[float, float] | None:
    """SCANsat's inverse projections (hmi-cpp/src/scansat.cpp), plain degrees in, (lat, lon) out; None off the shape."""
    if projection == "rect":
        return (y, (x + 180) % 360 - 180) if -90 <= y <= 90 else None
    if projection == "kavrayskiy":
        if not -90 <= y <= 90:
            return None
        la = math.radians(y)
        root = math.sqrt(math.pi ** 2 / 3 - la * la)
        if abs(x) > math.degrees(1.5 * root) + 1e-9:
            return None
        return y, math.degrees(math.radians(x) / root * 2 * math.pi / 3)
    lo, la, lat0 = math.radians(x), math.radians(y), math.pi / 2
    if lo < 0:
        lo, lat0 = lo + math.pi / 2, -math.pi / 2
    else:
        lo -= math.pi / 2
    lo, la = lo / 1.3, la / 1.3
    p = math.hypot(lo, la)
    if p > 1:
        return None
    if p < 1e-12:
        return math.degrees(lat0), 0.0
    c = math.asin(p)
    lon = math.atan2(lo * math.sin(c), p * math.cos(lat0) * math.cos(c) - la * math.sin(lat0) * math.sin(c))
    lat = math.asin(math.cos(c) * math.sin(lat0) + la * math.sin(c) * math.cos(lat0) / p)
    return math.degrees(lat), (math.degrees(lon) + 180) % 360 - 180


def parse_request(text: str) -> tuple[dict | None, str]:
    """ScansatFormat.ParseRequest: the request's values and its cache key, or None and why."""
    req = {"body": "", "type": 0, "projection": 0, "width": 720, "height": 360, "color": True, "resource": "",
           "lat": 0.0, "lon": 0.0, "zoom": 1.0}
    for word in text.split():
        key, eq, value = word.partition("=")
        if not eq:
            continue
        value = urllib.parse.unquote(value)
        try:
            if key == "body":
                req["body"] = value
            elif key == "type":
                req["type"] = MAP_TYPES.index(value)
            elif key == "projection":
                req["projection"] = PROJECTIONS.index(value)
            elif key in ("width", "height"):
                req[key] = int(value)
            elif key == "color":
                req["color"] = value != "0"
            elif key == "resource":
                req["resource"] = "" if value == "-" else value
            elif key in ("lat", "lon", "zoom"):
                req[key] = float(value)
        except ValueError:
            return None, "bad " + key
    if not req["body"]:
        return None, "no body"
    if not (16 <= req["width"] <= MAX_SIDE and 16 <= req["height"] <= MAX_SIDE):
        return None, "bad size"
    if not (math.isfinite(req["lat"]) and abs(req["lat"]) <= 90 and math.isfinite(req["lon"])):
        return None, "bad position"
    if not (math.isfinite(req["zoom"]) and 1 <= req["zoom"] <= 1000):
        return None, "bad zoom"
    req["lon"] = (req["lon"] + 180) % 360 - 180
    q = urllib.parse.quote
    key = ("body=%s type=%s projection=%s width=%d height=%d color=%d resource=%s lat=%s lon=%s zoom=%s" %
           (q(req["body"], safe="._~-"), MAP_TYPES[req["type"]], PROJECTIONS[req["projection"]], req["width"],
            req["height"], 1 if req["color"] else 0, q(req["resource"], safe="._~-"), _num(req["lat"], 3),
            _num(req["lon"], 3), _num(req["zoom"], 2)))
    return req, key


def draw(req: dict) -> tuple[bytes, dict]:
    """The map's PNG and its framing (SCANmap.setSize, MapScale *= zoom, centerAround), drawn from made-up terrain."""
    w, h = req["width"], req["height"]
    projection = PROJECTIONS[req["projection"]]
    scale = w / 360.0 * max(1.0, req["zoom"])
    lon_offset = 180 + req["lon"] - (w / scale) / 2
    lat_offset = 90 + (req["lat"] if req["zoom"] > 1 else 0.0) - (h / scale) / 2
    kind = MAP_TYPES[req["type"]]
    pixels = bytearray(w * h * 3)
    for row in range(h):
        y = (h - 0.5 - row) / scale - 90 + lat_offset
        for col in range(w):
            x = (col + 0.5) / scale - 180 + lon_offset
            point = unproject(projection, x, y)
            if point is None:
                c = 0x000000
            else:
                lat, lon = point
                if not covered(lat, lon):
                    c = 0x808080
                else:
                    z = height(lat, lon)
                    if kind == "altimetry":
                        c = terrain_colour(z)
                    elif kind == "slope":
                        g = min(1.0, abs(height(lat, lon + 0.2) - z) / 140.0)
                        c = _lerp(0x002000, 0xd0d000, g)
                    elif kind == "biome":
                        c = (0x1e3c78, 0x2c5aa0, 0xd8c890, 0x5a9a3c, 0x7a6a3a, 0x8c8c8c, 0xf0f0f0)[
                            ("Deep Water", "Water", "Shores", "Grasslands", "Highlands", "Mountains",
                             "Ice Caps").index(biome(z))]
                    else:
                        c = _lerp(terrain_colour(z), 0x606060, 0.35)
                    if req["resource"] and math.sin(math.radians(lat * 6)) * math.cos(math.radians(lon * 4)) > 0.55:
                        c = _lerp(c, 0xff00ff, 0.45)
                    if not req["color"]:
                        c = _grey(c)
                near = 1.0 / scale
                if (min(lat % 30, 30 - lat % 30) < near or min(lon % 30, 30 - lon % 30) < near) and (row + col) % 4 < 2:
                    c = _lerp(c, 0x000000, 0.5)  # SCANsat's dotted grid
            i = (row * w + col) * 3
            pixels[i], pixels[i + 1], pixels[i + 2] = c >> 16 & 255, c >> 8 & 255, c & 255
    return png(bytes(pixels), w, h, 3), {"projection": projection, "scale": scale, "lon_offset": lon_offset,
                                         "lat_offset": lat_offset}


class ScansatSim:
    def __init__(self, missing: bool = False):
        with open(FIXTURE, encoding="utf-8") as f:
            self._fixture = f.read().replace("\r\n", "\n")
        self._lock = threading.Lock()
        self.missing = missing  # kspsim --no-scansat: "v1 scansat state=missing", the HMI hides the tab
        self.target_enabled = True  # the plugin's HmiScansatTarget (0 answers "off")
        self._target: tuple[float, float] | None = None
        self._target_changed = False
        self.revision = 7
        self._maps: list[dict] = []  # newest first: key, hash, png, reply
        self._drawing: dict[str, threading.Thread] = {}
        self.maps_drawn = 0

    # ------------------------------------------------------------------ report
    def report(self) -> str:
        with self._lock:
            if self.missing:
                return "v1 scansat state=missing\n"
            if not self._target_changed:
                return self._fixture
            lines = [line for line in self._fixture.splitlines() if not (line.startswith("waypoint ") and
                                                                         line.endswith(" target=1"))]
            if self._target:
                at = next((i for i, line in enumerate(lines) if line.startswith("waypoint ")), len(lines))
                lines.insert(at, "waypoint name=HMI%%20target lat=%s lon=%s target=1" %
                             (_num(self._target[0], 4), _num(self._target[1], 4)))
            return "\n".join(lines) + "\n"

    # ------------------------------------------------------------------ site
    def site(self, lat: float, lon: float) -> str:
        lon = (lon + 180) % 360 - 180
        text = "v1 site lat=%s lon=%s" % (_num(lat, 4), _num(lon, 4))
        if self.missing or not covered(lat, lon):
            return text + " covered=-"
        z = height(lat, lon)
        slope = math.degrees(math.atan(math.hypot(height(lat, lon + 0.01) - z, height(lat + 0.01, lon) - z) / 125.0))
        ore = max(0.0, 5 * math.sin(math.radians(lat * 6)) * math.cos(math.radians(lon * 4)))
        return text + " covered=alt_lo,alt_hi,visual_lo,biome,resource_lo elevation=%s slope=%s biome=%s resource=Ore:%s" % (
            _num(max(0.0, z), 0), _num(slope, 1), urllib.parse.quote(biome(z), safe="._~-"), _num(ore, 2))

    # ------------------------------------------------------------------ maps
    def map(self, request: str) -> str:
        if self.missing:
            return "v1 none reason=SCANsat%20not%20installed"
        req, key = parse_request(request)
        if req is None:
            return "v1 none reason=" + urllib.parse.quote(key, safe="._~-")
        with self._lock:
            for entry in self._maps:
                if entry["key"] == key:
                    return entry["reply"]
            if key not in self._drawing:
                worker = threading.Thread(target=self._draw, args=(req, key), daemon=True, name="scansat-map")
                self._drawing[key] = worker
                worker.start()
        return "v1 pending progress=0.5"

    def _draw(self, req: dict, key: str) -> None:
        data, framing = draw(req)
        hash_ = fnv1a(data)
        reply = ("v1 map hash=%s width=%d height=%d bytes=%d projection=%s scale=%s lon_offset=%s lat_offset=%s" %
                 (hash_, req["width"], req["height"], len(data), framing["projection"], _num(framing["scale"], 6),
                  _num(framing["lon_offset"], 6), _num(framing["lat_offset"], 6)))
        with self._lock:
            self._maps.insert(0, {"key": key, "hash": hash_, "png": data, "reply": reply})
            del self._maps[MAPS_KEPT:]
            self._drawing.pop(key, None)
            self.maps_drawn += 1

    def wait_drawn(self, timeout: float = 30.0) -> None:
        """Tests: until no map is being drawn."""
        with self._lock:
            workers = list(self._drawing.values())
        for worker in workers:
            worker.join(timeout)

    def map_part(self, hash_: str, offset: int) -> str:
        with self._lock:
            data = next((e["png"] for e in self._maps if e["hash"] == hash_), None)
        return "" if data is None else _part("v1", data, hash_, offset)

    # ------------------------------------------------------------------ actions
    def action(self, command: str) -> str:
        if self.missing:
            return "unavailable"
        if not self.target_enabled:
            return "off"
        if command == "target.clear":
            with self._lock:
                self._target, self._target_changed = None, True
                self.revision += 1
            return "ok"
        m = re.fullmatch(r"target\.set (\S+) (\S+)", command)
        if not m:
            return "invalid"
        try:
            lat, lon = float(m.group(1)), float(m.group(2))
        except ValueError:
            return "invalid"
        if not (math.isfinite(lat) and math.isfinite(lon) and abs(lat) <= 90):
            return "invalid"
        with self._lock:
            self._target, self._target_changed = (lat, (lon + 180) % 360 - 180), True
            self.revision += 1
        return "ok"
