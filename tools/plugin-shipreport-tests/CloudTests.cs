// The cloud layers' format v1 (KSPSerialIO.Hmi CloudFormat) against hmi-cpp/tests/data/body_clouds_v1.txt, the
// fixture hmi-cpp/tests/test_core.cpp parses too, and the frame / turn arithmetic against EVE's shader formulas.
// Synthetic numbers only: no game texture or game state is committed.
using System;
using System.Collections.Generic;
using System.IO;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>The geographic directions in a synthetic planet frame (the game measures them off the scaled body):
    /// longitude 0 along +x, longitude 90 along +z, north along +y (Unity's up, EVE's rotation axis).</summary>
    private static readonly double[] Lon0 = { 1, 0, 0 }, Lon90 = { 0, 0, 1 }, North = { 0, 1, 0 };

    /// <summary>Two layers of a synthetic "Kerbin": one turned 30 degrees about the axis and turning east at
    /// 2 pi / 120000 rad/s, one (tint above 1, as EVE's 512/256) at rest.</summary>
    public static string SampleClouds()
    {
        double half = 15 * Math.PI / 180;  // EVE's mainRotationQ: 30 degrees about Unity's up (the planet's axis)
        double[] c0 = CloudFormat.Frame(0, Math.Sin(half), 0, Math.Cos(half), Lon0, Lon90, North);
        double[] c1 = CloudFormat.Frame(0, Math.Sin(half + Math.PI / 120000 * 60), 0, Math.Cos(half + Math.PI / 120000 * 60), Lon0, Lon90, North);
        double[] axis;
        double rate;
        CloudFormat.Spin(c0, c1, 60, out axis, out rate);
        for (int i = 0; i < 9; ++i) c0[i] = Math.Round(c0[i], 12);
        for (int i = 0; i < 3; ++i) axis[i] = Math.Round(axis[i], 12);
        rate = Math.Round(rate, 15);
        var layers = new List<CloudFormat.Layer>
        {
            new CloudFormat.Layer
            {
                Name = "Kerbin-base-layer", Body = "Kerbin", Detail = CloudFormat.DetailName("Kerbin", "Kerbin-base-layer"), Altitude = 2200,
                Tint = new[] { 2.0, 2.0, 2.0, 1.0 }, C = c0, Axis = axis, Rate = rate,
            },
            new CloudFormat.Layer
            {
                Name = "Kerbin top", Body = "Kerbin", Detail = CloudFormat.DetailName("Kerbin", "Kerbin top"), Altitude = 10000,
                Tint = new[] { 1.5625, 1.5625, 1.5625, 1.171875 },
            },
        };
        return CloudFormat.List(1000, layers);
    }

    private static void Clouds(string root)
    {
        string file = Path.Combine(root, "hmi-cpp", "tests", "data", "body_clouds_v1.txt");
        if (Environment.GetEnvironmentVariable("KSPHMI_WRITE_FIXTURES") == "1") File.WriteAllText(file, SampleClouds() + "\n");
        Check(SampleClouds() == File.ReadAllText(file).Replace("\r\n", "\n").TrimEnd('\n'), "clouds differ from body_clouds_v1.txt:\n" + SampleClouds());
        Check(CloudFormat.List(5, new List<CloudFormat.Layer>()) == "v1 clouds 5", "no EVE: the header alone");
        Check(CloudFormat.DetailName("Kerbin", "a") == "Kerbin#clouds:a", "cloud detail name");

        // EVE's sampling (GetEquirectangularUV): with no turn, the texture's u = 0.5 at +z of the planet's frame (here
        // longitude 90) and its v = 0 at +y (north).
        double[] still = CloudFormat.Frame(0, 0, 0, 1, Lon0, Lon90, North);
        double u, v;
        CloudFormat.Uv(still, new double[] { 0, 1, 0 }, out u, out v);  // geographic longitude 90 on the equator
        Check(Math.Abs(u - .5) < 1e-12 && Math.Abs(v - .5) < 1e-12, "u 0.5 at the planet's +z: " + u + " " + v);
        CloudFormat.Uv(still, new double[] { 0, 0, 1 }, out u, out v);
        Check(Math.Abs(v) < 1e-12, "v 0 at the north pole");
        CloudFormat.Uv(still, new double[] { 1, 0, 0 }, out u, out v);  // +x of the planet: atan2(1, 0) = 90 degrees
        Check(Math.Abs(u - .75) < 1e-12, "u 0.75 at the planet's +x: " + u);

        // mainRotationQ turns the layer: the shader samples its inverse, so a cloud at texture u drifts with the turn.
        double a = 10 * Math.PI / 180;
        double[] turned = CloudFormat.Frame(0, Math.Sin(a / 2), 0, Math.Cos(a / 2), Lon0, Lon90, North);
        double[] p = { 0, 1, 0 };
        CloudFormat.Uv(turned, p, out u, out v);
        Check(Math.Abs(u - (.5 - 10.0 / 360)) < 1e-12, "a turn of +10 degrees about up moves u by -10/360: " + u);

        // The turn recovered from two frames, then propagated (Rodrigues) gives the later frame back.
        double[] c0 = CloudFormat.Frame(.1, .3, -.2, Math.Sqrt(1 - .14), Lon0, Lon90, North);
        double[] step = CloudFormat.AxisAngle(new[] { 0.0, 0.6, 0.8 }, 0.25);
        double[] c1 = CloudFormat.Multiply(c0, step);
        double[] axis;
        double rate;
        CloudFormat.Spin(c0, c1, 100, out axis, out rate);
        Check(Math.Abs(rate - 0.0025) < 1e-12 && Math.Abs(axis[1] - .6) < 1e-12 && Math.Abs(axis[2] - .8) < 1e-12, "spin axis and rate");
        double[] again = CloudFormat.Multiply(c0, CloudFormat.AxisAngle(axis, rate * 100));
        for (int i = 0; i < 9; ++i) Check(Math.Abs(again[i] - c1[i]) < 1e-12, "propagated frame");
        CloudFormat.Spin(c0, c0, 60, out axis, out rate);
        Check(rate == 0 && axis[2] == 1, "no turn");

        byte[] rgba = { 10, 200, 30, 40, 0, 0, 255, 255 };
        CloudFormat.ApplyAlphaMask(rgba, new float[] { 0, 1, 0, 0 });
        Check(rgba[0] == 255 && rgba[3] == 200 && rgba[7] == 0, "alpha map: the masked channel is the cover, white");
    }
}
