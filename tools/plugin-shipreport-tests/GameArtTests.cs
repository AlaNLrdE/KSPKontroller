// The game art format v1 (KSPSerialIO.Hmi GameArtFormat, 0.19.23.0) against hmi-cpp/tests/data/game_art_v1.txt, the
// fixture the Pi's parser and render tests read too. The fixture's atlases are SYNTHETIC, drawn by
// tools/gameart/synthetic_atlas.py: the game's own icons are never committed.
using System;
using System.Collections.Generic;
using System.IO;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    private static void GameArt(string root)
    {
        string path = Path.Combine(root, "hmi-cpp", "tests", "data", "game_art_v1.txt");
        string[] lines = File.ReadAllText(path).Replace("\r\n", "\n").TrimEnd('\n').Split('\n');
        int split = Array.FindIndex(lines, l => l.StartsWith("v1 ") && l != "v1 gameart");
        Check(lines[0] == "v1 gameart" && split > 0, "game art fixture: description then parts");
        string description = string.Join("\n", lines, 0, split) + "\n";
        var atlases = new List<GameArtFormat.Atlas>();
        var sprites = new List<GameArtFormat.Sprite>();
        Check(GameArtFormat.Parse(description, atlases, sprites), "game art description parses");
        Check(GameArtFormat.Describe(atlases, sprites) == description, "game art description round-trips byte for byte");
        Check(atlases.Count == lines.Length - split, "one part per atlas");
        foreach (GameArtFormat.Atlas a in atlases)
        {
            string part = Array.Find(lines, l => l.StartsWith("v1 " + a.Hash + " "));
            Check(part != null, "part of " + a.Name);
            if (part == null) continue;
            byte[] png = Convert.FromBase64String(part.Split(' ')[4]);
            Check(BodyLookFormat.Hash(png).ToString("x8") == a.Hash && png.Length == a.Bytes, "atlas hash and size of " + a.Name);
            Check(GameArtFormat.Part(a.Hash, a.Bytes, 0, png, png.Length) == part, "part text of " + a.Name);
            int w, h;
            Check(BodyLookFormat.PngSize(png, out w, out h) && w == a.Width && h == a.Height, "atlas PNG size of " + a.Name);
            int cw, ch;
            GameArtFormat.Cell(sprites, a.Name, out cw, out ch);
            Check(cw == a.CellWidth && ch == a.CellHeight, "grid cell of " + a.Name);
        }
        // The map keys use KSP 1.12's own icon index (MapNode.GetIconIndex, GameArtFormat.KspIconIndex).
        int keyed = 0;
        foreach (GameArtFormat.Sprite s in sprites)
        {
            int index;
            if (!GameArtFormat.KspIconIndex.TryGetValue(s.Key, out index)) continue;
            ++keyed;
            Check(s.Index == index, "icon index of " + s.Key);
        }
        Check(keyed == GameArtFormat.KspIconIndex.Count, "every map key in the fixture");
        foreach (string k in GameArtFormat.NavballKeys) Check(sprites.Exists(s => s.Key == "navball." + k), "NavBall key " + k);
        Check(GameArtFormat.Tint(1, 0.5, 0, 1) == "ff8000ff", "tint text");
        int x0, y0, x1, y1;
        GameArtFormat.Bounds(new List<int[]> { new[] { 10, 20, 5, 5 }, new[] { 2, 30, 4, 10 } }, 64, 64, out x0, out y0, out x1, out y1);
        Check(x0 == 2 && y0 == 20 && x1 == 15 && y1 == 40, "crop bounds");
        // Waypoint ids to map site kinds (MapViewFormat, 0.19.23.0).
        Check(MapViewFormat.SiteKind("launchsite") == "launch_site" && MapViewFormat.SiteKind("ksc") == "ksc" &&
              MapViewFormat.SiteKind("runway") == "runway" && MapViewFormat.SiteKind("dish") == "waypoint" &&
              MapViewFormat.SiteKind(null) == "waypoint", "site kinds");
    }
}
