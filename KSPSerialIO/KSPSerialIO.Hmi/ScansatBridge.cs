using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Threading;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The HMI's SCANSAT scene (docs/hmi.rst, "SCANSAT scene"; formats in ScansatFormat): reads SCANsat by reflection, so
    /// SCANsat stays an optional mod (no compile-time reference; most of its members are internal). Once a second (and
    /// on the frame after an action) the report is rebuilt into ScansatCache on Unity's main thread. Maps are drawn by
    /// SCANsat itself with its own SCANmap (mapSource.RPM, as its cockpit-screen maps are), so the HMI shows exactly the
    /// in-game map: SCANsat composites it over a few frames (getPartialMap, once a frame), this addon reads the finished
    /// texture back in 64-row strips under a frame budget (as GameArt does) and a pool thread encodes the PNG.
    /// KSPHMIFlight's Scansat* procedures run on Unity's main thread too (kRPC calls procedures there).
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class ScansatBridge : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        private const BindingFlags Ctor = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
        /// <summary>Readback time a frame, milliseconds.</summary>
        private const double FrameBudgetMs = 3;
        /// <summary>Frames SCANsat may take to draw one map before the request is dropped.</summary>
        private const int MaxPumpFrames = 1800;

        private static ScansatBridge instance;
        private float nextPoll;
        private string lastState = "";
        private static readonly HashSet<string> Logged = new HashSet<string>();

        // Resolved once per game session: SCANsat's assembly is loaded before the first flight scene.
        private static bool resolved;
        private static Assembly asm;
        private static Type utilType, controllerType, mapType, mapSourceType, mapKindType, projectionType, waypointType,
                            moduleType, loaderType, configLoaderType;
        private static string version;

        // The map being drawn, its SCANmap (kept between requests, as SCANsat's own windows keep theirs, so its
        // caches stay warm) and the last finished map.
        private sealed class Job
        {
            public ScansatFormat.MapRequest Request;
            public int Frames;
            public RenderTexture Target;
            public Texture2D Strip;
            public byte[] Rgba;
            public int Row, W, H;
            public double Scale, LonOffset, LatOffset;
        }

        private Job job;
        private static volatile string encoding;  // the request whose PNG a pool thread is making
        private readonly List<ScansatFormat.MapRequest> queue = new List<ScansatFormat.MapRequest>();
        private object map;
        private CelestialBody mapBody;

        public void Awake()
        {
            instance = this;
        }

        public void OnDestroy()
        {
            if (instance == this) instance = null;
            Abort();
            if (map != null)
            {
                try { Call(map, "Destroy"); } catch (Exception) { }
                map = null;
            }
        }

        public void Update()
        {
            if (job != null) Pump();
            if (job == null) Next();
            if (Time.unscaledTime < nextPoll && !ScansatCache.Dirty) return;
            nextPoll = Time.unscaledTime + 1f;
            ScansatCache.Dirty = false;
            ScansatFormat.Report r;
            try
            {
                r = Collect();
            }
            catch (Exception e)
            {
                Exception inner = Unwrap(e);
                r = new ScansatFormat.Report { State = "error:" + inner.Message, Version = version ?? "" };
                LogOnce("report failed: " + inner);
            }
            ScansatCache.Publish(ScansatFormat.Format(r));
            if (r.State != lastState)
            {
                Debug.Log(Tag + "scansat: " + r.State + (version != null ? " (SCANsat " + version + ")" : "") +
                          ", report rev " + ScansatCache.Revision);
                lastState = r.State;
            }
        }

        private static void LogOnce(string what)
        {
            if (Logged.Add(what)) Debug.Log(Tag + "scansat: " + what);
        }

        private static Exception Unwrap(Exception e)
        {
            return e is TargetInvocationException && e.InnerException != null ? e.InnerException : e;
        }

        private static void Resolve()
        {
            if (resolved) return;
            resolved = true;
            foreach (AssemblyLoader.LoadedAssembly a in AssemblyLoader.loadedAssemblies)
            {
                if (a.assembly == null) continue;
                Type t = a.assembly.GetType("SCANsat.SCANUtil", false);
                if (t == null) continue;
                asm = a.assembly;
                utilType = t;
                version = a.assembly.GetName().Version.ToString();
                break;
            }
            if (asm == null)
            {
                Debug.Log(Tag + "scansat: not installed");
                return;
            }
            controllerType = asm.GetType("SCANsat.SCANcontroller", false);
            loaderType = asm.GetType("SCANsat.SCANmainMenuLoader", false);
            configLoaderType = asm.GetType("SCANsat.SCANconfigLoader", false);
            mapType = asm.GetType("SCANsat.SCAN_Map.SCANmap", false);
            mapSourceType = asm.GetType("SCANsat.SCAN_Map.mapSource", false);
            mapKindType = asm.GetType("SCANsat.SCAN_Map.mapType", false);
            projectionType = asm.GetType("SCANsat.SCAN_Map.MapProjection", false);
            waypointType = asm.GetType("SCANsat.SCAN_Data.SCANwaypoint", false);
            moduleType = asm.GetType("SCANsat.SCAN_PartModules.SCANsat", false);
            object v = loaderType != null ? StaticGet(loaderType, "SCANsatVersion") : null;
            if (v is string && ((string)v).Length > 0) version = (string)v;
            Debug.Log(Tag + "scansat: SCANsat " + version + (mapType == null ? ", no SCANmap (maps off)" : ""));
        }

        // ---- reflection helpers ----

        private static object StaticGet(Type t, string name)
        {
            PropertyInfo p = t.GetProperty(name, Any);
            if (p != null) return p.GetValue(null, null);
            FieldInfo f = t.GetField(name, Any);
            return f != null ? f.GetValue(null) : null;
        }

        private static object Get(object target, string name)
        {
            if (target == null) return null;
            Type t = target.GetType();
            PropertyInfo p = t.GetProperty(name, Any);
            if (p != null && p.GetIndexParameters().Length == 0) return p.GetValue(target, null);
            FieldInfo f = t.GetField(name, Any);
            return f != null ? f.GetValue(target) : null;
        }

        private static void Set(object target, string name, object value)
        {
            PropertyInfo p = target.GetType().GetProperty(name, Any);
            if (p != null && p.CanWrite) { p.SetValue(target, value, null); return; }
            FieldInfo f = target.GetType().GetField(name, Any);
            if (f == null) throw new MissingMemberException(target.GetType().Name, name);
            f.SetValue(target, value);
        }

        /// <summary>Call the method `name` of `type` whose parameter count matches `args` (null target: static).</summary>
        private static object Invoke(Type type, object target, string name, params object[] args)
        {
            foreach (MethodInfo m in type.GetMethods(Any))
            {
                if (m.Name != name) continue;
                ParameterInfo[] ps = m.GetParameters();
                if (ps.Length != args.Length) continue;
                bool fits = true;
                for (int i = 0; i < ps.Length && fits; ++i)
                {
                    if (args[i] == null) fits = !ps[i].ParameterType.IsValueType;
                    else if (ps[i].ParameterType.IsEnum) fits = args[i] is int || args[i].GetType() == ps[i].ParameterType;
                    else fits = ps[i].ParameterType.IsInstanceOfType(args[i]);
                }
                if (!fits) continue;
                var call = new object[args.Length];
                for (int i = 0; i < args.Length; ++i)
                    call[i] = ps[i].ParameterType.IsEnum && args[i] is int ? Enum.ToObject(ps[i].ParameterType, args[i]) : args[i];
                return m.Invoke(target, call);
            }
            throw new MissingMethodException(type.Name, name);
        }

        private static object Call(object target, string name, params object[] args)
        {
            return Invoke(target.GetType(), target, name, args);
        }

        private static object Util(string name, params object[] args)
        {
            return Invoke(utilType, null, name, args);
        }

        private static object Data(CelestialBody body)
        {
            return Util("getData", body);
        }

        // ---- the report ----

        private static ScansatFormat.Report Collect()
        {
            Resolve();
            var r = new ScansatFormat.Report { Version = version ?? "", Ut = Planetarium.GetUniversalTime() };
            if (asm == null) { r.State = "missing"; return r; }
            Vessel v = FlightGlobals.ActiveVessel;
            if (v == null || v.mainBody == null) { r.State = "nobody"; return r; }
            CelestialBody body = v.mainBody;
            r.Body = body.bodyName;
            r.HasVessel = true;
            r.Vessel = v.vesselName;
            r.Lat = v.latitude;
            r.Lon = v.longitude;
            r.Alt = v.altitude;
            for (int i = 0; i < ScansatFormat.TypeBits.Length; ++i)
            {
                try { r.Coverage[i] = Convert.ToDouble(Util("GetCoverage", ScansatFormat.TypeBits[i], body)); }
                catch (Exception e) { r.Coverage[i] = double.NaN; LogOnce("coverage: " + Unwrap(e).Message); }
            }
            Legend(body, r);
            Resources(r);
            Scanners(v, r);
            object data = Data(body);
            if (data != null)
            {
                try
                {
                    var anomalies = Get(data, "Anomalies") as IEnumerable;
                    if (anomalies != null)
                        foreach (object a in anomalies)
                        {
                            if (!(Get(a, "Known") is bool) || !(bool)Get(a, "Known")) continue;
                            r.Anomalies.Add(new ScansatFormat.Anomaly
                            {
                                Name = (Get(a, "Name") as string) ?? "",
                                Lat = Convert.ToDouble(Get(a, "Latitude")),
                                Lon = Convert.ToDouble(Get(a, "Longitude")),
                                Identified = Get(a, "Detail") is bool && (bool)Get(a, "Detail"),
                            });
                        }
                }
                catch (Exception e) { LogOnce("anomalies: " + Unwrap(e).Message); }
                try
                {
                    var waypoints = Get(data, "Waypoints") as IEnumerable;
                    if (waypoints != null)
                        foreach (object w in waypoints)
                            r.Waypoints.Add(new ScansatFormat.Waypoint
                            {
                                Name = (Get(w, "Name") as string) ?? "",
                                Lat = Convert.ToDouble(Get(w, "Latitude")),
                                Lon = Convert.ToDouble(Get(w, "Longitude")),
                                Target = Get(w, "LandingTarget") is bool && (bool)Get(w, "LandingTarget"),
                            });
                }
                catch (Exception e) { LogOnce("waypoints: " + Unwrap(e).Message); }
            }
            return r;
        }

        /// <summary>The body's altimetry colours (SCANsat's terrain config: range, clamp and palette).</summary>
        private static void Legend(CelestialBody body, ScansatFormat.Report r)
        {
            try
            {
                object cfg = Util("getTerrainConfig", body.bodyName);
                if (cfg == null) return;
                r.LegendMin = Convert.ToDouble(Get(cfg, "MinTerrain"));
                r.LegendMax = Convert.ToDouble(Get(cfg, "MaxTerrain"));
                object clamp = Get(cfg, "ClampTerrain");
                r.LegendClamp = clamp != null ? (double?)Convert.ToDouble(clamp) : null;
                object pal = Get(cfg, "ColorPal");
                bool reverse = Get(cfg, "PalRev") is bool && (bool)Get(cfg, "PalRev");
                var colors = Get(pal, reverse ? "ColorsReverse" : "ColorsArray") as Color32[];
                if (colors == null) return;
                foreach (Color32 c in colors)
                    r.LegendColors.Add(c.r.ToString("x2") + c.g.ToString("x2") + c.b.ToString("x2"));
            }
            catch (Exception e) { LogOnce("legend: " + Unwrap(e).Message); }
        }

        private static void Resources(ScansatFormat.Report r)
        {
            try
            {
                if (configLoaderType == null || !(StaticGet(configLoaderType, "GlobalResource") is bool) ||
                    !(bool)StaticGet(configLoaderType, "GlobalResource")) return;
                var list = Invoke(controllerType, null, "setLoadedResourceList") as IEnumerable;
                if (list == null) return;
                foreach (object x in list)
                    r.Resources.Add(new ScansatFormat.Resource
                    {
                        Name = (Get(x, "Name") as string) ?? "",
                        Display = (Get(x, "DisplayName") as string) ?? "",
                    });
            }
            catch (Exception e) { LogOnce("resources: " + Unwrap(e).Message); }
        }

        /// <summary>The active vessel's SCANsat scanners and their state at its altitude.</summary>
        private static void Scanners(Vessel v, ScansatFormat.Report r)
        {
            if (moduleType == null || v.parts == null) return;
            bool lit = Lit(v);
            foreach (Part p in v.parts)
                foreach (PartModule m in p.Modules)
                {
                    if (!moduleType.IsInstanceOfType(m)) continue;
                    try
                    {
                        int types = Convert.ToInt32(Get(m, "sensorType"));
                        if (types == 0) continue;  // the BTDT (Been There Done That) camera: no map data
                        double min = Convert.ToDouble(Get(m, "min_alt")), max = Convert.ToDouble(Get(m, "max_alt")),
                               best = Convert.ToDouble(Get(m, "best_alt"));
                        bool light = Get(m, "requireLight") is bool && (bool)Get(m, "requireLight");
                        bool scanning = Get(m, "scanningNow") is bool && (bool)Get(m, "scanningNow");
                        string name = Get(m, "scanName") as string;
                        r.Scanners.Add(new ScansatFormat.Scanner
                        {
                            Name = string.IsNullOrEmpty(name) ? (p.partInfo != null ? p.partInfo.title : p.name) : name,
                            Types = types,
                            Fov = Convert.ToDouble(Get(m, "fov")),
                            Min = min, Best = best, Max = max,
                            NeedsLight = light,
                            State = ScansatFormat.ScannerState(scanning, v.altitude, min, best, max, light, lit),
                        });
                    }
                    catch (Exception e) { LogOnce("scanner: " + Unwrap(e).Message); }
                }
        }

        /// <summary>Is the ground under the vessel in daylight (the sun above its horizon)?</summary>
        private static bool Lit(Vessel v)
        {
            CelestialBody sun = Planetarium.fetch != null ? Planetarium.fetch.Sun : null;
            if (sun == null || v.mainBody == sun) return true;
            Vector3d up = (v.GetWorldPos3D() - v.mainBody.position).normalized;
            return Vector3d.Dot(up, (sun.position - v.mainBody.position).normalized) > 0;
        }

        // ---- a site ----

        /// <summary>KSPHMIFlight.ScansatSite: what SCANsat knows of one point of the active vessel's body.</summary>
        public static string Site(double lat, double lon)
        {
            Resolve();
            if (asm == null) return "v1 none reason=missing";
            Vessel v = FlightGlobals.ActiveVessel;
            if (v == null || v.mainBody == null || double.IsNaN(lat) || double.IsNaN(lon) || Math.Abs(lat) > 90)
                return "v1 none reason=nobody";
            CelestialBody body = v.mainBody;
            lon = ((lon + 180) % 360 + 360) % 360 - 180;
            var s = new ScansatFormat.Site { Lat = lat, Lon = lon };
            try
            {
                for (int i = 0; i < ScansatFormat.TypeBits.Length; ++i)
                    if ((bool)Util("isCovered", lon, lat, body, ScansatFormat.TypeBits[i])) s.Covered |= ScansatFormat.TypeBits[i];
                bool alt = (s.Covered & 3) != 0;  // alt_lo or alt_hi, as SCANsat's readouts need
                if (alt && body.pqsController != null)
                {
                    double e = Convert.ToDouble(Util("getElevation", body, lon, lat));
                    s.Elevation = e;
                    if ((s.Covered & 2) != 0) s.Slope = Convert.ToDouble(Util("slope", e, body, lon, lat, 5.0));
                }
                if ((s.Covered & 8) != 0 && body.BiomeMap != null) s.Biome = Util("getBiomeDisplayName", body, lon, lat) as string;
                if ((s.Covered & 384) != 0)
                {
                    ScansatFormat.Report report = new ScansatFormat.Report();
                    Resources(report);
                    if (report.Resources.Count > 0)
                    {
                        string name = ScansatCache.SiteResource;
                        if (report.Resources.Find(x => x.Name == name) == null) name = report.Resources[0].Name;
                        s.Resource = name;
                        s.ResourcePercent = Convert.ToDouble(Util("ResourceOverlay", lat, lon, name, body, false)) * 100;
                    }
                }
            }
            catch (Exception e)
            {
                LogOnce("site: " + Unwrap(e));
                return ScansatFormat.None("error " + Unwrap(e).Message);
            }
            return ScansatFormat.FormatSite(s);
        }

        // ---- the landing target ----

        /// <summary>KSPHMIFlight.ScansatAction: set or clear SCANsat's landing target on the active vessel's body.</summary>
        public static string Act(string command)
        {
            bool clear;
            double lat, lon;
            if (!ScansatFormat.ParseAction(command, out clear, out lat, out lon)) return "invalid";
            if (!HmiScansatTarget.Enabled(SettingsNStuff.HmiScansatTarget)) return "off";
            Resolve();
            Vessel v = FlightGlobals.ActiveVessel;
            if (asm == null || controllerType == null || waypointType == null || v == null || v.mainBody == null) return "unavailable";
            try
            {
                object data = Data(v.mainBody);
                object controller = StaticGet(controllerType, "controller");
                if (data == null || controller == null) return "unavailable";
                Call(data, "removeTargetWaypoint");
                if (!clear)
                {
                    object w = Activator.CreateInstance(waypointType, Ctor, null, new object[] { lat, lon, "HMI target" }, null);
                    Set(controller, "LandingTarget", w);
                    Call(data, "addToWaypoints");
                }
                ScansatCache.Dirty = true;
                return "ok";
            }
            catch (Exception e)
            {
                LogOnce("target: " + Unwrap(e));
                return "unavailable";
            }
        }

        // ---- maps ----

        /// <summary>KSPHMIFlight.ScansatMap: the finished map for `request`, or start drawing it.</summary>
        public static string Map(string request)
        {
            ScansatFormat.MapRequest req;
            string why;
            if (!ScansatFormat.ParseRequest(request, out req, out why)) return ScansatFormat.None(why);
            Resolve();
            if (asm == null) return ScansatFormat.None("missing");
            if (mapType == null || mapSourceType == null) return ScansatFormat.None("old SCANsat");
            if (instance == null) return ScansatFormat.None("not in flight");
            string ready = ScansatCache.ReadyFor(req.Key);
            if (ready != null) return ready;
            string failed = ScansatCache.FailedFor(req.Key);
            if (failed != null) return ScansatFormat.None(failed);
            if (encoding == req.Key) return ScansatFormat.Pending(0.99);
            return instance.Request(req);
        }

        private string Request(ScansatFormat.MapRequest req)
        {
            if (job != null && job.Request.Key == req.Key) return ScansatFormat.Pending(Progress());
            if (job != null)
            {
                // SCANsat draws one map at a time: the scene's map and zoom take turns (the newest two requests wait).
                queue.RemoveAll(q => q.Key == req.Key);
                queue.Insert(0, req);
                if (queue.Count > 2) queue.RemoveRange(2, queue.Count - 2);
                return ScansatFormat.Pending(0);
            }
            return Begin(req);
        }

        private string Begin(ScansatFormat.MapRequest req)
        {
            CelestialBody body = FlightGlobals.GetBodyByName(req.Body);
            if (body == null) return ScansatFormat.None("unknown body");
            try
            {
                Start(req, body);
            }
            catch (Exception e)
            {
                Exception inner = Unwrap(e);
                LogOnce("map start: " + inner);
                Abort();
                ScansatCache.Fail(req.Key, inner.Message);
                return ScansatFormat.None("error " + inner.Message);
            }
            return ScansatFormat.Pending(0);
        }

        /// <summary>The next waiting request, once the map being drawn is done.</summary>
        private void Next()
        {
            while (job == null && queue.Count > 0)
            {
                ScansatFormat.MapRequest req = queue[queue.Count - 1];  // the oldest of the two first
                queue.RemoveAt(queue.Count - 1);
                if (ScansatCache.ReadyFor(req.Key) == null) Begin(req);
            }
        }

        /// <summary>Set SCANsat's map up for the request, as SCANsatRPM.RedrawMap does.</summary>
        private void Start(ScansatFormat.MapRequest req, CelestialBody body)
        {
            if (map == null)
            {
                map = Activator.CreateInstance(mapType, Ctor, null,
                                               new object[] { body, Enum.ToObject(mapSourceType, 3) /* mapSource.RPM */ }, null);
                mapBody = body;
            }
            Set(map, "ColorMap", req.Color);
            Call(map, "setProjection", Enum.ToObject(projectionType, req.Projection));
            Call(map, "setBody", body);
            mapBody = body;
            Call(map, "setSize", req.Width, req.Height, 2, 0, 0);
            double scale = Convert.ToDouble(Get(map, "MapScale"));
            Set(map, "MapScale", scale * req.Zoom);
            // At the whole-body zoom SCANsat's own maps sit on the equator; zoomed in they follow the centre asked.
            Call(map, "centerAround", req.Lon, req.Zoom <= 1 ? 0.0 : req.Lat);
            bool resourceOn = false;
            if (req.Resource.Length > 0 && configLoaderType != null && StaticGet(configLoaderType, "GlobalResource") is bool &&
                (bool)StaticGet(configLoaderType, "GlobalResource"))
            {
                object res = Invoke(controllerType, null, "getResourceNode", req.Resource, false);
                if (res != null)
                {
                    Set(map, "Resource", res);
                    Call(res, "CurrentBodyConfig", body.bodyName);
                    resourceOn = true;
                }
            }
            Call(map, "resetMap", Enum.ToObject(mapKindType, req.Type), resourceOn, true);
            job = new Job { Request = req };
            ScansatCache.SiteResource = req.Resource;
        }

        private double Progress()
        {
            if (job == null) return 0;
            if (job.Rgba != null) return 0.9 + 0.1 * job.Row / Math.Max(1, job.H);
            try
            {
                object step = Get(map, "mapstep"), height = Get(map, "mapheight");
                if (step != null && height != null)
                    return 0.9 * Math.Min(1, Convert.ToDouble(step) / Math.Max(1, Convert.ToDouble(height)));
            }
            catch (Exception) { }
            return Math.Min(0.85, job.Frames / 120.0);
        }

        /// <summary>One frame of the job: SCANsat's pump until the map is complete, then the readback.</summary>
        private void Pump()
        {
            Job j = job;
            try
            {
                if (j.Rgba == null)
                {
                    if (++j.Frames > MaxPumpFrames) throw new TimeoutException("SCANsat did not finish the map");
                    object partial = Call(map, "getPartialMap");  // a Texture2D on SCANsat releases that drew on the CPU
                    if (!(bool)Call(map, "isMapComplete")) return;
                    Texture source = partial as Texture2D;
                    if (source == null) source = Get(map, "DisplayTexture") as Texture;
                    if (source == null) throw new InvalidOperationException("SCANsat drew no map (Visual maps off, or no shader)");
                    j.W = source.width;
                    j.H = source.height;
                    j.Scale = Convert.ToDouble(Get(map, "MapScale"));
                    j.LonOffset = Convert.ToDouble(Get(map, "Lon_Offset") ?? Get(map, "lon_offset"));
                    j.LatOffset = Convert.ToDouble(Get(map, "Lat_Offset") ?? Get(map, "lat_offset"));
                    j.Target = new RenderTexture(j.W, j.H, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB);
                    j.Target.Create();
                    Graphics.Blit(source, j.Target);
                    j.Rgba = new byte[j.W * j.H * 4];
                    return;  // read back from the next frame on
                }
                ReadStrips(j);
                if (j.Row < j.H) return;
                encoding = j.Request.Key;
                job = null;
                Release(j);
                ThreadPool.QueueUserWorkItem(_ => Encode(j));
            }
            catch (Exception e)
            {
                Exception inner = Unwrap(e);
                LogOnce("map " + j.Request.Key + ": " + inner.Message);
                ScansatCache.Fail(j.Request.Key, inner.Message);
                Abort();
            }
        }

        private static void ReadStrips(Job j)
        {
            var watch = Stopwatch.StartNew();
            RenderTexture previous = RenderTexture.active;
            try
            {
                if (j.Target == null || !j.Target.IsCreated()) throw new InvalidOperationException("render texture lost");
                RenderTexture.active = j.Target;
                do
                {
                    int n = Math.Min(64, j.H - j.Row);
                    if (j.Strip == null || j.Strip.height != n)
                    {
                        if (j.Strip != null) Destroy(j.Strip);
                        j.Strip = new Texture2D(j.W, n, TextureFormat.RGBA32, false);
                    }
                    // Rows j.Row .. j.Row + n from the top are render-texture rows from the bottom:
                    int bottom = j.H - (j.Row + n);
                    j.Strip.ReadPixels(new UnityEngine.Rect(0, bottom, j.W, n), 0, 0, false);
                    byte[] raw = j.Strip.GetRawTextureData();  // bottom row first
                    for (int k = 0; k < n; ++k)
                        Buffer.BlockCopy(raw, k * j.W * 4, j.Rgba, (j.Row + n - 1 - k) * j.W * 4, j.W * 4);
                    j.Row += n;
                } while (j.Row < j.H && watch.Elapsed.TotalMilliseconds < FrameBudgetMs);
            }
            finally
            {
                RenderTexture.active = previous;
            }
        }

        /// <summary>Pool thread: the PNG and its hash; no Unity object is touched.</summary>
        private static void Encode(Job j)
        {
            try
            {
                byte[] png = BodyLookFormat.Png(j.W, j.H, j.Rgba, false);
                string hash = BodyLookFormat.Hash(png).ToString("x8");
                ScansatCache.Finish(j.Request.Key, hash, png, j.W, j.H, j.Request.Projection, j.Scale, j.LonOffset, j.LatOffset);
            }
            catch (Exception e)
            {
                ScansatCache.Fail(j.Request.Key, e.Message);
            }
            finally
            {
                if (encoding == j.Request.Key) encoding = null;  // after Finish / Fail: a poll finds one or the other
            }
        }

        private void Abort()
        {
            if (job == null) return;
            Release(job);
            job = null;
        }

        private static void Release(Job j)
        {
            if (j.Target != null)
            {
                j.Target.Release();
                Destroy(j.Target);
                j.Target = null;
            }
            if (j.Strip != null)
            {
                Destroy(j.Strip);
                j.Strip = null;
            }
        }
    }

    /// <summary>The SCANSAT report and the last finished maps (the scene asks for two: the map and its zoom), read by
    /// KSPHMIFlight from any thread.</summary>
    public static class ScansatCache
    {
        private sealed class Entry
        {
            public string Key, Hash, Reply;
            public byte[] Png;
            public int Ticks;
        }

        private static readonly object Gate = new object();
        private static uint revision;
        private static string text = "v1 scansat state=missing version=- body=- ut=0\n";
        private static string lastBody;
        private static readonly List<Entry> Maps = new List<Entry>();  // newest first
        private static string failKey, failWhy;

        /// <summary>Finished maps kept: the scene's map and zoom, and the previous of each while it is redrawn.</summary>
        public const int MapsKept = 4;
        /// <summary>A finished map is served this long; the next request after it draws again (new scans), while the
        /// old PNG stays fetchable by its hash until it falls out of the cache.</summary>
        public const int MapLifeMs = 20000;

        /// <summary>Set after an action, so the bridge refreshes the report on its next frame.</summary>
        public static volatile bool Dirty;
        /// <summary>The resource the last map overlaid: the one ScansatSite reports.</summary>
        public static volatile string SiteResource = "";

        public static uint Revision { get { lock (Gate) return revision; } }
        public static string Report { get { lock (Gate) return text; } }

        /// <summary>Publish a report; the revision moves when anything but the time changed.</summary>
        public static void Publish(string report)
        {
            int nl = report.IndexOf('\n');
            string first = nl < 0 ? report : report.Substring(0, nl);
            int ut = first.LastIndexOf(" ut=", StringComparison.Ordinal);
            string body = (ut < 0 ? first : first.Substring(0, ut)) + (nl < 0 ? "" : report.Substring(nl));
            lock (Gate)
            {
                text = report;
                if (body == lastBody) return;
                lastBody = body;
                unchecked { ++revision; }
            }
        }

        public static string ReadyFor(string key)
        {
            lock (Gate)
                foreach (Entry e in Maps)
                    if (e.Key == key) return unchecked(Environment.TickCount - e.Ticks) < MapLifeMs ? e.Reply : null;
            return null;
        }

        public static string FailedFor(string key)
        {
            lock (Gate)
            {
                if (key != failKey) return null;
                failKey = null;  // once: the next request draws again
                return failWhy;
            }
        }

        public static void Finish(string key, string hash, byte[] png, int w, int h, int projection, double scale,
                                  double lonOffset, double latOffset)
        {
            string reply = ScansatFormat.Ready(hash, w, h, png.Length) + " projection=" + ScansatFormat.Projections[projection] +
                           " scale=" + ScansatFormat.N(scale, 6) + " lon_offset=" + ScansatFormat.N(lonOffset, 6) +
                           " lat_offset=" + ScansatFormat.N(latOffset, 6);
            lock (Gate)
            {
                Maps.Insert(0, new Entry { Key = key, Hash = hash, Png = png, Reply = reply, Ticks = Environment.TickCount });
                if (Maps.Count > MapsKept) Maps.RemoveRange(MapsKept, Maps.Count - MapsKept);
                if (failKey == key) failKey = null;
            }
        }

        public static void Fail(string key, string why)
        {
            lock (Gate)
            {
                failKey = key;
                failWhy = why;
            }
        }

        /// <summary>KSPHMIFlight.ScansatMapPart: GameArtFormat.Part of the map with `hash`; "" when it is gone.</summary>
        public static string Part(string hash, int offset)
        {
            byte[] png = null;
            lock (Gate)
                foreach (Entry e in Maps)
                    if (e.Hash == hash) { png = e.Png; break; }
            if (png == null || offset < 0 || offset >= png.Length) return "";
            int count = Math.Min(GameArtFormat.PartBytes, png.Length - offset);
            var chunk = new byte[count];
            Buffer.BlockCopy(png, offset, chunk, 0, count);
            return GameArtFormat.Part(hash, png.Length, offset, chunk, count);
        }
    }
}
