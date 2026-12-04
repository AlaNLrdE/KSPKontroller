#!/usr/bin/env python3
"""Draw the SYNTHETIC game-art atlases for the HMI's tests and --demo (hmi-cpp/tests/data/game_art_v1.txt).

The real atlases (KSP's "OrbitIcons" map icon sheet, FinePrint's waypoint icons, the "navBall_vectors" NavBall sheet)
are the game's art: the plugin (KSPSerialIO.Hmi GameArt, 0.19.23.0) copies them from the user's own running game and
they only ever reach the user's own HMI. They are never committed. This tool draws stand-ins with simple shapes (stdlib
only, 4 x 4 supersampled) in the same layout the plugin serves: the GameArt() description (GameArtFormat, format v1)
followed by one GameArtPart() reply per atlas, so the plugin's format test, the HMI's parser and its render tests read
one shared fixture.

    python3 tools/gameart/synthetic_atlas.py                 # rewrite hmi-cpp/tests/data/game_art_v1.txt
    python3 tools/gameart/synthetic_atlas.py --png DIR       # also save the atlases as PNG files to look at
"""
import argparse
import base64
import math
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FIXTURE = os.path.join(ROOT, "hmi-cpp", "tests", "data", "game_art_v1.txt")
SS = 4  # supersampling per axis

# KSP 1.12's MapNode.GetIconIndex (GameArtFormat.KspIconIndex): the map keys and the icon index each one uses.
MAP_KEYS = {
    "map.vessel.debris": 7, "map.vessel.space_object": 21, "map.vessel.unknown": 22, "map.vessel.probe": 18,
    "map.vessel.relay": 24, "map.vessel.rover": 19, "map.vessel.lander": 14, "map.vessel.ship": 20,
    "map.vessel.plane": 23, "map.vessel.station": 0, "map.vessel.base": 5, "map.vessel.eva": 13,
    "map.vessel.flag": 11, "map.vessel.deployed_science_controller": 28, "map.vessel.deployed_science_part": 22,
    "map.vessel.dropped_part": 22, "map.vessel.deployed_ground_part": 29,
    "map.generic": 16, "map.body": 6, "map.node": 15, "map.pe": 17, "map.ap": 2, "map.an": 1, "map.dn": 8,
    "map.approach": 3, "map.approach_target": 4, "map.intersect": 3, "map.intersect_target": 4, "map.encounter": 9,
    "map.escape": 10, "map.impact": 12, "map.launch_site": 25, "map.runway": 26, "map.ksc": 27,
}


# ---------------------------------------------------------------------------------------------------- shapes
# Each shape answers "is (x, y) inside?" in cell units -1..1 (y down); `g` grows it (outlines).
def disc(cx, cy, r):
    return lambda x, y, g=0: (x - cx) ** 2 + (y - cy) ** 2 <= (r + g) ** 2


def ring(cx, cy, r, w):
    def inside(x, y, g=0):
        d = math.hypot(x - cx, y - cy)
        return r - w - g <= d <= r + g
    return inside


def seg(ax, ay, bx, by, w):
    def inside(x, y, g=0):
        dx, dy = bx - ax, by - ay
        t = max(0.0, min(1.0, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy or 1)))
        return math.hypot(x - ax - t * dx, y - ay - t * dy) <= w / 2 + g
    return inside


def poly(*pts):
    def inside(x, y, g=0):
        c = False
        n = len(pts)
        for i in range(n):
            (x1, y1), (x2, y2) = pts[i], pts[(i + 1) % n]
            if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
                c = not c
        if c or g == 0:
            return c
        return any(seg(*pts[i], *pts[(i + 1) % n], 0)(x, y, g) for i in range(n))
    return inside


def rect(x0, y0, x1, y1):
    return poly((x0, y0), (x1, y0), (x1, y1), (x0, y1))


WHITE, EDGE = (255, 255, 255, 255), (40, 40, 40, 200)


def icon(shapes, color=WHITE, outline=EDGE, grow=0.09):
    """Layers: a dark outline under every shape, then the shapes in `color` (one colour, or one per shape)."""
    layers = [(s, outline, grow) for s in shapes] if outline else []
    colors = color if isinstance(color, list) else [color] * len(shapes)
    return layers + [(s, c, 0) for s, c in zip(shapes, colors)]


def map_icons():
    W = 0.16  # stroke
    chevron_up = [seg(-0.5, 0.25, 0, -0.3, W), seg(0, -0.3, 0.5, 0.25, W)]
    chevron_down = [seg(-0.5, -0.25, 0, 0.3, W), seg(0, 0.3, 0.5, -0.25, W)]
    return {
        0: icon([rect(-0.3, -0.3, 0.3, 0.3), seg(-0.9, 0, 0.9, 0, W), rect(-0.95, -0.4, -0.6, 0.4), rect(0.6, -0.4, 0.95, 0.4)]),
        1: icon([poly((0, -0.6), (0.6, 0.45), (-0.6, 0.45))]),
        2: icon([ring(0, 0, 0.75, W)] + chevron_up),
        3: icon([poly((-0.55, -0.7), (0.55, -0.7), (0, 0)), poly((0, 0), (0.55, 0.7), (-0.55, 0.7))]),
        4: icon([seg(-0.55, -0.7, 0.55, -0.7, W), seg(0.55, -0.7, -0.55, 0.7, W), seg(-0.55, 0.7, 0.55, 0.7, W),
                 seg(-0.55, -0.7, 0.55, 0.7, W)]),
        5: icon([poly((-0.7, -0.05), (0, -0.75), (0.7, -0.05)), rect(-0.5, -0.05, 0.5, 0.7)]),
        6: icon([ring(0, 0, 0.7, W * 1.3)]),
        7: icon([poly((-0.8, -0.5), (-0.2, -0.8), (-0.35, -0.1)), poly((0.2, -0.6), (0.8, -0.3), (0.4, 0.1)),
                 poly((-0.4, 0.3), (0.3, 0.4), (-0.1, 0.9))]),
        8: icon([poly((0, 0.6), (0.6, -0.45), (-0.6, -0.45))]),
        9: icon([ring(0, 0, 0.75, W), disc(0, 0, 0.28)]),
        10: icon([ring(0, 0, 0.6, W), seg(0.2, -0.2, 0.85, -0.85, W), poly((0.95, -0.95), (0.45, -0.85), (0.85, -0.45))]),
        11: icon([seg(-0.5, -0.85, -0.5, 0.85, W), poly((-0.45, -0.85), (0.75, -0.55), (-0.45, -0.25))]),
        12: icon([ring(0, 0, 0.75, W), seg(-0.4, -0.4, 0.4, 0.4, W), seg(-0.4, 0.4, 0.4, -0.4, W)]),
        13: icon([disc(0, -0.55, 0.28), seg(0, -0.25, 0, 0.4, W), seg(-0.55, -0.05, 0.55, -0.05, W),
                  seg(0, 0.4, -0.4, 0.9, W), seg(0, 0.4, 0.4, 0.9, W)]),
        14: icon([poly((-0.45, 0.2), (-0.45, -0.3), (-0.2, -0.6), (0.2, -0.6), (0.45, -0.3), (0.45, 0.2)),
                  seg(-0.35, 0.2, -0.8, 0.8, W), seg(0.35, 0.2, 0.8, 0.8, W)]),
        15: icon([ring(0, 0, 0.75, W * 1.2), disc(0, 0, 0.22)], color=[WHITE, WHITE]),
        16: icon([disc(0, 0, 0.35)]),
        17: icon([ring(0, 0, 0.75, W)] + chevron_down),
        18: icon([disc(0, 0.15, 0.5), seg(0, -0.35, 0, -0.9, W), seg(-0.35, -0.9, 0.35, -0.9, W)]),
        19: icon([rect(-0.85, -0.4, 0.85, 0.25), disc(-0.5, 0.5, 0.28), disc(0.5, 0.5, 0.28)]),
        20: icon([poly((0, -0.95), (0.32, -0.4), (0.32, 0.5), (-0.32, 0.5), (-0.32, -0.4)),
                  poly((-0.32, 0.05), (-0.7, 0.75), (-0.32, 0.5)), poly((0.32, 0.05), (0.7, 0.75), (0.32, 0.5))]),
        21: icon([poly((-0.7, -0.25), (-0.25, -0.75), (0.45, -0.6), (0.8, -0.1), (0.55, 0.6), (-0.15, 0.75), (-0.75, 0.3))]),
        22: icon([ring(0, 0, 0.75, W), disc(0, 0.35, 0.12), seg(0, 0.05, 0, -0.35, W)]),
        23: icon([poly((0, -0.95), (0.18, -0.5), (0.18, 0.6), (-0.18, 0.6), (-0.18, -0.5)),
                  poly((-0.95, 0.2), (0, -0.3), (0.95, 0.2), (0.95, 0.38), (-0.95, 0.38))]),
        24: icon([poly((-0.8, -0.55), (0.8, -0.55), (0, 0.1)), seg(0, 0.05, 0, 0.8, W), seg(-0.4, 0.8, 0.4, 0.8, W)]),
        25: icon([poly((0, -0.9), (0.5, 0.8), (-0.5, 0.8)), seg(-0.8, 0.8, 0.8, 0.8, W)]),
        26: icon([rect(-0.9, -0.25, 0.9, 0.25)] + [rect(x - 0.08, -0.04, x + 0.08, 0.04) for x in (-0.5, 0, 0.5)],
                 color=[WHITE] + [(60, 60, 60, 255)] * 3),
        27: icon([rect(-0.8, -0.1, 0.8, 0.7), poly((-0.8, -0.1), (0, -0.8), (0.8, -0.1)), rect(-0.15, 0.25, 0.15, 0.7)],
                 color=[WHITE, WHITE, (60, 60, 60, 255)]),
        28: icon([rect(-0.5, -0.5, 0.5, 0.5), seg(0, -0.5, 0, -0.9, W)]),
        29: icon([rect(-0.6, -0.3, 0.6, 0.3)]),
    }


def navball_icons():
    Y, M, C, B, O = (226, 210, 40, 255), (210, 60, 220, 255), (60, 220, 235, 255), (40, 120, 255, 255), (255, 170, 30, 255)
    W = 0.13

    def ticks(color, n, r0=0.55, r1=0.95, start=-math.pi / 2):
        return [seg(r0 * math.cos(start + 2 * math.pi * k / n), r0 * math.sin(start + 2 * math.pi * k / n),
                    r1 * math.cos(start + 2 * math.pi * k / n), r1 * math.sin(start + 2 * math.pi * k / n), W) for k in range(n)]

    def cross(r):
        return [seg(-r, -r, r, r, W), seg(-r, r, r, -r, W)]

    def build(shapes, color):
        return icon(shapes, color=color)

    return {
        "prograde": build([ring(0, 0, 0.55, W), disc(0, 0, 0.1)] + ticks(Y, 3), Y),
        "retrograde": build([ring(0, 0, 0.55, W)] + cross(0.3) + ticks(Y, 3, start=math.pi / 2), Y),
        "normal": build([poly((0, -0.55), (0.5, 0.35), (-0.5, 0.35)), disc(0, 0.05, 0.1)], [M, (30, 30, 30, 255)]),
        "anti_normal": build([seg(-0.5, -0.35, 0.5, -0.35, W), seg(0.5, -0.35, 0, 0.55, W), seg(0, 0.55, -0.5, -0.35, W),
                              disc(0, -0.05, 0.1)] + ticks(M, 3, 0.55, 0.9, math.pi / 2), M),
        "radial": build([ring(0, 0, 0.5, W), disc(0, 0, 0.1)] + ticks(C, 4, 0.5, 0.9, -math.pi / 4), C),
        "anti_radial": build([ring(0, 0, 0.5, W)] + cross(0.28) + ticks(C, 4, 0.2, 0.42, -math.pi / 4), C),
        "target": build([ring(0, 0, 0.55, W), disc(0, 0, 0.12)] + ticks(M, 3, 0.55, 0.95, 0), M),
        "anti_target": build([ring(0, 0, 0.55, W)] + cross(0.3) + ticks(M, 3, 0.55, 0.95, math.pi), M),
        "maneuver": build([ring(0, 0, 0.62, W * 1.6)] + ticks(B, 3, 0.62, 0.95), B),
        "level": build([seg(-0.95, 0, -0.45, 0, W * 1.4), seg(-0.45, 0, -0.2, 0.35, W * 1.4), seg(-0.2, 0.35, 0, 0.05, W * 1.4),
                        seg(0, 0.05, 0.2, 0.35, W * 1.4), seg(0.2, 0.35, 0.45, 0, W * 1.4), seg(0.45, 0, 0.95, 0, W * 1.4),
                        disc(0, 0, 0.07)], O),
    }


def waypoint_icons():
    return {
        "marker": icon([poly((0, 0.95), (-0.55, 0.0), (0, -0.85), (0.55, 0.0))], outline=None),
        "custom": icon([disc(0, 0, 0.45), ring(0, 0, 0.8, 0.14)]),
        "dish": icon([poly((-0.8, -0.55), (0.8, -0.55), (0, 0.1)), seg(0, 0.05, 0, 0.8, 0.16), seg(-0.4, 0.8, 0.4, 0.8, 0.16)]),
        "seismic": icon([seg(-0.9, 0, -0.5, 0, 0.14), seg(-0.5, 0, -0.25, -0.7, 0.14), seg(-0.25, -0.7, 0.1, 0.7, 0.14),
                         seg(0.1, 0.7, 0.35, 0, 0.14), seg(0.35, 0, 0.9, 0, 0.14)]),
    }


# ---------------------------------------------------------------------------------------------------- raster
def draw(layers, cell):
    """One cell, RGBA rows (premultiplied coverage average of the topmost layer per sample)."""
    out = bytearray(cell * cell * 4)
    for py in range(cell):
        for px in range(cell):
            acc = [0, 0, 0, 0]
            for sy in range(SS):
                for sx in range(SS):
                    x = ((px + (sx + 0.5) / SS) / cell) * 2 - 1
                    y = ((py + (sy + 0.5) / SS) / cell) * 2 - 1
                    hit = None
                    for shape, color, grow in layers:
                        if shape(x, y, grow):
                            hit = color
                    if hit:
                        a = hit[3]
                        acc[0] += hit[0] * a
                        acc[1] += hit[1] * a
                        acc[2] += hit[2] * a
                        acc[3] += a
            i = (py * cell + px) * 4
            if acc[3]:
                out[i:i + 4] = bytes((acc[0] // acc[3], acc[1] // acc[3], acc[2] // acc[3], acc[3] // (SS * SS)))
    return out


def atlas(cells, cell, cols):
    """Atlas image (RGBA bytes, w, h) and {name: (x, y)} for cells in order."""
    names = list(cells)
    rows = (len(names) + cols - 1) // cols
    w, h = cell * cols, cell * rows
    img = bytearray(w * h * 4)
    where = {}
    for k, name in enumerate(names):
        x0, y0 = (k % cols) * cell, (k // cols) * cell
        where[name] = (x0, y0)
        px = draw(cells[name], cell)
        for y in range(cell):
            img[((y0 + y) * w + x0) * 4:((y0 + y) * w + x0 + cell) * 4] = px[y * cell * 4:(y + 1) * cell * 4]
    return bytes(img), w, h, where


def png(rgba, w, h):
    raw = b"".join(b"\0" + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xffffffff
    return "%08x" % h


def esc(s):
    from urllib.parse import quote
    return quote(s, safe="-_.~") if s else "-"


def build():
    atlases, sprites, parts = [], [], []

    def add(name, source, cells, cell, cols, keys):
        img, w, h, where = atlas(cells, cell, cols)
        data = png(img, w, h)
        hsh = fnv1a(data)
        atlases.append((name, w, h, hsh, len(data), cell, cell, source))
        for key, (cellname, index, tint) in keys.items():
            x, y = where[cellname]
            sprites.append((key, name, x, y, cell, cell, index, tint, "synthetic " + str(cellname)))
        parts.append("v1 %s %d 0 %s" % (hsh, len(data), base64.b64encode(data).decode()))
        return name, img, w, h

    out = []
    icons = map_icons()
    keys = {"map.icon.%d" % i: (i, i, "ffffffff") for i in icons}
    keys.update({k: (i, i, "ffffffff") for k, i in MAP_KEYS.items()})
    out.append(add("OrbitIcons", "synthetic OrbitIcons", icons, 32, 8, keys))
    nav = navball_icons()
    out.append(add("navBall_vectors", "synthetic navBall_vectors", nav, 64, 4,
                   {"navball." + k: (k, -1, "ffffffff") for k in nav}))
    way = waypoint_icons()
    out.append(add("waypoints", "synthetic waypoint icons", way, 32, 4, {"waypoint." + k: (k, -1, "ffffffff") for k in way}))
    atlases.sort()
    sprites.sort()
    text = "v1 gameart\n"
    for a in atlases:
        text += "atlas %s %d %d %s %d %d %d %s\n" % (esc(a[0]), a[1], a[2], a[3], a[4], a[5], a[6], esc(a[7]))
    for s in sprites:
        text += "sprite %s %s %d %d %d %d %d %s %s\n" % (esc(s[0]), esc(s[1]), s[2], s[3], s[4], s[5], s[6], s[7], esc(s[8]))
    return text, parts, out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--png", help="also save the atlases as PNG files in this folder")
    ap.add_argument("--check", action="store_true", help="exit 1 when the fixture differs (no write)")
    args = ap.parse_args()
    text, parts, images = build()
    fixture = text + "\n".join(parts) + "\n"
    if args.check:
        with open(FIXTURE, encoding="utf-8") as f:
            same = f.read() == fixture
        print("game_art_v1.txt " + ("up to date" if same else "differs: run tools/gameart/synthetic_atlas.py"))
        return 0 if same else 1
    with open(FIXTURE, "w", encoding="utf-8", newline="\n") as f:
        f.write(fixture)
    if args.png:
        os.makedirs(args.png, exist_ok=True)
        for name, img, w, h in images:
            with open(os.path.join(args.png, name + ".png"), "wb") as f:
                f.write(png(img, w, h))
    print("wrote", os.path.relpath(FIXTURE, ROOT), len(fixture), "bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
