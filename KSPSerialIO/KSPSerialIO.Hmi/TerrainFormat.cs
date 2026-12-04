using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The terrain tiles of the Pi HMI's DESCENT ground map (docs/hmi.rst "DESCENT view", user 2026-12-04: "a real
    /// landing map"), format v1, and the landmark list the Descent report carries. Plain C# without game types, so
    /// tools/plugin-shipreport-tests checks it against hmi-cpp/tests/data/terrain_tile_v1.txt, the fixture the Pi
    /// parser and kspsim share. TerrainTiles fills it from the body's live PQS (heights and the colours the game
    /// paints the ground with) and its biome map.
    ///
    /// Tiles: level L (0..MaxLevel) cuts the body into 2^(L+1) columns and 2^L rows of Span(L) = 180 / 2^L degrees,
    /// column 0 starting at longitude -180, row 0 at the north pole. A tile holds size x size cells (Size in the game;
    /// the fixture is smaller), rows north first, columns west first; each cell is the ground at its centre.
    ///
    ///   v1 tile body=NAME level=L x=X y=Y size=N sig=HEX ocean=0|1 heights=B64 colors=B64 biomes=A,B,.. biome=B64
    ///   v1 pending                   being sampled (or queued): ask again later
    ///   v1 none [error=TEXT]         no terrain for that body or tile
    ///
    /// heights: N*N little-endian int16, metres above sea level (negative under the sea, the bed); colors: N*N RGB
    /// bytes, the PQS vertex colour (0 0 0 when the body has none); biomes: the names (percent-encoded UTF-8) that
    /// biome indexes, one byte per cell (255: none). sig: the body's terrain signature (radius, PQS mods), which also
    /// keys every cache; readers ignore unknown words.
    /// </summary>
    public static class TerrainFormat
    {
        /// <summary>Cells per tile side in the game.</summary>
        public const int Size = 64;
        /// <summary>The finest level served (Span 0.088 degrees: 1.4 m cells on a 60 km moon, 14 m on Kerbin).</summary>
        public const int MaxLevel = 11;

        /// <summary>Degrees a tile of `level` spans, across and up.</summary>
        public static double Span(int level)
        {
            return 180.0 / (1 << level);
        }

        /// <summary>Whether the tile exists.</summary>
        public static bool Valid(int level, int x, int y)
        {
            return level >= 0 && level <= MaxLevel && x >= 0 && y >= 0 && x < (2 << level) && y < (1 << level);
        }

        /// <summary>Latitude and longitude (degrees) of the centre of cell (i, j), column i, row j.</summary>
        public static void Cell(int level, int x, int y, int size, int i, int j, out double lat, out double lon)
        {
            double cell = Span(level) / size;
            lat = 90 - (y * size + j + 0.5) * cell;
            lon = -180 + (x * size + i + 0.5) * cell;
        }

        /// <summary>One tile's text. `rgb` may be null (no colour: zeros).</summary>
        public static string Tile(string body, int level, int x, int y, int size, uint signature, bool ocean,
                                  short[] heights, byte[] rgb, IList<string> biomes, byte[] biome)
        {
            var inv = CultureInfo.InvariantCulture;
            int n = size * size;
            byte[] h = new byte[n * 2];
            for (int k = 0; k < n; ++k)
            {
                h[2 * k] = (byte)(heights[k] & 0xff);
                h[2 * k + 1] = (byte)((heights[k] >> 8) & 0xff);
            }
            var sb = new StringBuilder("v1 tile body=");
            sb.Append(ShipReportFormat.Escape(body)).Append(" level=").Append(level.ToString(inv))
              .Append(" x=").Append(x.ToString(inv)).Append(" y=").Append(y.ToString(inv))
              .Append(" size=").Append(size.ToString(inv)).Append(" sig=").Append(signature.ToString("x8", inv))
              .Append(" ocean=").Append(ocean ? '1' : '0')
              .Append(" heights=").Append(Convert.ToBase64String(h))
              .Append(" colors=").Append(Convert.ToBase64String(rgb ?? new byte[n * 3]))
              .Append(" biomes=");
            for (int k = 0; k < biomes.Count; ++k)
            {
                if (k > 0) sb.Append(',');
                sb.Append(ShipReportFormat.Escape(biomes[k]));
            }
            sb.Append(" biome=").Append(Convert.ToBase64String(biome));
            return sb.ToString();
        }

        /// <summary>A height in metres as the tile stores it (rounded, clamped to int16).</summary>
        public static short Height(double metres)
        {
            if (double.IsNaN(metres)) return 0;
            return (short)Math.Max(short.MinValue, Math.Min(short.MaxValue, Math.Round(metres)));
        }

        /// <summary>A landmark near the descent: kind (ksc, site, waypoint), position and name.</summary>
        public struct Site
        {
            /// <summary>ksc (the Space Center's launch pad), site (another launch site), waypoint (a contract's).</summary>
            public string Kind;
            /// <summary>Degrees.</summary>
            public double Lat, Lon;
            /// <summary>Shown name.</summary>
            public string Name;
        }

        /// <summary>The Descent report's `sites=` value: kind:lat:lon:name entries separated by ';' (name
        /// percent-encoded), at most 24.</summary>
        public static string Sites(IList<Site> sites)
        {
            var inv = CultureInfo.InvariantCulture;
            var sb = new StringBuilder();
            for (int k = 0; k < sites.Count && k < 24; ++k)
            {
                if (k > 0) sb.Append(';');
                sb.Append(sites[k].Kind).Append(':').Append(sites[k].Lat.ToString("0.####", inv)).Append(':')
                  .Append(sites[k].Lon.ToString("0.####", inv)).Append(':').Append(ShipReportFormat.Escape(sites[k].Name));
            }
            return sb.ToString();
        }

        /// <summary>FNV-1a of a text (the terrain signature).</summary>
        public static uint Hash(string text)
        {
            uint h = 2166136261;
            foreach (byte b in Encoding.UTF8.GetBytes(text ?? "")) h = (h ^ b) * 16777619;
            return h;
        }
    }
}
