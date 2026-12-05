// The VESSEL wireframe format (KSPSerialIO.Hmi VesselWireFormat) against hmi-cpp/tests/data/vessel_wire_v1.txt and
// vessel_wire_state_v1.txt, the fixtures the Pi parser, its --demo vessel and kspsim share. The fixture vessel is
// built here from lathed primitives (cylinders, cones, bells) and boxes, triangulated like a game mesh; run with
// KSPHMI_WRITE_FIXTURES=1 to (re)write the two files after a deliberate format change.
using System;
using System.Collections.Generic;
using System.IO;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>The fixture's pod sits at the root frame's origin; the stack is built bottom-up from y = 0.</summary>
    private const double PodY = 9.4;

    /// <summary>A surface of revolution about the vertical axis through (cx, cz): rings of `segments` points per
    /// profile (radius, height) entry, quads split into two triangles, flat end caps as triangle fans.</summary>
    private static WireMesh Lathe(double cx, double cz, int segments, bool caps, params double[] profile)
    {
        var m = new WireMesh();
        int rings = profile.Length / 2;
        for (int r = 0; r < rings; ++r)
            for (int k = 0; k < segments; ++k)
            {
                double a = 2 * Math.PI * k / segments;
                m.Vertices.Add(new[] { cx + profile[2 * r] * Math.Cos(a), profile[2 * r + 1] - PodY, cz + profile[2 * r] * Math.Sin(a) });
            }
        for (int r = 0; r + 1 < rings; ++r)
            for (int k = 0; k < segments; ++k)
            {
                int a = r * segments + k, b = r * segments + (k + 1) % segments, c = a + segments, d = b + segments;
                m.Triangles.AddRange(new[] { a, c, d, a, d, b });
            }
        if (caps)
            for (int end = 0; end < 2; ++end)
            {
                int ring = end == 0 ? 0 : rings - 1, centre = m.Vertices.Count;
                m.Vertices.Add(new[] { cx, profile[2 * ring + 1] - PodY, cz });
                for (int k = 0; k < segments; ++k)
                    m.Triangles.AddRange(new[] { centre, ring * segments + k, ring * segments + (k + 1) % segments });
            }
        return m;
    }

    /// <summary>A box from `lo` to `hi` (x, y, z) turned by `degrees` about the vertical axis.</summary>
    private static WireMesh Box(double[] lo, double[] hi, double degrees)
    {
        var m = new WireMesh();
        double a = degrees * Math.PI / 180, c = Math.Cos(a), s = Math.Sin(a);
        for (int i = 0; i < 8; ++i)
        {
            double x = (i & 1) != 0 ? hi[0] : lo[0], y = (i & 2) != 0 ? hi[1] : lo[1], z = (i & 4) != 0 ? hi[2] : lo[2];
            m.Vertices.Add(new[] { x * c - z * s, y - PodY, x * s + z * c });
        }
        int[] faces = { 0, 1, 3, 2, 4, 6, 7, 5, 0, 4, 5, 1, 2, 3, 7, 6, 0, 2, 6, 4, 1, 5, 7, 3 };
        for (int f = 0; f < 24; f += 4)
            m.Triangles.AddRange(new[] { faces[f], faces[f + 1], faces[f + 2], faces[f], faces[f + 2], faces[f + 3] });
        return m;
    }

    private static WirePart Part(int stage, params WireMesh[] meshes)
    {
        var p = new WirePart { Stage = stage };
        p.Meshes.AddRange(meshes);
        return p;
    }

    private static WireEngine Engine(double x, double y, char kind)
    {
        return new WireEngine { Position = new[] { x, y - PodY, 0.0 }, Direction = new[] { 0.0, -1.0, 0.0 }, Kind = kind };
    }

    /// <summary>A small two-stage rocket with two solid boosters and three fins (stages 0..5), 16 sides.</summary>
    public static List<WirePart> WireRocket()
    {
        const int n = 16;
        var parts = new List<WirePart>();
        var main = Part(5, Lathe(0, 0, n, false, 0.45, 0.0, 0.36, 0.35, 0.22, 0.75, 0.30, 0.9, 0.62, 1.0, 0.62, 1.25));
        main.Engines.Add(Engine(0, 0.05, 'L'));
        parts.Add(main);                                                                                    // 0 LV-T45
        parts.Add(Part(5, Lathe(0, 0, n, true, 0.625, 1.25, 0.625, 2.2, 0.625, 3.15, 0.625, 4.1, 0.625, 5.0)));  // 1 FL-T800
        parts.Add(Part(5, Lathe(0, 0, n, true, 0.625, 5.0, 0.625, 5.95, 0.625, 6.9)));                     // 2 FL-T400
        for (int f = 0; f < 3; ++f)                                                                          // 3-5 fins
            parts.Add(Part(5, Box(new[] { 0.6, 1.3, -0.03 }, new[] { 1.35, 2.5, 0.03 }, 90 + 120 * f)));
        parts.Add(Part(4, Lathe(0, 0, n, true, 0.625, 6.9, 0.625, 7.15)));                                 // 6 decoupler
        var terrier = Part(3, Lathe(0, 0, n, false, 0.40, 7.15, 0.24, 7.45, 0.30, 7.6, 0.62, 7.7, 0.62, 7.75));
        terrier.Engines.Add(Engine(0, 7.2, 'L'));
        parts.Add(terrier);                                                                                 // 7 Terrier
        parts.Add(Part(3, Lathe(0, 0, n, true, 0.625, 7.75, 0.625, 8.2, 0.625, 8.7)));                     // 8 FL-T200
        parts.Add(Part(1, Lathe(0, 0, n, true, 0.625, 8.7, 0.625, 8.85)));                                 // 9 heat shield
        var pod = Part(1, Lathe(0, 0, n, true, 0.625, 8.85, 0.48, 9.4, 0.33, 9.95, 0.33, 10.1));
        pod.Root = true;
        parts.Add(pod);                                                                                     // 10 Mk1 pod
        parts.Add(Part(0, Lathe(0, 0, n, false, 0.33, 10.1, 0.24, 10.35, 0.0, 10.5)));                     // 11 Mk16 chute
        for (int side = -1; side <= 1; side += 2)                                                           // 12-17 boosters
        {
            double x = 1.25 * side;
            var srb = Part(5, Lathe(x, 0, n, true, 0.30, 0.4, 0.19, 0.75, 0.4, 0.8, 0.4, 2.2, 0.4, 3.6, 0.4, 5.0));
            srb.Engines.Add(Engine(x, 0.45, 'S'));
            parts.Add(srb);
            parts.Add(Part(5, Lathe(x, 0, n, false, 0.4, 5.0, 0.3, 5.5, 0.0, 6.0)));
            parts.Add(Part(4, Box(new[] { side > 0 ? 0.62 : -0.85, 3.6, -0.15 }, new[] { side > 0 ? 0.85 : -0.62, 4.4, 0.15 }, 0)));
        }
        return parts;
    }

    /// <summary>The fixture's live state: launching on the boosters and the main engine.</summary>
    public static string WireRocketState(uint revision)
    {
        var parts = new List<WirePartState>();
        int[,] values = { { -1, 380, 'a' }, { 640, 110, 'i' }, { 820, 90, 'i' }, { -1, 120, 'i' }, { -1, 120, 'i' },
                          { -1, 120, 'i' }, { -1, 150, 'i' }, { 1000, 140, 'i' }, { 1000, 100, 'i' }, { -1, 200, 'i' },
                          { 400, 180, 'i' }, { -1, 150, 'i' }, { 450, 850, 'a' }, { -1, 300, 'i' }, { -1, 160, 'd' },
                          { 470, 830, 'a' }, { -1, 300, 'i' }, { -1, 160, 'd' } };
        for (int i = 0; i < values.GetLength(0); ++i)
            parts.Add(new WirePartState { Fuel = values[i, 0], Heat = values[i, 1], State = (char)values[i, 2] });
        var engines = new List<WireEngineState> {
            new WireEngineState { Thrust = 850, Offset = 122 }, new WireEngineState { Thrust = 0, Offset = 71 },
            new WireEngineState { Thrust = 1000, Offset = 122 }, new WireEngineState { Thrust = 1000, Offset = 122 } };
        return VesselWireFormat.State(revision, parts, engines, new[] { 0.0, 3.9 - PodY, 0.0 });
    }

    /// <summary>
    /// `--wire-dump DUMP PREFIX`: formats a mesh dump of a stock craft (tools/craft_wire.py) with the plugin's own
    /// VesselWireFormat and budgets into PREFIX_v1.txt and PREFIX_state_v1.txt (the launch: the first stage's engines
    /// firing, Vessel Viewer's fuel input from the craft's resources).
    /// </summary>
    public static int WireDump(string dumpPath, string prefix)
    {
        using var doc = System.Text.Json.JsonDocument.Parse(File.ReadAllText(dumpPath));
        var top = doc.RootElement;
        var parts = new List<WirePart>();
        var states = new List<WirePartState>();
        var engines = new List<WireEngineState>();
        double[] Vec(System.Text.Json.JsonElement e) { var v = new double[3]; int i = 0; foreach (var x in e.EnumerateArray()) v[i++] = x.GetDouble(); return v; }
        foreach (var p in top.GetProperty("parts").EnumerateArray())
        {
            var part = new WirePart { Stage = p.GetProperty("stage").GetInt32(), Root = p.GetProperty("root").GetBoolean() };
            foreach (var m in p.GetProperty("meshes").EnumerateArray())
            {
                var mesh = new WireMesh();
                var v = new List<double>();
                foreach (var x in m.GetProperty("v").EnumerateArray()) v.Add(x.GetDouble());
                for (int i = 0; i + 2 < v.Count; i += 3) mesh.Vertices.Add(new[] { v[i], v[i + 1], v[i + 2] });
                foreach (var t in m.GetProperty("t").EnumerateArray()) mesh.Triangles.Add(t.GetInt32());
                part.Meshes.Add(mesh);
            }
            bool firing = false;
            foreach (var g in p.GetProperty("engines").EnumerateArray())
            {
                var props = new List<string>();
                foreach (var n in g.GetProperty("props").EnumerateArray()) props.Add(n.GetString() ?? "");
                part.Engines.Add(new WireEngine { Position = Vec(g.GetProperty("pos")), Direction = Vec(g.GetProperty("dir")),
                                                  Kind = VesselWireFormat.EngineKind(props) });
                double thrust = g.GetProperty("thrust").GetDouble();
                firing |= thrust > 0;
                engines.Add(new WireEngineState { Thrust = (int)Math.Round(1000 * thrust),
                                                  Offset = VesselWireFormat.Cm(g.GetProperty("offset").GetDouble()) });
            }
            var resources = new List<double[]>();
            foreach (var r in p.GetProperty("fuel").EnumerateArray()) resources.Add(Vec2(r));
            states.Add(new WirePartState { Fuel = VesselWireFormat.FuelPermille(resources), Heat = firing ? 560 : 150 + 20 * (parts.Count % 4),
                                           State = firing ? 'a' : 'i' });
            parts.Add(part);
        }
        string wire = VesselWireFormat.Wire(1, top.GetProperty("stages").GetInt32(), parts, VesselWireFormat.PartEdgeBudget,
                                            VesselWireFormat.VesselEdgeBudget);
        File.WriteAllText(prefix + "_v1.txt", wire);
        File.WriteAllText(prefix + "_state_v1.txt", VesselWireFormat.State(1, states, engines, Vec(top.GetProperty("com"))));
        Console.WriteLine(parts.Count + " parts, " + engines.Count + " engines, " + wire.Length + " chars -> " + prefix + "_v1.txt");
        return 0;
    }

    private static double[] Vec2(System.Text.Json.JsonElement e)
    {
        var v = new double[2];
        int i = 0;
        foreach (var x in e.EnumerateArray()) if (i < 2) v[i++] = x.GetDouble();
        return v;
    }

    /// <summary>A big vessel like the live one that took 4.5-6.5 s per wireframe in 0.19.30.0 (42 parts, 13 engines,
    /// ~370 k chars): finely lathed tanks and bells with jittered vertices, split normals (duplicated vertices) and
    /// detail boxes, deterministic.</summary>
    public static List<WirePart> HeavyVessel(int partCount = 42)
    {
        var random = new Random(4242);
        var parts = new List<WirePart>();
        for (int i = 0; i < partCount; ++i)
        {
            double y = 1.5 * i, r = 0.6 + 0.4 * (i % 4);
            int segments = 48 + 16 * (i % 5);
            var profile = new List<double>();
            for (int k = 0; k <= 40 + 10 * (i % 3); ++k) profile.AddRange(new[] { r * (1 + 0.15 * Math.Sin(k * 0.3)), y + 0.035 * k });
            WireMesh hull = Lathe(0, 0, segments, true, profile.ToArray());
            foreach (double[] v in hull.Vertices) { v[0] += 0.002 * random.NextDouble(); v[2] += 0.002 * random.NextDouble(); }
            var split = new WireMesh();  // the same surface again with its own vertices (split normals weld back)
            split.Vertices.AddRange(hull.Vertices);
            split.Triangles.AddRange(hull.Triangles);
            var part = Part(i % 7, hull, split);
            for (int b = 0; b < 12; ++b)
                part.Meshes.Add(Box(new[] { r + 0.02 * b, y + 0.1 * b, 0.0 }, new[] { r + 0.02 * b + 0.05, y + 0.1 * b + 0.04, 0.05 }, 30 * b));
            if (i % 3 == 0)
            {
                part.Meshes.Add(Lathe(0, 0, 64, false, 0.3, y, 0.5, y - 0.6, 0.8, y - 1.4));
                part.Engines.Add(Engine(0, y - 1.4 + PodY, 'L'));
            }
            part.Root = i == partCount - 1;
            parts.Add(part);
        }
        return parts;
    }

    /// <summary>The faster edge extraction (0.19.32.0) gives the text of 0.19.30.0's, on the fixture and on a big
    /// vessel with decimation; prints both times.</summary>
    private static void WireSpeed()
    {
        Check(VesselWireFormat.Wire(12, 6, WireRocket(), VesselWireFormat.PartEdgeBudget, VesselWireFormat.VesselEdgeBudget) ==
              VesselWireReference.Wire(12, 6, WireRocket(), VesselWireFormat.PartEdgeBudget, VesselWireFormat.VesselEdgeBudget),
              "wire text: the reference implementation on the fixture");
        List<WirePart> heavy = HeavyVessel();
        var clock = System.Diagnostics.Stopwatch.StartNew();
        string old = VesselWireReference.Wire(3, 8, heavy, VesselWireFormat.PartEdgeBudget, VesselWireFormat.VesselEdgeBudget);
        double oldMs = clock.Elapsed.TotalMilliseconds;
        clock.Restart();
        string now = VesselWireFormat.Wire(3, 8, heavy, VesselWireFormat.PartEdgeBudget, VesselWireFormat.VesselEdgeBudget);
        double nowMs = clock.Elapsed.TotalMilliseconds;
        Check(now == old, "wire text: the reference implementation on a heavy vessel");
        Check(VesselWireFormat.Edges(heavy[3], 200).Edges.Count == 200 &&
              VesselWireFormat.Edges(heavy[3], 200).Points.Count == VesselWireReference.Edges(heavy[3], 200).Points.Count,
              "decimated part: same points as the reference");
        int triangles = 0;
        foreach (WirePart p in heavy) foreach (WireMesh m in p.Meshes) triangles += m.Triangles.Count / 3;
        Console.WriteLine(string.Format(System.Globalization.CultureInfo.InvariantCulture,
            "vessel wire: {0} parts, {1} triangles -> {2} chars: {3:F0} ms (0.19.30.0: {4:F0} ms) (.NET)",
            heavy.Count, triangles, now.Length, nowMs, oldMs));
    }

    private static void VesselWire(string root)
    {
        WireSpeed();
        string data = Path.Combine(root, "hmi-cpp", "tests", "data");
        string wirePath = Path.Combine(data, "vessel_wire_v1.txt"), statePath = Path.Combine(data, "vessel_wire_state_v1.txt");
        string wire = VesselWireFormat.Wire(12, 6, WireRocket(), VesselWireFormat.PartEdgeBudget, VesselWireFormat.VesselEdgeBudget);
        string state = WireRocketState(12);
        if (Environment.GetEnvironmentVariable("KSPHMI_WRITE_FIXTURES") == "1")
        {
            File.WriteAllText(wirePath, wire);
            File.WriteAllText(statePath, state);
        }
        Check(wire == File.ReadAllText(wirePath).Replace("\r\n", "\n"), "vessel wire differs from vessel_wire_v1.txt (KSPHMI_WRITE_FIXTURES=1 rewrites it)");
        Check(state == File.ReadAllText(statePath).Replace("\r\n", "\n"), "vessel wire state differs from vessel_wire_state_v1.txt");
        Check(VesselWireFormat.WithRevision(VesselWireFormat.Wire(7, 6, WireRocket(), VesselWireFormat.PartEdgeBudget,
                                                                  VesselWireFormat.VesselEdgeBudget), 12) == wire, "re-revisioned wire text");
        Check(wire.Length < 64000, "the fixture stays below 64 kB (the HMI embeds it as its --demo vessel)");
        Check(VesselWireFormat.Wire(3, 1, new List<WirePart>(), 900, 16000) == "v=1 rev=3 parts=0 stages=1\n", "empty wire");
        Check(VesselWireFormat.State(3, new List<WirePartState>(), new List<WireEngineState>(), new[] { 0.0, 0, 0 }) ==
              "v=1 rev=3 parts=0 engines=0\ns=\ng=\nc=0:0:0\n", "empty wire state");
        Check(VesselViewCache.Wire == "v=1 rev=0 parts=0 stages=1\n" &&
              VesselViewCache.WireState == "v=1 rev=0 parts=0 engines=0\ns=\ng=\nc=0:0:0\n", "wire cache starts empty and parses");

        // Welding and dedup: a closed 16-sided can has 16 rim edges per ring, 16 ribs, 16 diagonals and 16 spokes
        // per cap; duplicated vertices (split normals) weld on the centimetre grid.
        WirePart can = Part(0, Lathe(0, 0, 16, true, 1, 0, 1, 1));
        var copy = new WireMesh();
        copy.Vertices.AddRange(can.Meshes[0].Vertices);
        copy.Triangles.AddRange(can.Meshes[0].Triangles);
        can.Meshes.Add(copy);  // the same triangles again: no new edge
        VesselWireFormat.PartEdges all = VesselWireFormat.Edges(can, int.MaxValue);
        Check(all.Points.Count == 34 && all.Edges.Count == 16 * 6 && all.Total == 96, "can: welded points and unique edges");
        // Decimation keeps the sharp edges first: 32 rim edges (90 degrees), then the ribs and diagonals.
        VesselWireFormat.PartEdges rims = VesselWireFormat.Edges(can, 32);
        bool flat = true;
        foreach (int[] e in rims.Edges) flat &= rims.Points[e[0]][1] == rims.Points[e[1]][1] && rims.Points[e[0]][0] * rims.Points[e[0]][0] + rims.Points[e[0]][2] * rims.Points[e[0]][2] > 9000;
        Check(rims.Edges.Count == 32 && flat, "decimation keeps the rims of a can");
        // The ink rule (0.19.19.0): an engine's bell (a 24-sided smooth cone, 2 m long ribs, 15 degrees apart) next to
        // many small sharp details (20 cubes of 4 cm) keeps its ribs; ranked by angle alone the cubes' 90-degree edges
        // took the whole budget and the bell drew only its rims (a live Wolfhound, 2026-12-04).
        var engine = new WirePart();
        engine.Meshes.Add(Lathe(0, 0, 24, false, 0.3, 2.0, 0.45, 1.0, 0.7, 0.0));
        for (int i = 0; i < 20; ++i)
            engine.Meshes.Add(Box(new[] { 0.2 + 0.05 * (i % 5), 2.1 + 0.05 * (i / 5), 0.0 }, new[] { 0.24 + 0.05 * (i % 5), 2.14 + 0.05 * (i / 5), 0.04 }, 0));
        VesselWireFormat.PartEdges bell = VesselWireFormat.Edges(engine, 120);
        int ribs = 0;
        foreach (int[] e in bell.Edges)
        {
            int[] p = bell.Points[e[0]], q = bell.Points[e[1]];
            if (Math.Abs(p[1] - q[1]) >= 90 && Math.Max(p[1], q[1]) <= 200 - (int)(PodY * 100)) ++ribs;  // a rib spans a ring
        }
        Check(ribs >= 48, "an engine bell keeps its ribs next to sharp small details: " + ribs);
        // An unreadable mesh's bounding box: explicit lines, kept whatever the budget ranks.
        var box = new WireMesh();
        box.Vertices.AddRange(new[] { new[] { 0.0, 0, 0 }, new[] { 1.0, 0, 0 } });
        box.Lines.AddRange(new[] { 0, 1, 1, 0 });
        var line = new WirePart();
        line.Meshes.Add(box);
        Check(VesselWireFormat.Edges(line, 10).Edges.Count == 1, "explicit lines, deduplicated");
        // Budgets: parts first capped, then scaled down together, never below MinPartEdges.
        int[] b = VesselWireFormat.Budgets(new[] { 5000, 400, 10 }, 900, 650);
        Check(b[0] == 446 && b[1] == 198 && b[2] == 10, "vessel budget scales parts: " + string.Join(",", b));
        // Vessel Viewer's rules
        Check(VesselWireFormat.FuelPermille(new List<double[]>()) == -1 &&
              VesselWireFormat.FuelPermille(new List<double[]> { new[] { 1.5, 100.0 }, new[] { 0.0, 50.0 } }) == -1 &&
              VesselWireFormat.FuelPermille(new List<double[]> { new[] { 90.0, 180.0 }, new[] { 110.0, 220.0 } }) == 500 &&
              VesselWireFormat.FuelPermille(new List<double[]> { new[] { 180.0, 180.0 }, new[] { 1.0, 220.0 } }) == 500,
              "fuel: Vessel Viewer's mean over all resources, empty ones count as zero, none or all empty grey");
        Check(VesselWireFormat.HeatPermille(600, 1200, 300, 2000) == 500 && VesselWireFormat.HeatPermille(300, 1200, 1800, 2000) == 900 &&
              VesselWireFormat.HeatPermille(600, 0, 300, 2000) == 0 && VesselWireFormat.HeatPermille(5000, 1200, 0, 2000) == 1000,
              "heat: the hotter of internal and skin by temperature, over its own maximum");
        Check(VesselWireFormat.StateCode("IDLE") == 'i' && VesselWireFormat.StateCode("ACTIVE") == 'a' &&
              VesselWireFormat.StateCode("DEACTIVATED") == 'd' && VesselWireFormat.StateCode("DEAD") == 'x' &&
              VesselWireFormat.StateCode("FAILED") == 'o', "part state codes");
        Check(VesselWireFormat.EngineKind(new[] { "LiquidFuel", "Oxidizer" }) == 'L' && VesselWireFormat.EngineKind(new[] { "SolidFuel" }) == 'S' &&
              VesselWireFormat.EngineKind(new[] { "LiquidFuel", "IntakeAir" }) == 'A' &&
              VesselWireFormat.EngineKind(new[] { "XenonGas", "ElectricCharge" }) == 'X' &&
              VesselWireFormat.EngineKind(new[] { "MonoPropellant" }) == 'M' && VesselWireFormat.EngineKind(new[] { "Ore" }) == 'O',
              "engine propellant classes in Vessel Viewer's order");
        Check(VesselWireFormat.Stages(4, 6) == 7 && VesselWireFormat.Stages(5, 2) == 6, "stage gradient size");
    }
}
