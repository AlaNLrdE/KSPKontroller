using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Text;
using System.Threading;
using KSP.UI.Screens.Flight;
using KSP.UI.Screens.Mapview;
using UnityEngine;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The game's own icons for the Pi HMI's KSP1 Stock skin (user, 2026-12-04, plugin 0.19.23.0): the textures the
    /// running game draws its map icons (MapView.UINodePrefab's MapNode.iconSprites, the "OrbitIcons" sprite sheet:
    /// vessel types, Ap / Pe / AN / DN, maneuver node, encounter / escape / impact, closest approach, bodies, launch
    /// sites, runway, KSC; which icon is which comes from the game's own MapNode.GetIconIndex), its waypoint icons
    /// (FinePrint ContractDefs.sprites) and its NavBall markers (the NavBall component's vector transforms, the
    /// "navBall_vectors" sheet, NavBallBurnVector.vectorProgr, the NavBallCursor level indicator) are found through
    /// the live objects, copied on the GPU (Graphics.Blit: they are not readable) and read back over several frames
    /// (at most FrameBudgetMs of Unity's thread a frame), cropped to the part the icons use, saved as PNG atlases in
    /// PluginData/GameArt with GameArtFormat's description, and served by KSPHMIBodies.GameArt / GameArtPart. Nothing
    /// of it is ever written to the repository; it only goes from the user's game to the user's own HMI.
    /// Runs in flight (map, waypoints, NavBall) and the Tracking Station (map, waypoints).
    /// </summary>
    [KSPAddon(KSPAddon.Startup.AllGameScenes, false)]
    public class GameArt : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const float LookSeconds = 3f;
        private const double FrameBudgetMs = 2.0;
        private float nextLook;
        private readonly HashSet<string> captured = new HashSet<string>();
        private readonly HashSet<string> logged = new HashSet<string>();
        private readonly Queue<Group> pending = new Queue<Group>();
        private Capture active;
        private static readonly List<Result> done = new List<Result>();

        /// <summary>One icon found in the game: where it sits in its texture (pixels, top-left origin).</summary>
        private struct Found
        {
            public string Key, Source;
            public Texture Texture;
            public int X, Y, W, H, Index;
            public string Tint;
        }

        /// <summary>The icons of one texture.</summary>
        private sealed class Group
        {
            public Texture Texture;
            public string Name, Signature;
            public readonly List<Found> Icons = new List<Found>();
        }

        private sealed class Capture
        {
            public Group Group;
            public int X0, Y0, W, H, Row, Frames;
            public byte[] Rgba;
            public RenderTexture Target;
            public Texture2D Strip;
            public double Busiest, Total;
        }

        private sealed class Result
        {
            public GameArtFormat.Atlas Atlas;
            public List<GameArtFormat.Sprite> Sprites;
            public string Log, Error, Name;
        }

        /// <summary>Unity: flight and the Tracking Station only.</summary>
        public void Start()
        {
            if (HighLogic.LoadedScene != GameScenes.FLIGHT && HighLogic.LoadedScene != GameScenes.TRACKSTATION)
            {
                enabled = false;
                return;
            }
            GameArtCache.LoadOnce();
            nextLook = Time.realtimeSinceStartup + 2f;
        }

        /// <summary>Unity: the capture in progress, else a look for icons every LookSeconds.</summary>
        public void Update()
        {
            Drain();
            if (active != null)
            {
                Step();
                return;
            }
            if (pending.Count > 0)
            {
                Group g = pending.Dequeue();
                try
                {
                    Begin(g);
                }
                catch (Exception e)
                {
                    Abort();
                    Warn(g.Name, "game art " + g.Name + " failed: " + e.Message);
                }
                return;
            }
            float now = Time.realtimeSinceStartup;
            if (now < nextLook) return;
            nextLook = now + LookSeconds;
            var icons = new List<Found>();
            Try("map icons", () => MapIcons(icons));
            Try("waypoint icons", () => WaypointIcons(icons));
            if (HighLogic.LoadedScene == GameScenes.FLIGHT) Try("NavBall markers", () => NavBallIcons(icons));
            foreach (Group g in Groups(icons))
                if (!captured.Contains(g.Signature))
                {
                    captured.Add(g.Signature);
                    pending.Enqueue(g);
                }
        }

        /// <summary>Unity: a capture in progress frees its render texture.</summary>
        public void OnDestroy()
        {
            Abort();
        }

        private void Try(string what, Action a)
        {
            try
            {
                a();
            }
            catch (Exception e)
            {
                Warn(what + e.Message, "game art: " + what + " not found: " + e.Message);
            }
        }

        private void Warn(string key, string text)
        {
            if (logged.Add(key)) Debug.LogWarning(Tag + text);
        }

        // ---------------------------------------------------------------------------------------------- finding them

        private static bool FromSprite(Sprite s, string key, string source, int index, Color tint, out Found f)
        {
            f = default(Found);
            if (s == null || s.texture == null) return false;
            UnityEngine.Rect r;
            try
            {
                r = s.textureRect;  // throws for tightly packed sprites
            }
            catch (Exception)
            {
                r = s.rect;
            }
            Texture2D t = s.texture;
            f = new Found
            {
                Key = key, Source = source ?? s.name, Texture = t, Index = index, Tint = GameArtFormat.Tint(tint.r, tint.g, tint.b, tint.a),
                X = Mathf.RoundToInt(r.x), W = Mathf.RoundToInt(r.width), H = Mathf.RoundToInt(r.height),
                Y = t.height - Mathf.RoundToInt(r.y + r.height),
            };
            return f.W > 0 && f.H > 0;
        }

        /// <summary>MapView.UINodePrefab's icon sprites (MapNode.iconSprites, protected) and the game's own choice of icon
        /// per vessel type and marker (MapNode.GetIconIndex on the prefab; GameArtFormat.KspIconIndex when it fails).</summary>
        private void MapIcons(List<Found> icons)
        {
            MapNode prefab = MapView.UINodePrefab;
            if (prefab == null) return;
            FieldInfo field = typeof(MapNode).GetField("iconSprites", BindingFlags.Instance | BindingFlags.NonPublic | BindingFlags.Public);
            var sprites = field != null ? field.GetValue(prefab) as Sprite[] : null;
            if (sprites == null || sprites.Length == 0) return;
            Found f;
            for (int i = 0; i < sprites.Length; ++i)
                if (FromSprite(sprites[i], "map.icon." + i, null, i, Color.white, out f)) icons.Add(f);
            var keys = new Dictionary<string, MapNode.TypeData>();
            foreach (VesselType vt in Enum.GetValues(typeof(VesselType)))
                keys["map.vessel." + MapViewFormat.Snake(vt.ToString())] = new MapNode.TypeData(MapObject.ObjectType.Vessel) { vType = vt };
            keys["map.generic"] = new MapNode.TypeData(MapObject.ObjectType.Generic);
            keys["map.body"] = new MapNode.TypeData(MapObject.ObjectType.CelestialBody);
            keys["map.node"] = new MapNode.TypeData(MapObject.ObjectType.ManeuverNode);
            keys["map.pe"] = new MapNode.TypeData(MapObject.ObjectType.Periapsis);
            keys["map.ap"] = new MapNode.TypeData(MapObject.ObjectType.Apoapsis);
            keys["map.an"] = new MapNode.TypeData(MapObject.ObjectType.AscendingNode);
            keys["map.dn"] = new MapNode.TypeData(MapObject.ObjectType.DescendingNode);
            keys["map.approach"] = new MapNode.TypeData(MapObject.ObjectType.ApproachIntersect) { aType = MapNode.ApproachNodeType.CloseApproachOwn };
            keys["map.approach_target"] = new MapNode.TypeData(MapObject.ObjectType.ApproachIntersect) { aType = MapNode.ApproachNodeType.CloseApproachOther };
            keys["map.intersect"] = new MapNode.TypeData(MapObject.ObjectType.ApproachIntersect) { aType = MapNode.ApproachNodeType.IntersectOwn };
            keys["map.intersect_target"] = new MapNode.TypeData(MapObject.ObjectType.ApproachIntersect) { aType = MapNode.ApproachNodeType.IntersectOther };
            keys["map.encounter"] = new MapNode.TypeData(MapObject.ObjectType.PatchTransition) { pType = MapNode.PatchTransitionNodeType.Encounter };
            keys["map.escape"] = new MapNode.TypeData(MapObject.ObjectType.PatchTransition) { pType = MapNode.PatchTransitionNodeType.Escape };
            keys["map.impact"] = new MapNode.TypeData(MapObject.ObjectType.PatchTransition) { pType = MapNode.PatchTransitionNodeType.Impact };
            keys["map.launch_site"] = new MapNode.TypeData(MapObject.ObjectType.Site) { sType = MapNode.SiteType.LaunchSite };
            keys["map.runway"] = new MapNode.TypeData(MapObject.ObjectType.Site) { sType = MapNode.SiteType.Runway };
            keys["map.ksc"] = new MapNode.TypeData(MapObject.ObjectType.Site) { sType = MapNode.SiteType.KSC };
            foreach (var pair in keys)
            {
                int index = -1;
                try
                {
                    index = prefab.GetIconIndex(pair.Value);
                }
                catch (Exception)
                {
                    GameArtFormat.KspIconIndex.TryGetValue(pair.Key, out index);
                }
                int table;
                if (GameArtFormat.KspIconIndex.TryGetValue(pair.Key, out table) && table != index && logged.Add("index" + pair.Key))
                    Debug.Log(Tag + "game art: the game draws " + pair.Key + " with icon " + index + " (KSP 1.12: " + table + ")");
                if (index >= 0 && index < sprites.Length && FromSprite(sprites[index], pair.Key, null, index, Color.white, out f)) icons.Add(f);
            }
        }

        /// <summary>FinePrint's waypoint icons (ContractDefs.sprites, a private dictionary by icon id) and their marker.</summary>
        private static void WaypointIcons(List<Found> icons)
        {
            FinePrint.Utilities.SpriteMap map = FinePrint.ContractDefs.sprites;
            if (map == null) return;
            FieldInfo field = typeof(FinePrint.Utilities.SpriteMap).GetField("_sprites", BindingFlags.Instance | BindingFlags.NonPublic);
            var all = field != null ? field.GetValue(map) as IDictionary<string, Sprite> : null;
            if (all == null) return;
            foreach (var pair in all)
            {
                Found f;
                if (pair.Key != null && FromSprite(pair.Value, "waypoint." + pair.Key, null, -1, Color.white, out f)) icons.Add(f);
            }
        }

        /// <summary>The NavBall's markers: each vector transform's image, sprite or mesh renderer.</summary>
        private void NavBallIcons(List<Found> icons)
        {
            NavBall ball = FindObjectOfType<NavBall>();
            if (ball == null) return;
            var vectors = new List<KeyValuePair<string, Transform>>
            {
                new KeyValuePair<string, Transform>("navball.prograde", ball.progradeVector),
                new KeyValuePair<string, Transform>("navball.retrograde", ball.retrogradeVector),
                new KeyValuePair<string, Transform>("navball.normal", ball.normalVector),
                new KeyValuePair<string, Transform>("navball.anti_normal", ball.antiNormalVector),
                new KeyValuePair<string, Transform>("navball.radial", ball.radialOutVector),
                new KeyValuePair<string, Transform>("navball.anti_radial", ball.radialInVector),
                new KeyValuePair<string, Transform>("navball.target", ball.progradeWaypoint),
                new KeyValuePair<string, Transform>("navball.anti_target", ball.retrogradeWaypoint),
            };
            NavBallBurnVector burn = FindObjectOfType<NavBallBurnVector>();
            if (burn != null) vectors.Add(new KeyValuePair<string, Transform>("navball.maneuver", burn.vectorProgr));
            Transform cursor = Named(ball.transform.root, "NavBallCursor");
            if (cursor != null) vectors.Add(new KeyValuePair<string, Transform>("navball.level", cursor));
            foreach (var pair in vectors)
            {
                Found f;
                if (pair.Value != null && FromObject(pair.Value, pair.Key, out f)) icons.Add(f);
                else if (logged.Add("nb" + pair.Key)) Debug.Log(Tag + "game art: no texture found for " + pair.Key);
            }
        }

        private static Transform Named(Transform t, string name)
        {
            if (t == null) return null;
            if (t.name == name) return t;
            for (int i = 0; i < t.childCount; ++i)
            {
                Transform found = Named(t.GetChild(i), name);
                if (found != null) return found;
            }
            return null;
        }

        /// <summary>An object's icon: a UI image's sprite, a sprite renderer's, or a mesh renderer's main texture with the
        /// mesh's texture coordinates (through the material's tiling and offset) and the material's colour.</summary>
        private static bool FromObject(Transform t, string key, out Found f)
        {
            f = default(Found);
            string source = t.name;
            var image = t.GetComponentInChildren<UnityEngine.UI.Image>(true);
            if (image != null && image.sprite != null) return FromSprite(image.sprite, key, source + "/" + image.sprite.name, -1, image.color, out f);
            var sr = t.GetComponentInChildren<SpriteRenderer>(true);
            if (sr != null && sr.sprite != null) return FromSprite(sr.sprite, key, source + "/" + sr.sprite.name, -1, sr.color, out f);
            var renderer = t.GetComponentInChildren<Renderer>(true);
            Material m = renderer != null ? renderer.sharedMaterial : null;
            if (m == null || !m.HasProperty("_MainTex") || m.mainTexture == null) return false;
            Texture tex = m.mainTexture;
            float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
            MeshFilter filter = renderer.GetComponent<MeshFilter>();
            Mesh mesh = filter != null ? filter.sharedMesh : null;
            if (mesh != null && mesh.isReadable && mesh.uv != null && mesh.uv.Length > 0)
            {
                u0 = v0 = float.MaxValue;
                u1 = v1 = float.MinValue;
                foreach (Vector2 uv in mesh.uv)
                {
                    u0 = Mathf.Min(u0, uv.x); v0 = Mathf.Min(v0, uv.y);
                    u1 = Mathf.Max(u1, uv.x); v1 = Mathf.Max(v1, uv.y);
                }
            }
            Vector2 scale = m.mainTextureScale, offset = m.mainTextureOffset;
            float a0 = Mathf.Clamp01(u0 * scale.x + offset.x), a1 = Mathf.Clamp01(u1 * scale.x + offset.x);
            float b0 = Mathf.Clamp01(v0 * scale.y + offset.y), b1 = Mathf.Clamp01(v1 * scale.y + offset.y);
            Color tint = m.HasProperty("_TintColor") ? m.GetColor("_TintColor") : m.HasProperty("_Color") ? m.color : Color.white;
            f = new Found
            {
                Key = key, Source = source + "/" + m.name, Texture = tex, Index = -1, Tint = GameArtFormat.Tint(tint.r, tint.g, tint.b, tint.a),
                X = Mathf.RoundToInt(Mathf.Min(a0, a1) * tex.width), W = Mathf.RoundToInt(Mathf.Abs(a1 - a0) * tex.width),
                Y = Mathf.RoundToInt((1 - Mathf.Max(b0, b1)) * tex.height), H = Mathf.RoundToInt(Mathf.Abs(b1 - b0) * tex.height),
            };
            return f.W > 0 && f.H > 0;
        }

        /// <summary>The icons by texture; each group's signature changes when its texture or rectangles do.</summary>
        private static List<Group> Groups(List<Found> icons)
        {
            var groups = new Dictionary<int, Group>();
            var names = new Dictionary<string, int>();
            foreach (Found f in icons)
            {
                int id = f.Texture.GetInstanceID();
                Group g;
                if (!groups.TryGetValue(id, out g))
                {
                    string name = string.IsNullOrEmpty(f.Texture.name) ? "texture" : f.Texture.name;
                    int seen;
                    names.TryGetValue(name, out seen);
                    names[name] = seen + 1;
                    g = new Group { Texture = f.Texture, Name = seen == 0 ? name : name + "#" + (seen + 1) };
                    groups[id] = g;
                }
                g.Icons.Add(f);
            }
            var list = new List<Group>(groups.Values);
            foreach (Group g in list)
            {
                var sb = new StringBuilder(g.Name + ":" + g.Texture.GetInstanceID() + ":" + g.Texture.width + "x" + g.Texture.height);
                foreach (Found f in g.Icons) sb.Append(' ').Append(f.Key).Append('@').Append(f.X).Append(',').Append(f.Y).Append(',').Append(f.W).Append(',').Append(f.H);
                g.Signature = sb.ToString();
            }
            return list;
        }

        // ---------------------------------------------------------------------------------------------- copying them

        /// <summary>One GPU blit of the whole texture; Step reads back the part the icons use.</summary>
        private void Begin(Group g)
        {
            var rects = new List<int[]>();
            foreach (Found f in g.Icons) rects.Add(new[] { f.X, f.Y, f.W, f.H });
            int x0, y0, x1, y1;
            GameArtFormat.Bounds(rects, g.Texture.width, g.Texture.height, out x0, out y0, out x1, out y1);
            if (x1 <= x0 || y1 <= y0) return;
            var watch = Stopwatch.StartNew();
            var c = new Capture { Group = g, X0 = x0, Y0 = y0, W = x1 - x0, H = y1 - y0 };
            c.Rgba = new byte[c.W * c.H * 4];
            c.Target = new RenderTexture(g.Texture.width, g.Texture.height, 0, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB);
            c.Target.Create();
            Graphics.Blit(g.Texture, c.Target);
            c.Total = c.Busiest = watch.Elapsed.TotalMilliseconds;
            active = c;
        }

        /// <summary>Read 64-row strips of the blit until the frame's budget is spent, then encode on a pool thread.</summary>
        private void Step()
        {
            Capture c = active;
            var watch = Stopwatch.StartNew();
            RenderTexture previous = RenderTexture.active;
            try
            {
                if (c.Target == null || !c.Target.IsCreated()) throw new InvalidOperationException("render texture lost");
                RenderTexture.active = c.Target;
                int texH = c.Group.Texture.height;
                do
                {
                    int n = Math.Min(64, c.H - c.Row);
                    if (c.Strip == null || c.Strip.height != n)
                    {
                        if (c.Strip != null) Destroy(c.Strip);
                        c.Strip = new Texture2D(c.W, n, TextureFormat.RGBA32, false);
                    }
                    // Rows c.Row .. c.Row + n of the crop (top-left origin) are render-texture rows from the bottom:
                    int bottom = texH - (c.Y0 + c.Row + n);
                    c.Strip.ReadPixels(new UnityEngine.Rect(c.X0, bottom, c.W, n), 0, 0, false);
                    byte[] raw = c.Strip.GetRawTextureData();  // bottom row first
                    for (int j = 0; j < n; ++j)
                        Buffer.BlockCopy(raw, j * c.W * 4, c.Rgba, (c.Row + n - 1 - j) * c.W * 4, c.W * 4);
                    c.Row += n;
                } while (c.Row < c.H && watch.Elapsed.TotalMilliseconds < FrameBudgetMs / 2);
            }
            catch (Exception e)
            {
                RenderTexture.active = previous;
                Warn(c.Group.Name + e.Message, "game art " + c.Group.Name + " failed: " + e.Message);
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
            string folder = GameArtCache.Folder;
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

        /// <summary>Pool thread: the PNG, its file and the sprites in atlas coordinates; no Unity object is touched.</summary>
        private static void Encode(Capture c, string folder)
        {
            var r = new Result { Name = c.Group.Name };
            try
            {
                byte[] png = BodyLookFormat.Png(c.W, c.H, c.Rgba, true);
                string hash = BodyLookFormat.Hash(png).ToString("x8");
                Directory.CreateDirectory(folder);
                string file = GameArtFormat.AtlasFile(folder, c.Group.Name, hash);
                if (!File.Exists(file) || new FileInfo(file).Length != png.Length)
                {
                    File.WriteAllBytes(file + ".tmp", png);
                    if (File.Exists(file)) File.Delete(file);
                    File.Move(file + ".tmp", file);
                }
                r.Sprites = new List<GameArtFormat.Sprite>();
                foreach (Found f in c.Group.Icons)
                    r.Sprites.Add(new GameArtFormat.Sprite
                    {
                        Key = f.Key, Atlas = c.Group.Name, Source = f.Source, X = f.X - c.X0, Y = f.Y - c.Y0, W = f.W, H = f.H, Index = f.Index, Tint = f.Tint
                    });
                int cw, ch;
                GameArtFormat.Cell(r.Sprites, c.Group.Name, out cw, out ch);
                r.Atlas = new GameArtFormat.Atlas
                {
                    Name = c.Group.Name, Source = c.Group.Name, Width = c.W, Height = c.H, Hash = hash, Bytes = png.Length, CellWidth = cw,
                    CellHeight = ch, File = file
                };
                r.Log = c.W + "x" + c.H + " (" + r.Sprites.Count + " icons" + (cw > 0 ? ", cells " + cw + "x" + ch : "") + ") in " + c.Frames +
                        " frames, busiest " + c.Busiest.ToString("F1") + " ms, PNG " + (png.Length / 1024) + " kB";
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
                    Warn(r.Name + r.Error, "game art " + r.Name + " not saved: " + r.Error);
                    continue;
                }
                if (GameArtCache.Put(r.Atlas, r.Sprites)) Debug.Log(Tag + "game art " + r.Name + " captured, " + r.Log);
            }
        }
    }

    /// <summary>
    /// The captured game art (GameArt writes on Unity's thread, KSPHMIBodies reads on the same thread): atlases on disk in
    /// GameData/KSPSerialIO/PluginData/GameArt (&lt;name&gt;-&lt;hash&gt;.png) and their description (gameart.txt), kept
    /// across sessions so the Tracking Station serves the NavBall markers captured in flight.
    /// </summary>
    public static class GameArtCache
    {
        private static readonly Dictionary<string, GameArtFormat.Atlas> atlases = new Dictionary<string, GameArtFormat.Atlas>();
        private static readonly Dictionary<string, GameArtFormat.Sprite> sprites = new Dictionary<string, GameArtFormat.Sprite>();
        private static bool loaded;
        private static string text = "";

        /// <summary>GameData/KSPSerialIO/PluginData/GameArt.</summary>
        public static string Folder
        {
            get { return Path.Combine(KSPUtil.ApplicationRootPath, "GameData/KSPSerialIO/PluginData/GameArt"); }
        }

        /// <summary>The saved description, once per game start (atlases whose file is gone are dropped).</summary>
        public static void LoadOnce()
        {
            if (loaded) return;
            loaded = true;
            try
            {
                string file = Path.Combine(Folder, "gameart.txt");
                if (!File.Exists(file)) return;
                var a = new List<GameArtFormat.Atlas>();
                var s = new List<GameArtFormat.Sprite>();
                if (!GameArtFormat.Parse(File.ReadAllText(file), a, s)) return;
                foreach (GameArtFormat.Atlas x in a)
                {
                    x.File = GameArtFormat.AtlasFile(Folder, x.Name, x.Hash);
                    if (File.Exists(x.File) && new FileInfo(x.File).Length == x.Bytes) atlases[x.Name] = x;
                }
                foreach (GameArtFormat.Sprite x in s)
                    if (atlases.ContainsKey(x.Atlas)) sprites[x.Key] = x;
                Rebuild(false);
            }
            catch (Exception e)
            {
                Debug.LogWarning("KSPSerialIO[HMI] game art cache unreadable: " + e.Message);
            }
        }

        /// <summary>Store an atlas and its sprites (they replace the same keys); true when anything changed.</summary>
        public static bool Put(GameArtFormat.Atlas atlas, List<GameArtFormat.Sprite> list)
        {
            GameArtFormat.Atlas old;
            bool same = atlases.TryGetValue(atlas.Name, out old) && old.Hash == atlas.Hash;
            foreach (GameArtFormat.Sprite x in list)
            {
                GameArtFormat.Sprite was;
                if (!sprites.TryGetValue(x.Key, out was) || was.Atlas != x.Atlas || was.X != x.X || was.Y != x.Y || was.W != x.W ||
                    was.H != x.H || was.Index != x.Index || was.Tint != x.Tint)
                    same = false;
            }
            if (same) return false;
            atlases[atlas.Name] = atlas;
            foreach (GameArtFormat.Sprite x in list) sprites[x.Key] = x;
            // Atlases no sprite uses any more go, with their files (and older files of this atlas).
            var used = new HashSet<string>();
            foreach (GameArtFormat.Sprite x in sprites.Values) used.Add(x.Atlas);
            foreach (string name in new List<string>(atlases.Keys))
                if (!used.Contains(name))
                {
                    Delete(atlases[name].File);
                    atlases.Remove(name);
                }
            if (old != null && old.File != atlas.File) Delete(old.File);
            Rebuild(true);
            return true;
        }

        private static void Delete(string file)
        {
            try
            {
                if (file != null && File.Exists(file)) File.Delete(file);
            }
            catch (Exception e)
            {
                Debug.LogWarning("KSPSerialIO[HMI] old game art " + file + " not deleted: " + e.Message);
            }
        }

        private static void Rebuild(bool save)
        {
            text = GameArtFormat.Describe(atlases.Values, sprites.Values);
            if (!save) return;
            try
            {
                Directory.CreateDirectory(Folder);
                File.WriteAllText(Path.Combine(Folder, "gameart.txt"), text);
            }
            catch (Exception e)
            {
                Debug.LogWarning("KSPSerialIO[HMI] game art description not saved: " + e.Message);
            }
        }

        /// <summary>KSPHMIBodies.GameArt: the description ("v1 gameart" alone before any capture).</summary>
        public static string Describe()
        {
            LoadOnce();
            return text.Length > 0 ? text : "v1 gameart\n";
        }

        /// <summary>KSPHMIBodies.GameArtPart: "v1 hash total offset base64", or "" when the atlas or offset is unknown.</summary>
        public static string Part(string name, string hash, int offset)
        {
            GameArtFormat.Atlas a;
            if (name == null || !atlases.TryGetValue(name, out a) || a.Hash != hash || offset < 0 || offset >= a.Bytes) return "";
            try
            {
                using (FileStream s = File.OpenRead(a.File))
                {
                    var chunk = new byte[(int)Math.Min(GameArtFormat.PartBytes, a.Bytes - offset)];
                    s.Seek(offset, SeekOrigin.Begin);
                    int n = 0;
                    while (n < chunk.Length)
                    {
                        int got = s.Read(chunk, n, chunk.Length - n);
                        if (got <= 0) break;
                        n += got;
                    }
                    return GameArtFormat.Part(a.Hash, a.Bytes, offset, chunk, n);
                }
            }
            catch (Exception e)
            {
                Debug.LogWarning("KSPSerialIO[HMI] game art " + a.File + " unreadable: " + e.Message);
                return "";
            }
        }
    }
}
