using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Threading;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// What every celestial body really looks like, for the Raspberry Pi HMI's planet drawings (user, 2026-12-02:
    /// Duna stayed red with BodyThemes' "Duna is alive"; 2026-12-04: "in MAP VIEW Kerbin looks horrible, in the game
    /// it looks perfect"). Reads the colour map the game paints each body's map-view sphere with (its scaled-space
    /// material, after every theme and visual mod has changed it): one GPU blit to at most 2048 x 1024, read back in
    /// strips spread over frames (at most FrameBudgetMs of Unity's thread per frame), then on a pool thread a
    /// 512 x 256 RGB look (KSPHMIBodies.Look, format v1) and a PNG detail look (Details / DetailPart, format v2;
    /// RGBA when the alpha channel is the oceans' gloss mask), kept in BodyLookCache and saved in
    /// PluginData/BodyLooks for later sessions. Parallax Continued and Kopernicus load a body's scaled colour map only
    /// while the body is in view (a 4 x 4 placeholder otherwise): a once-a-second watch captures each body as soon as
    /// its real texture appears, and the last capture is kept. Runs in flight and the Tracking Station.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.AllGameScenes, false)]
    public class BodyLooks : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const float WatchSeconds = 1f, PassSeconds = 600f;
        private const double FrameBudgetMs = 3.0;
        private readonly Queue<CelestialBody> pending = new Queue<CelestialBody>();
        private readonly HashSet<string> queued = new HashSet<string>();
        /// <summary>Body -> the texture (instance, size) read this session: the watch captures again when it changes.</summary>
        private readonly Dictionary<string, string> read = new Dictionary<string, string>();
        private readonly HashSet<string> logged = new HashSet<string>();
        private float nextWatch, nextPass;
        private Capture active;

        private static readonly string[] ColorProperties = { "_MainTex", "_ColorMap", "_Diffuse", "_BaseMap", "_MainTexture", "_ColorTex" };
        private static readonly string[] NotColour =
        {
            "normal", "bump", "height", "detail", "movement", "rim", "atmo", "noise", "flow", "spec", "emiss", "night",
            "city", "light", "shadow", "cloud", "mask", "ramp", "steep", "ocean", "occlusion", "_ao", "cube", "lut"
        };
        /// <summary>Finished pool jobs, drained on Unity's thread.</summary>
        private static readonly List<Result> done = new List<Result>();

        private sealed class Capture
        {
            public string Name, Source;
            public int W, H, Row, Rows = 64, Frames;
            public byte[] Rgba;
            public RenderTexture Target;
            public Texture2D Strip;
            public double Busiest, Total;
        }

        private sealed class Result
        {
            public string Name, Log;
            public byte[] Rgb;
            public int W, H;
            public BodyLookFormat.Detail Detail;
            public string Error;
        }

        /// <summary>Unity: only flight and the Tracking Station draw planets on the Pi.</summary>
        public void Start()
        {
            if (HighLogic.LoadedScene != GameScenes.FLIGHT && HighLogic.LoadedScene != GameScenes.TRACKSTATION)
            {
                enabled = false;
                return;
            }
            BodyLookCache.LoadOnce();
            nextWatch = Time.realtimeSinceStartup + 3f;  // let Kopernicus finish its scaled-space setup
            nextPass = nextWatch + PassSeconds;
        }

        /// <summary>Unity: the capture in progress (a few strips), else the watch once a second.</summary>
        public void Update()
        {
            Drain();
            if (active != null)
            {
                Step();
                return;
            }
            float now = Time.realtimeSinceStartup;
            if (now >= nextWatch && FlightGlobals.Bodies != null)
            {
                nextWatch = now + WatchSeconds;
                if (now >= nextPass)  // a theme may repaint a texture in place: read every body again now and then
                {
                    nextPass = now + PassSeconds;
                    read.Clear();
                }
                Watch();
            }
            if (pending.Count > 0)
            {
                CelestialBody body = pending.Dequeue();
                queued.Remove(body.bodyName);
                try
                {
                    Begin(body);
                }
                catch (Exception e)
                {
                    Abort();
                    if (logged.Add(body.bodyName + e.Message))
                        Debug.LogWarning(Tag + "body look of " + body.bodyName + " failed: " + e.Message);
                }
            }
        }

        /// <summary>Unity: a capture in progress frees its render texture.</summary>
        public void OnDestroy()
        {
            Abort();
        }

        /// <summary>Queue every body whose real colour map is not the one read this session.</summary>
        private void Watch()
        {
            foreach (CelestialBody b in FlightGlobals.Bodies)
            {
                if (b == null || (Planetarium.fetch != null && b == Planetarium.fetch.Sun) || queued.Contains(b.bodyName)) continue;
                string property, seen;
                Texture texture = ColourMap(b, out property, out seen);
                if (texture == null) continue;
                string last;
                if (read.TryGetValue(b.bodyName, out last) && last == Key(texture)) continue;
                pending.Enqueue(b);
                queued.Add(b.bodyName);
            }
        }

        private static string Key(Texture t)
        {
            return t.GetInstanceID() + ":" + t.width + "x" + t.height;
        }

        /// <summary>The body's colour map: a named colour property, else the largest wide texture whose name is not a
        /// normal/height/detail map. Null (logged once) when there is none or only a placeholder.</summary>
        private Texture ColourMap(CelestialBody body, out string property, out string seen)
        {
            property = seen = null;
            Renderer renderer = body.scaledBody != null ? body.scaledBody.GetComponent<Renderer>() : null;
            Material material = renderer != null ? renderer.sharedMaterial : null;
            if (material == null) return null;
            Texture best = null;
            foreach (string name in ColorProperties)
                if (material.HasProperty(name) && material.GetTexture(name) != null)
                {
                    best = material.GetTexture(name);
                    property = name;
                    break;
                }
            if (best == null)
            {
                var all = new StringBuilder();
                foreach (string name in material.GetTexturePropertyNames())
                {
                    Texture t = material.GetTexture(name);
                    all.Append(' ').Append(name).Append('=').Append(t != null ? t.width + "x" + t.height : "none");
                    if (t == null || t.dimension != UnityEngine.Rendering.TextureDimension.Tex2D || t.width < t.height * 3 / 2) continue;
                    string lower = name.ToLowerInvariant();
                    bool skip = false;
                    foreach (string word in NotColour) skip |= lower.Contains(word);
                    if (skip || (best != null && t.width <= best.width)) continue;
                    best = t;
                    property = name;
                }
                seen = all.ToString();
            }
            string shader = material.shader != null ? material.shader.name : "?";
            if (best == null)
            {
                if (logged.Add(body.bodyName + "#none"))
                    Debug.Log(Tag + "body look of " + body.bodyName + ": no colour map on shader " + shader + " (textures:" +
                              (seen ?? "") + ")");
                return null;
            }
            if (best.width < 64 || best.height < 32)
            {
                if (logged.Add(body.bodyName + "#placeholder"))
                    Debug.Log(Tag + "body look of " + body.bodyName + ": " + property + " on " + shader + " is a " + best.width + "x" +
                              best.height + " placeholder (Parallax / Kopernicus load the colour map while the body is in view)");
                return null;
            }
            return best;
        }

        /// <summary>One GPU blit of the colour map into a RenderTexture of the detail size; Step reads it back.</summary>
        private void Begin(CelestialBody body)
        {
            string property, seen;
            Texture texture = ColourMap(body, out property, out seen);
            if (texture == null) return;
            read[body.bodyName] = Key(texture);
            int w = BodyLookFormat.DetailWidth(texture.width), h = w / 2;
            var c = new Capture
            {
                Name = body.bodyName, W = w, H = h, Rgba = new byte[w * h * 4],
                Source = texture.name + " (" + property + ", " + texture.width + "x" + texture.height + ")"
            };
            var watch = Stopwatch.StartNew();
            c.Target = new RenderTexture(w, h, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB);
            c.Target.Create();
            Graphics.Blit(texture, c.Target);
            c.Total = c.Busiest = watch.Elapsed.TotalMilliseconds;
            active = c;  // read from the next frame on: the GPU has the blit done by then
        }

        /// <summary>Read strips of the blit until the frame's budget is spent; the last one hands the pixels to a pool thread.</summary>
        private void Step()
        {
            Capture c = active;
            var watch = Stopwatch.StartNew();
            RenderTexture previous = RenderTexture.active;
            try
            {
                if (c.Target == null || !c.Target.IsCreated()) throw new InvalidOperationException("render texture lost");
                RenderTexture.active = c.Target;
                // At least one strip per frame; another only while half the budget is left (a strip takes at most
                // about 1.5 ms: the strip height adapts to that).
                do
                {
                    double before = watch.Elapsed.TotalMilliseconds;
                    int n = Math.Min(c.Rows, c.H - c.Row);
                    if (c.Strip == null || c.Strip.height != n)
                    {
                        if (c.Strip != null) Destroy(c.Strip);
                        c.Strip = new Texture2D(c.W, n, TextureFormat.RGBA32, false);
                    }
                    c.Strip.ReadPixels(new UnityEngine.Rect(0, c.Row, c.W, n), 0, 0, false);
                    byte[] raw = c.Strip.GetRawTextureData();  // bottom row first, as the render texture's rows
                    for (int j = 0; j < n; ++j)
                        Buffer.BlockCopy(raw, j * c.W * 4, c.Rgba, (c.H - 1 - (c.Row + j)) * c.W * 4, c.W * 4);
                    c.Row += n;
                    double took = watch.Elapsed.TotalMilliseconds - before;
                    if (took > 1.5 && c.Rows > 8) c.Rows /= 2;
                    else if (took < .4 && c.Rows < 256) c.Rows *= 2;
                } while (c.Row < c.H && watch.Elapsed.TotalMilliseconds < FrameBudgetMs / 2);
            }
            catch (Exception e)
            {
                RenderTexture.active = previous;
                if (logged.Add(c.Name + e.Message)) Debug.LogWarning(Tag + "body look of " + c.Name + " failed: " + e.Message);
                Abort();
                return;
            }
            RenderTexture.active = previous;
            double ms = watch.Elapsed.TotalMilliseconds;
            c.Total += ms;
            c.Busiest = Math.Max(c.Busiest, ms);
            ++c.Frames;
            if (c.Row < c.H) return;
            active = null;
            Release(c);
            string folder = BodyLookCache.Folder;
            if (!ThreadPool.QueueUserWorkItem(_ => Encode(c, folder))) Encode(c, folder);
        }

        private void Abort()
        {
            if (active == null) return;
            Release(active);
            active = null;
        }

        private static void Release(Capture c)
        {
            if (c.Target != null)
            {
                c.Target.Release();
                Destroy(c.Target);
                c.Target = null;
            }
            if (c.Strip != null)
            {
                Destroy(c.Strip);
                c.Strip = null;
            }
        }

        /// <summary>Pool thread: the v1 look, the PNG and both files; no Unity object is touched.</summary>
        private static void Encode(Capture c, string folder)
        {
            var r = new Result { Name = c.Name };
            try
            {
                var watch = Stopwatch.StartNew();
                r.W = Math.Min(BodyLookFormat.BaseWidth, c.W);
                r.H = Math.Min(BodyLookFormat.BaseHeight, c.H);
                r.Rgb = BodyLookFormat.Downsample(c.Rgba, c.W, c.H, r.W, r.H);
                bool alpha = BodyLookFormat.AlphaIsMask(c.Rgba);
                byte[] png = BodyLookFormat.Png(c.W, c.H, c.Rgba, alpha);
                string hash = BodyLookFormat.Hash(png).ToString("x8");
                Directory.CreateDirectory(folder);
                File.WriteAllBytes(Path.Combine(folder, Uri.EscapeDataString(c.Name) + ".rgb"), r.Rgb);
                string file = BodyLookFormat.DetailFile(folder, c.Name, hash);
                if (!File.Exists(file) || new FileInfo(file).Length != png.Length)
                {
                    File.WriteAllBytes(file + ".tmp", png);
                    if (File.Exists(file)) File.Delete(file);
                    File.Move(file + ".tmp", file);
                }
                r.Detail = new BodyLookFormat.Detail { Name = c.Name, Width = c.W, Height = c.H, Hash = hash, Bytes = png.Length, File = file };
                r.Log = c.W + "x" + c.H + (alpha ? " RGBA" : " RGB") + " from " + c.Source + ": " + c.Frames + " frames, busiest " +
                        c.Busiest.ToString("F1") + " ms, " + c.Total.ToString("F1") + " ms in all; pool thread " +
                        watch.ElapsedMilliseconds + " ms, PNG " + (png.Length / 1024) + " kB";
            }
            catch (Exception e)
            {
                r.Error = e.Message;
            }
            lock (done) done.Add(r);
        }

        private void Drain()
        {
            List<Result> results;
            lock (done)
            {
                if (done.Count == 0) return;
                results = new List<Result>(done);
                done.Clear();
            }
            foreach (Result r in results)
            {
                if (r.Error != null)
                {
                    if (logged.Add(r.Name + r.Error)) Debug.LogWarning(Tag + "body look of " + r.Name + " not saved: " + r.Error);
                    continue;
                }
                bool changed = BodyLookCache.Put(r.Name, r.Rgb, r.W, r.H);
                changed |= BodyLookCache.PutDetail(r.Detail);
                if (changed) Debug.Log(Tag + "body look of " + r.Name + " captured, " + r.Log + ", revision " + BodyLookCache.Revision);
            }
        }
    }

    /// <summary>
    /// The captured body looks (BodyLooks writes on Unity's main thread, the kRPC service reads on the same thread).
    /// v1 looks are RGB maps in memory (top row north, left edge the texture's left edge); detail looks stay on disk
    /// as PNG files, read a part at a time when the Pi asks. Saved in GameData/KSPSerialIO/PluginData/BodyLooks:
    /// &lt;name&gt;.rgb (raw bytes, 512 x 256 or the 256 x 128 of older versions) and &lt;name&gt;-&lt;hash&gt;.png.
    /// </summary>
    public static class BodyLookCache
    {
        private sealed class Look
        {
            public int W, H;
            public byte[] Rgb;
            public uint Hash;
        }

        private static readonly Dictionary<string, Look> looks = new Dictionary<string, Look>();
        private static readonly Dictionary<string, BodyLookFormat.Detail> details = new Dictionary<string, BodyLookFormat.Detail>();
        private static bool loaded;

        /// <summary>Increases whenever a look or a detail look is added or changes.</summary>
        public static uint Revision { get; private set; }

        /// <summary>GameData/KSPSerialIO/PluginData/BodyLooks.</summary>
        public static string Folder
        {
            get { return Path.Combine(KSPUtil.ApplicationRootPath, "GameData/KSPSerialIO/PluginData/BodyLooks"); }
        }

        /// <summary>Read the saved looks once per game start (the detail looks' sizes from their PNG headers).</summary>
        public static void LoadOnce()
        {
            if (loaded) return;
            loaded = true;
            if (!Directory.Exists(Folder)) return;
            foreach (string file in Directory.GetFiles(Folder, "*.rgb"))
            {
                byte[] rgb = File.ReadAllBytes(file);
                int w = BodyLookFormat.BaseWidth, h = BodyLookFormat.BaseHeight;
                if (rgb.Length == 256 * 128 * 3)
                {
                    w = 256;
                    h = 128;
                }
                else if (rgb.Length != w * h * 3) continue;
                looks[Uri.UnescapeDataString(Path.GetFileNameWithoutExtension(file))] = new Look { W = w, H = h, Rgb = rgb, Hash = BodyLookFormat.Hash(rgb) };
            }
            foreach (string file in Directory.GetFiles(Folder, "*.png"))
            {
                string hash;
                string name = BodyLookFormat.ParseDetailFile(file, out hash);
                if (name == null) continue;
                var head = new byte[24];
                using (FileStream s = File.OpenRead(file))
                    if (s.Read(head, 0, 24) != 24) continue;
                int w, h;
                if (!BodyLookFormat.PngSize(head, out w, out h)) continue;
                BodyLookFormat.Detail old;
                if (details.TryGetValue(name, out old) && File.GetLastWriteTimeUtc(old.File) > File.GetLastWriteTimeUtc(file)) continue;
                details[name] = new BodyLookFormat.Detail { Name = name, Width = w, Height = h, Hash = hash, Bytes = new FileInfo(file).Length, File = file };
            }
            if (looks.Count > 0 || details.Count > 0) ++Revision;
        }

        /// <summary>Store a v1 look; true when it is new or changed.</summary>
        public static bool Put(string name, byte[] rgb, int w, int h)
        {
            uint hash = BodyLookFormat.Hash(rgb);
            Look old;
            if (looks.TryGetValue(name, out old) && old.Hash == hash && old.W == w) return false;
            looks[name] = new Look { W = w, H = h, Rgb = rgb, Hash = hash };
            ++Revision;
            return true;
        }

        /// <summary>Store a detail look; true when it is new or changed (the previous file is deleted).</summary>
        public static bool PutDetail(BodyLookFormat.Detail d)
        {
            BodyLookFormat.Detail old;
            if (details.TryGetValue(d.Name, out old) && old.Hash == d.Hash) return false;
            details[d.Name] = d;
            ++Revision;
            if (old != null && old.File != d.File)
            {
                try
                {
                    File.Delete(old.File);
                }
                catch (Exception e)
                {
                    Debug.LogWarning("KSPSerialIO[HMI] old body look " + old.File + " not deleted: " + e.Message);
                }
            }
            return true;
        }

        /// <summary>Format v1: "v1 W H" then " name=hash" per look (name URL-escaped, hash 8 hex digits).</summary>
        public static string List()
        {
            var sb = new StringBuilder("v1 " + BodyLookFormat.BaseWidth + " " + BodyLookFormat.BaseHeight);
            foreach (var pair in looks) sb.Append(' ').Append(Uri.EscapeDataString(pair.Key)).Append('=').Append(pair.Value.Hash.ToString("x8"));
            return sb.ToString();
        }

        /// <summary>Format v1: "v1 W H hash base64(rgb)", or "" for a body without a look.</summary>
        public static string Get(string name)
        {
            Look look;
            if (!looks.TryGetValue(name, out look)) return "";
            return "v1 " + look.W + " " + look.H + " " + look.Hash.ToString("x8") + " " + Convert.ToBase64String(look.Rgb);
        }

        /// <summary>Format v2: "v2 name=WxH:hash:bytes ...".</summary>
        public static string Details()
        {
            return BodyLookFormat.DetailList(details.Values);
        }

        /// <summary>Format v2: "v2 hash total offset base64" (at most PartBytes from `offset`), or "" when the body has
        /// no detail look with that hash (it changed: list again) or the offset is outside it.</summary>
        public static string DetailPart(string name, string hash, int offset)
        {
            BodyLookFormat.Detail d;
            if (name == null || !details.TryGetValue(name, out d) || d.Hash != hash || offset < 0 || offset >= d.Bytes) return "";
            try
            {
                using (FileStream s = File.OpenRead(d.File))
                {
                    var chunk = new byte[(int)Math.Min(BodyLookFormat.PartBytes, d.Bytes - offset)];
                    s.Seek(offset, SeekOrigin.Begin);
                    int n = 0;
                    while (n < chunk.Length)
                    {
                        int got = s.Read(chunk, n, chunk.Length - n);
                        if (got <= 0) break;
                        n += got;
                    }
                    return BodyLookFormat.Part(d.Hash, d.Bytes, offset, chunk, n);
                }
            }
            catch (Exception e)  // the file went away: forget the detail look
            {
                Debug.LogWarning("KSPSerialIO[HMI] body look " + d.File + " unreadable: " + e.Message);
                details.Remove(name);
                ++Revision;
                return "";
            }
        }
    }
}
