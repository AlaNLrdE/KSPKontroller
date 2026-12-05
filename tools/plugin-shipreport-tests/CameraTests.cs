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

        byte[] frame = CameraFormat.Frame("x", 1, 2, 2, false, 0.5, 3, px);
        string head = Encoding.UTF8.GetString(frame, 7, frame.Length - 7 - px.Length);
        Check(frame[2] == 'F' && head == "v1 frame id=x seq=1 w=2 h=2 fmt=rgb565 render=0.50 age=3 bytes=8\n", "frame message: " + head);
    }
}
