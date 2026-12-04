"""The DESCENT ground map's terrain tiles (docs/hmi.rst "DESCENT view"): KSPSerialIO.Hmi's KSPHMIFlight.TerrainTile
format v1, written the way the plugin's TerrainFormat writes it (hmi-cpp/tests/data/terrain_tile_v1.txt is the
shared fixture), plus synthetic ground for the simulator (never game data) and the Descent report's sites= word.

Tiles: level L spans 180 / 2^L degrees; 2^(L+1) columns from longitude -180, 2^L rows from the north pole; size x size
cells, rows north first, each the ground at its centre.
"""

from __future__ import annotations

import base64
import math
import struct

SIZE = 64
MAX_LEVEL = 11
SIGNATURE = 0x51A51A51  # the simulator's terrain signature (a real game hashes the body's PQS)


def escape(text: str) -> str:
    """Percent-encoding as ShipReportFormat.Escape: A-Z a-z 0-9 . _ ~ - stay, every other UTF-8 byte is %XX."""
    out = []
    for b in text.encode("utf-8"):
        c = chr(b)
        out.append(c if c.isascii() and (c.isalnum() or c in "._~-") else "%%%02X" % b)
    return "".join(out)


def valid(level: int, x: int, y: int) -> bool:
    return 0 <= level <= MAX_LEVEL and 0 <= x < (2 << level) and 0 <= y < (1 << level)


def cell(level: int, x: int, y: int, size: int, i: int, j: int) -> tuple[float, float]:
    """Latitude and longitude (degrees) of the centre of cell (i, j)."""
    span = 180.0 / (1 << level) / size
    return 90 - (y * size + j + 0.5) * span, -180 + (x * size + i + 0.5) * span


def height(metres: float) -> int:
    """As TerrainFormat.Height: rounded half to even (.NET Math.Round and Python round agree) and clamped to int16."""
    if metres != metres:
        return 0
    return max(-32768, min(32767, int(round(metres))))


def tile_text(body: str, level: int, x: int, y: int, size: int, signature: int, ocean: bool, heights, rgb,
              biomes, biome) -> str:
    """One tile's text, byte for byte as TerrainFormat.Tile."""
    h = b"".join(struct.pack("<h", v) for v in heights)
    return ("v1 tile body=%s level=%d x=%d y=%d size=%d sig=%08x ocean=%d heights=%s colors=%s biomes=%s biome=%s" % (
        escape(body), level, x, y, size, signature, 1 if ocean else 0, base64.b64encode(h).decode("ascii"),
        base64.b64encode(bytes(rgb)).decode("ascii"), ",".join(escape(b) for b in biomes),
        base64.b64encode(bytes(biome)).decode("ascii")))


def sample_tile() -> str:
    """The shared fixture's tile (tools/plugin-shipreport-tests SampleTile): 4 x 4 cells of the Mun."""
    n = 16
    heights = [height(k * 137.4 - 600) for k in range(n)]
    rgb = [(k * 16 + c * 40) % 256 for k in range(n) for c in range(3)]
    biome = [255 if k == 15 else (k // 8) % 2 for k in range(n)]
    return tile_text("Mun", 9, 700, 255, 4, 0x1A2B3C4D, False, heights, rgb, ["Midland Craters", "East Crater"], biome)


def sites_text(sites) -> str:
    """The Descent report's sites= value as TerrainFormat.Sites: kind:lat:lon:name;... (at most 24)."""
    def num(v: float) -> str:
        s = ("%.4f" % v).rstrip("0").rstrip(".")
        return "0" if s in ("-0", "") else s
    return ";".join("%s:%s:%s:%s" % (kind, num(lat), num(lon), escape(name)) for kind, lat, lon, name in sites[:24])


def synthetic_height(lat: float, lon: float) -> float:
    """Smooth rolling ground with a sea below zero (the simulator's stand-in for a PQS)."""
    return (600 * math.sin(math.radians(lon) * 7 + 0.3) * math.cos(math.radians(lat) * 5)
            + 300 * math.sin(math.radians(lon) * 23 + math.radians(lat) * 17) + 120)


def synthetic_tile(body: str, level: int, x: int, y: int, size: int = SIZE, ocean: bool = True) -> str:
    """A tile of synthetic ground: heights, a green-to-brown colour by height, sea / lowland / highland biomes."""
    heights, rgb, biome = [], [], []
    for j in range(size):
        for i in range(size):
            lat, lon = cell(level, x, y, size, i, j)
            h = synthetic_height(lat, lon)
            heights.append(height(h))
            t = max(0.0, min(1.0, h / 1200))
            rgb += [int(80 + 90 * t), int(130 - 20 * t), int(70 + 30 * t)] if h >= 0 or not ocean else [40, 80, 140]
            biome.append(0 if ocean and h < 0 else 2 if h > 600 else 1)
    return tile_text(body, level, x, y, size, SIGNATURE, ocean, heights, rgb, ["Water", "Grasslands", "Highlands"], biome)
