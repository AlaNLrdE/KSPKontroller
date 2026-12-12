using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The Pi HMI's SCANSAT flight scene (user, 2026-12-12: "a Scansat screen with all of its features to discover
    /// points of interest in the map ... the map rendered in the HMI screen, similar to how SCANsat's map is displayed
    /// in game"): the texts KSPHMIFlight serves for it, without game types (ScansatBridge reads SCANsat by reflection
    /// and fills these classes). Shared fixtures: hmi-cpp/tests/data/scansat_report_v1.txt, scansat_site_v1.txt and
    /// scansat_map_v1.txt (synthetic, never game data).
    ///
    /// KSPHMIFlight.ScansatReport(), format v1, lines separated by "\n", words by one space, text percent-encoded
    /// (ShipReportFormat.Escape; "-" for empty), numbers invariant:
    ///   v1 scansat state=STATE version=V body=NAME ut=SECONDS      STATE ok, missing (SCANsat not installed),
    ///                                                            nobody (no active vessel) or error:TEXT
    ///   vessel name=NAME lat=DEG lon=DEG alt=M                   the active vessel over its body
    ///   coverage alt_lo=P alt_hi=P visual_lo=P biome=P anomaly=P anomaly_detail=P visual_hi=P resource_lo=P resource_hi=P
    ///                                                            percent of the body scanned per SCANsat data type
    ///   legend min=M max=M clamp=M|- colors=RRGGBB,...           the body's altimetry colours (SCANsat's terrain
    ///                                                            config and palette), for the HMI's legend bar
    ///   resource name=NAME display=TEXT                          one per resource SCANsat can map (first: default)
    ///   scanner name=TEXT types=a,b fov=DEG min=M best=M max=M state=S light=0|1
    ///                                                            S off, too_low, too_high, ok (min..best),
    ///                                                            ideal (best..max), dark (needs daylight)
    ///   anomaly name=TEXT lat=DEG lon=DEG state=detected|identified   SCANsat's known anomalies (name "-" until
    ///                                                            identified by an anomaly detail scan)
    ///   waypoint name=TEXT lat=DEG lon=DEG target=0|1             SCANsat's waypoints; target=1 its landing target
    /// Types (scanner types=, covered=): alt_lo, alt_hi, visual_lo, biome, anomaly, anomaly_detail, visual_hi,
    /// resource_lo, resource_hi.
    ///
    /// KSPHMIFlight.ScansatSite(lat, lon), format v1, one line: "v1 site lat=DEG lon=DEG covered=a,b elevation=M
    /// slope=DEG biome=TEXT resource=NAME:PERCENT"; a value is left out where SCANsat has not scanned it (as SCANsat's
    /// own readouts do).
    ///
    /// KSPHMIFlight.ScansatMap(request): the request is "key=value" words: body type (altimetry, slope, biome,
    /// visual) projection (rect, kavrayskiy, polar) width height (pixels) color (0|1) resource (NAME or -) lat lon
    /// (centre) zoom (1 = the whole body). Replies: "v1 pending progress=0..1" while SCANsat draws (ask again),
    /// "v1 map hash=H width=W height=H bytes=N" (the PNG, fetched with ScansatMapPart), "v1 none reason=TEXT".
    /// KSPHMIFlight.ScansatMapPart(hash, offset): GameArtFormat.Part's "v1 HASH TOTAL OFFSET base64", "" when that
    /// map is gone (ask ScansatMap again). Readers ignore unknown lines and words.
    ///
    /// KSPHMIFlight.ScansatAction(command): "target.set LAT LON" or "target.clear" (SCANsat's landing target): "ok",
    /// "off" (HmiScansatTarget is not 1 in config.xml), "unavailable" or "invalid".
    /// </summary>
    public static class ScansatFormat
    {
        /// <summary>SCANtype bits, in the report's order, with their report names.</summary>
        public static readonly int[] TypeBits = { 1, 2, 4, 8, 16, 32, 64, 128, 256 };
        public static readonly string[] TypeNames =
            { "alt_lo", "alt_hi", "visual_lo", "biome", "anomaly", "anomaly_detail", "visual_hi", "resource_lo", "resource_hi" };

        /// <summary>The map types and projections, as SCANsat's enums number them.</summary>
        public static readonly string[] MapTypes = { "altimetry", "slope", "biome", "visual" };
        public static readonly string[] Projections = { "rect", "kavrayskiy", "polar" };

        /// <summary>Largest map side the plugin draws, pixels.</summary>
        public const int MaxSide = 1440;

        public sealed class Scanner
        {
            public string Name = "";
            public int Types;
            public double Fov, Min, Best, Max;
            public string State = "off";
            public bool NeedsLight;
        }

        public sealed class Anomaly
        {
            public string Name = "";
            public double Lat, Lon;
            public bool Identified;
        }

        public sealed class Waypoint
        {
            public string Name = "";
            public double Lat, Lon;
            public bool Target;
        }

        public sealed class Resource
        {
            public string Name = "", Display = "";
        }

        public sealed class Report
        {
            public string State = "ok", Version = "", Body = "", Vessel = "";
            public double Ut, Lat, Lon, Alt;
            public bool HasVessel;
            /// <summary>Percent scanned, by TypeBits order (NaN: unknown).</summary>
            public double[] Coverage = new double[9];
            public double LegendMin, LegendMax;
            public double? LegendClamp;
            public List<string> LegendColors = new List<string>();  // RRGGBB
            public List<Resource> Resources = new List<Resource>();
            public List<Scanner> Scanners = new List<Scanner>();
            public List<Anomaly> Anomalies = new List<Anomaly>();
            public List<Waypoint> Waypoints = new List<Waypoint>();
        }

        public sealed class Site
        {
            public double Lat, Lon;
            public int Covered;
            public double? Elevation, Slope, ResourcePercent;
            public string Biome, Resource;
        }

        /// <summary>A parsed ScansatMap request; Key is its normalized text (the cache key).</summary>
        public sealed class MapRequest
        {
            public string Body = "";
            public int Type, Projection;
            public int Width = 720, Height = 360;
            public bool Color = true;
            public string Resource = "";
            public double Lat, Lon, Zoom = 1;
            public string Key = "";
        }

        public static string N(double v, int decimals)
        {
            if (double.IsNaN(v) || double.IsInfinity(v)) return "-";
            // + 0.0 turns a rounded -0 into 0, so no "-0" reaches the report.
            return (Math.Round(v, decimals) + 0.0).ToString("0." + new string('#', Math.Max(1, decimals)), CultureInfo.InvariantCulture);
        }

        private static string E(string s)
        {
            return string.IsNullOrEmpty(s) ? "-" : ShipReportFormat.Escape(s);
        }

        /// <summary>"alt_lo,biome" for SCANtype bits; "-" for none.</summary>
        public static string Types(int bits)
        {
            var names = new List<string>();
            for (int i = 0; i < TypeBits.Length; ++i)
                if ((bits & TypeBits[i]) != 0) names.Add(TypeNames[i]);
            return names.Count == 0 ? "-" : string.Join(",", names.ToArray());
        }

        /// <summary>A scanner's state from the vessel's altitude over its band (SCANsat's own rules: under min or over
        /// max nothing is scanned; between best and max the full field of view).</summary>
        public static string ScannerState(bool scanning, double alt, double min, double best, double max, bool needsLight, bool lit)
        {
            if (!scanning) return "off";
            if (alt < min) return "too_low";
            if (alt > max) return "too_high";
            if (needsLight && !lit) return "dark";
            return alt >= best ? "ideal" : "ok";
        }

        /// <summary>KSPHMIFlight.ScansatReport, format v1.</summary>
        public static string Format(Report r)
        {
            var sb = new StringBuilder();
            sb.Append("v1 scansat state=").Append(E(r.State)).Append(" version=").Append(E(r.Version))
              .Append(" body=").Append(E(r.Body)).Append(" ut=").Append(N(r.Ut, 1)).Append('\n');
            if (r.State != "ok") return sb.ToString();
            if (r.HasVessel)
                sb.Append("vessel name=").Append(E(r.Vessel)).Append(" lat=").Append(N(r.Lat, 4)).Append(" lon=").Append(N(r.Lon, 4))
                  .Append(" alt=").Append(N(r.Alt, 0)).Append('\n');
            sb.Append("coverage");
            for (int i = 0; i < TypeNames.Length; ++i)
                sb.Append(' ').Append(TypeNames[i]).Append('=').Append(N(i < r.Coverage.Length ? r.Coverage[i] : double.NaN, 1));
            sb.Append('\n');
            if (r.LegendColors.Count > 1)
                sb.Append("legend min=").Append(N(r.LegendMin, 0)).Append(" max=").Append(N(r.LegendMax, 0))
                  .Append(" clamp=").Append(r.LegendClamp.HasValue ? N(r.LegendClamp.Value, 0) : "-")
                  .Append(" colors=").Append(string.Join(",", r.LegendColors.ToArray())).Append('\n');
            foreach (Resource x in r.Resources)
                sb.Append("resource name=").Append(E(x.Name)).Append(" display=").Append(E(x.Display)).Append('\n');
            foreach (Scanner s in r.Scanners)
                sb.Append("scanner name=").Append(E(s.Name)).Append(" types=").Append(Types(s.Types)).Append(" fov=").Append(N(s.Fov, 2))
                  .Append(" min=").Append(N(s.Min, 0)).Append(" best=").Append(N(s.Best, 0)).Append(" max=").Append(N(s.Max, 0))
                  .Append(" state=").Append(s.State).Append(" light=").Append(s.NeedsLight ? 1 : 0).Append('\n');
            foreach (Anomaly a in r.Anomalies)
                sb.Append("anomaly name=").Append(a.Identified ? E(a.Name) : "-").Append(" lat=").Append(N(a.Lat, 4))
                  .Append(" lon=").Append(N(a.Lon, 4)).Append(" state=").Append(a.Identified ? "identified" : "detected").Append('\n');
            foreach (Waypoint w in r.Waypoints)
                sb.Append("waypoint name=").Append(E(w.Name)).Append(" lat=").Append(N(w.Lat, 4)).Append(" lon=").Append(N(w.Lon, 4))
                  .Append(" target=").Append(w.Target ? 1 : 0).Append('\n');
            return sb.ToString();
        }

        /// <summary>KSPHMIFlight.ScansatSite, format v1.</summary>
        public static string FormatSite(Site s)
        {
            var sb = new StringBuilder("v1 site lat=");
            sb.Append(N(s.Lat, 4)).Append(" lon=").Append(N(s.Lon, 4)).Append(" covered=").Append(Types(s.Covered));
            if (s.Elevation.HasValue) sb.Append(" elevation=").Append(N(s.Elevation.Value, 0));
            if (s.Slope.HasValue) sb.Append(" slope=").Append(N(s.Slope.Value, 1));
            if (!string.IsNullOrEmpty(s.Biome)) sb.Append(" biome=").Append(E(s.Biome));
            if (!string.IsNullOrEmpty(s.Resource) && s.ResourcePercent.HasValue)
                sb.Append(" resource=").Append(E(s.Resource)).Append(':').Append(N(s.ResourcePercent.Value, 2));
            return sb.ToString();
        }

        public static string Pending(double progress)
        {
            return "v1 pending progress=" + N(Math.Max(0, Math.Min(1, progress)), 2);
        }

        public static string Ready(string hash, int width, int height, long bytes)
        {
            return "v1 map hash=" + hash + " width=" + width + " height=" + height + " bytes=" + bytes;
        }

        public static string None(string reason)
        {
            return "v1 none reason=" + E(reason);
        }

        /// <summary>Parse a ScansatMap request; false (with `why`) for anything outside the format.</summary>
        public static bool ParseRequest(string text, out MapRequest req, out string why)
        {
            req = new MapRequest();
            why = "";
            if (string.IsNullOrEmpty(text) || text.Length > 400) { why = "empty request"; return false; }
            foreach (string word in text.Split(' '))
            {
                if (word.Length == 0) continue;
                int eq = word.IndexOf('=');
                if (eq <= 0) { why = "bad word " + word; return false; }
                string k = word.Substring(0, eq), v = Uri.UnescapeDataString(word.Substring(eq + 1));
                double d;
                switch (k)
                {
                    case "body": req.Body = v; break;
                    case "type": req.Type = Array.IndexOf(MapTypes, v); if (req.Type < 0) { why = "unknown type " + v; return false; } break;
                    case "projection": req.Projection = Array.IndexOf(Projections, v); if (req.Projection < 0) { why = "unknown projection " + v; return false; } break;
                    case "width": if (!int.TryParse(v, NumberStyles.Integer, CultureInfo.InvariantCulture, out req.Width)) { why = "bad width"; return false; } break;
                    case "height": if (!int.TryParse(v, NumberStyles.Integer, CultureInfo.InvariantCulture, out req.Height)) { why = "bad height"; return false; } break;
                    case "color": req.Color = v != "0"; break;
                    case "resource": req.Resource = v == "-" ? "" : v; break;
                    case "lat": if (!double.TryParse(v, NumberStyles.Float, CultureInfo.InvariantCulture, out d)) { why = "bad lat"; return false; } req.Lat = d; break;
                    case "lon": if (!double.TryParse(v, NumberStyles.Float, CultureInfo.InvariantCulture, out d)) { why = "bad lon"; return false; } req.Lon = d; break;
                    case "zoom": if (!double.TryParse(v, NumberStyles.Float, CultureInfo.InvariantCulture, out d)) { why = "bad zoom"; return false; } req.Zoom = d; break;
                    default: break;  // unknown words are ignored, so a later word is no format change
                }
            }
            if (req.Body.Length == 0) { why = "no body"; return false; }
            if (req.Width < 16 || req.Height < 16 || req.Width > MaxSide || req.Height > MaxSide) { why = "size out of range"; return false; }
            if (double.IsNaN(req.Lat) || double.IsNaN(req.Lon) || Math.Abs(req.Lat) > 90) { why = "centre out of range"; return false; }
            if (double.IsNaN(req.Zoom) || req.Zoom < 1 || req.Zoom > 1000) { why = "zoom out of range"; return false; }
            req.Lon = ((req.Lon + 180) % 360 + 360) % 360 - 180;
            req.Key = "body=" + E(req.Body) + " type=" + MapTypes[req.Type] + " projection=" + Projections[req.Projection] +
                      " width=" + req.Width + " height=" + req.Height + " color=" + (req.Color ? 1 : 0) +
                      " resource=" + E(req.Resource) + " lat=" + N(req.Lat, 3) + " lon=" + N(req.Lon, 3) + " zoom=" + N(req.Zoom, 2);
            return true;
        }

        /// <summary>The target command of ScansatAction: true with the position for "target.set LAT LON", true with
        /// `clear` for "target.clear"; false for anything else.</summary>
        public static bool ParseAction(string text, out bool clear, out double lat, out double lon)
        {
            clear = false; lat = lon = 0;
            if (text == "target.clear") { clear = true; return true; }
            string[] w = (text ?? "").Split(' ');
            if (w.Length != 3 || w[0] != "target.set") return false;
            if (!double.TryParse(w[1], NumberStyles.Float, CultureInfo.InvariantCulture, out lat) ||
                !double.TryParse(w[2], NumberStyles.Float, CultureInfo.InvariantCulture, out lon)) return false;
            if (double.IsNaN(lat) || double.IsNaN(lon) || Math.Abs(lat) > 90 || Math.Abs(lon) > 360) return false;
            lon = ((lon + 180) % 360 + 360) % 360 - 180;
            return true;
        }

        /// <summary>RRGGBB of a colour with 0..1 channels.</summary>
        public static string Hex(double r, double g, double b)
        {
            Func<double, int> c = x => Math.Max(0, Math.Min(255, (int)Math.Round(x * 255)));
            return c(r).ToString("x2") + c(g).ToString("x2") + c(b).ToString("x2");
        }
    }
}
