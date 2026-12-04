using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// What every celestial body really looks like, for the Raspberry Pi HMI's planet drawings (user, 2026-12-02:
    /// Duna stayed red with BodyThemes' "Duna is alive"). Reads the colour map the game paints each body's map-view
    /// sphere with (its scaled-space material's _MainTex, after every theme and visual mod has changed it), reduces it
    /// to a small equirectangular RGB map and keeps it in BodyLookCache, which the KSPHMIBodies service only reads.
    /// Kopernicus loads far bodies' scaled textures on demand, so a body is captured whenever its texture is loaded
    /// and the last capture is kept in PluginData/BodyLooks for later sessions. Runs in flight and the Tracking
    /// Station, one body per frame, a pass on entering the scene and every two minutes.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.AllGameScenes, false)]
    public class BodyLooks : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const float PassSeconds = 120f;
        private readonly Queue<CelestialBody> pending = new Queue<CelestialBody>();
        private float nextPass;
        private readonly HashSet<string> logged = new HashSet<string>();
        private static readonly string[] ColorProperties = { "_MainTex", "_ColorMap" };

        /// <summary>Unity: only flight and the Tracking Station draw planets on the Pi.</summary>
        public void Start()
        {
            if (HighLogic.LoadedScene != GameScenes.FLIGHT && HighLogic.LoadedScene != GameScenes.TRACKSTATION)
            {
                enabled = false;
                return;
            }
            BodyLookCache.LoadOnce();
            nextPass = Time.realtimeSinceStartup + 3f;  // let Kopernicus finish its scaled-space setup
        }

        /// <summary>Unity: one body per frame while a pass runs.</summary>
        public void Update()
        {
            if (pending.Count == 0)
            {
                if (Time.realtimeSinceStartup < nextPass || FlightGlobals.Bodies == null) return;
                nextPass = Time.realtimeSinceStartup + PassSeconds;
                foreach (CelestialBody b in FlightGlobals.Bodies)
                    if (b != null && (Planetarium.fetch == null || b != Planetarium.fetch.Sun)) pending.Enqueue(b);
                return;
            }
            CelestialBody body = pending.Dequeue();
            try
            {
                Capture(body);
            }
            catch (Exception e)
            {
                if (logged.Add(body.bodyName + e.Message))
                    Debug.LogWarning(Tag + "body look of " + body.bodyName + " failed: " + e.Message);
            }
        }

        private void Capture(CelestialBody body)
        {
            Renderer renderer = body.scaledBody != null ? body.scaledBody.GetComponent<Renderer>() : null;
            Material material = renderer != null ? renderer.sharedMaterial : null;
            // Stock and Kopernicus scaled shaders keep the colour map in _MainTex; Parallax Continued's scaled shader (it
            // replaces every stock body's with Parallax_StockPlanetTextures) in _ColorMap: Kerbin had no look (2026-12-04).
            Texture texture = null;
            string property = null;
            foreach (string name in ColorProperties)
                if (material != null && material.HasProperty(name) && material.GetTexture(name) != null)
                {
                    texture = material.GetTexture(name);
                    property = name;
                    break;
                }
            if (texture == null && material != null && logged.Add(body.bodyName + "#shader"))
                Debug.Log(Tag + "body look of " + body.bodyName + ": no colour map on shader " +
                          (material.shader != null ? material.shader.name : "?") + " (yet)");
            if (texture == null || texture.width < 64 || texture.height < 32) return;  // not loaded now: keep the last one
            int w = BodyLookCache.Width, h = BodyLookCache.Height;
            RenderTexture target = RenderTexture.GetTemporary(w, h, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB);
            RenderTexture previous = RenderTexture.active;
            Texture2D read = new Texture2D(w, h, TextureFormat.RGB24, false);
            try
            {
                Graphics.Blit(texture, target);
                RenderTexture.active = target;
                read.ReadPixels(new UnityEngine.Rect(0, 0, w, h), 0, 0, false);
                Color32[] pixels = read.GetPixels32();  // bottom row first
                byte[] rgb = new byte[w * h * 3];
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                    {
                        Color32 p = pixels[(h - 1 - y) * w + x];  // top row (north) first
                        int i = (y * w + x) * 3;
                        rgb[i] = p.r;
                        rgb[i + 1] = p.g;
                        rgb[i + 2] = p.b;
                    }
                if (BodyLookCache.Put(body.bodyName, rgb))
                    Debug.Log(Tag + "body look of " + body.bodyName + " captured from " + texture.name + " (" + property + ", " + texture.width +
                              "x" + texture.height + "), revision " + BodyLookCache.Revision);
            }
            finally
            {
                RenderTexture.active = previous;
                RenderTexture.ReleaseTemporary(target);
                Destroy(read);
            }
        }
    }

    /// <summary>
    /// The captured body looks (BodyLooks writes on Unity's main thread, the kRPC service reads on the same thread).
    /// Each look is a Width x Height RGB map, top row north, left edge the texture's left edge. Saved to
    /// GameData/KSPSerialIO/PluginData/BodyLooks/&lt;name&gt;.rgb (raw bytes) so a body seen once keeps its look.
    /// </summary>
    public static class BodyLookCache
    {
        /// <summary>Size of every look, pixels.</summary>
        public const int Width = 256, Height = 128;
        private static readonly Dictionary<string, byte[]> looks = new Dictionary<string, byte[]>();
        private static readonly Dictionary<string, uint> hashes = new Dictionary<string, uint>();
        private static bool loaded;

        /// <summary>Increases whenever a look is added or changes.</summary>
        public static uint Revision { get; private set; }

        private static string Folder
        {
            get { return Path.Combine(KSPUtil.ApplicationRootPath, "GameData/KSPSerialIO/PluginData/BodyLooks"); }
        }

        /// <summary>Read the saved looks once per game start.</summary>
        public static void LoadOnce()
        {
            if (loaded) return;
            loaded = true;
            if (!Directory.Exists(Folder)) return;
            foreach (string file in Directory.GetFiles(Folder, "*.rgb"))
            {
                byte[] rgb = File.ReadAllBytes(file);
                if (rgb.Length != Width * Height * 3) continue;
                string name = Uri.UnescapeDataString(Path.GetFileNameWithoutExtension(file));
                looks[name] = rgb;
                hashes[name] = Hash(rgb);
            }
            if (looks.Count > 0) ++Revision;
        }

        /// <summary>Store a look; true when it is new or changed (then also saved to disk).</summary>
        public static bool Put(string name, byte[] rgb)
        {
            uint hash = Hash(rgb);
            uint old;
            if (hashes.TryGetValue(name, out old) && old == hash) return false;
            looks[name] = rgb;
            hashes[name] = hash;
            ++Revision;
            try
            {
                Directory.CreateDirectory(Folder);
                File.WriteAllBytes(Path.Combine(Folder, Uri.EscapeDataString(name) + ".rgb"), rgb);
            }
            catch (Exception e)
            {
                Debug.LogWarning("KSPSerialIO[HMI] body look of " + name + " not saved: " + e.Message);
            }
            return true;
        }

        /// <summary>Format v1: "v1 W H" then " name=hash" per look (name URL-escaped, hash 8 hex digits).</summary>
        public static string List()
        {
            var sb = new StringBuilder("v1 " + Width + " " + Height);
            foreach (var pair in hashes) sb.Append(' ').Append(Uri.EscapeDataString(pair.Key)).Append('=').Append(pair.Value.ToString("x8"));
            return sb.ToString();
        }

        /// <summary>Format v1: "v1 W H hash base64(rgb)", or "" for a body without a look.</summary>
        public static string Get(string name)
        {
            byte[] rgb;
            if (!looks.TryGetValue(name, out rgb)) return "";
            return "v1 " + Width + " " + Height + " " + hashes[name].ToString("x8") + " " + Convert.ToBase64String(rgb);
        }

        /// <summary>FNV-1a over the bytes.</summary>
        public static uint Hash(byte[] data)
        {
            uint h = 2166136261;
            foreach (byte b in data) h = (h ^ b) * 16777619;
            return h;
        }
    }
}
