using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Text;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The Pi's DESCENT ground map tiles (TerrainFormat, docs/hmi.rst "DESCENT view"; user, 2026-12-04: as realistic as
    /// possible, from the game's own world). Stock and modded (Kopernicus, Parallax) terrain is procedural, so every
    /// cell comes from the live PQS: the height from PQS.GetSurfaceHeight (what CelestialBody.TerrainAltitude uses)
    /// and the colour the game paints that vertex with, by running the PQS mods' OnVertexBuild on the build data the
    /// height pass left, and the biome from ScienceUtil. KSPHMIFlight.TerrainTile(body, level, x, y) only reads: a
    /// tile not built yet is queued and answers "v1 pending"; this addon samples the queue on Unity's main thread
    /// within FrameBudgetMs per frame, keeps the last tiles in memory and saves each one in
    /// GameData/KSPSerialIO/PluginData/TerrainTiles/BODY-SIG/ so it is built once per terrain (never in the repo).
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class TerrainTiles : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Main-thread time spent sampling per frame, ms.</summary>
        public const double FrameBudgetMs = 3.0;
        private const int MaxQueued = 48, MaxInMemory = 192;

        private sealed class Job
        {
            public string Key, Body;
            public int Level, X, Y, Next;
            public uint Signature;
            public short[] Heights;
            public byte[] Rgb, Biome;
            public List<string> Biomes;
            public Dictionary<string, byte> BiomeIndex;
            public double Ms;
            public int Frames;
        }

        private static readonly LinkedList<Job> queue = new LinkedList<Job>();
        private static readonly Dictionary<string, string> tiles = new Dictionary<string, string>();
        private static readonly Queue<string> order = new Queue<string>();
        private static readonly Dictionary<string, uint> signatures = new Dictionary<string, uint>();
        private static readonly HashSet<string> logged = new HashSet<string>();
        private static FieldInfo vbDataField, modsField, modCountField;
        private static readonly Dictionary<PQSMod, bool> brokenMods = new Dictionary<PQSMod, bool>();

        private static string Folder
        {
            get { return Path.Combine(KSPUtil.ApplicationRootPath, "GameData/KSPSerialIO/PluginData/TerrainTiles"); }
        }

        /// <summary>True while tiles wait to be sampled (BodyReliefs waits for them).</summary>
        public static bool Busy
        {
            get { return queue.Count > 0; }
        }

        /// <summary>KSPHMIFlight.TerrainTile: the tile's text, "v1 pending" while it is sampled, "v1 none" when the body
        /// has no terrain or the tile does not exist.</summary>
        public static string Get(string bodyName, int level, int x, int y)
        {
            if (!TerrainFormat.Valid(level, x, y)) return "v1 none error=no%20such%20tile";
            CelestialBody body = Find(bodyName);
            if (body == null || body.pqsController == null) return "v1 none";
            uint sig = Signature(body);
            string key = Key(body, sig, level, x, y);
            string text;
            if (tiles.TryGetValue(key, out text)) return text;
            try
            {
                string file = Path.Combine(Folder, key + ".txt");
                if (File.Exists(file))
                {
                    text = File.ReadAllText(file, Encoding.ASCII).Trim();
                    if (text.StartsWith("v1 tile ")) return Remember(key, text);
                }
            }
            catch (Exception e)
            {
                if (logged.Add("read" + e.Message)) Debug.LogWarning(Tag + "terrain tile cache unreadable: " + e.Message);
            }
            foreach (Job j in queue)
                if (j.Key == key) return "v1 pending";
            int n = TerrainFormat.Size * TerrainFormat.Size;
            queue.AddLast(new Job
            {
                Key = key, Body = body.bodyName, Level = level, X = x, Y = y, Signature = sig, Heights = new short[n],
                Rgb = new byte[n * 3], Biome = new byte[n], Biomes = new List<string>(), BiomeIndex = new Dictionary<string, byte>(),
            });
            while (queue.Count > MaxQueued) queue.RemoveFirst();  // the oldest requests: the map has moved on
            return "v1 pending";
        }

        /// <summary>The body's terrain signature: its radius and PQS mods, so a terrain mod change rebuilds the cache.</summary>
        public static uint Signature(CelestialBody body)
        {
            uint sig;
            if (signatures.TryGetValue(body.bodyName, out sig)) return sig;
            var sb = new StringBuilder("v1 ").Append(body.bodyName).Append(' ').Append(body.Radius.ToString("R"));
            PQS pqs = body.pqsController;
            if (pqs != null)
            {
                sb.Append(' ').Append(pqs.radius.ToString("R")).Append(' ').Append(pqs.mapMaxHeight.ToString("R"));
                PQSMod[] mods = Mods(pqs);
                if (mods != null)
                    foreach (PQSMod m in mods)
                        if (m != null) sb.Append(' ').Append(m.GetType().FullName).Append(':').Append(m.name).Append(':').Append(m.order);
            }
            sig = TerrainFormat.Hash(sb.ToString());
            signatures[body.bodyName] = sig;
            return sig;
        }

        private static string Key(CelestialBody body, uint sig, int level, int x, int y)
        {
            return ShipReportFormat.Escape(body.bodyName) + "-" + sig.ToString("x8") + "/" + level + "_" + x + "_" + y;
        }

        private static CelestialBody Find(string name)
        {
            if (FlightGlobals.Bodies == null) return null;
            foreach (CelestialBody b in FlightGlobals.Bodies)
                if (b != null && b.bodyName == name) return b;
            return null;
        }

        private static string Remember(string key, string text)
        {
            if (!tiles.ContainsKey(key)) order.Enqueue(key);
            tiles[key] = text;
            while (order.Count > MaxInMemory) tiles.Remove(order.Dequeue());
            return text;
        }

        private static PQSMod[] Mods(PQS pqs)
        {
            if (modsField == null)
            {
                const BindingFlags f = BindingFlags.NonPublic | BindingFlags.Instance;
                modsField = typeof(PQS).GetField("mods", f);
                modCountField = typeof(PQS).GetField("modCount", f);
                vbDataField = typeof(PQS).GetField("vbData", BindingFlags.NonPublic | BindingFlags.Static);
            }
            PQSMod[] mods = modsField != null ? modsField.GetValue(pqs) as PQSMod[] : null;
            if (mods == null) return null;
            int count = modCountField != null ? (int)modCountField.GetValue(pqs) : mods.Length;
            if (count >= mods.Length) return mods;
            PQSMod[] used = new PQSMod[Math.Max(0, count)];
            Array.Copy(mods, used, used.Length);
            return used;
        }

        /// <summary>Unity: sample queued tiles within the frame budget.</summary>
        public void Update()
        {
            if (queue.Count == 0) return;
            var watch = Stopwatch.StartNew();
            while (queue.Count > 0 && watch.Elapsed.TotalMilliseconds < FrameBudgetMs)
            {
                Job job = queue.First.Value;
                CelestialBody body = Find(job.Body);
                if (body == null || body.pqsController == null)
                {
                    queue.RemoveFirst();
                    continue;
                }
                double start = watch.Elapsed.TotalMilliseconds;
                bool done;
                try
                {
                    done = Sample(job, body, watch);
                }
                catch (Exception e)
                {
                    if (logged.Add("sample" + e.Message)) Debug.LogWarning(Tag + "terrain tile of " + job.Body + " failed: " + e);
                    queue.RemoveFirst();
                    continue;
                }
                job.Ms += watch.Elapsed.TotalMilliseconds - start;
                if (!done) break;
                queue.RemoveFirst();
                Finish(job, body);
            }
            foreach (Job j in queue)
            {
                if (j.Next > 0) ++j.Frames;
                break;
            }
        }

        /// <summary>Sample cells of the job until the budget runs out; true when the tile is complete.</summary>
        private static bool Sample(Job job, CelestialBody body, Stopwatch watch)
        {
            int size = TerrainFormat.Size, n = size * size;
            PQS pqs = body.pqsController;
            PQSMod[] mods = Mods(pqs);
            PQS.VertexBuildData data = null;
            while (job.Next < n)
            {
                if ((job.Next & 7) == 0 && watch.Elapsed.TotalMilliseconds >= FrameBudgetMs) return false;
                int i = job.Next % size, j = job.Next / size;
                double lat, lon;
                TerrainFormat.Cell(job.Level, job.X, job.Y, size, i, j, out lat, out lon);
                double height = pqs.GetSurfaceHeight(body.GetRelSurfaceNVector(lat, lon)) - pqs.radius;
                job.Heights[job.Next] = TerrainFormat.Height(height);
                // The colour: the same build data, through every mod's vertex pass (as PQS.Mod_OnVertexBuild does).
                if (data == null && vbDataField != null) data = vbDataField.GetValue(null) as PQS.VertexBuildData;
                if (data != null && mods != null)
                {
                    data.vertColor = Color.black;
                    foreach (PQSMod m in mods)
                    {
                        if (m == null || !m.modEnabled || brokenMods.ContainsKey(m)) continue;
                        try
                        {
                            m.OnVertexBuild(data);
                        }
                        catch (Exception e)
                        {
                            brokenMods[m] = true;  // a mod that needs a real quad: leave it out from now on
                            if (logged.Add("mod" + m.GetType().Name))
                                Debug.Log(Tag + "terrain colour skips " + m.GetType().Name + " on " + body.bodyName + ": " + e.Message);
                        }
                    }
                    Color c = data.vertColor;
                    job.Rgb[3 * job.Next] = (byte)Mathf.Clamp(Mathf.RoundToInt(c.r * 255), 0, 255);
                    job.Rgb[3 * job.Next + 1] = (byte)Mathf.Clamp(Mathf.RoundToInt(c.g * 255), 0, 255);
                    job.Rgb[3 * job.Next + 2] = (byte)Mathf.Clamp(Mathf.RoundToInt(c.b * 255), 0, 255);
                }
                string biome = body.BiomeMap != null ? ScienceUtil.GetExperimentBiome(body, lat, lon) : "";
                byte index = 255;
                if (!string.IsNullOrEmpty(biome) && !job.BiomeIndex.TryGetValue(biome, out index))
                {
                    index = job.Biomes.Count < 255 ? (byte)job.Biomes.Count : (byte)255;
                    if (index != 255)
                    {
                        job.Biomes.Add(biome);
                        job.BiomeIndex[biome] = index;
                    }
                }
                job.Biome[job.Next] = index;
                ++job.Next;
            }
            return true;
        }

        private static void Finish(Job job, CelestialBody body)
        {
            int size = TerrainFormat.Size;
            string text = TerrainFormat.Tile(job.Body, job.Level, job.X, job.Y, size, job.Signature, body.ocean, job.Heights,
                                             job.Rgb, job.Biomes, job.Biome);
            Remember(job.Key, text);
            Debug.Log(Tag + "terrain tile " + job.Key + ": " + (size * size) + " cells in " + job.Ms.ToString("0.0") + " ms over " +
                      (job.Frames + 1) + " frames (" + (job.Ms * 1000 / (size * size)).ToString("0.0") + " us per cell)");
            try
            {
                string file = Path.Combine(Folder, job.Key + ".txt");
                Directory.CreateDirectory(Path.GetDirectoryName(file));
                File.WriteAllText(file + ".tmp", text, Encoding.ASCII);  // a cut write must not leave a half tile
                if (File.Exists(file)) File.Delete(file);
                File.Move(file + ".tmp", file);
            }
            catch (Exception e)
            {
                if (logged.Add("write" + e.Message)) Debug.LogWarning(Tag + "terrain tile not saved: " + e.Message);
            }
        }

        /// <summary>Launch sites and contract waypoints on `body`, for the Descent report's sites= word.</summary>
        public static List<TerrainFormat.Site> Landmarks(CelestialBody body)
        {
            var sites = new List<TerrainFormat.Site>();
            try
            {
                PSystemSetup setup = PSystemSetup.Instance;
                if (setup != null && setup.LaunchSites != null)
                    foreach (LaunchSite s in setup.LaunchSites)
                    {
                        if (s == null || s.Body != body || s.spawnPoints == null || s.spawnPoints.Length == 0) continue;
                        LaunchSite.SpawnPoint p = s.spawnPoints[0];
                        double lat = p.latitude, lon = p.longitude, alt;
                        if (!p.latlonaltSet) p.GetSpawnPointLatLonAlt(out lat, out lon, out alt);
                        string name = setup.GetLaunchSiteDisplayName(s.name);
                        sites.Add(new TerrainFormat.Site
                        {
                            Kind = s.name == "LaunchPad" ? "ksc" : "site", Lat = lat, Lon = lon,
                            Name = s.name == "LaunchPad" ? "KSC" : string.IsNullOrEmpty(name) ? s.name : name,
                        });
                    }
            }
            catch (Exception e)
            {
                if (logged.Add("sites" + e.Message)) Debug.LogWarning(Tag + "launch sites unavailable: " + e.Message);
            }
            try
            {
                FinePrint.WaypointManager wm = FinePrint.WaypointManager.Instance();
                if (wm != null && wm.Waypoints != null)
                    foreach (FinePrint.Waypoint w in wm.Waypoints)
                        if (w != null && w.visible && w.celestialName == body.bodyName)
                            sites.Add(new TerrainFormat.Site { Kind = "waypoint", Lat = w.latitude, Lon = w.longitude, Name = w.name });
            }
            catch (Exception e)
            {
                if (logged.Add("wp" + e.Message)) Debug.LogWarning(Tag + "contract waypoints unavailable: " + e.Message);
            }
            return sites;
        }
    }
}
