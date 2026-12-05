using System;
using System.Collections.Generic;
using System.Globalization;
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
        /// <summary>Zlib encodes at most this many strips in parallel.</summary>
        public const int MaxStrips = 8;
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
            return Frame(id, seq, w, h, zlib, renderMs, ageMs, pixels, pixels.Length);
        }

        /// <summary>A frame message from the first `count` bytes of `pixels` (a pooled buffer).</summary>
        public static byte[] Frame(string id, int seq, int w, int h, bool zlib, double renderMs, int ageMs, byte[] pixels, int count)
        {
            byte[] head = Encoding.UTF8.GetBytes(FrameHeader(id, seq, w, h, zlib, renderMs, ageMs, count) + "\n");
            int n = head.Length + count;
            var m = new byte[7 + n];
            m[0] = (byte)'K';
            m[1] = (byte)'C';
            m[2] = (byte)'F';
            m[3] = (byte)n;
            m[4] = (byte)(n >> 8);
            m[5] = (byte)(n >> 16);
            m[6] = (byte)(n >> 24);
            Buffer.BlockCopy(head, 0, m, 7, head.Length);
            Buffer.BlockCopy(pixels, 0, m, 7 + head.Length, count);
            return m;
        }

        /// <summary>4-byte pixels with the bottom row first (Unity's read-back order), R G B A (or B G R A with `bgra`), as
        /// RGB565 little-endian (red in the top 5 bits), top row first.</summary>
        public static byte[] Rgb565(byte[] rgba, int w, int h, bool bgra = false)
        {
            var out565 = new byte[w * h * 2];
            Rgb565(rgba, w, h, bgra, out565);
            return out565;
        }

        /// <summary>Rgb565 into `out565` (at least w * h * 2 bytes, e.g. a pooled buffer).</summary>
        public static void Rgb565(byte[] rgba, int w, int h, bool bgra, byte[] out565)
        {
            int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
            for (int y = 0; y < h; ++y)
            {
                int src = (h - 1 - y) * w * 4, dst = y * w * 2, end = dst + 2 * w;
                for (; dst < end; src += 4, dst += 2)
                {
                    int v = ((rgba[src + ri] & 0xf8) << 8) | ((rgba[src + 1] & 0xfc) << 3) | (rgba[src + bi] >> 3);
                    out565[dst] = (byte)v;
                    out565[dst + 1] = (byte)(v >> 8);
                }
            }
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

        /// <summary>A zlib stream (RFC 1950) of `data`: see Deflate.</summary>
        public static byte[] Zlib(byte[] data)
        {
            var z = new byte[MaxZlib(data.Length)];
            int n = Zlib(data, data.Length, z);
            var result = new byte[n];
            Buffer.BlockCopy(z, 0, result, 0, n);
            return result;
        }

        /// <summary>The largest Zlib output for `count` input bytes (9 bits per literal at worst, plus framing for up to
        /// MaxStrips strips).</summary>
        public static int MaxZlib(int count)
        {
            return count + count / 8 + 64 + 8 * MaxStrips;
        }

        /// <summary>
        /// The zlib stream of data[0..count) into `output` (MaxZlib(count) bytes at least); returns its length. The data
        /// is cut into `strips` (encoded on as many pool threads at once when more than one), each a deflate block
        /// with its own Huffman codes (RFC 1951 BTYPE 10) of a greedy LZ77 ending in an empty stored block that byte-aligns it (zlib's
        /// sync flush), so the strips simply follow each other; a final empty block closes the stream. The LZ77 probes
        /// pixel boundaries (even offsets) with a single-entry hash of the next 4 bytes (two RGB565 pixels): matches of
        /// 4-258 bytes up to 32 KB back, the same row's runs and the row above. About zlib level 1's speed in plain
        /// managed code (0.19.32.0): Unity's Mono DeflateStream ignores CompressionLevel.Fastest (21-44 ms per 960 x 540
        /// frame in the live log of 2026-12-04, the camera's slowest step).
        /// </summary>
        public static int Zlib(byte[] data, int count, byte[] output, int strips = 1)
        {
            strips = Math.Max(1, Math.Min(Math.Min(strips, MaxStrips), count / 16384));
            int at = 0;
            output[at++] = 0x78;
            output[at++] = 0x01;
            if (strips == 1) at += Strip(data, 0, count, output, at);
            else
            {
                var parts = new byte[strips][];
                var lengths = new int[strips];
                int size = (count / strips) & ~1;
                System.Threading.Tasks.Parallel.For(0, strips, k =>
                {
                    int from = k * size, to = k == strips - 1 ? count : from + size;
                    parts[k] = new byte[MaxZlib(to - from)];
                    lengths[k] = Strip(data, from, to, parts[k], 0);
                });
                for (int k = 0; k < strips; ++k)
                {
                    Buffer.BlockCopy(parts[k], 0, output, at, lengths[k]);
                    at += lengths[k];
                }
            }
            output[at++] = 0x03;  // the final block: empty, fixed codes (BFINAL 1, BTYPE 01, end of block)
            output[at++] = 0x00;
            uint adler = Adler32(data, count);
            output[at++] = (byte)(adler >> 24);
            output[at++] = (byte)(adler >> 16);
            output[at++] = (byte)(adler >> 8);
            output[at++] = (byte)adler;
            return at;
        }

        [ThreadStatic] private static int[] stripTokens, stripHead;

        /// <summary>data[from..to) as one non-final deflate block with its own Huffman codes (BTYPE 10) and an empty stored
        /// block (byte-aligned end), written at output[at]; returns the bytes written. Matches stay inside the strip.</summary>
        private static int Strip(byte[] data, int from, int to, byte[] output, int at)
        {
            const int HashBits = 15, Window = 32768, MaxMatch = 258;
            // Pass 1: the LZ77 tokens (a literal byte, or length << 16 | distance) and the symbol counts.
            if (stripHead == null) stripHead = new int[1 << HashBits];
            else Array.Clear(stripHead, 0, stripHead.Length);
            if (stripTokens == null || stripTokens.Length < to - from + 1) stripTokens = new int[to - from + 1];
            int[] head = stripHead, tokens = stripTokens;  // head: position + 1 of the last 4 bytes with that hash
            var litCount = new int[286];
            var distCount = new int[30];
            int n = 0, i = from;
            while (i < to)
            {
                int candidate = -1;
                if (((i - from) & 1) == 0 && i + 4 <= to)
                {
                    uint four = (uint)(data[i] | (data[i + 1] << 8) | (data[i + 2] << 16) | (data[i + 3] << 24));
                    int h = (int)((four * 2654435761u) >> (32 - HashBits));
                    candidate = head[h] - 1;
                    head[h] = i + 1;
                    if (candidate >= 0 && (i - candidate > Window || data[candidate] != data[i] || data[candidate + 1] != data[i + 1] ||
                        data[candidate + 2] != data[i + 2] || data[candidate + 3] != data[i + 3])) candidate = -1;
                }
                if (candidate < 0)
                {
                    ++litCount[data[i]];
                    tokens[n++] = data[i++];
                    continue;
                }
                int limit = Math.Min(MaxMatch, to - i), length = 4;
                while (length < limit && data[candidate + length] == data[i + length]) ++length;
                int distance = i - candidate;
                ++litCount[LengthSymbol[length]];
                ++distCount[DistSymbol[distance]];
                tokens[n++] = (length << 16) | distance;
                i += length;
            }
            litCount[256] = 1;  // end of block
            // Codes: at least two symbols in each tree (a one-code tree is legal but some inflaters refuse it).
            if (litCount[0] == 0 && n == 0) litCount[0] = 1;
            int used = 0;
            foreach (int c in distCount) if (c > 0) ++used;
            for (int k = 0; used < 2; ++k) if (distCount[k] == 0) { distCount[k] = 1; ++used; }
            byte[] litLen = Lengths(litCount, 15), distLen = Lengths(distCount, 15);
            uint[] litCodes = Codes(litLen), distCodes = Codes(distLen);
            int hlit = 286, hdist = 30;
            while (hlit > 257 && litLen[hlit - 1] == 0) --hlit;
            while (hdist > 1 && distLen[hdist - 1] == 0) --hdist;
            // The code lengths, run-length coded (16: repeat the previous 3-6 times, 17: 3-10 zeros, 18: 11-138 zeros).
            var all = new byte[hlit + hdist];
            Buffer.BlockCopy(litLen, 0, all, 0, hlit);
            Buffer.BlockCopy(distLen, 0, all, hlit, hdist);
            var rle = new List<int>();  // symbol | extra << 8
            var clCount = new int[19];
            for (int k = 0; k < all.Length;)
            {
                int v = all[k], run = 1;
                while (k + run < all.Length && all[k + run] == v) ++run;
                int left = run;
                if (v == 0)
                {
                    while (left >= 11) { int r = Math.Min(138, left); rle.Add(18 | (r - 11) << 8); ++clCount[18]; left -= r; }
                    if (left >= 3) { rle.Add(17 | (left - 3) << 8); ++clCount[17]; left = 0; }
                }
                else
                {
                    rle.Add(v);
                    ++clCount[v];
                    --left;
                    while (left >= 3) { int r = Math.Min(6, left); rle.Add(16 | (r - 3) << 8); ++clCount[16]; left -= r; }
                }
                for (; left > 0; --left) { rle.Add(v); ++clCount[v]; }
                k += run;
            }
            int clUsed = 0;
            foreach (int c in clCount) if (c > 0) ++clUsed;
            for (int k = 0; clUsed < 2; ++k) if (clCount[k] == 0) { clCount[k] = 1; ++clUsed; }
            byte[] clLen = Lengths(clCount, 7);
            uint[] clCodes = Codes(clLen);
            int hclen = 19;
            while (hclen > 4 && clLen[ClOrder[hclen - 1]] == 0) --hclen;
            // Pass 2: the block.
            var bits = new BitSink(output, at);
            bits.Write(4, 3);  // BFINAL 0, BTYPE 10
            bits.Write((uint)(hlit - 257), 5);
            bits.Write((uint)(hdist - 1), 5);
            bits.Write((uint)(hclen - 4), 4);
            for (int k = 0; k < hclen; ++k) bits.Write(clLen[ClOrder[k]], 3);
            foreach (int r in rle)
            {
                int sym = r & 0xff, extra = r >> 8;
                bits.Write(clCodes[sym], clLen[sym]);
                if (sym == 16) bits.Write((uint)extra, 2);
                else if (sym == 17) bits.Write((uint)extra, 3);
                else if (sym == 18) bits.Write((uint)extra, 7);
            }
            for (int k = 0; k < n; ++k)
            {
                int t = tokens[k];
                if (t < 256)
                {
                    bits.Write(litCodes[t], litLen[t]);
                    continue;
                }
                int length = t >> 16, distance = t & 0xffff, symbol = LengthSymbol[length], d = DistSymbol[distance];
                bits.Write(litCodes[symbol], litLen[symbol]);
                if (LengthExtraBits[length] > 0) bits.Write((uint)LengthExtra[length], LengthExtraBits[length]);
                bits.Write(distCodes[d], distLen[d]);
                if (DistExtraBits[d] > 0) bits.Write((uint)(distance - DistBase[d]), DistExtraBits[d]);
            }
            bits.Write(litCodes[256], litLen[256]);  // end of block
            bits.Write(0, 3);                        // an empty stored block: BFINAL 0, BTYPE 00, aligned, LEN 0, NLEN FFFF
            bits.Flush();
            bits.Byte(0);
            bits.Byte(0);
            bits.Byte(0xff);
            bits.Byte(0xff);
            return bits.Length - at;
        }

        private static readonly int[] ClOrder = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

        /// <summary>Huffman code lengths of at most `limit` bits for the symbol counts (0 for an unused symbol): Moffat and
        /// Katajainen's in-place minimum-redundancy lengths, then the longest codes folded back to the limit.</summary>
        public static byte[] Lengths(int[] counts, int limit)
        {
            var lengths = new byte[counts.Length];
            var symbols = new List<int>();
            for (int k = 0; k < counts.Length; ++k) if (counts[k] > 0) symbols.Add(k);
            int n = symbols.Count;
            if (n == 0) return lengths;
            if (n == 1) { lengths[symbols[0]] = 1; return lengths; }
            symbols.Sort((a, b) => counts[a] != counts[b] ? counts[a].CompareTo(counts[b]) : a.CompareTo(b));
            var A = new int[n];
            for (int k = 0; k < n; ++k) A[k] = counts[symbols[k]];
            A[0] += A[1];
            int root = 0, leaf = 2;
            for (int next = 1; next < n - 1; ++next)
            {
                if (leaf >= n || A[root] < A[leaf]) { A[next] = A[root]; A[root++] = next; }
                else A[next] = A[leaf++];
                if (leaf >= n || (root < next && A[root] < A[leaf])) { A[next] += A[root]; A[root++] = next; }
                else A[next] += A[leaf++];
            }
            A[n - 2] = 0;
            for (int next = n - 3; next >= 0; --next) A[next] = A[A[next]] + 1;
            int avail = 1, usedNodes = 0, depth = 0, nxt = n - 1;
            root = n - 2;
            while (avail > 0)
            {
                while (root >= 0 && A[root] == depth) { ++usedNodes; --root; }
                while (avail > usedNodes) { A[nxt--] = depth; --avail; }
                avail = 2 * usedNodes;
                ++depth;
                usedNodes = 0;
            }
            // A[k] is now the length of symbols[k] (ascending counts: the rarest get the longest). Limit them.
            var perLength = new int[Math.Max(limit, 32) + 1];
            for (int k = 0; k < n; ++k) ++perLength[Math.Min(A[k], perLength.Length - 1)];
            for (int len = limit + 1; len < perLength.Length; ++len) { perLength[limit] += perLength[len]; perLength[len] = 0; }
            long total = 0;
            for (int len = limit; len > 0; --len) total += (long)perLength[len] << (limit - len);
            while (total > 1L << limit)
            {
                --perLength[limit];
                for (int len = limit - 1; len > 0; --len)
                    if (perLength[len] > 0)
                    {
                        --perLength[len];
                        perLength[len + 1] += 2;
                        break;
                    }
                --total;
            }
            int s = 0;
            for (int len = limit; len > 0; --len)
                for (int c = perLength[len]; c > 0; --c) lengths[symbols[s++]] = (byte)len;
            return lengths;
        }

        /// <summary>Canonical codes (RFC 1951 3.2.2) for the lengths, bit-reversed for the LSB-first writer.</summary>
        private static uint[] Codes(byte[] lengths)
        {
            var count = new int[16];
            foreach (byte l in lengths) if (l > 0) ++count[l];
            var next = new int[16];
            int code = 0;
            for (int bits = 1; bits < 16; ++bits)
            {
                code = (code + count[bits - 1]) << 1;
                next[bits] = code;
            }
            var codes = new uint[lengths.Length];
            for (int k = 0; k < lengths.Length; ++k)
                if (lengths[k] > 0) codes[k] = Reverse(next[lengths[k]]++, lengths[k]);
            return codes;
        }

        /// <summary>LSB-first bit writer (deflate's bit order).</summary>
        private struct BitSink
        {
            private readonly byte[] output;
            private int at, used;
            private ulong pending;

            public BitSink(byte[] output, int at)
            {
                this.output = output;
                this.at = at;
                used = 0;
                pending = 0;
            }

            public int Length { get { return at; } }

            public void Write(uint value, int count)
            {
                pending |= (ulong)value << used;
                used += count;
                while (used >= 8)
                {
                    output[at++] = (byte)pending;
                    pending >>= 8;
                    used -= 8;
                }
            }

            public void Byte(byte b)
            {
                output[at++] = b;
            }

            public void Flush()
            {
                if (used > 0) output[at++] = (byte)pending;
                pending = 0;
                used = 0;
            }
        }

        // Deflate's length and distance symbols (RFC 1951 3.2.5).
        private static readonly byte[] DistSymbol = new byte[32769];  // distance -> its code
        private static readonly int[] LengthSymbol = new int[259], LengthExtraBits = new int[259], LengthExtra = new int[259];
        private static readonly int[] DistBase = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
        private static readonly int[] DistExtraBits = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
                                                        9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

        static CameraFormat()
        {
            for (int dist = 1, d = 0; dist <= 32768; ++dist)
            {
                while (d + 1 < 30 && DistBase[d + 1] <= dist) ++d;
                DistSymbol[dist] = (byte)d;
            }
            int[] lengthBase = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
                                 131, 163, 195, 227, 258 };
            int[] lengthBits = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
            for (int k = 0; k < lengthBase.Length; ++k)
            {
                int end = k + 1 < lengthBase.Length ? lengthBase[k + 1] : 259;
                if (k == 27) end = 258;  // 227..257; 258 has its own code
                for (int len = lengthBase[k]; len < end && len <= 258; ++len)
                {
                    LengthSymbol[len] = 257 + k;
                    LengthExtraBits[len] = lengthBits[k];
                    LengthExtra[len] = len - lengthBase[k];
                }
            }
        }

        private static uint Reverse(int code, int bits)
        {
            uint r = 0;
            for (int i = 0; i < bits; ++i) r |= (uint)((code >> i) & 1) << (bits - 1 - i);
            return r;
        }

        public static uint Adler32(byte[] data)
        {
            return Adler32(data, data.Length);
        }

        public static uint Adler32(byte[] data, int count)
        {
            uint a = 1, b = 0;
            int i = 0;
            while (i < count)
            {
                int end = Math.Min(count, i + 5552);  // the largest run whose sums cannot overflow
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
