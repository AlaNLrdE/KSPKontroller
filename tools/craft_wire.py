#!/usr/bin/env python3
"""Mesh dump of a stock KSP craft for the VESSEL wireframe's demo fixture (docs/hmi.rst "VESSEL wireframe").

Reads a .craft (read only, from the game install) and the Squad / SquadExpansion part configs and .mu models it
uses, places every part's enabled meshes in the root part's frame (as KSPSerialIO.Hmi's VesselViewReport does in
the game) and writes a JSON dump: per part its inverse stage, root flag, triangle meshes and engine, plus a launch
state (Vessel Viewer's fuel input from the craft's resources, engines of the first stage firing, centre of mass).
The plugin's own formatter turns the dump into the fixture, so the text is exactly what the game would send:

    python3 tools/craft_wire.py "$KSPDIR" "Ships/VAB/Kerbal X.craft" build/vessel-wire/kerbal_x.json
    dotnet build/plugin-shipreport-tests/bin/PluginShipReport.Tests/release/PluginShipReport.Tests.dll \
        --wire-dump build/vessel-wire/kerbal_x.json hmi-cpp/assets/vessel/demo_wire

Only derived line data of a stock craft goes into the repository (never meshes or mod assets). Stdlib only; the
.mu reader follows the format as the KSP community documents it (PartTools' writer, entry types 0-32).
"""
import json
import math
import os
import re
import struct
import sys

# ------------------------------------------------------------------------------------------- KSP config nodes


def parse_cfg(text):
    """A ConfigNode tree: {"values": [(key, value)], "nodes": [(name, node)]}."""
    root = {"values": [], "nodes": []}
    stack = [root]
    pending = None
    for raw in text.splitlines():
        line = raw.split("//", 1)[0].strip()
        while line:
            if line.startswith("{"):
                node = {"values": [], "nodes": []}
                stack[-1]["nodes"].append((pending or "", node))
                stack.append(node)
                pending = None
                line = line[1:].strip()
            elif line.startswith("}"):
                if len(stack) > 1:
                    stack.pop()
                line = line[1:].strip()
            else:
                cut = min([i for i in (line.find("{"), line.find("}")) if i >= 0], default=len(line))
                word, line = line[:cut].strip(), line[cut:].strip()
                if "=" in word:
                    key, value = word.split("=", 1)
                    stack[-1]["values"].append((key.strip(), value.strip()))
                    pending = None
                elif word:
                    pending = word
    return root


def value(node, key, default=None):
    for k, v in node["values"]:
        if k == key:
            return v
    return default


def children(node, name):
    return [n for k, n in node["nodes"] if k == name]


def vec(text, n):
    parts = [float(x) for x in text.split(",")]
    return (parts + [0.0] * n)[:n]


def index_parts(gamedata):
    """Part name (KSP's, '_' as '.') -> (cfg node, folder) over the stock part folders."""
    parts = {}
    for top in ("Squad", "SquadExpansion"):
        for folder, dirs, files in os.walk(os.path.join(gamedata, top)):
            deprecated = "zDeprecated" in folder  # old parts: only for names no current part has
            for f in files:
                if not f.endswith(".cfg"):
                    continue
                with open(os.path.join(folder, f), encoding="utf-8-sig", errors="replace") as fh:
                    tree = parse_cfg(fh.read())
                for part in children(tree, "PART"):
                    name = value(part, "name")
                    key = (name or "").replace("_", ".")
                    if name and (not deprecated or key not in parts):
                        if deprecated or key not in parts or "zDeprecated" in parts[key][1]:
                            parts[key] = (part, folder)
    return parts

# ------------------------------------------------------------------------------------------- .mu models


class Mu:
    """Reads a .mu model: the transform tree with each node's mesh (MeshFilter + MeshRenderer, or a skinned
    mesh) and layer. Everything else is read only to skip it."""

    def __init__(self, path):
        with open(path, "rb") as f:
            self.data = f.read()
        self.pos = 0
        magic, self.version = self.ints(2)
        if magic != 76543:
            raise ValueError("not a .mu model: " + path)
        self.string()
        self.root = self.node()

    def ints(self, n=1):
        v = struct.unpack_from("<%di" % n, self.data, self.pos)
        self.pos += 4 * n
        return v

    def int(self):
        return self.ints()[0]

    def floats(self, n):
        v = struct.unpack_from("<%df" % n, self.data, self.pos)
        self.pos += 4 * n
        return v

    def byte(self):
        self.pos += 1
        return self.data[self.pos - 1]

    def string(self):
        n = shift = 0
        while True:
            b = self.byte()
            n |= (b & 0x7F) << shift
            shift += 7
            if not b & 0x80:
                break
        s = self.data[self.pos:self.pos + n].decode("utf-8", "replace")
        self.pos += n
        return s

    def mesh(self):
        if self.int() != 13:
            raise ValueError("mesh start expected")
        count, _ = self.ints(2)
        verts, tris = [], []
        while True:
            kind = self.int()
            if kind == 22:
                return verts, tris
            if kind == 14:
                v = self.floats(3 * count)
                verts = [v[i:i + 3] for i in range(0, len(v), 3)]
            elif kind in (15, 16):
                self.pos += 8 * count
            elif kind == 17:
                self.pos += 12 * count
            elif kind == 18:
                self.pos += 16 * count
            elif kind == 19:
                n = self.int()
                tris.extend(self.ints(n))
            elif kind == 20:
                self.pos += 32 * count
            elif kind == 21:
                n = self.int()
                self.pos += 64 * n
            elif kind == 32:
                self.pos += 4 * count
            else:
                raise ValueError("mesh entry %d" % kind)

    def node(self):
        name = self.string()
        position, rotation, scale = self.floats(3), self.floats(4), self.floats(3)
        node = {"name": name, "pos": position, "rot": rotation, "scale": scale, "layer": 0, "mesh": None,
                "renderer": False, "children": []}
        while self.pos < len(self.data):
            kind = self.int()
            if kind == 0:
                node["children"].append(self.node())
            elif kind == 1:
                break
            elif kind == 24:
                self.string()
                node["layer"] = self.int()
            elif kind in (3, 25):
                if kind == 25:
                    self.byte()
                self.byte()
                self.mesh()
            elif kind in (4, 26):
                self.pos += (1 if kind == 26 else 0) + 16
            elif kind in (5, 27):
                self.pos += (1 if kind == 27 else 0) + 24
            elif kind in (6, 28):
                self.pos += (1 if kind == 28 else 0) + 24
            elif kind == 29:
                self.pos += 4 * 6 + 12 + 40
            elif kind == 7:
                node["mesh"] = self.mesh()
            elif kind == 8:
                if self.version > 0:
                    self.pos += 2
                n = self.int()
                self.pos += 4 * n
                node["renderer"] = True
            elif kind == 9:
                n = self.int()
                self.pos += 4 * n + 24 + 4 + 1
                for _ in range(self.int()):
                    self.string()
                node["mesh"] = self.mesh()
                node["renderer"] = True
            elif kind == 2:
                for _ in range(self.int()):  # clips
                    self.string()
                    self.pos += 24 + 4
                    for _ in range(self.int()):  # curves
                        self.string(), self.string()
                        curve_type = self.int()
                        wrap = self.ints(2)
                        keys = wrap[1] if curve_type == 8 else self.int()
                        self.pos += 20 * keys
                self.string()
                self.byte()
            elif kind == 30:
                self.pos += 4 + 16 + 4 + 1 + 16
            elif kind == 31:
                self.pos += 1 + 4 + 12 + 8 + 4 + 16 + 1 + 8 + 8 + 8 + 36 + 12 + 1 + 1 + 80 + 24 + 4 + 24 + 4 + 2 + 12 + 4 + 12 + 4
            elif kind == 23:
                self.pos += 4 + 4 + 4 + 16 + 4 + (4 if self.version > 1 else 0)
            elif kind in (10, 12):  # materials and textures come after the tree: nothing more to read
                self.pos = len(self.data)
            # Anything else is a stray 4-byte value some exporters write (old models carry one after the root
            # transform): skipped, as the reference importer does.
        return node

# ------------------------------------------------------------------------------------------- Unity transforms


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def quat_rotate(q, v):
    x, y, z, w = q
    vx, vy, vz = v
    tx, ty, tz = 2 * (y * vz - z * vy), 2 * (z * vx - x * vz), 2 * (x * vy - y * vx)
    return (vx + w * tx + (y * tz - z * ty), vy + w * ty + (z * tx - x * tz), vz + w * tz + (x * ty - y * tx))


def quat_inverse(q):
    return (-q[0], -q[1], -q[2], q[3])


def euler(deg):
    """Unity's Quaternion.Euler (z, then x, then y)."""
    x, y, z = [math.radians(d) / 2 for d in deg]
    qx, qy, qz = (math.sin(x), 0, 0, math.cos(x)), (0, math.sin(y), 0, math.cos(y)), (0, 0, math.sin(z), math.cos(z))
    return quat_mul(quat_mul(qy, qx), qz)


class Frame:
    """position + rotation * (scale * v): a Unity transform chain without shear."""

    def __init__(self, pos=(0, 0, 0), rot=(0, 0, 0, 1), scale=(1, 1, 1)):
        self.pos, self.rot, self.scale = tuple(pos), tuple(rot), tuple(scale)

    def child(self, pos, rot, scale):
        p = self.point(pos)
        return Frame(p, quat_mul(self.rot, rot), tuple(a * b for a, b in zip(self.scale, scale)))

    def point(self, v):
        s = (v[0] * self.scale[0], v[1] * self.scale[1], v[2] * self.scale[2])
        r = quat_rotate(self.rot, s)
        return (r[0] + self.pos[0], r[1] + self.pos[1], r[2] + self.pos[2])

    def direction(self, v):
        return quat_rotate(self.rot, v)

# ------------------------------------------------------------------------------------------- the craft


def craft_parts(path):
    with open(path, encoding="utf-8-sig", errors="replace") as f:
        return children(parse_cfg(f.read()), "PART")


SKIPPED = ("launchClamp1", "fuelLine", "strutConnector")  # ground equipment; compound parts (outside colliders)


def dump(ksp, craft_path):
    gamedata = os.path.join(ksp, "GameData")
    library = index_parts(gamedata)
    crafted = craft_parts(os.path.join(ksp, craft_path))
    root_pos = vec(value(crafted[0], "pos"), 3)
    root_rot = quat_inverse(vec(value(crafted[0], "rot"), 4))
    models = {}
    parts, engines, masses = [], [], []
    max_stage = 0
    for index, cp in enumerate(crafted):
        name = re.sub(r"_\d+$", "", value(cp, "part"))
        if name in SKIPPED or name not in library:
            if name not in SKIPPED:
                print("skipped (not a stock part):", name, file=sys.stderr)
            continue
        cfg, folder = library[name]
        stage = int(value(cp, "istg", "0"))
        max_stage = max(max_stage, stage)
        world = Frame(vec(value(cp, "pos"), 3), vec(value(cp, "rot"), 4), vec(value(cp, "mir", "1,1,1"), 3))
        rel = Frame(quat_rotate(root_rot, [a - b for a, b in zip(world.pos, root_pos)]), quat_mul(root_rot, world.rot),
                    world.scale)
        rescale = float(value(cfg, "rescaleFactor", "1.25"))
        model_frame = rel.child((0, 0, 0), (0, 0, 0, 1), (rescale, rescale, rescale))
        # Disabled GameObjects: the chosen variant's, and engine shrouds with nothing below (ModuleJettison).
        hidden = set()
        attached = {a.split(",")[0] for k, a in cp["values"] if k == "attN"}
        chosen = None
        for m in children(cp, "MODULE"):
            if value(m, "name") == "ModulePartVariants":
                chosen = value(m, "selectedVariant")
        for m in children(cfg, "MODULE"):
            kind = value(m, "name")
            if kind == "ModulePartVariants":
                variants = children(m, "VARIANT")
                pick = next((v for v in variants if value(v, "name") == chosen), None)
                if pick is None:
                    pick = next((v for v in variants if value(v, "name") == value(m, "baseVariant")), None)
                for g in children(pick, "GAMEOBJECTS") if pick else []:
                    hidden.update(k for k, v in g["values"] if v.strip().lower() == "false")
            elif kind == "ModuleJettison" and value(m, "bottomNodeName", "bottom") not in attached:
                hidden.update(n.strip() for n in value(m, "jettisonName", "").split(","))
        meshes, transforms = [], {}

        def walk(node, frame, parent_hidden, top=False):
            # KSP replaces a model's root transform with the MODEL node's position, rotation and scale.
            here = frame if top else frame.child(node["pos"], node["rot"], node["scale"])
            gone = parent_hidden or node["name"] in hidden
            transforms.setdefault(node["name"], here)
            if node["mesh"] and node["renderer"] and not gone and node["layer"] != 1:
                verts, tris = node["mesh"]
                meshes.append({"v": [round(c, 5) for p in verts for c in here.point(p)], "t": list(tris)})
            for c in node["children"]:
                walk(c, here, gone)

        model_nodes = children(cfg, "MODEL")
        if model_nodes:
            for mn in model_nodes:
                path = os.path.join(gamedata, value(mn, "model") + ".mu")
                frame = model_frame.child(vec(value(mn, "position", "0,0,0"), 3), euler(vec(value(mn, "rotation", "0,0,0"), 3)),
                                          vec(value(mn, "scale", "1,1,1"), 3))
                if path not in models:
                    models[path] = Mu(path).root
                walk(models[path], frame, False, True)
        else:
            path = os.path.join(folder, value(cfg, "mesh", "model.mu"))
            if not os.path.isfile(path):  # KSP takes the folder's model when the legacy mesh= names none
                path = os.path.join(folder, sorted(f for f in os.listdir(folder) if f.endswith(".mu"))[0])
            if path not in models:
                models[path] = Mu(path).root
            walk(models[path], model_frame, False, True)
        part = {"stage": stage, "root": index == 0, "meshes": meshes, "engines": []}
        resources = [(float(value(r, "amount", "0")), float(value(r, "maxAmount", "0"))) for r in children(cp, "RESOURCE")]
        dry = float(value(cfg, "mass", "0"))
        wet = dry + sum(a for a, _ in resources) * 0.005
        masses.append((wet, rel.pos))
        for m in children(cfg, "MODULE"):
            if value(m, "name") in ("ModuleEngines", "ModuleEnginesFX"):
                t = transforms.get(value(m, "thrustVectorTransformName", "thrustTransform"))
                if t is None:
                    break
                props = [value(p, "name") for p in children(m, "PROPELLANT")]
                part["engines"].append({"pos": list(t.pos),
                                        "dir": list(t.direction((0, 0, 1))), "props": props,
                                        "stage": stage, "offset": math.sqrt(dry)})
                engines.append(part["engines"][-1])
                break
        part["fuel"] = resources
        parts.append(part)
    total = sum(m for m, _ in masses) or 1
    com = [sum(m * p[i] for m, p in masses) / total for i in range(3)]
    firing = max((e["stage"] for e in engines), default=-1)
    for e in engines:
        e["thrust"] = 1.0 if e["stage"] == firing else 0.0
    return {"stages": max_stage + 1, "parts": parts, "com": com}


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    data = dump(argv[1], argv[2])
    os.makedirs(os.path.dirname(os.path.abspath(argv[3])), exist_ok=True)
    with open(argv[3], "w", encoding="utf-8") as f:
        json.dump(data, f)
    edges = sum(len(m["t"]) for p in data["parts"] for m in p["meshes"]) // 2
    print("%d parts, %d engines, about %d triangle edges -> %s" % (
        len(data["parts"]), sum(len(p["engines"]) for p in data["parts"]), edges, argv[3]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
