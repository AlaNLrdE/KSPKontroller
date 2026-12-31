using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Text;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The bodies' relief for the Pi's MAP VIEW (user, 2026-12-04: "bodies must be real 3D bodies; Minmus' surface is
    /// not flat"): a global 512 x 256 height map per body (BodyLookFormat.Relief) from the live PQS
    /// (PQS.GetSurfaceHeight, what TerrainTiles and CelestialBody.TerrainAltitude use, so Kopernicus and Parallax
    /// terrain are included). KSPHMIBodies.Relief(name) only reads: a relief not built yet is queued and answers
    /// "v1 pending"; this addon samples it on Unity's thread within FrameBudgetMs per frame, and only while
    /// TerrainTiles has nothing queued (the DESCENT map comes first). Kept in memory (the last few) and saved in
    /// GameData/KSPSerialIO/PluginData/BodyReliefs/NAME-SIG.txt, so each terrain is sampled once.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class BodyReliefs : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        /// <summary>Main-thread time spent sampling per frame, ms.</summary>
        public const double FrameBudgetMs = 3.0;
        private const int MaxInMemory = 6, MaxQueued = 4;

        private sealed class Job
        {
            public string Key, Body, Sig;
            public short[] Heights;
            public int Next, Frames;
            public double Ms;
        }

        private static readonly LinkedList<Job> queue = new LinkedList<Job>();
        private static readonly Dictionary<string, string> reliefs = new Dictionary<string, string>();
        private static readonly Queue<string> order = new Queue<string>();
        private static readonly HashSet<string> logged = new HashSet<string>();

        private static string Folder
        {
            get { return Path.Combine(KSPUtil.ApplicationRootPath, "GameData/KSPSerialIO/PluginData/BodyReliefs"); }
        }

        /// <summary>KSPHMIBodies.Relief: the relief's text, "v1 pending" while it is sampled, "v1 none" for a body
        /// without terrain (the Sun, gas giants).</summary>
        public static string Get(string name)
        {
            CelestialBody body = null;
            if (FlightGlobals.Bodies != null)
                foreach (CelestialBody b in FlightGlobals.Bodies)
                    if (b != null && b.bodyName == name) body = b;
            if (body == null || body.pqsController == null) return BodyLookFormat.ReliefNone;
            string sig = TerrainTiles.Signature(body).ToString("x8");
            string key = Uri.EscapeDataString(name) + "-" + sig;
            string text;
            if (reliefs.TryGetValue(key, out text)) return text;
            try
            {
                string file = Path.Combine(Folder, key + ".txt");
                if (File.Exists(file))
                {
                    text = File.ReadAllText(file, Encoding.ASCII).Trim();
                    if (text.StartsWith("v1 relief ")) return Remember(key, text);
                }
            }
            catch (Exception e)
            {
                if (logged.Add("read" + e.Message)) Debug.LogWarning(Tag + "relief cache unreadable: " + e.Message);
            }
            foreach (Job j in queue)
                if (j.Key == key) return BodyLookFormat.ReliefPending;
            queue.AddLast(new Job
            {
                Key = key, Body = name, Sig = sig,
                Heights = new short[BodyLookFormat.ReliefWidth * BodyLookFormat.ReliefHeight],
            });
            while (queue.Count > MaxQueued) queue.RemoveFirst();
            return BodyLookFormat.ReliefPending;
        }

        private static string Remember(string key, string text)
        {
            if (!reliefs.ContainsKey(key)) order.Enqueue(key);
            reliefs[key] = text;
            while (order.Count > MaxInMemory) reliefs.Remove(order.Dequeue());
            return text;
        }

        /// <summary>Unity: sample the first queued relief within the frame budget.</summary>
        public void Update()
        {
            if (queue.Count == 0 || TerrainTiles.Busy) return;
            Job job = queue.First.Value;
            CelestialBody body = null;
            foreach (CelestialBody b in FlightGlobals.Bodies)
                if (b != null && b.bodyName == job.Body) body = b;
            if (body == null || body.pqsController == null)
            {
                queue.RemoveFirst();
                return;
            }
            var watch = Stopwatch.StartNew();
            int w = BodyLookFormat.ReliefWidth, h = BodyLookFormat.ReliefHeight, n = w * h;
            try
            {
                PQS pqs = body.pqsController;
                while (job.Next < n)
                {
                    if ((job.Next & 15) == 0 && watch.Elapsed.TotalMilliseconds >= FrameBudgetMs) break;
                    double lat, lon;
                    BodyLookFormat.ReliefCell(w, h, job.Next % w, job.Next / w, out lat, out lon);
                    job.Heights[job.Next] = TerrainFormat.Height(pqs.GetSurfaceHeight(body.GetRelSurfaceNVector(lat, lon)) - pqs.radius);
                    ++job.Next;
                }
            }
            catch (Exception e)
            {
                if (logged.Add(job.Body + e.Message)) Debug.LogWarning(Tag + "relief of " + job.Body + " failed: " + e.Message);
                queue.RemoveFirst();
                Remember(job.Key, BodyLookFormat.ReliefNone);
                return;
            }
            job.Ms += watch.Elapsed.TotalMilliseconds;
            ++job.Frames;
            if (job.Next < n) return;
            queue.RemoveFirst();
            string text = BodyLookFormat.Relief(job.Body, w, h, job.Sig, body.ocean, job.Heights);
            Remember(job.Key, text);
            Debug.Log(Tag + "relief of " + job.Body + ": " + w + "x" + h + " heights in " + job.Ms.ToString("0") + " ms over " + job.Frames +
                      " frames (" + (job.Ms * 1000 / n).ToString("0.0") + " us per cell)");
            try
            {
                Directory.CreateDirectory(Folder);
                string file = Path.Combine(Folder, job.Key + ".txt");
                File.WriteAllText(file + ".tmp", text, Encoding.ASCII);  // a cut write must not leave a half relief
                if (File.Exists(file)) File.Delete(file);
                File.Move(file + ".tmp", file);
            }
            catch (Exception e)
            {
                if (logged.Add("write" + e.Message)) Debug.LogWarning(Tag + "relief not saved: " + e.Message);
            }
        }
    }
}
