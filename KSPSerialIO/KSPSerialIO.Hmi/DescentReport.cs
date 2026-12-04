using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// Where the active vessel comes down, for the Raspberry Pi HMI's DESCENT view (user, 2026-12-02): the ballistic
    /// path from now to the first point where it meets the real terrain (or the sea), on the rotating body, without
    /// drag. KSPHMIFlight.Descent returns it as text (format v1, docs/hmi.rst "DESCENT view"); the work is done on
    /// Unity's main thread inside that call, at most twice a second.
    ///
    /// The path is KSP's own orbit (Orbit.getPositionAtUT, the current patch only), sampled forward to the next
    /// periapsis; each point's ground is CelestialBody.TerrainAltitude under it after the body has turned for that
    /// long. The impact speed relative to the ground comes from the Jacobi integral of the rotating frame (exact
    /// without drag), its vertical part from the orbit. When MechJeb's landing predictions are running (its landing
    /// autopilot or the Landing Guidance window), their landing site and time, which include drag, are added.
    /// </summary>
    public static class DescentReport
    {
        private const int ProfileSamples = 48;
        private const int MaxSteps = 2000;
        private static float cachedAt = -10f;
        private static string cached = "v1 none";
        private static string lastError = "";

        /// <summary>KSPHMIFlight.Descent: the report, rebuilt when older than half a second.</summary>
        public static string Report()
        {
            if (Time.unscaledTime - cachedAt < 0.5f) return cached;
            cachedAt = Time.unscaledTime;
            try
            {
                cached = Build(FlightGlobals.ActiveVessel);
            }
            catch (Exception e)
            {
                if (e.Message != lastError) Debug.LogWarning("KSPSerialIO[HMI] descent report failed: " + e);
                lastError = e.Message;
                cached = "v1 none error=" + Uri.EscapeDataString(e.Message);
            }
            return cached;
        }

        private struct Point
        {
            public double T, Lat, Lon, Alt, Ground, Raw;
        }

        private static Point At(Orbit o, CelestialBody b, double now, double t, double degreesPerSecond)
        {
            Vector3d p = o.getPositionAtUT(t);
            Point s;
            s.T = t;
            s.Lat = b.GetLatitude(p);
            s.Lon = Wrap(b.GetLongitude(p) - (t - now) * degreesPerSecond);  // the ground has turned under the path
            s.Alt = b.GetAltitude(p);
            s.Raw = b.pqsController != null ? b.TerrainAltitude(s.Lat, s.Lon, true) : 0;
            s.Ground = b.ocean ? Math.Max(0, s.Raw) : s.Raw;
            return s;
        }

        private static double Wrap(double lon)
        {
            lon %= 360;
            if (lon > 180) lon -= 360;
            if (lon <= -180) lon += 360;
            return lon;
        }

        private static string Build(Vessel v)
        {
            if (v == null || v.orbit == null) return "v1 none";
            if (v.situation == Vessel.Situations.LANDED || v.situation == Vessel.Situations.SPLASHED ||
                v.situation == Vessel.Situations.PRELAUNCH)
                return "v1 none";
            Orbit o = v.orbit;
            CelestialBody b = o.referenceBody;
            double highest = b.pqsController != null ? Math.Max(0, b.pqsController.mapMaxHeight) : 0;
            if (o.PeA > highest) return "v1 none";  // the path clears every mountain
            double horizon = o.timeToPe;
            if (!(horizon > 0) || double.IsInfinity(horizon)) return "v1 none";  // leaving on an open orbit
            double now = Planetarium.GetUniversalTime();
            double turn = b.rotates && Math.Abs(b.rotationPeriod) > 1 ? 360.0 / b.rotationPeriod : 0;

            // March forward with steps no longer than a third of the time the clearance takes at the current speed.
            Point prev = At(o, b, now, now, turn), hit = prev;
            bool found = false;
            double t = now;
            for (int i = 0; i < MaxSteps && !found; ++i)
            {
                double speed = Math.Max(1, o.getOrbitalVelocityAtUT(t).magnitude);
                double clear = Math.Max(0, prev.Alt - prev.Ground);
                double dt = Math.Max(0.05, Math.Min(horizon / 60, 0.35 * clear / speed));
                double next = Math.Min(now + horizon, t + dt);
                Point s = At(o, b, now, next, turn);
                if (s.Alt <= s.Ground)
                {
                    double lo = t, hi = next;  // above at lo, below at hi
                    hit = s;
                    for (int k = 0; k < 30 && hi - lo > 1e-3; ++k)
                    {
                        double mid = (lo + hi) / 2;
                        Point m = At(o, b, now, mid, turn);
                        if (m.Alt <= m.Ground) { hi = mid; hit = m; }
                        else lo = mid;
                    }
                    found = true;
                }
                prev = s;
                t = next;
                if (t >= now + horizon) break;
            }
            if (!found) return "v1 none";

            var inv = CultureInfo.InvariantCulture;
            var sb = new StringBuilder("v1 source=path");
            Action<string, double, string> put = (k, x, f) => sb.Append(' ').Append(k).Append('=').Append(x.ToString(f, inv));
            double mu = b.gravParameter, omega = turn * Math.PI / 180;
            double rNow = b.Radius + v.altitude, rHit = b.Radius + hit.Ground;
            double rhoNow = rNow * Math.Cos(v.latitude * Math.PI / 180), rhoHit = rHit * Math.Cos(hit.Lat * Math.PI / 180);
            double speed2 = v.srfSpeed * v.srfSpeed + 2 * mu * (1 / rHit - 1 / rNow) + omega * omega * (rhoHit * rhoHit - rhoNow * rhoNow);
            Vector3d relPos = o.getRelativePositionAtUT(hit.T), relVel = o.getOrbitalVelocityAtUT(hit.T);
            double down = -Vector3d.Dot(relVel, relPos.normalized);  // the radial part is the same in the turning frame
            put("in", hit.T - now, "0.###");
            put("lat", hit.Lat, "0.#####");
            put("lon", hit.Lon, "0.#####");
            put("ground", hit.Ground, "0.#");
            sb.Append(" water=").Append(b.ocean && hit.Raw < 0 ? 1 : 0);
            sb.Append(" ocean=").Append(b.ocean ? 1 : 0);
            string biome = ScienceUtil.GetExperimentBiome(b, hit.Lat, hit.Lon);
            if (!string.IsNullOrEmpty(biome)) sb.Append(" biome=").Append(Uri.EscapeDataString(biome));
            put("speed", Math.Sqrt(Math.Max(0, speed2)), "0.#");
            put("down", down, "0.#");
            put("radar", v.radarAltitude, "0.#");
            put("elevation", b.ocean ? Math.Max(0, v.terrainAltitude) : v.terrainAltitude, "0.#");
            put("g", mu / (rHit * rHit), "0.####");
            put("mass", v.totalMass * 1000, "0.#");
            put("thrust", AvailableThrust(v), "0.#");
            put("range", Range(b, v.latitude, v.longitude, hit.Lat, hit.Lon), "0");
            if (b.ocean && hit.Raw < 0) put("depth", -hit.Raw, "0");  // the bed under the splashdown
            else if (b.pqsController != null) put("slope", Slope(b, hit.Lat, hit.Lon), "0.#");
            if (b.pqsController != null) sb.Append(" terrain=").Append(TerrainTiles.Signature(b).ToString("x8", inv));
            List<TerrainFormat.Site> sites = TerrainTiles.Landmarks(b);
            if (sites.Count > 0) sb.Append(" sites=").Append(TerrainFormat.Sites(sites));

            double mjUT;
            Vector3d mjWorld;
            try
            {
                if (MechJebBridge.LandingPrediction(v, out mjUT, out mjWorld) && mjUT > now)
                {
                    double lat = b.GetLatitude(mjWorld), lon = Wrap(b.GetLongitude(mjWorld));
                    put("mj_in", mjUT - now, "0.###");
                    put("mj_lat", lat, "0.#####");
                    put("mj_lon", lon, "0.#####");
                }
            }
            catch (Exception)
            {
                // MechJeb is optional: its predictions only add to the report
            }

            // The profile: evenly in time from now to the impact.
            sb.Append(" profile=");
            Point first = At(o, b, now, now, turn);
            for (int i = 0; i <= ProfileSamples; ++i)
            {
                Point s = i == ProfileSamples ? hit : At(o, b, now, now + (hit.T - now) * i / ProfileSamples, turn);
                if (i > 0) sb.Append(';');
                sb.Append(Range(b, first.Lat, first.Lon, s.Lat, s.Lon).ToString("0", inv)).Append(',')
                  .Append(s.Alt.ToString("0", inv)).Append(',')
                  .Append(s.Ground.ToString("0", inv)).Append(',')
                  .Append(s.Lat.ToString("0.###", inv)).Append(',')
                  .Append(s.Lon.ToString("0.###", inv));
            }
            return sb.ToString();
        }

        /// <summary>The ground's slope at a point, degrees, from four terrain samples 20 m around it.</summary>
        private static double Slope(CelestialBody b, double lat, double lon)
        {
            const double d = 20;
            double dLat = d / b.Radius * 180 / Math.PI, dLon = dLat / Math.Max(0.01, Math.Cos(lat * Math.PI / 180));
            double north = b.TerrainAltitude(lat + dLat, lon, true), south = b.TerrainAltitude(lat - dLat, lon, true);
            double east = b.TerrainAltitude(lat, lon + dLon, true), west = b.TerrainAltitude(lat, lon - dLon, true);
            double gx = (east - west) / (2 * d), gy = (north - south) / (2 * d);
            return Math.Atan(Math.Sqrt(gx * gx + gy * gy)) * 180 / Math.PI;
        }

        /// <summary>Great-circle distance on the sea-level sphere, m.</summary>
        private static double Range(CelestialBody b, double lat1, double lon1, double lat2, double lon2)
        {
            double p1 = lat1 * Math.PI / 180, p2 = lat2 * Math.PI / 180, dl = (lon2 - lon1) * Math.PI / 180;
            double h = Math.Sin((p2 - p1) / 2) * Math.Sin((p2 - p1) / 2) + Math.Cos(p1) * Math.Cos(p2) * Math.Sin(dl / 2) * Math.Sin(dl / 2);
            return 2 * b.Radius * Math.Asin(Math.Min(1, Math.Sqrt(h)));
        }

        /// <summary>Full-throttle thrust of the running engines here and now, N.</summary>
        private static double AvailableThrust(Vessel v)
        {
            double total = 0;
            foreach (Part p in v.parts)
                foreach (PartModule m in p.Modules)
                {
                    var e = m as ModuleEngines;
                    if (e == null || !e.EngineIgnited || !e.isOperational) continue;
                    double vacuum = e.atmosphereCurve.Evaluate(0);
                    double scale = vacuum > 0 && e.realIsp > 0 ? e.realIsp / vacuum : 1;
                    total += e.maxThrust * (e.thrustPercentage / 100.0) * scale * 1000;  // kN to N
                }
            return total;
        }
    }
}
