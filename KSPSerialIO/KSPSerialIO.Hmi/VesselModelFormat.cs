using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>One distinct mesh of the 3D vessel model in its own (mesh) space, as Unity holds it: positions and
    /// normals (x, y, z per vertex), UVs (u, v per vertex; null without), and one triangle list per submesh (one
    /// material each).</summary>
    public sealed class ModelMesh
    {
        public float[] Positions = new float[0];
        public float[] Normals;
        public float[] Uvs;
        public List<int[]> Submeshes = new List<int[]>();
        public int VertexCount { get { return Positions.Length / 3; } }
    }

    /// <summary>A submesh's material: its main texture's key ("-" for none) and base colour (0xRRGGBB).</summary>
    public sealed class ModelMaterial
    {
        public string Texture = "-";
        public int Color = 0xFFFFFF;
    }

    /// <summary>A distinct mesh's claim on the vessel budget (VesselModelFormat.Allocate): its triangles, how often it
    /// is placed, its largest placed scale (mesh units to metres) and bounding-box diagonal (metres), its error curve
    /// (null: unknown, all its triangles at any error) and the budget it gets.</summary>
    public sealed class MeshDemand
    {
        public string Name = "";
        public int Triangles;
        public int Instances;
        public double Scale = 1;
        public double Size;
        public ErrorCurve Curve;
        public int Budget;
    }

    /// <summary>A mesh placed in the vessel: the wireframe part it belongs to (wire order, same revision), the mesh
    /// key, the 3x4 transform from mesh space into the root part's frame (row-major rotation/scale, then the
    /// translation in metres) and one material per submesh.</summary>
    public sealed class ModelInstance
    {
        public int Part;
        public string Mesh = "";
        public double[] Matrix = { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
        public List<ModelMaterial> Materials = new List<ModelMaterial>();
    }

    /// <summary>
    /// The 3D vessel model's text format v1 (docs/hmi.rst "VESSEL 3D model"): a manifest of placed meshes per
    /// revision, and every distinct mesh and texture as its own text, keyed by a content hash (FNV-1a 64) so the HMI
    /// fetches and caches each one once. Integers only. Plain C# without game types: tools/plugin-shipreport-tests
    /// writes hmi-cpp/tests/data/vessel_model_v1.txt with it, the fixture the HMI parser and kspsim share.
    /// </summary>
    public static class VesselModelFormat
    {
        public const int Version = 1;
        /// <summary>Triangles kept per distinct mesh at most.</summary>
        public const int MeshTriangleBudget = 6000;
        /// <summary>Triangles drawn per vessel at most, over every placed mesh: the HMI rasterizes them with a CPU z-buffer
        /// on a worker thread (docs/hmi.rst "VESSEL 3D model", budget).</summary>
        public const int VesselTriangleBudget = 60000;
        /// <summary>A mesh whose placed bounding box is smaller than this fraction of the vessel's (diagonals) is left
        /// out: bolts, rivets, flags and small antennas are a pixel or two on the HMI.</summary>
        public const double TinyFraction = 0.006;
        /// <summary>A kept mesh never gets fewer triangles than this (or its own count, when smaller).</summary>
        public const int MinMeshTriangles = 8;
        /// <summary>Textures are read back at most this size (pixels per side).</summary>
        public const int MaxTextureSize = 128;

        private static string I(long v) { return v.ToString(CultureInfo.InvariantCulture); }

        /// <summary>FNV-1a 64 of the bytes, 16 lowercase hex digits.</summary>
        public static string Fnv64(byte[] bytes)
        {
            ulong h = 14695981039346656037UL;
            unchecked
            {
                foreach (byte b in bytes) { h ^= b; h *= 1099511628211UL; }
            }
            return h.ToString("x16", CultureInfo.InvariantCulture);
        }

        /// <summary>FNV-1a 64 of an ASCII text.</summary>
        public static string Fnv64(string text) { return Fnv64(Encoding.ASCII.GetBytes(text)); }

        public static int TriangleCount(ModelMesh m)
        {
            int n = 0;
            foreach (int[] s in m.Submeshes) n += s.Length / 3;
            return n;
        }

        /// <summary>
        /// Shares VesselTriangleBudget over the vessel's distinct meshes by visual importance (0.19.31.0; before, one cap
        /// for every mesh gave a 5 m tank, the pod and each engine bell the ~520 triangles of a bolt): all meshes are
        /// simplified to one common geometric error `error` (metres, in the vessel's frame), the smallest for which
        /// the placed total (each mesh's triangles times its instances) fits. A mesh's triangles at that error come
        /// from its ErrorCurve (measured by MeshSimplifier, in mesh units, so scaled by the mesh's largest placed
        /// scale): flat, big surfaces (tank walls) reach it with few triangles, curved ones (engine bells, nozzles,
        /// domes) need more, and a mesh is counted once however often it is placed. A mesh smaller than TinyFraction
        /// of the vessel, or than the error itself, is dropped (budget 0). Budgets are capped by MeshTriangleBudget
        /// and floored at MinMeshTriangles. `sticky`, the error of the previous export, is kept when it still fits
        /// and uses at least three quarters of the budget, so staging reuses every decimated mesh. Returns the error.
        /// </summary>
        public static double Allocate(IList<MeshDemand> meshes, double vesselSize, double sticky)
        {
            Func<double, long> total = e => { long t = 0; foreach (MeshDemand d in meshes) t += (long)BudgetAt(d, e, vesselSize) * Math.Max(1, d.Instances); return t; };
            double error;
            if (total(0) <= VesselTriangleBudget) error = 0;
            else if (sticky > 0 && total(sticky) <= VesselTriangleBudget && total(sticky) >= VesselTriangleBudget * 3 / 4) error = sticky;
            else
            {
                double hi = Math.Max(1e-3, vesselSize);
                for (int i = 0; i < 40 && total(hi) > VesselTriangleBudget; ++i) hi *= 2;
                double lo = hi * 1e-7;  // bisect in log space: the smallest error that fits, to 0.1 %
                if (total(lo) <= VesselTriangleBudget) hi = lo;
                while (hi > lo * 1.001)
                {
                    double mid = Math.Sqrt(lo * hi);
                    if (total(mid) <= VesselTriangleBudget) hi = mid; else lo = mid;
                }
                error = hi;
            }
            foreach (MeshDemand d in meshes) d.Budget = BudgetAt(d, error, vesselSize);
            return error;
        }

        /// <summary>One mesh's budget at a common error (Allocate).</summary>
        public static int BudgetAt(MeshDemand d, double error, double vesselSize)
        {
            if (d.Triangles <= 0) return 0;
            if (d.Size < TinyFraction * vesselSize || (error > 0 && d.Size < error)) return 0;
            int n = d.Curve != null ? d.Curve.TrianglesAt(error / Math.Max(1e-9, d.Scale)) : d.Triangles;
            n = Math.Min(n, MeshTriangleBudget);
            return Math.Max(n, Math.Min(d.Triangles, MinMeshTriangles));
        }

        /// <summary>
        /// A mesh simplified to at most `budget` triangles (none for 0): MeshSimplifier's quadric edge collapse, which
        /// keeps closed surfaces closed, borders, hard edges and UV seams; vertex clustering (Cluster) only finishes a
        /// mesh the edge collapse could not bring down far enough (many tiny loose pieces, locked corners). A mesh
        /// within the budget comes back unchanged. Deterministic. `method` says what was done ("kept", "qem",
        /// "qem+cluster", "dropped").
        /// </summary>
        public static ModelMesh Decimate(ModelMesh m, int budget, out string method)
        {
            if (TriangleCount(m) <= budget) { method = "kept"; return m; }
            if (budget <= 0)
            {
                method = "dropped";
                var empty = new ModelMesh();
                foreach (int[] s in m.Submeshes) empty.Submeshes.Add(new int[0]);
                if (m.Normals != null) empty.Normals = new float[0];
                if (m.Uvs != null) empty.Uvs = new float[0];
                return empty;
            }
            bool reached;
            ModelMesh r = MeshSimplifier.Simplify(m, budget, null, out reached);
            method = "qem";
            if (reached) return r;
            method = "qem+cluster";
            return Cluster(r, budget);
        }

        /// <summary>Decimate without the method.</summary>
        public static ModelMesh Decimate(ModelMesh m, int budget) { string method; return Decimate(m, budget, out method); }

        /// <summary>
        /// Vertex clustering down to `budget` triangles (the last resort of Decimate since 0.19.31.0): vertices on a grid over the mesh's bounds share the position of
        /// the first one of their cell (split by the normal's octant, so hard edges survive) and, inside a cell, merge
        /// only with vertices whose UV lies in the same 1/UvCells square of the texture: a UV seam (the same place
        /// twice, once per side of the texture island) stays two vertices. Each merged vertex takes the normal and UV
        /// of its member nearest to the cell's position.
        /// Triangles whose corners share a position cell go, repeated ones too, unused vertices are dropped; the grid
        /// coarsens until the mesh fits (the last resort keeps the first `budget` triangles). A mesh within the budget
        /// comes back unchanged. Deterministic.
        /// Before 0.19.15.0 a cell kept its first vertex's UV for every merged vertex: on a decimated tank most
        /// triangles stretched across the whole texture atlas and showed its black gaps (the HMI's black patches).
        /// </summary>
        public static ModelMesh Cluster(ModelMesh m, int budget)
        {
            if (TriangleCount(m) <= budget) return m;
            int n = m.VertexCount;
            bool uvs = m.Uvs != null && m.Uvs.Length == 2 * n;
            float[] lo = { float.MaxValue, float.MaxValue, float.MaxValue }, hi = { float.MinValue, float.MinValue, float.MinValue };
            for (int i = 0; i < n; ++i)
                for (int a = 0; a < 3; ++a) { lo[a] = Math.Min(lo[a], m.Positions[3 * i + a]); hi[a] = Math.Max(hi[a], m.Positions[3 * i + a]); }
            var place = new int[n];  // the vertex whose position the cell takes
            var remap = new int[n];  // the vertex that stands for this one (same cell, octant and UV square)
            foreach (int grid in new[] { 96, 64, 48, 32, 24, 16, 12, 8, 6, 4, 3, 2 })
            {
                var cell = new Dictionary<long, int>();
                var cluster = new Dictionary<long, int>();
                var best = new List<int>();
                var bestDistance = new List<double>();
                for (int i = 0; i < n; ++i)
                {
                    long key = 0;
                    for (int a = 0; a < 3; ++a)
                    {
                        double span = hi[a] - lo[a];
                        int c = span > 0 ? (int)Math.Min(grid - 1, Math.Floor((m.Positions[3 * i + a] - lo[a]) / span * grid)) : 0;
                        key = key * 128 + c;
                    }
                    int octant = 0;
                    if (m.Normals != null)
                        for (int a = 0; a < 3; ++a) octant = octant * 2 + (m.Normals[3 * i + a] < 0 ? 1 : 0);
                    key = key * 8 + octant;
                    int first;
                    if (!cell.TryGetValue(key, out first)) { first = i; cell[key] = i; }
                    place[i] = first;
                    if (uvs)
                    {
                        long cu = UvCell(m.Uvs[2 * i]), cv = UvCell(m.Uvs[2 * i + 1]);
                        key = (key << 26) | (cu << 13) | cv;
                    }
                    int group;
                    if (!cluster.TryGetValue(key, out group)) { group = best.Count; cluster[key] = group; best.Add(i); bestDistance.Add(double.MaxValue); }
                    remap[i] = group;
                    double d = 0;  // how far from the cell's position: the nearest one's UV fits it best
                    for (int a = 0; a < 3; ++a) { double e = m.Positions[3 * i + a] - m.Positions[3 * place[i] + a]; d += e * e; }
                    if (d < bestDistance[group]) { bestDistance[group] = d; best[group] = i; }
                }
                for (int i = 0; i < n; ++i) remap[i] = best[remap[i]];
                var subs = new List<int[]>();
                int count = 0;
                foreach (int[] s in m.Submeshes)
                {
                    var kept = new List<int>();
                    var seen = new HashSet<long>();
                    for (int t = 0; t + 2 < s.Length; t += 3)
                    {
                        int a = remap[s[t]], b = remap[s[t + 1]], c = remap[s[t + 2]];
                        if (place[a] == place[b] || place[b] == place[c] || place[a] == place[c]) continue;  // no area left
                        int lowest = Math.Min(a, Math.Min(b, c));  // the same triangle in any rotation
                        long id = lowest == a ? ((long)a * n + b) * n + c : lowest == b ? ((long)b * n + c) * n + a : ((long)c * n + a) * n + b;
                        if (!seen.Add(id)) continue;
                        kept.Add(a); kept.Add(b); kept.Add(c);
                    }
                    subs.Add(kept.ToArray());
                    count += kept.Count / 3;
                }
                if (count <= budget || grid == 2)
                {
                    if (count > budget)  // last resort: the first triangles of each submesh, in proportion
                        for (int s = 0; s < subs.Count; ++s)
                        {
                            int keep = (int)((long)subs[s].Length / 3 * budget / count);
                            int[] cut = subs[s];
                            Array.Resize(ref cut, keep * 3);
                            subs[s] = cut;
                        }
                    return Compact(m, subs, place);
                }
            }
            return m;
        }

        /// <summary>UV squares per texture side that decimation never merges across (Decimate).</summary>
        public const int UvCells = 8;

        /// <summary>The UV square of a coordinate along one axis, 0..8191 (13 bits; tiled UVs far outside 0..1 clamp).</summary>
        private static long UvCell(float v)
        {
            double c = Math.Floor(v * UvCells);
            if (double.IsNaN(c)) c = 0;
            return (long)Math.Max(-4096, Math.Min(4095, c)) + 4096;
        }

        /// <summary>The mesh with only the vertices `subs` use, numbered by first use; each takes the position of
        /// `place[v]` (its decimation cell) and its own normal and UV.</summary>
        private static ModelMesh Compact(ModelMesh m, List<int[]> subs, int[] place)
        {
            var index = new Dictionary<int, int>();
            var order = new List<int>();
            var outSubs = new List<int[]>();
            foreach (int[] s in subs)
            {
                var t = new int[s.Length];
                for (int i = 0; i < s.Length; ++i)
                {
                    int j;
                    if (!index.TryGetValue(s[i], out j)) { j = order.Count; index[s[i]] = j; order.Add(s[i]); }
                    t[i] = j;
                }
                outSubs.Add(t);
            }
            var r = new ModelMesh { Positions = new float[order.Count * 3], Submeshes = outSubs };
            if (m.Normals != null) r.Normals = new float[order.Count * 3];
            if (m.Uvs != null) r.Uvs = new float[order.Count * 2];
            for (int i = 0; i < order.Count; ++i)
            {
                int o = order[i];
                for (int a = 0; a < 3; ++a)
                {
                    r.Positions[3 * i + a] = m.Positions[3 * place[o] + a];
                    if (r.Normals != null) r.Normals[3 * i + a] = m.Normals[3 * o + a];
                }
                if (r.Uvs != null) { r.Uvs[2 * i] = m.Uvs[2 * o]; r.Uvs[2 * i + 1] = m.Uvs[2 * o + 1]; }
            }
            return r;
        }

        private static long Round(double v, double limit)
        {
            if (double.IsNaN(v)) return 0;
            v = Math.Round(v, MidpointRounding.AwayFromZero);
            return v > limit ? (long)limit : v < -limit ? (long)-limit : (long)v;
        }

        /// <summary>
        /// A mesh's text: "v=1 mesh=KEY verts=N tris=T subs=S", then "b=" its bounds (micrometres: x0:y0:z0:x1:y1:z1),
        /// "p=" positions quantized to 0..65535 over the bounds, "n=" normals in 1/127 ("n=" empty without), "u=" UVs in
        /// 1/4096 ("u=" empty without) and one "t=a:b:c,..." line per submesh. KEY is FNV-1a 64 of everything after the
        /// header line, so equal meshes share a key and the HMI can check what it cached.
        /// </summary>
        public static string MeshText(ModelMesh m, out string key)
        {
            int n = m.VertexCount;
            var lo = new long[3];
            var hi = new long[3];
            for (int a = 0; a < 3; ++a) { lo[a] = long.MaxValue; hi[a] = long.MinValue; }
            for (int i = 0; i < n; ++i)
                for (int a = 0; a < 3; ++a)
                {
                    double v = m.Positions[3 * i + a] * 1e6;
                    lo[a] = Math.Min(lo[a], (long)Math.Floor(Math.Max(-1e15, Math.Min(1e15, v))));
                    hi[a] = Math.Max(hi[a], (long)Math.Ceiling(Math.Max(-1e15, Math.Min(1e15, v))));
                }
            if (n == 0) for (int a = 0; a < 3; ++a) { lo[a] = 0; hi[a] = 0; }
            var body = new StringBuilder();
            body.Append("b=").Append(I(lo[0])).Append(':').Append(I(lo[1])).Append(':').Append(I(lo[2])).Append(':')
                .Append(I(hi[0])).Append(':').Append(I(hi[1])).Append(':').Append(I(hi[2])).Append("\np=");
            for (int i = 0; i < n; ++i)
            {
                if (i > 0) body.Append(',');
                for (int a = 0; a < 3; ++a)
                {
                    long span = hi[a] - lo[a];
                    long q = span > 0 ? Round((m.Positions[3 * i + a] * 1e6 - lo[a]) / span * 65535.0, 65535) : 0;
                    if (q < 0) q = 0;
                    if (a > 0) body.Append(':');
                    body.Append(I(q));
                }
            }
            body.Append("\nn=");
            if (m.Normals != null)
                for (int i = 0; i < n; ++i)
                {
                    if (i > 0) body.Append(',');
                    body.Append(I(Round(m.Normals[3 * i] * 127.0, 127))).Append(':').Append(I(Round(m.Normals[3 * i + 1] * 127.0, 127)))
                        .Append(':').Append(I(Round(m.Normals[3 * i + 2] * 127.0, 127)));
                }
            body.Append("\nu=");
            if (m.Uvs != null)
                for (int i = 0; i < n; ++i)
                {
                    if (i > 0) body.Append(',');
                    body.Append(I(Round(m.Uvs[2 * i] * 4096.0, 1e8))).Append(':').Append(I(Round(m.Uvs[2 * i + 1] * 4096.0, 1e8)));
                }
            body.Append('\n');
            foreach (int[] s in m.Submeshes)
            {
                body.Append("t=");
                for (int t = 0; t + 2 < s.Length; t += 3)
                {
                    if (t > 0) body.Append(',');
                    body.Append(I(s[t])).Append(':').Append(I(s[t + 1])).Append(':').Append(I(s[t + 2]));
                }
                body.Append('\n');
            }
            string text = body.ToString();
            key = Fnv64(text);
            return "v=1 mesh=" + key + " verts=" + I(n) + " tris=" + I(TriangleCount(m)) + " subs=" + I(m.Submeshes.Count) + "\n" + text;
        }

        /// <summary>A 24-bit BMP file (BITMAPINFOHEADER, rows bottom-up, padded to 4 bytes) of `rgb`: w x h pixels,
        /// three bytes each (R, G, B), rows from the bottom one up (Unity's ReadPixels order).</summary>
        public static byte[] Bmp(int w, int h, byte[] rgb)
        {
            int row = (w * 3 + 3) & ~3, size = 54 + row * h;
            var b = new byte[size];
            Action<int, int> le32 = (at, v) => { b[at] = (byte)v; b[at + 1] = (byte)(v >> 8); b[at + 2] = (byte)(v >> 16); b[at + 3] = (byte)(v >> 24); };
            b[0] = (byte)'B'; b[1] = (byte)'M';
            le32(2, size); le32(10, 54); le32(14, 40); le32(18, w); le32(22, h);
            b[26] = 1; b[28] = 24;
            le32(34, row * h); le32(38, 2835); le32(42, 2835);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                {
                    int src = (y * w + x) * 3, dst = 54 + y * row + x * 3;
                    b[dst] = rgb[src + 2]; b[dst + 1] = rgb[src + 1]; b[dst + 2] = rgb[src];
                }
            return b;
        }

        /// <summary>A texture's text: "v=1 texture=KEY w=W h=H" and "d=" the base64 of its 24-bit BMP; KEY is FNV-1a 64
        /// of the BMP bytes.</summary>
        public static string TextureText(int w, int h, byte[] rgb, out string key)
        {
            byte[] bmp = Bmp(w, h, rgb);
            key = Fnv64(bmp);
            return "v=1 texture=" + key + " w=" + I(w) + " h=" + I(h) + "\nd=" + Convert.ToBase64String(bmp) + "\n";
        }

        /// <summary>The size a texture is read back at: the longer side at most MaxTextureSize, both sides a multiple
        /// of 4 and at least 4, the aspect kept.</summary>
        public static int[] ReadSize(int w, int h)
        {
            double k = Math.Min(1.0, (double)MaxTextureSize / Math.Max(1, Math.Max(w, h)));
            Func<int, int> side = v => Math.Max(4, ((int)Math.Round(v * k) + 3) / 4 * 4);
            return new[] { Math.Min(MaxTextureSize, side(w)), Math.Min(MaxTextureSize, side(h)) };
        }

        /// <summary>
        /// The manifest: "v=1 rev=R parts=P instances=I meshes=M textures=T tris=N", then one line per placed mesh:
        /// "i=PART,MESH,r00:r01:r02:r10:r11:r12:r20:r21:r22,tx:ty:tz,TEX/RRGGBB;..." (rotation and scale in 1/10000,
        /// translation in mm, one material per submesh, TEX "-" for none). `tris` counts every placed triangle.
        /// </summary>
        public static string Manifest(uint revision, int parts, List<ModelInstance> instances, IDictionary<string, int> meshTriangles)
        {
            var meshes = new HashSet<string>();
            var textures = new HashSet<string>();
            long tris = 0;
            var lines = new StringBuilder();
            foreach (ModelInstance inst in instances)
            {
                meshes.Add(inst.Mesh);
                int t;
                if (meshTriangles != null && meshTriangles.TryGetValue(inst.Mesh, out t)) tris += t;
                lines.Append("i=").Append(I(inst.Part)).Append(',').Append(inst.Mesh).Append(',');
                for (int k = 0; k < 9; ++k) lines.Append(k > 0 ? ":" : "").Append(I(Round(inst.Matrix[k] * 10000.0, 2e9)));
                lines.Append(',');
                for (int k = 9; k < 12; ++k) lines.Append(k > 9 ? ":" : "").Append(I(Round(inst.Matrix[k] * 1000.0, 2e9)));
                lines.Append(',');
                for (int k = 0; k < inst.Materials.Count; ++k)
                {
                    ModelMaterial mat = inst.Materials[k];
                    if (mat.Texture != "-") textures.Add(mat.Texture);
                    lines.Append(k > 0 ? ";" : "").Append(mat.Texture).Append('/').Append((mat.Color & 0xFFFFFF).ToString("x6", CultureInfo.InvariantCulture));
                }
                lines.Append('\n');
            }
            return "v=1 rev=" + I(revision) + " parts=" + I(parts) + " instances=" + I(instances.Count) + " meshes=" + I(meshes.Count) +
                   " textures=" + I(textures.Count) + " tris=" + I(tris) + "\n" + lines;
        }

        /// <summary>The manifest of no vessel.</summary>
        public static string Empty(uint revision) { return Manifest(revision, 0, new List<ModelInstance>(), null); }
    }

    /// <summary>
    /// What KSPHMIFlight.VesselModel / VesselModelMesh / VesselModelTexture serve: the last finished manifest and every
    /// mesh and texture text by key. The stores outlive scenes (content-keyed) and are emptied when they pass
    /// StoreLimit characters at the start of an export.
    /// </summary>
    public static class VesselModelCache
    {
        public const long StoreLimit = 48L * 1024 * 1024;
        public static string Manifest = VesselModelFormat.Empty(0);
        public static readonly Dictionary<string, string> Meshes = new Dictionary<string, string>();
        public static readonly Dictionary<string, string> Textures = new Dictionary<string, string>();
        public static readonly Dictionary<string, int> MeshTriangles = new Dictionary<string, int>();
        public static long Chars;

        public static void AddMesh(string key, string text, int triangles)
        {
            if (Meshes.ContainsKey(key)) return;
            Meshes[key] = text;
            MeshTriangles[key] = triangles;
            Chars += text.Length;
        }

        public static void AddTexture(string key, string text)
        {
            if (Textures.ContainsKey(key)) return;
            Textures[key] = text;
            Chars += text.Length;
        }

        /// <summary>Empties the stores when they hold more than StoreLimit characters; true when it did.</summary>
        public static bool Trim()
        {
            if (Chars <= StoreLimit) return false;
            Meshes.Clear();
            Textures.Clear();
            MeshTriangles.Clear();
            Chars = 0;
            return true;
        }

        public static string Mesh(string key) { string t; return key != null && Meshes.TryGetValue(key, out t) ? t : ""; }
        public static string Texture(string key) { string t; return key != null && Textures.TryGetValue(key, out t) ? t : ""; }
    }
}
