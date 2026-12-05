using System;
using System.Collections.Generic;

namespace KSPSerialIO.Hmi
{
    /// <summary>How far a mesh can be simplified for a given geometric error: `Triangles[i]` is reachable with every
    /// collapse's error at most `Errors[i]` (mesh units, root-mean-square distance to the original planes). Errors
    /// ascend, triangles descend; below the first error the mesh keeps `Original` triangles.</summary>
    public sealed class ErrorCurve
    {
        public int Original;
        public readonly List<float> Errors = new List<float>();
        public readonly List<int> Triangles = new List<int>();

        public int TrianglesAt(double error)
        {
            int lo = 0, hi = Errors.Count - 1, found = -1;
            while (lo <= hi)
            {
                int mid = (lo + hi) / 2;
                if (Errors[mid] <= error) { found = mid; lo = mid + 1; } else hi = mid - 1;
            }
            return found < 0 ? Original : Triangles[found];
        }

        /// <summary>The smallest triangle count the simplifier reached (its last point).</summary>
        public int Floor { get { return Triangles.Count > 0 ? Triangles[Triangles.Count - 1] : Original; } }
    }

    /// <summary>
    /// Quadric error edge collapse (Garland and Heckbert) for the 3D vessel model, plain C# for a pool thread
    /// (0.19.31.0; vertex clustering before it left holes and crumpled engine bells, docs/hmi.rst "VESSEL 3D model").
    /// Vertices with the same position are welded into one topological vertex; the Unity vertices at that place (one per
    /// UV island side or hard-edge side) are its wedges. A collapse moves one welded vertex onto a neighbour (half-edge
    /// collapse: no new positions, every kept vertex keeps its own normal and UV, so a UV is never averaged across a seam)
    /// and is allowed only when it keeps the surface as it was topologically:
    /// interior vertices with one wedge move anywhere; vertices on an open border only along the border; vertices on a
    /// UV seam or hard edge (two wedges) only along the seam, each wedge onto the matching wedge of the other end;
    /// everything else (seam corners, cone tips, non-manifold places) never moves. The link condition (the two ends share
    /// no neighbour but the corners of the triangles on the edge) keeps a closed surface closed and manifold; a
    /// collapse that turns a triangle over is refused. Border edges add a perpendicular plane to the quadric so open
    /// rims keep their outline. Collapses go in passes (cheapest first, each touching a neighbourhood once) until the
    /// target. Deterministic.
    /// </summary>
    public static class MeshSimplifier
    {
        /// <summary>Wedges at one place whose normals lie within this cosine (about 25 degrees) and that share a UV
        /// are one vertex (a faceted surface becomes smooth; real hard edges stay split).</summary>
        public const double SmoothCos = 0.9;
        private const double BorderWeight = 4.0;
        /// <summary>A collapse may tilt a remaining triangle by up to about 78 degrees (cosine), never more.</summary>
        private const double FlipDot = 0.2;
        private const int Manifold = 0, Border = 1, Seam = 2, Locked = 3;

        /// <summary>The mesh simplified towards `target` triangles; `reached` says whether it got there. `curve`, when
        /// given, receives the error-versus-triangles points of the run (run with target 0 to measure a mesh).</summary>
        public static ModelMesh Simplify(ModelMesh m, int target, ErrorCurve curve, out bool reached)
        {
            var s = new State(m);
            s.Run(target, curve);
            reached = s.Count <= target;
            return s.Result();
        }

        private sealed class State
        {
            private readonly ModelMesh src;
            private readonly int n;
            private readonly float[] pos, nrm, uv;
            private readonly int[] wid;     // vertex -> welded id (only canonical vertices are used)
            private readonly double[] wpos; // welded id -> position
            private readonly double[] quad; // welded id -> 11 doubles: a2 ab ac ad b2 bc bd c2 cd d2 weight
            private readonly int[] tv;      // triangle corners (vertex ids)
            private readonly int[] tsub;
            private readonly bool[] alive;
            private readonly int welded;
            public int Count;

            public State(ModelMesh m)
            {
                src = m;
                n = m.VertexCount;
                pos = m.Positions;
                nrm = m.Normals != null && m.Normals.Length == 3 * n ? (float[])m.Normals.Clone() : null;
                uv = m.Uvs != null && m.Uvs.Length == 2 * n ? m.Uvs : null;
                // Weld places (snapped to a millionth of the mesh's size), then merge the vertices at each place that
                // share a UV and a normal within SmoothCos (normals averaged).
                double[] lo = { double.MaxValue, double.MaxValue, double.MaxValue }, hi = { double.MinValue, double.MinValue, double.MinValue };
                for (int i = 0; i < n; ++i)
                    for (int a = 0; a < 3; ++a) { lo[a] = Math.Min(lo[a], pos[3 * i + a]); hi[a] = Math.Max(hi[a], pos[3 * i + a]); }
                double diag = 0;
                for (int a = 0; a < 3 && n > 0; ++a) diag += (hi[a] - lo[a]) * (hi[a] - lo[a]);
                double snap = Math.Max(1e-9, Math.Sqrt(diag) * 1e-6);
                var places = new Dictionary<string, int>();
                var placeFirst = new List<int>();
                var placeMembers = new List<List<int>>();
                wid = new int[n];
                var canon = new int[n];
                for (int i = 0; i < n; ++i)
                {
                    string key = Snap(pos[3 * i], snap) + ":" + Snap(pos[3 * i + 1], snap) + ":" + Snap(pos[3 * i + 2], snap);
                    int p;
                    if (!places.TryGetValue(key, out p)) { p = placeFirst.Count; places[key] = p; placeFirst.Add(i); placeMembers.Add(new List<int>()); }
                    wid[i] = p;
                    canon[i] = i;
                    foreach (int j in placeMembers[p])
                    {
                        if (canon[j] != j) continue;
                        if (uv != null && (uv[2 * i] != uv[2 * j] || uv[2 * i + 1] != uv[2 * j + 1])) continue;
                        if (nrm != null)
                        {
                            double d = 0, li = 0, lj = 0;
                            for (int a = 0; a < 3; ++a) { d += nrm[3 * i + a] * nrm[3 * j + a]; li += nrm[3 * i + a] * nrm[3 * i + a]; lj += nrm[3 * j + a] * nrm[3 * j + a]; }
                            if (d < SmoothCos * Math.Sqrt(li * lj)) continue;
                        }
                        canon[i] = j;
                        break;
                    }
                    placeMembers[p].Add(i);
                }
                welded = placeFirst.Count;
                wpos = new double[3 * welded];
                for (int p = 0; p < welded; ++p)
                    for (int a = 0; a < 3; ++a) wpos[3 * p + a] = pos[3 * placeFirst[p] + a];
                if (nrm != null)  // a merged vertex's normal: the normalized sum of its members'
                {
                    var sum = new double[3 * n];
                    for (int i = 0; i < n; ++i)
                        for (int a = 0; a < 3; ++a) sum[3 * canon[i] + a] += nrm[3 * i + a];
                    for (int i = 0; i < n; ++i)
                    {
                        if (canon[i] != i) continue;
                        double l = Math.Sqrt(sum[3 * i] * sum[3 * i] + sum[3 * i + 1] * sum[3 * i + 1] + sum[3 * i + 2] * sum[3 * i + 2]);
                        if (l > 0) for (int a = 0; a < 3; ++a) nrm[3 * i + a] = (float)(sum[3 * i + a] / l);
                    }
                }
                var corners = new List<int>();
                var subs = new List<int>();
                for (int s = 0; s < m.Submeshes.Count; ++s)
                {
                    int[] t = m.Submeshes[s];
                    for (int k = 0; k + 2 < t.Length; k += 3)
                    {
                        if (t[k] < 0 || t[k] >= n || t[k + 1] < 0 || t[k + 1] >= n || t[k + 2] < 0 || t[k + 2] >= n) continue;
                        int a = canon[t[k]], b = canon[t[k + 1]], c = canon[t[k + 2]];
                        if (wid[a] == wid[b] || wid[b] == wid[c] || wid[a] == wid[c]) continue;  // no area
                        corners.Add(a); corners.Add(b); corners.Add(c);
                        subs.Add(s);
                    }
                }
                tv = corners.ToArray();
                tsub = subs.ToArray();
                Count = tsub.Length;
                alive = new bool[Count];
                for (int t = 0; t < Count; ++t) alive[t] = true;
                quad = new double[11 * welded];
                var edges = new Dictionary<long, int>();
                for (int t = 0; t < Count; ++t)
                    for (int k = 0; k < 3; ++k) { long e = Edge(wid[tv[3 * t + k]], wid[tv[3 * t + (k + 1) % 3]]); int c; edges.TryGetValue(e, out c); edges[e] = c + 1; }
                for (int t = 0; t < Count; ++t)
                {
                    int p0 = wid[tv[3 * t]], p1 = wid[tv[3 * t + 1]], p2 = wid[tv[3 * t + 2]];
                    double[] nn = Normal(p0, p1, p2);
                    double len = Math.Sqrt(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
                    if (len <= 0) continue;
                    for (int a = 0; a < 3; ++a) nn[a] /= len;
                    double d = -(nn[0] * wpos[3 * p0] + nn[1] * wpos[3 * p0 + 1] + nn[2] * wpos[3 * p0 + 2]);
                    foreach (int p in new[] { p0, p1, p2 }) AddPlane(p, nn[0], nn[1], nn[2], d, len / 2);
                    for (int k = 0; k < 3; ++k)  // open border edge: a plane through it, perpendicular to the face
                    {
                        int a = wid[tv[3 * t + k]], b = wid[tv[3 * t + (k + 1) % 3]];
                        if (edges.ContainsKey(Edge(b, a))) continue;
                        double[] e = { wpos[3 * b] - wpos[3 * a], wpos[3 * b + 1] - wpos[3 * a + 1], wpos[3 * b + 2] - wpos[3 * a + 2] };
                        double el = e[0] * e[0] + e[1] * e[1] + e[2] * e[2];
                        double[] pn = { e[1] * nn[2] - e[2] * nn[1], e[2] * nn[0] - e[0] * nn[2], e[0] * nn[1] - e[1] * nn[0] };
                        double pl = Math.Sqrt(pn[0] * pn[0] + pn[1] * pn[1] + pn[2] * pn[2]);
                        if (pl <= 0) continue;
                        for (int c = 0; c < 3; ++c) pn[c] /= pl;
                        double pd = -(pn[0] * wpos[3 * a] + pn[1] * wpos[3 * a + 1] + pn[2] * wpos[3 * a + 2]);
                        AddPlane(a, pn[0], pn[1], pn[2], pd, el * BorderWeight);
                        AddPlane(b, pn[0], pn[1], pn[2], pd, el * BorderWeight);
                    }
                }
            }

            /// <summary>A coordinate on the weld grid as text (-0 and 0 are one place).</summary>
            private static string Snap(float v, double snap)
            {
                return (Math.Round(v / snap) + 0.0).ToString("R", System.Globalization.CultureInfo.InvariantCulture);
            }

            private long Edge(int a, int b) { return (long)a * welded + b; }

            private double[] Normal(int p0, int p1, int p2)
            {
                double[] e1 = new double[3], e2 = new double[3];
                for (int a = 0; a < 3; ++a) { e1[a] = wpos[3 * p1 + a] - wpos[3 * p0 + a]; e2[a] = wpos[3 * p2 + a] - wpos[3 * p0 + a]; }
                return new[] { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
            }

            private void AddPlane(int p, double a, double b, double c, double d, double w)
            {
                int o = 11 * p;
                quad[o] += w * a * a; quad[o + 1] += w * a * b; quad[o + 2] += w * a * c; quad[o + 3] += w * a * d;
                quad[o + 4] += w * b * b; quad[o + 5] += w * b * c; quad[o + 6] += w * b * d;
                quad[o + 7] += w * c * c; quad[o + 8] += w * c * d; quad[o + 9] += w * d * d; quad[o + 10] += w;
            }

            /// <summary>The RMS distance of `at`'s position to the planes of p's and q's quadrics together.</summary>
            private double Cost(int p, int q, int at)
            {
                double x = wpos[3 * at], y = wpos[3 * at + 1], z = wpos[3 * at + 2];
                int o = 11 * p, r = 11 * q;
                double e = (quad[o] + quad[r]) * x * x + 2 * (quad[o + 1] + quad[r + 1]) * x * y + 2 * (quad[o + 2] + quad[r + 2]) * x * z +
                           2 * (quad[o + 3] + quad[r + 3]) * x + (quad[o + 4] + quad[r + 4]) * y * y + 2 * (quad[o + 5] + quad[r + 5]) * y * z +
                           2 * (quad[o + 6] + quad[r + 6]) * y + (quad[o + 7] + quad[r + 7]) * z * z + 2 * (quad[o + 8] + quad[r + 8]) * z +
                           (quad[o + 9] + quad[r + 9]);
                double w = quad[o + 10] + quad[r + 10];
                return w > 0 ? Math.Sqrt(Math.Max(0, e) / w) : 0;
            }

            public void Run(int target, ErrorCurve curve)
            {
                if (curve != null) { curve.Original = TriangleCount(src); curve.Errors.Clear(); curve.Triangles.Clear(); }
                double maxError = 0, bucket = -1;
                Action record = () =>
                {
                    if (curve == null) return;
                    int last = curve.Errors.Count - 1;
                    if (last >= 0 && maxError <= bucket * 1.05 + 1e-12) { curve.Errors[last] = (float)maxError; curve.Triangles[last] = Count; }
                    else { curve.Errors.Add((float)maxError); curve.Triangles.Add(Count); bucket = maxError; }
                };
                var start = new int[welded + 1];
                var list = new int[3 * Count];
                var kind = new int[welded];
                var locked = new bool[welded];
                var mark = new int[welded];
                int stamp = 0;
                for (int pass = 0; pass < 400 && Count > target; ++pass)
                {
                    // Adjacency: the live triangles of each welded vertex.
                    Array.Clear(start, 0, start.Length);
                    for (int t = 0; t < tsub.Length; ++t)
                        if (alive[t]) for (int k = 0; k < 3; ++k) ++start[wid[tv[3 * t + k]] + 1];
                    for (int p = 0; p < welded; ++p) start[p + 1] += start[p];
                    var fill = (int[])start.Clone();
                    for (int t = 0; t < tsub.Length; ++t)
                        if (alive[t]) for (int k = 0; k < 3; ++k) list[fill[wid[tv[3 * t + k]]]++] = t;
                    // Each vertex's kind and its cheapest allowed collapse.
                    var candP = new List<int>();
                    var candQ = new List<int>();
                    var candCost = new List<double>();
                    var neighbours = new List<int>();
                    var options = new List<KeyValuePair<double, int>>();
                    for (int p = 0; p < welded; ++p)
                    {
                        locked[p] = false;
                        kind[p] = Locked;
                        if (start[p] == start[p + 1]) continue;
                        neighbours.Clear();
                        ++stamp;
                        int wedge0 = -1, wedge1 = -1, wedges = 0;
                        for (int i = start[p]; i < start[p + 1]; ++i)
                        {
                            int t = list[i];
                            for (int k = 0; k < 3; ++k)
                            {
                                int v = tv[3 * t + k], q = wid[v];
                                if (q == p)
                                {
                                    if (v != wedge0 && v != wedge1) { if (wedges == 0) wedge0 = v; else if (wedges == 1) wedge1 = v; ++wedges; }
                                }
                                else if (mark[q] != stamp) { mark[q] = stamp; neighbours.Add(q); }
                            }
                        }
                        int borders = 0, seams = 0, triangles = start[p + 1] - start[p];
                        bool bad = wedges > 2;
                        foreach (int q in neighbours)
                        {
                            int fwd = Directed(p, q, start, list), back = Directed(q, p, start, list);
                            bool hasF = fwd >= 0, hasB = back >= 0;
                            if (fwd == -2 || back == -2) { bad = true; break; }
                            if (hasF != hasB) ++borders;
                            else if (At(fwd, p) != At(back, p)) ++seams;  // the wedges differ at p's end
                        }
                        if (bad) continue;
                        if (wedges == 1 && borders == 0 && seams == 0 && neighbours.Count == triangles) kind[p] = Manifold;
                        else if (wedges == 1 && borders == 2 && seams == 0 && neighbours.Count == triangles + 1) kind[p] = Border;
                        else if (wedges == 2 && borders == 0 && seams == 2 && neighbours.Count == triangles) kind[p] = Seam;
                        else continue;
                        options.Clear();
                        foreach (int q in neighbours)
                        {
                            int fwd = Directed(p, q, start, list), back = Directed(q, p, start, list);
                            bool hasF = fwd >= 0, hasB = back >= 0;
                            if (kind[p] == Border && hasF == hasB) continue;  // a border vertex moves along the border
                            if (kind[p] == Seam && (hasF != hasB || At(fwd, p) == At(back, p))) continue;  // a seam vertex along the seam
                            // An interior vertex never moves onto a place whose wedges differ across the edge (a cone
                            // tip with one UV per triangle): it could take only one of them.
                            if (kind[p] == Manifold && At(fwd, q) != At(back, q)) continue;
                            options.Add(new KeyValuePair<double, int>(Cost(p, q, q), q));
                        }
                        // The cheapest neighbour the collapse is valid for (a few tried; skinny strips often turn over).
                        options.Sort((x, y) => x.Key != y.Key ? x.Key.CompareTo(y.Key) : x.Value.CompareTo(y.Value));
                        for (int i = 0; i < options.Count && i < 4; ++i)
                        {
                            double ignored = 0;
                            if (!Collapse(p, options[i].Value, kind[p], start, list, mark, ref stamp, 0, ref ignored, null, false)) continue;
                            candP.Add(p); candQ.Add(options[i].Value); candCost.Add(options[i].Key);
                            break;
                        }
                    }
                    if (candP.Count == 0) break;
                    var order = new int[candP.Count];
                    for (int i = 0; i < order.Length; ++i) order[i] = i;
                    var costs = candCost.ToArray();
                    var ps = candP.ToArray();
                    Array.Sort(order, (x, y) => costs[x] != costs[y] ? costs[x].CompareTo(costs[y]) : ps[x].CompareTo(ps[y]));
                    double limit = costs[order[Math.Min(order.Length - 1, order.Length / 3)]] * 2 + 1e-12;
                    int done = 0;
                    for (int oi = 0; oi < order.Length && Count > target; ++oi)
                    {
                        int c = order[oi];
                        if (costs[c] > limit && done > 0) break;
                        int p = candP[c], q = candQ[c];
                        if (locked[p] || locked[q]) continue;
                        if (!Collapse(p, q, kind[p], start, list, mark, ref stamp, costs[c], ref maxError, record, true)) continue;
                        ++done;
                        locked[p] = locked[q] = true;
                        for (int i = start[p]; i < start[p + 1]; ++i)
                            for (int k = 0; k < 3; ++k) locked[wid[tv[3 * list[i] + k]]] = true;
                    }
                    if (done == 0) break;
                }
                if (curve != null) record();
            }

            /// <summary>The live triangle with the directed edge p->q (-1 none, -2 more than one: not manifold).</summary>
            private int Directed(int p, int q, int[] start, int[] list)
            {
                int found = -1;
                for (int i = start[p]; i < start[p + 1]; ++i)
                {
                    int t = list[i];
                    if (!alive[t]) continue;
                    for (int k = 0; k < 3; ++k)
                        if (wid[tv[3 * t + k]] == p && wid[tv[3 * t + (k + 1) % 3]] == q) { if (found >= 0) return -2; found = t; }
                }
                return found;
            }

            /// <summary>The vertex triangle t uses at welded place p (-1 if none).</summary>
            private int At(int t, int p)
            {
                for (int k = 0; k < 3; ++k) if (wid[tv[3 * t + k]] == p) return tv[3 * t + k];
                return -1;
            }

            private bool Collapse(int p, int q, int kindP, int[] start, int[] list, int[] mark, ref int stamp, double cost, ref double maxError, Action record, bool apply)
            {
                // Link condition: p and q share no neighbour but the third corners of the triangles on edge pq.
                ++stamp;
                int opposite = 0, edgeTris = 0;
                for (int i = start[p]; i < start[p + 1]; ++i)
                {
                    int t = list[i];
                    if (!alive[t] || At(t, q) < 0) continue;
                    ++edgeTris;
                    for (int k = 0; k < 3; ++k) { int r = wid[tv[3 * t + k]]; if (r != p && r != q && mark[r] != stamp) { mark[r] = stamp; ++opposite; } }
                }
                if (edgeTris == 0) return false;
                int neighStamp = stamp;
                ++stamp;
                int common = 0;
                for (int i = start[q]; i < start[q + 1]; ++i)
                {
                    int t = list[i];
                    if (!alive[t]) continue;
                    for (int k = 0; k < 3; ++k)
                    {
                        int r = wid[tv[3 * t + k]];
                        if (r == p || r == q || mark[r] == stamp) continue;
                        if (mark[r] == neighStamp) { mark[r] = stamp; ++common; continue; }
                        // r is a neighbour of q; is it also one of p's (not on the edge)?
                        for (int j = start[p]; j < start[p + 1]; ++j)
                        {
                            int u = list[j];
                            if (alive[u] && At(u, r) >= 0) return false;
                        }
                    }
                }
                if (common != opposite) return false;
                // Wedge map: p's wedges onto q's, by the triangles on the edge.
                int fromA = -1, toA = -1, fromB = -1, toB = -1;
                for (int i = start[p]; i < start[p + 1]; ++i)
                {
                    int t = list[i];
                    if (!alive[t] || At(t, q) < 0) continue;
                    int a = At(t, p), b = At(t, q);
                    if (fromA < 0 || fromA == a) { fromA = a; toA = b; }
                    else if (fromB < 0 || fromB == a) { fromB = a; toB = b; }
                }
                if (kindP == Seam ? fromB < 0 : fromB >= 0) return false;
                // No triangle may turn over or collapse to a sliver.
                for (int i = start[p]; i < start[p + 1]; ++i)
                {
                    int t = list[i];
                    if (!alive[t] || At(t, q) >= 0) continue;
                    int a = wid[tv[3 * t]], b = wid[tv[3 * t + 1]], c = wid[tv[3 * t + 2]];
                    double[] before = Normal(a, b, c);
                    double[] after = Normal(a == p ? q : a, b == p ? q : b, c == p ? q : c);
                    double lb = Math.Sqrt(before[0] * before[0] + before[1] * before[1] + before[2] * before[2]);
                    double la = Math.Sqrt(after[0] * after[0] + after[1] * after[1] + after[2] * after[2]);
                    if (la <= 0 || lb <= 0) return false;
                    if ((before[0] * after[0] + before[1] * after[1] + before[2] * after[2]) <= FlipDot * la * lb) return false;
                }
                if (!apply) return true;
                if (cost > maxError) { record(); maxError = cost; }
                for (int i = start[p]; i < start[p + 1]; ++i)
                {
                    int t = list[i];
                    if (!alive[t]) continue;
                    if (At(t, q) >= 0) { alive[t] = false; --Count; continue; }
                    for (int k = 0; k < 3; ++k)
                    {
                        int v = tv[3 * t + k];
                        if (v == fromA) tv[3 * t + k] = toA;
                        else if (v == fromB) tv[3 * t + k] = toB;
                    }
                }
                for (int a = 0; a < 11; ++a) quad[11 * q + a] += quad[11 * p + a];
                return true;
            }

            /// <summary>The live triangles per submesh over the vertices they use (numbered by first use), each with its
            /// welded place's position and its own normal and UV.</summary>
            public ModelMesh Result()
            {
                var index = new Dictionary<int, int>();
                var order = new List<int>();
                var r = new ModelMesh();
                for (int s = 0; s < src.Submeshes.Count; ++s)
                {
                    var tris = new List<int>();
                    for (int t = 0; t < tsub.Length; ++t)
                    {
                        if (!alive[t] || tsub[t] != s) continue;
                        for (int k = 0; k < 3; ++k)
                        {
                            int v = tv[3 * t + k], j;
                            if (!index.TryGetValue(v, out j)) { j = order.Count; index[v] = j; order.Add(v); }
                            tris.Add(j);
                        }
                    }
                    r.Submeshes.Add(tris.ToArray());
                }
                r.Positions = new float[3 * order.Count];
                if (nrm != null) r.Normals = new float[3 * order.Count];
                if (uv != null) r.Uvs = new float[2 * order.Count];
                for (int i = 0; i < order.Count; ++i)
                {
                    int v = order[i];
                    for (int a = 0; a < 3; ++a)
                    {
                        r.Positions[3 * i + a] = (float)wpos[3 * wid[v] + a];
                        if (nrm != null) r.Normals[3 * i + a] = nrm[3 * v + a];
                    }
                    if (uv != null) { r.Uvs[2 * i] = uv[2 * v]; r.Uvs[2 * i + 1] = uv[2 * v + 1]; }
                }
                if (src.Normals != null && r.Normals == null) r.Normals = new float[3 * order.Count];
                return r;
            }

            private static int TriangleCount(ModelMesh m)
            {
                int c = 0;
                foreach (int[] s in m.Submeshes) c += s.Length / 3;
                return c;
            }
        }
    }
}
