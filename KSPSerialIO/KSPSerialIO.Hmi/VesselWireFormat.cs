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

        /// <summary>
        /// A part's welded points (cm, flat x y z) and unique edges with their rank, before decimation (Collect). Flat
        /// arrays, one allocation per growth instead of one object per edge or triangle: 0.19.30.0 kept an object and a
        /// normal array per edge and sorted with a comparer that took four logarithms per comparison, 4.5-6.5 s for a
        /// 42-part vessel on Unity's thread (live log, 2026-12-04).
        /// </summary>
        public sealed class EdgeSet
        {
            internal int[] Points = new int[3 * 256];
            internal int PointCount;
            internal int[] A = new int[256], B = new int[256], Count = new int[256];
            internal double[] Nx = new double[256], Ny = new double[256], Nz = new double[256], Angle = new double[256];
            internal bool[] HasNormal = new bool[256];
            internal int[] Ranks;
            internal int EdgeCount;
            /// <summary>Unique edges (before decimation).</summary>
            public int Total { get { return EdgeCount; } }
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
            return Select(Collect(part), budget);
        }

        /// <summary>Welds the part's points and collects its unique edges with their rank (Edges without the budget).</summary>
        public static EdgeSet Collect(WirePart part)
        {
            var s = new EdgeSet();
            var welded = new LongMap(1024);
            var edges = new LongMap(4096);
            foreach (WireMesh mesh in part.Meshes)
            {
                var index = new int[mesh.Vertices.Count];
                for (int i = 0; i < mesh.Vertices.Count; ++i)
                {
                    double[] v = mesh.Vertices[i];
                    int x = Cm(v[0]), y = Cm(v[1]), z = Cm(v[2]);
                    long key = ((long)(x & 0x1FFFFF) << 42) | ((long)(y & 0x1FFFFF) << 21) | (long)(z & 0x1FFFFF);
                    int w = welded.GetOrAdd(key, s.PointCount);
                    if (w == s.PointCount)
                    {
                        ++s.PointCount;
                        if (3 * s.PointCount > s.Points.Length) Array.Resize(ref s.Points, 2 * s.Points.Length);
                        s.Points[3 * w] = x;
                        s.Points[3 * w + 1] = y;
                        s.Points[3 * w + 2] = z;
                    }
                    index[i] = w;
                }
                List<int> tris = mesh.Triangles;
                for (int t = 0; t + 2 < tris.Count; t += 3)
                {
                    int a = Get(index, tris[t]), b = Get(index, tris[t + 1]), c = Get(index, tris[t + 2]);
                    if (a < 0 || b < 0 || c < 0 || a == b || b == c || a == c) continue;
                    // The triangle's unit normal (none when it is degenerate), from the welded centimetre points.
                    int[] P = s.Points;
                    double ux = P[3 * b] - P[3 * a], uy = P[3 * b + 1] - P[3 * a + 1], uz = P[3 * b + 2] - P[3 * a + 2];
                    double vx = P[3 * c] - P[3 * a], vy = P[3 * c + 1] - P[3 * a + 1], vz = P[3 * c + 2] - P[3 * a + 2];
                    double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                    double l = Math.Sqrt(nx * nx + ny * ny + nz * nz);
                    bool has = l > 1e-9;
                    if (has) { nx /= l; ny /= l; nz /= l; }
                    Add(s, edges, a, b, has, nx, ny, nz);
                    Add(s, edges, b, c, has, nx, ny, nz);
                    Add(s, edges, c, a, has, nx, ny, nz);
                }
                for (int k = 0; k + 1 < mesh.Lines.Count; k += 2)
                {
                    int a = Get(index, mesh.Lines[k]), b = Get(index, mesh.Lines[k + 1]);
                    if (a < 0 || b < 0 || a == b) continue;
                    s.Angle[Add(s, edges, a, b, false, 0, 0, 0)] = Math.PI;
                }
            }
            s.Ranks = new int[s.EdgeCount];
            for (int e = 0; e < s.EdgeCount; ++e)
            {
                if (s.Count[e] == 1) s.Angle[e] = Math.PI;  // a border (open mesh edge) is as important as a line
                int p = 3 * s.A[e], q = 3 * s.B[e];
                double dx = s.Points[p] - s.Points[q], dy = s.Points[p + 1] - s.Points[q + 1], dz = s.Points[p + 2] - s.Points[q + 2];
                s.Ranks[e] = Rank(s.Angle[e], Math.Sqrt(dx * dx + dy * dy + dz * dz));
            }
            return s;
        }

        /// <summary>Keeps `budget` of the collected edges (see Edges) and numbers their points by first use.</summary>
        public static PartEdges Select(EdgeSet s, int budget)
        {
            int n = s.EdgeCount;
            var result = new PartEdges { Total = n };
            int[] kept;
            int keptCount;
            if (n > budget)
            {
                // Rank high to low, then mesh order: one primitive sort of packed keys.
                var order = new long[n];
                for (int e = 0; e < n; ++e) order[e] = ((long)(int.MaxValue - s.Ranks[e]) << 32) | (uint)e;
                Array.Sort(order);
                kept = new int[budget];
                keptCount = 0;
                int i = 0;
                while (i < n && keptCount < budget)
                {
                    int rank = s.Ranks[(int)order[i]], end = i;
                    while (end < n && s.Ranks[(int)order[end]] == rank) ++end;
                    int m = end - i, room = budget - keptCount;
                    if (m <= room) for (int k = i; k < end; ++k) kept[keptCount++] = (int)order[k];
                    else for (int k = 0; k < room; ++k) kept[keptCount++] = (int)order[i + (int)((long)k * m / room)];
                    i = end;
                }
                Array.Sort(kept, 0, keptCount);
            }
            else
            {
                kept = null;
                keptCount = n;
            }
            var renumber = new int[s.PointCount];
            for (int i = 0; i < renumber.Length; ++i) renumber[i] = -1;
            for (int k = 0; k < keptCount; ++k)
            {
                int e = kept != null ? kept[k] : k;
                result.Edges.Add(new[] { Renumber(renumber, result.Points, s.Points, s.A[e]), Renumber(renumber, result.Points, s.Points, s.B[e]) });
            }
            return result;
        }

        private static int Get(int[] index, int i)
        {
            return i >= 0 && i < index.Length ? index[i] : -1;
        }

        /// <summary>0 for an edge between (nearly, under a degree) coplanar triangles, else 1 + four steps per doubling
        /// of angle x length (radian-centimetres): equal edges of a symmetric part share a rank, so the cut through a
        /// rank is even.</summary>
        private static int Rank(double angle, double length)
        {
            double ink = angle * length;
            if (!(angle >= Math.PI / 180) || !(ink > 0)) return 0;
            return 1 + Math.Max(0, (int)Math.Round(4 * Math.Log(1 + ink, 2)));
        }

        private static int Renumber(int[] map, List<int[]> outPoints, int[] points, int p)
        {
            int n = map[p];
            if (n >= 0) return n;
            n = outPoints.Count;
            map[p] = n;
            outPoints.Add(new[] { points[3 * p], points[3 * p + 1], points[3 * p + 2] });
            return n;
        }

        /// <summary>The edge a-b (found or added, first seen as a to b); a triangle's normal widens its angle to the
        /// largest between its first triangle and any other.</summary>
        private static int Add(EdgeSet s, LongMap edges, int a, int b, bool hasNormal, double nx, double ny, double nz)
        {
            int lo = Math.Min(a, b), hi = Math.Max(a, b);
            long key = ((long)lo << 32) | (uint)hi;
            int e = edges.GetOrAdd(key, s.EdgeCount);
            if (e == s.EdgeCount)
            {
                ++s.EdgeCount;
                if (e >= s.A.Length)
                {
                    int size = 2 * s.A.Length;
                    Array.Resize(ref s.A, size);
                    Array.Resize(ref s.B, size);
                    Array.Resize(ref s.Count, size);
                    Array.Resize(ref s.Nx, size);
                    Array.Resize(ref s.Ny, size);
                    Array.Resize(ref s.Nz, size);
                    Array.Resize(ref s.Angle, size);
                    Array.Resize(ref s.HasNormal, size);
                }
                s.A[e] = a;
                s.B[e] = b;
                if (hasNormal)
                {
                    s.HasNormal[e] = true;
                    s.Nx[e] = nx;
                    s.Ny[e] = ny;
                    s.Nz[e] = nz;
                }
                ++s.Count[e];
                return e;
            }
            ++s.Count[e];
            if (hasNormal)
            {
                if (!s.HasNormal[e])
                {
                    s.HasNormal[e] = true;
                    s.Nx[e] = nx;
                    s.Ny[e] = ny;
                    s.Nz[e] = nz;
                }
                else
                {
                    double dot = s.Nx[e] * nx + s.Ny[e] * ny + s.Nz[e] * nz;
                    s.Angle[e] = Math.Max(s.Angle[e], Math.Acos(Math.Max(-1.0, Math.Min(1.0, dot))));
                }
            }
            return e;
        }

        /// <summary>
        /// long -> int, open addressing with a multiplicative hash. Dictionary&lt;long, int&gt; hashes a long as its
        /// two halves XORed, and an edge key (two nearby point indices) or a welded point key then collides by the
        /// thousand: most of 0.19.30.0's time went there.
        /// </summary>
        private sealed class LongMap
        {
            private long[] keys;
            private int[] values;  // index + 1, 0 = empty
            private int count, shift;

            public LongMap(int capacity)
            {
                int size = 16;
                shift = 60;
                while (size < 2 * capacity) { size *= 2; --shift; }
                keys = new long[size];
                values = new int[size];
            }

            /// <summary>The value of `key`, or `value` after adding it.</summary>
            public int GetOrAdd(long key, int value)
            {
                int mask = keys.Length - 1;
                int i = unchecked((int)((ulong)(key * -7046029254386353131L) >> shift));
                while (values[i] != 0)
                {
                    if (keys[i] == key) return values[i] - 1;
                    i = (i + 1) & mask;
                }
                keys[i] = key;
                values[i] = value + 1;
                if (2 * ++count > keys.Length) Grow();
                return value;
            }

            private void Grow()
            {
                long[] oldKeys = keys;
                int[] oldValues = values;
                keys = new long[2 * oldKeys.Length];
                values = new int[2 * oldValues.Length];
                --shift;
                int mask = keys.Length - 1;
                for (int k = 0; k < oldKeys.Length; ++k)
                {
                    if (oldValues[k] == 0) continue;
                    int i = unchecked((int)((ulong)(oldKeys[k] * -7046029254386353131L) >> shift));
                    while (values[i] != 0) i = (i + 1) & mask;
                    keys[i] = oldKeys[k];
                    values[i] = oldValues[k];
                }
            }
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
            var sets = new List<EdgeSet>(parts.Count);
            var totals = new List<int>(parts.Count);
            foreach (WirePart p in parts)
            {
                EdgeSet all = Collect(p);
                sets.Add(all);
                totals.Add(all.Total);
            }
            int[] budgets = Budgets(totals, partBudget, vesselBudget);
            var sb = new StringBuilder(1024 + 16 * Math.Min(vesselBudget, 1 << 20));
            sb.Append("v=1 rev=").Append(revision.ToString(CultureInfo.InvariantCulture))
              .Append(" parts=").Append(parts.Count.ToString(CultureInfo.InvariantCulture))
              .Append(" stages=").Append(stages.ToString(CultureInfo.InvariantCulture)).Append('\n');
            for (int i = 0; i < parts.Count; ++i)
            {
                PartEdges e = Select(sets[i], budgets[i] < sets[i].Total ? budgets[i] : int.MaxValue);
                sets[i] = null;  // its arrays can go
                sb.Append("p=");
                Int(sb, parts[i].Stage).Append(',').Append(parts[i].Root ? '1' : '0').Append("\nx=");
                for (int k = 0; k < e.Points.Count; ++k)
                {
                    if (k > 0) sb.Append(',');
                    Int(Int(Int(sb, e.Points[k][0]).Append(':'), e.Points[k][1]).Append(':'), e.Points[k][2]);
                }
                sb.Append("\ne=");
                for (int k = 0; k < e.Edges.Count; ++k)
                {
                    if (k > 0) sb.Append(',');
                    Int(Int(sb, e.Edges[k][0]).Append(':'), e.Edges[k][1]);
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

        /// <summary>Appends `v` in invariant decimal digits without a temporary string (the text has ~100 k numbers).</summary>
        private static StringBuilder Int(StringBuilder sb, int v)
        {
            if (v == int.MinValue) return sb.Append(I(v));
            if (v < 0)
            {
                sb.Append('-');
                v = -v;
            }
            if (v < 10) return sb.Append((char)('0' + v));
            int div = 1;
            while (v / div >= 10) div *= 10;
            for (; div > 0; div /= 10) sb.Append((char)('0' + v / div % 10));
            return sb;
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
