using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The camera channel's wire format v1 (docs/hmi.rst "CAMERAS scene", docs/plugin.rst "Camera channel"): plain C#,
    /// no Unity, so tools/plugin-shipreport-tests checks it against hmi-cpp/tests/data/camera_stream_v1.txt, the
    /// fixture the HMI's parser and kspsim's camera server read too.
    ///
    /// TCP <see cref="Port"/>, one client at a time. Every message from the plugin is "KC", a type byte, a 4-byte
    /// little-endian payload length and the payload:
    ///   'L' the camera list (text): "v1 cameras=N vessel=NAME" then one "cam id=ID kind=K fov=DEG name=NAME part=TITLE"
    ///       per camera; sent on connect and whenever it changes.
    ///   'F' a frame: the text line "v1 frame id=ID seq=N w=W h=H fmt=rgb565|rgb565z render=MS age=MS bytes=N", '\n',
    ///       then N bytes: W x H RGB565 little-endian pixels, top row first (zlib-wrapped when fmt=rgb565z).
    ///   'S' a status line: "v1 status idle|streaming|paused reason=WHY".
    /// The HMI sends text lines: "v1 want id=ID fps=N w=W h=H z=0|1" (stream that camera) or "v1 stop".
    /// Names are percent-escaped like every HMI report (ShipReportFormat.Escape).
    /// </summary>
    public static class CameraFormat
    {
        public const int Port = 50004;
        public const int MinFps = 1, MaxFps = 15, DefaultFps = 8;
        public const int MinWidth = 64, MaxWidth = 960, MinHeight = 36, MaxHeight = 540;

        /// <summary>One camera of the active vessel.</summary>
        public class Entry
        {
            public string Id = "";    // stable while the vessel keeps the part: "<persistentId>:<kind>:<n>"
            public string Kind = "";  // rpm (JSIExternalCameraSelector), hullcam, dock (ModuleDockingNode), claw
            public string Name = "";  // what the HMI shows first ("ExtCam1", "Docking port", "Claw")
            public string Part = "";  // the part's title
            public float Fov = 60;    // vertical field of view, degrees
        }

        /// <summary>A request line from the HMI.</summary>
        public class Request
        {
            public bool Stop;
            public string Id = "";
            public int Fps = DefaultFps, Width = 640, Height = 360;
            public bool Zlib = true;
        }

        private static string N(double v, int decimals)
        {
            return ShipReportFormat.Number(v, decimals);
        }

        /// <summary>The list text ('L' payload).</summary>
        public static string List(string vessel, IList<Entry> cameras)
        {
            var sb = new StringBuilder();
            sb.Append("v1 cameras=").Append(cameras.Count.ToString(CultureInfo.InvariantCulture))
              .Append(" vessel=").Append(ShipReportFormat.Escape(vessel)).Append('\n');
            foreach (Entry c in cameras)
                sb.Append("cam id=").Append(ShipReportFormat.Escape(c.Id)).Append(" kind=").Append(c.Kind)
                  .Append(" fov=").Append(N(c.Fov, 1)).Append(" name=").Append(ShipReportFormat.Escape(c.Name))
                  .Append(" part=").Append(ShipReportFormat.Escape(c.Part)).Append('\n');
            return sb.ToString();
        }

        /// <summary>The frame's text line (before '\n' and the pixels).</summary>
        public static string FrameHeader(string id, int seq, int w, int h, bool zlib, double renderMs, int ageMs, int bytes)
        {
            return "v1 frame id=" + ShipReportFormat.Escape(id) + " seq=" + seq.ToString(CultureInfo.InvariantCulture) +
                   " w=" + w.ToString(CultureInfo.InvariantCulture) + " h=" + h.ToString(CultureInfo.InvariantCulture) +
                   " fmt=" + (zlib ? "rgb565z" : "rgb565") + " render=" + N(renderMs, 2) +
                   " age=" + ageMs.ToString(CultureInfo.InvariantCulture) + " bytes=" + bytes.ToString(CultureInfo.InvariantCulture);
        }

        /// <summary>A status line ('S' payload).</summary>
        public static string Status(string state, string reason)
        {
            return "v1 status " + state + (string.IsNullOrEmpty(reason) ? "" : " reason=" + ShipReportFormat.Escape(reason));
        }

        private static int Clamp(int v, int lo, int hi)
        {
            return v < lo ? lo : v > hi ? hi : v;
        }

        /// <summary>A request line, values clamped to the channel's limits; null when it is not a v1 request.</summary>
        public static Request ParseRequest(string line)
        {
            if (line == null) return null;
            string[] words = line.Trim().Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
            if (words.Length < 2 || words[0] != "v1") return null;
            if (words[1] == "stop") return new Request { Stop = true };
            if (words[1] != "want") return null;
            var r = new Request();
            for (int i = 2; i < words.Length; ++i)
            {
                int eq = words[i].IndexOf('=');
                if (eq <= 0) continue;
                string key = words[i].Substring(0, eq), value = words[i].Substring(eq + 1);
                int n;
                bool number = int.TryParse(value, NumberStyles.Integer, CultureInfo.InvariantCulture, out n);
                if (key == "id") r.Id = Uri.UnescapeDataString(value);
                else if (key == "fps" && number) r.Fps = n;
                else if (key == "w" && number) r.Width = n;
                else if (key == "h" && number) r.Height = n;
                else if (key == "z" && number) r.Zlib = n != 0;
            }
            r.Fps = Clamp(r.Fps, MinFps, MaxFps);
            r.Width = Clamp(r.Width, MinWidth, MaxWidth) & ~1;
            r.Height = Clamp(r.Height, MinHeight, MaxHeight) & ~1;
            return r;
        }

        /// <summary>"KC", type, little-endian length, payload.</summary>
        public static byte[] Message(char type, byte[] payload)
        {
            var m = new byte[7 + payload.Length];
            m[0] = (byte)'K';
            m[1] = (byte)'C';
            m[2] = (byte)type;
            int n = payload.Length;
            m[3] = (byte)n;
            m[4] = (byte)(n >> 8);
            m[5] = (byte)(n >> 16);
            m[6] = (byte)(n >> 24);
            Buffer.BlockCopy(payload, 0, m, 7, n);
            return m;
        }

        public static byte[] Message(char type, string text)
        {
            return Message(type, Encoding.UTF8.GetBytes(text));
        }

        /// <summary>A frame message: header line, '\n', pixels.</summary>
        public static byte[] Frame(string id, int seq, int w, int h, bool zlib, double renderMs, int ageMs, byte[] pixels)
        {
            byte[] head = Encoding.UTF8.GetBytes(FrameHeader(id, seq, w, h, zlib, renderMs, ageMs, pixels.Length) + "\n");
            var payload = new byte[head.Length + pixels.Length];
            Buffer.BlockCopy(head, 0, payload, 0, head.Length);
            Buffer.BlockCopy(pixels, 0, payload, head.Length, pixels.Length);
            return Message('F', payload);
        }

        /// <summary>4-byte pixels with the bottom row first (Unity's read-back order), R G B A (or B G R A with `bgra`), as
        /// RGB565 little-endian (red in the top 5 bits), top row first.</summary>
        public static byte[] Rgb565(byte[] rgba, int w, int h, bool bgra = false)
        {
            var out565 = new byte[w * h * 2];
            int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
            for (int y = 0; y < h; ++y)
            {
                int src = (h - 1 - y) * w * 4, dst = y * w * 2;
                for (int x = 0; x < w; ++x, src += 4, dst += 2)
                {
                    int v = ((rgba[src + ri] & 0xf8) << 8) | ((rgba[src + 1] & 0xfc) << 3) | (rgba[src + bi] >> 3);
                    out565[dst] = (byte)v;
                    out565[dst + 1] = (byte)(v >> 8);
                }
            }
            return out565;
        }

        /// <summary>Mean R, G, B (0-255) of RGB565 little-endian pixels, every 7th one (the perf line: a picture that is
        /// all blue / black shows here).</summary>
        public static int[] MeanRgb(byte[] rgb565)
        {
            long r = 0, g = 0, b = 0, n = 0;
            for (int i = 0; i + 1 < rgb565.Length; i += 14, ++n)
            {
                int v = rgb565[i] | (rgb565[i + 1] << 8);
                r += ((v >> 11) & 31) * 255 / 31;
                g += ((v >> 5) & 63) * 255 / 63;
                b += (v & 31) * 255 / 31;
            }
            return n == 0 ? new[] { 0, 0, 0 } : new[] { (int)(r / n), (int)(g / n), (int)(b / n) };
        }

        /// <summary>A zlib stream (RFC 1950) of `data` at the fastest level; stored blocks when this Mono has no
        /// deflate (its zlib helper missing).</summary>
        public static byte[] Zlib(byte[] data)
        {
            var z = new MemoryStream(data.Length / 2 + 64);
            z.WriteByte(0x78);
            z.WriteByte(0x01);
            bool done = false;
            try
            {
                using (var d = new DeflateStream(z, CompressionLevel.Fastest, true)) d.Write(data, 0, data.Length);
                done = true;
            }
            catch (Exception)
            {
                z.SetLength(2);
                z.Position = 2;
            }
            if (!done)
            {
                for (int at = 0; at < data.Length || at == 0; at += 65535)
                {
                    int n = Math.Min(65535, data.Length - at);
                    z.WriteByte((byte)(at + n >= data.Length ? 1 : 0));
                    z.WriteByte((byte)(n & 255));
                    z.WriteByte((byte)(n >> 8));
                    z.WriteByte((byte)(~n & 255));
                    z.WriteByte((byte)((~n >> 8) & 255));
                    z.Write(data, at, n);
                    if (n == 0) break;
                }
            }
            uint adler = Adler32(data);
            z.WriteByte((byte)(adler >> 24));
            z.WriteByte((byte)(adler >> 16));
            z.WriteByte((byte)(adler >> 8));
            z.WriteByte((byte)adler);
            return z.ToArray();
        }

        public static uint Adler32(byte[] data)
        {
            uint a = 1, b = 0;
            int i = 0;
            while (i < data.Length)
            {
                int end = Math.Min(data.Length, i + 5552);  // the largest run whose sums cannot overflow
                for (; i < end; ++i)
                {
                    a += data[i];
                    b += a;
                }
                a %= 65521;
                b %= 65521;
            }
            return (b << 16) | a;
        }

        /// <summary>The fixture's synthetic camera list (hmi-cpp/tests/data/camera_stream_v1.txt, first part).</summary>
        public static List<Entry> Sample()
        {
            return new List<Entry>
            {
                new Entry { Id = "4100200300:dock:0", Kind = "dock", Name = "Docking port", Part = "Clamp-O-Tron Docking Port", Fov = 60 },
                new Entry { Id = "4100200301:claw:0", Kind = "claw", Name = "Claw", Part = "Advanced Grabbing Unit", Fov = 60 },
                new Entry { Id = "4100200302:rpm:0", Kind = "rpm", Name = "ExtCam1", Part = "JSI External Radial-mount Camera", Fov = 60 },
            };
        }
    }
}
