// The 3D vessel model format (KSPSerialIO.Hmi VesselModelFormat) against hmi-cpp/tests/data/vessel_model_v1.txt, the
// contract fixture the HMI parser and kspsim share: the wireframe fixture's synthetic 18-part rocket (VesselWireTests)
// as placed meshes with smooth normals, cylindrical UVs and two generated 16 x 16 textures. Run with
// KSPHMI_WRITE_FIXTURES=1 to (re)write it after a deliberate format change.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>A wireframe mesh (root frame) as a model mesh around its own centre: local positions rounded to 0.1 mm,
    /// triangles turned outward (Unity's front face: Cross(b - a, c - a) points out), smooth normals and cylindrical
    /// UVs; `origin` gets the translation.</summary>
    private static ModelMesh ToModel(WireMesh w, out double[] origin)
    {
        double minY = double.MaxValue, maxY = double.MinValue, cx = 0, cz = 0;
        foreach (double[] v in w.Vertices) { cx += v[0]; cz += v[2]; minY = Math.Min(minY, v[1]); maxY = Math.Max(maxY, v[1]); }
        cx = Math.Round(cx / w.Vertices.Count, 3);
        cz = Math.Round(cz / w.Vertices.Count, 3);
        minY = Math.Round(minY, 3);
        origin = new[] { cx, minY, cz };
        int n = w.Vertices.Count;
        var p = new float[3 * n];
        for (int i = 0; i < n; ++i)
        {
            p[3 * i] = (float)Math.Round(w.Vertices[i][0] - cx, 4);
            p[3 * i + 1] = (float)Math.Round(w.Vertices[i][1] - minY, 4);
            p[3 * i + 2] = (float)Math.Round(w.Vertices[i][2] - cz, 4);
        }
        double midY = (maxY - minY) / 2, height = Math.Max(1e-3, maxY - minY);
        var tris = w.Triangles.ToArray();
        var normals = new double[3 * n];
        for (int t = 0; t + 2 < tris.Length; t += 3)
        {
            int a = tris[t], b = tris[t + 1], c = tris[t + 2];
            double[] e1 = new double[3], e2 = new double[3], centre = new double[3];
            for (int k = 0; k < 3; ++k) { e1[k] = p[3 * b + k] - p[3 * a + k]; e2[k] = p[3 * c + k] - p[3 * a + k]; centre[k] = (p[3 * a + k] + p[3 * b + k] + p[3 * c + k]) / 3; }
            double[] nn = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
            centre[1] -= midY;
            if (nn[0] * centre[0] + nn[1] * centre[1] + nn[2] * centre[2] < 0)
            {
                tris[t + 1] = c; tris[t + 2] = b;
                for (int k = 0; k < 3; ++k) nn[k] = -nn[k];
            }
            foreach (int v in new[] { a, b, c }) for (int k = 0; k < 3; ++k) normals[3 * v + k] += nn[k];
        }
        var m = new ModelMesh { Positions = p, Normals = new float[3 * n], Uvs = new float[2 * n] };
        for (int i = 0; i < n; ++i)
        {
            double len = Math.Sqrt(normals[3 * i] * normals[3 * i] + normals[3 * i + 1] * normals[3 * i + 1] + normals[3 * i + 2] * normals[3 * i + 2]);
            for (int k = 0; k < 3; ++k) m.Normals[3 * i + k] = len > 0 ? (float)(normals[3 * i + k] / len) : 0f;
            m.Uvs[2 * i] = (float)(Math.Atan2(p[3 * i + 2], p[3 * i]) / (2 * Math.PI) + 0.5);
            m.Uvs[2 * i + 1] = (float)(p[3 * i + 1] / height);
        }
        m.Submeshes.Add(tris);
        return m;
    }

    /// <summary>A generated w x h texture (rows bottom-up, RGB): white with black bands, or an orange checker.</summary>
    private static byte[] TestTexture(int w, int h, bool stripes)
    {
        var rgb = new byte[w * h * 3];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                bool dark = stripes ? (y / 4) % 2 == 1 && x < w / 2 : ((x / 4) + (y / 4)) % 2 == 0;
                byte r = (byte)(stripes ? (dark ? 30 : 235) : (dark ? 220 : 245)), g = (byte)(stripes ? (dark ? 30 : 235) : (dark ? 110 : 240));
                byte b = (byte)(stripes ? (dark ? 30 : 235) : (dark ? 30 : 230));
                int i = (y * w + x) * 3;
                rgb[i] = r; rgb[i + 1] = g; rgb[i + 2] = b;
            }
        return rgb;
    }

    /// <summary>The contract fixture: manifest, then each distinct mesh and texture text in first-use order.</summary>
    public static string ModelRocket(uint revision)
    {
        string stripesKey, checkerKey;
        string stripes = VesselModelFormat.TextureText(16, 16, TestTexture(16, 16, true), out stripesKey);
        string checker = VesselModelFormat.TextureText(16, 16, TestTexture(16, 16, false), out checkerKey);
        var instances = new List<ModelInstance>();
        var meshes = new List<string>();
        var triangles = new Dictionary<string, int>();
        var textures = new List<string>();
        List<WirePart> rocket = WireRocket();
        for (int part = 0; part < rocket.Count; ++part)
            foreach (WireMesh w in rocket[part].Meshes)
            {
                double[] origin;
                ModelMesh m = ToModel(w, out origin);
                string key;
                string text = VesselModelFormat.MeshText(m, out key);
                if (!triangles.ContainsKey(key)) { triangles[key] = VesselModelFormat.TriangleCount(m); meshes.Add(text); }
                bool fin = part >= 3 && part <= 5;
                var mat = new ModelMaterial { Texture = fin ? "-" : part % 2 == 0 ? stripesKey : checkerKey, Color = fin ? 0xC04020 : 0xFFFFFF };
                if (mat.Texture != "-" && !textures.Contains(mat.Texture)) textures.Add(mat.Texture);
                var inst = new ModelInstance { Part = part, Mesh = key };
                inst.Matrix[9] = origin[0]; inst.Matrix[10] = origin[1]; inst.Matrix[11] = origin[2];
                inst.Materials.Add(mat);
                instances.Add(inst);
            }
        var bundle = new StringBuilder(VesselModelFormat.Manifest(revision, rocket.Count, instances, triangles));
        foreach (string m in meshes) bundle.Append(m);
        foreach (string t in textures) bundle.Append(t == stripesKey ? stripes : checker);
        return bundle.ToString();
    }

    private static void VesselModel(string root)
    {
        string path = Path.Combine(root, "hmi-cpp", "tests", "data", "vessel_model_v1.txt");
        string model = ModelRocket(12);
        if (Environment.GetEnvironmentVariable("KSPHMI_WRITE_FIXTURES") == "1") File.WriteAllText(path, model);
        Check(model == File.ReadAllText(path).Replace("\r\n", "\n"), "vessel model differs from vessel_model_v1.txt (KSPHMI_WRITE_FIXTURES=1 rewrites it)");
        Check(model.StartsWith("v=1 rev=12 parts=18 instances=18 "), "model fixture header: " + model.Substring(0, 60));
        Check(model.Length < 200000, "the model fixture stays below 200 kB");
        // The two boosters (parts 12 and 15) are the same mesh placed twice: one key.
        string[] lines = model.Split('\n');
        string Mesh(int part) => lines.First(l => l.StartsWith("i=" + part + ",")).Split(',')[1];
        Check(Mesh(12) == Mesh(15) && Mesh(13) == Mesh(16) && Mesh(12) != Mesh(13), "identical meshes share a key");
        Check(lines.Count(l => l.StartsWith("v=1 mesh=")) < 18, "the bundle carries each distinct mesh once");

        // FNV-1a 64 reference values.
        Check(VesselModelFormat.Fnv64("") == "cbf29ce484222325" && VesselModelFormat.Fnv64("a") == "af63dc4c8601ec8c", "FNV-1a 64");
        // A mesh key hashes everything after the header line.
        foreach (string block in model.Split(new[] { "v=1 mesh=" }, StringSplitOptions.None).Skip(1))
        {
            int end = block.IndexOf("\nv=1 ", StringComparison.Ordinal);
            string text = end < 0 ? block : block.Substring(0, end + 1);
            string key = text.Substring(0, 16), body = text.Substring(text.IndexOf('\n') + 1);
            Check(VesselModelFormat.Fnv64(body) == key, "mesh key is the hash of its body: " + key);
        }
        // BMP: 54-byte header, rows padded to 4 bytes, BGR, bottom-up; key = FNV of the bytes.
        byte[] bmp = VesselModelFormat.Bmp(2, 1, new byte[] { 1, 2, 3, 4, 5, 6 });
        Check(bmp.Length == 62 && bmp[0] == 'B' && bmp[18] == 2 && bmp[22] == 1 && bmp[28] == 24 && bmp[54] == 3 && bmp[55] == 2 &&
              bmp[56] == 1 && bmp[57] == 6 && bmp[60] == 0, "24-bit BMP layout");
        string tkey;
        string tex = VesselModelFormat.TextureText(2, 1, new byte[] { 1, 2, 3, 4, 5, 6 }, out tkey);
        Check(tkey == VesselModelFormat.Fnv64(bmp) && tex == "v=1 texture=" + tkey + " w=2 h=1\nd=" + Convert.ToBase64String(bmp) + "\n", "texture text");
        Check(VesselModelFormat.ReadSize(1024, 512)[0] == 128 && VesselModelFormat.ReadSize(1024, 512)[1] == 64 &&
              VesselModelFormat.ReadSize(30, 10)[0] == 32 && VesselModelFormat.ReadSize(30, 10)[1] == 12 && VesselModelFormat.ReadSize(2, 2)[0] == 4,
              "texture read-back sizes");
        // Decimation: a 64 x 64 can (8 000+ triangles) to 1 000 keeps its bounds and normals' octants.
        WireMesh big = Lathe(0, 0, 64, true, Enumerable.Range(0, 64).SelectMany(i => new[] { 1.0, i * 0.1 }).ToArray());
        double[] o;
        ModelMesh can = ToModel(big, out o);
        int before = VesselModelFormat.TriangleCount(can);
        ModelMesh cut = VesselModelFormat.Decimate(can, 1000);
        float maxX = 0, maxY = 0;
        for (int i = 0; i < cut.VertexCount; ++i) { maxX = Math.Max(maxX, cut.Positions[3 * i]); maxY = Math.Max(maxY, cut.Positions[3 * i + 1]); }
        Check(before > 8000 && VesselModelFormat.TriangleCount(cut) <= 1000 && VesselModelFormat.TriangleCount(cut) > 200 &&
              maxX > 0.95f && maxY > 6.2f && cut.Normals.Length == 3 * cut.VertexCount && cut.Uvs.Length == 2 * cut.VertexCount,
              "decimation to a budget: " + before + " -> " + VesselModelFormat.TriangleCount(cut));
        Check(ReferenceEquals(VesselModelFormat.Decimate(cut, 1000), cut), "a mesh within its budget is untouched");
        string k1, k2;
        VesselModelFormat.MeshText(VesselModelFormat.Decimate(can, 1000), out k1);
        VesselModelFormat.MeshText(VesselModelFormat.Decimate(can, 1000), out k2);
        Check(k1 == k2, "decimation is deterministic");
        AtlasTank();
        // Vessel budget: the cap per mesh.
        Check(VesselModelFormat.MeshBudget(new[] { 100, 5000 }) == VesselModelFormat.MeshTriangleBudget, "small vessel: per-mesh budget");
        int cap = VesselModelFormat.MeshBudget(Enumerable.Repeat(6000, 40).ToArray());
        Check(cap == 1500, "40 big meshes share the vessel budget: " + cap);
        Check(VesselModelFormat.MeshBudget(Enumerable.Repeat(6000, 2000).ToArray()) == VesselModelFormat.MinMeshTriangles, "never below the minimum");
        Check(VesselModelFormat.Empty(5) == "v=1 rev=5 parts=0 instances=0 meshes=0 textures=0 tris=0\n", "empty manifest");
        Check(VesselModelCache.Mesh("nope") == "" && VesselModelCache.Texture(null) == "", "unknown keys read empty");
        var mi = new ModelInstance { Part = 2, Mesh = "00000000000000aa" };
        mi.Matrix = new[] { 0.0, -1, 0, 1, 0, 0, 0, 0, 2.5, 1.2346, -0.5, 0 };
        mi.Materials.Add(new ModelMaterial());
        mi.Materials.Add(new ModelMaterial { Texture = "00000000000000bb", Color = 0x804020 });
        Check(VesselModelFormat.Manifest(3, 4, new List<ModelInstance> { mi }, new Dictionary<string, int> { { "00000000000000aa", 7 } }) ==
              "v=1 rev=3 parts=4 instances=1 meshes=1 textures=1 tris=7\n" +
              "i=2,00000000000000aa,0:-10000:0:10000:0:0:0:0:25000,1235:-500:0,-/ffffff;00000000000000bb/804020\n", "manifest line");
    }
    /// <summary>
    /// A tank as KSP models them (0.19.15.0, the HMI's black patches): a 64-sided, 20 m tall cylinder whose four side
    /// panels each map the same corner of a texture atlas (u 0.5..1 around, a seam between panels; v 0..0.5 up) and whose caps map
    /// elsewhere. Decimated to 160 triangles, every vertex must keep a UV near its place's (around a seam either
    /// side's) and no side triangle may stretch across the atlas, where it would show the atlas's other islands or its
    /// black gaps. Also times a 60 000-triangle mesh (that runs on a pool thread in the game).
    /// </summary>
    private static void AtlasTank()
    {
        const int sides = 64, rings = 40;
        const double radius = 1.25, height = 20;
        var pos = new List<float>();
        var nrm = new List<float>();
        var uv = new List<float>();
        var tris = new List<int>();
        const int panels = 4, per = sides / panels;  // each quarter maps the same strip of the atlas again
        for (int p = 0; p < panels; ++p)
        {
            int first = pos.Count / 3;
            for (int r = 0; r <= rings; ++r)
                for (int k = 0; k <= per; ++k)  // k == per: the next panel's first column again, at u = 1
                {
                    double a = 2 * Math.PI * (p * per + k) / sides;
                    pos.AddRange(new[] { (float)(radius * Math.Cos(a)), (float)(height * r / rings), (float)(radius * Math.Sin(a)) });
                    nrm.AddRange(new[] { (float)Math.Cos(a), 0f, (float)Math.Sin(a) });
                    uv.AddRange(new[] { (float)(0.5 + 0.5 * k / per), (float)(0.5 * r / rings) });
                }
            for (int r = 0; r < rings; ++r)
                for (int k = 0; k < per; ++k)
                {
                    int a = first + r * (per + 1) + k, b = a + 1, c = a + per + 1, d = c + 1;
                    tris.AddRange(new[] { a, c, b, b, c, d });  // outward in Unity's winding
                }
        }
        int side = tris.Count;
        foreach (int cap in new[] { 0, 1 })  // caps: their own vertices, UV in the atlas's lower left quarter
        {
            int centre = pos.Count / 3;
            float y = cap * (float)height, ny = cap == 0 ? -1 : 1;
            pos.AddRange(new[] { 0f, y, 0f }); nrm.AddRange(new[] { 0f, ny, 0f }); uv.AddRange(new[] { 0.25f, 0.25f });
            for (int k = 0; k < sides; ++k)
            {
                double a = 2 * Math.PI * k / sides;
                pos.AddRange(new[] { (float)(radius * Math.Cos(a)), y, (float)(radius * Math.Sin(a)) });
                nrm.AddRange(new[] { 0f, ny, 0f });
                uv.AddRange(new[] { (float)(0.25 + 0.24 * Math.Cos(a)), (float)(0.25 + 0.24 * Math.Sin(a)) });
            }
            for (int k = 0; k < sides; ++k)
            {
                int a = centre + 1 + k, b = centre + 1 + (k + 1) % sides;
                if (cap == 0) tris.AddRange(new[] { centre, a, b }); else tris.AddRange(new[] { centre, b, a });
            }
        }
        var tank = new ModelMesh { Positions = pos.ToArray(), Normals = nrm.ToArray(), Uvs = uv.ToArray() };
        tank.Submeshes.Add(tris.ToArray());
        ModelMesh cut = VesselModelFormat.Decimate(tank, 160);
        int kept = VesselModelFormat.TriangleCount(cut);
        double worstVertex = 0, worstTriangle = 0;
        for (int i = 0; i < cut.VertexCount; ++i)
        {
            float x = cut.Positions[3 * i], y = cut.Positions[3 * i + 1], z = cut.Positions[3 * i + 2];
            float u = cut.Uvs[2 * i], v = cut.Uvs[2 * i + 1];
            if (Math.Abs(cut.Normals[3 * i + 1]) > 0.5f) continue;  // a cap vertex
            double around = Math.Atan2(z, x) / (2 * Math.PI) * panels;
            around -= Math.Floor(around);
            double du = Math.Abs(0.5 + 0.5 * around - u);
            du = Math.Min(du, Math.Abs(du - 0.5));  // the seam: either side's u is right
            worstVertex = Math.Max(worstVertex, Math.Max(du, Math.Abs(0.5 * y / height - v)));
        }
        int[] t = cut.Submeshes[0];
        for (int i = 0; i + 2 < t.Length; i += 3)
        {
            double u0 = double.MaxValue, u1 = double.MinValue;
            foreach (int k in new[] { t[i], t[i + 1], t[i + 2] }) { u0 = Math.Min(u0, cut.Uvs[2 * k]); u1 = Math.Max(u1, cut.Uvs[2 * k]); }
            if (Math.Abs(cut.Normals[3 * t[i] + 1]) < 0.5f) worstTriangle = Math.Max(worstTriangle, u1 - u0);
        }
        Check(kept <= 160 && kept >= 40, "atlas tank decimated to its budget: " + VesselModelFormat.TriangleCount(tank) + " -> " + kept);
        // A merged vertex sits at its cell's position with its own UV: off by up to a cell (here about a third of a
        // panel), never by a whole island.
        Check(worstVertex < 0.2, "decimated vertices keep a UV of their own place (worst " + worstVertex.ToString("F3") + ")");
        Check(worstTriangle < 0.3, "no decimated side triangle stretches across the atlas (widest u span " + worstTriangle.ToString("F3") + ")");

        // Cost: a 60 000-triangle can, decimated for a big vessel (pool thread in the game, Mono is slower).
        WireMesh big = Lathe(0, 0, 160, true, Enumerable.Range(0, 190).SelectMany(i => new[] { 1.0 + 0.1 * Math.Sin(i * 0.3), i * 0.1 }).ToArray());
        double[] o;
        ModelMesh can = ToModel(big, out o);
        var clock = System.Diagnostics.Stopwatch.StartNew();
        ModelMesh small = VesselModelFormat.Decimate(can, 160);
        string key;
        VesselModelFormat.MeshText(small, out key);
        Console.WriteLine("vessel model: decimating + encoding " + VesselModelFormat.TriangleCount(can) + " triangles -> " +
                          VesselModelFormat.TriangleCount(small) + " took " + clock.Elapsed.TotalMilliseconds.ToString("F1") + " ms (.NET)");
    }
}
