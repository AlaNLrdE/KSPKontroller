using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The Pi HMI's MAP VIEW scene (user, 2026-12-04): KSPHMIFlight.MapView returns what KSP's map view shows as
    /// MapViewFormat text: bodies, the active vessel's patched conics from its PatchedConicSolver (and the flight plan
    /// after its maneuver nodes) in the colours KSP's renderers use, the target, the other vessels and the map camera.
    /// Built on Unity's main thread inside the kRPC call, at most twice a second, with bounded work: at most
    /// MaxVessels vessels (active, target, then nearest), MaxPatches patches per list and the texture mapping of
    /// at most two bodies per build (measured once per body). KSPHMIFlight.MapCamera returns only the camera line,
    /// cheap enough to ask for every HMI sample. Read only.
    /// </summary>
    public static class MapViewReport
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const int MaxVessels = 40, MaxPatches = 12, MappingsPerBuild = 2;
        private static float cachedAt = -10f;
        private static string cached = "", lastBody = "", lastError = "";
        private static uint revision;
        private static bool frameChecked;
        private static readonly Dictionary<string, double[]> mappings = new Dictionary<string, double[]>();
        private static int builds;
        private static double buildMsSum, buildMsMax;

        /// <summary>KSPHMIFlight.MapView: the report, rebuilt when older than half a second.</summary>
        public static string Report()
        {
            if (cached.Length > 0 && Time.unscaledTime - cachedAt < 0.5f) return cached;
            cachedAt = Time.unscaledTime;
            var watch = Stopwatch.StartNew();
            try
            {
                MapViewFormat.MapData d = Build();
                d.BuildMs = watch.Elapsed.TotalMilliseconds;
                string body = MapViewFormat.Body(d);
                if (body != lastBody) ++revision;
                lastBody = body;
                d.Rev = revision;
                cached = MapViewFormat.Report(d);
                lastError = "";
                Measure(d.BuildMs);
            }
            catch (Exception e)
            {
                if (e.Message != lastError) Debug.LogWarning(Tag + "map view report failed: " + e);
                lastError = e.Message;
                if (cached.Length == 0) cached = MapViewFormat.Report(new MapViewFormat.MapData());
            }
            return cached;
        }

        /// <summary>KSPHMIFlight.MapCamera: the map camera only (MapViewFormat.CameraReport).</summary>
        public static string CameraReport()
        {
            CelestialBody sun = Planetarium.fetch != null ? Planetarium.fetch.Sun : null;
            return MapViewFormat.CameraReport(sun != null ? MapCamera(sun) : null, Planetarium.GetUniversalTime());
        }

        private static void Measure(double ms)
        {
            ++builds;
            buildMsSum += ms;
            buildMsMax = Math.Max(buildMsMax, ms);
            if (builds < 120) return;  // about once a minute while the scene is shown
            Debug.Log(Tag + string.Format("map view perf: {0} builds, {1:F2} ms mean, {2:F2} ms max", builds, buildMsSum / builds, buildMsMax));
            builds = 0;
            buildMsSum = buildMsMax = 0;
        }

        /// <summary>A world-space vector in KSP's inertial frame: Orbit places a relative position at
        /// world = rel.xzy with rel = Planetarium.Zup.WorldToLocal(inertial), so inertial = Zup.LocalToWorld(world.xzy).</summary>
        private static Vector3d E(Vector3d world)
        {
            return Planetarium.Zup.LocalToWorld(new Vector3d(world.x, world.z, world.y));
        }

        private static MapViewFormat.V3 V(Vector3d v)
        {
            return new MapViewFormat.V3(v.x, v.y, v.z);
        }

        private static MapViewFormat.V3 Unit(Vector3d v)
        {
            double m = v.magnitude;
            return m > 0 ? V(v / m) : new MapViewFormat.V3(0, 0, 0);
        }

        private static string Rgb(Color c)
        {
            return MapViewFormat.Color(c.r, c.g, c.b);
        }

        private static MapViewFormat.OrbitData OrbitOf(Orbit o, double ut)
        {
            if (o == null || o.referenceBody == null) return null;
            if (!frameChecked)
            {
                // KSP's own position against the plane reported (once a session): the Pi's drawing depends on it.
                frameChecked = true;
                Vector3d rel = Planetarium.Zup.LocalToWorld(o.getRelativePositionAtUT(ut));
                double nu = o.TrueAnomalyAtUT(ut), r = o.RadiusAtTrueAnomaly(nu);
                Vector3d mine = (o.OrbitFrame.X * Math.Cos(nu) + o.OrbitFrame.Y * Math.Sin(nu)) * r;
                Debug.Log(Tag + string.Format("map view frame check: |kspPos - planePos| = {0:F1} m of {1:F0} m",
                                              (rel - mine).magnitude, rel.magnitude));
            }
            return new MapViewFormat.OrbitData
            {
                Body = o.referenceBody.bodyName,
                Sma = o.semiMajorAxis,
                Ecc = o.eccentricity,
                Inc = o.inclination,
                Lan = o.LAN,
                ArgPe = o.argumentOfPeriapsis,
                MeanAtEpoch = o.meanAnomalyAtEpoch,
                Epoch = o.epoch,
                P = Unit(o.OrbitFrame.X),
                Q = Unit(o.OrbitFrame.Y),
            };
        }

        private static MapViewFormat.MapData Build()
        {
            var d = new MapViewFormat.MapData();
            double ut = Planetarium.GetUniversalTime();
            CelestialBody sun = Planetarium.fetch != null ? Planetarium.fetch.Sun : null;
            if (sun == null) return d;
            d.Ut = ut;
            d.Warp = TimeWarp.CurrentRate;
            d.Paused = FlightDriver.Pause;
            d.Sun = sun.bodyName;
            d.Filter = (int)MapViewFiltering.vesselTypeFilter;
            Color[] patchColors = MapView.PatchColors, targetColors = MapView.TargetPatchColors;
            if (patchColors != null) foreach (Color c in patchColors) d.PatchColors.Add(Rgb(c));
            if (targetColors != null) foreach (Color c in targetColors) d.TargetColors.Add(Rgb(c));
            d.Camera = MapCamera(sun);
            int mapped = 0;
            foreach (CelestialBody b in FlightGlobals.Bodies)
                if (b != null) d.Bodies.Add(Body(b, sun, ut, ref mapped));
            Vessel active = FlightGlobals.ActiveVessel;
            ITargetable target = FlightGlobals.fetch != null ? FlightGlobals.fetch.VesselTarget : null;
            Vessel targetVessel = target != null ? target.GetVessel() : null;
            if (target is CelestialBody) targetVessel = null;
            if (target != null)
            {
                d.TargetKind = target is CelestialBody ? "body" : targetVessel != null ? "vessel" : "other";
                d.TargetName = target.GetName() ?? "";
            }
            Vessels(d, active, targetVessel, ut);
            Sites(d);
            if (active != null) Patches(d, active, target != null, ut);
            return d;
        }

        private static MapViewFormat.BodyData Body(CelestialBody b, CelestialBody sun, double ut, ref int mapped)
        {
            Vector3d at = b.position;
            Vector3d north = (b.GetWorldSurfacePosition(90, 0, 0) - at).normalized;
            Vector3d lon0 = (b.GetWorldSurfacePosition(0, 0, 0) - at).normalized;
            Vector3d lon90 = (b.GetWorldSurfacePosition(0, 90, 0) - at).normalized;
            var data = new MapViewFormat.BodyData
            {
                Name = b.bodyName,
                Parent = b.referenceBody != null && b.referenceBody != b ? b.referenceBody.bodyName : "",
                Radius = b.Radius,
                Mu = b.gravParameter,
                Soi = b == sun || double.IsInfinity(b.sphereOfInfluence) ? 0 : b.sphereOfInfluence,
                Atmosphere = b.atmosphere ? b.atmosphereDepth : 0,
                Spin = b.rotates && b.rotationPeriod > 0 ? 2 * Math.PI / b.rotationPeriod : 0,
                North = Unit(E(north)),
                Lon0 = Unit(E(lon0)),
                Lon90 = Unit(E(lon90)),
                Pos = V(E(at - sun.position)),
            };
            if (b != sun && b.orbitDriver != null)
            {
                // OrbitDriver.orbitColor stays grey; the map's colours are the renderer's (OrbitRenderer.Start takes
                // them from PSystemManager.OrbitRendererDataCache: Duna red, Eve purple...). nodeColor is the
                // body's icon, its line is half of it (OrbitRendererBase.SetColor).
                OrbitRendererBase renderer = b.orbitDriver.Renderer;
                data.Color = Rgb(renderer != null ? renderer.nodeColor : b.orbitDriver.orbitColor);
                data.OrbitShown = renderer == null || renderer.drawMode != OrbitRendererBase.DrawMode.OFF;
                if (renderer != null)
                {
                    data.FadeLower = renderer.lowerCamVsSmaRatio;
                    data.FadeUpper = renderer.upperCamVsSmaRatio;
                }
                data.Orbit = OrbitOf(b.orbit, ut);
            }
            double[] uv;
            if (!mappings.TryGetValue(b.bodyName, out uv) && mapped < MappingsPerBuild)
            {
                ++mapped;
                uv = TextureMapping(b, lon0, lon90, north);
                mappings[b.bodyName] = uv;
            }
            if (uv != null)
            {
                data.U0 = uv[0];
                data.U90 = uv[1];
            }
            return data;
        }

        /// <summary>Texture u of the body's map sphere at longitude 0 and 90 on the equator: the scaled-space mesh
        /// vertex nearest each direction (its mesh must be readable), so the Pi wraps the colour map as KSP does.
        /// Null when unknown.</summary>
        private static double[] TextureMapping(CelestialBody b, Vector3d lon0, Vector3d lon90, Vector3d north)
        {
            try
            {
                MeshFilter filter = b.scaledBody != null ? b.scaledBody.GetComponent<MeshFilter>() : null;
                Mesh mesh = filter != null ? filter.sharedMesh : null;
                if (mesh == null || !mesh.isReadable) return null;
                Vector3[] vertices = mesh.vertices;
                Vector2[] uvs = mesh.uv;
                if (vertices.Length == 0 || uvs.Length != vertices.Length) return null;
                Transform t = b.scaledBody.transform;
                Vector3 a = t.InverseTransformDirection((Vector3)lon0), c = t.InverseTransformDirection((Vector3)lon90);
                int best0 = 0, best90 = 0;
                float dot0 = -2, dot90 = -2;
                for (int i = 0; i < vertices.Length; ++i)
                {
                    Vector3 n = vertices[i].normalized;
                    float d0 = Vector3.Dot(n, a), d90 = Vector3.Dot(n, c);
                    if (d0 > dot0) { dot0 = d0; best0 = i; }
                    if (d90 > dot90) { dot90 = d90; best90 = i; }
                }
                // Once per body in the log: the texture v at the north pole (the HMI takes the map's top row as north).
                Vector3 up = t.InverseTransformDirection((Vector3)north);
                int pole = 0;
                float dotPole = -2;
                for (int i = 0; i < vertices.Length; ++i)
                {
                    float d = Vector3.Dot(vertices[i].normalized, up);
                    if (d > dotPole) { dotPole = d; pole = i; }
                }
                Debug.Log(Tag + "map view texture mapping of " + b.bodyName + ": u " + uvs[best0].x.ToString("0.###") + " at longitude 0, " +
                          uvs[best90].x.ToString("0.###") + " at 90, v " + uvs[pole].y.ToString("0.###") + " at the north pole");
                return new double[] { uvs[best0].x, uvs[best90].x };
            }
            catch (Exception e)
            {
                Debug.LogWarning(Tag + "map view texture mapping of " + b.bodyName + ": " + e.Message);
                return null;
            }
        }

        private const int MaxSites = 80;
        private static FieldInfo showNodeField;
        private static string lastSitesLog = "";

        /// <summary>KSP's map markers on bodies (0.19.23.0; user, 2026-12-04: "the launch site icons are not drawn"):
        /// FinePrint.WaypointManager holds them all, launch sites, the runway and KSC as well (SiteNode.SetupWaypoint
        /// makes a waypoint with id launchsite / runway / ksc for each), contract and custom waypoints with their
        /// icon id and colour (Waypoint.node's icon colour, SystemUtilities.RandomColor of its seed). shown follows
        /// KSP: the waypoint's visible flag, for sites also SiteNode.showNode and the map filter's site bit (8192,
        /// SiteNode.OnUpdateNodeIcon). Anomalies are not map markers in KSP (KerbNet shows them) and are left out.</summary>
        private static void Sites(MapViewFormat.MapData d)
        {
            FinePrint.WaypointManager manager = FinePrint.WaypointManager.Instance();
            if (manager == null || manager.Waypoints == null) return;
            var hidden = new HashSet<FinePrint.Waypoint>();
            if (MapView.fetch != null && MapView.fetch.siteNodes != null)
            {
                if (showNodeField == null) showNodeField = typeof(SiteNode).GetField("showNode", BindingFlags.Instance | BindingFlags.NonPublic);
                foreach (SiteNode n in MapView.fetch.siteNodes)
                    if (n != null && n.wayPoint != null && showNodeField != null && !(bool)showNodeField.GetValue(n)) hidden.Add(n.wayPoint);
            }
            bool sitesFiltered = ((int)MapViewFiltering.vesselTypeFilter & 8192) == 0;
            var kinds = new Dictionary<string, int>();
            foreach (FinePrint.Waypoint w in manager.Waypoints)
            {
                if (w == null || d.Sites.Count >= MaxSites) continue;
                string kind = MapViewFormat.SiteKind(w.id);
                Color color = Color.white;
                if (w.node != null)
                    try { color = w.node.VisualIconData.color; } catch (Exception) { }
                d.Sites.Add(new MapViewFormat.SiteData
                {
                    Kind = kind,
                    Icon = w.id ?? "",
                    Name = w.name ?? "",
                    Body = w.celestialName ?? "",
                    Lat = w.latitude,
                    Lon = w.longitude,
                    Alt = w.altitude,
                    Color = Rgb(color),
                    Shown = w.visible && !hidden.Contains(w) && (kind == "waypoint" || !sitesFiltered),
                    Surface = w.isOnSurface,
                });
                int n0;
                kinds.TryGetValue(kind, out n0);
                kinds[kind] = n0 + 1;
            }
            var log = new System.Text.StringBuilder();
            foreach (var pair in kinds) log.Append(' ').Append(pair.Key).Append('=').Append(pair.Value);
            if (log.ToString() != lastSitesLog)
            {
                lastSitesLog = log.ToString();
                Debug.Log(Tag + "map view sites:" + (lastSitesLog.Length > 0 ? lastSitesLog : " none"));
            }
        }

        private static void Vessels(MapViewFormat.MapData d, Vessel active, Vessel target, double ut)
        {
            var others = new List<Vessel>();
            foreach (Vessel v in FlightGlobals.Vessels)
                if (v != null && v != active && v != target && v.mainBody != null) others.Add(v);
            if (active != null)
            {
                Vector3d here = active.GetWorldPos3D();
                others.Sort((x, y) => (x.GetWorldPos3D() - here).sqrMagnitude.CompareTo((y.GetWorldPos3D() - here).sqrMagnitude));
            }
            var list = new List<Vessel>();
            if (active != null && active.mainBody != null) list.Add(active);
            if (target != null && target.mainBody != null) list.Add(target);
            foreach (Vessel v in others)
            {
                if (list.Count >= MaxVessels) break;
                list.Add(v);
            }
            foreach (Vessel v in list)
            {
                bool shown = true;
                try { shown = MapViewFiltering.CheckAgainstFilter(v); } catch (Exception) { }
                OrbitRendererBase renderer = v.orbitRenderer;
                var data = new MapViewFormat.VesselData
                {
                    Name = v.vesselName ?? "",
                    Type = MapViewFormat.Snake(v.vesselType.ToString()),
                    Situation = MapViewFormat.Snake(v.situation.ToString()),
                    Body = v.mainBody.bodyName,
                    Active = v == active,
                    Target = v == target,
                    Shown = shown || v == active || v == target,
                    Fixed = v.LandedOrSplashed,
                    OrbitShown = v == active || v == target || (renderer != null && renderer.drawMode != OrbitRendererBase.DrawMode.OFF),
                    Pos = V(E(v.GetWorldPos3D() - v.mainBody.position)),
                };
                if (renderer != null)
                {
                    data.Color = Rgb(renderer.orbitColor);
                    data.FadeLower = renderer.lowerCamVsSmaRatio;
                    data.FadeUpper = renderer.upperCamVsSmaRatio;
                }
                if (!data.Fixed) data.Orbit = OrbitOf(v.orbit, ut);
                d.Vessels.Add(data);
            }
        }

        private static MapViewFormat.PatchData Patch(Orbit o, bool plan, int index, PatchedConicRenderer pcr, bool target, double ut)
        {
            var p = new MapViewFormat.PatchData
            {
                Plan = plan,
                Index = index,
                Start = o.StartUT,
                End = o.patchEndTransition == Orbit.PatchTransitionType.FINAL ? double.NaN : o.EndUT,
                From = MapViewFormat.Transition(o.patchStartTransition.ToString()),
                To = MapViewFormat.Transition(o.patchEndTransition.ToString()),
                Approach = target && o.closestTgtApprUT > 0 ? o.closestTgtApprUT : double.NaN,
                Orbit = OrbitOf(o, ut),
            };
            Color[] colors = MapView.PatchColors;
            p.Color = colors != null && colors.Length > 0 ? Rgb(colors[(index + (plan ? 1 : 0)) % colors.Length]) : "ffffff";
            p.Dashed = plan;
            PatchRendering rendering = pcr != null ? pcr.FindRenderingForPatch(o) : null;
            if (rendering != null)
            {
                // The line colour stays MapView.PatchColors': the renderer's patchColor read half as bright
                // (00858b as 004346 in the game's flight view, 2026-12-04), a dark line on the Pi.
                if (colors == null || colors.Length == 0) p.Color = Rgb(rendering.patchColor);
                p.Dashed = rendering.lineMaterial != null && rendering.lineMaterial == MapView.DottedLinesMaterial;
            }
            return p;
        }

        private static void Patches(MapViewFormat.MapData d, Vessel v, bool target, double ut)
        {
            // Landed, splashed or on the pad KSP's map draws no orbit (the vessel sits on the surface).
            if (v.LandedOrSplashed || v.situation == Vessel.Situations.PRELAUNCH) return;
            PatchedConicSolver solver = v.patchedConicSolver;
            PatchedConicRenderer pcr = v.patchedConicRenderer;
            int index = 0;
            if (solver != null && solver.patches != null)
            {
                foreach (Orbit o in solver.patches)
                {
                    if (o == null || !o.activePatch || index >= MaxPatches) break;
                    d.Patches.Add(Patch(o, false, index++, pcr, target, ut));
                    if (o.patchEndTransition == Orbit.PatchTransitionType.MANEUVER) break;
                }
            }
            if (index == 0 && v.orbit != null) d.Patches.Add(Patch(v.orbit, false, 0, pcr, target, ut));
            if (solver == null || solver.maneuverNodes == null) return;
            int planned = 0;
            for (int n = 0; n < solver.maneuverNodes.Count; ++n)
            {
                ManeuverNode node = solver.maneuverNodes[n];
                if (node == null) continue;
                Vector3d dv = node.DeltaV;  // KSP: x radial, y normal, z prograde
                d.Nodes.Add(new MapViewFormat.NodeData { Index = n, Ut = node.UT, Dv = new MapViewFormat.V3(dv.z, dv.y, dv.x) });
                for (Orbit o = node.nextPatch; o != null && o.activePatch && planned < MaxPatches; o = o.nextPatch)
                {
                    d.Patches.Add(Patch(o, true, planned++, pcr, target, ut));
                    if (o.patchEndTransition == Orbit.PatchTransitionType.MANEUVER ||
                        o.patchEndTransition == Orbit.PatchTransitionType.FINAL) break;
                }
            }
        }

        // What MapView saved when the map was left and restores when it is entered again (MapView.enterMapView:
        // PlanetariumCamera camHdg / camPitch = these, SetTarget(camFocusTarget), SetDistance(camDistance)).
        private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
        private static readonly FieldInfo SavedHdg = typeof(MapView).GetField("camHdg", Private);
        private static readonly FieldInfo SavedPitch = typeof(MapView).GetField("camPitch", Private);
        private static readonly FieldInfo SavedDistance = typeof(MapView).GetField("camDistance", Private);
        private static readonly FieldInfo SavedFocus = typeof(MapView).GetField("camFocusTarget", Private);

        private static float Saved(FieldInfo f, float fallback)
        {
            try
            {
                object v = f != null && MapView.fetch != null ? f.GetValue(MapView.fetch) : null;
                if (v is float && !float.IsNaN((float)v) && !float.IsInfinity((float)v)) return (float)v;
            }
            catch (Exception) { }
            return fallback;
        }

        private static MapViewFormat.CameraData MapCamera(CelestialBody sun)
        {
            PlanetariumCamera cam = PlanetariumCamera.fetch;
            Camera unity = PlanetariumCamera.Camera;
            if (cam == null || unity == null) return null;
            MapObject target = cam.target;
            bool map = MapView.MapIsEnabled;
            float hdg = cam.camHdg, pitch = cam.camPitch, distance = cam.Distance;
            if (!map)
            {
                // Outside the map its camera follows the flight camera (tens of metres from the vessel): report the
                // framing the map view opens with instead.
                hdg = Saved(SavedHdg, hdg);
                pitch = Saved(SavedPitch, pitch);
                float saved = Saved(SavedDistance, 0);
                if (saved > 0) distance = Mathf.Clamp(saved, cam.minDistance, cam.maxDistance);
                try
                {
                    object i = SavedFocus != null && MapView.fetch != null ? SavedFocus.GetValue(MapView.fetch) : null;
                    if (i is int && (int)i >= 0 && cam.targets != null && (int)i < cam.targets.Count && cam.targets[(int)i] != null)
                        target = cam.targets[(int)i];
                }
                catch (Exception) { }
            }
            var c = new MapViewFormat.CameraData
            {
                Map = map,
                Framing = !map,
                Fov = unity.fieldOfView,
                Distance = distance,
                Heading = hdg * Mathf.Rad2Deg,
                Pitch = pitch * Mathf.Rad2Deg,
            };
            Vector3d pivotScaled = target != null ? (Vector3d)target.transform.position : (Vector3d)cam.GetPivot().position;
            if (target != null)
            {
                c.Focus = target.GetName() ?? "";
                c.Kind = target.type == MapObject.ObjectType.CelestialBody ? "body"
                       : target.type == MapObject.ObjectType.Vessel ? "vessel"
                       : target.type == MapObject.ObjectType.ManeuverNode ? "node" : "other";
                if (target.vessel != null) c.Focus = target.vessel.vesselName ?? c.Focus;
                if (target.celestialBody != null) c.Focus = target.celestialBody.bodyName;
            }
            c.Pivot = V(E(ScaledSpace.ScaledToLocalSpace(pivotScaled) - sun.position));
            if (map)
            {
                c.Eye = V(E(((Vector3d)unity.transform.position - pivotScaled) * ScaledSpace.ScaleFactor));
                c.Forward = Unit(E(unity.transform.forward));
                c.Up = Unit(E(unity.transform.up));
                return c;
            }
            // PlanetariumCamera.LateUpdate's pose: the pivot turned by the heading (plus Planetarium's inverse
            // rotation) about up, then by the pitch about its right; the camera at back * distance in the pivot's
            // space (its scale), looking at the pivot.
            Quaternion q = Quaternion.AngleAxis(hdg * Mathf.Rad2Deg + (float)Planetarium.InverseRotAngle, Vector3.up) *
                           Quaternion.AngleAxis(pitch * Mathf.Rad2Deg, Vector3.right);
            Transform pivot = cam.GetPivot();
            double scale = pivot != null ? pivot.lossyScale.x : 1;
            if (!(scale > 0) || double.IsInfinity(scale)) scale = 1;
            Vector3d offset = (Vector3d)(q * Vector3.back) * (distance * scale);
            c.Eye = V(E(offset * ScaledSpace.ScaleFactor));
            c.Forward = Unit(E(q * Vector3.forward));
            c.Up = Unit(E(q * Vector3.up));
            return c;
        }
    }
}
