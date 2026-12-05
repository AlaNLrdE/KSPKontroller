using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;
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

    /// <summary>Work for a pool thread: a mesh copied out of Unity, measured (Curve: MeshSimplifier's error curve, the
    /// copy kept for the decimation that follows) or decimated to Budget and encoded; or a texture read back (encoded);
    /// the result's key, text and triangle count, or the error. Only `Done` is shared, set last.</summary>
    internal sealed class ModelJob
    {
        public ModelMesh Mesh;
        public ErrorCurve Curve;
        public int Budget;
        public int Width, Height;
        public byte[] Rgb;
        public string Name = "";
        public string Key, Text, Method = "";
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
                if (Curve != null)
                {
                    bool reached;
                    MeshSimplifier.Simplify(Mesh, 0, Curve, out reached);
                }
                else if (Mesh != null)
                {
                    string method;
                    ModelMesh m = VesselModelFormat.Decimate(Mesh, Budget, out method);
                    Method = method;
                    Text = VesselModelFormat.MeshText(m, out Key);
                    Triangles = VesselModelFormat.TriangleCount(m);
                    Mesh = null;
                }
                else
                {
                    Text = VesselModelFormat.TextureText(Width, Height, Rgb, out Key);
                }
            }
            catch (Exception e)
            {
                Error = e.Message;
                Mesh = null;
            }
            Rgb = null;
            WorkMs = clock.Elapsed.TotalMilliseconds;
            done = true;
        }

        public void Queue()
        {
            if (!ThreadPool.QueueUserWorkItem(Run)) Run(null);
        }
    }

    /// <summary>One distinct mesh of an export: its claim on the vessel budget, a Unity mesh to read it from, the copy
    /// (once read), the curve job measuring it and the decimation job, or the key already cached for its budget.</summary>
    internal sealed class ModelEntry
    {
        public string Id;
        public Mesh Source;
        public readonly MeshDemand Demand = new MeshDemand();
        public ModelMesh Copy;
        public ModelJob CurveJob, Job;
        public string Key;
    }

    /// <summary>A texture still to read back for a material of instance `Instance`.</summary>
    internal sealed class PendingTexture
    {
        public ModelMaterial Material;
        public Texture Texture;
        public int Instance;
    }

    /// <summary>
    /// Exports the active vessel's meshes AS THEY ARE IN FLIGHT (placed, current variant and switches, scaled, in their
    /// animation pose, procedural parts included: whatever renderers the wireframe kept) for the HMI's 3D view, spread
    /// over frames. Unity's thread only copies each distinct mesh's arrays and reads each texture back (one GPU blit, the
    /// textures are not CPU-readable), working until FrameBudgetMs and then yielding; everything else runs on a pool
    /// thread (ModelJob), which never touches a Unity object. Steps (0.19.31.0):
    /// 1. every renderer becomes an instance; each distinct mesh (Unity object, vertex count, bounds) is copied once and
    ///    measured on the pool thread (MeshSimplifier's error curve; curves are kept, so a re-export reads nothing);
    /// 2. VesselModelFormat.Allocate shares the vessel budget by visual importance (one common error in metres, tiny
    ///    meshes dropped, a shared mesh counted per placement but measured once; the previous error kept while it fits);
    /// 3. each mesh whose (mesh, budget) key is not cached is decimated (quadric edge collapse) and encoded on the pool
    ///    thread, its copy re-read only when this export did not read it;
    /// 4. textures of the kept instances are read back and encoded;
    /// 5. once every job is done and every key is in VesselModelCache, the manifest is published for the wireframe's
    ///    revision, with a log line per mesh budget.
    /// The finish log line carries the busiest frame and the slowest step of each kind on Unity's thread (0.19.15.0: a
    /// 78-part vessel had a 47.5 ms frame, decimating its big meshes on Unity's thread).
    /// </summary>
    public sealed class VesselModelExport
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Work per frame on Unity's thread before yielding. A step is not started when the slowest one of its
        /// kind so far would push the frame past it (only the first step of a frame always runs).</summary>
        public const double FrameBudgetMs = 4.0;
        /// <summary>Mesh budgets per KSP.log line.</summary>
        private const int BudgetsPerLine = 8;

        private List<ModelSource> sources;
        private uint revision;
        private int parts;
        private int phase, index;
        private double vesselError;
        private readonly List<ModelInstance> instances = new List<ModelInstance>();
        /// <summary>The distinct mesh each instance (same index) places.</summary>
        private readonly List<ModelEntry> instanceEntries = new List<ModelEntry>();
        private readonly List<ModelEntry> entries = new List<ModelEntry>();
        private readonly Dictionary<string, ModelEntry> entryById = new Dictionary<string, ModelEntry>();
        private readonly List<PendingTexture> pendingTextures = new List<PendingTexture>();
        private readonly List<KeyValuePair<ModelMaterial, ModelJob>> materialJobs = new List<KeyValuePair<ModelMaterial, ModelJob>>();
        /// <summary>Unity mesh (id, vertex count, bounds) + ":" + budget -> content key; texture id -> content key;
        /// Unity mesh -> its error curve. Kept across exports (emptied with the cache).</summary>
        private readonly Dictionary<string, string> meshKeys = new Dictionary<string, string>();
        private readonly Dictionary<int, string> textureKeys = new Dictionary<int, string>();
        private readonly Dictionary<string, ErrorCurve> curves = new Dictionary<string, ErrorCurve>();
        /// <summary>The error the last export used (VesselModelFormat.Allocate keeps it while it fits).</summary>
        private double stickyError;
        private readonly Dictionary<int, ModelJob> textureJobs = new Dictionary<int, ModelJob>();
        private readonly List<ModelJob> jobs = new List<ModelJob>();
        private double minX, minY, minZ, maxX, maxY, maxZ;
        private int frames, newMeshes, newTextures, reads;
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
            vesselError = 0;
            instances.Clear();
            instanceEntries.Clear();
            entries.Clear();
            entryById.Clear();
            pendingTextures.Clear();
            materialJobs.Clear();
            textureJobs.Clear();
            jobs.Clear();
            minX = minY = minZ = double.MaxValue;
            maxX = maxY = maxZ = double.MinValue;
            frames = newMeshes = newTextures = reads = 0;
            newChars = 0;
            busiest = total = workerMs = 0;
            readMax = readbackMax = finishMs = 0;
            readWhat = readbackWhat = "";
            if (VesselModelCache.Trim())
            {
                meshKeys.Clear();
                textureKeys.Clear();
                curves.Clear();
            }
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
                    if (phase == 0)  // instances; each distinct mesh read and measured once
                    {
                        if (index >= sources.Count) { phase = 1; index = 0; continue; }
                        if (!first && elapsed + readMax > FrameBudgetMs) break;  // would overrun: next frame
                        ExportMesh(sources[index++]);
                    }
                    else if (phase == 1)  // the curves, then the budgets
                    {
                        foreach (ModelEntry e in entries) if (e.CurveJob != null && !e.CurveJob.Done) goto waiting;
                        Allocate();
                        phase = 2;
                        index = 0;
                    }
                    else if (phase == 2)  // decimation jobs (a copy re-read where this export has none)
                    {
                        if (index >= entries.Count) { phase = 3; index = 0; continue; }
                        ModelEntry e = entries[index];
                        if (e.Key == null && e.Copy == null && e.Demand.Budget > 0 && !first && elapsed + readMax > FrameBudgetMs) break;
                        Decimate(e);
                        ++index;
                    }
                    else if (phase == 3)
                    {
                        if (index >= pendingTextures.Count) { phase = 4; continue; }
                        PendingTexture p = pendingTextures[index++];
                        if (instanceEntries[p.Instance].Demand.Budget <= 0) continue;  // a dropped mesh's texture
                        if (!first && elapsed + readbackMax > FrameBudgetMs) { --index; break; }
                        ExportTexture(p);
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
            string id = s.Baked ? "baked" + instances.Count : mesh.GetInstanceID() + ":" + mesh.vertexCount + ":" + mesh.bounds;
            ModelEntry entry;
            if (!entryById.TryGetValue(id, out entry))
            {
                entry = new ModelEntry { Id = id, Source = mesh };
                entry.Demand.Name = mesh.name;
                ErrorCurve curve;
                if (!s.Baked && curves.TryGetValue(id, out curve))
                {
                    entry.Demand.Curve = curve;
                    entry.Demand.Triangles = curve.Original;
                }
                else
                {
                    entry.Copy = Read(mesh);
                    ++reads;
                    entry.Demand.Triangles = VesselModelFormat.TriangleCount(entry.Copy);
                    entry.Demand.Curve = new ErrorCurve();
                    entry.CurveJob = new ModelJob { Mesh = entry.Copy, Curve = entry.Demand.Curve, Name = mesh.name };
                    jobs.Add(entry.CurveJob);
                    entry.CurveJob.Queue();
                }
                entryById[id] = entry;
                entries.Add(entry);
            }
            // Its size in the vessel: the placed bounding box (root frame) and the largest stretch of the transform.
            Matrix4x4 t = s.ToRoot;
            Bounds b = mesh.bounds;
            double lx = double.MaxValue, ly = double.MaxValue, lz = double.MaxValue, hx = double.MinValue, hy = double.MinValue, hz = double.MinValue;
            for (int c = 0; c < 8; ++c)
            {
                Vector3 corner = new Vector3((c & 1) != 0 ? b.max.x : b.min.x, (c & 2) != 0 ? b.max.y : b.min.y, (c & 4) != 0 ? b.max.z : b.min.z);
                Vector3 p = t.MultiplyPoint3x4(corner);
                lx = Math.Min(lx, p.x); ly = Math.Min(ly, p.y); lz = Math.Min(lz, p.z);
                hx = Math.Max(hx, p.x); hy = Math.Max(hy, p.y); hz = Math.Max(hz, p.z);
            }
            minX = Math.Min(minX, lx); minY = Math.Min(minY, ly); minZ = Math.Min(minZ, lz);
            maxX = Math.Max(maxX, hx); maxY = Math.Max(maxY, hy); maxZ = Math.Max(maxZ, hz);
            double size = Math.Sqrt((hx - lx) * (hx - lx) + (hy - ly) * (hy - ly) + (hz - lz) * (hz - lz));
            double scale = 0;
            for (int c = 0; c < 3; ++c) scale = Math.Max(scale, Math.Sqrt(t[0, c] * t[0, c] + t[1, c] * t[1, c] + t[2, c] * t[2, c]));
            entry.Demand.Size = Math.Max(entry.Demand.Size, size);
            entry.Demand.Scale = entry.Demand.Instances == 0 ? scale : Math.Max(entry.Demand.Scale, scale);
            ++entry.Demand.Instances;

            var inst = new ModelInstance { Part = s.Part };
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
                    if (tex != null) pendingTextures.Add(new PendingTexture { Material = mm, Texture = tex, Instance = instances.Count });
                }
                inst.Materials.Add(mm);
            }
            instances.Add(inst);
            instanceEntries.Add(entry);
            double ms = clock.Elapsed.TotalMilliseconds;
            if (ms > readMax) { readMax = ms; readWhat = mesh.name + " (" + mesh.vertexCount + " verts)"; }
        }

        /// <summary>On Unity's thread once every curve is measured: keeps the new curves and shares the budget.</summary>
        private void Allocate()
        {
            var demands = new List<MeshDemand>();
            foreach (ModelEntry e in entries)
            {
                if (e.CurveJob != null)
                {
                    workerMs += e.CurveJob.WorkMs;
                    if (e.CurveJob.Error != null)
                    {
                        if (e.CurveJob.Error != lastError) Debug.LogWarning(Tag + "vessel model: " + e.CurveJob.Name + " not measured: " + e.CurveJob.Error);
                        lastError = e.CurveJob.Error;
                        e.Demand.Curve = null;  // all its triangles, decimated to its budget anyway
                    }
                    else if (!e.Id.StartsWith("baked", StringComparison.Ordinal)) curves[e.Id] = e.Demand.Curve;
                    e.CurveJob = null;
                }
                demands.Add(e.Demand);
            }
            double vessel = entries.Count == 0 ? 0 : Math.Sqrt((maxX - minX) * (maxX - minX) + (maxY - minY) * (maxY - minY) + (maxZ - minZ) * (maxZ - minZ));
            vesselError = VesselModelFormat.Allocate(demands, vessel, stickyError);
            stickyError = vesselError;
        }

        /// <summary>A mesh's key for its budget from the cache, or its decimation job (reading the mesh again when this
        /// export has no copy of it).</summary>
        private void Decimate(ModelEntry e)
        {
            if (e.Demand.Budget <= 0) { e.Copy = null; return; }
            string id = e.Id + ":" + e.Demand.Budget;
            string key;
            if (!e.Id.StartsWith("baked", StringComparison.Ordinal) && meshKeys.TryGetValue(id, out key) && VesselModelCache.Meshes.ContainsKey(key))
            {
                e.Key = key;
                e.Copy = null;
                return;
            }
            if (e.Copy == null)
            {
                if (e.Source == null) return;  // destroyed meanwhile: its instances are left out
                var clock = Stopwatch.StartNew();
                e.Copy = Read(e.Source);
                ++reads;
                double ms = clock.Elapsed.TotalMilliseconds;
                if (ms > readMax) { readMax = ms; readWhat = e.Source.name + " (" + e.Source.vertexCount + " verts)"; }
            }
            e.Job = new ModelJob { Mesh = e.Copy, Budget = e.Demand.Budget, Name = e.Demand.Name };
            e.Copy = null;
            jobs.Add(e.Job);
            e.Job.Queue();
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

        private void ExportTexture(PendingTexture pending)
        {
            Texture tex = pending.Texture;
            if (tex == null) return;
            var clock = Stopwatch.StartNew();
            try
            {
                Read(pending.Material, tex);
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
        /// instances and materials, then the manifest and the budget log.</summary>
        private void Finish()
        {
            var clock = Stopwatch.StartNew();
            foreach (ModelJob j in jobs)
            {
                if (j.Curve != null) continue;  // counted in Allocate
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
            foreach (ModelEntry e in entries)
                if (e.Job != null && e.Job.Error == null)
                {
                    e.Key = e.Job.Key;
                    if (!e.Id.StartsWith("baked", StringComparison.Ordinal)) meshKeys[e.Id + ":" + e.Demand.Budget] = e.Key;
                }
            foreach (var pair in textureJobs) if (pair.Value.Error == null) textureKeys[pair.Key] = pair.Value.Key;
            var placed = new List<ModelInstance>();
            for (int i = 0; i < instances.Count; ++i)
            {
                ModelEntry e = instanceEntries[i];
                if (e.Key == null) continue;  // dropped, or its mesh failed
                instances[i].Mesh = e.Key;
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
            LogBudgets(placed.Count);
            Debug.Log(Tag + "vessel model rev " + revision + ": " + placed.Count + " instances, " + tris.Count + " meshes (" + newMeshes +
                      " new), " + textures.Count + " textures (" + newTextures + " new), " + (newChars / 1024) + " kB new, manifest " +
                      VesselModelCache.Manifest.Length + " chars, store " + (VesselModelCache.Chars / 1024) + " kB; " + frames +
                      " frames, busiest " + busiest.ToString("F1") + " ms, " + total.ToString("F1") + " ms in all; slowest steps: mesh read " +
                      readMax.ToString("F1") + " ms " + readWhat + " (" + reads + " reads), texture read-back " + readbackMax.ToString("F1") + " ms " +
                      readbackWhat + ", finish " + finishMs.ToString("F1") + " ms; pool thread " + workerMs.ToString("F0") +
                      " ms (measure, decimate, encode, " + jobs.Count + " jobs)");
            Abort();
        }

        /// <summary>The budget log: "vessel model budgets rev R: error E mm over S m, P of 60000 placed, D meshes dropped",
        /// then lines of "NAME T->K/B xN S m METHOD" per distinct mesh, biggest budget first (METHOD: kept, qem,
        /// qem+cluster, cached, dropped).</summary>
        private void LogBudgets(int placedInstances)
        {
            var sorted = new List<ModelEntry>(entries);
            sorted.Sort((a, b) => a.Demand.Budget != b.Demand.Budget ? b.Demand.Budget.CompareTo(a.Demand.Budget) : string.CompareOrdinal(a.Id, b.Id));
            long placedTris = 0;
            int dropped = 0;
            foreach (ModelEntry e in sorted)
            {
                int t;
                if (e.Key != null && VesselModelCache.MeshTriangles.TryGetValue(e.Key, out t)) placedTris += (long)t * e.Demand.Instances;
                if (e.Demand.Budget <= 0) ++dropped;
            }
            double vessel = Math.Sqrt((maxX - minX) * (maxX - minX) + (maxY - minY) * (maxY - minY) + (maxZ - minZ) * (maxZ - minZ));
            Debug.Log(Tag + "vessel model budgets rev " + revision + ": error " + (vesselError * 1000).ToString("F1") + " mm over " +
                      (entries.Count == 0 ? 0 : vessel).ToString("F1") + " m, " + placedTris + " of " + VesselModelFormat.VesselTriangleBudget +
                      " triangles placed (" + placedInstances + " instances), " + sorted.Count + " meshes, " + dropped + " dropped below " +
                      (VesselModelFormat.TinyFraction * 100).ToString("F1") + " % of the vessel");
            var line = new StringBuilder();
            int n = 0;
            foreach (ModelEntry e in sorted)
            {
                int t = 0;
                if (e.Key != null) VesselModelCache.MeshTriangles.TryGetValue(e.Key, out t);
                string method = e.Demand.Budget <= 0 ? "dropped" : e.Job != null ? (e.Job.Error != null ? "failed" : e.Job.Method) : "cached";
                if (line.Length > 0) line.Append("; ");
                line.Append(e.Demand.Name).Append(' ').Append(e.Demand.Triangles).Append("->").Append(t).Append('/').Append(e.Demand.Budget)
                    .Append(" x").Append(e.Demand.Instances).Append(' ').Append(e.Demand.Size.ToString("F2")).Append(" m ").Append(method);
                if (++n % BudgetsPerLine == 0 || n == sorted.Count)
                {
                    Debug.Log(Tag + "vessel model budgets: " + line);
                    line.Length = 0;
                }
            }
        }
    }
}
