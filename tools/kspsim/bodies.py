"""KSPSerialIO.Hmi's KSPHMIBodies service for the simulator, drawn from the HMI's OWN bundled art (never the game's).

The plugin serves each body's real colour map, detail PNGs, normal maps, relief, EVE cloud layers and the game's own
icon atlases, all read from the user's running game. kspsim serves the HMI's own body illustrations instead
(hmi-cpp/assets/bodies/<key>.bmp: our generated art, see its README), unwrapped into equirectangular maps the way
the HMI's MAP VIEW unwraps them (mapscene.cpp equirect_from_disc: the disc's inner 63 degrees for the front
hemisphere, mirrored for the back), with the baked light and limb taken out. Kerbin's oceans give the gloss mask,
and a smooth relief and normal map are derived from the same art (coasts where the art's coasts are, sea floors
sloping away from them, the art's own texture as fine bumps on land). The illustrations have their clouds baked in,
so no cloud layer is served. The maps are made once per process on a background thread started by the first call
(about 10 s on the PC, more on the Pi) and kept on disk per art version (cache_file()); each body appears in List() /
Details() when it is ready, bumping Revision(), as the plugin's capture does. The
synthetic icon atlases come from tools/gameart/synthetic_atlas.py (hmi-cpp/tests/data/game_art_v1.txt). Formats as
HmiBodiesService.cs:

  Revision()                    uint, bumped when a look changes
  List()                        "v1 W H name=hash ..." (512 x 256, as the plugin)
  Look(name)                    "v1 W H hash base64(RGB)" ("" for an unknown or not yet ready body)
  Details()                     "v2 name=WxH:hash:bytes ..." (colour PNGs 1024 x 512, BODY#normal 512 x 256)
  DetailPart(name, hash, off)   "v2 hash total offset base64" (at most 196608 bytes; "" for a stale hash)
  Relief(name)                  "v1 relief name W H sig ocean base64(int16 LE)", "v1 pending" or "v1 none"
  Clouds()                      "v1 clouds UT" (no layers: the illustrations carry their clouds)
  GameArt() / GameArtPart(name, hash, offset)  the synthetic atlas fixture
"""
from __future__ import annotations

import base64
import math
import os
import struct
import threading
import zlib

from .terrain import escape

PART = 196608
LOOK_W, LOOK_H = 512, 256
DETAIL_W, DETAIL_H = 1024, 512
NORMAL_W, NORMAL_H = 512, 256
RELIEF_W, RELIEF_H = 256, 128
RELIEF_SIG = "a57a1002"  # the simulator's relief signature (changed with the art-derived relief)
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
FIXTURES = os.path.join(ROOT, "hmi-cpp", "tests", "data")
ART = os.path.join(ROOT, "hmi-cpp", "assets", "bodies")

# name: (bundled art key, oceans, land relief in metres, radius in metres)
BODIES = {
    "Kerbin": ("kerbin", True, 2400.0, 600e3),
    "Mun": ("mun", False, 3000.0, 200e3),
    "Minmus": ("minmus", False, 1500.0, 60e3),
    "Sun": ("sun", False, 0.0, 261.6e6),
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
            + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


# -- the bundled illustrations ------------------------------------------------------------------------------------
def read_bmp(path: str) -> tuple[int, int, bytes]:
    """An uncompressed 24-bit BMP (the bundled runtime art) as (w, h, RGB rows top first)."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:2] != b"BM":
        raise ValueError("%s: not a BMP" % path)
    offset = struct.unpack_from("<I", d, 10)[0]
    w, h, _, bpp, compression = struct.unpack_from("<iiHHI", d, 18)
    if bpp != 24 or compression != 0:
        raise ValueError("%s: %d bpp, compression %d (24-bit uncompressed only)" % (path, bpp, compression))
    top_down, h = h < 0, abs(h)
    stride = (w * 3 + 3) & ~3
    out = bytearray(w * h * 3)
    for y in range(h):
        row = d[offset + (y if top_down else h - 1 - y) * stride:][:w * 3]
        rgb = bytearray(row)
        rgb[0::3], rgb[2::3] = row[2::3], row[0::3]  # BGR -> RGB
        out[y * w * 3:(y + 1) * w * 3] = rgb
    return w, h, bytes(out)


def _box(values: list[float], w: int, h: int, r: int) -> list[float]:
    """A (2r+1)^2 box blur, wrapping in longitude, clamped at the poles."""
    tmp = [0.0] * (w * h)
    n = 2 * r + 1
    for y in range(h):
        row = values[y * w:(y + 1) * w]
        s = sum(row[i % w] for i in range(-r, r + 1))
        for x in range(w):
            tmp[y * w + x] = s / n
            s += row[(x + r + 1) % w] - row[(x - r) % w]
    out = [0.0] * (w * h)
    for x in range(w):
        col = [tmp[min(h - 1, max(0, y)) * w + x] for y in range(-r, h + r)]
        s = sum(col[:n])
        for y in range(h):
            out[y * w + x] = s / n
            if y + n < len(col):
                s += col[y + n] - col[y]
    return out


def art_map(key: str, w: int, h: int) -> bytes:
    """The bundled illustration `key` as a w x h equirectangular RGB map (row 0 north, column 0 at longitude -180),
    the illustration's light and darkened limb divided out. The front hemisphere is unwrapped as MAP VIEW's
    equirect_from_disc does (the disc's inner 63 degrees: its limb is too foreshortened to stretch). The back
    hemisphere is the same disc turned half round the axis through longitude 90 (a true rotation, so continents are
    not mirrored), blended into the mirrored front over 15 degrees beside longitude +/-90 so no seam shows."""
    sw, sh, src = read_bmp(os.path.join(ART, key + ".bmp"))

    def sample(px: float, py: float) -> tuple[float, float, float]:
        fx, fy = (0.5 + 0.466 * px) * sw - 0.5, (0.5 - 0.466 * py) * sh - 0.5
        x0, y0 = min(sw - 2, max(0, int(math.floor(fx)))), min(sh - 2, max(0, int(math.floor(fy))))
        ax, ay = min(1.0, max(0.0, fx - x0)), min(1.0, max(0.0, fy - y0))
        a, b = (y0 * sw + x0) * 3, ((y0 + 1) * sw + x0) * 3
        # the illustration's light at that point of the disc: from the upper left, darker towards the limb
        nz = math.sqrt(max(0.0, 1 - px * px - py * py))
        # (fitted to kerbin.bmp's brightness: ambient + Lambert from the upper left, as bright as the centre)
        lit = 0.4 + 0.85 * max(0.0, -0.55 * px + 0.45 * py + 0.7 * nz)
        k = min(2.0, max(0.75, 0.995 / lit))
        return tuple(k * ((src[a + c] * (1 - ax) + src[a + 3 + c] * ax) * (1 - ay) +
                          (src[b + c] * (1 - ax) + src[b + 3 + c] * ax) * ay) for c in range(3))

    rgb = bytearray(w * h * 3)
    for y in range(h):
        lat = math.pi / 2 - (y + 0.5) / h * math.pi
        cl, sl = math.cos(lat) * 0.92, math.sin(lat * 0.9) * 0.92
        for x in range(w):
            lon = (x + 0.5) / w * 2 * math.pi - math.pi
            back = abs(lon) - math.pi / 2
            if back <= 0:
                c = sample(cl * math.sin(lon * 0.7), sl)
            else:
                side = 1 if lon > 0 else -1
                t = min(1.0, back / math.radians(15))
                t = t * t * (3 - 2 * t)
                turned = sample(-cl * math.sin((lon - side * math.pi) * 0.7), -sl) if t > 0 else (0, 0, 0)
                mirror = sample(cl * math.sin((side * math.pi - lon) * 0.7), sl) if t < 1 else (0, 0, 0)
                c = tuple(mirror[k] * (1 - t) + turned[k] * t for k in range(3))
            o = (y * w + x) * 3
            rgb[o], rgb[o + 1], rgb[o + 2] = (min(255, int(c[0])), min(255, int(c[1])), min(255, int(c[2])))
    return bytes(rgb)


def halve(rgb: bytes, w: int, h: int) -> bytes:
    """A 2 x 2 box average: w/2 x h/2 RGB."""
    out = bytearray((w // 2) * (h // 2) * 3)
    o = 0
    for y in range(h // 2):
        a, b = 2 * y * w * 3, (2 * y + 1) * w * 3
        for x in range(w // 2):
            for k in range(3):
                i = 6 * x + k
                out[o] = (rgb[a + i] + rgb[a + i + 3] + rgb[b + i] + rgb[b + i + 3] + 2) >> 2
                o += 1
    return bytes(out)


def water_mask(rgb: bytes) -> bytes:
    """255 where the art shows open sea (clearly blue), 0 elsewhere (land, ice, clouds)."""
    out = bytearray(len(rgb) // 3)
    for i in range(len(out)):
        r, g, b = rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2]
        out[i] = 255 if b > r + 35 and b > g + 5 and min(r, g, b) < 150 else 0
    return bytes(out)


def heights(name: str, rgb: bytes, w: int, h: int) -> list[float]:
    """Smooth heights (metres) consistent with the art: on an ocean world the coasts are where the art's coasts are,
    land rises inland and sea floors fall away from them (clouds are left out of the land / sea decision); airless
    bodies get gentle relief from the art's brightness. The art's own texture adds fine bumps."""
    _, ocean, scale, _ = BODIES[name]
    n = w * h
    lum = [(0.3 * rgb[3 * i] + 0.59 * rgb[3 * i + 1] + 0.11 * rgb[3 * i + 2]) / 255 for i in range(n)]
    fine = [a - b for a, b in zip(lum, _box(lum, w, h, 2))]
    if not ocean:
        broad = _box(_box(lum, w, h, max(1, w // 64)), w, h, max(1, w // 64))
        m = sum(broad) / n
        return [scale * ((b - m) * 2.5 + f * 1.5) for b, f in zip(broad, fine)]
    sea = water_mask(rgb)
    known, land = [0.0] * n, [0.0] * n
    for i in range(n):
        cloud = min(rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2]) > 150
        if not cloud:
            known[i] = 1.0
            land[i] = 0.0 if sea[i] else 1.0
    r = max(1, w // 128)
    for _ in range(2):
        known, land = _box(known, w, h, r), _box(land, w, h, r)
    out = []
    for i in range(n):
        f = land[i] / known[i] if known[i] > 1e-3 else 0.5
        if f >= 0.5:
            out.append(40 + scale * (f - 0.5) * 2 + 900 * max(0.0, fine[i]))
        else:
            out.append(-60 - 2500 * (0.5 - f) * 2)
    return out


def normal_map(name: str, hs: list[float], w: int, h: int) -> bytes:
    """Geographic normals (R east, G north, B up; 127.5 + 127.5 x component) of a height grid, relief drawn 4 x."""
    radius = BODIES[name][3]
    out = bytearray(w * h * 3)
    dlon, dlat = 2 * math.pi / w, math.pi / h
    for y in range(h):
        lat = math.pi / 2 - (y + 0.5) * dlat
        cl = max(math.cos(lat), 1e-3)
        up, down = max(0, y - 1), min(h - 1, y + 1)
        for x in range(w):
            se = (hs[y * w + (x + 1) % w] - hs[y * w + (x - 1) % w]) / (2 * dlon * radius * cl)
            sn = (hs[up * w + x] - hs[down * w + x]) / ((down - up) * dlat * radius)
            nx, ny, nz = -se * 4, -sn * 4, 1.0
            k = math.sqrt(nx * nx + ny * ny + nz * nz)
            o = (y * w + x) * 3
            out[o], out[o + 1], out[o + 2] = (int(127.5 + 127.5 * nx / k), int(127.5 + 127.5 * ny / k),
                                              int(127.5 + 127.5 * nz / k))
    return bytes(out)


def _make(name: str) -> tuple[str, dict[str, tuple[int, int, bytes, str]], str]:
    """One body's (Look() answer, detail PNGs by key, Relief() answer) from its bundled art."""
    key, ocean, _, _ = BODIES[name]
    colour = art_map(key, DETAIL_W, DETAIL_H)
    small = halve(colour, DETAIL_W, DETAIL_H)
    look = "v1 %d %d %s %s" % (LOOK_W, LOOK_H, fnv1a(small), base64.b64encode(small).decode("ascii"))
    details = {}
    if ocean:  # RGBA: the gloss mask on the sea, as KSP's scaled maps keep it
        rgba = bytearray(DETAIL_W * DETAIL_H * 4)
        rgba[0::4], rgba[1::4], rgba[2::4], rgba[3::4] = colour[0::3], colour[1::3], colour[2::3], water_mask(colour)
        data = png(bytes(rgba), DETAIL_W, DETAIL_H, 4)
    else:
        data = png(colour, DETAIL_W, DETAIL_H, 3)
    details[name] = (DETAIL_W, DETAIL_H, data, fnv1a(data))
    relief = "v1 none"
    if name != "Sun":
        hs = heights(name, small, NORMAL_W, NORMAL_H)
        data = png(normal_map(name, hs, NORMAL_W, NORMAL_H), NORMAL_W, NORMAL_H, 3)
        details[name + "#normal"] = (NORMAL_W, NORMAL_H, data, fnv1a(data))
        rw = NORMAL_W // RELIEF_W
        cells = []
        for y in range(RELIEF_H):
            for x in range(RELIEF_W):
                v = sum(hs[(y * rw + j) * NORMAL_W + x * rw + i] for j in range(rw) for i in range(rw)) / (rw * rw)
                cells.append(struct.pack("<h", max(-32768, min(32767, int(round(v))))))
        relief = "v1 relief %s %d %d %s %d %s" % (escape(name), RELIEF_W, RELIEF_H, RELIEF_SIG, 1 if ocean else 0,
                                                  base64.b64encode(b"".join(cells)).decode("ascii"))
    return look, details, relief


def cache_file() -> str:
    """$KSPSIM_BODIES_CACHE, else $XDG_CACHE_HOME/kspsim (or ~/.cache/kspsim)/bodies-<version>.json, the version a hash
    of this module and the bundled art it reads: a change to either makes the maps again."""
    if os.environ.get("KSPSIM_BODIES_CACHE") is not None:
        return os.environ["KSPSIM_BODIES_CACHE"]
    h = 2166136261
    for path in [os.path.abspath(__file__)] + [os.path.join(ART, BODIES[n][0] + ".bmp") for n in BODIES]:
        with open(path, "rb") as f:
            h = zlib.crc32(f.read(), h)
    base = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(base, "kspsim", "bodies-%08x.json" % h)


class _Store:
    """The looks of every body, made once per process (and per art version on disk: tens of seconds of pure Python on
    the Pi), on a background thread started by the first KSPHMIBodies call; each body is served once it is ready."""

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.revision = 1
        self.looks: dict[str, str] = {}
        self.details: dict[str, tuple[int, int, bytes, str]] = {}
        self.reliefs: dict[str, str] = {}
        self.ready = threading.Event()
        self._started = False

    def start(self) -> None:
        with self.lock:
            if self._started:
                return
            self._started = True
        threading.Thread(target=self._load_or_make, name="kspsim-bodies", daemon=True).start()

    def _load_or_make(self) -> None:
        if not self._load():
            self._make_all()

    def _add(self, name: str, look: str, details: dict, relief: str) -> None:
        with self.lock:
            self.looks[name] = look
            self.details.update(details)
            self.reliefs[name] = relief
            self.revision += 1

    def _load(self) -> bool:
        import json
        try:
            path = cache_file()
            if not path:
                return False
            with open(path, encoding="utf-8") as f:
                saved = json.load(f)
            for name in BODIES:
                look, details, relief = saved[name]
                self._add(name, look, {k: (w, h, base64.b64decode(d), hh) for k, (w, h, d, hh) in details.items()},
                          relief)
        except (OSError, ValueError, KeyError, TypeError):
            return False
        self.ready.set()
        return True

    def _make_all(self) -> None:
        import json
        try:
            saved = {}
            for name in BODIES:
                look, details, relief = _make(name)
                self._add(name, look, details, relief)
                saved[name] = [look, {k: [w, h, base64.b64encode(d).decode("ascii"), hh]
                                      for k, (w, h, d, hh) in details.items()}, relief]
            path = cache_file()
            if path:
                try:
                    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
                    with open(path + ".tmp", "w", encoding="utf-8") as f:
                        json.dump(saved, f)
                    os.replace(path + ".tmp", path)
                except OSError:
                    pass  # served from memory all the same
        finally:
            self.ready.set()


_STORE = _Store()


class Bodies:
    """KSPHMIBodies' answers from the shared store (the maps start being made at the first call)."""

    def __init__(self) -> None:
        self._art: tuple[str, dict[str, bytes]] | None = None

    @property
    def revision(self) -> int:
        _STORE.start()
        return _STORE.revision

    def wait(self, timeout: float | None = None) -> bool:
        """True once every body is ready (tests)."""
        _STORE.start()
        return _STORE.ready.wait(timeout)

    # -- small looks ------------------------------------------------------------------------------------------
    def look(self, name: str) -> str:
        _STORE.start()
        with _STORE.lock:
            return _STORE.looks.get(name, "")

    def list(self) -> str:
        _STORE.start()
        with _STORE.lock:
            items = ["%s=%s" % (escape(n), _STORE.looks[n].split()[3]) for n in BODIES if n in _STORE.looks]
        return " ".join(["v1 %d %d" % (LOOK_W, LOOK_H)] + items)

    # -- detail PNGs ------------------------------------------------------------------------------------------
    def detail_names(self) -> list[str]:
        _STORE.start()
        with _STORE.lock:
            return [k for n in BODIES for k in (n, n + "#normal") if k in _STORE.details]

    def details(self) -> str:
        _STORE.start()
        with _STORE.lock:
            items = ["%s=%dx%d:%s:%d" % (escape(k), w, h, hash_, len(data))
                     for n in BODIES for k in (n, n + "#normal") if k in _STORE.details
                     for w, h, data, hash_ in [_STORE.details[k]]]
        return " ".join(["v2"] + items)

    def detail_part(self, key: str, hash_: str, offset: int) -> str:
        _STORE.start()
        with _STORE.lock:
            d = _STORE.details.get(key)
        return "" if d is None else _part("v2", d[2], hash_, offset, d[3])

    # -- relief and clouds ------------------------------------------------------------------------------------
    def relief(self, name: str) -> str:
        if name not in BODIES or name == "Sun":
            return "v1 none"
        _STORE.start()
        with _STORE.lock:
            return _STORE.reliefs.get(name, "v1 pending")

    def clouds(self, ut: float) -> str:
        """No layers: the bundled illustrations have their clouds painted in."""
        return "v1 clouds %s\n" % _num(ut)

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


def _part(version: str, data: bytes, hash_: str, offset: int, known: str | None = None) -> str:
    if hash_ != (known or fnv1a(data)) or not 0 <= offset < len(data):
        return ""
    return "%s %s %d %d %s" % (version, hash_, len(data), offset,
                               base64.b64encode(data[offset:offset + PART]).decode("ascii"))


def _num(v: float) -> str:
    s = ("%.9f" % v).rstrip("0").rstrip(".")
    return "0" if s in ("-0", "") else s
