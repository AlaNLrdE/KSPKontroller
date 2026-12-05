using System;
using System.Collections.Generic;
using System.Diagnostics;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// Builds the VESSEL panel's data in flight. The shape (one convex outline per part, from its model meshes projected
    /// on the root part's right/up plane, the way Vessel Viewer measures parts) and the wireframe (VesselWireFormat, the
    /// way Vessel Viewer draws a vessel: every enabled model mesh's triangle edges in the root part's frame, per part its
    /// inverse stage, root flag and engine) are rebuilt only when the active vessel changes, its part count changes or KSP
    /// reports it modified (staging, docking, decoupling); each rebuild is a new revision. Results go to VesselViewCache,
    /// which the KSPHMIFlight service only reads; fuel, heat and the wireframe's state are refreshed twice a second.
    ///
    /// Since 0.19.32.0 Unity's thread only reads: a gather spread over frames (at most FrameBudgetMs each, between
    /// parts) copies each mesh's vertices and triangles once (cached per Unity mesh), the matrices to the root frame,
    /// the collider boxes and the skinned meshes' baked pose; VesselViewBuild then transforms, filters, measures and
    /// formats on a pool thread, and the result is published on Unity's thread (0.19.30.0 did it all in one frame:
    /// 4.5-6.5 s freezes on a 42-part vessel, live log 2026-12-04). The shape is measured again 1 s and 4 s after each
    /// rebuild, because right after a scene load the meshes still stand in the model's rest pose (a live Tundra Rodan
    /// pod showed its nose shroud open): those re-measures first compare a cheap signature (renderers, meshes, their
    /// and the skinned bones' poses in the root frame, engines) with the last gather's and rebuild only when it moved.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class VesselViewReport : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Unity-thread time per frame for the gather (checked between parts).</summary>
        public const double FrameBudgetMs = 3.0;
        private static readonly float[] SettleDelays = { 1f, 3f };
        private static readonly int TransparentFxLayer = LayerMask.NameToLayer("TransparentFX");

        // The published revision's parts (state refresh) and engines.
        private Vessel vessel;
        private readonly List<Part> parts = new List<Part>();
        private readonly List<Part> wireParts = new List<Part>();
        private readonly List<KeyValuePair<Part, ModuleEngines>> wireEngines = new List<KeyValuePair<Part, ModuleEngines>>();

        /// <summary>Bumped by every change that needs a new shape; a gather remembers the value it started for.</summary>
        private int changes = 1, gatheredFor;
        private Vessel trackedVessel;
        private int trackedCount = -1;
        private float nextPoll;
        private int settlePasses;
        private float settleAt;
        private string lastError = "";

        private Gather gather;               // reading on Unity's thread
        private Gather building;             // its refs while the worker runs
        private VesselViewBuild build;       // the worker
        private VesselSignature lastSignature;     // of the last full gather
        private readonly Dictionary<int, CachedMesh> meshCache = new Dictionary<int, CachedMesh>();
        private readonly Dictionary<Shader, bool> hiddenShaders = new Dictionary<Shader, bool>();
        private static readonly HashSet<string> Skipped = new HashSet<string>();
        /// <summary>The 3D model's export, spread over frames (started on every published revision).</summary>
        private readonly VesselModelExport model = new VesselModelExport();

        private sealed class CachedMesh
        {
            public int Count;
            public bool Readable;
            public MeshArrays Arrays;
            public bool Used;
        }

        /// <summary>A gather's Unity-side reference of one renderer (the worker never sees these).</summary>
        private sealed class MeshRef
        {
            public Renderer Renderer;
            public Transform Transform;
            public Mesh Mesh;          // the wireframe's mesh (the baked copy of a skinned one), for the 3D model
            public bool Baked;
            public Matrix4x4 ToRoot;
            public Material[] Materials;
        }

        private sealed class PartRefs
        {
            public Part Part;
            public ModuleEngines Engine;  // with a thrust transform, else null
            public readonly List<MeshRef> Meshes = new List<MeshRef>();
        }

        private sealed class Gather
        {
            public bool Full, OnlyIfChanged;
            public int For;
            public Vessel Vessel;
            public Part RootPart;
            public List<Part> Parts;
            public int Next;
            public readonly List<PartSnap> Snaps = new List<PartSnap>();
            public readonly List<PartRefs> Refs = new List<PartRefs>();
            public readonly VesselSignature Signature = new VesselSignature();
            public double MainMs, Busiest, ReadMs, BakeMs;
            public int Frames, MeshesRead;
            public readonly Stopwatch Since = Stopwatch.StartNew();
        }

        public void Start()
        {
            GameEvents.onVesselWasModified.Add(OnModified);
            GameEvents.onVesselChange.Add(OnModified);
        }

        public void OnDestroy()
        {
            GameEvents.onVesselWasModified.Remove(OnModified);
            GameEvents.onVesselChange.Remove(OnModified);
            Drop(gather);
            Drop(building);
            gather = building = null;
            build = null;
            Publish(new List<VesselPartShape>(), null, true);
            model.Abort();
            VesselModelCache.Manifest = VesselModelFormat.Empty(VesselViewCache.Revision);
            parts.Clear();
            wireParts.Clear();
            wireEngines.Clear();
            meshCache.Clear();
        }

        private void OnModified(Vessel v) { ++changes; }

        private bool Idle { get { return gather == null && build == null; } }

        public void Update()
        {
            model.Step();  // every frame, a few milliseconds at most
            try
            {
                StepGather();
                FinishBuild();
            }
            catch (Exception e)
            {
                Fail(e, true);
            }
            if (Time.unscaledTime < nextPoll) return;
            nextPoll = Time.unscaledTime + 0.5f;
            try
            {
                Vessel active = FlightGlobals.ActiveVessel;
                int count = active != null ? active.parts.Count : 0;
                if (active != trackedVessel || count != trackedCount)
                {
                    trackedVessel = active;
                    trackedCount = count;
                    ++changes;
                }
                if (Idle && changes != gatheredFor) Begin(active, true, false);
                else if (Idle && settlePasses > 0 && Time.unscaledTime >= settleAt)
                {
                    --settlePasses;
                    if (settlePasses > 0) settleAt = Time.unscaledTime + SettleDelays[SettleDelays.Length - settlePasses];
                    Begin(active, false, true);  // the signature first
                }
                RefreshState();
                lastError = "";
            }
            catch (Exception e)
            {
                Fail(e, false);
            }
        }

        /// <summary>Logs a failure once; a failed gather is dropped and, with `retry`, tried again at the next poll.</summary>
        private void Fail(Exception e, bool retry)
        {
            if (e.Message != lastError) Debug.LogWarning(Tag + "vessel view failed: " + e.Message);
            lastError = e.Message;
            if (!retry) return;
            Drop(gather);
            gather = null;
            if (build == null) ++changes;
        }

        /// <summary>Fuel and heat of the published parts and the wireframe's state; nothing while a part is gone (a
        /// rebuild follows: asked here unless one is already running).</summary>
        private void RefreshState()
        {
            foreach (Part p in parts)
                if (p == null || p.vessel != vessel) { if (Idle) ++changes; return; }
            foreach (Part p in wireParts)
                if (p == null || p.vessel != vessel) { if (Idle) ++changes; return; }
            var state = new List<int[]>(parts.Count);
            foreach (Part p in parts)
            {
                double amount = 0, capacity = 0;
                foreach (PartResource r in p.Resources)
                {
                    if (!VesselViewFormat.IsFuel(r.resourceName)) continue;
                    amount += r.amount;
                    capacity += r.maxAmount;
                }
                state.Add(new[] {
                    VesselViewFormat.FuelPercent(amount, capacity),
                    VesselViewFormat.HeatPercent(p.temperature, p.maxTemp, p.skinTemperature, p.skinMaxTemp) });
            }
            VesselViewCache.State = VesselViewFormat.State(VesselViewCache.Revision, state);
            VesselViewCache.WireState = WireState();
        }

        /// <summary>Starts a gather: `full` reads the meshes for a rebuild, otherwise only the signature.</summary>
        private void Begin(Vessel active, bool full, bool onlyIfChanged)
        {
            gatheredFor = changes;
            gather = new Gather
            {
                Full = full, OnlyIfChanged = onlyIfChanged, For = changes, Vessel = active,
                RootPart = active != null ? active.rootPart : null,
                Parts = active != null && active.rootPart != null ? new List<Part>(active.parts) : new List<Part>(),
            };
            if (full) foreach (CachedMesh c in meshCache.Values) c.Used = false;
        }

        /// <summary>Destroys the baked meshes a gather owns.</summary>
        private static void Drop(Gather g)
        {
            if (g == null) return;
            foreach (PartRefs r in g.Refs)
                foreach (MeshRef m in r.Meshes)
                    if (m.Baked && m.Mesh != null) Destroy(m.Mesh);
            g.Refs.Clear();
        }

        /// <summary>Continues the gather for at most FrameBudgetMs; when it is complete, starts the worker (full) or
        /// compares the signature (re-measure).</summary>
        private void StepGather()
        {
            Gather g = gather;
            if (g == null) return;
            if (g.For != changes)  // the vessel changed meanwhile: start again at the next poll
            {
                Drop(g);
                gather = null;
                return;
            }
            var clock = Stopwatch.StartNew();
            Transform root = g.RootPart != null ? g.RootPart.transform : null;
            if (g.Parts.Count > 0 && (root == null || g.Vessel == null || g.Vessel.rootPart != g.RootPart))
            {
                Drop(g);
                gather = null;
                ++changes;
                return;
            }
            bool first = true;
            while (g.Next < g.Parts.Count && (first || clock.Elapsed.TotalMilliseconds < FrameBudgetMs))
            {
                first = false;
                Part p = g.Parts[g.Next++];
                if (p == null || p.vessel != g.Vessel)
                {
                    Drop(g);
                    gather = null;
                    ++changes;
                    return;
                }
                if (p.FindModuleImplementing<LaunchClamp>() != null) continue;  // ground equipment (clamps, towers)
                GatherPart(g, p, root);
            }
            double ms = clock.Elapsed.TotalMilliseconds;
            g.MainMs += ms;
            g.Busiest = Math.Max(g.Busiest, ms);
            ++g.Frames;
            if (g.Next < g.Parts.Count) return;
            gather = null;
            if (!g.Full)
            {
                if (g.Signature.Same(lastSignature))
                {
                    Debug.Log(Tag + string.Format(System.Globalization.CultureInfo.InvariantCulture,
                        "vessel view: re-measure unchanged (signature {0:F1} ms on Unity's thread over {1} frames, busiest {2:F1} ms)",
                        g.MainMs, g.Frames, g.Busiest));
                    return;
                }
                Begin(g.Vessel, true, true);  // it moved: read the meshes and compare the result
                return;
            }
            lastSignature = g.Signature;
            var unused = new List<int>();
            foreach (KeyValuePair<int, CachedMesh> c in meshCache) if (!c.Value.Used) unused.Add(c.Key);
            foreach (int k in unused) meshCache.Remove(k);
            building = g;
            build = new VesselViewBuild(g.Snaps, KSP.UI.Screens.StageManager.StageCount);
            build.Queue();
        }

        /// <summary>Publishes a finished worker build (or drops it when the vessel changed since its gather).</summary>
        private void FinishBuild()
        {
            if (build == null || !build.Done) return;
            VesselViewBuild b = build;
            Gather g = building;
            build = null;
            building = null;
            if (b.Error != null)
            {
                Drop(g);
                if (b.Error != lastError) Debug.LogWarning(Tag + "vessel view failed: " + b.Error);
                lastError = b.Error;
                return;
            }
            if (g.For != changes)
            {
                Drop(g);
                return;
            }
            var clock = Stopwatch.StartNew();
            vessel = g.Vessel;
            parts.Clear();
            foreach (int i in b.ShapeParts) parts.Add(g.Refs[i].Part);
            wireParts.Clear();
            wireEngines.Clear();
            var sources = new List<ModelSource>();
            for (int w = 0; w < b.WireParts.Count; ++w)
            {
                int pi = b.WireParts[w];
                PartRefs r = g.Refs[pi];
                wireParts.Add(r.Part);
                if (r.Engine != null) wireEngines.Add(new KeyValuePair<Part, ModuleEngines>(r.Part, r.Engine));
                for (int mi = 0; mi < r.Meshes.Count; ++mi)
                {
                    MeshRef m = r.Meshes[mi];
                    if (!b.WireKept[pi][mi] || m.Mesh == null) continue;
                    sources.Add(new ModelSource { Part = w, Mesh = m.Mesh, Baked = m.Baked, ToRoot = m.ToRoot, Materials = m.Materials });
                    m.Mesh = null;  // the model export owns it now
                }
            }
            foreach (int[] s in b.Skipped)
            {
                PartRefs r = g.Refs[s[0]];
                MeshRef m = r.Meshes[s[1]];
                string key = (r.Part.partInfo != null ? r.Part.partInfo.name : r.Part.name) + "/" + (m.Transform != null ? m.Transform.name : "?");
                if (!Skipped.Add(key)) continue;
                Material mat = m.Renderer != null ? m.Renderer.sharedMaterial : null;
                Debug.Log(Tag + "vessel view: skipped mesh " + key + " outside the part's colliders (shader " +
                          (mat != null && mat.shader != null ? mat.shader.name : "none") + ", queue " + (mat != null ? mat.renderQueue : -1) + ")");
            }
            bool same = g.OnlyIfChanged && VesselViewFormat.Shape(VesselViewCache.Revision, b.Shapes) == VesselViewCache.Shape &&
                        VesselWireFormat.WithRevision(b.WireText, VesselViewCache.Revision) == VesselViewCache.Wire;
            if (same)
            {
                foreach (ModelSource s in sources) if (s.Baked && s.Mesh != null) Destroy(s.Mesh);
            }
            else
            {
                Publish(b.Shapes, b.WireText, false);
                model.Start(VesselViewCache.Revision, b.WireParts.Count, sources);
            }
            Drop(g);  // baked meshes the wireframe dropped
            if (!g.OnlyIfChanged)
            {
                settlePasses = SettleDelays.Length;
                settleAt = Time.unscaledTime + SettleDelays[0];
            }
            Debug.Log(Tag + string.Format(System.Globalization.CultureInfo.InvariantCulture,
                "vessel view {0}: {1} parts; wireframe {2} parts, {3} engines, {4} chars; Unity's thread {5:F1} ms over {6} frames " +
                "(busiest {7:F1} ms; {8} meshes read {9:F1} ms, skinned bakes {10:F1} ms; publish {11:F1} ms), pool thread {12:F0} ms " +
                "(transform {13:F0}, outline {14:F0}, edges and text {15:F0}), {16:F0} ms from start to publish",
                same ? "re-measure unchanged" : "rev " + VesselViewCache.Revision, b.Shapes.Count, b.WireParts.Count, b.WireEngines,
                b.WireText.Length, g.MainMs, g.Frames, g.Busiest, g.MeshesRead, g.ReadMs, g.BakeMs, clock.Elapsed.TotalMilliseconds,
                b.WorkMs, b.TransformMs, b.HullMs, b.WireMs, g.Since.Elapsed.TotalMilliseconds));
        }

        /// <summary>Publishes a new revision; `wire` is the wireframe text formatted under any revision (null: none).</summary>
        private static void Publish(List<VesselPartShape> shapes, string wire, bool cleared)
        {
            unchecked { VesselViewCache.Revision++; }
            VesselViewCache.Shape = VesselViewFormat.Shape(VesselViewCache.Revision, shapes);
            VesselViewCache.Wire = wire != null ? VesselWireFormat.WithRevision(wire, VesselViewCache.Revision)
                : VesselWireFormat.Wire(VesselViewCache.Revision, 1, new List<WirePart>(), 0, 0);
            if (cleared)
            {
                VesselViewCache.State = VesselViewFormat.State(VesselViewCache.Revision, new List<int[]>());
                VesselViewCache.WireState = VesselWireFormat.State(VesselViewCache.Revision, new List<WirePartState>(),
                                                                   new List<WireEngineState>(), new double[3]);
            }
        }

        /// <summary>
        /// One part on Unity's thread: its signature and, for a full gather, its snapshot. Every enabled model mesh
        /// (MeshFilter, then SkinnedMeshRenderer) except effect and depth mask renderers goes to the outline; the
        /// wireframe also skips the TransparentFX layer as Vessel Viewer does and takes a skinned mesh's baked pose.
        /// Mesh arrays are read once per Unity mesh (cached while the vessel uses it); an unreadable mesh gives its
        /// bounding box. The engine is Vessel Viewer's: the first ModuleEngines and its first thrust transform.
        /// </summary>
        private void GatherPart(Gather g, Part p, Transform root)
        {
            VesselSignature sig = g.Signature;
            sig.Ints.Add((int)p.persistentId);
            sig.Ints.Add(p.inverseStage);
            sig.Ints.Add(p.parent == null ? 1 : 0);
            Matrix4x4 toRoot = root.worldToLocalMatrix;
            PartSnap snap = null;
            PartRefs refs = null;
            if (g.Full)
            {
                snap = new PartSnap { Stage = p.inverseStage, Root = p.parent == null, Body = Body(p, root) };
                refs = new PartRefs { Part = p };
            }
            foreach (MeshFilter mf in p.FindModelComponents<MeshFilter>())
            {
                MeshRenderer r = mf.GetComponent<MeshRenderer>();
                Mesh mesh = mf.sharedMesh;
                bool visible = r != null && r.enabled && mf.gameObject.activeInHierarchy && !IsHidden(r);
                bool tfx = mf.gameObject.layer == TransparentFxLayer;
                sig.Ints.Add((visible ? 1 : 0) | (tfx ? 2 : 0));
                sig.Ints.Add(mesh != null ? mesh.GetInstanceID() : 0);
                if (!visible || mesh == null) continue;
                Matrix4x4 m = toRoot * mf.transform.localToWorldMatrix;
                sig.Ints.Add(mesh.vertexCount);
                Sign(sig, m);
                if (!g.Full) continue;
                float[] flat = Flat(m);
                MeshArrays arrays = Arrays(g, mesh);
                var s = new MeshSnap { Hull = arrays, HullM = flat };
                var mr = new MeshRef { Renderer = r, Transform = mf.transform };
                if (!tfx)
                {
                    s.Wire = arrays;
                    s.WireM = flat;
                    mr.Mesh = mesh;
                    mr.ToRoot = m;
                    mr.Materials = r.sharedMaterials;
                }
                snap.Meshes.Add(s);
                refs.Meshes.Add(mr);
            }
            foreach (SkinnedMeshRenderer smr in p.FindModelComponents<SkinnedMeshRenderer>())
            {
                Mesh shared = smr.sharedMesh;
                bool visible = smr.enabled && smr.gameObject.activeInHierarchy && !IsHidden(smr);
                bool tfx = smr.gameObject.layer == TransparentFxLayer;
                sig.Ints.Add((visible ? 1 : 0) | (tfx ? 2 : 0) | 4);
                sig.Ints.Add(shared != null ? shared.GetInstanceID() : 0);
                if (!visible || shared == null) continue;
                Transform t = smr.transform;
                sig.Ints.Add(shared.vertexCount);
                Sign(sig, toRoot * t.localToWorldMatrix);
                Transform[] bones = smr.bones;
                if (bones != null)
                    foreach (Transform bone in bones)
                        if (bone != null) Sign(sig, toRoot * bone.localToWorldMatrix);
                if (!g.Full) continue;
                var s = new MeshSnap { Hull = Arrays(g, shared), HullM = Flat(toRoot * t.localToWorldMatrix) };
                var mr = new MeshRef { Renderer = smr, Transform = t };
                if (!tfx)
                {
                    Mesh mesh = shared, baked = null;
                    Matrix4x4 toWorld = t.localToWorldMatrix;
                    var clock = Stopwatch.StartNew();
                    try
                    {
                        baked = new Mesh();
                        smr.BakeMesh(baked);  // Unity 2019.4: the baked vertices already include the transform's scale
                        mesh = baked;
                        toWorld = Matrix4x4.TRS(t.position, t.rotation, Vector3.one);
                    }
                    catch (Exception)  // the shared mesh instead
                    {
                        if (baked != null) Destroy(baked);
                        baked = null;
                    }
                    s.Wire = baked != null ? Read(baked) : Arrays(g, shared);
                    g.BakeMs += clock.Elapsed.TotalMilliseconds;
                    s.WireM = Flat(toRoot * toWorld);
                    mr.Mesh = mesh;
                    mr.Baked = baked != null;
                    mr.ToRoot = toRoot * toWorld;
                    mr.Materials = smr.sharedMaterials;
                }
                snap.Meshes.Add(s);
                refs.Meshes.Add(mr);
            }
            ModuleEngines engine = p.FindModuleImplementing<ModuleEngines>();
            if (engine != null)
            {
                Transform t = engine.thrustTransforms != null && engine.thrustTransforms.Count > 0 ? engine.thrustTransforms[0]
                    : string.IsNullOrEmpty(engine.thrustVectorTransformName) ? null : p.FindModelTransform(engine.thrustVectorTransformName);
                if (t != null)
                {
                    Vector3 at = root.InverseTransformPoint(t.position), dir = root.InverseTransformDirection(t.forward);
                    sig.Point(at.x, at.y, at.z);
                    sig.Point(2 * dir.x, 2 * dir.y, 2 * dir.z);
                    if (g.Full)
                    {
                        var names = new List<string>();
                        foreach (Propellant prop in engine.propellants) names.Add(prop.name);
                        snap.Engines.Add(new WireEngine { Position = new double[] { at.x, at.y, at.z },
                                                          Direction = new double[] { dir.x, dir.y, dir.z },
                                                          Kind = VesselWireFormat.EngineKind(names) });
                        refs.Engine = engine;
                    }
                }
            }
            if (!g.Full) return;
            g.Snaps.Add(snap);
            g.Refs.Add(refs);
        }

        /// <summary>A pose for the signature: translation (m) and rotation entries times 2 m.</summary>
        private static void Sign(VesselSignature s, Matrix4x4 m)
        {
            s.Pose(m.m00, m.m01, m.m02, m.m03, m.m10, m.m11, m.m12, m.m13, m.m20, m.m21, m.m22, m.m23);
        }

        private static float[] Flat(Matrix4x4 m)
        {
            return new[] { m.m00, m.m01, m.m02, m.m03, m.m10, m.m11, m.m12, m.m13, m.m20, m.m21, m.m22, m.m23 };
        }

        /// <summary>The mesh's arrays, from the cache while the mesh keeps its vertex count and readability.</summary>
        private MeshArrays Arrays(Gather g, Mesh mesh)
        {
            int id = mesh.GetInstanceID(), count = mesh.vertexCount;
            bool readable = mesh.isReadable;
            CachedMesh c;
            if (meshCache.TryGetValue(id, out c) && c.Count == count && c.Readable == readable)
            {
                c.Used = true;
                return c.Arrays;
            }
            var clock = Stopwatch.StartNew();
            MeshArrays a = Read(mesh);
            g.ReadMs += clock.Elapsed.TotalMilliseconds;
            ++g.MeshesRead;
            meshCache[id] = new CachedMesh { Count = count, Readable = readable, Arrays = a, Used = true };
            return a;
        }

        /// <summary>Copies a mesh's vertices and triangles (or its bounds' corners when it is not readable).</summary>
        private static MeshArrays Read(Mesh mesh)
        {
            var a = new MeshArrays();
            if (mesh.isReadable)
            {
                Vector3[] v = mesh.vertices;
                a.Xyz = new float[3 * v.Length];
                for (int i = 0; i < v.Length; ++i)
                {
                    a.Xyz[3 * i] = v[i].x;
                    a.Xyz[3 * i + 1] = v[i].y;
                    a.Xyz[3 * i + 2] = v[i].z;
                }
                a.Triangles = mesh.triangles;
                return a;
            }
            Bounds b = mesh.bounds;  // unreadable mesh: its bounding box corners (corner i: max x/y/z for bits 1/2/4)
            a.Xyz = new float[24];
            for (int i = 0; i < 8; ++i)
            {
                a.Xyz[3 * i] = (i & 1) != 0 ? b.max.x : b.min.x;
                a.Xyz[3 * i + 1] = (i & 2) != 0 ? b.max.y : b.min.y;
                a.Xyz[3 * i + 2] = (i & 4) != 0 ? b.max.z : b.min.z;
            }
            return a;
        }

        /// <summary>The part's collider box grown by 0.5 m plus half its size on each axis (a mesh reaching outside it is
        /// an outlier: a live Bluedog RL79 carried a ~25 m mesh that is not a plume shader), lo then hi; null without
        /// colliders.</summary>
        private static float[] Body(Part p, Transform root)
        {
            Bounds? box = ColliderBox(p, root);
            if (!box.HasValue) return null;
            Bounds b = box.Value;
            Vector3 grow = b.size * 0.5f + Vector3.one * 0.5f;
            Vector3 lo = b.min - grow, hi = b.max + grow;
            return new[] { lo.x, lo.y, lo.z, hi.x, hi.y, hi.z };
        }
        /// <summary>The wireframe's live state: Vessel Viewer's fuel and heat inputs, the part state, each engine's
        /// thrust fraction and cone offset (sqrt of the part's mass), and the centre of mass in the root part's frame.</summary>
        private string WireState()
        {
            var states = new List<WirePartState>(wireParts.Count);
            foreach (Part p in wireParts)
            {
                var resources = new List<double[]>();
                foreach (PartResource r in p.Resources) resources.Add(new[] { r.amount, r.maxAmount });
                states.Add(new WirePartState {
                    Fuel = VesselWireFormat.FuelPermille(resources),
                    Heat = VesselWireFormat.HeatPermille(p.temperature, p.maxTemp, p.skinTemperature, p.skinMaxTemp),
                    State = VesselWireFormat.StateCode(p.State.ToString()) });
            }
            var engines = new List<WireEngineState>(wireEngines.Count);
            foreach (KeyValuePair<Part, ModuleEngines> e in wireEngines)
            {
                double fraction = e.Value.maxThrust > 0 ? e.Value.finalThrust / e.Value.maxThrust : 0;
                engines.Add(new WireEngineState {
                    Thrust = Math.Max(0, Math.Min(1000, (int)Math.Round(1000 * fraction))),
                    Offset = VesselWireFormat.Cm(Math.Sqrt(Math.Max(0, e.Key.mass))) });
            }
            var com = new double[3];
            if (vessel != null && vessel.rootPart != null)
            {
                Vector3 c = vessel.rootPart.transform.InverseTransformPoint(vessel.CoM);
                com = new double[] { c.x, c.y, c.z };
            }
            return VesselWireFormat.State(VesselViewCache.Revision, states, engines, com);
        }

        /// <summary>The part's solid colliders as one box in the root frame, null when it has none.</summary>
        private static Bounds? ColliderBox(Part p, Transform root)
        {
            Bounds? box = null;
            foreach (Collider c in p.GetComponentsInChildren<Collider>())
            {
                if (!c.enabled || c.isTrigger || !c.gameObject.activeInHierarchy) continue;
                Bounds w = c.bounds;
                for (int i = 0; i < 8; ++i)
                {
                    Vector3 local = root.InverseTransformPoint(new Vector3((i & 1) != 0 ? w.max.x : w.min.x,
                        (i & 2) != 0 ? w.max.y : w.min.y, (i & 4) != 0 ? w.max.z : w.min.z));
                    if (box.HasValue) { Bounds b = box.Value; b.Encapsulate(local); box = b; }
                    else box = new Bounds(local, Vector3.zero);
                }
            }
            return box;
        }

        /// <summary>
        /// A renderer whose materials all use effect shaders or the transparent render queue (engine plumes such as
        /// Waterfall's live under the part model, enabled even at zero throttle, and reached 60 m below a 55 m
        /// rocket's engines in a live test) or depth mask shaders (they draw nothing; 0.19.19.0, a white patch over a
        /// live Rodan pod's parachute doors). Neither the wireframe nor the 3D model draws it.
        /// </summary>
        private bool IsHidden(Renderer r)
        {
            Material[] materials = r.sharedMaterials;
            if (materials == null || materials.Length == 0) return false;
            foreach (Material m in materials)
            {
                if (m == null || m.shader == null) return false;
                bool effect;  // by shader, cached: Shader.name allocates a string per call
                if (!hiddenShaders.TryGetValue(m.shader, out effect))
                {
                    string name = m.shader.name;
                    effect = VesselViewFormat.IsEffectShader(name) || VesselViewFormat.IsMaskShader(name);
                    hiddenShaders[m.shader] = effect;
                }
                if (!(effect || m.renderQueue >= 3000)) return false;
            }
            return true;
        }
    }
}
