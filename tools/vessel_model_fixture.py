#!/usr/bin/env python3
"""Build the --demo 3D vessel model (hmi-cpp/tests/data/vessel_model_kerbal_x_v1.txt) from the Kerbal X wireframe.

A SYNTHETIC model, stdlib only: no game mesh or texture enters the repository. Each part of the wireframe fixture
(vessel_wire_kerbal_x_v1.txt, derived line data of the stock craft) becomes a simple solid fitted to its points: a
lathe about the part's own vertical axis (radius per height band) or, for a flat part (fins, struts), an oriented
box. Mirror-symmetric copies produce identical local meshes and so share one key, placed with their own transforms.
Five generated 64 x 64 textures (tank bands, pod panels, engine metal, fin, plain metal) give the HMI something to
sample. Written with kspsim's copy of the format (tools/kspsim/vesselmodel.py).

    python3 tools/vessel_model_fixture.py            # rewrites the fixture
    python3 tools/vessel_model_fixture.py --check    # exit 1 when the file differs
"""
from __future__ import annotations

import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from kspsim import vesselmodel as vm  # noqa: E402

DATA = vm.FIXTURES
SEGMENTS = 20


def parse_wire(text: str):
    """[(stage, root, [(x, y, z) m], has_engine)] in part order."""
    parts = []
    for line in text.split("\n"):
        if line.startswith("p="):
            stage, root = line[2:].split(",")
            parts.append([int(stage), root == "1", [], False])
        elif line.startswith("x=") and parts and line[2:]:
            parts[-1][2] = [tuple(int(c) / 100.0 for c in p.split(":")) for p in line[2:].split(",")]
        elif line.startswith("g=") and parts:
            parts[-1][3] = True
    return parts


def outward(positions, tris, centre):
    """Unity's front face for every triangle: Cross(b - a, c - a) pointing away from `centre`."""
    out = []
    for i in range(0, len(tris), 3):
        a, b, c = tris[i:i + 3]
        pa, pb, pc = positions[a], positions[b], positions[c]
        e1 = [pb[k] - pa[k] for k in range(3)]
        e2 = [pc[k] - pa[k] for k in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        m = [(pa[k] + pb[k] + pc[k]) / 3 - centre[k] for k in range(3)]
        out += [a, b, c] if n[0] * m[0] + n[1] * m[1] + n[2] * m[2] >= 0 else [a, c, b]
    return out


def smooth_normals(positions, tris):
    acc = [[0.0, 0.0, 0.0] for _ in positions]
    for i in range(0, len(tris), 3):
        a, b, c = tris[i:i + 3]
        pa, pb, pc = positions[a], positions[b], positions[c]
        e1 = [pb[k] - pa[k] for k in range(3)]
        e2 = [pc[k] - pa[k] for k in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        for v in (a, b, c):
            for k in range(3):
                acc[v][k] += n[k]
    out = []
    for n in acc:
        length = math.sqrt(sum(c * c for c in n)) or 1.0
        out.append(tuple(c / length for c in n))
    return out


def lathe(profile):
    """A closed solid of revolution: profile [(radius, y)] bottom-up, SEGMENTS + 1 columns (UV seam), flat caps."""
    pos, uv, tris = [], [], []
    rings = len(profile)
    top = profile[-1][1] or 1.0
    for r, (radius, y) in enumerate(profile):
        for k in range(SEGMENTS + 1):
            a = 2 * math.pi * k / SEGMENTS
            pos.append((round(radius * math.cos(a), 4), round(y, 4), round(radius * math.sin(a), 4)))
            uv.append((k / SEGMENTS, y / top))
    cols = SEGMENTS + 1
    for r in range(rings - 1):
        for k in range(SEGMENTS):
            a, b = r * cols + k, r * cols + k + 1
            tris += [a, a + cols, b + cols, a, b + cols, b]
    for ring in (0, rings - 1):  # caps with their own vertices (flat normals)
        radius, y = profile[ring]
        if radius < 0.02:
            continue
        centre = len(pos)
        pos.append((0.0, round(y, 4), 0.0))
        uv.append((0.5, 0.5))
        for k in range(SEGMENTS + 1):
            a = 2 * math.pi * k / SEGMENTS
            pos.append((round(radius * math.cos(a), 4), round(y, 4), round(radius * math.sin(a), 4)))
            uv.append((0.5 + 0.45 * math.cos(a), 0.5 + 0.45 * math.sin(a)))
        for k in range(SEGMENTS):
            tris += [centre, centre + 1 + k, centre + 2 + k]
    tris = outward(pos, tris, (0.0, top / 2, 0.0))
    return pos, uv, tris


def box(sx, sy, sz):
    """A box from (0, 0, 0) to (sx, sy, sz) with its own vertices per face."""
    corners = [(x * sx, y * sy, z * sz) for z in (0, 1) for y in (0, 1) for x in (0, 1)]
    faces = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]
    pos, uv, tris = [], [], []
    for f in faces:
        base = len(pos)
        for i, c in enumerate(f):
            pos.append(tuple(round(v, 4) for v in corners[c]))
            uv.append(((0, 1, 1, 0)[i], (0, 0, 1, 1)[i]))
        tris += [base, base + 1, base + 2, base, base + 2, base + 3]
    return pos, uv, outward(pos, tris, (sx / 2, sy / 2, sz / 2))


def fit(points):
    """A local mesh and its 3x4 transform (row-major, metres) for one part's points."""
    n = len(points)
    cx = sum(p[0] for p in points) / n
    cz = sum(p[2] for p in points) / n
    y0, y1 = min(p[1] for p in points), max(p[1] for p in points)
    sxx = sum((p[0] - cx) ** 2 for p in points) / n
    szz = sum((p[2] - cz) ** 2 for p in points) / n
    sxz = sum((p[0] - cx) * (p[2] - cz) for p in points) / n
    angle = 0.5 * math.atan2(2 * sxz, sxx - szz)
    ax, az = math.cos(angle), math.sin(angle)       # principal axis in x/z
    bx, bz = -az, ax                                # its perpendicular (det +1 with y)
    pa = [(p[0] - cx) * ax + (p[2] - cz) * az for p in points]
    pb = [(p[0] - cx) * bx + (p[2] - cz) * bz for p in points]
    ea, eb = max(pa) - min(pa), max(pb) - min(pb)
    if ea > 0.15 and eb < 0.3 * ea:  # flat: an oriented box
        t = max(eb, 0.04)
        mesh = box(round(ea, 3), round(y1 - y0, 3), round(t, 3))
        ox = cx + min(pa) * ax + (min(pb) + (eb - t) / 2) * bx
        oz = cz + min(pa) * az + (min(pb) + (eb - t) / 2) * bz
        return mesh, [ax, 0, bx, 0, 1, 0, az, 0, bz, ox, y0, oz]
    height = y1 - y0
    levels = max(2, min(10, int(round(height / 0.18)) + 1))
    band = height / (levels - 1) * 0.75 if height > 0 else 1.0
    profile = []
    for i in range(levels):
        y = y0 + height * i / (levels - 1)
        near = [math.hypot(p[0] - cx, p[2] - cz) for p in points if abs(p[1] - y) <= band]
        profile.append(max(near) if near else None)
    for i, r in enumerate(profile):  # fill gaps from the neighbours
        if r is None:
            known = [v for v in profile if v is not None] or [0.1]
            profile[i] = sum(known) / len(known)
    prof = [(round(max(0.01, r), 2), round(height * i / (levels - 1), 3)) for i, r in enumerate(profile)]
    return lathe(prof), [1, 0, 0, 0, 1, 0, 0, 0, 1, round(cx, 3), round(y0, 3), round(cz, 3)]


def texture(kind: str, size: int = 64) -> bytes:
    """Generated RGB rows (bottom-up): tank, pod, engine, fin, metal."""
    rgb = bytearray()
    for y in range(size):
        for x in range(size):
            u, v = x / size, y / size
            if kind == "tank":  # white with black bands, a seam line
                dark = 0.42 < v < 0.58 and (u < 0.25 or 0.5 <= u < 0.75)
                c = (28, 28, 30) if dark else (236, 236, 232)
                if x % 16 == 0:
                    c = tuple(int(ch * 0.8) for ch in c)
            elif kind == "pod":  # grey panels with darker seams and a window band
                seam = x % 16 == 0 or y % 16 == 0
                c = (70, 74, 80) if 0.6 < v < 0.7 and (x // 8) % 4 == 1 else (120, 124, 128) if seam else (170, 172, 176)
            elif kind == "engine":  # dark metal with vertical grooves, brighter toward the top
                g = 60 + int(70 * v) - (25 if x % 8 < 2 else 0)
                c = (g, g, g + 6)
            elif kind == "fin":  # white with a red tip
                c = (200, 40, 30) if u > 0.8 else (230, 230, 226)
            else:  # metal
                g = 150 + (12 if (x // 8 + y // 8) % 2 else 0)
                c = (g, g, g)
            rgb += bytes(c)
    return bytes(rgb)


def build() -> str:
    with open(os.path.join(DATA, "vessel_wire_kerbal_x_v1.txt"), encoding="ascii") as f:
        wire = f.read()
    revision = int(vm.header(wire)["rev"])
    parts = parse_wire(wire)
    textures = {k: vm.texture_text(64, 64, texture(k)) for k in ("tank", "pod", "engine", "fin", "metal")}
    instances, meshes, tris, used = [], {}, {}, []
    for index, (_, root, points, engine) in enumerate(parts):
        if len(points) < 3:
            continue
        (pos, uv, t), matrix = fit(points)
        key, text = vm.mesh_text(pos, smooth_normals(pos, t), uv, [t])
        if key not in meshes:
            meshes[key], tris[key] = text, len(t) // 3
        flat = matrix[0] != 1 or matrix[8] != 1
        kind = "pod" if root else "engine" if engine else "fin" if flat else "tank" if len(points) > 60 else "metal"
        tkey = textures[kind][0]
        if tkey not in used:
            used.append(tkey)
        instances.append((index, key, matrix, [(tkey, 0xFFFFFF)]))
    by_key = {k: text for k, text in textures.values()}
    return (vm.manifest(revision, len(parts), instances, tris) + "".join(meshes.values()) +
            "".join(by_key[k] for k in used))


def main() -> int:
    path = os.path.join(DATA, "vessel_model_kerbal_x_v1.txt")
    text = build()
    if "--check" in sys.argv:
        with open(path, encoding="ascii") as f:
            same = f.read() == text
        print("vessel_model_kerbal_x_v1.txt is %s" % ("current" if same else "OUT OF DATE"))
        return 0 if same else 1
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(text)
    b = vm.Bundle(text)
    print("%s: %d instances, %d meshes, %d textures, %s, %d chars" % (
        path, len(b.instances()), len(b.meshes), len(b.textures), vm.header(text)["tris"] + " triangles", len(text)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
