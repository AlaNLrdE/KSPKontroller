// The VESSEL panel's off-thread build (KSPSerialIO.Hmi VesselViewBuild, 0.19.32.0) and the re-measure signature
// (VesselSignature): the pool-thread build gives the wireframe text the Unity-thread code of 0.19.30.0 gave for the same
// meshes and matrices, drops outliers the same way, and the signature skips a rebuild only for an unchanged pose.
using System;
using System.Collections.Generic;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>Unity's MultiplyPoint3x4 in single precision (what 0.19.30.0's AddMesh did on Unity's thread).</summary>
    private static double[] Unity3x4(float[] m, double[] v)
    {
        float x = (float)v[0], y = (float)v[1], z = (float)v[2];
        return new double[] { m[0] * x + m[1] * y + m[2] * z + m[3], m[4] * x + m[5] * y + m[6] * z + m[7],
                              m[8] * x + m[9] * y + m[10] * z + m[11] };
    }

    private static MeshArrays ToArrays(WireMesh m)
    {
        var a = new MeshArrays { Xyz = new float[3 * m.Vertices.Count], Triangles = m.Triangles.ToArray() };
        for (int i = 0; i < m.Vertices.Count; ++i)
            for (int k = 0; k < 3; ++k) a.Xyz[3 * i + k] = (float)m.Vertices[i][k];
        return a;
    }

    /// <summary>A snapshot of `parts` (each mesh shifted and slightly turned by its own matrix) and the WireParts
    /// 0.19.30.0 built from the same data on Unity's thread.</summary>
    private static List<PartSnap> Snapshot(List<WirePart> parts, List<WirePart> expected)
    {
        var snaps = new List<PartSnap>();
        for (int p = 0; p < parts.Count; ++p)
        {
            var snap = new PartSnap { Stage = parts[p].Stage, Root = parts[p].Root };
            snap.Engines.AddRange(parts[p].Engines);
            var old = new WirePart { Stage = parts[p].Stage, Root = parts[p].Root };
            old.Engines.AddRange(parts[p].Engines);
            foreach (WireMesh mesh in parts[p].Meshes)
            {
                double a = 0.01 * p;
                float c = (float)Math.Cos(a), s = (float)Math.Sin(a);
                var m = new[] { c, 0, s, 0.003f * p, 0, 1, 0, -0.25f, -s, 0, c, 0.5f };
                snap.Meshes.Add(new MeshSnap { Wire = ToArrays(mesh), WireM = m, Hull = ToArrays(mesh), HullM = m });
                var moved = new WireMesh();
                foreach (double[] v in mesh.Vertices) moved.Vertices.Add(Unity3x4(m, v));
                moved.Triangles.AddRange(mesh.Triangles);
                old.Meshes.Add(moved);
            }
            snaps.Add(snap);
            expected.Add(old);
        }
        return snaps;
    }

    private static void VesselViewBuilds()
    {
        foreach (List<WirePart> vessel in new[] { WireRocket(), HeavyVessel(12) })
        {
            var expected = new List<WirePart>();
            List<PartSnap> snaps = Snapshot(vessel, expected);
            var build = new VesselViewBuild(snaps, 6);
            build.Queue();  // a pool thread, as in the game
            var clock = System.Diagnostics.Stopwatch.StartNew();
            while (!build.Done && clock.ElapsedMilliseconds < 20000) System.Threading.Thread.Sleep(1);
            int maxStage = 0;
            foreach (WirePart w in expected) maxStage = Math.Max(maxStage, w.Stage);
            string old = VesselWireReference.Wire(0, VesselWireFormat.Stages(6, maxStage), expected, VesselWireFormat.PartEdgeBudget,
                                                  VesselWireFormat.VesselEdgeBudget);
            Check(build.Done && build.Error == null, "threaded vessel view build finishes: " + build.Error);
            Check(build.WireText == old, "threaded wire build = 0.19.30.0's Unity-thread text (" + vessel.Count + " parts)");
            Check(build.WireParts.Count == vessel.Count && build.Shapes.Count == vessel.Count && build.Skipped.Count == 0,
                  "every part in the wireframe and the outline");
        }

        // Outliers: a mesh reaching far outside its part's collider box leaves both views (and the 3D model), the part
        // keeps its other mesh; a part without meshes or engines leaves the wireframe.
        var tank = new PartSnap { Stage = 1, Root = true, Body = new[] { -2f, -2f, -2f, 2f, 2f, 2f } };
        var identity = new[] { 1f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
        MeshArrays can = ToArrays(Lathe(0, 0, 12, true, 1, 9.4, 1, 10.4));
        MeshArrays plume = ToArrays(Lathe(0, 0, 12, false, 1, 9.4, 3, -20));
        tank.Meshes.Add(new MeshSnap { Wire = can, WireM = identity, Hull = can, HullM = identity });
        tank.Meshes.Add(new MeshSnap { Wire = plume, WireM = identity, Hull = plume, HullM = identity });
        var empty = new PartSnap { Stage = 0 };
        var box = new MeshArrays { Xyz = new float[] { 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1, 1, 1, 1 } };
        var unreadable = new PartSnap { Stage = 0 };
        unreadable.Meshes.Add(new MeshSnap { Wire = box, WireM = identity });  // bounds only, TransparentFX: no outline
        var b2 = new VesselViewBuild(new List<PartSnap> { tank, empty, unreadable }, 2);
        b2.Run();
        Check(b2.Error == null && b2.WireKept[0][0] && !b2.WireKept[0][1] && b2.Skipped.Count == 1 && b2.Skipped[0][0] == 0 &&
              b2.Skipped[0][1] == 1, "outlier mesh dropped from both views and reported");
        Check(b2.WireParts.Count == 2 && b2.WireParts[0] == 0 && b2.WireParts[1] == 2 && b2.ShapeParts.Count == 1,
              "empty part left out; an unreadable mesh draws its box");
        Check(b2.WireText.Contains("\ne=0:1,2:3,4:5,6:7,0:2,1:3,4:6,5:7,0:4,1:5,2:6,3:7\n"), "an unreadable mesh's twelve box edges");

        // The re-measure signature: a pose within 2 cm (joint flex) is unchanged, a moved mesh or a rotation over 0.01,
        // another mesh or vertex count is a change.
        Func<float, float, int, VesselSignature> sig = (dy, turn, mesh) =>
        {
            var s = new VesselSignature();
            s.Ints.AddRange(new[] { 1234, 2, 1, 1, mesh, 580 });
            s.Pose(1, turn, 0, 0.5f, -turn, 1, 0, 3 + dy, 0, 0, 1, 0);
            s.Point(0, -1.4f, 0);
            return s;
        };
        VesselSignature baseline = sig(0, 0, 77);
        Check(sig(0.015f, 0.004f, 77).Same(baseline), "signature: joint flex is no change");
        Check(!sig(0.3f, 0, 77).Same(baseline) && !sig(0, 0.02f, 77).Same(baseline) && !sig(0, 0, 78).Same(baseline),
              "signature: a moved or turned mesh, another mesh");
        VesselSignature longer = sig(0, 0, 77);
        longer.Point(0, 0, 0);
        Check(!longer.Same(baseline) && !baseline.Same(null) && !sig(float.NaN, 0, 77).Same(baseline), "signature: other renderers, none, NaN");
    }
}
