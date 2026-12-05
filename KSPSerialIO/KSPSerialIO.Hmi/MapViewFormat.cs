using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The MAP VIEW report format v1 (docs/hmi.rst "MAP VIEW scene"; user, 2026-12-04): what KSP's map view shows, so
    /// the Pi can draw the same picture and rotate it. Plain C# without game types, so tools/plugin-shipreport-tests
    /// checks it against hmi-cpp/tests/data/map_view_v1.txt, the fixture the Pi parser, its --demo and kspsim share.
    /// MapViewReport fills it from the game.
    ///
    /// Every vector is in KSP's inertial frame (the frame orbital elements are defined in: right-handed, z towards
    /// the bodies' north poles), metres or unit vectors. Bodies' positions are relative to the Sun, a vessel's to
    /// its body, the camera's eye to its pivot. Orbits carry KSP's own elements plus their plane: p (towards
    /// periapsis) and q (90 degrees ahead in the direction of motion), so a reader places an orbit without knowing
    /// KSP's angle conventions: position(nu) = r(nu) (cos nu p + sin nu q), mean anomaly(t) = mna + n (t - epoch),
    /// n = sqrt(mu / |sma|^3) with the reference body's mu (sma &lt; 0: hyperbolic, mean anomaly e sinh H - H).
    /// Lines, words separated by one space; names percent-encoded UTF-8 (ShipReportFormat.Escape); "-" = none:
    ///   v=1 rev=N ut=UT warp=RATE paused=0|1 scene=flight sun=NAME filter=MASK build_ms=MS
    ///   colors patch=RRGGBB,... target=RRGGBB,...        MapView.PatchColors / TargetPatchColors
    ///   camera focus=NAME kind=body|vessel|node|other map=0|1 [framing=map] fov=DEG distance=SCALED hdg=DEG pitch=DEG
    ///          pivot=X,Y,Z eye=X,Y,Z fwd=X,Y,Z up=X,Y,Z           PlanetariumCamera; pivot relative to the Sun
    ///   body name= parent=NAME|- radius= mu= soi= atmo= color=RRGGBB spin=RAD/S north= lon0= lon90= u0= u90=
    ///        [fade=LOW,HIGH] pos= orbit=0|1 [ORBIT]                 lon0 / lon90: surface directions of longitude 0 /
    ///                                                               90 at the equator; u0 / u90: texture u there;
    ///                                                               color: OrbitRendererBase.nodeColor (the line
    ///                                                               is half of it); fade: lower/upperCamVsSmaRatio
    ///                                                               when not KSP's 0.03,25 (the line shows while
    ///                                                               camera distance / |sma| lies between them)
    ///   vessel name= type= situation= body= active=0|1 target=0|1 shown=0|1 orbit=0|1 fixed=0|1 color= [fade=LOW,HIGH]
    ///          pos= [ORBIT]
    ///                                                               shown: KSP's map filter; fixed: on the ground,
    ///                                                               turning with the body
    ///   site kind=launch_site|runway|ksc|waypoint icon=ID name=NAME body=NAME lat=DEG lon=DEG alt=M color=RRGGBB
    ///        shown=0|1 surface=0|1                                 KSP's map markers on a body (0.19.23.0): launch
    ///                                                               sites, the runway, KSC, contract and custom
    ///                                                               waypoints (FinePrint.WaypointManager, where KSP
    ///                                                               keeps them all); icon: the waypoint's id
    ///                                                               (ContractDefs.sprites key); shown: KSP shows it
    ///                                                               now (its visible flag and the map's site filter)
    ///   patch plan=0|1 i=N start=UT end=UT|- from=WORD to=WORD color= dashed=0|1 approach=UT|- ORBIT
    ///                                                               plan=0: the vessel's own patches; plan=1: after
    ///                                                               the maneuver nodes. WORD: initial, final,
    ///                                                               encounter, escape, maneuver, impact
    ///   node i=N ut=UT dv=PROGRADE,NORMAL,RADIAL                   m/s
    ///   target kind=vessel|body|other name=NAME
    ///   ORBIT = body=NAME sma= ecc= inc= lan= argpe= mna= epoch= p=X,Y,Z q=X,Y,Z   (degrees, radians for mna)
    /// Readers ignore unknown words and lines, so later additions keep version 1.
    /// </summary>
    public static class MapViewFormat
    {
        /// <summary>Text format version, the first field of every report ("v=1").</summary>
        public const int Version = 1;

        /// <summary>A vector of three doubles (no Unity types here).</summary>
        public struct V3
        {
            /// <summary>Components.</summary>
            public double X, Y, Z;

            /// <summary>The vector (x, y, z).</summary>
            public V3(double x, double y, double z)
            {
                X = x;
                Y = y;
                Z = z;
            }
        }

        /// <summary>A KSP Orbit: its reference body, elements and plane.</summary>
        public sealed class OrbitData
        {
            /// <summary>Reference body name.</summary>
            public string Body = "";
            /// <summary>Semi-major axis (m, negative when hyperbolic), eccentricity.</summary>
            public double Sma, Ecc;
            /// <summary>Inclination, longitude of the ascending node, argument of periapsis (degrees).</summary>
            public double Inc, Lan, ArgPe;
            /// <summary>Mean anomaly (radians) at Epoch (UT).</summary>
            public double MeanAtEpoch, Epoch;
            /// <summary>Unit vectors towards periapsis and 90 degrees ahead of it.</summary>
            public V3 P, Q;
        }

        /// <summary>A celestial body.</summary>
        public sealed class BodyData
        {
            /// <summary>Name and the name of the body it orbits ("" for the Sun).</summary>
            public string Name = "", Parent = "";
            /// <summary>Radius (m), gravitational parameter, sphere of influence (m, 0 = unbounded), atmosphere depth.</summary>
            public double Radius, Mu, Soi, Atmosphere;
            /// <summary>Its orbit's colour in the map, RRGGBB.</summary>
            public string Color = "ffffff";
            /// <summary>Rotation rate (rad/s, eastwards).</summary>
            public double Spin;
            /// <summary>North pole, and the equator at longitude 0 and 90 (unit vectors, at the report's UT).</summary>
            public V3 North, Lon0, Lon90;
            /// <summary>Texture u of its map colour map at longitude 0 and 90 (NaN: unknown).</summary>
            public double U0 = double.NaN, U90 = double.NaN;
            /// <summary>Position relative to the Sun at the report's UT.</summary>
            public V3 Pos;
            /// <summary>KSP draws its orbit.</summary>
            public bool OrbitShown;
            /// <summary>OrbitRendererBase lower/upperCamVsSmaRatio.</summary>
            public double FadeLower = DefaultFadeLower, FadeUpper = DefaultFadeUpper;
            /// <summary>Its orbit (null for the Sun).</summary>
            public OrbitData Orbit;
        }

        /// <summary>A vessel (the active one, the target and the others KSP lists).</summary>
        public sealed class VesselData
        {
            /// <summary>Name, VesselType in snake case, situation in snake case, reference body.</summary>
            public string Name = "", Type = "unknown", Situation = "", Body = "";
            /// <summary>The active vessel; the target; passes KSP's map filter; KSP draws its orbit; on the ground.</summary>
            public bool Active, Target, Shown, OrbitShown, Fixed;
            /// <summary>Its orbit colour, RRGGBB.</summary>
            public string Color = "ffffff";
            /// <summary>OrbitRendererBase lower/upperCamVsSmaRatio.</summary>
            public double FadeLower = DefaultFadeLower, FadeUpper = DefaultFadeUpper;
            /// <summary>Position relative to its body at the report's UT.</summary>
            public V3 Pos;
            /// <summary>Its orbit (null on the ground).</summary>
            public OrbitData Orbit;
        }

        /// <summary>One patched-conic patch of the active vessel.</summary>
        public sealed class PatchData
        {
            /// <summary>After a maneuver node (the flight plan), else the vessel's own patches.</summary>
            public bool Plan;
            /// <summary>Index in its list (0 = the current patch, or the first one after the first node).</summary>
            public int Index;
            /// <summary>Start and end UT (End NaN: no end).</summary>
            public double Start, End = double.NaN;
            /// <summary>Transition words at its start and end.</summary>
            public string From = "initial", To = "final";
            /// <summary>The colour KSP draws it in, RRGGBB, and whether dashed.</summary>
            public string Color = "ffffff";
            /// <summary>Dashed line (KSP's dotted material).</summary>
            public bool Dashed;
            /// <summary>Closest approach to the target on this patch (NaN: none).</summary>
            public double Approach = double.NaN;
            /// <summary>The conic.</summary>
            public OrbitData Orbit;
        }

        /// <summary>A map marker fixed to a body: a launch site, the runway, KSC or a waypoint (0.19.23.0).</summary>
        public sealed class SiteData
        {
            /// <summary>launch_site, runway, ksc or waypoint; the waypoint's icon id; its name; its body.</summary>
            public string Kind = "waypoint", Icon = "", Name = "", Body = "";
            /// <summary>Latitude, longitude (degrees) and altitude above the body's radius (m).</summary>
            public double Lat, Lon, Alt;
            /// <summary>Its icon's colour, RRGGBB (white for sites).</summary>
            public string Color = "ffffff";
            /// <summary>KSP shows it now; it sits on the surface (else at its altitude).</summary>
            public bool Shown = true, Surface = true;
        }

        /// <summary>A maneuver node.</summary>
        public sealed class NodeData
        {
            /// <summary>Order in the flight plan.</summary>
            public int Index;
            /// <summary>Burn UT.</summary>
            public double Ut;
            /// <summary>Delta-v: prograde, normal, radial (m/s).</summary>
            public V3 Dv;
        }

        /// <summary>KSP's map camera.</summary>
        public sealed class CameraData
        {
            /// <summary>What it looks at and its kind (body, vessel, node, other).</summary>
            public string Focus = "", Kind = "other";
            /// <summary>The game is in the map view now.</summary>
            public bool Map;
            /// <summary>Outside the map: eye, forward and up are the framing KSP's map view opens with now (the
            /// heading, pitch, distance and focus MapView saved when the map was left), not the flight camera.
            /// Written as framing=map.</summary>
            public bool Framing;
            /// <summary>Vertical field of view (degrees), distance (scaled-space units), heading and pitch (degrees).</summary>
            public double Fov = 60, Distance, Heading, Pitch;
            /// <summary>Pivot relative to the Sun, eye relative to the pivot, forward and up unit vectors.</summary>
            public V3 Pivot, Eye, Forward, Up;
        }

        /// <summary>The whole report.</summary>
        public sealed class MapData
        {
            /// <summary>Grows when the report changes.</summary>
            public uint Rev;
            /// <summary>Universal time and time warp rate when built.</summary>
            public double Ut, Warp = 1;
            /// <summary>The game is paused.</summary>
            public bool Paused;
            /// <summary>Game scene word and the Sun's name.</summary>
            public string Scene = "flight", Sun = "Kerbol";
            /// <summary>KSP's map vessel filter (MapViewFiltering.VesselTypeFilter bits, -1 all).</summary>
            public int Filter = -1;
            /// <summary>Milliseconds the build took on Unity's thread.</summary>
            public double BuildMs;
            /// <summary>MapView.PatchColors and TargetPatchColors, RRGGBB.</summary>
            public readonly List<string> PatchColors = new List<string>(), TargetColors = new List<string>();
            /// <summary>The map camera (null: none).</summary>
            public CameraData Camera;
            /// <summary>Contents.</summary>
            public readonly List<BodyData> Bodies = new List<BodyData>();
            /// <summary>Vessels, the active one first.</summary>
            public readonly List<VesselData> Vessels = new List<VesselData>();
            /// <summary>Launch sites, KSC and waypoints (0.19.23.0).</summary>
            public readonly List<SiteData> Sites = new List<SiteData>();
            /// <summary>Patches: the vessel's own, then the flight plan's.</summary>
            public readonly List<PatchData> Patches = new List<PatchData>();
            /// <summary>Maneuver nodes in order.</summary>
            public readonly List<NodeData> Nodes = new List<NodeData>();
            /// <summary>The target ("" kind: none).</summary>
            public string TargetKind = "", TargetName = "";
        }

        /// <summary>A number with `decimals` decimals; "-" when not finite.</summary>
        public static string Num(double v, int decimals)
        {
            if (double.IsNaN(v) || double.IsInfinity(v)) return "-";
            string s = v.ToString("F" + decimals, CultureInfo.InvariantCulture);
            if (s.IndexOf('.') >= 0) s = s.TrimEnd('0').TrimEnd('.');
            return s == "-0" ? "0" : s;
        }

        /// <summary>"x,y,z" with `decimals` decimals.</summary>
        public static string Vec(V3 v, int decimals)
        {
            return Num(v.X, decimals) + "," + Num(v.Y, decimals) + "," + Num(v.Z, decimals);
        }

        private static string Flag(bool b)
        {
            return b ? "1" : "0";
        }

        private static string Hex(string rgb)
        {
            if (string.IsNullOrEmpty(rgb) || rgb.Length != 6) return "ffffff";
            foreach (char ch in rgb)
                if (!Uri.IsHexDigit(ch)) return "ffffff";
            return rgb.ToLowerInvariant();
        }

        /// <summary>A colour channel set (0..1 each) as RRGGBB.</summary>
        /// <summary>KSP's OrbitRendererBase defaults for lower/upperCamVsSmaRatio.</summary>
        public const double DefaultFadeLower = 0.03, DefaultFadeUpper = 25;

        private static void Fade(StringBuilder sb, double lower, double upper)
        {
            if (Math.Abs(lower - DefaultFadeLower) < 1e-6 && Math.Abs(upper - DefaultFadeUpper) < 1e-4) return;
            sb.Append(" fade=").Append(Num(lower, 6)).Append(',').Append(Num(upper, 4));
        }

        public static string Color(double r, double g, double b)
        {
            Func<double, int> c = x => (int)Math.Round(Math.Max(0, Math.Min(1, double.IsNaN(x) ? 0 : x)) * 255);
            return c(r).ToString("x2", CultureInfo.InvariantCulture) + c(g).ToString("x2", CultureInfo.InvariantCulture) +
                   c(b).ToString("x2", CultureInfo.InvariantCulture);
        }

        /// <summary>KSP's Orbit.PatchTransitionType name as the report's word.</summary>
        public static string Transition(string name)
        {
            return string.IsNullOrEmpty(name) ? "final" : name.ToLowerInvariant();
        }

        /// <summary>A CamelCase enum name (VesselType, Vessel.Situations) in snake case: SpaceObject -> space_object,
        /// EVA -> eva, PRELAUNCH -> prelaunch.</summary>
        public static string Snake(string name)
        {
            if (string.IsNullOrEmpty(name)) return "unknown";
            var sb = new StringBuilder();
            for (int i = 0; i < name.Length; ++i)
            {
                char ch = name[i];
                bool upper = char.IsUpper(ch);
                if (upper && i > 0 && (char.IsLower(name[i - 1]) || (i + 1 < name.Length && char.IsLower(name[i + 1]) &&
                                                                    char.IsUpper(name[i - 1]))))
                    sb.Append('_');
                sb.Append(char.ToLowerInvariant(ch));
            }
            return sb.ToString();
        }

        private static void Orbit(StringBuilder sb, OrbitData o)
        {
            sb.Append(" body=").Append(ShipReportFormat.Escape(o.Body))
              .Append(" sma=").Append(Num(o.Sma, 1))
              .Append(" ecc=").Append(Num(o.Ecc, 10))
              .Append(" inc=").Append(Num(o.Inc, 6))
              .Append(" lan=").Append(Num(o.Lan, 6))
              .Append(" argpe=").Append(Num(o.ArgPe, 6))
              .Append(" mna=").Append(Num(o.MeanAtEpoch, 9))
              .Append(" epoch=").Append(Num(o.Epoch, 3))
              .Append(" p=").Append(Vec(o.P, 9))
              .Append(" q=").Append(Vec(o.Q, 9));
        }

        /// <summary>The camera line (no newline).</summary>
        public static string CameraLine(CameraData c)
        {
            var sb = new StringBuilder("camera");
            sb.Append(" focus=").Append(ShipReportFormat.Escape(c.Focus))
              .Append(" kind=").Append(c.Kind)
              .Append(" map=").Append(Flag(c.Map))
              .Append(!c.Map && c.Framing ? " framing=map" : "")
              .Append(" fov=").Append(Num(c.Fov, 3))
              .Append(" distance=").Append(Num(c.Distance, 3))
              .Append(" hdg=").Append(Num(c.Heading, 4))
              .Append(" pitch=").Append(Num(c.Pitch, 4))
              .Append(" pivot=").Append(Vec(c.Pivot, 1))
              .Append(" eye=").Append(Vec(c.Eye, 1))
              .Append(" fwd=").Append(Vec(c.Forward, 9))
              .Append(" up=").Append(Vec(c.Up, 9));
            return sb.ToString();
        }

        /// <summary>KSPHMIFlight.MapCamera: "v=1 ut=UT" and the camera line, or "v=1 ut=UT camera=-" without one.</summary>
        public static string CameraReport(CameraData c, double ut)
        {
            return "v=1 ut=" + Num(ut, 3) + "\n" + (c != null ? CameraLine(c) : "camera=-") + "\n";
        }

        /// <summary>Everything after the first line: compared between builds to decide whether the revision changes.</summary>
        public static string Body(MapData d)
        {
            var sb = new StringBuilder();
            sb.Append("colors patch=");
            for (int i = 0; i < d.PatchColors.Count; ++i) sb.Append(i > 0 ? "," : "").Append(Hex(d.PatchColors[i]));
            sb.Append(" target=");
            for (int i = 0; i < d.TargetColors.Count; ++i) sb.Append(i > 0 ? "," : "").Append(Hex(d.TargetColors[i]));
            sb.Append('\n');
            if (d.Camera != null) sb.Append(CameraLine(d.Camera)).Append('\n');
            foreach (BodyData b in d.Bodies)
            {
                sb.Append("body name=").Append(ShipReportFormat.Escape(b.Name))
                  .Append(" parent=").Append(string.IsNullOrEmpty(b.Parent) ? "-" : ShipReportFormat.Escape(b.Parent))
                  .Append(" radius=").Append(Num(b.Radius, 1))
                  .Append(" mu=").Append(Num(b.Mu, 1))
                  .Append(" soi=").Append(Num(b.Soi, 1))
                  .Append(" atmo=").Append(Num(b.Atmosphere, 1))
                  .Append(" color=").Append(Hex(b.Color))
                  .Append(" spin=").Append(Num(b.Spin, 12))
                  .Append(" north=").Append(Vec(b.North, 9))
                  .Append(" lon0=").Append(Vec(b.Lon0, 9))
                  .Append(" lon90=").Append(Vec(b.Lon90, 9))
                  .Append(" u0=").Append(Num(b.U0, 6))
                  .Append(" u90=").Append(Num(b.U90, 6));
                Fade(sb, b.FadeLower, b.FadeUpper);
                sb.Append(" pos=").Append(Vec(b.Pos, 1))
                  .Append(" orbit=").Append(Flag(b.OrbitShown));
                if (b.Orbit != null) Orbit(sb, b.Orbit);
                sb.Append('\n');
            }
            foreach (VesselData v in d.Vessels)
            {
                sb.Append("vessel name=").Append(ShipReportFormat.Escape(v.Name))
                  .Append(" type=").Append(v.Type)
                  .Append(" situation=").Append(v.Situation)
                  .Append(" body=").Append(ShipReportFormat.Escape(v.Body))
                  .Append(" active=").Append(Flag(v.Active))
                  .Append(" target=").Append(Flag(v.Target))
                  .Append(" shown=").Append(Flag(v.Shown))
                  .Append(" orbit=").Append(Flag(v.OrbitShown))
                  .Append(" fixed=").Append(Flag(v.Fixed))
                  .Append(" color=").Append(Hex(v.Color));
                Fade(sb, v.FadeLower, v.FadeUpper);
                sb.Append(" pos=").Append(Vec(v.Pos, 1));
                if (v.Orbit != null) Orbit(sb, v.Orbit);
                sb.Append('\n');
            }
            foreach (SiteData x in d.Sites)
                sb.Append(SiteLine(x)).Append('\n');
            foreach (PatchData p in d.Patches)
            {
                sb.Append("patch plan=").Append(Flag(p.Plan))
                  .Append(" i=").Append(p.Index.ToString(CultureInfo.InvariantCulture))
                  .Append(" start=").Append(Num(p.Start, 3))
                  .Append(" end=").Append(Num(p.End, 3))
                  .Append(" from=").Append(p.From)
                  .Append(" to=").Append(p.To)
                  .Append(" color=").Append(Hex(p.Color))
                  .Append(" dashed=").Append(Flag(p.Dashed))
                  .Append(" approach=").Append(Num(p.Approach, 3));
                Orbit(sb, p.Orbit);
                sb.Append('\n');
            }
            foreach (NodeData n in d.Nodes)
                sb.Append("node i=").Append(n.Index.ToString(CultureInfo.InvariantCulture))
                  .Append(" ut=").Append(Num(n.Ut, 3))
                  .Append(" dv=").Append(Vec(n.Dv, 3)).Append('\n');
            if (!string.IsNullOrEmpty(d.TargetKind))
                sb.Append("target kind=").Append(d.TargetKind).Append(" name=").Append(ShipReportFormat.Escape(d.TargetName)).Append('\n');
            return sb.ToString();
        }

        /// <summary>A site line (no newline).</summary>
        public static string SiteLine(SiteData x)
        {
            return "site kind=" + x.Kind + " icon=" + (string.IsNullOrEmpty(x.Icon) ? "-" : ShipReportFormat.Escape(x.Icon)) +
                   " name=" + ShipReportFormat.Escape(x.Name) + " body=" + ShipReportFormat.Escape(x.Body) + " lat=" + Num(x.Lat, 6) +
                   " lon=" + Num(x.Lon, 6) + " alt=" + Num(x.Alt, 1) + " color=" + Hex(x.Color) + " shown=" + Flag(x.Shown) +
                   " surface=" + Flag(x.Surface);
        }

        /// <summary>The site kind of a FinePrint waypoint id ("launchsite", "runway", "ksc" are KSP's own sites).</summary>
        public static string SiteKind(string id)
        {
            switch (id)
            {
                case "launchsite": return "launch_site";
                case "runway": return "runway";
                case "ksc": return "ksc";
                default: return "waypoint";
            }
        }

        /// <summary>The report: the first line, then Body(d).</summary>
        public static string Report(MapData d)
        {
            var sb = new StringBuilder();
            sb.Append("v=").Append(Version)
              .Append(" rev=").Append(d.Rev.ToString(CultureInfo.InvariantCulture))
              .Append(" ut=").Append(Num(d.Ut, 3))
              .Append(" warp=").Append(Num(d.Warp, 3))
              .Append(" paused=").Append(Flag(d.Paused))
              .Append(" scene=").Append(d.Scene)
              .Append(" sun=").Append(ShipReportFormat.Escape(d.Sun))
              .Append(" filter=").Append(d.Filter.ToString(CultureInfo.InvariantCulture))
              .Append(" build_ms=").Append(Num(d.BuildMs, 2)).Append('\n');
            sb.Append(Body(d));
            return sb.ToString();
        }
    }
}
