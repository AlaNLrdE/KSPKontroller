// The DESCENT map's terrain tile format v1 (KSPSerialIO.Hmi TerrainFormat) against hmi-cpp/tests/data/terrain_tile_v1.txt,
// and its landmark list against the sites= word of hmi-cpp/tests/data/descent_report_v1.txt: the fixtures the Pi's
// parser (hmi-cpp/tests/test_core.cpp) and kspsim (tools/kspsim/test_kspsim.py) read too.
using System.Collections.Generic;
using System.IO;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>The fixture tile: 4 x 4 cells of the Mun, level 9, column 700, row 255 (synthetic values: heights
    /// above and below zero, colours, two biomes and one cell without).</summary>
    public static string SampleTile()
    {
        const int size = 4, n = size * size;
        var heights = new short[n];
        var rgb = new byte[n * 3];
        var biome = new byte[n];
        for (int k = 0; k < n; ++k)
        {
            heights[k] = TerrainFormat.Height(k * 137.4 - 600);
            for (int c = 0; c < 3; ++c) rgb[3 * k + c] = (byte)((k * 16 + c * 40) % 256);
            biome[k] = (byte)(k == 15 ? 255 : (k / 8) % 2);
        }
        return TerrainFormat.Tile("Mun", 9, 700, 255, size, 0x1a2b3c4d, false, heights, rgb,
                                  new List<string> { "Midland Craters", "East Crater" }, biome);
    }

    /// <summary>The fixture's landmarks: the Space Center, another launch site and a contract waypoint.</summary>
    public static List<TerrainFormat.Site> SampleSites()
    {
        return new List<TerrainFormat.Site>
        {
            new TerrainFormat.Site { Kind = "ksc", Lat = -0.0972077, Lon = -74.5576778, Name = "KSC" },
            new TerrainFormat.Site { Kind = "site", Lat = -6.5603, Lon = -143.95, Name = "Desert Launch Site" },
            new TerrainFormat.Site { Kind = "waypoint", Lat = 2.55, Lon = 47.25, Name = "Site Alpha-7" },
        };
    }

    private static void Terrain(string root)
    {
        string data = Path.Combine(root, "hmi-cpp", "tests", "data");
        string tile = File.ReadAllText(Path.Combine(data, "terrain_tile_v1.txt")).Replace("\r\n", "\n").TrimEnd('\n');
        Check(SampleTile() == tile, "terrain tile differs from terrain_tile_v1.txt:\n" + SampleTile());
        string descent = File.ReadAllText(Path.Combine(data, "descent_report_v1.txt")).Replace("\r\n", "\n").TrimEnd('\n');
        Check(descent.Contains(" sites=" + TerrainFormat.Sites(SampleSites()) + " "),
              "descent_report_v1.txt lacks sites=" + TerrainFormat.Sites(SampleSites()));
        Check(TerrainFormat.Valid(0, 1, 0) && !TerrainFormat.Valid(0, 2, 0) && !TerrainFormat.Valid(0, 0, 1) &&
              TerrainFormat.Valid(11, 4095, 2047) && !TerrainFormat.Valid(12, 0, 0) && !TerrainFormat.Valid(3, -1, 0),
              "terrain tile ranges");
        double lat, lon;
        TerrainFormat.Cell(0, 0, 0, 64, 0, 0, out lat, out lon);
        Check(System.Math.Abs(lat - (90 - 180.0 / 128)) < 1e-9 && System.Math.Abs(lon - (-180 + 180.0 / 128)) < 1e-9,
              "first cell centre");
        TerrainFormat.Cell(1, 3, 1, 64, 63, 63, out lat, out lon);
        Check(System.Math.Abs(lat - (-90 + 90.0 / 128)) < 1e-9 && System.Math.Abs(lon - (180 - 90.0 / 128)) < 1e-9,
              "last cell centre");
        Check(TerrainFormat.Height(40000) == short.MaxValue && TerrainFormat.Height(-1.5) == -2 &&
              TerrainFormat.Height(double.NaN) == 0, "terrain heights clamp and round");
    }
}
