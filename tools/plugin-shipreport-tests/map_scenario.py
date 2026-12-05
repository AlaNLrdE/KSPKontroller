"""The MAP VIEW fixture's synthetic game (docs/hmi.rst "MAP VIEW scene"): Kerbol, Kerbin, the Mun and Minmus on
their stock orbits, the active vessel in a 100 km Kerbin orbit with a maneuver node that sends it past the Mun (a
patched-conic flight plan: transfer, Mun flyby, back around Kerbin), a target station, other vessels and a landed
flag. Computed here once with plain two-body arithmetic in KSP's inertial frame (right-handed, z north) and written
as C# (MapViewSample.cs), which MapViewTests formats into hmi-cpp/tests/data/map_view_v1.txt, the fixture the HMI
parser, its --demo and kspsim share. Run it again only to change the scenario:

    python3 tools/plugin-shipreport-tests/map_scenario.py > tools/plugin-shipreport-tests/MapViewSample.cs
"""
import math

UT = 1_000_000.0
KERBOL_MU, KERBIN_MU, MUN_MU, MINMUS_MU = 1.1723328e18, 3.5316e12, 6.5138398e10, 1.7658e9
MUN_SOI, MINMUS_SOI, KERBIN_SOI = 2_429_559.1, 2_247_428.4, 84_159_286.0


def add(a, b): return tuple(x + y for x, y in zip(a, b))
def sub(a, b): return tuple(x - y for x, y in zip(a, b))
def mul(a, k): return tuple(x * k for x in a)
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def norm(a): return math.sqrt(dot(a, a))
def unit(a): return mul(a, 1 / norm(a))


def rot_z(v, a):
    c, s = math.cos(a), math.sin(a)
    return (c * v[0] - s * v[1], s * v[0] + c * v[1], v[2])


def rot_x(v, a):
    c, s = math.cos(a), math.sin(a)
    return (v[0], c * v[1] - s * v[2], s * v[1] + c * v[2])


class Orbit:
    """Elements in degrees / radians as KSP keeps them; p and q span the plane (periapsis, 90 degrees ahead)."""

    def __init__(self, body, mu, sma, ecc, inc, lan, argpe, mna, epoch):
        self.body, self.mu, self.sma, self.ecc = body, mu, sma, ecc
        self.inc, self.lan, self.argpe, self.mna, self.epoch = inc, lan, argpe, mna, epoch
        frame = lambda v: rot_z(rot_x(rot_z(v, math.radians(argpe)), math.radians(inc)), math.radians(lan))
        self.p, self.q = frame((1, 0, 0)), frame((0, 1, 0))

    def n(self): return math.sqrt(self.mu / abs(self.sma) ** 3)

    def nu_at(self, ut):
        e, m = self.ecc, self.mna + self.n() * (ut - self.epoch)
        if e < 1:
            m = math.remainder(m, 2 * math.pi)
            E = m if e < .8 else math.pi
            for _ in range(80):
                E -= (E - e * math.sin(E) - m) / (1 - e * math.cos(E))
            return 2 * math.atan2(math.sqrt(1 + e) * math.sin(E / 2), math.sqrt(1 - e) * math.cos(E / 2))
        H = math.asinh(m / e)
        for _ in range(80):
            H -= (e * math.sinh(H) - H - m) / (e * math.cosh(H) - 1)
        return 2 * math.atan(math.sqrt((e + 1) / (e - 1)) * math.tanh(H / 2))

    def state(self, ut):
        nu = self.nu_at(ut)
        pl = self.sma * (1 - self.ecc ** 2)
        r = pl / (1 + self.ecc * math.cos(nu))
        pos = add(mul(self.p, r * math.cos(nu)), mul(self.q, r * math.sin(nu)))
        k = math.sqrt(self.mu / pl)
        vel = add(mul(self.p, -k * math.sin(nu)), mul(self.q, k * (self.ecc + math.cos(nu))))
        return pos, vel


def from_state(body, mu, pos, vel, ut):
    """KSP's elements from a state vector (as Orbit.UpdateFromStateVectors), epoch = ut."""
    h = cross(pos, vel)
    r, v2 = norm(pos), dot(vel, vel)
    ev = mul(sub(mul(pos, v2 - mu / r), mul(vel, dot(pos, vel))), 1 / mu)
    e = norm(ev)
    sma = 1 / (2 / r - v2 / mu)
    inc = math.degrees(math.acos(h[2] / norm(h)))
    node = cross((0, 0, 1), h)
    lan = math.degrees(math.atan2(node[1], node[0])) % 360 if norm(node) > 1e-9 else 0.0
    nodeu = unit(node) if norm(node) > 1e-9 else (1, 0, 0)
    argpe = math.degrees(math.atan2(dot(cross(nodeu, ev), unit(h)), dot(nodeu, ev))) % 360
    nu = math.atan2(dot(cross(ev, pos), unit(h)), dot(ev, pos))
    if e < 1:
        E = 2 * math.atan2(math.sqrt(1 - e) * math.sin(nu / 2), math.sqrt(1 + e) * math.cos(nu / 2))
        mna = E - e * math.sin(E)
    else:
        H = 2 * math.atanh(math.sqrt((e - 1) / (e + 1)) * math.tan(nu / 2))
        mna = e * math.sinh(H) - H
    return Orbit(body, mu, sma, e, inc, lan, argpe, mna, ut)


# ---------------------------------------------------------------------------------------------- the system
kerbin = Orbit("Kerbol", KERBOL_MU, 13_599_840_256.0, 0.0, 0.0, 0.0, 0.0, 3.14, 0.0)
minmus = Orbit("Kerbin", KERBIN_MU, 47_000_000.0, 0.0, 6.0, 78.0, 38.0, 0.9, 0.0)
vessel = Orbit("Kerbin", KERBIN_MU, 700_000.0, 0.0, 0.0, 0.0, 0.0, 0.25, UT)

# The burn ten minutes from now, prograde, to a 12,800 km apoapsis; the Mun placed so that it meets it.
NODE_UT = UT + 600.0
r0, rv0 = vessel.state(NODE_UT)
ra = 12_800_000.0
dv = math.sqrt(KERBIN_MU / 700_000) * (math.sqrt(2 * ra / (700_000 + ra)) - 1)
transfer = from_state("Kerbin", KERBIN_MU, r0, add(rv0, mul(unit(rv0), dv)), NODE_UT)
t_apo = NODE_UT + math.pi / transfer.n()
apo_dir = unit(transfer.state(t_apo)[0])
lead = 2.2e3  # the Mun reaches the apoapsis direction a little after the vessel: an encounter, not a collision
mun_n = math.sqrt(KERBIN_MU / 12_000_000.0 ** 3)
mun_angle = math.atan2(apo_dir[1], apo_dir[0]) - mun_n * (t_apo + lead) + .02
mun = Orbit("Kerbin", KERBIN_MU, 12_000_000.0, 0.0, 0.0, 0.0, 0.0, math.remainder(mun_angle, 2 * math.pi), 0.0)


def find(f, t0, t1, steps=4000):
    """First time in [t0, t1] where f changes sign, refined by bisection."""
    prev = f(t0)
    for i in range(1, steps + 1):
        t = t0 + (t1 - t0) * i / steps
        cur = f(t)
        if (prev < 0) != (cur < 0):
            a, b = t - (t1 - t0) / steps, t
            for _ in range(80):
                m = (a + b) / 2
                if (f(a) < 0) != (f(m) < 0): b = m
                else: a = m
            return (a + b) / 2
        prev = cur
    raise SystemExit("no crossing")


t_in = find(lambda t: norm(sub(transfer.state(t)[0], mun.state(t)[0])) - MUN_SOI, NODE_UT, NODE_UT + 2 * math.pi / transfer.n())
pv, vv = transfer.state(t_in)
pm, vm = mun.state(t_in)
flyby = from_state("Mun", MUN_MU, sub(pv, pm), sub(vv, vm), t_in)
t_out = find(lambda t: norm(flyby.state(t)[0]) - MUN_SOI, t_in + 60, t_in + 4e5)
pf, vf = flyby.state(t_out)
pm, vm = mun.state(t_out)
after = from_state("Kerbin", KERBIN_MU, add(pf, pm), add(vf, vm), t_out)

station = Orbit("Kerbin", KERBIN_MU, 850_000.0, 0.001, 5.0, 40.0, 10.0, 2.9, UT)
debris = Orbit("Kerbin", KERBIN_MU, 680_000.0, 0.04, 1.5, 300.0, 120.0, 4.0, UT)
probe = Orbit("Mun", MUN_MU, 260_000.0, 0.02, 85.0, 15.0, 0.0, 1.0, UT)


def approach(a, b, t0, t1, steps=20000):
    best = (1e30, t0)
    for i in range(steps + 1):
        t = t0 + (t1 - t0) * i / steps
        best = min(best, (norm(sub(a.state(t)[0], b.state(t)[0])), t))
    return best[1]


# KSP's closest approach to the target on the current patch: within one orbit from now.
ca_ut = approach(vessel, station, UT, UT + 2 * math.pi / vessel.n())

KERBIN_DAY, MUN_DAY = 21_549.425, 138_984.38


def spin_axes(angle):
    return (0.0, 0.0, 1.0), (math.cos(angle), math.sin(angle), 0.0), (-math.sin(angle), math.cos(angle), 0.0)


def body_pos(name, ut):
    k = kerbin.state(ut)[0]
    if name == "Kerbol": return (0.0, 0.0, 0.0)
    if name == "Kerbin": return k
    return add(k, {"Mun": mun, "Minmus": minmus}[name].state(ut)[0])


def cs(x):
    s = repr(float(x))
    return s if "e" not in s and "inf" not in s and "nan" not in s else s.replace("inf", "double.PositiveInfinity")


def v3(v): return "new MapViewFormat.V3(%s, %s, %s)" % tuple(cs(x) for x in v)


def orbit(o):
    return ("new MapViewFormat.OrbitData { Body = \"%s\", Sma = %s, Ecc = %s, Inc = %s, Lan = %s, ArgPe = %s, "
            "MeanAtEpoch = %s, Epoch = %s, P = %s, Q = %s }") % (o.body, cs(o.sma), cs(o.ecc), cs(o.inc), cs(o.lan),
                                                             cs(o.argpe), cs(o.mna), cs(o.epoch), v3(o.p), v3(o.q))


out = ["// Generated by map_scenario.py: the MAP VIEW fixture's synthetic game (do not edit by hand).",
       "using KSPSerialIO.Hmi;", "", "internal static partial class Program", "{",
       "    public static MapViewFormat.MapData SampleMap()", "    {",
       "        var d = new MapViewFormat.MapData { Rev = 7, Ut = %s, Warp = 1, Paused = false, Scene = \"flight\", "
       "Sun = \"Kerbol\", Filter = -1, BuildMs = 0.8 };" % cs(UT),
       "        d.PatchColors.AddRange(new[] { \"4dd2ff\", \"ffa13a\", \"c45cff\", \"ffe24a\", \"5cff8a\" });",
       "        d.TargetColors.AddRange(new[] { \"ff5ad7\", \"ff9ce9\", \"b04dff\" });"]
# Camera: on the vessel, 35 degrees above the equator, 9,000 km away.
pv_now = vessel.state(UT)[0]
pivot = add(body_pos("Kerbin", UT), pv_now)
hdg, pitch, dist = math.radians(-60), math.radians(35), 9_000_000.0
eye = (dist * math.cos(pitch) * math.cos(hdg), dist * math.cos(pitch) * math.sin(hdg), dist * math.sin(pitch))
fwd = unit(mul(eye, -1))
right = unit(cross(fwd, (0, 0, 1)))
up = cross(right, fwd)
out.append("        d.Camera = new MapViewFormat.CameraData { Focus = \"Kerbal X\", Kind = \"vessel\", Map = true, Fov = 60, "
           "Distance = %s, Heading = %s, Pitch = %s, Pivot = %s, Eye = %s, Forward = %s, Up = %s };"
           % (cs(dist / 6000), cs(-60.0), cs(35.0), v3(pivot), v3(eye), v3(fwd), v3(up)))
bodies = [("Kerbol", "", 261_600_000.0, KERBOL_MU, 0.0, 0.0, "fff27a", 432_000.0, None, False),
          ("Kerbin", "Kerbol", 600_000.0, KERBIN_MU, KERBIN_SOI, 70_000.0, "4f86e0", KERBIN_DAY, kerbin, True),
          ("Mun", "Kerbin", 200_000.0, MUN_MU, MUN_SOI, 0.0, "9b9b9b", MUN_DAY, mun, True),
          ("Minmus", "Kerbin", 60_000.0, MINMUS_MU, MINMUS_SOI, 0.0, "b58cd9", 40_400.0, minmus, True)]
for name, parent, radius, mu, soi, atmo, color, day, o, shown in bodies:
    north, lon0, lon90 = spin_axes(2 * math.pi * math.fmod(UT, day) / day + {"Kerbol": 0, "Kerbin": 1.2, "Mun": 2.0, "Minmus": .4}[name])
    out.append("        d.Bodies.Add(new MapViewFormat.BodyData { Name = \"%s\", Parent = \"%s\", Radius = %s, Mu = %s, Soi = %s, "
               "Atmosphere = %s, Color = \"%s\", Spin = %s, North = %s, Lon0 = %s, Lon90 = %s, U0 = 0.25, U90 = 0.5, Pos = %s, "
               "OrbitShown = %s, Orbit = %s });" % (name, parent, cs(radius), cs(mu), cs(soi), cs(atmo), color,
                                                   cs(2 * math.pi / day), v3(north), v3(lon0), v3(lon90),
                                                   v3(body_pos(name, UT)), "true" if shown else "false",
                                                   orbit(o) if o else "null"))
vessels = [("Kerbal X", "ship", "orbiting", "Kerbin", vessel, "true", "false", "4dd2ff"),
           ("Kerbin Station", "station", "orbiting", "Kerbin", station, "false", "true", "ff5ad7"),
           ("Kerbal X Debris", "debris", "orbiting", "Kerbin", debris, "false", "false", "8c8c8c"),
           ("Mun Probe", "probe", "orbiting", "Mun", probe, "false", "false", "d2d2d2")]
for name, vtype, sit, body, o, active, target, color in vessels:
    out.append("        d.Vessels.Add(new MapViewFormat.VesselData { Name = \"%s\", Type = \"%s\", Situation = \"%s\", Body = \"%s\", "
               "Active = %s, Target = %s, Shown = true, OrbitShown = %s, Color = \"%s\", Pos = %s, Orbit = %s });"
               % (name, vtype, sit, body, active, target, "true" if active == "true" or target == "true" else "false",
                  color, v3(o.state(UT)[0]), orbit(o)))
north, lon0, lon90 = spin_axes(2 * math.pi * math.fmod(UT, KERBIN_DAY) / KERBIN_DAY + 1.2)
lat, lon = math.radians(-0.1), math.radians(-74.6)
flag = mul(add(mul(add(mul(lon0, math.cos(lon)), mul(lon90, math.sin(lon))), math.cos(lat)), mul(north, math.sin(lat))), 600_070.0)
out.append("        d.Vessels.Add(new MapViewFormat.VesselData { Name = \"KSC Flag\", Type = \"flag\", Situation = \"landed\", "
           "Body = \"Kerbin\", Fixed = true, Shown = true, OrbitShown = false, Color = \"8c8c8c\", Pos = %s });" % v3(flag))
# KSP's map markers on Kerbin (0.19.23.0): launch sites, the runway, KSC (a site hidden by KSP: Desert) and a contract waypoint.
sites = [('launch_site', 'launchsite', 'Launch Pad', 'Kerbin', -0.0972, -74.5577, 68.2, 'ffffff', 'true', 'true'), ('runway', 'runway', 'Runway', 'Kerbin', -0.0486, -74.7247, 69.9, 'ffffff', 'true', 'true'), ('ksc', 'ksc', 'Kerbal Space Center', 'Kerbin', -0.0912, -74.6489, 70.0, 'ffffff', 'true', 'true'), ('launch_site', 'launchsite', 'Desert Launch Site', 'Kerbin', -6.5604, -143.95, 822.0, 'ffffff', 'false', 'true'), ('waypoint', 'dish', 'Site Kappa-7', 'Kerbin', 12.25, -60.5, 0.0, 'f08a24', 'true', 'true')]
for kind, icon, name, body, lat, lon, alt, color, shown, surf in sites:
    out.append("        d.Sites.Add(new MapViewFormat.SiteData { Kind = \"%s\", Icon = \"%s\", Name = \"%s\", Body = \"%s\", Lat = %r, Lon = %r, "
               "Alt = %r, Color = \"%s\", Shown = %s, Surface = %s });" % (kind, icon, name, body, lat, lon, alt, color, shown, surf))
patches = [(False, 0, vessel, UT, None, "initial", "final", "4dd2ff", False, ca_ut),
           (True, 0, transfer, NODE_UT, t_in, "maneuver", "encounter", "ffa13a", True, None),
           (True, 1, flyby, t_in, t_out, "encounter", "escape", "c45cff", True, None),
           (True, 2, after, t_out, None, "escape", "final", "ffe24a", True, None)]
for plan, i, o, start, end, frm, to, color, dashed, ca in patches:
    out.append("        d.Patches.Add(new MapViewFormat.PatchData { Plan = %s, Index = %d, Start = %s, End = %s, From = \"%s\", "
               "To = \"%s\", Color = \"%s\", Dashed = %s, Approach = %s, Orbit = %s });"
               % ("true" if plan else "false", i, cs(start), "double.NaN" if end is None else cs(end), frm, to, color,
                  "true" if dashed else "false", "double.NaN" if ca is None else cs(ca), orbit(o)))
out.append("        d.Nodes.Add(new MapViewFormat.NodeData { Index = 0, Ut = %s, Dv = new MapViewFormat.V3(%s, 0, 0) });"
           % (cs(NODE_UT), cs(dv)))
out.append("        d.TargetKind = \"vessel\";")
out.append("        d.TargetName = \"Kerbin Station\";")
out += ["        return d;", "    }", "}", ""]
print("\n".join(out), end="")
