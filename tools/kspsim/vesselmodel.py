"""The 3D vessel model's text format v1 (docs/hmi.rst "VESSEL 3D model"), kspsim's copy.

KSPSerialIO.Hmi's VesselModelFormat.cs writes it; hmi-cpp/src/vesselmodel.cpp reads it. Three kinds of text, each
starting with a "v=1 ..." header line: the manifest (placed meshes of one revision), a mesh (keyed by FNV-1a 64 of
everything after its header line) and a texture (keyed by FNV-1a 64 of its BMP bytes). A *bundle* (the fixtures in
hmi-cpp/tests/data) is the manifest followed by every mesh and texture text it names. Stdlib only.
"""
from __future__ import annotations

import base64
import math
import os
import struct

FIXTURES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "hmi-cpp", "tests", "data")


def fnv64(data: bytes) -> str:
    """FNV-1a 64, 16 lowercase hex digits."""
    h = 0xCBF29CE484222325
    for b in data:
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h


def round_away(v: float) -> int:
    """C#'s Math.Round(v, MidpointRounding.AwayFromZero)."""
    return int(math.floor(abs(v) + 0.5)) * (1 if v >= 0 else -1)


def f32(v: float) -> float:
    """The float32 the plugin holds."""
    return struct.unpack("<f", struct.pack("<f", v))[0]


def mesh_text_quantized(bounds, positions, normals, uvs, submeshes) -> tuple[str, str]:
    """A mesh text from already quantized values: bounds (6 ints, micrometres), positions (q, q, q) 0..65535,
    normals (n, n, n) or [], uvs (u, v) or [], submeshes [[a, b, c, ...], ...]. Returns (key, text)."""
    lines = ["b=" + ":".join(str(v) for v in bounds),
             "p=" + ",".join("%d:%d:%d" % p for p in positions),
             "n=" + ",".join("%d:%d:%d" % n for n in normals),
             "u=" + ",".join("%d:%d" % u for u in uvs)]
    for s in submeshes:
        lines.append("t=" + ",".join("%d:%d:%d" % (s[i], s[i + 1], s[i + 2]) for i in range(0, len(s) - 2, 3)))
    body = "\n".join(lines) + "\n"
    key = fnv64(body.encode("ascii"))
    tris = sum(len(s) // 3 for s in submeshes)
    return key, "v=1 mesh=%s verts=%d tris=%d subs=%d\n%s" % (key, len(positions), tris, len(submeshes), body)


def mesh_text(positions, normals, uvs, submeshes) -> tuple[str, str]:
    """A mesh text from float positions [(x, y, z)], normals [(x, y, z)] or None, uvs [(u, v)] or None, as the
    plugin quantizes them (float32 values, micrometre bounds, 16-bit positions, normals x127, UVs x4096)."""
    pos = [tuple(f32(c) for c in p) for p in positions]
    lo, hi = [], []
    for a in range(3):
        vals = [p[a] * 1e6 for p in pos] or [0.0]
        lo.append(int(math.floor(max(-1e15, min(1e15, min(vals))))))
        hi.append(int(math.ceil(max(-1e15, min(1e15, max(vals))))))
    q = []
    for p in pos:
        row = []
        for a in range(3):
            span = hi[a] - lo[a]
            row.append(max(0, min(65535, round_away((p[a] * 1e6 - lo[a]) / span * 65535.0))) if span > 0 else 0)
        q.append(tuple(row))
    nq = [tuple(max(-127, min(127, round_away(f32(c) * 127.0))) for c in n) for n in normals] if normals else []
    uq = [tuple(round_away(f32(c) * 4096.0) for c in u) for u in uvs] if uvs else []
    return mesh_text_quantized(lo + hi, q, nq, uq, submeshes)


def bmp(w: int, h: int, rgb: bytes) -> bytes:
    """A 24-bit BMP (rows bottom-up, padded to 4 bytes) of RGB rows given bottom-up."""
    row = (w * 3 + 3) & ~3
    out = bytearray(54 + row * h)
    out[0:2] = b"BM"
    struct.pack_into("<IHHI", out, 2, len(out), 0, 0, 54)
    struct.pack_into("<IiiHHIIiiII", out, 14, 40, w, h, 1, 24, 0, row * h, 2835, 2835, 0, 0)
    for y in range(h):
        for x in range(w):
            s, d = (y * w + x) * 3, 54 + y * row + x * 3
            out[d], out[d + 1], out[d + 2] = rgb[s + 2], rgb[s + 1], rgb[s]
    return bytes(out)


def texture_text(w: int, h: int, rgb: bytes) -> tuple[str, str]:
    data = bmp(w, h, rgb)
    key = fnv64(data)
    return key, "v=1 texture=%s w=%d h=%d\nd=%s\n" % (key, w, h, base64.b64encode(data).decode("ascii"))


def manifest(revision: int, parts: int, instances, mesh_tris: dict) -> str:
    """instances: [(part, mesh key, 12 floats (row-major 3x3, translation m), [(texture key or "-", 0xRRGGBB)])]."""
    meshes, textures, tris, lines = set(), set(), 0, []
    for part, key, m, mats in instances:
        meshes.add(key)
        tris += mesh_tris.get(key, 0)
        rot = ":".join(str(round_away(v * 10000.0)) for v in m[:9])
        tr = ":".join(str(round_away(v * 1000.0)) for v in m[9:])
        for t, _ in mats:
            if t != "-":
                textures.add(t)
        lines.append("i=%d,%s,%s,%s,%s\n" % (part, key, rot, tr, ";".join("%s/%06x" % (t, c & 0xFFFFFF) for t, c in mats)))
    return "v=1 rev=%d parts=%d instances=%d meshes=%d textures=%d tris=%d\n%s" % (
        revision, parts, len(instances), len(meshes), len(textures), tris, "".join(lines))


def split_bundle(text: str) -> list[str]:
    """The texts of a bundle, each from its "v=1 " header line to the next one."""
    blocks, cur = [], []
    for line in text.replace("\r\n", "\n").split("\n"):
        if line.startswith("v=1 ") and cur:
            blocks.append("\n".join(cur) + "\n")
            cur = []
        if line:
            cur.append(line)
    if cur:
        blocks.append("\n".join(cur) + "\n")
    return blocks


def header(text: str) -> dict:
    first = text.split("\n", 1)[0]
    return dict(f.split("=", 1) for f in first.split(" ") if "=" in f)


class Bundle:
    """A parsed bundle: the manifest and the mesh and texture texts by key (keys checked against their content)."""

    def __init__(self, text: str):
        blocks = split_bundle(text)
        if not blocks or "rev" not in header(blocks[0]):
            raise ValueError("no manifest")
        self.manifest = blocks[0]
        self.meshes: dict[str, str] = {}
        self.textures: dict[str, str] = {}
        for b in blocks[1:]:
            h = header(b)
            if "mesh" in h:
                if fnv64(b.split("\n", 1)[1].encode("ascii")) != h["mesh"]:
                    raise ValueError("mesh %s: key is not its hash" % h["mesh"])
                self.meshes[h["mesh"]] = b
            elif "texture" in h:
                data = base64.b64decode(b.split("\n")[1][2:])
                if fnv64(data) != h["texture"]:
                    raise ValueError("texture %s: key is not its hash" % h["texture"])
                self.textures[h["texture"]] = b

    def instances(self) -> list[tuple[int, str, list[int], list[str]]]:
        out = []
        for line in self.manifest.split("\n")[1:]:
            if line.startswith("i="):
                part, key, rot, tr, mats = line[2:].split(",")
                out.append((int(part), key, [int(v) for v in (rot + ":" + tr).split(":")],
                            [m.split("/")[0] for m in mats.split(";")]))
        return out

    def missing(self) -> list[str]:
        """Keys the manifest names that the bundle does not carry."""
        want = []
        for _, key, _, textures in self.instances():
            want.append(key)
            want.extend(t for t in textures if t != "-")
        return [k for k in dict.fromkeys(want) if k not in self.meshes and k not in self.textures]


def parse_mesh_quantized(text: str):
    """(bounds, positions, normals, uvs, submeshes) of a mesh text, as written (round trip of mesh_text_quantized)."""
    lines = text.split("\n")[1:]
    kinds = {}
    subs = []
    for line in lines:
        if line.startswith("t="):
            subs.append([int(v) for tri in line[2:].split(",") if tri for v in tri.split(":")])
        elif len(line) > 1 and line[1] == "=":
            kinds[line[0]] = line[2:]
    tup = lambda s: [tuple(int(v) for v in item.split(":")) for item in s.split(",") if item] if s else []
    return ([int(v) for v in kinds["b"].split(":")], tup(kinds.get("p", "")), tup(kinds.get("n", "")),
            tup(kinds.get("u", "")), subs)


_cache: dict[str, Bundle] = {}


def fixture(name: str = "vessel_model_kerbal_x_v1.txt") -> Bundle:
    """A bundle from hmi-cpp/tests/data, parsed once (kspsim serves the Kerbal X one)."""
    if name not in _cache:
        with open(os.path.join(FIXTURES, name), encoding="ascii") as f:
            _cache[name] = Bundle(f.read())
    return _cache[name]
