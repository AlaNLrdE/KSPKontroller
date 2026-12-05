// The camera channel format v1 (KSPSerialIO.Hmi CameraFormat) against hmi-cpp/tests/data/camera_stream_v1.txt, the
// fixture the Pi's parser (hmi-cpp/tests/test_core.cpp) and kspsim's camera server (tools/kspsim/test_kspsim.py) read
// too. KSPHMI_WRITE_FIXTURES=1 rewrites it after a deliberate format change.
using System;
using System.IO;
using System.IO.Compression;
using System.Text;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>The colour bar of the fixture's frame, top row first: red, green, blue, yellow / white, grey, black, cyan.</summary>
    public static readonly byte[][] ColourBar =
    {
        new byte[] { 255, 0, 0 }, new byte[] { 0, 255, 0 }, new byte[] { 0, 0, 255 }, new byte[] { 255, 255, 0 },
        new byte[] { 255, 255, 255 }, new byte[] { 128, 128, 128 }, new byte[] { 0, 0, 0 }, new byte[] { 0, 255, 255 },
    };

    /// <summary>The colour bar as Unity reads it back (bottom row first), 4 bytes per pixel, RGBA or BGRA.</summary>
    private static byte[] ReadBack(bool bgra)
    {
        var px = new byte[4 * 2 * 4];
        for (int i = 0; i < 8; ++i)
        {
            int row = i / 4, col = i % 4, at = ((1 - row) * 4 + col) * 4;  // bottom row first
            byte[] c = ColourBar[i];
            px[at] = bgra ? c[2] : c[0];
            px[at + 1] = c[1];
            px[at + 2] = bgra ? c[0] : c[2];
            px[at + 3] = 255;
        }
        return px;
    }

    /// <summary>The fixture: the sample list, one frame header, its pixels in hex (the colour bar through Rgb565) and
    /// one status line. The HMI decodes the hex and checks every colour.</summary>
    public static string SampleCameraStream()
    {
        byte[] px = CameraFormat.Rgb565(ReadBack(false), 4, 2);
        return CameraFormat.List("Kerbal X", CameraFormat.Sample()) +
               CameraFormat.FrameHeader("4100200300:dock:0", 7, 4, 2, false, 1.25, 12, 16) + "\n" +
               "hex " + BitConverter.ToString(px).Replace("-", "").ToLowerInvariant() + "\n" +
               CameraFormat.Status("paused", "not in flight") + "\n";
    }

    private static void Cameras(string root)
    {
        string path = Path.Combine(root, "hmi-cpp", "tests", "data", "camera_stream_v1.txt");
        string text = SampleCameraStream();
        if (Environment.GetEnvironmentVariable("KSPHMI_WRITE_FIXTURES") == "1") File.WriteAllText(path, text);
        Check(File.ReadAllText(path).Replace("\r\n", "\n") == text, "camera stream differs from camera_stream_v1.txt:\n" + text);

        // Requests: clamped to the channel's limits, even sizes, unknown keys ignored, other lines refused.
        CameraFormat.Request r = CameraFormat.ParseRequest("v1 want id=4100200300%3Adock%3A0 fps=60 w=5000 h=7 z=0 extra=1");
        Check(r != null && !r.Stop && r.Id == "4100200300:dock:0" && r.Fps == CameraFormat.MaxFps &&
              r.Width == CameraFormat.MaxWidth && r.Height == CameraFormat.MinHeight && !r.Zlib, "want request clamped");
        r = CameraFormat.ParseRequest("v1 want id=a fps=8 w=641 h=361");
        Check(r != null && r.Width == 640 && r.Height == 360 && r.Zlib && r.Fps == 8, "even sizes, zlib by default");
        Check(CameraFormat.ParseRequest("v1 stop").Stop, "stop request");
        Check(CameraFormat.ParseRequest("v2 want id=a") == null && CameraFormat.ParseRequest("hello") == null &&
              CameraFormat.ParseRequest(null) == null, "foreign lines refused");

        // Framing: "KC", type, little-endian length.
        byte[] m = CameraFormat.Message('S', "abc");
        Check(m.Length == 10 && m[0] == 'K' && m[1] == 'C' && m[2] == 'S' && m[3] == 3 && m[4] == 0 && m[7] == 'a',
              "message framing");

        // RGB565: Unity's bottom row first becomes the top row; red, green, blue, white.
        byte[] rgba =
        {
            255, 0, 0, 255, 0, 255, 0, 255,      // bottom row: red, green
            0, 0, 255, 255, 255, 255, 255, 255,  // top row: blue, white
        };
        byte[] px = CameraFormat.Rgb565(rgba, 2, 2);
        Check(px.Length == 8 && px[0] == 0x1f && px[1] == 0x00 && px[2] == 0xff && px[3] == 0xff &&
              px[4] == 0x00 && px[5] == 0xf8 && px[6] == 0xe0 && px[7] == 0x07, "RGB565 top row first, little-endian");

        // The colour bar: BGRA read-backs give the same pixels as RGBA ones; red is in the top bits; the mean.
        byte[] bar = CameraFormat.Rgb565(ReadBack(false), 4, 2), barBgra = CameraFormat.Rgb565(ReadBack(true), 4, 2, true);
        Check(Convert.ToBase64String(bar) == Convert.ToBase64String(barBgra), "BGRA read-back = RGBA read-back");
        Check(bar[0] == 0x00 && bar[1] == 0xf8 && bar[2] == 0xe0 && bar[3] == 0x07 && bar[4] == 0x1f && bar[5] == 0x00 &&
              bar[6] == 0xe0 && bar[7] == 0xff && bar[8] == 0xff && bar[9] == 0xff && bar[12] == 0 && bar[13] == 0,
              "colour bar: red, green, blue, yellow, white, black");
        int[] mean = CameraFormat.MeanRgb(new byte[] { 0x1f, 0x00, 0x1f, 0x00 });
        Check(mean[0] == 0 && mean[1] == 0 && mean[2] == 255, "mean colour of a blue picture");

        // zlib: a valid stream (header, deflate, Adler-32) that inflates back.
        var data = new byte[200000];
        for (int i = 0; i < data.Length; ++i) data[i] = (byte)(i * 7 / 300);
        byte[] z = CameraFormat.Zlib(data);
        Check(z[0] == 0x78 && (z[0] * 256 + z[1]) % 31 == 0, "zlib header");
        var back = new MemoryStream();
        using (var d = new DeflateStream(new MemoryStream(z, 2, z.Length - 6), CompressionMode.Decompress)) d.CopyTo(back);
        Check(Convert.ToBase64String(back.ToArray()) == Convert.ToBase64String(data), "zlib round trip");
        uint adler = CameraFormat.Adler32(data);
        Check(z[z.Length - 4] == (byte)(adler >> 24) && z[z.Length - 1] == (byte)adler, "zlib Adler-32 trailer");
        Check(CameraFormat.Adler32(Encoding.ASCII.GetBytes("Wikipedia")) == 0x11E60398, "Adler-32 reference value");
        Check(z.Length < data.Length / 4, "zlib compresses (" + z.Length + " bytes)");

        // The managed encoder (0.19.32.0): edge sizes, incompressible data within MaxZlib, and a 960 x 540 picture
        // (sky gradient, noisy ground, a dark vessel) against .NET's own deflate, with times.
        var rng = new Random(7);
        foreach (int size in new[] { 0, 1, 3, 4, 5, 259, 70000 })
        {
            var d = new byte[size];
            rng.NextBytes(d);
            Check(Inflate(CameraFormat.Zlib(d)) == Convert.ToBase64String(d) && CameraFormat.Zlib(d).Length <= CameraFormat.MaxZlib(size),
                  "zlib round trip of " + size + " random bytes");
        }
        var run = new byte[100000];
        Check(Inflate(CameraFormat.Zlib(run)) == Convert.ToBase64String(run) && CameraFormat.Zlib(run).Length < 1000, "zlib: a long run");
        const int W = 960, H = 540;
        var rgbaFrame = new byte[W * H * 4];
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
            {
                int at = (y * W + x) * 4, noise = y < H / 2 ? rng.Next(24) : 0;
                bool vessel = Math.Abs(x - W / 2) < 60 && y > 150 && y < 470;
                rgbaFrame[at] = (byte)(vessel ? 40 : y < H / 2 ? 60 + noise + x / 40 : 90 + y / 6);
                rgbaFrame[at + 1] = (byte)(vessel ? 42 : y < H / 2 ? 80 + noise : 140 + y / 8);
                rgbaFrame[at + 2] = (byte)(vessel ? 45 : y < H / 2 ? 50 + noise / 2 : 220 - y / 10);
                rgbaFrame[at + 3] = 255;
            }
        var pooled565 = new byte[W * H * 2];
        var pooledZ = new byte[CameraFormat.MaxZlib(pooled565.Length)];
        var watch = System.Diagnostics.Stopwatch.StartNew();
        CameraFormat.Rgb565(rgbaFrame, W, H, false, pooled565);
        double ms565 = watch.Elapsed.TotalMilliseconds;
        watch.Restart();
        int zn = CameraFormat.Zlib(pooled565, pooled565.Length, pooledZ);
        double msZ = watch.Elapsed.TotalMilliseconds;
        var pooledZ4 = new byte[CameraFormat.MaxZlib(pooled565.Length)];
        CameraFormat.Zlib(pooled565, pooled565.Length, pooledZ4, 4);  // warm the pool threads
        watch.Restart();
        int zn4 = CameraFormat.Zlib(pooled565, pooled565.Length, pooledZ4, 4);
        double msZ4 = watch.Elapsed.TotalMilliseconds;
        var ours4 = new byte[zn4];
        Buffer.BlockCopy(pooledZ4, 0, ours4, 0, zn4);
        Check(Inflate(ours4) == Convert.ToBase64String(pooled565), "zlib round trip of a frame in 4 parallel strips");
        var strips = new byte[200001];
        rng.NextBytes(strips);
        Check(Inflate(CameraFormat.Zlib(strips)) == Convert.ToBase64String(strips), "zlib: odd size");
        var stripsZ = new byte[CameraFormat.MaxZlib(strips.Length)];
        int stripsN = CameraFormat.Zlib(strips, strips.Length, stripsZ, 8);
        var stripsOut = new byte[stripsN];
        Buffer.BlockCopy(stripsZ, 0, stripsOut, 0, stripsN);
        Check(Inflate(stripsOut) == Convert.ToBase64String(strips), "zlib: 8 strips of random data");
        var ours = new byte[zn];
        Buffer.BlockCopy(pooledZ, 0, ours, 0, zn);
        Check(Inflate(ours) == Convert.ToBase64String(pooled565), "zlib round trip of a 960 x 540 frame");
        Check(Convert.ToBase64String(CameraFormat.Rgb565(rgbaFrame, W, H)) == Convert.ToBase64String(pooled565), "pooled RGB565 = RGB565");
        watch.Restart();
        var net = new MemoryStream();
        using (var d = new DeflateStream(net, CompressionLevel.Fastest, true)) d.Write(pooled565, 0, pooled565.Length);
        double msNet = watch.Elapsed.TotalMilliseconds;
        Check(zn < pooled565.Length / 2, "a camera frame compresses: " + zn);
        Console.WriteLine(string.Format(System.Globalization.CultureInfo.InvariantCulture,
            "camera encode 960x540: RGB565 {0:F1} ms, zlib {1:F1} ms -> {2} KB, 4 strips {5:F1} ms -> {6} KB (.NET DeflateStream fastest {3:F1} ms -> {4} KB) (.NET)",
            ms565, msZ, zn / 1024, msNet, net.Length / 1024, msZ4, zn4 / 1024));

        byte[] frame = CameraFormat.Frame("x", 1, 2, 2, false, 0.5, 3, px);
        string head = Encoding.UTF8.GetString(frame, 7, frame.Length - 7 - px.Length);
        Check(frame[2] == 'F' && head == "v1 frame id=x seq=1 w=2 h=2 fmt=rgb565 render=0.50 age=3 bytes=8\n", "frame message: " + head);
    }

    private static string Inflate(byte[] z)
    {
        if (z.Length < 6 || z[0] != 0x78 || (z[0] * 256 + z[1]) % 31 != 0) return "bad header";
        var back = new MemoryStream();
        using (var d = new DeflateStream(new MemoryStream(z, 2, z.Length - 6), CompressionMode.Decompress)) d.CopyTo(back);
        byte[] data = back.ToArray();
        uint adler = CameraFormat.Adler32(data);
        if (z[z.Length - 4] != (byte)(adler >> 24) || z[z.Length - 1] != (byte)adler) return "bad Adler-32";
        return Convert.ToBase64String(data);
    }
}
