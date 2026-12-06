using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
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
    /// 0.19.22.0: the colour map is _ColorMap before _MainTex (Parallax keeps _MainTex a white placeholder), and the
    /// scaled normal map (_BumpMap) is captured the same way into a detail look named body + "#normal" (geographic
    /// normals, BodyLookFormat.GeographicNormals): what makes mountains and craters show from orbit in the game.
    /// 0.19.24.0: each EVE cloud layer's texture (BodyClouds) the same way into the RGBA detail look
    /// body + "#clouds:" + layer, rows in EVE's texture v order (no flip), alpha the cloud cover.
    /// 0.19.38.0 (user, 2026-12-05: approaching the Mun the HMI's MAP VIEW had no Mun until KSP's own map view was
    /// opened): BodyLookRetry decides every capture. A capture that comes out flat (a placeholder blitted at full
    /// size) is neither stored nor saved and is tried again with a back-off; an SOI change, a vessel switch or the map
    /// view hurry the retries; and a body the HMI draws near the vessel that has no look at all while its colour map
    /// is a placeholder is loaded through Parallax's or Kopernicus' own on-demand loader (reflection, guarded, one
    /// body at a time, at most three tries), captured in the same frame, and left to that loader to unload by its
    /// own rules.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.AllGameScenes, false)]
    public class BodyLooks : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const float WatchSeconds = 1f, PassSeconds = 600f;
        private const double FrameBudgetMs = 3.0;
        private readonly Queue<Job> pending = new Queue<Job>();
        private readonly HashSet<string> queued = new HashSet<string>();
        /// <summary>What was read and what must be read again (texture changes, placeholder retries, forced loads).</summary>
        private readonly BodyLookRetry retry = new BodyLookRetry();
        /// <summary>Body -> its colour map was a placeholder at the last look (ColourMap).</summary>
        private readonly Dictionary<string, bool> placeholderNow = new Dictionary<string, bool>();
        private readonly HashSet<string> logged = new HashSet<string>();
        private float nextWatch, nextPass;
        private Capture active;

        /// <summary>One capture to make: a body's colour map, its normal map (0.19.22.0) or an EVE cloud layer's
        /// texture (0.19.24.0).</summary>
        private struct Job
        {
            public CelestialBody Body;
            public bool Normal;
            public BodyClouds.Layer Cloud;
            public string Key
            {
                get { return Cloud != null ? Cloud.Detail : Body.bodyName + (Normal ? BodyLookFormat.NormalSuffix : ""); }
            }
        }
        /// <summary>Finished pool jobs, drained on Unity's thread.</summary>
        private static readonly List<Result> done = new List<Result>();

        private sealed class Capture
        {
            public string Name, Source;
            public bool Normal, Cloud;
            /// <summary>Cloud layers: EVE's alpha map mask (null: the texture's own alpha).</summary>
            public float[] AlphaMask;
            /// <summary>Normal maps: the mesh's tangent / binormal in east / north parts and _PlanetBumpScale.</summary>
            public double Te = -1, Tn, Be, Bn = 1, BumpScale = 1;
            public int W, H, Row, Rows = 64, Frames;
            public byte[] Rgba;
            public RenderTexture Target;
            public Texture2D Strip;
            public double Busiest, Total;
        }

        private sealed class Result
        {
            public string Name, Log;
            /// <summary>The capture was flat (BodyLookRetry.IsPlaceholderPixels): nothing stored, retried later.</summary>
            public bool Placeholder;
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
            GameEvents.onVesselSOIChanged.Add(OnSoiChanged);
            GameEvents.onVesselChange.Add(OnVesselChange);
            GameEvents.OnMapEntered.Add(Hurry);
        }

        private void OnSoiChanged(GameEvents.HostedFromToAction<Vessel, CelestialBody> change)
        {
            Hurry();
        }

        private void OnVesselChange(Vessel v)
        {
            Hurry();
        }

        /// <summary>What the HMI draws changed: placeholder retries and forced loads are due at the next watch.</summary>
        private void Hurry()
        {
            float now = Time.realtimeSinceStartup;
            retry.Hurry(now);
            nextWatch = Math.Min(nextWatch, now);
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
                    retry.Forget();
                }
                Watch(now);
                if (pending.Count == 0) ForceLoad(now);
                if (active != null) return;
            }
            if (pending.Count > 0)
            {
                Job job = pending.Dequeue();
                queued.Remove(job.Key);
                try
                {
                    Begin(job);
                }
                catch (Exception e)
                {
                    Abort();
                    if (logged.Add(job.Key + e.Message))
                        Debug.LogWarning(Tag + "body look of " + job.Key + " failed: " + e.Message);
                }
            }
        }

        /// <summary>Unity: a capture in progress frees its render texture.</summary>
        public void OnDestroy()
        {
            GameEvents.onVesselSOIChanged.Remove(OnSoiChanged);
            GameEvents.onVesselChange.Remove(OnVesselChange);
            GameEvents.OnMapEntered.Remove(Hurry);
            Abort();
        }

        /// <summary>Queue every body whose real colour map (or normal map) is not the one read this session.</summary>
        private void Watch(float now)
        {
            foreach (CelestialBody b in FlightGlobals.Bodies)
            {
                if (b == null || (Planetarium.fetch != null && b == Planetarium.fetch.Sun)) continue;
                foreach (bool normal in new[] { false, true })
                {
                    var job = new Job { Body = b, Normal = normal };
                    if (queued.Contains(job.Key)) continue;
                    string property, seen;
                    Texture texture = normal ? NormalMap(b, out property) : ColourMap(b, out property, out seen);
                    if (texture == null || !retry.Due(job.Key, Key(texture), now)) continue;
                    pending.Enqueue(job);
                    queued.Add(job.Key);
                }
            }
            foreach (BodyClouds.Layer layer in BodyClouds.Layers())
            {
                var job = new Job { Body = layer.Cb, Cloud = layer };
                if (queued.Contains(job.Key)) continue;
                float[] mask;
                Texture texture = BodyClouds.MainTexture(layer, out mask);
                if (texture == null || !retry.Due(job.Key, Key(texture), now)) continue;
                pending.Enqueue(job);
                queued.Add(job.Key);
            }
        }

        private static string Key(Texture t)
        {
            return t.GetInstanceID() + ":" + t.width + "x" + t.height;
        }

        /// <summary>A material's 2D texture properties and sizes (width 0: none).</summary>
        private static void Textures(Material material, List<string> names, List<int> widths, List<int> heights, StringBuilder all)
        {
            foreach (string name in material.GetTexturePropertyNames())
            {
                Texture t = material.GetTexture(name);
                all.Append(' ').Append(name).Append('=').Append(t != null ? t.width + "x" + t.height : "none");
                bool flat = t != null && t.dimension == UnityEngine.Rendering.TextureDimension.Tex2D;
                names.Add(name);
                widths.Add(flat ? t.width : 0);
                heights.Add(flat ? t.height : 0);
            }
        }

        /// <summary>A body the HMI draws near the vessel without any look while its colour map is a placeholder: ask
        /// its on-demand loader for it and capture it in this frame, before the loader can unload it again.</summary>
        private void ForceLoad(float now)
        {
            if (active != null) return;
            Vessel vessel = FlightGlobals.ActiveVessel;
            CelestialBody main = vessel != null ? vessel.mainBody : null;
            if (main == null && PlanetariumCamera.fetch != null && PlanetariumCamera.fetch.target != null)
            {
                MapObject t = PlanetariumCamera.fetch.target;
                main = t.celestialBody != null ? t.celestialBody : t.vessel != null ? t.vessel.mainBody : null;
            }
            if (main == null) return;
            var target = vessel != null ? vessel.targetObject as CelestialBody : null;
            var children = new List<string>();
            if (main.orbitingBodies != null)
                foreach (CelestialBody c in main.orbitingBodies)
                    if (c != null) children.Add(c.bodyName);
            string parent = main.referenceBody != null && main.referenceBody != main ? main.referenceBody.bodyName : null;
            string sun = Planetarium.fetch != null && Planetarium.fetch.Sun != null ? Planetarium.fetch.Sun.bodyName : null;
            foreach (string name in BodyLookRetry.NearBodies(main.bodyName, parent, children, target != null ? target.bodyName : null, sun))
            {
                CelestialBody b = FlightGlobals.GetBodyByName(name);
                if (b == null || queued.Contains(name)) continue;
                string property, seen;
                if (ColourMap(b, out property, out seen) != null) continue;  // real: the watch has it
                bool flat;
                placeholderNow.TryGetValue(name, out flat);
                if (!retry.ForceLoadDue(name, true, BodyLookCache.Has(name), flat, now)) continue;
                retry.ForceLoadTried(name, now);
                var watch = Stopwatch.StartNew();
                string path = OnDemandLoad(b);
                double ms = watch.Elapsed.TotalMilliseconds;
                if (path == null)
                {
                    if (logged.Add(name + "#ondemand"))
                        Debug.Log(Tag + "body look of " + name + ": its colour map is a placeholder and no Parallax / Kopernicus on-demand loader was found");
                    return;
                }
                Texture texture = ColourMap(b, out property, out seen);
                Debug.Log(Tag + "body look of " + name + ": asked " + path + " for its colour map (try " + retry.ForcedTries(name) + ", " +
                          ms.ToString("F0") + " ms): " + (texture != null ? "loaded, capturing now" : "not loaded yet, the watch retries"));
                if (texture == null) return;
                try
                {
                    Begin(new Job { Body = b });
                }
                catch (Exception e)
                {
                    Abort();
                    if (logged.Add(name + e.Message)) Debug.LogWarning(Tag + "body look of " + name + " failed: " + e.Message);
                }
                return;  // one body at a time
            }
        }

        /// <summary>Load the body's scaled textures through the mod that keeps them on demand, as it would when the body
        /// comes into view; that mod unloads them again by its own rules. Parallax Continued:
        /// ScaledOnDemandComponent.scaledBody (ParallaxScaledBody).Load(); Kopernicus: ScaledSpaceOnDemand.LoadTextures().
        /// Reflection only (neither is referenced). Returns the path used, or null when there is none.</summary>
        private static string OnDemandLoad(CelestialBody body)
        {
            if (body.scaledBody == null) return null;
            const BindingFlags Public = BindingFlags.Public | BindingFlags.Instance;
            foreach (MonoBehaviour m in body.scaledBody.GetComponents<MonoBehaviour>())
            {
                if (m == null) continue;
                Type type = m.GetType();
                if (type.Name == "ScaledOnDemandComponent")
                {
                    FieldInfo field = type.GetField("scaledBody", Public);
                    object scaled = field != null ? field.GetValue(m) : null;
                    if (scaled == null) continue;
                    Type st = scaled.GetType();
                    PropertyInfo loading = st.GetProperty("IsLoading", Public);
                    if (loading != null && loading.PropertyType == typeof(bool) && (bool)loading.GetValue(scaled, null))
                        return "Parallax (already loading)";
                    MethodInfo load = st.GetMethod("Load", Public, null, Type.EmptyTypes, null);
                    if (load == null) continue;
                    load.Invoke(scaled, null);
                    return "Parallax " + type.Name + ".scaledBody.Load()";
                }
                if (type.Name == "ScaledSpaceOnDemand")
                {
                    MethodInfo load = type.GetMethod("LoadTextures", Public, null, Type.EmptyTypes, null);
                    if (load == null) continue;
                    load.Invoke(m, null);
                    return "Kopernicus ScaledSpaceOnDemand.LoadTextures()";
                }
            }
            return null;
        }

        private static Material ScaledMaterial(CelestialBody body)
        {
            Renderer renderer = body.scaledBody != null ? body.scaledBody.GetComponent<Renderer>() : null;
            return renderer != null ? renderer.sharedMaterial : null;
        }

        /// <summary>The body's colour map (BodyLookFormat.ChooseColour: _ColorMap first, placeholders skipped). Null
        /// (logged once) when there is none or only a placeholder.</summary>
        private Texture ColourMap(CelestialBody body, out string property, out string seen)
        {
            property = seen = null;
            Material material = ScaledMaterial(body);
            if (material == null) return null;
            var names = new List<string>();
            var widths = new List<int>();
            var heights = new List<int>();
            var all = new StringBuilder();
            Textures(material, names, widths, heights, all);
            seen = all.ToString();
            string placeholder;
            property = BodyLookFormat.ChooseColour(names, widths, heights, out placeholder);
            placeholderNow[body.bodyName] = property == null && placeholder != null;
            string shader = material.shader != null ? material.shader.name : "?";
            if (property == null)
            {
                if (placeholder != null)
                {
                    if (logged.Add(body.bodyName + "#placeholder"))
                        Debug.Log(Tag + "body look of " + body.bodyName + ": " + placeholder + " on " + shader + " is a placeholder (Parallax " +
                                  "/ Kopernicus load the colour map while the body is in view; textures:" + seen + ")");
                }
                else if (logged.Add(body.bodyName + "#none"))
                    Debug.Log(Tag + "body look of " + body.bodyName + ": no colour map on shader " + shader + " (textures:" + seen + ")");
                return null;
            }
            return material.GetTexture(property);
        }

        /// <summary>The body's normal map (BodyLookFormat.ChooseNormal), null without one or while it is a placeholder.</summary>
        private static Texture NormalMap(CelestialBody body, out string property)
        {
            property = null;
            Material material = ScaledMaterial(body);
            if (material == null) return null;
            var names = new List<string>();
            var widths = new List<int>();
            var heights = new List<int>();
            Textures(material, names, widths, heights, new StringBuilder());
            property = BodyLookFormat.ChooseNormal(names, widths, heights);
            return property != null ? material.GetTexture(property) : null;
        }

        /// <summary>The scaled mesh's tangent frame on the equator at longitude 0 (east / north parts of the tangent and
        /// of the binormal Parallax's shader builds, cross(normal, tangent) x w), and the material's bump scale. Without
        /// tangents: KSP's layout (u grows westwards, v northwards).</summary>
        private static void TangentFrame(CelestialBody b, Capture c)
        {
            Material material = ScaledMaterial(b);
            if (material != null && material.HasProperty("_PlanetBumpScale")) c.BumpScale = material.GetFloat("_PlanetBumpScale");
            else if (material != null && material.HasProperty("_BumpScale")) c.BumpScale = material.GetFloat("_BumpScale");
            MeshFilter filter = b.scaledBody != null ? b.scaledBody.GetComponent<MeshFilter>() : null;
            Mesh mesh = filter != null ? filter.sharedMesh : null;
            if (mesh == null || !mesh.isReadable) return;
            Vector3[] vertices = mesh.vertices;
            Vector4[] tangents = mesh.tangents;
            Vector3[] normals = mesh.normals;
            if (vertices.Length == 0 || tangents.Length != vertices.Length) return;
            Vector3d at = b.position;
            Transform t = b.scaledBody.transform;
            Vector3 lon0 = t.InverseTransformDirection((Vector3)(b.GetWorldSurfacePosition(0, 0, 0) - at).normalized);
            Vector3 east = t.InverseTransformDirection((Vector3)(b.GetWorldSurfacePosition(0, 90, 0) - at).normalized);
            Vector3 north = t.InverseTransformDirection((Vector3)(b.GetWorldSurfacePosition(90, 0, 0) - at).normalized);
            int best = 0;
            float dot = -2;
            for (int i = 0; i < vertices.Length; ++i)
            {
                float d = Vector3.Dot(vertices[i].normalized, lon0);
                if (d > dot) { dot = d; best = i; }
            }
            Vector3 n = normals.Length == vertices.Length ? normals[best].normalized : vertices[best].normalized;
            Vector3 tangent = new Vector3(tangents[best].x, tangents[best].y, tangents[best].z).normalized;
            Vector3 binormal = Vector3.Cross(n, tangent) * tangents[best].w;
            c.Te = Vector3.Dot(tangent, east);
            c.Tn = Vector3.Dot(tangent, north);
            c.Be = Vector3.Dot(binormal, east);
            c.Bn = Vector3.Dot(binormal, north);
        }

        /// <summary>One GPU blit of the colour map into a RenderTexture of the detail size; Step reads it back.</summary>
        private void Begin(Job job)
        {
            CelestialBody body = job.Body;
            string property = "_MainTex", seen;
            float[] mask = null;
            Texture texture = job.Cloud != null ? BodyClouds.MainTexture(job.Cloud, out mask)
                            : job.Normal ? NormalMap(body, out property) : ColourMap(body, out property, out seen);
            if (texture == null) return;
            retry.Started(job.Key, Key(texture));
            int w = job.Normal ? BodyLookFormat.NormalWidth(texture.width) : BodyLookFormat.DetailWidth(texture.width), h = w / 2;
            var c = new Capture
            {
                Name = job.Key, Normal = job.Normal, Cloud = job.Cloud != null, AlphaMask = mask, W = w, H = h, Rgba = new byte[w * h * 4],
                Source = texture.name + " (" + property + (mask != null ? " alpha map" : "") + ", " + texture.width + "x" + texture.height + ")"
            };
            if (job.Normal)
            {
                TangentFrame(body, c);
                c.Source += ", tangent " + c.Te.ToString("0.##") + "E " + c.Tn.ToString("0.##") + "N, binormal " + c.Be.ToString("0.##") +
                            "E " + c.Bn.ToString("0.##") + "N, bump scale " + c.BumpScale.ToString("0.##");
            }
            var watch = Stopwatch.StartNew();
            // A normal map is data, not colour: no sRGB conversion on the way.
            c.Target = new RenderTexture(w, h, 0, RenderTextureFormat.ARGB32,
                                         job.Normal ? RenderTextureReadWrite.Linear : RenderTextureReadWrite.sRGB);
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
                    // Where the strip lies in the texture (v from the bottom): on D3D (graphicsUVStartsAtTop) ReadPixels'
                    // rect y counts render-texture rows from the top, so strip `Row` holds v rows H - Row - n .. H - Row
                    // (0.19.27.0: taking them as Row .. Row + n cut every map read in several strips into bands placed
                    // in reverse order: Kerbin's 2048 x 1024 colour map and clouds on the Pi, 2026-12-04).
                    int first = SystemInfo.graphicsUVStartsAtTop ? c.H - c.Row - n : c.Row;
                    // Colour and normal maps top row north (texture v = 1); cloud layers in EVE's v order (v = 0, the
                    // layer's north, first: its shader samples v = acos(y) / pi).
                    for (int j = 0; j < n; ++j)
                        Buffer.BlockCopy(raw, j * c.W * 4, c.Rgba, (c.Cloud ? first + j : c.H - 1 - (first + j)) * c.W * 4, c.W * 4);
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
                bool alpha = false;
                byte[] png;
                if (c.Normal)  // geographic normals (R east, G north, B up), only as a detail look
                    png = BodyLookFormat.Png(c.W, c.H, BodyLookFormat.GeographicNormals(c.Rgba, c.Te, c.Tn, c.Be, c.Bn, c.BumpScale), false);
                else if (c.Cloud)  // RGBA, alpha the cover, only as a detail look
                {
                    if (c.AlphaMask != null) CloudFormat.ApplyAlphaMask(c.Rgba, c.AlphaMask);
                    alpha = true;
                    png = BodyLookFormat.Png(c.W, c.H, c.Rgba, true);
                }
                else if (BodyLookRetry.IsPlaceholderPixels(c.Rgba, c.W, c.H))  // never stored: retried later
                {
                    r.Placeholder = true;
                    r.Log = c.W + "x" + c.H + " from " + c.Source + " is flat";
                    lock (done) done.Add(r);
                    return;
                }
                else
                {
                    r.W = Math.Min(BodyLookFormat.BaseWidth, c.W);
                    r.H = Math.Min(BodyLookFormat.BaseHeight, c.H);
                    r.Rgb = BodyLookFormat.Downsample(c.Rgba, c.W, c.H, r.W, r.H);
                    alpha = BodyLookFormat.AlphaIsMask(c.Rgba);
                    png = BodyLookFormat.Png(c.W, c.H, c.Rgba, alpha);
                }
                string hash = BodyLookFormat.Hash(png).ToString("x8");
                Directory.CreateDirectory(folder);
                if (r.Rgb != null) File.WriteAllBytes(Path.Combine(folder, Uri.EscapeDataString(c.Name) + ".rgb"), r.Rgb);
                string file = BodyLookFormat.DetailFile(folder, c.Name, hash);
                if (!File.Exists(file) || new FileInfo(file).Length != png.Length)
                {
                    File.WriteAllBytes(file + ".tmp", png);
                    if (File.Exists(file)) File.Delete(file);
                    File.Move(file + ".tmp", file);
                }
                r.Detail = new BodyLookFormat.Detail { Name = c.Name, Width = c.W, Height = c.H, Hash = hash, Bytes = png.Length, File = file };
                r.Log = c.W + "x" + c.H + (c.Normal ? " normals" : c.Cloud ? " clouds" : alpha ? " RGBA" : " RGB") + " from " + c.Source + ": " + c.Frames + " frames, busiest " +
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
                if (r.Placeholder)
                {
                    double delay = retry.WasPlaceholder(r.Name, Time.realtimeSinceStartup);
                    if (logged.Add(r.Name + "#flat"))
                        Debug.Log(Tag + "body look of " + r.Name + ": the capture is a placeholder (" + r.Log + "), not kept; trying again in " +
                                  delay.ToString("F0") + " s");
                    continue;
                }
                retry.WasCaptured(r.Name);
                bool changed = r.Rgb != null && BodyLookCache.Put(r.Name, r.Rgb, r.W, r.H);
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

        /// <summary>True when `name` has a v1 look or a detail look.</summary>
        public static bool Has(string name)
        {
            return looks.ContainsKey(name) || details.ContainsKey(name);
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
