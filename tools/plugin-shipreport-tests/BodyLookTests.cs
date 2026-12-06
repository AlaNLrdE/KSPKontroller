// The body looks' detail format v2 (KSPSerialIO.Hmi BodyLookFormat) against hmi-cpp/tests/data/body_look_detail_v2.txt,
// the fixture the Pi's PNG decoder and parser (hmi-cpp/tests/test_core.cpp) read too. Synthetic pixels only: game
// textures are never committed.
using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>An 8 x 4 RGBA map: a colour ramp, the left half "ocean" (alpha 255), the right half land (alpha 0).</summary>
    public static byte[] SampleLookRgba()
    {
        const int w = 8, h = 4;
        var rgba = new byte[w * h * 4];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                int i = (y * w + x) * 4;
                rgba[i] = (byte)(x * 30);
                rgba[i + 1] = (byte)(y * 60 + 10);
                rgba[i + 2] = (byte)(200 - x * 20);
                rgba[i + 3] = (byte)(x < 4 ? 255 : 0);
            }
        return rgba;
    }

    public static string SampleLookFixture()
    {
        byte[] png = BodyLookFormat.Png(8, 4, SampleLookRgba(), true, false);
        string hash = BodyLookFormat.Hash(png).ToString("x8");
        var list = BodyLookFormat.DetailList(new List<BodyLookFormat.Detail>
        {
            new BodyLookFormat.Detail { Name = "The Mun", Width = 8, Height = 4, Hash = hash, Bytes = png.Length },
        });
        return list + "\n" + BodyLookFormat.Part(hash, png.Length, 0, png, png.Length);
    }

    /// <summary>The PNG's pixels as RGBA (filters undone), with DeflateStream: checks the compressed encoding too.</summary>
    private static byte[] DecodePng(byte[] png, out int w, out int h, out int channels)
    {
        BodyLookFormat.PngSize(png, out w, out h);
        channels = png[25] == 6 ? 4 : 3;
        var idat = new MemoryStream();
        for (int at = 8; at + 12 <= png.Length;)
        {
            int n = png[at] << 24 | png[at + 1] << 16 | png[at + 2] << 8 | png[at + 3];
            string type = System.Text.Encoding.ASCII.GetString(png, at + 4, 4);
            if (type == "IDAT") idat.Write(png, at + 8, n);
            at += 12 + n;
        }
        byte[] z = idat.ToArray();
        var raw = new MemoryStream();
        using (var d = new DeflateStream(new MemoryStream(z, 2, z.Length - 6), CompressionMode.Decompress)) d.CopyTo(raw);
        byte[] r = raw.ToArray();
        int stride = w * channels + 1;
        var rgba = new byte[w * h * 4];
        for (int y = 0; y < h; ++y)
        {
            Check(r[y * stride] == 1, "PNG rows use the Sub filter");
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 4; ++c)
                {
                    int i = (y * w + x) * 4 + c;
                    if (c >= channels) { rgba[i] = 255; continue; }
                    rgba[i] = (byte)(r[y * stride + 1 + x * channels + c] + (x > 0 ? rgba[i - 4] : 0));
                }
        }
        return rgba;
    }

    /// <summary>An 8 x 4 relief of "The Mun": a ramp from -1000 m to +2500 m (synthetic).</summary>
    public static string SampleRelief()
    {
        var heights = new short[32];
        for (int i = 0; i < 32; ++i) heights[i] = (short)(i * 113 - 1000);
        return BodyLookFormat.Relief("The Mun", 8, 4, "1a2b3c4d", false, heights);
    }

    private static void BodyLooks(string root)
    {
        string reliefFile = Path.Combine(root, "hmi-cpp", "tests", "data", "body_relief_v1.txt");
        if (Environment.GetEnvironmentVariable("KSPHMI_WRITE_FIXTURES") == "1") File.WriteAllText(reliefFile, SampleRelief() + "\n");
        Check(SampleRelief() == File.ReadAllText(reliefFile).Replace("\r\n", "\n").TrimEnd('\n'),
              "relief differs from body_relief_v1.txt:\n" + SampleRelief());
        double lat, lon;
        BodyLookFormat.ReliefCell(512, 256, 0, 0, out lat, out lon);
        Check(Math.Abs(lat - 89.6484375) < 1e-9 && Math.Abs(lon + 179.6484375) < 1e-9, "relief cell 0 is north-west");
        BodyLookFormat.ReliefCell(512, 256, 511, 255, out lat, out lon);
        Check(Math.Abs(lat + 89.6484375) < 1e-9 && Math.Abs(lon - 179.6484375) < 1e-9, "relief's last cell is south-east");

        string data = Path.Combine(root, "hmi-cpp", "tests", "data", "body_look_detail_v2.txt");
        if (Environment.GetEnvironmentVariable("KSPHMI_WRITE_FIXTURES") == "1") File.WriteAllText(data, SampleLookFixture() + "\n");
        string fixture = File.ReadAllText(data).Replace("\r\n", "\n").TrimEnd('\n');
        Check(SampleLookFixture() == fixture, "body look detail differs from body_look_detail_v2.txt:\n" + SampleLookFixture());

        byte[] rgba = SampleLookRgba();
        foreach (bool compress in new[] { false, true })
        {
            int w, h, channels;
            byte[] back = DecodePng(BodyLookFormat.Png(8, 4, rgba, true, compress), out w, out h, out channels);
            Check(w == 8 && h == 4 && channels == 4, "PNG size and RGBA");
            Check(Convert.ToBase64String(back) == Convert.ToBase64String(rgba), "PNG pixels round-trip (compress " + compress + ")");
            back = DecodePng(BodyLookFormat.Png(8, 4, rgba, false, compress), out w, out h, out channels);
            Check(channels == 3 && back[4] == rgba[4] && back[7] == 255, "RGB PNG drops alpha");
        }
        Check(BodyLookFormat.AlphaIsMask(rgba), "half ocean is a mask");
        var opaque = (byte[])rgba.Clone();
        for (int i = 3; i < opaque.Length; i += 4) opaque[i] = 255;
        Check(!BodyLookFormat.AlphaIsMask(opaque), "all opaque is no mask");

        byte[] small = BodyLookFormat.Downsample(rgba, 8, 4, 4, 2);
        Check(small.Length == 4 * 2 * 3 && small[0] == 15 && small[1] == 40 && small[2] == 190, "downsample averages 2 x 2 boxes");
        Check(BodyLookFormat.DetailWidth(8192) == 2048 && BodyLookFormat.DetailWidth(1500) == 1024 &&
              BodyLookFormat.DetailWidth(256) == 256 && BodyLookFormat.DetailWidth(10) == 64, "detail width");

        string hash;
        string file = BodyLookFormat.DetailFile("looks", "The Mun", "0a1b2c3d");
        Check(BodyLookFormat.ParseDetailFile(file, out hash) == "The Mun" && hash == "0a1b2c3d", "detail file name");
        Check(BodyLookFormat.ParseDetailFile("looks/Kerbin.rgb", out hash) == null, "a v1 file is no detail file");
        Check(BodyLookFormat.DetailList(new List<BodyLookFormat.Detail>()) == "v2", "empty detail list");
        Check(BodyLookFormat.ParseDetailFile(BodyLookFormat.DetailFile("looks", "Kerbin" + BodyLookFormat.NormalSuffix, "0a1b2c3d"), out hash) ==
              "Kerbin#normal", "normal look file name");
        BodyLookProperties();
        GeographicNormals();
        BodyLookRetries();
    }

    /// <summary>When a body is captured again and when its on-demand loader is asked (0.19.38.0, the Mun on 2026-12-05).</summary>
    private static void BodyLookRetries()
    {
        // Flat captures are placeholders; a real (synthetic) map is not; a flat normal map is never checked here.
        var white = new byte[64 * 32 * 4];
        for (int i = 0; i < white.Length; ++i) white[i] = 255;
        Check(BodyLookRetry.IsPlaceholderPixels(white, 64, 32), "white.dds blitted full size is a placeholder");
        var grey = new byte[64 * 32 * 4];
        for (int i = 0; i < grey.Length; ++i) grey[i] = (byte)(128 + i % 3);  // within FlatRange
        Check(BodyLookRetry.IsPlaceholderPixels(grey, 64, 32), "a near-uniform grey is a placeholder");
        Check(!BodyLookRetry.IsPlaceholderPixels(SampleLookRgba(), 8, 4), "a colour ramp is a real map");
        var crater = (byte[])grey.Clone();
        int k = (16 * 64 + 40) * 4;  // one sampled texel darker: a real Mun-like map
        crater[k] = crater[k + 1] = crater[k + 2] = 60;
        Check(!BodyLookRetry.IsPlaceholderPixels(crater, 64, 32), "one dark crater makes the map real");
        Check(BodyLookRetry.IsPlaceholderPixels(null, 0, 0) && BodyLookRetry.IsPlaceholderPixels(new byte[4], 2, 2),
              "missing or short pixels are a placeholder");

        Check(BodyLookRetry.Delay(1) == 5 && BodyLookRetry.Delay(2) == 10 && BodyLookRetry.Delay(3) == 20 &&
              BodyLookRetry.Delay(9) == 120 && BodyLookRetry.Delay(100) == 120, "back-off 5, 10, 20 ... 120 s");

        var r = new BodyLookRetry();
        Check(r.Due("Mun", "7:4x4", 0), "a body never read is due");
        r.Started("Mun", "9:2048x1024");
        Check(!r.Due("Mun", "9:2048x1024", 1), "the same texture is not read twice");
        Check(r.Due("Mun", "11:2048x1024", 1), "a new texture instance is read");
        Check(r.WasPlaceholder("Mun", 10) == 5 && r.IsPlaceholder("Mun"), "a flat capture waits 5 s");
        Check(!r.Due("Mun", "9:2048x1024", 14) && r.Due("Mun", "9:2048x1024", 15), "the flat capture is retried after its back-off");
        Check(r.WasPlaceholder("Mun", 15) == 10 && !r.Due("Mun", "9:2048x1024", 20), "the second flat capture waits 10 s");
        r.Hurry(21);
        Check(r.Due("Mun", "9:2048x1024", 21), "an SOI change makes the retry due at once");
        r.WasCaptured("Mun");
        Check(!r.IsPlaceholder("Mun") && !r.Due("Mun", "9:2048x1024", 500), "a real capture is kept until its texture changes");
        r.Forget();
        Check(r.Due("Mun", "9:2048x1024", 501), "the periodic pass reads every texture again");

        // Forced on-demand loads: only near the vessel, without any look, while the colour map is a placeholder.
        var f = new BodyLookRetry();
        Check(!f.ForceLoadDue("Mun", false, false, true, 0), "a far body is never forced");
        Check(!f.ForceLoadDue("Mun", true, true, true, 0), "a body with a look (PluginData) is never forced");
        Check(!f.ForceLoadDue("Mun", true, false, false, 0), "a body whose map is loaded needs no force");
        Check(f.ForceLoadDue("Mun", true, false, true, 0), "the Mun near the vessel without a look is forced");
        f.ForceLoadTried("Mun", 0);
        Check(!f.ForceLoadDue("Minmus", true, false, true, 5), "one forced body per 10 s");
        Check(f.ForceLoadDue("Minmus", true, false, true, 10), "the next body after 10 s");
        Check(!f.ForceLoadDue("Mun", true, false, true, 20) && f.ForceLoadDue("Mun", true, false, true, 30), "the Mun again after 30 s");
        f.ForceLoadTried("Mun", 30);
        f.ForceLoadTried("Mun", 100);
        f.Hurry(200);
        Check(f.ForcedTries("Mun") == 3 && !f.ForceLoadDue("Mun", true, false, true, 300), "at most three tries per body");

        var near = BodyLookRetry.NearBodies("Kerbin", "Sun", new[] { "Mun", "Minmus" }, "Mun", "Sun");
        Check(string.Join(",", near.ToArray()) == "Kerbin,Mun,Minmus", "near Kerbin: Kerbin, the target Mun, Minmus; never the Sun");
        near = BodyLookRetry.NearBodies("Mun", "Kerbin", new string[0], null, "Sun");
        Check(string.Join(",", near.ToArray()) == "Mun,Kerbin", "near the Mun: the Mun, then Kerbin");
    }

    /// <summary>Which texture is the colour map (0.19.22.0): the live game's materials of 2026-12-04, as KSP.log lists them.</summary>
    private static void BodyLookProperties()
    {
        string placeholder;
        // Parallax Continued's Custom/ParallaxScaled: _MainTex a 4 x 4 white placeholder, the map in _ColorMap.
        var names = new[] { "_MainTex", "_ColorMap", "_BumpMap", "_HeightMap", "_AtmosphereRimMap" };
        Check(BodyLookFormat.ChooseColour(names, new[] { 4, 4096, 4096, 4096, 256 }, new[] { 4, 2048, 2048, 2048, 1 }, out placeholder) ==
              "_ColorMap", "Parallax: _ColorMap, not the _MainTex placeholder");
        Check(BodyLookFormat.ChooseNormal(names, new[] { 4, 4096, 4096, 4096, 256 }, new[] { 4, 2048, 2048, 2048, 1 }) == "_BumpMap",
              "Parallax: _BumpMap is the normal map");
        // Not yet loaded (ScaledSpaceOnDemand): both placeholders, nothing to read yet, the placeholder named.
        Check(BodyLookFormat.ChooseColour(names, new[] { 4, 4, 4, 4, 4 }, new[] { 4, 4, 4, 4, 4 }, out placeholder) == null &&
              placeholder == "_ColorMap", "placeholders only: no colour map yet");
        Check(BodyLookFormat.ChooseNormal(names, new[] { 4, 4, 4, 4, 4 }, new[] { 4, 4, 4, 4, 4 }) == null, "placeholder normal map");
        // Kopernicus / OPM: a plain _MainTex.
        Check(BodyLookFormat.ChooseColour(new[] { "_MainTex", "_BumpMap" }, new[] { 1024, 1024 }, new[] { 512, 512 }, out placeholder) ==
              "_MainTex", "OPM: _MainTex");
        // Jool's gas giant shader: a swirl control texture is no colour map (it was read as rainbow stripes).
        Check(BodyLookFormat.ChooseColour(new[] { "_SwirlRotationControlTexture", "_NoiseTex" }, new[] { 8192, 512 }, new[] { 4096, 512 },
                                          out placeholder) == null, "Jool: no colour map in the swirl control texture");
        Check(BodyLookFormat.ChooseColour(new[] { "_PlanetTexture", "_RimTex" }, new[] { 2048, 2048 }, new[] { 1024, 1024 }, out placeholder) ==
              "_PlanetTexture", "an unnamed wide texture");
        Check(BodyLookFormat.NormalWidth(4096) == 1024 && BodyLookFormat.NormalWidth(512) == 512, "normal look width");
    }

    /// <summary>Tangent-space texels to geographic normals: Unity's UnpackScaleNormalRGorAG and the mesh's frame.</summary>
    private static void GeographicNormals()
    {
        Func<byte[], int, double> c = (o, k) => (o[k] - 127.5) / 127.5;
        // A slope facing +u (x = +0.6) on a mesh whose tangent points west (KSP's layout: u grows westwards) and binormal
        // north: the normal leans west. Plain RGB map (alpha 255).
        byte[] rgb = { (byte)Math.Round((0.6 + 1) / 2 * 255), 128, 204, 255 };
        byte[] o1 = BodyLookFormat.GeographicNormals(rgb, -1, 0, 0, 1, 1);
        Check(c(o1, 0) < -0.55 && Math.Abs(c(o1, 1)) < 0.02 && c(o1, 2) > 0.75 && o1[3] == 255, "+u leans west: " + c(o1, 0) + "," + c(o1, 2));
        // The same texel packed DXT5nm (x in alpha, red 255) decodes the same.
        byte[] nm = { 255, 128, 0, rgb[0] };
        byte[] o2 = BodyLookFormat.GeographicNormals(nm, -1, 0, 0, 1, 1);
        Check(Math.Abs(o2[0] - o1[0]) <= 1 && Math.Abs(o2[2] - o1[2]) <= 1, "DXT5nm = RGB");
        // +v (y = +0.5) is north; scale 0 flattens everything.
        byte[] o3 = BodyLookFormat.GeographicNormals(new byte[] { 128, (byte)Math.Round(0.75 * 255), 220, 255 }, -1, 0, 0, 1, 1);
        Check(c(o3, 1) > 0.45 && Math.Abs(c(o3, 0)) < 0.02, "+v leans north");
        byte[] o4 = BodyLookFormat.GeographicNormals(rgb, -1, 0, 0, 1, 0);
        Check(o4[0] == 128 && o4[1] == 128 && o4[2] == 255, "bump scale 0 is flat");
        // A mirrored binormal (tangent.w = -1) turns north into south.
        byte[] o5 = BodyLookFormat.GeographicNormals(new byte[] { 128, (byte)Math.Round(0.75 * 255), 220, 255 }, -1, 0, 0, -1, 1);
        Check(c(o5, 1) < -0.45, "binormal sign");
    }
}
