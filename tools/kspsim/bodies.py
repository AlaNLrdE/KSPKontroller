"""KSPSerialIO.Hmi's KSPHMIBodies service for the simulator, with SYNTHETIC art only (never the game's).

The plugin serves each body's real colour map, detail PNGs, normal maps, relief, EVE cloud layers and the game's own
icon atlases, all read from the user's running game. kspsim draws stand-ins instead: smooth procedural colour maps
from terrain.synthetic_height, a sea mask, a relief grid, one cloud layer, and the synthetic icon atlases of
tools/gameart/synthetic_atlas.py (hmi-cpp/tests/data/game_art_v1.txt). Formats as HmiBodiesService.cs:

  Revision()                    uint, bumped when a look changes
  List()                        "v1 W H name=hash ..."
  Look(name)                    "v1 W H hash base64(RGB)" ("" for an unknown body)
  Details()                     "v2 name=WxH:hash:bytes ..." (colour PNGs, BODY#normal, BODY#clouds:LAYER)
  DetailPart(name, hash, off)   "v2 hash total offset base64" (at most 196608 bytes; "" for a stale hash)
  Relief(name)                  "v1 relief name W H sig ocean base64(int16 LE)", or "v1 none"
  Clouds()                      "v1 clouds UT" + one layer line per cloud layer
  GameArt() / GameArtPart(name, hash, offset)  the synthetic atlas fixture
"""
from __future__ import annotations

import base64
import math
import os
import struct
import zlib

from .terrain import escape, synthetic_height

PART = 196608
LOOK_W, LOOK_H = 64, 32
DETAIL_W, DETAIL_H = 256, 128
RELIEF_W, RELIEF_H = 128, 64
RELIEF_SIG = "5a5a5a5a"
CLOUD_LAYER = "synthetic-clouds"
FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "hmi-cpp", "tests", "data")

# name: (base RGB, highland RGB, ocean RGB or None, relief scale)
BODIES = {
    "Kerbin": ((86, 140, 70), (150, 130, 100), (40, 80, 150), 1.0),
    "Mun": ((120, 120, 118), (170, 170, 165), None, 2.5),
    "Minmus": ((150, 200, 180), (205, 235, 220), None, 1.5),
    "Sun": ((255, 220, 120), (255, 200, 80), None, 0.0),
}


def fnv1a(data: bytes) -> str:
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return "%08x" % h


def png(pixels: bytes, w: int, h: int, channels: int) -> bytes:
    """An 8-bit RGB (3) or RGBA (4) PNG, stdlib only."""
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    stride = w * channels
    raw = b"".join(b"\x00" + pixels[y * stride:(y + 1) * stride] for y in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6 if channels == 4 else 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def _ground(name: str, lat: float, lon: float) -> float:
    scale = BODIES[name][3]
    if name == "Kerbin":
        return synthetic_height(lat, lon) * 2 - 300  # wider seas than the DESCENT tiles
    return abs(synthetic_height(lat * 1.3, lon + 40)) * scale


def _colour(name: str, lat: float, lon: float) -> tuple[int, int, int, int]:
    """(r, g, b, gloss): the synthetic colour at a point; gloss 255 on the sea."""
    base, high, sea, _ = BODIES[name]
    if name == "Sun":
        t = 0.5 + 0.5 * math.sin(math.radians(lon) * 9 + math.radians(lat) * 5)
        return tuple(int(base[k] + (high[k] - base[k]) * t) for k in range(3)) + (0,)
    h = _ground(name, lat, lon)
    if sea and h < 0:
        return sea + (255,)
    t = max(0.0, min(1.0, h / 1500.0))
    polar = max(0.0, (abs(lat) - 70) / 20)
    rgb = [base[k] + (high[k] - base[k]) * t for k in range(3)]
    rgb = [int(min(255, c + (240 - c) * polar)) for c in rgb]
    return rgb[0], rgb[1], rgb[2], 0


def _grid(w: int, h: int):
    for y in range(h):
        lat = 90 - (y + 0.5) * 180.0 / h
        for x in range(w):
            yield x, y, lat, -180 + (x + 0.5) * 360.0 / w


class Bodies:
    """The synthetic looks, computed once per body on first use."""

    def __init__(self) -> None:
        self.revision = 1
        self._looks: dict[str, str] = {}
        self._details: dict[str, tuple[int, int, bytes]] = {}
        self._reliefs: dict[str, str] = {}
        self._art: tuple[str, dict[str, bytes]] | None = None

    # -- small looks ------------------------------------------------------------------------------------------
    def look(self, name: str) -> str:
        if name not in BODIES:
            return ""
        if name not in self._looks:
            rgb = bytearray()
            for _, _, lat, lon in _grid(LOOK_W, LOOK_H):
                rgb += bytes(_colour(name, lat, lon)[:3])
            self._looks[name] = "v1 %d %d %s %s" % (LOOK_W, LOOK_H, fnv1a(bytes(rgb)),
                                                    base64.b64encode(bytes(rgb)).decode("ascii"))
        return self._looks[name]

    def list(self) -> str:
        return "v1 %d %d " % (LOOK_W, LOOK_H) + " ".join(
            "%s=%s" % (escape(n), self.look(n).split()[3]) for n in BODIES)

    # -- detail PNGs ------------------------------------------------------------------------------------------
    def _detail(self, key: str) -> tuple[int, int, bytes] | None:
        if key in self._details:
            return self._details[key]
        name, _, kind = key.partition("#")
        if name not in BODIES or name == "Sun" and kind:
            return None
        w, h = DETAIL_W, DETAIL_H
        px = bytearray()
        if not kind:
            sea = BODIES[name][2] is not None
            for _, _, lat, lon in _grid(w, h):
                c = _colour(name, lat, lon)
                px += bytes(c if sea else c[:3])
            data = png(bytes(px), w, h, 4 if sea else 3)
        elif kind == "normal":
            w, h = w // 2, h // 2
            dlat, dlon = 180.0 / h, 360.0 / w
            radius = {"Kerbin": 600e3, "Mun": 200e3, "Minmus": 60e3}[name]
            for _, _, lat, lon in _grid(w, h):
                cl = max(math.cos(math.radians(lat)), 1e-3)
                se = (_ground(name, lat, lon + dlon) - _ground(name, lat, lon - dlon)) / (2 * math.radians(dlon) * radius * cl)
                sn = (_ground(name, lat + dlat, lon) - _ground(name, lat - dlat, lon)) / (2 * math.radians(dlat) * radius)
                n = (-se * 20, -sn * 20, 1.0)
                k = math.sqrt(sum(c * c for c in n))
                px += bytes(int(127.5 + 127.5 * c / k) for c in n)
            data = png(bytes(px), w, h, 3)
        elif kind == "clouds:" + CLOUD_LAYER and name == "Kerbin":
            for _, _, lat, lon in _grid(w, h):
                v = math.sin(math.radians(lon) * 5 + math.sin(math.radians(lat) * 7) * 2) * math.cos(math.radians(lat) * 3)
                cover = max(0, min(255, int((v - 0.2) * 400)))
                px += bytes((255, 255, 255, cover))
            data = png(bytes(px), w, h, 4)
        else:
            return None
        self._details[key] = (w, h, data)
        return self._details[key]

    def detail_names(self) -> list[str]:
        names = []
        for n in BODIES:
            names.append(n)
            if n != "Sun":
                names.append(n + "#normal")
        return names + ["Kerbin#clouds:" + CLOUD_LAYER]

    def details(self) -> str:
        items = []
        for key in self.detail_names():
            w, h, data = self._detail(key)
            items.append("%s=%dx%d:%s:%d" % (escape(key), w, h, fnv1a(data), len(data)))
        return "v2 " + " ".join(items)

    def detail_part(self, key: str, hash_: str, offset: int) -> str:
        d = self._detail(key)
        if d is None:
            return ""
        return _part("v2", d[2], hash_, offset)

    # -- relief and clouds ------------------------------------------------------------------------------------
    def relief(self, name: str) -> str:
        if name not in BODIES or name == "Sun":
            return "v1 none"
        if name not in self._reliefs:
            ocean = BODIES[name][2] is not None
            heights = b"".join(struct.pack("<h", max(-32768, min(32767, int(round(_ground(name, lat, lon))))))
                               for _, _, lat, lon in _grid(RELIEF_W, RELIEF_H))
            self._reliefs[name] = "v1 relief %s %d %d %s %d %s" % (escape(name), RELIEF_W, RELIEF_H, RELIEF_SIG,
                                                                   1 if ocean else 0,
                                                                   base64.b64encode(heights).decode("ascii"))
        return self._reliefs[name]

    def clouds(self, ut: float) -> str:
        """One synthetic layer over Kerbin, 4 km up, turning slowly eastward."""
        rate = 2 * math.pi / 21600 * 0.25
        a = (ut * rate) % (2 * math.pi)
        c, s = math.cos(a), math.sin(a)
        frame = (c, -s, 0, s, c, 0, 0, 0, 1)
        return "v1 clouds %s\n%s Kerbin %s 4000 1 1 1 0.9 %s 0 0 1 %r\n" % (
            _num(ut), CLOUD_LAYER, escape("Kerbin#clouds:" + CLOUD_LAYER), " ".join(_num(v) for v in frame), rate)

    # -- icon atlases (tools/gameart/synthetic_atlas.py) ------------------------------------------------------
    def _game_art(self) -> tuple[str, dict[str, bytes]]:
        if self._art is None:
            with open(os.path.join(FIXTURES, "game_art_v1.txt"), encoding="utf-8") as f:
                lines = f.read().replace("\r\n", "\n").split("\n")
            description = [line for line in lines if line.startswith(("v1 gameart", "atlas ", "sprite "))]
            atlases = {}
            by_hash = {}
            for line in lines:
                w = line.split()
                if len(w) == 5 and w[0] == "v1" and w[1] != "gameart":
                    by_hash[w[1]] = base64.b64decode(w[4])
            for line in description:
                w = line.split()
                if w[0] == "atlas" and w[4] in by_hash:
                    atlases[w[1]] = by_hash[w[4]]
            self._art = ("\n".join(description) + "\n", atlases)
        return self._art

    def game_art(self) -> str:
        return self._game_art()[0]

    def game_art_part(self, name: str, hash_: str, offset: int) -> str:
        data = self._game_art()[1].get(name)
        return "" if data is None else _part("v1", data, hash_, offset)


def _part(version: str, data: bytes, hash_: str, offset: int) -> str:
    if hash_ != fnv1a(data) or not 0 <= offset < len(data):
        return ""
    return "%s %s %d %d %s" % (version, hash_, len(data), offset,
                               base64.b64encode(data[offset:offset + PART]).decode("ascii"))


def _num(v: float) -> str:
    s = ("%.9f" % v).rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s
