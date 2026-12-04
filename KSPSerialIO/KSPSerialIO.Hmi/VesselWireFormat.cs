// The colour rules ported here (FuelPermille, HeatPermille, StateCode, EngineKind, Stages) follow Vessel Viewer
// (github.com/linuxgurugamer/VesselViewer, VesselView/VesselViewer.cs: getPartColor, renderEngineThrusts):
//   MIT License, Copyright (c) 2014 PeteTimesSix.
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above
//   copyright notice and this permission notice shall be included in all copies or substantial portions of the
//   Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>One mesh of a part in the root part's frame, metres: triangles (index triples into Vertices) and/or
    /// explicit lines (index pairs, e.g. the bounding box of an unreadable mesh).</summary>
    public sealed class WireMesh
    {
        public List<double[]> Vertices = new List<double[]>();
        public List<int> Triangles = new List<int>();
        public List<int> Lines = new List<int>();
    }

    /// <summary>An engine's thrust transform in the root part's frame: position (m), unit direction of the exhaust
    /// (the transform's forward axis) and its propellant class (EngineKind).</summary>
    public sealed class WireEngine
    {
        public double[] Position = new double[3];
        public double[] Direction = new double[3];
        public char Kind = 'O';
    }

    /// <summary>A part for the wireframe: its inverse stage, root flag, meshes and engines.</summary>
    public sealed class WirePart
    {
        public int Stage;
        public bool Root;
        public List<WireMesh> Meshes = new List<WireMesh>();
        public List<WireEngine> Engines = new List<WireEngine>();
    }

    /// <summary>Live state of one part: fuel and heat in permille (Vessel Viewer's rules), its PartState code.</summary>
    public sealed class WirePartState
    {
        public int Fuel = -1;
        public int Heat;
        public char State = 'i';
    }

    /// <summary>Live state of one engine: thrust fraction (permille) and Vessel Viewer's cone offset sqrt(mass) (cm).</summary>
    public sealed class WireEngineState
    {
        public int Thrust;
        public int Offset;
    }

    /// <summary>
    /// The VESSEL wireframe's text format v1 (docs/hmi.rst "VESSEL wireframe"): per part its unique triangle edges in
    /// the root part's frame, quantized to centimetres, welded, deduplicated and decimated to an edge budget, plus
    /// engines; and the live state (fuel, heat, part state, engine thrust, centre of mass). Plain C# without game
    /// types: tools/plugin-shipreport-tests builds hmi-cpp/tests/data/vessel_wire_v1.txt and
    /// vessel_wire_state_v1.txt with it, the fixtures the Pi parser, its demo and kspsim share.
    /// </summary>
    public static class VesselWireFormat
    {
        /// <summary>Edges kept per part at most (a stock part has a few hundred to a few thousand).</summary>
        public const int PartEdgeBudget = 900;
        /// <summary>Edges kept per vessel at most: about 0.4 MB of text and, measured, a few ms per redraw on the PC
        /// (docs/hmi.rst "VESSEL wireframe", budget).</summary>
        public const int VesselEdgeBudget = 16000;
        /// <summary>A part never drops below this many edges when the vessel budget scales every part down.</summary>
        public const int MinPartEdges = 24;

        /// <summary>One part's welded points (cm) and kept edges (index pairs into Points).</summary>
        public sealed class PartEdges
        {
            public List<int[]> Points = new List<int[]>();
            public List<int[]> Edges = new List<int[]>();
            /// <summary>Unique edges before decimation.</summary>
            public int Total;
        }

        private sealed class Edge
        {
            public int A, B, Index, Count;
            public double[] Normal;
            /// <summary>The largest angle between two of its triangles (radians); Math.PI for a border or a line.</summary>
            public double Angle;
            /// <summary>Its length (cm).</summary>
            public double Length;
        }

        /// <summary>Centimetres, rounded half away from zero.</summary>
        public static int Cm(double metres)
        {
            double v = Math.Round(metres * 100.0, MidpointRounding.AwayFromZero);
            if (double.IsNaN(v)) return 0;
            return v > 1e8 ? 100000000 : v < -1e8 ? -100000000 : (int)v;
        }

        private static int Milli(double unit)
        {
            double v = Math.Round(unit * 1000.0, MidpointRounding.AwayFromZero);
            return double.IsNaN(v) ? 0 : v > 1000 ? 1000 : v < -1000 ? -1000 : (int)v;
        }

        /// <summary>
        /// Welds a part's meshes on the centimetre grid and collects each unique edge once, ranked by how much line it
        /// draws: the angle between its two triangles (a boundary or an explicit line counts as the sharpest, 180
        /// degrees) times its length, on a log scale; and keeps `budget` of them: whole ranks from the top down, the
        /// last rank evenly spaced, so a decimated cylinder keeps its rims and silhouette ribs instead of losing one
        /// side. The length matters (0.19.19.0): ranked by angle alone, the bolts and brackets of an engine's detail
        /// meshes (short, 90 degrees) took a live Wolfhound's whole budget and its bell (long ribs, 15 degrees) drew
        /// only its rims. Kept edges stay in mesh order; points are numbered by first use.
        /// </summary>
        public static PartEdges Edges(WirePart part, int budget)
        {
            var welded = new Dictionary<long, int>();
            var points = new List<int[]>();
            var edges = new Dictionary<long, Edge>();
            var list = new List<Edge>();
            foreach (WireMesh mesh in part.Meshes)
            {
                var index = new int[mesh.Vertices.Count];
                for (int i = 0; i < mesh.Vertices.Count; ++i)
                {
                    double[] v = mesh.Vertices[i];
                    int x = Cm(v[0]), y = Cm(v[1]), z = Cm(v[2]);
                    long key = ((long)(x & 0x1FFFFF) << 42) | ((long)(y & 0x1FFFFF) << 21) | (long)(z & 0x1FFFFF);
                    int w;
                    if (!welded.TryGetValue(key, out w))
                    {
                        w = points.Count;
                        welded.Add(key, w);
                        points.Add(new[] { x, y, z });
                    }
                    index[i] = w;
                }
                for (int t = 0; t + 2 < mesh.Triangles.Count; t += 3)
                {
                    int a = Get(index, mesh.Triangles[t]), b = Get(index, mesh.Triangles[t + 1]), c = Get(index, mesh.Triangles[t + 2]);
                    if (a < 0 || b < 0 || c < 0 || a == b || b == c || a == c) continue;
                    double[] n = Normal(points[a], points[b], points[c]);
                    Add(edges, list, a, b, n);
                    Add(edges, list, b, c, n);
                    Add(edges, list, c, a, n);
                }
                for (int l = 0; l + 1 < mesh.Lines.Count; l += 2)
                {
                    int a = Get(index, mesh.Lines[l]), b = Get(index, mesh.Lines[l + 1]);
                    if (a < 0 || b < 0 || a == b) continue;
                    Edge e = Add(edges, list, a, b, null);
                    e.Angle = Math.PI;
                }
            }
            foreach (Edge e in list)
            {
                if (e.Count == 1) e.Angle = Math.PI;  // a border (open mesh edge) is as important as a line
                int[] p = points[e.A], q = points[e.B];
                double dx = p[0] - q[0], dy = p[1] - q[1], dz = p[2] - q[2];
                e.Length = Math.Sqrt(dx * dx + dy * dy + dz * dz);
            }
            var result = new PartEdges { Total = list.Count };
            List<Edge> kept = list;
            if (list.Count > budget)
            {
                var ranked = new List<Edge>(list);
                ranked.Sort((p, q) => Rank(q).CompareTo(Rank(p)) != 0 ? Rank(q).CompareTo(Rank(p)) : p.Index.CompareTo(q.Index));
                kept = new List<Edge>();
                int i = 0;
                while (i < ranked.Count && kept.Count < budget)
                {
                    int rank = Rank(ranked[i]), end = i;
                    while (end < ranked.Count && Rank(ranked[end]) == rank) ++end;
                    int m = end - i, room = budget - kept.Count;
                    if (m <= room) for (int k = i; k < end; ++k) kept.Add(ranked[k]);
                    else for (int k = 0; k < room; ++k) kept.Add(ranked[i + (int)((long)k * m / room)]);
                    i = end;
                }
                kept.Sort((p, q) => p.Index.CompareTo(q.Index));
            }
            var renumber = new Dictionary<int, int>();
            foreach (Edge e in kept)
                result.Edges.Add(new[] { Renumber(renumber, result.Points, points, e.A), Renumber(renumber, result.Points, points, e.B) });
            return result;
        }

        private static int Get(int[] index, int i)
        {
            return i >= 0 && i < index.Length ? index[i] : -1;
        }

        /// <summary>0 for an edge between (nearly, under a degree) coplanar triangles, else 1 + four steps per doubling
        /// of angle x length (radian-centimetres): equal edges of a symmetric part share a rank, so the cut through a
        /// rank is even.</summary>
        private static int Rank(Edge e)
        {
            double ink = e.Angle * e.Length;
            if (!(e.Angle >= Math.PI / 180) || !(ink > 0)) return 0;
            return 1 + Math.Max(0, (int)Math.Round(4 * Math.Log(1 + ink, 2)));
        }

        private static int Renumber(Dictionary<int, int> map, List<int[]> outPoints, List<int[]> points, int p)
        {
            int n;
            if (map.TryGetValue(p, out n)) return n;
            n = outPoints.Count;
            map.Add(p, n);
            outPoints.Add(points[p]);
            return n;
        }

        private static double[] Normal(int[] a, int[] b, int[] c)
        {
            double ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
            double vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
            double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
            double l = Math.Sqrt(nx * nx + ny * ny + nz * nz);
            return l > 1e-9 ? new[] { nx / l, ny / l, nz / l } : null;
        }

        private static Edge Add(Dictionary<long, Edge> edges, List<Edge> list, int a, int b, double[] normal)
        {
            int lo = Math.Min(a, b), hi = Math.Max(a, b);
            long key = ((long)lo << 32) | (uint)hi;
            Edge e;
            if (!edges.TryGetValue(key, out e))
            {
                e = new Edge { A = a, B = b, Index = list.Count, Normal = normal };
                edges.Add(key, e);
                list.Add(e);
            }
            ++e.Count;
            if (normal != null)
            {
                if (e.Normal == null) e.Normal = normal;
                else
                {
                    double dot = e.Normal[0] * normal[0] + e.Normal[1] * normal[1] + e.Normal[2] * normal[2];
                    e.Angle = Math.Max(e.Angle, Math.Acos(Math.Max(-1.0, Math.Min(1.0, dot))));
                }
            }
            return e;
        }

        /// <summary>Per part budgets: at most PartEdgeBudget each, scaled down together (never below MinPartEdges)
        /// when the vessel would exceed `vesselBudget`.</summary>
        public static int[] Budgets(IList<int> totals, int partBudget, int vesselBudget)
        {
            var budgets = new int[totals.Count];
            long sum = 0;
            for (int i = 0; i < totals.Count; ++i) sum += budgets[i] = Math.Min(totals[i], partBudget);
            if (sum <= vesselBudget) return budgets;
            for (int i = 0; i < budgets.Length; ++i)
                budgets[i] = Math.Min(budgets[i], Math.Max(MinPartEdges, (int)((long)budgets[i] * vesselBudget / sum)));
            return budgets;
        }

        /// <summary>
        /// "v=1 rev=N parts=K stages=S", then per part "p=stage,root" (root 1 or 0), "x=x:y:z,..." (points, cm),
        /// "e=a:b,..." (edges, indices into the part's points) and one "g=x:y:z:dx:dy:dz:K" per engine (thrust
        /// transform position in cm, exhaust direction in thousandths, propellant class).
        /// </summary>
        public static string Wire(uint revision, int stages, IList<WirePart> parts, int partBudget, int vesselBudget)
        {
            var edges = new List<PartEdges>(parts.Count);
            var totals = new List<int>(parts.Count);
            foreach (WirePart p in parts)
            {
                PartEdges all = Edges(p, int.MaxValue);
                edges.Add(all);
                totals.Add(all.Edges.Count);
            }
            int[] budgets = Budgets(totals, partBudget, vesselBudget);
            var sb = new StringBuilder();
            sb.Append("v=1 rev=").Append(revision.ToString(CultureInfo.InvariantCulture))
              .Append(" parts=").Append(parts.Count.ToString(CultureInfo.InvariantCulture))
              .Append(" stages=").Append(stages.ToString(CultureInfo.InvariantCulture)).Append('\n');
            for (int i = 0; i < parts.Count; ++i)
            {
                PartEdges e = budgets[i] < edges[i].Edges.Count ? Edges(parts[i], budgets[i]) : edges[i];
                sb.Append("p=").Append(I(parts[i].Stage)).Append(',').Append(parts[i].Root ? '1' : '0').Append("\nx=");
                for (int k = 0; k < e.Points.Count; ++k)
                {
                    if (k > 0) sb.Append(',');
                    sb.Append(I(e.Points[k][0])).Append(':').Append(I(e.Points[k][1])).Append(':').Append(I(e.Points[k][2]));
                }
                sb.Append("\ne=");
                for (int k = 0; k < e.Edges.Count; ++k)
                {
                    if (k > 0) sb.Append(',');
                    sb.Append(I(e.Edges[k][0])).Append(':').Append(I(e.Edges[k][1]));
                }
                sb.Append('\n');
                foreach (WireEngine g in parts[i].Engines)
                    sb.Append("g=").Append(I(Cm(g.Position[0]))).Append(':').Append(I(Cm(g.Position[1]))).Append(':')
                      .Append(I(Cm(g.Position[2]))).Append(':').Append(I(Milli(g.Direction[0]))).Append(':')
                      .Append(I(Milli(g.Direction[1]))).Append(':').Append(I(Milli(g.Direction[2]))).Append(':')
                      .Append(g.Kind).Append('\n');
            }
            return sb.ToString();
        }

        /// <summary>The same text under another revision (only the header's rev= changes).</summary>
        public static string WithRevision(string text, uint revision)
        {
            int start = text.IndexOf(" rev=", StringComparison.Ordinal), end = start < 0 ? -1 : text.IndexOf(' ', start + 5);
            if (start < 0 || end < 0) return text;
            return text.Substring(0, start + 5) + revision.ToString(CultureInfo.InvariantCulture) + text.Substring(end);
        }

        /// <summary>
        /// "v=1 rev=N parts=K engines=E", "s=fuel:heat:state,..." in part order (fuel -1 = Vessel Viewer's grey),
        /// "g=thrust:offset,..." in engine order (the "g=" lines of the geometry, in order) and "c=x:y:z", the centre
        /// of mass in the root part's frame (cm).
        /// </summary>
        public static string State(uint revision, IList<WirePartState> parts, IList<WireEngineState> engines, double[] com)
        {
            var sb = new StringBuilder();
            sb.Append("v=1 rev=").Append(revision.ToString(CultureInfo.InvariantCulture))
              .Append(" parts=").Append(I(parts.Count)).Append(" engines=").Append(I(engines.Count)).Append("\ns=");
            for (int i = 0; i < parts.Count; ++i)
            {
                if (i > 0) sb.Append(',');
                sb.Append(I(parts[i].Fuel)).Append(':').Append(I(parts[i].Heat)).Append(':').Append(parts[i].State);
            }
            sb.Append("\ng=");
            for (int i = 0; i < engines.Count; ++i)
            {
                if (i > 0) sb.Append(',');
                sb.Append(I(engines[i].Thrust)).Append(':').Append(I(engines[i].Offset));
            }
            sb.Append("\nc=").Append(I(Cm(com[0]))).Append(':').Append(I(Cm(com[1]))).Append(':').Append(I(Cm(com[2])));
            return sb.Append('\n').ToString();
        }

        /// <summary>Vessel Viewer's Resources colour input: over all the part's resources, the sum of amount/max of
        /// those holding more than 2 units divided by the number of resources, in permille; -1 (grey) without
        /// resources or when every one holds 2 units or less. Each entry is {amount, maxAmount}.</summary>
        public static int FuelPermille(IList<double[]> resources)
        {
            int count = resources.Count, empty = 0;
            double fraction = 0;
            foreach (double[] r in resources)
            {
                if (r[0] <= 2) ++empty;
                else if (r[1] > 0) fraction += r[0] / r[1] / count;
            }
            if (count == 0 || empty == count) return -1;
            return Clamp((int)Math.Round(1000 * fraction, MidpointRounding.AwayFromZero), 0, 1000);
        }

        /// <summary>Vessel Viewer's heat input: internal temperature over its maximum when it is hotter than the skin,
        /// else skin over skin maximum; 0 when either maximum is 0. Permille, clamped to 0..1000 (the HMI cubes it).</summary>
        public static int HeatPermille(double temperature, double maxTemp, double skin, double skinMax)
        {
            if (maxTemp == 0 || skinMax == 0) return 0;
            double t = temperature > skin ? temperature / maxTemp : skin / skinMax;
            if (double.IsNaN(t)) return 0;
            return Clamp((int)Math.Round(1000 * t, MidpointRounding.AwayFromZero), 0, 1000);
        }

        /// <summary>PartStates name to its code: IDLE i, ACTIVE a, DEACTIVATED d, DEAD x, anything else o.</summary>
        public static char StateCode(string state)
        {
            switch (state)
            {
                case "IDLE": return 'i';
                case "ACTIVE": return 'a';
                case "DEACTIVATED": return 'd';
                case "DEAD": return 'x';
                default: return 'o';
            }
        }

        /// <summary>Vessel Viewer's exhaust colour classes from the engine's propellant names, in its order: liquid
        /// fuel and oxidizer L, solid fuel S, liquid fuel and intake air A, xenon and electric charge X, monopropellant
        /// M, anything else O.</summary>
        public static char EngineKind(IList<string> propellants)
        {
            var p = new HashSet<string>(propellants);
            if (p.Contains("LiquidFuel") && p.Contains("Oxidizer")) return 'L';
            if (p.Contains("SolidFuel")) return 'S';
            if (p.Contains("LiquidFuel") && p.Contains("IntakeAir")) return 'A';
            if (p.Contains("XenonGas") && p.Contains("ElectricCharge")) return 'X';
            if (p.Contains("MonoPropellant")) return 'M';
            return 'O';
        }

        /// <summary>Colours in Vessel Viewer's stage gradient: the larger of the stage count and the highest inverse
        /// stage, plus one. The HMI dropped its STAGE mode (0.19.17.0); this and each part's stage stay in format v1
        /// for its stability.</summary>
        public static int Stages(int stageCount, int maxInverseStage)
        {
            return Math.Max(stageCount, maxInverseStage) + 1;
        }

        private static string I(int v)
        {
            return v.ToString(CultureInfo.InvariantCulture);
        }

        private static int Clamp(int v, int lo, int hi)
        {
            return v < lo ? lo : v > hi ? hi : v;
        }
    }
}
