using System;
using System.Collections.Generic;
using System.Diagnostics;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>A mesh renderer the wireframe kept, for the 3D model: its wireframe part, the mesh (shared, or a baked
    /// copy the export owns), the transform from mesh space into the root part's frame and its materials.</summary>
    public sealed class ModelSource
    {
        public int Part;
        public Mesh Mesh;
        public bool Baked;
        public Matrix4x4 ToRoot;
        public Material[] Materials;
    }

    /// <summary>
    /// Exports the active vessel's meshes AS THEY ARE IN FLIGHT (placed, current variant and switches, scaled, in their
    /// animation pose, procedural parts included: whatever renderers the wireframe kept) for the HMI's 3D view, spread
    /// over frames on Unity's thread: each frame works until FrameBudgetMs, then yields. Per distinct mesh its vertices,
    /// normals, UVs and submesh triangles, decimated to a budget (VesselModelFormat), keyed by content hash; per material
    /// its main texture, read back small through a GPU blit (KSP's textures are not CPU-readable) and keyed by content
    /// hash. Meshes and textures already exported (same Unity object, same vertex count, bounds and budget) are reused, so
    /// staging or a settle re-measure costs only the manifest. The manifest is published for the wireframe's revision
    /// once every key it names is in VesselModelCache.
    /// </summary>
    public sealed class VesselModelExport
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Work per frame on Unity's thread before yielding (a single big mesh or one texture read can exceed it).</summary>
        public const double FrameBudgetMs = 4.0;

        private List<ModelSource> sources;
        private uint revision;
        private int parts;
        private int meshBudget;
        private int phase, index;
        private readonly List<ModelInstance> instances = new List<ModelInstance>();
        private readonly List<KeyValuePair<ModelMaterial, Texture>> pendingTextures = new List<KeyValuePair<ModelMaterial, Texture>>();
        /// <summary>Unity mesh (id, vertex count, bounds, budget) -> content key; texture id -> content key.</summary>
        private readonly Dictionary<string, string> meshKeys = new Dictionary<string, string>();
        private readonly Dictionary<int, string> textureKeys = new Dictionary<int, string>();
        private int frames, newMeshes, newTextures;
        private long newChars;
        private double busiest, total;
        private string lastError = "";

        public bool Busy { get { return sources != null; } }

        /// <summary>Starts exporting `model` (taking ownership of its baked meshes) for wireframe revision `rev`; an
        /// export still running is dropped.</summary>
        public void Start(uint rev, int partCount, List<ModelSource> model)
        {
            Abort();
            sources = model;
            revision = rev;
            parts = partCount;
            phase = 0;
            index = 0;
            instances.Clear();
            pendingTextures.Clear();
            frames = newMeshes = newTextures = 0;
            newChars = 0;
            busiest = total = 0;
            if (VesselModelCache.Trim())
            {
                meshKeys.Clear();
                textureKeys.Clear();
            }
            var counts = new List<int>();
            foreach (ModelSource s in model)
            {
                int n = 0;
                try
                {
                    for (int k = 0; k < s.Mesh.subMeshCount; ++k) n += (int)s.Mesh.GetIndexCount(k) / 3;
                }
                catch (Exception) { n = 12; }
                counts.Add(n);
            }
            meshBudget = VesselModelFormat.MeshBudget(counts);
        }

        /// <summary>Drops the export in progress and the baked meshes it owns.</summary>
        public void Abort()
        {
            if (sources != null)
                foreach (ModelSource s in sources)
                    if (s.Baked && s.Mesh != null) UnityEngine.Object.Destroy(s.Mesh);
            sources = null;
        }

        /// <summary>Called every frame: works on the export for at most FrameBudgetMs.</summary>
        public void Step()
        {
            if (sources == null) return;
            var clock = Stopwatch.StartNew();
            try
            {
                while (sources != null && clock.Elapsed.TotalMilliseconds < FrameBudgetMs)
                {
                    if (phase == 0)
                    {
                        if (index < sources.Count) ExportMesh(sources[index++]);
                        else { phase = 1; index = 0; }
                    }
                    else if (phase == 1)
                    {
                        if (index < pendingTextures.Count) ExportTexture(pendingTextures[index++]);
                        else phase = 2;
                    }
                    else
                    {
                        Finish();
                    }
                }
                lastError = "";
            }
            catch (Exception e)
            {
                if (e.Message != lastError) Debug.LogWarning(Tag + "vessel model failed: " + e.Message);
                lastError = e.Message;
                Abort();
            }
            double ms = clock.Elapsed.TotalMilliseconds;
            ++frames;
            total += ms;
            busiest = Math.Max(busiest, ms);
        }

        private void ExportMesh(ModelSource s)
        {
            Mesh mesh = s.Mesh;
            if (mesh == null) return;
            string id = s.Baked ? null : mesh.GetInstanceID() + ":" + mesh.vertexCount + ":" + mesh.bounds + ":" + meshBudget;
            string key;
            if (id == null || !meshKeys.TryGetValue(id, out key) || !VesselModelCache.Meshes.ContainsKey(key))
            {
                ModelMesh m = VesselModelFormat.Decimate(Read(mesh), meshBudget);
                string text = VesselModelFormat.MeshText(m, out key);
                if (!VesselModelCache.Meshes.ContainsKey(key))
                {
                    VesselModelCache.AddMesh(key, text, VesselModelFormat.TriangleCount(m));
                    ++newMeshes;
                    newChars += text.Length;
                }
                if (id != null) meshKeys[id] = key;
            }
            var inst = new ModelInstance { Part = s.Part, Mesh = key };
            Matrix4x4 t = s.ToRoot;
            inst.Matrix = new double[] { t.m00, t.m01, t.m02, t.m10, t.m11, t.m12, t.m20, t.m21, t.m22, t.m03, t.m13, t.m23 };
            int subs = mesh.isReadable ? Math.Max(1, mesh.subMeshCount) : 1;
            for (int k = 0; k < subs; ++k)
            {
                Material mat = s.Materials != null && s.Materials.Length > 0 ? s.Materials[Math.Min(k, s.Materials.Length - 1)] : null;
                var mm = new ModelMaterial();
                if (mat != null)
                {
                    if (mat.HasProperty("_Color"))
                    {
                        Color c = mat.GetColor("_Color");
                        mm.Color = (Mathf.Clamp(Mathf.RoundToInt(c.r * 255), 0, 255) << 16) | (Mathf.Clamp(Mathf.RoundToInt(c.g * 255), 0, 255) << 8) |
                                   Mathf.Clamp(Mathf.RoundToInt(c.b * 255), 0, 255);
                    }
                    Texture tex = mat.HasProperty("_MainTex") ? mat.GetTexture("_MainTex") : null;
                    if (tex != null) pendingTextures.Add(new KeyValuePair<ModelMaterial, Texture>(mm, tex));
                }
                inst.Materials.Add(mm);
            }
            instances.Add(inst);
        }

        /// <summary>A Unity mesh as a ModelMesh; an unreadable one as its bounding box (12 triangles, Unity's winding).</summary>
        private static ModelMesh Read(Mesh mesh)
        {
            var m = new ModelMesh();
            if (mesh.isReadable)
            {
                Vector3[] v = mesh.vertices;
                Vector3[] n = mesh.normals;
                Vector2[] uv = mesh.uv;
                m.Positions = new float[v.Length * 3];
                for (int i = 0; i < v.Length; ++i) { m.Positions[3 * i] = v[i].x; m.Positions[3 * i + 1] = v[i].y; m.Positions[3 * i + 2] = v[i].z; }
                if (n != null && n.Length == v.Length)
                {
                    m.Normals = new float[v.Length * 3];
                    for (int i = 0; i < v.Length; ++i) { m.Normals[3 * i] = n[i].x; m.Normals[3 * i + 1] = n[i].y; m.Normals[3 * i + 2] = n[i].z; }
                }
                if (uv != null && uv.Length == v.Length)
                {
                    m.Uvs = new float[v.Length * 2];
                    for (int i = 0; i < v.Length; ++i) { m.Uvs[2 * i] = uv[i].x; m.Uvs[2 * i + 1] = uv[i].y; }
                }
                for (int k = 0; k < Math.Max(1, mesh.subMeshCount); ++k)
                    m.Submeshes.Add(mesh.subMeshCount > 0 && mesh.GetTopology(k) == MeshTopology.Triangles ? mesh.GetTriangles(k) : new int[0]);
                return m;
            }
            Bounds b = mesh.bounds;
            m.Positions = new float[24];
            for (int i = 0; i < 8; ++i)
            {
                m.Positions[3 * i] = (i & 1) != 0 ? b.max.x : b.min.x;
                m.Positions[3 * i + 1] = (i & 2) != 0 ? b.max.y : b.min.y;
                m.Positions[3 * i + 2] = (i & 4) != 0 ? b.max.z : b.min.z;
            }
            // Outward faces in Unity's winding (Cross(b - a, c - a) points out): -z, +z, -y, +y, -x, +x.
            m.Submeshes.Add(new[] { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 });
            return m;
        }

        private void ExportTexture(KeyValuePair<ModelMaterial, Texture> pending)
        {
            Texture tex = pending.Value;
            if (tex == null) return;
            try
            {
                Read(pending.Key, tex);
            }
            catch (Exception e)  // this material stays untextured (its base colour)
            {
                if (e.Message != lastError) Debug.LogWarning(Tag + "vessel model: texture " + tex.name + " not read: " + e.Message);
                lastError = e.Message;
            }
        }

        private void Read(ModelMaterial material, Texture tex)
        {
            int id = tex.GetInstanceID();
            string key;
            if (!textureKeys.TryGetValue(id, out key) || !VesselModelCache.Textures.ContainsKey(key))
            {
                int[] size = VesselModelFormat.ReadSize(tex.width, tex.height);
                byte[] rgb = ReadBack(tex, size[0], size[1]);
                string text = VesselModelFormat.TextureText(size[0], size[1], rgb, out key);
                if (!VesselModelCache.Textures.ContainsKey(key))
                {
                    VesselModelCache.AddTexture(key, text);
                    ++newTextures;
                    newChars += text.Length;
                }
                textureKeys[id] = key;
            }
            material.Texture = key;
        }

        /// <summary>The texture scaled to w x h by the GPU (Graphics.Blit into a temporary RenderTexture) and read back
        /// (ReadPixels): RGB rows from the bottom one up, as Unity samples UV (0, 0).</summary>
        private static byte[] ReadBack(Texture tex, int w, int h)
        {
            RenderTexture rt = RenderTexture.GetTemporary(w, h, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.Default);
            RenderTexture previous = RenderTexture.active;
            Texture2D read = null;
            try
            {
                Graphics.Blit(tex, rt);
                RenderTexture.active = rt;
                read = new Texture2D(w, h, TextureFormat.RGB24, false);
                read.ReadPixels(new Rect(0, 0, w, h), 0, 0, false);
                Color32[] px = read.GetPixels32();
                var rgb = new byte[w * h * 3];
                for (int i = 0; i < px.Length && i < w * h; ++i) { rgb[3 * i] = px[i].r; rgb[3 * i + 1] = px[i].g; rgb[3 * i + 2] = px[i].b; }
                return rgb;
            }
            finally
            {
                RenderTexture.active = previous;
                RenderTexture.ReleaseTemporary(rt);
                if (read != null) UnityEngine.Object.Destroy(read);
            }
        }

        private void Finish()
        {
            var tris = new Dictionary<string, int>();
            foreach (ModelInstance i in instances)
            {
                int t;
                if (VesselModelCache.MeshTriangles.TryGetValue(i.Mesh, out t)) tris[i.Mesh] = t;
            }
            VesselModelCache.Manifest = VesselModelFormat.Manifest(revision, parts, instances, tris);
            var textures = new HashSet<string>();
            foreach (ModelInstance i in instances) foreach (ModelMaterial m in i.Materials) if (m.Texture != "-") textures.Add(m.Texture);
            Debug.Log(Tag + "vessel model rev " + revision + ": " + instances.Count + " instances, " + tris.Count + " meshes (" + newMeshes +
                      " new), " + textures.Count + " textures (" + newTextures + " new), " + (newChars / 1024) + " kB new, manifest " +
                      VesselModelCache.Manifest.Length + " chars, store " + (VesselModelCache.Chars / 1024) + " kB; " + frames +
                      " frames, busiest " + busiest.ToString("F1") + " ms, " + total.ToString("F1") + " ms in all");
            Abort();
        }
    }
}
