using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The game's own icons for the Pi HMI's KSP1 Stock skin (user, 2026-12-04: "the HMI must use the same icons as the
    /// game"), without game types (GameArt reads the game, KSPHMIBodies.GameArt / GameArtPart serve these texts).
    /// GameArt copies the textures KSP draws its map icons, waypoint icons and NavBall markers with (GPU blit + read
    /// back, the part of each texture the icons use) into PNG "atlases" in PluginData/GameArt; this text says where each
    /// icon sits in them. Game art never enters the repository: it is read from the user's own running game and travels
    /// only to the user's own HMI. Shared fixture: hmi-cpp/tests/data/game_art_v1.txt (a synthetic atlas drawn by
    /// tools/gameart/synthetic_atlas.py).
    ///
    /// KSPHMIBodies.GameArt(), format v1, lines separated by "\n", words by one space, names URL-escaped:
    ///   v1 gameart
    ///   atlas NAME W H HASH BYTES CELLW CELLH SOURCE     PNG W x H, FNV-1a HASH (8 hex) of its BYTES; CELLW x CELLH
    ///                                                    when all its icons share one size (KSP's grid), else 0 0;
    ///                                                    SOURCE the game texture it was copied from
    ///   sprite KEY ATLAS X Y W H INDEX TINT SOURCE       pixels in the atlas, top-left origin; INDEX KSP's own index
    ///                                                    (MapNode.iconSprites) or -1; TINT RRGGBBAA the colour the
    ///                                                    game multiplies it with (material / image colour; map icons
    ///                                                    are white: KSP tints them with the orbit colour at runtime);
    ///                                                    SOURCE the game sprite / object
    /// KEYs: map.icon.N (every MapNode icon), map.vessel.TYPE (VesselType in snake case), map.body, map.node, map.ap,
    /// map.pe, map.an, map.dn, map.approach, map.approach_target, map.intersect, map.intersect_target, map.encounter,
    /// map.escape, map.impact, map.generic, map.launch_site, map.runway, map.ksc (MapNode.GetIconIndex's choice),
    /// waypoint.ID (FinePrint ContractDefs.sprites, "waypoint.marker" their background), navball.prograde, retrograde,
    /// normal, anti_normal, radial (out), anti_radial (in), target, anti_target, maneuver, level (the fixed cursor).
    /// KSPHMIBodies.GameArtPart(name, hash, offset): "v1 HASH TOTAL OFFSET base64" (at most PartBytes), "" when the
    /// atlas changed (ask GameArt again). Readers ignore unknown lines and words.
    /// </summary>
    public static class GameArtFormat
    {
        /// <summary>Bytes of a PNG per GameArtPart call.</summary>
        public const int PartBytes = 196608;

        /// <summary>One PNG atlas.</summary>
        public sealed class Atlas
        {
            /// <summary>Atlas name (the game texture's, made unique) and the game texture it came from.</summary>
            public string Name = "", Source = "";
            /// <summary>Size, pixels; grid cell (0 when the icons differ in size).</summary>
            public int Width, Height, CellWidth, CellHeight;
            /// <summary>FNV-1a of the PNG, 8 hex digits.</summary>
            public string Hash = "";
            /// <summary>PNG size, bytes.</summary>
            public long Bytes;
            /// <summary>The PNG file (not in the text).</summary>
            public string File;
        }

        /// <summary>One icon in an atlas.</summary>
        public sealed class Sprite
        {
            /// <summary>Key (see the class), atlas name, the game sprite / object it came from.</summary>
            public string Key = "", Atlas = "", Source = "";
            /// <summary>Rectangle in the atlas, pixels, top-left origin.</summary>
            public int X, Y, W, H;
            /// <summary>KSP's index (MapNode.iconSprites) or -1.</summary>
            public int Index = -1;
            /// <summary>RRGGBBAA.</summary>
            public string Tint = "ffffffff";
        }

        /// <summary>The NavBall marker keys, as the HMI names its markers.</summary>
        public static readonly string[] NavballKeys =
        {
            "prograde", "retrograde", "normal", "anti_normal", "radial", "anti_radial", "target", "anti_target", "maneuver", "level"
        };

        /// <summary>
        /// KSP 1.12's MapNode.GetIconIndex, read from its IL (2026-12-04): the icon index per map key. GameArt asks the
        /// running game's own GetIconIndex first and uses this only when that fails.
        /// </summary>
        public static readonly Dictionary<string, int> KspIconIndex = new Dictionary<string, int>
        {
            { "map.vessel.debris", 7 }, { "map.vessel.space_object", 21 }, { "map.vessel.unknown", 22 }, { "map.vessel.probe", 18 },
            { "map.vessel.relay", 24 }, { "map.vessel.rover", 19 }, { "map.vessel.lander", 14 }, { "map.vessel.ship", 20 },
            { "map.vessel.plane", 23 }, { "map.vessel.station", 0 }, { "map.vessel.base", 5 }, { "map.vessel.eva", 13 },
            { "map.vessel.flag", 11 }, { "map.vessel.deployed_science_controller", 28 }, { "map.vessel.deployed_science_part", 22 },
            { "map.vessel.dropped_part", 22 }, { "map.vessel.deployed_ground_part", 29 },
            { "map.generic", 16 }, { "map.body", 6 }, { "map.node", 15 }, { "map.pe", 17 }, { "map.ap", 2 }, { "map.an", 1 },
            { "map.dn", 8 }, { "map.approach", 3 }, { "map.approach_target", 4 }, { "map.intersect", 3 }, { "map.intersect_target", 4 },
            { "map.encounter", 9 }, { "map.escape", 10 }, { "map.impact", 12 }, { "map.launch_site", 25 }, { "map.runway", 26 },
            { "map.ksc", 27 },
        };

        /// <summary>A colour (channels 0..1) as RRGGBBAA.</summary>
        public static string Tint(double r, double g, double b, double a)
        {
            Func<double, string> c = x => ((int)Math.Round(Math.Max(0, Math.Min(1, double.IsNaN(x) ? 1 : x)) * 255)).ToString("x2", CultureInfo.InvariantCulture);
            return c(r) + c(g) + c(b) + c(a);
        }

        /// <summary>The atlas's grid: the common size of its sprites, or 0 x 0.</summary>
        public static void Cell(IEnumerable<Sprite> sprites, string atlas, out int w, out int h)
        {
            w = h = -1;
            foreach (Sprite s in sprites)
            {
                if (s.Atlas != atlas) continue;
                if (w < 0) { w = s.W; h = s.H; }
                else if (w != s.W || h != s.H) { w = h = 0; return; }
            }
            if (w < 0) w = h = 0;
        }

        /// <summary>The text of KSPHMIBodies.GameArt (atlases by name, sprites by key).</summary>
        public static string Describe(IEnumerable<Atlas> atlases, IEnumerable<Sprite> sprites)
        {
            var a = new List<Atlas>(atlases);
            a.Sort((x, y) => string.CompareOrdinal(x.Name, y.Name));
            var s = new List<Sprite>(sprites);
            s.Sort((x, y) => string.CompareOrdinal(x.Key, y.Key));
            var sb = new StringBuilder("v1 gameart\n");
            foreach (Atlas x in a)
                sb.Append("atlas ").Append(E(x.Name)).Append(' ').Append(x.Width).Append(' ').Append(x.Height).Append(' ').Append(x.Hash)
                  .Append(' ').Append(x.Bytes).Append(' ').Append(x.CellWidth).Append(' ').Append(x.CellHeight).Append(' ').Append(E(x.Source)).Append('\n');
            foreach (Sprite x in s)
                sb.Append("sprite ").Append(E(x.Key)).Append(' ').Append(E(x.Atlas)).Append(' ').Append(x.X).Append(' ').Append(x.Y).Append(' ')
                  .Append(x.W).Append(' ').Append(x.H).Append(' ').Append(x.Index).Append(' ').Append(x.Tint).Append(' ').Append(E(x.Source)).Append('\n');
            return sb.ToString();
        }

        /// <summary>Read a GameArt text back (the plugin's saved PluginData/GameArt/gameart.txt). False when not v1.</summary>
        public static bool Parse(string text, List<Atlas> atlases, List<Sprite> sprites)
        {
            if (text == null) return false;
            string[] lines = text.Replace("\r\n", "\n").Split('\n');
            if (lines.Length == 0 || lines[0] != "v1 gameart") return false;
            for (int i = 1; i < lines.Length; ++i)
            {
                string[] w = lines[i].Split(' ');
                try
                {
                    if (w[0] == "atlas" && w.Length >= 9)
                        atlases.Add(new Atlas
                        {
                            Name = U(w[1]), Width = I(w[2]), Height = I(w[3]), Hash = w[4], Bytes = long.Parse(w[5], CultureInfo.InvariantCulture),
                            CellWidth = I(w[6]), CellHeight = I(w[7]), Source = U(w[8])
                        });
                    else if (w[0] == "sprite" && w.Length >= 10)
                        sprites.Add(new Sprite
                        {
                            Key = U(w[1]), Atlas = U(w[2]), X = I(w[3]), Y = I(w[4]), W = I(w[5]), H = I(w[6]), Index = I(w[7]), Tint = w[8],
                            Source = U(w[9])
                        });
                }
                catch (FormatException)
                {
                    return false;
                }
            }
            return true;
        }

        /// <summary>KSPHMIBodies.GameArtPart, format v1: "v1 hash total offset base64".</summary>
        public static string Part(string hash, long total, long offset, byte[] chunk, int count)
        {
            return "v1 " + hash + " " + total + " " + offset + " " + Convert.ToBase64String(chunk, 0, count);
        }

        /// <summary>The atlas file in `folder`: escaped name and hash.</summary>
        public static string AtlasFile(string folder, string name, string hash)
        {
            return Path.Combine(folder, Uri.EscapeDataString(name) + "-" + hash + ".png");
        }

        /// <summary>The bounding box (top-left origin, exclusive right / bottom) of rectangles, clamped to w x h.</summary>
        public static void Bounds(IList<int[]> rects, int w, int h, out int x0, out int y0, out int x1, out int y1)
        {
            x0 = w; y0 = h; x1 = 0; y1 = 0;
            foreach (int[] r in rects)
            {
                x0 = Math.Min(x0, Math.Max(0, r[0]));
                y0 = Math.Min(y0, Math.Max(0, r[1]));
                x1 = Math.Max(x1, Math.Min(w, r[0] + r[2]));
                y1 = Math.Max(y1, Math.Min(h, r[1] + r[3]));
            }
            if (x1 <= x0 || y1 <= y0) x0 = y0 = x1 = y1 = 0;
        }

        private static string E(string s)
        {
            return string.IsNullOrEmpty(s) ? "-" : Uri.EscapeDataString(s);
        }

        private static string U(string s)
        {
            return s == "-" ? "" : Uri.UnescapeDataString(s);
        }

        private static int I(string s)
        {
            return int.Parse(s, NumberStyles.Integer, CultureInfo.InvariantCulture);
        }
    }
}
