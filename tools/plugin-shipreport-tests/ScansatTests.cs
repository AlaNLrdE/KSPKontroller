// The SCANSAT texts v1 (KSPSerialIO.Hmi ScansatFormat) against hmi-cpp/tests/data/scansat_report_v1.txt and
// scansat_site_v1.txt, the fixtures the Pi's parser (hmi-cpp/tests/test_core.cpp) and kspsim
// (tools/kspsim/test_kspsim.py) read too; and the config.xml switch of SET TARGET (KSPSerialIO.HmiScansatTarget).
using System.IO;
using KSPSerialIO;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    /// <summary>The fixture's game (synthetic): a polar orbiter over Kerbin with two scanners.</summary>
    public static ScansatFormat.Report SampleScansat()
    {
        var r = new ScansatFormat.Report
        {
            Version = "22.1", Body = "Kerbin", Ut = 5012345.67, HasVessel = true, Vessel = "Scan Sat 1",
            Lat = 12.345671, Lon = -74.557123, Alt = 312456.4,
            Coverage = new[] { 100, 100, 87.3, 64.5, 100, 12, 0, 45.678, double.NaN },
            LegendMin = -1500, LegendMax = 6500, LegendClamp = 0,
        };
        r.LegendColors.AddRange(new[] { "35063e", "0485d1", "4b5d16", "ffff14", "e50000", "c20078", "ffffff" });
        r.Resources.Add(new ScansatFormat.Resource { Name = "Ore", Display = "Ore" });
        r.Resources.Add(new ScansatFormat.Resource { Name = "LqdHeavyWater", Display = "Heavy Water" });
        r.Scanners.Add(new ScansatFormat.Scanner
        {
            Name = "SCAN RADAR Altimetry Sensor", Types = 1, Fov = 5, Min = 5000, Best = 70000, Max = 500000,
            State = ScansatFormat.ScannerState(true, 312456, 5000, 70000, 500000, false, false),
        });
        r.Scanners.Add(new ScansatFormat.Scanner
        {
            Name = "SCAN Multispectral Sensor", Types = 4 | 8 | 16, Fov = 4, Min = 5000, Best = 250000, Max = 500000,
            NeedsLight = true, State = ScansatFormat.ScannerState(true, 312456, 5000, 250000, 500000, true, true),
        });
        r.Anomalies.Add(new ScansatFormat.Anomaly { Name = "KSC", Lat = 0.10234, Lon = -74.57512, Identified = true });
        r.Anomalies.Add(new ScansatFormat.Anomaly { Name = "Monolith", Lat = 20.67351, Lon = -146.42238 });
        r.Waypoints.Add(new ScansatFormat.Waypoint { Name = "HMI target", Lat = -0.09721, Lon = -74.55771, Target = true });
        r.Waypoints.Add(new ScansatFormat.Waypoint { Name = "Survey Site Alpha", Lat = 8.25, Lon = -120.5 });
        return r;
    }

    private static void Scansat(string root)
    {
        string data = Path.Combine(root, "hmi-cpp", "tests", "data");
        string fixture = File.ReadAllText(Path.Combine(data, "scansat_report_v1.txt")).Replace("\r\n", "\n");
        string text = ScansatFormat.Format(SampleScansat());
        Check(text == fixture, "scansat report differs from scansat_report_v1.txt:\n" + text);
        Check(ScansatFormat.Format(new ScansatFormat.Report { State = "missing" }) == "v1 scansat state=missing version=- body=- ut=0\n",
              "without SCANsat only the first line");

        string site = File.ReadAllText(Path.Combine(data, "scansat_site_v1.txt")).Replace("\r\n", "\n").TrimEnd('\n');
        var s = new ScansatFormat.Site
        {
            Lat = -0.09721, Lon = -74.55771, Covered = 1 | 2 | 4 | 8, Elevation = 64.4, Slope = 1.84, Biome = "Shores",
            Resource = "Ore", ResourcePercent = 3.2149,
        };
        Check(ScansatFormat.FormatSite(s) == site, "scansat site differs from scansat_site_v1.txt:\n" + ScansatFormat.FormatSite(s));
        Check(ScansatFormat.FormatSite(new ScansatFormat.Site { Lat = 1, Lon = 2 }) == "v1 site lat=1 lon=2 covered=-",
              "an unscanned site has no values");

        // Scanner states, SCANsat's bands: nothing under min or over max, the full field of view from best on.
        Check(ScansatFormat.ScannerState(false, 100000, 5000, 70000, 500000, false, true) == "off", "scanner off");
        Check(ScansatFormat.ScannerState(true, 4000, 5000, 70000, 500000, false, true) == "too_low", "too low");
        Check(ScansatFormat.ScannerState(true, 600000, 5000, 70000, 500000, false, true) == "too_high", "too high");
        Check(ScansatFormat.ScannerState(true, 60000, 5000, 70000, 500000, false, true) == "ok", "under best");
        Check(ScansatFormat.ScannerState(true, 60000, 5000, 70000, 500000, true, false) == "dark", "needs daylight");
        Check(ScansatFormat.Types(0) == "-" && ScansatFormat.Types(1 | 256) == "alt_lo,resource_hi", "type names");
        Check(ScansatFormat.N(-0.00001, 4) == "0" && ScansatFormat.N(double.NaN, 1) == "-", "no negative zero, - for NaN");

        // Map requests: normalized into the cache key, and refused outside the format.
        ScansatFormat.MapRequest req;
        string why;
        Check(ScansatFormat.ParseRequest("body=Kerbin type=biome projection=polar width=720 height=360 color=0 resource=Ore lat=10 lon=190 zoom=2 future=1",
                                         out req, out why) &&
              req.Type == 2 && req.Projection == 2 && !req.Color && req.Resource == "Ore" && req.Lon == -170 && req.Zoom == 2 &&
              req.Key == "body=Kerbin type=biome projection=polar width=720 height=360 color=0 resource=Ore lat=10 lon=-170 zoom=2",
              "map request parsed and normalized: " + why + " " + (req != null ? req.Key : ""));
        Check(ScansatFormat.ParseRequest("body=The%20Mun", out req, out why) && req.Body == "The Mun" && req.Type == 0 &&
              req.Width == 720 && req.Zoom == 1 && req.Key.StartsWith("body=The%20Mun type=altimetry projection=rect"),
              "map request defaults");
        foreach (string bad in new[] { "", "type=altimetry", "body=Kerbin type=heat", "body=Kerbin projection=globe",
                                       "body=Kerbin width=8", "body=Kerbin width=2000", "body=Kerbin lat=91",
                                       "body=Kerbin zoom=0.5", "body=Kerbin width=abc", "body=Kerbin junk" })
            Check(!ScansatFormat.ParseRequest(bad, out req, out why), "bad map request refused: " + bad);
        Check(ScansatFormat.Pending(1.5) == "v1 pending progress=1" &&
              ScansatFormat.Ready("0a1b2c3d", 720, 360, 51234) == "v1 map hash=0a1b2c3d width=720 height=360 bytes=51234" &&
              ScansatFormat.None("no map") == "v1 none reason=no%20map", "map replies");

        // SET TARGET's command, and its config.xml switch (off unless 1; shipped 0).
        bool clear;
        double lat, lon;
        Check(ScansatFormat.ParseAction("target.set -0.0972 285.4423", out clear, out lat, out lon) && !clear &&
              lat == -0.0972 && System.Math.Abs(lon + 74.5577) < 1e-9, "target.set parsed, longitude wrapped");
        Check(ScansatFormat.ParseAction("target.clear", out clear, out lat, out lon) && clear, "target.clear");
        foreach (string bad in new[] { "", "target.set", "target.set 91 0", "target.set a b", "target.go 1 2", "target.set 1 2 3" })
            Check(!ScansatFormat.ParseAction(bad, out clear, out lat, out lon), "bad action refused: " + bad);
        Check(!HmiScansatTarget.Enabled(HmiScansatTarget.Default) && HmiScansatTarget.Enabled(1) &&
              !HmiScansatTarget.Enabled(0) && !HmiScansatTarget.Enabled(2), "SET TARGET only with 1");
        string shipped = File.ReadAllText(Path.Combine(root, "KSPSerialIO", "config.xml"));
        Check(shipped.Contains("<int name=\"" + HmiScansatTarget.ConfigKey + "\">0</int>"), "shipped config.xml keeps SET TARGET off");
    }
}
