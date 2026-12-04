using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Threading;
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

    /// <summary>Work for a pool thread: a mesh copied out of Unity (decimated, then encoded) or a texture read back
    /// (encoded); the result's key, text and triangle count, or the error. Only `Done` is shared, set last.</summary>
    internal sealed class ModelJob
    {
        public ModelMesh Mesh;
        public int Budget;
        public int Width, Height;
        public byte[] Rgb;
        public string Name = "";
        public string Key, Text;
        public int Triangles;
        public string Error;
        public double WorkMs;
        private volatile bool done;
        public bool Done { get { return done; } }

        public void Run(object unused)
        {
            var clock = Stopwatch.StartNew();
            try
            {
                if (Mesh != null)
                {
                    ModelMesh m = VesselModelFormat.Decimate(Mesh, Budget);
                    Text = VesselModelFormat.MeshText(m, out Key);
                    Triangles = VesselModelFormat.TriangleCount(m);
                }
                else
                {
                    Text = VesselModelFormat.TextureText(Width, Height, Rgb, out Key);
                }
            }
            catch (Exception e)
            {
                Error = e.Message;
            }
            Mesh = null;
            Rgb = null;
            WorkMs = clock.Elapsed.TotalMilliseconds;
            done = true;
        }

        public void Queue()
        {
            if (!ThreadPool.QueueUserWorkItem(Run)) Run(null);
        }
    }

    /// <summary>
    /// Exports the active vessel's meshes AS THEY ARE IN FLIGHT (placed, current variant and switches, scaled, in their
    /// animation pose, procedural parts included: whatever renderers the wireframe kept) for the HMI's 3D view, spread
    /// over frames: Unity's thread only copies each mesh's arrays and reads each texture back (one GPU blit, the
    /// textures are not CPU-readable), working until FrameBudgetMs and then yielding; decimation to a budget
    /// (VesselModelFormat) and the text encoding and content hashing run on a pool thread (ModelJob), which never
    /// touches a Unity object. Meshes and textures already exported (same Unity object, same vertex count, bounds and
    /// budget) are reused, so staging or a settle re-measure costs only the manifest. The manifest is published for the
    /// wireframe's revision once every job is done and every key it names is in VesselModelCache. The finish log line
    /// carries the busiest frame and the slowest step of each kind on Unity's thread (0.19.15.0: a 78-part vessel had
    /// a 47.5 ms frame, decimating its big meshes on Unity's thread).
    /// </summary>
    public sealed class VesselModelExport
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Work per frame on Unity's thread before yielding. A step is not started when the slowest one of its
        /// kind so far would push the frame past it (only the first step of a frame always runs).</summary>
        public const double FrameBudgetMs = 4.0;

        private List<ModelSource> sources;
        private uint revision;
        private int parts;
        private int meshBudget;
        private int phase, index;
        private readonly List<ModelInstance> instances = new List<ModelInstance>();
        /// <summary>The job each instance (same index) still waits for, null when its key is known.</summary>
        private readonly List<ModelJob> instanceJobs = new List<ModelJob>();
        private readonly List<KeyValuePair<ModelMaterial, Texture>> pendingTextures = new List<KeyValuePair<ModelMaterial, Texture>>();
        private readonly List<KeyValuePair<ModelMaterial, ModelJob>> materialJobs = new List<KeyValuePair<ModelMaterial, ModelJob>>();
        /// <summary>Unity mesh (id, vertex count, bounds, budget) -> content key; texture id -> content key.</summary>
        private readonly Dictionary<string, string> meshKeys = new Dictionary<string, string>();
        private readonly Dictionary<int, string> textureKeys = new Dictionary<int, string>();
        /// <summary>This export's jobs by the same ids, so a mesh or texture shared by several renderers is read once.</summary>
        private readonly Dictionary<string, ModelJob> meshJobs = new Dictionary<string, ModelJob>();
        private readonly Dictionary<int, ModelJob> textureJobs = new Dictionary<int, ModelJob>();
        private readonly List<ModelJob> jobs = new List<ModelJob>();
        private int frames, newMeshes, newTextures;
        private long newChars;
        private double busiest, total, workerMs;
        /// <summary>The slowest step of each kind on Unity's thread (ms) and what it was.</summary>
        private double readMax, readbackMax, finishMs;
        private string readWhat = "", readbackWhat = "";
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
            instanceJobs.Clear();
            pendingTextures.Clear();
            materialJobs.Clear();
            meshJobs.Clear();
            textureJobs.Clear();
            jobs.Clear();
            frames = newMeshes = newTextures = 0;
            newChars = 0;
            busiest = total = workerMs = 0;
            readMax = readbackMax = finishMs = 0;
            readWhat = readbackWhat = "";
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

        /// <summary>Drops the export in progress and the baked meshes it owns (jobs still running finish into the void:
        /// they hold copies, never Unity objects).</summary>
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
            bool first = true;
            try
            {
                while (sources != null)
                {
                    double elapsed = clock.Elapsed.TotalMilliseconds;
                    if (elapsed >= FrameBudgetMs) break;
                    if (phase == 0)
                    {
                        if (index >= sources.Count) { phase = 1; index = 0; continue; }
                        if (!first && elapsed + readMax > FrameBudgetMs) break;  // would overrun: next frame
                        ExportMesh(sources[index++]);
                    }
                    else if (phase == 1)
                    {
                        if (index >= pendingTextures.Count) { phase = 2; continue; }
                        if (!first && elapsed + readbackMax > FrameBudgetMs) break;
                        ExportTexture(pendingTextures[index++]);
                    }
                    else
                    {
                        foreach (ModelJob j in jobs) if (!j.Done) goto waiting;  // the pool thread is still busy
                        Finish();
                    }
                    first = false;
                }
                waiting:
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
            var clock = Stopwatch.StartNew();
            string id = s.Baked ? null : mesh.GetInstanceID() + ":" + mesh.vertexCount + ":" + mesh.bounds + ":" + meshBudget;
            string key = null;
            ModelJob job = null;
            if (id == null || !meshKeys.TryGetValue(id, out key) || !VesselModelCache.Meshes.ContainsKey(key))
            {
                key = null;
                if (id == null || !meshJobs.TryGetValue(id, out job))
                {
                    job = new ModelJob { Mesh = Read(mesh), Budget = meshBudget, Name = mesh.name };
                    if (id != null) meshJobs[id] = job;
                    jobs.Add(job);
                    job.Queue();
                }
            }
            var inst = new ModelInstance { Part = s.Part, Mesh = key ?? "" };
            Matrix4x4 t = s.ToRoot;
            inst.Matrix = new double[] { t.m00, t.m01, t.m02, t.m10, t.m11, t.m12, t.m20, t.m21, t.m22, t.m03, t.m13, t.m23 };
            int subs = mesh.isReadable ? Math.Max(1, mesh.subMeshCount) : 1;
            for (int k = 0; k < subs; ++k)
            {
                Material mat = s.Materials != null && s.Materials.Length > 0 ? s.Materials[Math.Min(k, s.Materials.Length - 1)] : null;
                var mm = new ModelMaterial();
                if (mat != null)
                {
                    string tint = mat.HasProperty("_Color") ? "_Color" : mat.HasProperty("_TintColor") ? "_TintColor" : null;
                    if (tint != null)
                    {
                        Color c = mat.GetColor(tint);
                        mm.Color = (Mathf.Clamp(Mathf.RoundToInt(c.r * 255), 0, 255) << 16) | (Mathf.Clamp(Mathf.RoundToInt(c.g * 255), 0, 255) << 8) |
                                   Mathf.Clamp(Mathf.RoundToInt(c.b * 255), 0, 255);
                    }
                    Texture tex = mat.HasProperty("_MainTex") ? mat.GetTexture("_MainTex") : null;
                    if (tex != null) pendingTextures.Add(new KeyValuePair<ModelMaterial, Texture>(mm, tex));
                }
                inst.Materials.Add(mm);
            }
            instances.Add(inst);
            instanceJobs.Add(job);
            double ms = clock.Elapsed.TotalMilliseconds;
            if (ms > readMax) { readMax = ms; readWhat = mesh.name + " (" + mesh.vertexCount + " verts)"; }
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
            var clock = Stopwatch.StartNew();
            try
            {
                Read(pending.Key, tex);
            }
            catch (Exception e)  // this material stays untextured (its base colour)
            {
                if (e.Message != lastError) Debug.LogWarning(Tag + "vessel model: texture " + tex.name + " not read: " + e.Message);
                lastError = e.Message;
            }
            double ms = clock.Elapsed.TotalMilliseconds;
            if (ms > readbackMax) { readbackMax = ms; readbackWhat = tex.name + " (" + tex.width + "x" + tex.height + ")"; }
        }

        private void Read(ModelMaterial material, Texture tex)
        {
            int id = tex.GetInstanceID();
            string key;
            if (textureKeys.TryGetValue(id, out key) && VesselModelCache.Textures.ContainsKey(key))
            {
                material.Texture = key;
                return;
            }
            ModelJob job;
            if (!textureJobs.TryGetValue(id, out job))
            {
                int[] size = VesselModelFormat.ReadSize(tex.width, tex.height);
                job = new ModelJob { Width = size[0], Height = size[1], Rgb = ReadBack(tex, size[0], size[1]), Name = tex.name };
                textureJobs[id] = job;
                jobs.Add(job);
                job.Queue();
            }
            materialJobs.Add(new KeyValuePair<ModelMaterial, ModelJob>(material, job));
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

        /// <summary>On Unity's thread once every job is done: their texts into the cache, their keys into the
        /// instances and materials, then the manifest.</summary>
        private void Finish()
        {
            var clock = Stopwatch.StartNew();
            foreach (ModelJob j in jobs)
            {
                workerMs += j.WorkMs;
                if (j.Error != null)
                {
                    if (j.Error != lastError) Debug.LogWarning(Tag + "vessel model: " + j.Name + " not encoded: " + j.Error);
                    lastError = j.Error;
                    continue;
                }
                bool texture = j.Width > 0;
                if (texture ? VesselModelCache.Textures.ContainsKey(j.Key) : VesselModelCache.Meshes.ContainsKey(j.Key)) continue;
                if (texture) { VesselModelCache.AddTexture(j.Key, j.Text); ++newTextures; }
                else { VesselModelCache.AddMesh(j.Key, j.Text, j.Triangles); ++newMeshes; }
                newChars += j.Text.Length;
            }
            foreach (var pair in meshJobs) if (pair.Value.Error == null) meshKeys[pair.Key] = pair.Value.Key;
            foreach (var pair in textureJobs) if (pair.Value.Error == null) textureKeys[pair.Key] = pair.Value.Key;
            var placed = new List<ModelInstance>();
            for (int i = 0; i < instances.Count; ++i)
            {
                ModelJob j = instanceJobs[i];
                if (j != null)
                {
                    if (j.Error != null) continue;  // that mesh is left out
                    instances[i].Mesh = j.Key;
                }
                placed.Add(instances[i]);
            }
            foreach (var pair in materialJobs) if (pair.Value.Error == null) pair.Key.Texture = pair.Value.Key;
            var tris = new Dictionary<string, int>();
            foreach (ModelInstance i in placed)
            {
                int t;
                if (VesselModelCache.MeshTriangles.TryGetValue(i.Mesh, out t)) tris[i.Mesh] = t;
            }
            VesselModelCache.Manifest = VesselModelFormat.Manifest(revision, parts, placed, tris);
            var textures = new HashSet<string>();
            foreach (ModelInstance i in placed) foreach (ModelMaterial m in i.Materials) if (m.Texture != "-") textures.Add(m.Texture);
            finishMs = clock.Elapsed.TotalMilliseconds;
            Debug.Log(Tag + "vessel model rev " + revision + ": " + placed.Count + " instances, " + tris.Count + " meshes (" + newMeshes +
                      " new), " + textures.Count + " textures (" + newTextures + " new), " + (newChars / 1024) + " kB new, manifest " +
                      VesselModelCache.Manifest.Length + " chars, store " + (VesselModelCache.Chars / 1024) + " kB; " + frames +
                      " frames, busiest " + busiest.ToString("F1") + " ms, " + total.ToString("F1") + " ms in all; slowest steps: mesh read " +
                      readMax.ToString("F1") + " ms " + readWhat + ", texture read-back " + readbackMax.ToString("F1") + " ms " + readbackWhat +
                      ", finish " + finishMs.ToString("F1") + " ms; pool thread " + workerMs.ToString("F0") + " ms (decimate, encode, " +
                      jobs.Count + " jobs)");
            Abort();
        }
    }
}
