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
    }
}
