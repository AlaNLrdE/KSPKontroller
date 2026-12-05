// The VESSEL wireframe's edge extraction and text as of plugin 0.19.30.0 (VesselWireFormat.Edges / Wire before the
// 0.19.32.0 speed-up), kept verbatim as the reference: the plugin's faster version must give the same text.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using KSPSerialIO.Hmi;

internal static class VesselWireReference
{
        private sealed class Edge
        {
            public int A, B, Index, Count;
            public double[] Normal;
            /// <summary>The largest angle between two of its triangles (radians); Math.PI for a border or a line.</summary>
            public double Angle;
            /// <summary>Its length (cm).</summary>
            public double Length;
        }

        private static int Cm(double metres) { return VesselWireFormat.Cm(metres); }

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
        public static VesselWireFormat.PartEdges Edges(WirePart part, int budget)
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
            var result = new VesselWireFormat.PartEdges { Total = list.Count };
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

        /// <summary>
        /// "v=1 rev=N parts=K stages=S", then per part "p=stage,root" (root 1 or 0), "x=x:y:z,..." (points, cm),
        /// "e=a:b,..." (edges, indices into the part's points) and one "g=x:y:z:dx:dy:dz:K" per engine (thrust
        /// transform position in cm, exhaust direction in thousandths, propellant class).
        /// </summary>
        public static string Wire(uint revision, int stages, IList<WirePart> parts, int partBudget, int vesselBudget)
        {
            var edges = new List<VesselWireFormat.PartEdges>(parts.Count);
            var totals = new List<int>(parts.Count);
            foreach (WirePart p in parts)
            {
                VesselWireFormat.PartEdges all = Edges(p, int.MaxValue);
                edges.Add(all);
                totals.Add(all.Edges.Count);
            }
            int[] budgets = VesselWireFormat.Budgets(totals, partBudget, vesselBudget);
            var sb = new StringBuilder();
            sb.Append("v=1 rev=").Append(revision.ToString(CultureInfo.InvariantCulture))
              .Append(" parts=").Append(parts.Count.ToString(CultureInfo.InvariantCulture))
              .Append(" stages=").Append(stages.ToString(CultureInfo.InvariantCulture)).Append('\n');
            for (int i = 0; i < parts.Count; ++i)
            {
                VesselWireFormat.PartEdges e = budgets[i] < edges[i].Edges.Count ? Edges(parts[i], budgets[i]) : edges[i];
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

        private static string I(int v)
        {
            return v.ToString(CultureInfo.InvariantCulture);
        }
}
