using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Threading;

namespace KSPSerialIO.Hmi
{
    /// <summary>A mesh's vertices as read once on Unity's thread (x y z per vertex, mesh space) and its triangles; or the
    /// eight corners of an unreadable mesh's bounds (Triangles null), drawn as the box's twelve edges. Never written after
    /// the read, so worker threads share it and VesselViewReport caches it per Unity mesh.</summary>
    public sealed class MeshArrays
    {
        public float[] Xyz = new float[0];
        public int[] Triangles;
        public int VertexCount { get { return Xyz.Length / 3; } }
    }

    /// <summary>One renderer of a part: what the wireframe draws (its mesh and mesh-to-root matrix, 3x4 row-major as
    /// Unity's Matrix4x4 m00..m23) and what the side outline measures (the same for a MeshFilter; for a skinned mesh the
    /// wireframe takes the baked pose and the outline the shared mesh). Null arrays: not in that view.</summary>
    public sealed class MeshSnap
    {
        public MeshArrays Wire, Hull;
        public float[] WireM, HullM;
    }

    /// <summary>A part as VesselViewReport read it on Unity's thread: inverse stage, root flag, its solid colliders' box
    /// in the root frame already grown by the outlier margin (lo x y z, hi x y z; null without colliders), renderers and
    /// engines (thrust transforms in the root frame).</summary>
    public sealed class PartSnap
    {
        public int Stage;
        public bool Root;
        public float[] Body;
        public List<MeshSnap> Meshes = new List<MeshSnap>();
        public List<WireEngine> Engines = new List<WireEngine>();
    }

    /// <summary>
    /// What the VESSEL panel's re-measures compare before rebuilding (0.19.32.0): per part its id, stage and root flag,
    /// per renderer its visibility, mesh id and vertex count, and the poses in the root frame of the renderers, of the
    /// skinned meshes' bones and of the engines' thrust transforms. Integers must match; a pose may move by Tolerance
    /// (joint flex of a tall rocket is not a new shape, an opened shroud or a deployed part is).
    /// </summary>
    public sealed class VesselSignature
    {
        /// <summary>Metres for a position; a rotation entry counts times 2 m (0.01 of a unit vector).</summary>
        public const float Tolerance = 0.02f;
        public readonly List<int> Ints = new List<int>();
        public readonly List<float> Values = new List<float>();

        /// <summary>A 3x4 pose (Unity's m00..m23): translation, then the rotation-scale entries times 2 m.</summary>
        public void Pose(float m00, float m01, float m02, float m03, float m10, float m11, float m12, float m13,
                         float m20, float m21, float m22, float m23)
        {
            Point(m03, m13, m23);
            Point(2 * m00, 2 * m01, 2 * m02);
            Point(2 * m10, 2 * m11, 2 * m12);
            Point(2 * m20, 2 * m21, 2 * m22);
        }

        public void Point(float x, float y, float z)
        {
            Values.Add(x);
            Values.Add(y);
            Values.Add(z);
        }

        /// <summary>Same integers, and every value within Tolerance (NaN never matches).</summary>
        public bool Same(VesselSignature o)
        {
            if (o == null || o.Ints.Count != Ints.Count || o.Values.Count != Values.Count) return false;
            for (int i = 0; i < Ints.Count; ++i) if (Ints[i] != o.Ints[i]) return false;
            for (int i = 0; i < Values.Count; ++i) if (!(Math.Abs(Values[i] - o.Values[i]) <= Tolerance)) return false;
            return true;
        }
    }

    /// <summary>
    /// The VESSEL panel's heavy work off Unity's thread (0.19.32.0): from a snapshot of raw mesh arrays and matrices it
    /// transforms the vertices, drops meshes reaching outside their part's colliders, builds the side outline's convex
    /// hulls and the wireframe text (VesselWireFormat), exactly as VesselViewReport did on Unity's thread until
    /// 0.19.30.0 (a 42-part vessel froze the game 4.5-6.5 s, three times per staging). Plain C#: no Unity types, so
    /// tools/plugin-shipreport-tests runs it on a pool thread against the fixture.
    /// </summary>
    public sealed class VesselViewBuild
    {
        /// <summary>Vertices read per mesh at most for the outline (evenly strided): it needs the extremes, not every vertex.</summary>
        public const int VerticesPerMesh = 256;
        /// <summary>The box lines of an unreadable mesh (corner indices, corner i has max x/y/z for bits 1/2/4).</summary>
        public static readonly int[] BoxLines = { 0, 1, 2, 3, 4, 5, 6, 7, 0, 2, 1, 3, 4, 6, 5, 7, 0, 4, 1, 5, 2, 6, 3, 7 };

        private readonly List<PartSnap> parts;
        private readonly int stageCount;
        private volatile bool done;

        // Results, valid once Done.
        /// <summary>The outline per kept part (VesselViewFormat.Shape's input) and the snapshot index of each.</summary>
        public readonly List<VesselPartShape> Shapes = new List<VesselPartShape>();
        public readonly List<int> ShapeParts = new List<int>();
        /// <summary>The snapshot index of each wireframe part, in the text's order; per snapshot part and renderer
        /// whether the wireframe kept its mesh (the 3D model exports the same ones).</summary>
        public readonly List<int> WireParts = new List<int>();
        public bool[][] WireKept;
        /// <summary>Outline meshes dropped as outliers: {part, renderer} snapshot indices (VesselViewReport logs them).</summary>
        public readonly List<int[]> Skipped = new List<int[]>();
        /// <summary>The wireframe text under revision 0 (VesselWireFormat.WithRevision sets the real one).</summary>
        public string WireText = "";
        public int WireEngines;
        public string Error;
        public double TransformMs, HullMs, WireMs;

        public VesselViewBuild(List<PartSnap> parts, int stageCount)
        {
            this.parts = parts;
            this.stageCount = stageCount;
        }

        public bool Done { get { return done; } }
        public double WorkMs { get { return TransformMs + HullMs + WireMs; } }

        /// <summary>Runs on a pool thread (Done turns true at the end, also after an error).</summary>
        public void Queue()
        {
            if (!ThreadPool.QueueUserWorkItem(_ => Run())) Run();
        }

        /// <summary>The whole build on the calling thread.</summary>
        public void Run()
        {
            try { Build(); }
            catch (Exception e) { Error = e.GetType().Name + ": " + e.Message; }
            finally { done = true; }
        }

        private void Build()
        {
            var clock = Stopwatch.StartNew();
            var wire = new List<WirePart>();
            var clouds = new List<List<double[]>>();
            var cloudParts = new List<int>();
            int maxStage = 0;
            float minX = float.MaxValue, maxX = float.MinValue, minZ = float.MaxValue, maxZ = float.MinValue;
            WireKept = new bool[parts.Count][];
            for (int pi = 0; pi < parts.Count; ++pi)
            {
                PartSnap p = parts[pi];
                WireKept[pi] = new bool[p.Meshes.Count];
                var w = new WirePart { Stage = p.Stage, Root = p.Root };
                w.Engines.AddRange(p.Engines);
                var cloud = new List<float>();
                for (int mi = 0; mi < p.Meshes.Count; ++mi)
                {
                    MeshSnap m = p.Meshes[mi];
                    if (m.Wire != null) WireKept[pi][mi] = AddMesh(w, m.Wire, m.WireM, p.Body);
                    if (m.Hull != null && !AddPoints(cloud, m.Hull, m.HullM, p.Body)) Skipped.Add(new[] { pi, mi });
                }
                if (w.Meshes.Count > 0 || w.Engines.Count > 0)
                {
                    wire.Add(w);
                    WireParts.Add(pi);
                    WireEngines += w.Engines.Count;
                    maxStage = Math.Max(maxStage, p.Stage);
                }
                if (cloud.Count < 9) continue;  // three points at least
                var points = new List<double[]>(cloud.Count / 3);
                for (int i = 0; i < cloud.Count; i += 3)
                {
                    float x = cloud[i], z = cloud[i + 2];
                    minX = Math.Min(minX, x); maxX = Math.Max(maxX, x);
                    minZ = Math.Min(minZ, z); maxZ = Math.Max(maxZ, z);
                    points.Add(new double[] { x, cloud[i + 1], z });
                }
                clouds.Add(points);
                cloudParts.Add(pi);
            }
            TransformMs = clock.Elapsed.TotalMilliseconds;
            clock.Reset();
            clock.Start();
            // Look from the side where the vessel is widest, so side boosters stand beside the core instead of in front
            // of it: the root part's right axis, or its forward axis when that spread is larger.
            bool side = clouds.Count > 0 && maxZ - minZ > maxX - minX + 0.01f;
            for (int i = 0; i < clouds.Count; ++i)
            {
                var points = new List<double[]>(clouds[i].Count);
                double depth = 0;
                foreach (double[] v in clouds[i])
                {
                    points.Add(side ? new double[] { v[2], v[1] } : new double[] { v[0], v[1] });
                    depth += side ? -v[0] : v[2];
                }
                var shape = new VesselPartShape { Depth = depth / points.Count, Hull = VesselViewFormat.ConvexHull(points) };
                if (shape.Hull.Count < 3) continue;
                Shapes.Add(shape);
                ShapeParts.Add(cloudParts[i]);
            }
            HullMs = clock.Elapsed.TotalMilliseconds;
            clock.Reset();
            clock.Start();
            WireText = VesselWireFormat.Wire(0, VesselWireFormat.Stages(stageCount, maxStage), wire, VesselWireFormat.PartEdgeBudget,
                                             VesselWireFormat.VesselEdgeBudget);
            WireMs = clock.Elapsed.TotalMilliseconds;
        }

        /// <summary>Unity's Matrix4x4.MultiplyPoint3x4 in single precision, so the text is the one the main thread made.</summary>
        private static void Transform(float[] m, float x, float y, float z, out float ox, out float oy, out float oz)
        {
            ox = m[0] * x + m[1] * y + m[2] * z + m[3];
            oy = m[4] * x + m[5] * y + m[6] * z + m[7];
            oz = m[8] * x + m[9] * y + m[10] * z + m[11];
        }

        /// <summary>Adds the mesh's points and triangles (or box lines) to the part's wireframe; false when it reaches
        /// outside the part's colliders (or has no points).</summary>
        private static bool AddMesh(WirePart w, MeshArrays mesh, float[] m, float[] body)
        {
            int n = mesh.VertexCount;
            if (n == 0) return false;
            var cloud = new float[3 * n];
            float[] v = mesh.Xyz;
            for (int i = 0; i < 3 * n; i += 3) Transform(m, v[i], v[i + 1], v[i + 2], out cloud[i], out cloud[i + 1], out cloud[i + 2]);
            if (body != null && !Within(cloud, cloud.Length, body)) return false;
            var wm = new WireMesh();
            wm.Vertices.Capacity = n;
            for (int i = 0; i < 3 * n; i += 3) wm.Vertices.Add(new double[] { cloud[i], cloud[i + 1], cloud[i + 2] });
            if (mesh.Triangles != null) wm.Triangles.AddRange(mesh.Triangles);
            else wm.Lines.AddRange(BoxLines);
            w.Meshes.Add(wm);
            return true;
        }

        /// <summary>The outline's points of one mesh (every vertex up to VerticesPerMesh, evenly strided; the corners of
        /// an unreadable one) in the root frame; false (and nothing added) when they reach outside the part's colliders.</summary>
        private static bool AddPoints(List<float> points, MeshArrays mesh, float[] m, float[] body)
        {
            int n = mesh.VertexCount, stride = mesh.Triangles != null ? Math.Max(1, n / VerticesPerMesh) : 1;
            var cloud = new float[3 * ((n + stride - 1) / stride)];
            int count = 0;
            float[] v = mesh.Xyz;
            for (int i = 0; i < n; i += stride, count += 3)
                Transform(m, v[3 * i], v[3 * i + 1], v[3 * i + 2], out cloud[count], out cloud[count + 1], out cloud[count + 2]);
            if (body != null && !Within(cloud, count, body)) return false;
            for (int i = 0; i < count; ++i) points.Add(cloud[i]);
            return true;
        }

        /// <summary>True when every point lies inside the (already grown) box lo..hi.</summary>
        private static bool Within(float[] cloud, int count, float[] box)
        {
            for (int i = 0; i + 2 < count; i += 3)
                if (cloud[i] < box[0] || cloud[i] > box[3] || cloud[i + 1] < box[1] || cloud[i + 1] > box[4] ||
                    cloud[i + 2] < box[2] || cloud[i + 2] > box[5]) return false;
            return true;
        }
    }
}
