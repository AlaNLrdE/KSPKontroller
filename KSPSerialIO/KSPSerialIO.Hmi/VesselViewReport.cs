using System;
using System.Collections.Generic;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// Builds the VESSEL panel's data on Unity's main thread in flight. The shape (one convex outline per part, from
    /// its model meshes projected on the root part's right/up plane, the way Vessel Viewer measures parts) is rebuilt
    /// only when the active vessel changes, its part count changes or KSP reports it modified (staging, docking,
    /// decoupling); each rebuild is a new revision. The shape is measured again 1 s and 4 s after each rebuild and
    /// published only when it changed: right after a scene load the meshes still stand in the model's rest pose, before
    /// KSP applies the parts' animation states (a live Tundra Rodan pod showed its nose shroud open, its rest pose,
    /// while the game showed it closed). Fuel and heat are refreshed twice a second. Results go to VesselViewCache,
    /// which the KSPHMIFlight service only reads.
    /// The wireframe (VesselWireFormat, the way Vessel Viewer draws a vessel) is measured with the shape, with the same
    /// triggers and revision: every enabled model mesh's triangle edges in the root part's frame, and per part its
    /// inverse stage, root flag and engine; its state (Vessel Viewer's fuel and heat inputs, PartState, engine thrust,
    /// centre of mass) is refreshed with the side view's.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class VesselViewReport : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Vertices read per mesh at most (evenly strided): the outline needs the extremes, not every vertex.</summary>
        private const int VerticesPerMesh = 256;

        private Vessel vessel;
        private readonly List<Part> parts = new List<Part>();
        /// <summary>The wireframe's parts and engines, in its text order.</summary>
        private readonly List<Part> wireParts = new List<Part>();
        private readonly List<KeyValuePair<Part, ModuleEngines>> wireEngines = new List<KeyValuePair<Part, ModuleEngines>>();
        private static readonly int TransparentFxLayer = LayerMask.NameToLayer("TransparentFX");
        private bool dirty = true;
        private float nextPoll;
        /// <summary>Shape checks left after the last rebuild, and when the next one runs (unscaled time).</summary>
        private int settlePasses;
        private float settleAt;
        private static readonly float[] SettleDelays = { 1f, 3f };
        private string lastError = "";
        /// <summary>The 3D model's export, spread over frames (started on every published revision).</summary>
        private readonly VesselModelExport model = new VesselModelExport();

        public void Start()
        {
            GameEvents.onVesselWasModified.Add(OnModified);
            GameEvents.onVesselChange.Add(OnModified);
        }

        public void OnDestroy()
        {
            GameEvents.onVesselWasModified.Remove(OnModified);
            GameEvents.onVesselChange.Remove(OnModified);
            Publish(new List<VesselPartShape>(), null, new List<int[]>(), true);
            model.Abort();
            VesselModelCache.Manifest = VesselModelFormat.Empty(VesselViewCache.Revision);
            parts.Clear();
            wireParts.Clear();
            wireEngines.Clear();
        }

        private void OnModified(Vessel v) { dirty = true; }

        public void Update()
        {
            model.Step();  // every frame, a few milliseconds at most
            if (Time.unscaledTime < nextPoll) return;
            nextPoll = Time.unscaledTime + 0.5f;
            try
            {
                Vessel active = FlightGlobals.ActiveVessel;
                if (active != vessel || active == null || active.parts.Count != parts.Count) dirty = true;
                if (dirty)
                {
                    Rebuild(active, false);
                    settlePasses = SettleDelays.Length;
                    settleAt = Time.unscaledTime + SettleDelays[0];
                }
                else if (settlePasses > 0 && Time.unscaledTime >= settleAt)
                {
                    --settlePasses;
                    if (settlePasses > 0) settleAt = Time.unscaledTime + SettleDelays[SettleDelays.Length - settlePasses];
                    Rebuild(active, true);
                }
                var state = new List<int[]>(parts.Count);
                foreach (Part p in parts)
                {
                    if (p == null || p.vessel != vessel) { dirty = true; return; }  // decoupled since: rebuild next time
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
                lastError = "";
            }
            catch (Exception e)
            {
                if (e.Message != lastError) Debug.LogWarning(Tag + "vessel view failed: " + e.Message);
                lastError = e.Message;
                dirty = true;
            }
        }

        /// <summary>Measures the shape again; with `onlyIfChanged` an identical shape keeps the current revision.</summary>
        private void Rebuild(Vessel active, bool onlyIfChanged)
        {
            dirty = false;
            vessel = active;
            parts.Clear();
            wireParts.Clear();
            wireEngines.Clear();
            var shapes = new List<VesselPartShape>();
            var wire = new List<WirePart>();
            var sources = new List<ModelSource>();
            int maxStage = 0;
            if (active != null && active.rootPart != null)
            {
                Transform root = active.rootPart.transform;
                var kept = new List<Part>();
                var clouds = new List<List<Vector3>>();
                float minX = float.MaxValue, maxX = float.MinValue, minZ = float.MaxValue, maxZ = float.MinValue;
                foreach (Part p in active.parts)
                {
                    if (p.FindModuleImplementing<LaunchClamp>() != null) continue;  // ground equipment (clamps, towers)
                    int before = sources.Count;
                    WirePart w = Wire(p, root, wire.Count, sources);
                    if (w.Meshes.Count > 0 || w.Engines.Count > 0)
                    {
                        wire.Add(w);
                        wireParts.Add(p);
                        maxStage = Math.Max(maxStage, p.inverseStage);
                    }
                    else Drop(sources, before);
                    List<Vector3> cloud = Points(p, root);
                    if (cloud.Count < 3) continue;
                    foreach (Vector3 v in cloud)
                    {
                        minX = Math.Min(minX, v.x); maxX = Math.Max(maxX, v.x);
                        minZ = Math.Min(minZ, v.z); maxZ = Math.Max(maxZ, v.z);
                    }
                    kept.Add(p);
                    clouds.Add(cloud);
                }
                // Look from the side where the vessel is widest, so side boosters stand beside the core instead of
                // in front of it: the root part's right axis, or its forward axis when that spread is larger.
                bool side = clouds.Count > 0 && maxZ - minZ > maxX - minX + 0.01f;
                for (int i = 0; i < kept.Count; ++i)
                {
                    var points = new List<double[]>(clouds[i].Count);
                    double depth = 0;
                    foreach (Vector3 v in clouds[i])
                    {
                        points.Add(side ? new double[] { v.z, v.y } : new double[] { v.x, v.y });
                        depth += side ? -v.x : v.z;
                    }
                    var shape = new VesselPartShape { Depth = depth / points.Count, Hull = VesselViewFormat.ConvexHull(points) };
                    if (shape.Hull.Count < 3) continue;
                    parts.Add(kept[i]);
                    shapes.Add(shape);
                }
            }
            int stages = VesselWireFormat.Stages(KSP.UI.Screens.StageManager.StageCount, maxStage);
            var clock = System.Diagnostics.Stopwatch.StartNew();
            string wireText = VesselWireFormat.Wire(VesselViewCache.Revision, stages, wire, VesselWireFormat.PartEdgeBudget,
                                                    VesselWireFormat.VesselEdgeBudget);
            if (onlyIfChanged && VesselViewFormat.Shape(VesselViewCache.Revision, shapes) == VesselViewCache.Shape &&
                wireText == VesselViewCache.Wire)
            {
                Drop(sources, 0);
                return;
            }
            Publish(shapes, wireText, null, false);
            model.Start(VesselViewCache.Revision, wire.Count, sources);
            Debug.Log(Tag + "vessel view rev " + VesselViewCache.Revision + ": " + shapes.Count + " parts; wireframe " +
                      wire.Count + " parts, " + wireEngines.Count + " engines, " + VesselViewCache.Wire.Length + " chars, " +
                      clock.ElapsedMilliseconds + " ms");
        }

        /// <summary>Publishes a new revision; `wire` is the wireframe text formatted under any revision (null: none).</summary>
        private static void Publish(List<VesselPartShape> shapes, string wire, List<int[]> state, bool cleared)
        {
            unchecked { VesselViewCache.Revision++; }
            VesselViewCache.Shape = VesselViewFormat.Shape(VesselViewCache.Revision, shapes);
            VesselViewCache.Wire = wire != null ? VesselWireFormat.WithRevision(wire, VesselViewCache.Revision)
                : VesselWireFormat.Wire(VesselViewCache.Revision, 1, new List<WirePart>(), 0, 0);
            if (cleared || state != null)
            {
                VesselViewCache.State = VesselViewFormat.State(VesselViewCache.Revision, state ?? new List<int[]>());
                VesselViewCache.WireState = VesselWireFormat.State(VesselViewCache.Revision, new List<WirePartState>(),
                                                                   new List<WireEngineState>(), new double[3]);
            }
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

        /// <summary>
        /// A part's wireframe: every enabled model mesh (MeshFilter and SkinnedMeshRenderer, baked) in the root part's
        /// frame, skipping what Points skips (effect and depth mask renderers, the TransparentFX layer as Vessel Viewer does, meshes
        /// far outside the part's colliders); an unreadable mesh gives its bounding box's twelve edges. Its engine is
        /// Vessel Viewer's: the first ModuleEngines and its first thrust transform.
        /// </summary>
        private WirePart Wire(Part p, Transform root, int index, List<ModelSource> sources)
        {
            var w = new WirePart { Stage = p.inverseStage, Root = p.parent == null };
            Bounds? body = ColliderBox(p, root);
            Matrix4x4 toRoot = root.worldToLocalMatrix;
            foreach (MeshFilter mf in p.FindModelComponents<MeshFilter>())
            {
                MeshRenderer r = mf.GetComponent<MeshRenderer>();
                if (r == null || !r.enabled || !mf.gameObject.activeInHierarchy || IsHidden(r) ||
                    mf.gameObject.layer == TransparentFxLayer || mf.sharedMesh == null) continue;
                Matrix4x4 m = toRoot * mf.transform.localToWorldMatrix;
                if (AddMesh(w, mf.sharedMesh, m, body))
                    sources.Add(new ModelSource { Part = index, Mesh = mf.sharedMesh, ToRoot = m, Materials = r.sharedMaterials });
            }
            foreach (SkinnedMeshRenderer smr in p.FindModelComponents<SkinnedMeshRenderer>())
            {
                if (!smr.enabled || !smr.gameObject.activeInHierarchy || IsHidden(smr) ||
                    smr.gameObject.layer == TransparentFxLayer || smr.sharedMesh == null) continue;
                Mesh mesh = smr.sharedMesh;
                Matrix4x4 toWorld = smr.transform.localToWorldMatrix;
                Mesh baked = null;
                try
                {
                    baked = new Mesh();
                    smr.BakeMesh(baked);  // Unity 2019.4: the baked vertices already include the transform's scale
                    mesh = baked;
                    toWorld = Matrix4x4.TRS(smr.transform.position, smr.transform.rotation, Vector3.one);
                }
                catch (Exception)  // the shared mesh's bounds instead
                {
                    if (baked != null) Destroy(baked);
                    baked = null;
                }
                if (AddMesh(w, mesh, toRoot * toWorld, body))  // the model export owns the baked copy (the pose now)
                    sources.Add(new ModelSource { Part = index, Mesh = mesh, Baked = baked != null, ToRoot = toRoot * toWorld,
                                                  Materials = smr.sharedMaterials });
                else if (baked != null) Destroy(baked);
            }
            ModuleEngines engine = p.FindModuleImplementing<ModuleEngines>();
            if (engine != null)
            {
                Transform t = engine.thrustTransforms != null && engine.thrustTransforms.Count > 0 ? engine.thrustTransforms[0]
                    : string.IsNullOrEmpty(engine.thrustVectorTransformName) ? null : p.FindModelTransform(engine.thrustVectorTransformName);
                if (t != null)
                {
                    var names = new List<string>();
                    foreach (Propellant prop in engine.propellants) names.Add(prop.name);
                    Vector3 at = root.InverseTransformPoint(t.position), dir = root.InverseTransformDirection(t.forward);
                    w.Engines.Add(new WireEngine { Position = new double[] { at.x, at.y, at.z },
                                                   Direction = new double[] { dir.x, dir.y, dir.z },
                                                   Kind = VesselWireFormat.EngineKind(names) });
                    wireEngines.Add(new KeyValuePair<Part, ModuleEngines>(p, engine));
                }
            }
            return w;
        }

        /// <summary>Destroys the baked meshes of sources[from..] and removes them.</summary>
        private static void Drop(List<ModelSource> sources, int from)
        {
            for (int i = from; i < sources.Count; ++i)
                if (sources[i].Baked && sources[i].Mesh != null) Destroy(sources[i].Mesh);
            sources.RemoveRange(from, sources.Count - from);
        }

        /// <summary>Adds the mesh's points and triangles to the part's wireframe; false when it was skipped.</summary>
        private static bool AddMesh(WirePart w, Mesh mesh, Matrix4x4 toRoot, Bounds? body)
        {
            var m = new WireMesh();
            var cloud = new List<Vector3>();
            if (mesh.isReadable)
            {
                foreach (Vector3 v in mesh.vertices) cloud.Add(toRoot.MultiplyPoint3x4(v));
                m.Triangles.AddRange(mesh.triangles);
            }
            else
            {
                Bounds b = mesh.bounds;  // unreadable mesh: its bounding box's edges
                for (int i = 0; i < 8; ++i)
                    cloud.Add(toRoot.MultiplyPoint3x4(new Vector3((i & 1) != 0 ? b.max.x : b.min.x,
                        (i & 2) != 0 ? b.max.y : b.min.y, (i & 4) != 0 ? b.max.z : b.min.z)));
                m.Lines.AddRange(new[] { 0, 1, 2, 3, 4, 5, 6, 7, 0, 2, 1, 3, 4, 6, 5, 7, 0, 4, 1, 5, 2, 6, 3, 7 });
            }
            if (cloud.Count == 0 || (body.HasValue && !Within(cloud, body.Value))) return false;  // logged by Points
            foreach (Vector3 v in cloud) m.Vertices.Add(new double[] { v.x, v.y, v.z });
            w.Meshes.Add(m);
            return true;
        }

        /// <summary>
        /// A part's enabled model mesh points in the root part's frame. Effect renderers are skipped, and so is a mesh
        /// reaching well outside the part's colliders (a live Bluedog RL79 carried a ~25 m mesh that is not a plume
        /// shader); each skipped mesh is logged once with its shader so the rule can be checked.
        /// </summary>
        private static List<Vector3> Points(Part p, Transform root)
        {
            var points = new List<Vector3>();
            Bounds? body = ColliderBox(p, root);
            Action<Renderer, Mesh, Transform> add = (r, mesh, t) =>
            {
                if (mesh == null) return;
                var cloud = new List<Vector3>();
                if (mesh.isReadable)
                {
                    Vector3[] vertices = mesh.vertices;
                    int stride = Math.Max(1, vertices.Length / VerticesPerMesh);
                    for (int i = 0; i < vertices.Length; i += stride) cloud.Add(root.InverseTransformPoint(t.TransformPoint(vertices[i])));
                }
                else
                {
                    Bounds b = mesh.bounds;  // unreadable mesh: its bounding box corners
                    for (int i = 0; i < 8; ++i)
                    {
                        Vector3 corner = new Vector3((i & 1) != 0 ? b.max.x : b.min.x, (i & 2) != 0 ? b.max.y : b.min.y,
                                                     (i & 4) != 0 ? b.max.z : b.min.z);
                        cloud.Add(root.InverseTransformPoint(t.TransformPoint(corner)));
                    }
                }
                if (body.HasValue && !Within(cloud, body.Value))
                {
                    Material m = r.sharedMaterial;
                    string key = p.partInfo.name + "/" + t.name;
                    if (Skipped.Add(key))
                        Debug.Log(Tag + "vessel view: skipped mesh " + key + " outside the part's colliders (shader " +
                                  (m != null && m.shader != null ? m.shader.name : "none") + ", queue " +
                                  (m != null ? m.renderQueue : -1) + ")");
                    return;
                }
                points.AddRange(cloud);
            };
            foreach (MeshFilter mf in p.FindModelComponents<MeshFilter>())
            {
                MeshRenderer r = mf.GetComponent<MeshRenderer>();
                if (r != null && r.enabled && mf.gameObject.activeInHierarchy && !IsHidden(r)) add(r, mf.sharedMesh, mf.transform);
            }
            foreach (SkinnedMeshRenderer smr in p.FindModelComponents<SkinnedMeshRenderer>())
                if (smr.enabled && smr.gameObject.activeInHierarchy && !IsHidden(smr)) add(smr, smr.sharedMesh, smr.transform);
            return points;
        }

        private static readonly HashSet<string> Skipped = new HashSet<string>();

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

        /// <summary>True when every point lies inside the box grown by 0.5 m plus half its size on each axis.</summary>
        private static bool Within(List<Vector3> cloud, Bounds box)
        {
            Vector3 grow = box.size * 0.5f + Vector3.one * 0.5f;
            Vector3 lo = box.min - grow, hi = box.max + grow;
            foreach (Vector3 v in cloud)
                if (v.x < lo.x || v.x > hi.x || v.y < lo.y || v.y > hi.y || v.z < lo.z || v.z > hi.z) return false;
            return true;
        }

        /// <summary>
        /// A renderer whose materials all use effect shaders or the transparent render queue (engine plumes such as
        /// Waterfall's live under the part model, enabled even at zero throttle, and reached 60 m below a 55 m
        /// rocket's engines in a live test) or depth mask shaders (they draw nothing; 0.19.19.0, a white patch over a
        /// live Rodan pod's parachute doors). Neither the wireframe nor the 3D model draws it.
        /// </summary>
        private static bool IsHidden(Renderer r)
        {
            Material[] materials = r.sharedMaterials;
            if (materials == null || materials.Length == 0) return false;
            foreach (Material m in materials)
                if (m == null || m.shader == null ||
                    !(VesselViewFormat.IsEffectShader(m.shader.name) || VesselViewFormat.IsMaskShader(m.shader.name) ||
                      m.renderQueue >= 3000)) return false;
            return true;
        }
    }
}
