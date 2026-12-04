using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The body looks' texts and images without game types (BodyLooks reads the game, KSPHMIBodies serves these):
    /// the small v1 look (RGB, top row north) every HMI draws, and the v2 detail look, a PNG of the colour map at up
    /// to DetailMax x DetailMax / 2 (RGBA when the alpha channel is a mask, as the scaled shaders' ocean/gloss mask
    /// is), served in parts so the Pi caches it on its disk. Shared fixture: hmi-cpp/tests/data/body_look_detail_v2.txt.
    /// </summary>
    public static class BodyLookFormat
    {
        /// <summary>Size of the v1 looks, pixels (256 x 128 until 0.19.20.0; the format carries the size).</summary>
        public const int BaseWidth = 512, BaseHeight = 256;
        /// <summary>Widest detail look: 2048 x 1024 (a sphere 800 px across shows about one texel per pixel).</summary>
        public const int DetailMax = 2048;
        /// <summary>Bytes of the PNG per DetailPart call (256 KiB of base64 text: about 1 ms on Unity's thread).</summary>
        public const int PartBytes = 196608;

        /// <summary>One detail look: its PNG on disk and what the list says about it.</summary>
        public sealed class Detail
        {
            /// <summary>The game's body name.</summary>
            public string Name;
            /// <summary>Size of the image, pixels.</summary>
            public int Width, Height;
            /// <summary>FNV-1a of the PNG bytes, 8 hex digits.</summary>
            public string Hash;
            /// <summary>Size of the PNG file.</summary>
            public long Bytes;
            /// <summary>Path of the PNG file.</summary>
            public string File;
        }

        /// <summary>Size of a relief (global height map), cells: 0.7 degrees each.</summary>
        public const int ReliefWidth = 512, ReliefHeight = 256;
        /// <summary>KSPHMIBodies.Relief while the relief is being sampled, and for a body without terrain.</summary>
        public const string ReliefPending = "v1 pending", ReliefNone = "v1 none";

        /// <summary>The centre of relief cell (x, y), degrees: row 0 north, column 0 at longitude -180, eastwards (KSP's
        /// latitude and longitude, as CelestialBody.GetRelSurfaceNVector takes them).</summary>
        public static void ReliefCell(int w, int h, int x, int y, out double lat, out double lon)
        {
            lat = 90.0 - (y + 0.5) * 180.0 / h;
            lon = -180.0 + (x + 0.5) * 360.0 / w;
        }

        /// <summary>KSPHMIBodies.Relief, format v1: "v1 relief name W H sig ocean base64" with W x H int16 heights
        /// (metres above the body's radius, little-endian, rows north first); `sig` is the terrain signature
        /// (TerrainTiles.Signature, 8 hex digits), `ocean` 1 when the body has a sea at height 0.</summary>
        public static string Relief(string name, int w, int h, string sig, bool ocean, short[] heights)
        {
            var bytes = new byte[heights.Length * 2];
            for (int i = 0; i < heights.Length; ++i)
            {
                bytes[2 * i] = (byte)(heights[i] & 255);
                bytes[2 * i + 1] = (byte)((heights[i] >> 8) & 255);
            }
            return "v1 relief " + Uri.EscapeDataString(name) + " " + w + " " + h + " " + sig + " " + (ocean ? 1 : 0) + " " +
                   Convert.ToBase64String(bytes);
        }

        /// <summary>FNV-1a over the bytes.</summary>
        public static uint Hash(byte[] data)
        {
            uint h = 2166136261;
            foreach (byte b in data) h = (h ^ b) * 16777619;
            return h;
        }

        /// <summary>The detail size for a colour map `width` texels wide: the largest power of two not above it,
        /// at most DetailMax, at least 64; height half of it (an equirectangular map).</summary>
        public static int DetailWidth(int width)
        {
            int w = 64;
            while (w * 2 <= Math.Min(width, DetailMax)) w *= 2;
            return w;
        }

        /// <summary>Colour map properties, most specific first: Parallax Continued's scaled shader samples _ColorMap and
        /// leaves _MainTex a 4 x 4 white placeholder for ever (2026-12-04: Kerbin never had a look and the Pi wrapped the
        /// stock illustration round it, the pad over open sea).</summary>
        public static readonly string[] ColourProperties = { "_ColorMap", "_MainTex", "_Diffuse", "_BaseMap", "_MainTexture", "_ColorTex" };
        /// <summary>Normal map properties of the scaled shaders (Parallax: _BumpMap, Unity's UnpackScaleNormal).</summary>
        public static readonly string[] NormalProperties = { "_BumpMap", "_NormalMap", "_Normal" };
        /// <summary>Words of texture properties that are no colour map (the wide-texture fallback skips them). Jool's
        /// gas giant shader has a _SwirlRotationControlTexture: read as a colour map it was rainbow stripes.</summary>
        public static readonly string[] NotColour =
        {
            "normal", "bump", "height", "detail", "movement", "rim", "atmo", "noise", "flow", "spec", "emiss", "night",
            "city", "light", "shadow", "cloud", "mask", "ramp", "steep", "ocean", "occlusion", "_ao", "cube", "lut",
            "swirl", "control"
        };
        /// <summary>A texture smaller than this is a placeholder (Parallax / Kopernicus load the real one on demand).</summary>
        public const int PlaceholderBelow = 64;

        /// <summary>The colour map among a material's 2D texture properties (`names`, sizes; width 0 = none): the first
        /// of ColourProperties holding a real texture (placeholders skipped, the next name tried), else the widest
        /// equirectangular texture whose name is no NotColour word. `placeholder` names a property that only had a
        /// placeholder (for the log). Null when there is none.</summary>
        public static string ChooseColour(IList<string> names, IList<int> widths, IList<int> heights, out string placeholder)
        {
            placeholder = null;
            foreach (string wanted in ColourProperties)
                for (int i = 0; i < names.Count; ++i)
                {
                    if (names[i] != wanted || widths[i] <= 0) continue;
                    if (widths[i] >= PlaceholderBelow && heights[i] >= PlaceholderBelow / 2) return wanted;
                    if (placeholder == null) placeholder = wanted;
                }
            string best = null;
            int bestWidth = 0;
            for (int i = 0; i < names.Count; ++i)
            {
                if (widths[i] < PlaceholderBelow || heights[i] < PlaceholderBelow / 2 || widths[i] < heights[i] * 3 / 2) continue;
                string lower = names[i].ToLowerInvariant();
                bool skip = false;
                foreach (string word in NotColour) skip |= lower.Contains(word);
                if (skip || widths[i] <= bestWidth) continue;
                best = names[i];
                bestWidth = widths[i];
            }
            return best;
        }

        /// <summary>The normal map among the same properties: the first of NormalProperties with a real texture.</summary>
        public static string ChooseNormal(IList<string> names, IList<int> widths, IList<int> heights)
        {
            foreach (string wanted in NormalProperties)
                for (int i = 0; i < names.Count; ++i)
                    if (names[i] == wanted && widths[i] >= PlaceholderBelow && heights[i] >= PlaceholderBelow / 2) return wanted;
            return null;
        }

        /// <summary>A body's normal look travels as a detail look named body + NormalSuffix (older HMIs never ask for it).</summary>
        public const string NormalSuffix = "#normal";
        /// <summary>Widest normal look: 1024 x 512 (about 3.7 km per texel on Kerbin; the Pi lights it per texel).</summary>
        public const int NormalMax = 1024;

        /// <summary>The normal look's size for a normal map `width` texels wide (DetailWidth, at most NormalMax).</summary>
        public static int NormalWidth(int width)
        {
            return Math.Min(DetailWidth(width), NormalMax);
        }

        /// <summary>
        /// Tangent-space normal map texels (RGBA, as the GPU samples them) to geographic normals, RGBA with alpha 255:
        /// R east, G north, B up, each 127.5 + 127.5 x component. Decoding is Unity's UnpackScaleNormalRGorAG, what
        /// Parallax's scaled shader calls: x = R x A (DXT5nm keeps x in alpha, plain maps have alpha 1), y = G, both
        /// times 2 - 1 and times `scale` (_PlanetBumpScale), z = sqrt(1 - x^2 - y^2). The mesh's tangent T and binormal
        /// B (cross(normal, tangent) x tangent.w) measured on the equator give their east / north parts (te, tn) and
        /// (be, bn): east = x te + y be, north = x tn + y bn (a UV sphere's frame is the same all round).
        /// </summary>
        public static byte[] GeographicNormals(byte[] rgba, double te, double tn, double be, double bn, double scale)
        {
            var o = new byte[rgba.Length];
            for (int i = 0; i + 3 < rgba.Length; i += 4)
            {
                double x = (rgba[i] / 255.0 * (rgba[i + 3] / 255.0) * 2 - 1) * scale;
                double y = (rgba[i + 1] / 255.0 * 2 - 1) * scale;
                double z = Math.Sqrt(Math.Max(0, 1 - Math.Min(1, x * x + y * y)));
                double e = x * te + y * be, n = x * tn + y * bn;
                double len = Math.Sqrt(e * e + n * n + z * z);
                if (len < 1e-9) { e = n = 0; z = len = 1; }
                o[i] = Encode(e / len);
                o[i + 1] = Encode(n / len);
                o[i + 2] = Encode(z / len);
                o[i + 3] = 255;
            }
            return o;
        }

        private static byte Encode(double c)
        {
            return (byte)Math.Max(0, Math.Min(255, Math.Round(127.5 + 127.5 * c)));
        }

        /// <summary>RGBA (w x h, top row first) averaged down to ow x oh RGB (each output pixel the mean of its box).</summary>
        public static byte[] Downsample(byte[] rgba, int w, int h, int ow, int oh)
        {
            var rgb = new byte[ow * oh * 3];
            for (int y = 0; y < oh; ++y)
            {
                int y0 = y * h / oh, y1 = Math.Max(y0 + 1, (y + 1) * h / oh);
                for (int x = 0; x < ow; ++x)
                {
                    int x0 = x * w / ow, x1 = Math.Max(x0 + 1, (x + 1) * w / ow);
                    int r = 0, g = 0, b = 0, n = 0;
                    for (int yy = y0; yy < y1; ++yy)
                        for (int xx = x0; xx < x1; ++xx)
                        {
                            int i = (yy * w + xx) * 4;
                            r += rgba[i];
                            g += rgba[i + 1];
                            b += rgba[i + 2];
                            ++n;
                        }
                    int o = (y * ow + x) * 3;
                    rgb[o] = (byte)(r / n);
                    rgb[o + 1] = (byte)(g / n);
                    rgb[o + 2] = (byte)(b / n);
                }
            }
            return rgb;
        }

        /// <summary>True when the alpha channel is a mask worth sending (between 2 % and 98 % of the texels above
        /// half): KSP's scaled shaders keep the oceans' gloss there. A colour map without one (all opaque) is RGB.</summary>
        public static bool AlphaIsMask(byte[] rgba)
        {
            long high = 0, n = rgba.Length / 4;
            for (int i = 3; i < rgba.Length; i += 4)
                if (rgba[i] > 127) ++high;
            return n > 0 && high > n / 50 && high < n - n / 50;
        }

        /// <summary>A PNG of the RGBA image (top row first): 8 bits, RGBA when `alpha`, else RGB; rows with the Sub
        /// filter, zlib-deflated (`compress` false: stored blocks, byte-exact everywhere, for the fixture).</summary>
        public static byte[] Png(int w, int h, byte[] rgba, bool alpha, bool compress = true)
        {
            int bpp = alpha ? 4 : 3, stride = w * bpp + 1;
            var raw = new byte[stride * h];
            for (int y = 0; y < h; ++y)
            {
                int o = y * stride;
                raw[o] = 1;  // Sub: each byte minus the same channel of the pixel to its left
                for (int x = 0; x < w; ++x)
                    for (int c = 0; c < bpp; ++c)
                    {
                        int i = (y * w + x) * 4 + c;
                        raw[o + 1 + x * bpp + c] = (byte)(rgba[i] - (x > 0 ? rgba[i - 4] : 0));
                    }
            }
            var png = new MemoryStream();
            png.Write(new byte[] { 137, 80, 78, 71, 13, 10, 26, 10 }, 0, 8);
            var ihdr = new byte[13];
            Put32(ihdr, 0, (uint)w);
            Put32(ihdr, 4, (uint)h);
            ihdr[8] = 8;
            ihdr[9] = (byte)(alpha ? 6 : 2);
            Chunk(png, "IHDR", ihdr);
            Chunk(png, "IDAT", Zlib(raw, compress));
            Chunk(png, "IEND", new byte[0]);
            return png.ToArray();
        }

        /// <summary>Width and height from a PNG's IHDR, or false.</summary>
        public static bool PngSize(byte[] head, out int w, out int h)
        {
            w = h = 0;
            if (head == null || head.Length < 24 || head[0] != 137 || head[1] != 80 || head[12] != 'I' || head[13] != 'H') return false;
            w = (int)Get32(head, 16);
            h = (int)Get32(head, 20);
            return w > 0 && h > 0 && w <= 8192 && h <= 8192;
        }

        /// <summary>KSPHMIBodies.Details, format v2: "v2 name=WxH:hash:bytes ..." (names URL-escaped).</summary>
        public static string DetailList(IEnumerable<Detail> details)
        {
            var sb = new StringBuilder("v2");
            foreach (Detail d in details)
                sb.Append(' ').Append(Uri.EscapeDataString(d.Name)).Append('=').Append(d.Width).Append('x').Append(d.Height)
                  .Append(':').Append(d.Hash).Append(':').Append(d.Bytes);
            return sb.ToString();
        }

        /// <summary>KSPHMIBodies.DetailPart, format v2: "v2 hash total offset base64" with the PNG's bytes from `offset`
        /// (at most PartBytes).</summary>
        public static string Part(string hash, long total, long offset, byte[] chunk, int count)
        {
            return "v2 " + hash + " " + total + " " + offset + " " + Convert.ToBase64String(chunk, 0, count);
        }

        /// <summary>The detail file of a body in `folder`: escaped name, its hash (keys the HMI's cache too).</summary>
        public static string DetailFile(string folder, string name, string hash)
        {
            return Path.Combine(folder, Uri.EscapeDataString(name) + "-" + hash + ".png");
        }

        /// <summary>The body name and hash of a detail file name (null when it is not one).</summary>
        public static string ParseDetailFile(string file, out string hash)
        {
            hash = null;
            string stem = Path.GetFileNameWithoutExtension(file);
            int dash = stem.LastIndexOf('-');
            if (!file.EndsWith(".png", StringComparison.Ordinal) || dash <= 0 || stem.Length - dash - 1 != 8) return null;
            hash = stem.Substring(dash + 1);
            return Uri.UnescapeDataString(stem.Substring(0, dash));
        }

        private static byte[] Zlib(byte[] data, bool compress)
        {
            var z = new MemoryStream();
            z.WriteByte(0x78);
            z.WriteByte(compress ? (byte)0x9c : (byte)0x01);
            bool done = false;
            if (compress)
            {
                try
                {
                    var deflated = new MemoryStream();
                    using (var d = new DeflateStream(deflated, CompressionMode.Compress, true)) d.Write(data, 0, data.Length);
                    byte[] bytes = deflated.ToArray();
                    z.Write(bytes, 0, bytes.Length);
                    done = true;
                }
                catch (Exception)  // a Mono without its zlib helper: stored blocks instead
                {
                    z.SetLength(2);
                    z.Position = 2;
                }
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
            uint a = 1, b = 0;
            foreach (byte v in data)
            {
                a = (a + v) % 65521;
                b = (b + a) % 65521;
            }
            var adler = new byte[4];
            Put32(adler, 0, (b << 16) | a);
            z.Write(adler, 0, 4);
            return z.ToArray();
        }

        private static void Chunk(Stream s, string type, byte[] data)
        {
            var head = new byte[8];
            Put32(head, 0, (uint)data.Length);
            byte[] t = Encoding.ASCII.GetBytes(type);
            Array.Copy(t, 0, head, 4, 4);
            s.Write(head, 0, 8);
            s.Write(data, 0, data.Length);
            uint crc = Crc(Crc(0xffffffffu, t, 0, 4), data, 0, data.Length) ^ 0xffffffffu;
            var tail = new byte[4];
            Put32(tail, 0, crc);
            s.Write(tail, 0, 4);
        }

        private static uint[] crcTable;

        private static uint Crc(uint crc, byte[] data, int at, int n)
        {
            if (crcTable == null)
            {
                var table = new uint[256];
                for (uint i = 0; i < 256; ++i)
                {
                    uint c = i;
                    for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xedb88320u ^ (c >> 1) : c >> 1;
                    table[i] = c;
                }
                crcTable = table;
            }
            for (int i = at; i < at + n; ++i) crc = crcTable[(crc ^ data[i]) & 255] ^ (crc >> 8);
            return crc;
        }

        private static void Put32(byte[] b, int at, uint v)
        {
            b[at] = (byte)(v >> 24);
            b[at + 1] = (byte)(v >> 16);
            b[at + 2] = (byte)(v >> 8);
            b[at + 3] = (byte)v;
        }

        private static uint Get32(byte[] b, int at)
        {
            return (uint)(b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3]);
        }
    }
}
