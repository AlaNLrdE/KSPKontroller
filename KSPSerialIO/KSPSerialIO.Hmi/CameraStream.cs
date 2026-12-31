using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Reflection;
using System.Text;
using System.Threading;
using UnityEngine;
using UnityEngine.Rendering;
using Debug = UnityEngine.Debug;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The camera channel's socket side (TCP CameraFormat.Port, docs/plugin.rst "Camera channel"): one listener thread
    /// and up to MaxClients clients at once (0.19.28.0: the Pi and the Mac HMI kicked each other out every 3 s when a new
    /// connection replaced the old one). Each client has a reader thread for its request lines, its own request (camera,
    /// rate, size) and a sender thread that writes the newest list, status and frame for it. Unity is never touched
    /// here (logs go through KSPLogQueue): the streamer (main thread) reads Requests() and hands over finished messages.
    /// Frames are never queued: a frame waits in one slot per client (a newer one replaces it until its sending starts),
    /// and a busy client simply misses frames, so
    /// a slow link lowers its own frame rate instead of adding latency or slowing the others.
    /// </summary>
    public static class CameraServer
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        public const int MaxClients = 4;
        private static readonly object Gate = new object();
        private static Thread listener;
        private static readonly List<Client> clients = new List<Client>();
        private static string lastList, lastStatus;
        private static long bytesSent;

        private sealed class Client
        {
            public TcpClient Tcp;
            public string Peer;
            public CameraFormat.Request Request;
            public byte[] List, Status, Frame;
            public int FrameSeq;
            public bool Gone;
        }

        /// <summary>The frame key of a request: clients with the same key share frames.</summary>
        public static string Key(CameraFormat.Request r)
        {
            return r.Id + "|" + r.Width + "x" + r.Height + "|" + (r.Zlib ? "z" : "raw");
        }

        /// <summary>At least one client is connected.</summary>
        public static bool HasClient { get { lock (Gate) return clients.Count > 0; } }

        /// <summary>The streaming requests of every client, one per frame key (the highest rate asked for that key).</summary>
        public static List<CameraFormat.Request> Requests()
        {
            var byKey = new Dictionary<string, CameraFormat.Request>();
            lock (Gate)
                foreach (Client c in clients)
                {
                    CameraFormat.Request r = c.Request;
                    if (r == null || r.Stop) continue;
                    CameraFormat.Request had;
                    if (!byKey.TryGetValue(Key(r), out had) || had.Fps < r.Fps) byKey[Key(r)] = r;
                }
            return new List<CameraFormat.Request>(byKey.Values);
        }

        /// <summary>Some client asking for `key` has room for a frame.</summary>
        public static bool WantsFrame(string key)
        {
            lock (Gate)
                foreach (Client c in clients)
                    if (c.Request != null && !c.Request.Stop && c.Frame == null && Key(c.Request) == key) return true;
            return false;
        }

        public static long BytesSent { get { lock (Gate) return bytesSent; } }

        /// <summary>Start the listener once (any thread; idempotent).</summary>
        public static void EnsureStarted()
        {
            lock (Gate)
            {
                if (listener != null) return;
                listener = new Thread(Listen) { IsBackground = true, Name = "KSPHMI cameras" };
                listener.Start();
            }
        }

        /// <summary>The camera list; written to every client when it differs from the last one (and to each new client).</summary>
        public static void SendList(string text)
        {
            lock (Gate)
            {
                if (text == lastList) return;
                lastList = text;
                byte[] m = CameraFormat.Message('L', text);
                foreach (Client c in clients) c.List = m;
                Monitor.PulseAll(Gate);
            }
        }

        public static void SendStatus(string text)
        {
            lock (Gate)
            {
                if (text == lastStatus) return;
                lastStatus = text;
                byte[] m = CameraFormat.Message('S', text);
                foreach (Client c in clients) c.Status = m;
                Monitor.PulseAll(Gate);
            }
        }

        /// <summary>A finished frame message for `key` (any thread, frames of a pipeline may finish out of order): to every
        /// client of that key, replacing an older frame it has not started sending; an older frame than its own is dropped.</summary>
        public static void SendFrame(string key, int seq, byte[] message)
        {
            lock (Gate)
            {
                foreach (Client c in clients)
                    if (c.Request != null && !c.Request.Stop && Key(c.Request) == key && (c.Frame == null || seq > c.FrameSeq))
                    {
                        c.Frame = message;
                        c.FrameSeq = seq;
                    }
                Monitor.PulseAll(Gate);
            }
        }

        private static void Listen()
        {
            TcpListener server;
            try
            {
                server = new TcpListener(IPAddress.Any, CameraFormat.Port);
                server.Start();
                KSPLogQueue.Log(Tag + "cameras: listening on TCP " + CameraFormat.Port + " (up to " + MaxClients + " clients)");
            }
            catch (Exception e)
            {
                KSPLogQueue.LogWarning(Tag + "cameras: TCP " + CameraFormat.Port + " unavailable: " + e.Message);
                return;
            }
            while (true)
            {
                TcpClient tcp;
                try { tcp = server.AcceptTcpClient(); }
                catch (Exception e)
                {
                    KSPLogQueue.LogWarning(Tag + "cameras: accept failed: " + e.Message);
                    Thread.Sleep(1000);
                    continue;
                }
                Client c;
                try
                {
                    tcp.NoDelay = true;
                    tcp.SendTimeout = 5000;
                    c = new Client { Tcp = tcp, Peer = Convert.ToString(tcp.Client.RemoteEndPoint) };
                }
                catch (Exception)  // reset by the peer before it was accepted: this thread must outlive it
                {
                    try { tcp.Close(); } catch (Exception) { }
                    continue;
                }
                int count;
                lock (Gate)
                {
                    count = clients.Count;
                    if (count < MaxClients)
                    {
                        c.List = lastList != null ? CameraFormat.Message('L', lastList) : null;
                        c.Status = lastStatus != null ? CameraFormat.Message('S', lastStatus) : null;
                        clients.Add(c);
                    }
                }
                if (count >= MaxClients)
                {
                    // Refused politely: the HMI shows the reason and backs off instead of reconnecting at once.
                    try
                    {
                        byte[] no = CameraFormat.Message('S', CameraFormat.Status("paused", "too many camera clients (" + MaxClients + ")"));
                        tcp.GetStream().Write(no, 0, no.Length);
                    }
                    catch (Exception) { }
                    tcp.Close();
                    KSPLogQueue.Log(Tag + "cameras: client " + c.Peer + " refused: " + MaxClients + " already connected");
                    continue;
                }
                KSPLogQueue.Log(Tag + "cameras: client " + c.Peer + " (" + (count + 1) + " connected)");
                new Thread(() => Read(c)) { IsBackground = true, Name = "KSPHMI cameras read" }.Start();
                new Thread(() => Write(c)) { IsBackground = true, Name = "KSPHMI cameras send" }.Start();
            }
        }

        private static void Drop(Client c, string why)
        {
            int left;
            lock (Gate)
            {
                if (c.Gone) return;
                c.Gone = true;
                clients.Remove(c);
                left = clients.Count;
                Monitor.PulseAll(Gate);
            }
            try { c.Tcp.Close(); } catch (Exception) { }
            KSPLogQueue.Log(Tag + "cameras: client " + c.Peer + " gone (" + why + "), " + left + " left");
        }

        private static void Read(Client c)
        {
            var line = new StringBuilder();
            var buffer = new byte[512];
            try
            {
                NetworkStream s = c.Tcp.GetStream();
                while (true)
                {
                    int n = s.Read(buffer, 0, buffer.Length);
                    if (n <= 0) break;
                    for (int i = 0; i < n; ++i)
                    {
                        char ch = (char)buffer[i];
                        if (ch != '\n')
                        {
                            if (line.Length < 1024) line.Append(ch);
                            continue;
                        }
                        CameraFormat.Request r = CameraFormat.ParseRequest(line.ToString());
                        line.Length = 0;
                        if (r == null) continue;
                        lock (Gate)
                        {
                            if (c.Gone) return;
                            c.Request = r;
                            c.Frame = null;  // a frame of the previous camera is not worth sending any more
                        }
                    }
                }
                Drop(c, "closed");
            }
            catch (Exception e)
            {
                Drop(c, e.Message);
            }
        }

        private static void Write(Client c)
        {
            try
            {
                NetworkStream s = c.Tcp.GetStream();
                while (true)
                {
                    byte[] list, status, frame;
                    lock (Gate)
                    {
                        while (!c.Gone && c.List == null && c.Status == null && c.Frame == null) Monitor.Wait(Gate);
                        if (c.Gone) return;
                        list = c.List;
                        status = c.Status;
                        frame = c.Frame;
                        c.List = c.Status = null;
                    }
                    if (list != null) s.Write(list, 0, list.Length);
                    if (status != null) s.Write(status, 0, status.Length);
                    if (frame != null) s.Write(frame, 0, frame.Length);
                    lock (Gate)
                    {
                        if (frame != null && c.Frame == frame) c.Frame = null;
                        bytesSent += (list != null ? list.Length : 0) + (status != null ? status.Length : 0) +
                                     (frame != null ? frame.Length : 0);
                    }
                }
            }
            catch (Exception e)
            {
                Drop(c, e.Message);
            }
        }
    }

    /// <summary>
    /// The vessel's cameras for the HMI's CAMERAS scene (docs/hmi.rst "CAMERAS scene"): RasterPropMonitor's
    /// JSIExternalCameraSelector cameras, HullcamVDS cameras, docking ports and claws. While clients ask for cameras
    /// (and only then) it renders them, one render per game frame at most and at most MaxRendersPerSecond in all (the
    /// asked cameras take turns), into a RenderTexture with private copies of KSP's flight cameras: the galaxy skybox,
    /// scaled space (at ScaledSpace.LocalToScaledSpace of the part camera's position) and the local scene, all with the
    /// part camera's rotation and field of view and reset view / projection matrices, composited in that order over a
    /// cleared target. AsyncGPUReadback brings it back; a pool thread turns it into RGB565 (+ zlib) for CameraServer.
    /// Pipelined (0.19.32.0): up to MaxInFlight frames between render and send, each in its own target of a ring, so a
    /// new render starts while earlier frames wait for the GPU or encode (0.19.30.0 waited for each read-back: ~6 fps).
    /// The copies are disabled cameras on their own untagged GameObjects (never Camera.main, the MainCamera tag,
    /// FlightCamera, InternalCamera or input), rendered by hand with shadows off, destroyed when no client streams and
    /// when the flight scene closes. Cost in the "cameras perf" log line.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class CameraStreamer : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const int HiddenLayers = (1 << 16) | (1 << 20);  // IVA / kerbal layers, as RPM's FlyingCamera hides them
        private const float MaxRendersPerSecond = 15;            // every client and camera together
        private const int ReducedWidth = 640;                     // the fallback size's width (640 x 360 at 16:9)
        private const int MaxInFlight = 3;                        // frames rendered and not yet encoded (read-back + encode)
        /// <summary>Encode strips in parallel: a quarter of the logical cores, 1 to 4.</summary>
        private static readonly int Strips = Math.Max(1, Math.Min(4, Environment.ProcessorCount / 4));
        private static readonly string[] SourceNames =
            { "GalaxyCamera", "Camera ScaledSpace", "Camera VE Underlay", "Camera VE Overlay", "Camera 01", "Camera 00", "FXCamera" };
        private const int Galaxy = 0, Scaled = 1, Far = 4, Near = 5;

        private class Source
        {
            public CameraFormat.Entry Entry;
            public Part Part;
            public PartModule Module;
        }

        private readonly List<Source> sources = new List<Source>();
        private float listAt = -10;
        private Vessel listVessel;

        private RenderTexture target;  // the ring slot being rendered
        private readonly RenderTexture[] targets = new RenderTexture[MaxInFlight];
        private readonly bool[] slotBusy = new bool[MaxInFlight];  // waiting for its read-back
        private Camera[] copies;
        private Camera[] originals;
        private bool farSkipped;
        private float renderAt = -10;
        private readonly Dictionary<string, float> keyRenderAt = new Dictionary<string, float>();
        private int readbacks;  // Unity's thread only
        private int encoding;   // Interlocked: pool threads finish them
        private Material skyMaterial;  // the fallback sky's unlit, alpha-blended vertex colours
        private bool diagnosed;        // the one-off per-layer coverage log of this setup
        private CameraSeamFix seam;    // scatterer's scaled atmosphere pass re-aimed at the ScaledSpace copy (CameraSeamFix.cs)
        // Load control: the game's frame time with / without a camera render (moving averages), the render rate it
        // allows (renders of the extra scene may cost at most RenderBudgetMs a second), and reduced size when a render
        // costs more than ReduceAboveMs (back under RestoreBelowMs) or the link backs up. 0.19.30.0 allowed 80 ms a
        // second and fell back above 14 ms: a 960 x 540 render costs the live game 15-27 ms (deferred, scatterer), so it
        // flipped to 640 x 360 every minute and the cap held it near 5 fps (user, 2026-12-04: "asked 8, ~6 fps").
        private const double RenderBudgetMs = 200, ReduceAboveMs = 35, RestoreBelowMs = 25;
        private double emaWith = -1, emaWithout = -1, rateCap = MaxRendersPerSecond;
        private int dueFrames, busyFrames;
        private float loadAt;
        private bool reduced;
        private float reducedSince = -1000;
        private int seq;
        private string lastProblem, lastSetup;

        // perf, logged once a minute while streaming
        private float perfSince;
        private int perfFrames, perfRenderFrames, perfOtherFrames;
        private double perfRenderMs, perfRenderMax, perfReadbackMs, perfEncodeMs, perfConvertMs, perfZlibMs, perfGameRender, perfGameOther;
        private int perfInFlightMax, perfSkippedFull;
        private long perfBytes, perfBytesSent;
        private bool renderedThisFrame, perfSync;
        private int[] perfMean;  // the last frame's mean R, G, B (pool thread, perfLock): tells a colour mix-up from the log
        private readonly object perfLock = new object();  // the pool thread adds encode time and size
        private static readonly BufferPool Buffers = new BufferPool();

        /// <summary>Byte arrays by exact length (read-back copies, RGB565, zlib output), so a stream of 1-2 MB frames does
        /// not feed Mono's garbage collector 4 MB a frame (its collections stop Unity's thread).</summary>
        private sealed class BufferPool
        {
            private readonly List<byte[]> free = new List<byte[]>();

            public byte[] Take(int length)
            {
                lock (free)
                    for (int i = free.Count - 1; i >= 0; --i)
                        if (free[i].Length == length)
                        {
                            byte[] b = free[i];
                            free.RemoveAt(i);
                            return b;
                        }
                return new byte[length];
            }

            public void Give(byte[] b)
            {
                if (b == null) return;
                lock (free)
                {
                    if (free.Count >= 12) free.RemoveAt(0);
                    free.Add(b);
                }
            }
        }

        public void Awake()
        {
            CameraServer.EnsureStarted();
            perfSince = Time.realtimeSinceStartup;
            seam = new CameraSeamFix(CameraSeamFix.ReadConfig());
        }

        public void OnDestroy()
        {
            Release();
            if (skyMaterial != null) Destroy(skyMaterial);
            CameraServer.SendList(CameraFormat.List("", new List<CameraFormat.Entry>()));
            CameraServer.SendStatus(CameraFormat.Status("paused", "not in flight"));
        }

        private void Release()
        {
            if (copies != null)
                foreach (Camera c in copies)
                    if (c != null) Destroy(c.gameObject);
            copies = null;
            originals = null;
            diagnosed = false;
            for (int i = 0; i < targets.Length; ++i)
            {
                if (targets[i] != null)
                {
                    targets[i].Release();
                    Destroy(targets[i]);
                }
                targets[i] = null;
                slotBusy[i] = false;  // a read-back still running reports into the void (its callback checks the slot's texture)
            }
            target = null;
        }

        private static object Field(object o, string name)
        {
            if (o == null) return null;
            for (Type t = o.GetType(); t != null; t = t.BaseType)
            {
                FieldInfo f = t.GetField(name, BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
                if (f != null) return f.GetValue(o);
            }
            return null;
        }

        private static string Text(object o, string name, string fallback)
        {
            string s = Field(o, name) as string;
            return string.IsNullOrEmpty(s) ? fallback : s;
        }

        private static float Number(object o, string name, float fallback)
        {
            object v = Field(o, name);
            return v is float && (float)v > 0 && (float)v < 180 ? (float)v : fallback;
        }

        private void Discover(Vessel v)
        {
            sources.Clear();
            if (v == null) return;
            foreach (Part p in v.parts)
            {
                var count = new Dictionary<string, int>();
                foreach (PartModule m in p.Modules)
                {
                    string name = m.moduleName ?? m.GetType().Name, kind, label;
                    float fov = 60;
                    if (name == "JSIExternalCameraSelector")
                    {
                        kind = "rpm";
                        object current = Field(m, "current");
                        label = Text(m, "cameraIDPrefix", "ExtCam") + (current is int ? ((int)current).ToString() : "");
                        fov = Number(m, "cameraFoVMax", 60);
                    }
                    else if (name.StartsWith("MuMechModuleHullCamera", StringComparison.Ordinal))
                    {
                        kind = "hullcam";
                        label = Text(m, "cameraName", "Hullcam");
                        fov = Number(m, "cameraFoV", 60);
                    }
                    else if (m is ModuleDockingNode)
                    {
                        kind = "dock";
                        label = "Docking port";
                    }
                    else if (m is ModuleGrappleNode)
                    {
                        kind = "claw";
                        label = "Claw";
                    }
                    else continue;
                    int n;
                    count.TryGetValue(kind, out n);
                    count[kind] = n + 1;
                    sources.Add(new Source
                    {
                        Part = p, Module = m,
                        Entry = new CameraFormat.Entry
                        {
                            Id = p.persistentId + ":" + kind + ":" + n, Kind = kind, Name = label, Fov = fov,
                            Part = p.partInfo != null ? p.partInfo.title : p.name,
                        },
                    });
                }
            }
        }

        /// <summary>Where the camera is and where it looks (false: its transform is gone).</summary>
        private static bool Pose(Source s, out Vector3 pos, out Quaternion rot)
        {
            pos = Vector3.zero;
            rot = Quaternion.identity;
            if (s.Part == null || s.Module == null) return false;
            Transform t;
            switch (s.Entry.Kind)
            {
                case "rpm":
                    t = Field(s.Module, "actualCamera") as Transform;  // RPM's camera object under the container
                    if (t == null)
                    {
                        Transform container = s.Part.FindModelTransform(Text(s.Module, "cameraContainer", ""));
                        if (container == null) return false;
                        object r = Field(s.Module, "rotateCamera"), d = Field(s.Module, "translateCamera");
                        rot = container.rotation * Quaternion.Euler(r is Vector3 ? (Vector3)r : Vector3.zero);
                        pos = container.TransformPoint(d is Vector3 ? (Vector3)d : Vector3.zero);
                        return true;
                    }
                    pos = t.position;
                    rot = t.rotation;
                    return true;
                case "hullcam":
                {
                    string tn = Text(s.Module, "cameraTransformName", "");
                    t = tn.Length > 0 ? s.Part.FindModelTransform(tn) : s.Part.transform;
                    if (t == null) return false;
                    object f = Field(s.Module, "cameraForward"), u = Field(s.Module, "cameraUp"), p = Field(s.Module, "cameraPosition");
                    Vector3 fwd = f is Vector3 && (Vector3)f != Vector3.zero ? (Vector3)f : Vector3.forward;
                    Vector3 up = u is Vector3 && (Vector3)u != Vector3.zero ? (Vector3)u : Vector3.up;
                    rot = t.rotation * Quaternion.LookRotation(fwd, up);
                    pos = t.TransformPoint(p is Vector3 ? (Vector3)p : Vector3.zero);
                    return true;
                }
                case "dock":
                    t = ((ModuleDockingNode)s.Module).nodeTransform;
                    break;
                default:
                    t = ((ModuleGrappleNode)s.Module).nodeTransform ?? s.Part.FindModelTransform("ArticulatedCap");
                    break;
            }
            if (t == null) return false;
            rot = t.rotation;
            pos = t.position + t.forward * 0.05f;  // just off the port's face
            return true;
        }

        /// <summary>KSP's flight cameras by name, disabled ones too (Camera.allCameras lists only enabled ones: in IVA
        /// "Camera 00" is off and the first build said "Camera 00 missing"). Never our own copies.</summary>
        private static Camera[] FindOriginals()
        {
            var found = new Camera[SourceNames.Length];
            foreach (Camera c in Resources.FindObjectsOfTypeAll<Camera>())
            {
                if (c == null || !c.gameObject.scene.IsValid() || c.name.StartsWith("KSPHMI", StringComparison.Ordinal)) continue;
                int i = Array.IndexOf(SourceNames, c.name);
                if (i >= 0 && found[i] == null) found[i] = c;
            }
            return found;
        }

        /// <summary>Whether `t`'s bytes come back blue first (B8G8R8A8_*), by its graphics format's name.</summary>
        private static bool Bgra(RenderTexture t)
        {
            return t.graphicsFormat.ToString().StartsWith("B8G8R8A8", StringComparison.Ordinal);
        }

        /// <summary>A ring slot free of read-backs, its target at w x h (made or remade here); -1 when all are busy.</summary>
        private int Slot(int w, int h)
        {
            for (int i = 0; i < targets.Length; ++i)
            {
                if (slotBusy[i]) continue;
                RenderTexture t = targets[i];
                if (t != null && (t.width != w || t.height != h))
                {
                    t.Release();
                    Destroy(t);
                    targets[i] = t = null;
                }
                if (t == null)
                {
                    t = new RenderTexture(w, h, 24, RenderTextureFormat.ARGB32) { name = "KSPHMI camera " + i };
                    if (!t.Create())
                    {
                        Destroy(t);
                        return -1;
                    }
                    targets[i] = t;
                }
                return i;
            }
            return -1;
        }

        private bool EnsureCopies(int w, int h)
        {
            if (copies != null)
            {
                bool lost = false;
                for (int i = 0; i < copies.Length; ++i) lost |= (originals[i] != null) != (copies[i] != null);  // a flight camera destroyed (Unity null) or a copy lost
                if (!lost) return true;
                Release();
                return false;  // set up again next frame
            }
            // KSP 1.9+ on Direct3D draws the local scene with Camera 00 alone (RPM skips Camera 01 there too).
            farSkipped = SystemInfo.graphicsDeviceVersion.StartsWith("Direct3D", StringComparison.Ordinal) &&
                         Versioning.fetch != null && (Versioning.fetch.versionMajor > 1 || Versioning.fetch.versionMinor >= 9);
            originals = FindOriginals();
            copies = new Camera[SourceNames.Length];
            var made = new List<string>();
            for (int i = 0; i < SourceNames.Length; ++i)
            {
                Camera source = originals[i];
                if (source == null || (i == Far && farSkipped))
                {
                    originals[i] = null;
                    continue;
                }
                var go = new GameObject("KSPHMI camera " + SourceNames[i]);
                Camera c = go.AddComponent<Camera>();
                c.enabled = false;  // never rendered by Unity, never Camera.main, never an input / raycast camera
                c.CopyFrom(source);
                go.tag = "Untagged";
                c.enabled = false;
                c.eventMask = 0;
                c.cullingMask &= ~HiddenLayers;
                c.allowMSAA = false;  // HDR and the rendering path stay the flight camera's (Deferred, TUFX need them)
                c.ResetWorldToCameraMatrix();  // CopyFrom copies a custom view / projection (scatterer, Deferred):
                c.ResetProjectionMatrix();     // left on, the copy would look where the flight camera looks
                copies[i] = c;
                made.Add(SourceNames[i]);
            }
            if (!farSkipped && copies[Far] != null && copies[Near] != null) copies[Near].nearClipPlane = copies[Far].farClipPlane;
            if (copies[Near] == null)
            {
                Problem("no flight camera to copy (Camera 00 missing)");
                Release();
                return false;
            }
            Camera near = copies[Near];
            string setup = string.Join(", ", made.ToArray()) + (farSkipped ? " (Camera 01 skipped: Direct3D, KSP 1.9+)" : "") +
                           (SystemInfo.supportsAsyncGPUReadback ? ", async read-back" : ", ReadPixels read-back") +
                           "; target " + target.graphicsFormat + (Bgra(target) ? " (BGRA)" : "") + ", colour space " +
                           QualitySettings.activeColorSpace + ", Camera 00 " + near.renderingPath + (near.allowHDR ? " HDR" : " LDR") +
                           " clear " + near.clearFlags + ", " + SystemInfo.graphicsDeviceVersion;
            if (setup != lastSetup) Debug.Log(Tag + "cameras: rendering with " + setup);
            lastSetup = setup;
            return true;
        }

        /// <summary>Every 5 s: the render rate the game's frame time allows and whether to fall back to the reduced
        /// size (overhead per render over ReduceAboveMs, or the clients' links busy for half the due frames); back to the
        /// asked size after 30 s of a cheap (under RestoreBelowMs), free-flowing stream.</summary>
        private void Load()
        {
            float now = Time.realtimeSinceStartup;
            if (now - loadAt < 5) return;
            loadAt = now;
            double overhead = emaWith >= 0 && emaWithout >= 0 ? Math.Max(0, emaWith - emaWithout) : 0;
            rateCap = overhead > 0.5 ? Math.Max(2, Math.Min(MaxRendersPerSecond, RenderBudgetMs / overhead)) : MaxRendersPerSecond;
            double busy = dueFrames > 0 ? (double)busyFrames / dueFrames : 0;
            bool struggling = overhead > ReduceAboveMs || (dueFrames >= 10 && busy > .5);
            if (struggling && !reduced)
            {
                reduced = true;
                reducedSince = now;
                Debug.Log(Tag + string.Format(System.Globalization.CultureInfo.InvariantCulture,
                    "cameras: falling back to {0} px wide (game frame +{1:F1} ms per render, link busy {2:P0})", ReducedWidth, overhead, busy));
            }
            else if (!struggling && reduced && overhead < RestoreBelowMs && busy < .2 && now - reducedSince > 30)
            {
                reduced = false;
                Debug.Log(Tag + "cameras: back to the asked size");
            }
            else if (struggling)
            {
                reducedSince = now;
            }
            dueFrames = busyFrames = 0;
        }

        /// <summary>A plain atmospheric sky over the galaxy layer: scatterer (and EVE) draw their sky only for the game's
        /// own cameras (scatterer's SkySphereLocalRenderer checks Camera.current against its near camera), so the copies
        /// would see black space in daylight. Rayleigh-like colour from the body's AtmosphereFromGround wavelengths,
        /// brighter at the horizon, faded by daylight (Sun elevation) and by altitude through the atmosphere.</summary>
        private void Sky(Vector3 pos, Quaternion rot, float fov, float aspect)
        {
            CelestialBody body = FlightGlobals.getMainBody(pos);
            if (body == null || !body.atmosphere || body.atmosphereDepth <= 0) return;
            double alt = body.GetAltitude(pos);
            float thick = Mathf.Clamp01((float)(1 - alt / body.atmosphereDepth));
            thick = Mathf.Pow(thick, 1.5f);
            Vector3 up = (pos - (Vector3)body.position).normalized;
            CelestialBody sun = Planetarium.fetch != null ? Planetarium.fetch.Sun : null;
            float sunDot = sun != null ? Vector3.Dot(up, ((Vector3)sun.position - pos).normalized) : 1;
            float day = Mathf.SmoothStep(0, 1, Mathf.InverseLerp(-.12f, .15f, sunDot));
            float alpha = thick * day;
            if (alpha < .01f) return;
            Color zenith = new Color(.29f, .48f, 1f);
            if (body.afg != null)
            {
                Color wl = body.afg.waveLength;  // the stock sky shader's wavelengths: scattering ~ 1 / wavelength^4
                float r = 1 / Mathf.Pow(Mathf.Max(.1f, wl.r), 4), g = 1 / Mathf.Pow(Mathf.Max(.1f, wl.g), 4), b = 1 / Mathf.Pow(Mathf.Max(.1f, wl.b), 4);
                float m = Mathf.Max(r, Mathf.Max(g, b));
                zenith = new Color(r / m, g / m, b / m);
            }
            Color horizon = Color.Lerp(zenith, Color.white, .55f);
            if (skyMaterial == null)
            {
                skyMaterial = new Material(Shader.Find("Hidden/Internal-Colored")) { hideFlags = HideFlags.HideAndDontSave };
                skyMaterial.SetInt("_SrcBlend", (int)BlendMode.SrcAlpha);
                skyMaterial.SetInt("_DstBlend", (int)BlendMode.OneMinusSrcAlpha);
                skyMaterial.SetInt("_Cull", (int)CullMode.Off);
                skyMaterial.SetInt("_ZWrite", 0);
                skyMaterial.SetInt("_ZTest", (int)CompareFunction.Always);
            }
            float ty = Mathf.Tan(fov * Mathf.Deg2Rad / 2), tx = ty * aspect;
            const int N = 8;
            RenderTexture previous = RenderTexture.active;
            RenderTexture.active = target;
            GL.PushMatrix();
            GL.LoadOrtho();
            skyMaterial.SetPass(0);
            GL.Begin(GL.QUADS);
            for (int j = 0; j < N; ++j)
                for (int i = 0; i < N; ++i)
                {
                    float[] us = { (float)i / N, (float)(i + 1) / N, (float)(i + 1) / N, (float)i / N };
                    float[] vs = { (float)j / N, (float)j / N, (float)(j + 1) / N, (float)(j + 1) / N };
                    for (int k = 0; k < 4; ++k)
                    {
                        Vector3 dir = rot * new Vector3((us[k] * 2 - 1) * tx, (vs[k] * 2 - 1) * ty, 1).normalized;
                        float e = Vector3.Dot(dir, up);
                        Color c = Color.Lerp(horizon, zenith * .85f, Mathf.Sqrt(Mathf.Clamp01(e)));
                        c.a = alpha * (e < 0 ? Mathf.Clamp01(1 + e * 3) : 1);
                        GL.Color(c);
                        GL.Vertex3(us[k], vs[k], 0);
                    }
                }
            GL.End();
            GL.PopMatrix();
            RenderTexture.active = previous;
        }

        /// <summary>Once per setup, for the next live session's log: each copied layer rendered alone into a small target
        /// cleared to magenta, with its coverage and mean colour, and the components / command buffers of the game's own
        /// camera (what scatterer, EVE, Parallax or TUFX hang on it, which the copies do not have).</summary>
        private void Diagnose(Vector3 pos, Quaternion rot, float fov)
        {
            const int W = 64, H = 36;
            var small = RenderTexture.GetTemporary(W, H, 24, RenderTextureFormat.ARGB32);
            var read = new Texture2D(W, H, TextureFormat.RGBA32, false);
            RenderTexture previous = RenderTexture.active;
            float shadows = QualitySettings.shadowDistance;
            QualitySettings.shadowDistance = 0;
            var lines = new StringBuilder();
            try
            {
                Vector3 scaledPos = ScaledSpace.LocalToScaledSpace(pos);
                for (int i = 0; i < copies.Length; ++i)
                {
                    Camera c = copies[i];
                    if (c == null) continue;
                    RenderTexture.active = small;
                    GL.Clear(true, true, new Color(1, 0, 1, 1));
                    c.targetTexture = small;
                    c.aspect = (float)W / H;
                    c.fieldOfView = fov;
                    c.ResetWorldToCameraMatrix();
                    c.ResetProjectionMatrix();
                    c.transform.rotation = rot;
                    if (i == Galaxy) c.transform.position = originals[i] != null ? originals[i].transform.position : Vector3.zero;
                    else if (i < Far) c.transform.position = scaledPos;
                    else c.transform.position = pos;
                    if (i == Scaled) seam.Before(c, originals[i]);
                    try
                    {
                        c.Render();
                    }
                    finally
                    {
                        if (i == Scaled) seam.After();
                    }
                    c.targetTexture = target;
                    RenderTexture.active = small;
                    read.ReadPixels(new UnityEngine.Rect(0, 0, W, H), 0, 0, false);
                    Color32[] px = read.GetPixels32();
                    long r = 0, g = 0, b = 0, n = 0;
                    foreach (Color32 p in px)
                        if (!(p.r == 255 && p.g == 0 && p.b == 255)) { r += p.r; g += p.g; b += p.b; ++n; }
                    Camera o = originals[i];
                    var parts = new List<string>();
                    if (o != null)
                        foreach (Behaviour m in o.GetComponents<Behaviour>())
                            if (m != null && !(m is Camera)) parts.Add(m.GetType().Name);
                    lines.Append("; ").Append(SourceNames[i]).Append(string.Format(System.Globalization.CultureInfo.InvariantCulture,
                        " covers {0}% mean {1} {2} {3}, {4} {5} clear {6} near {7:G3} far {8:G3} mask {9:X}, command buffers {10}, components [{11}]",
                        px.Length > 0 ? n * 100 / px.Length : 0, n > 0 ? r / n : 0, n > 0 ? g / n : 0, n > 0 ? b / n : 0,
                        c.renderingPath, c.allowHDR ? "HDR" : "LDR", c.clearFlags, c.nearClipPlane, c.farClipPlane, c.cullingMask,
                        o != null ? o.commandBufferCount : 0, string.Join(", ", parts.ToArray())));
                }
            }
            catch (Exception e)
            {
                lines.Append("; failed: ").Append(e.Message);
            }
            finally
            {
                QualitySettings.shadowDistance = shadows;
                RenderTexture.active = previous;
                RenderTexture.ReleaseTemporary(small);
                Destroy(read);
            }
            Debug.Log(Tag + "cameras: layers alone" + lines);
        }

        private void Problem(string why)
        {
            CameraServer.SendStatus(CameraFormat.Status("paused", why));
            if (why == lastProblem) return;
            lastProblem = why;
            Debug.Log(Tag + "cameras: " + why);
        }

        public void Update()
        {
            if (renderedThisFrame) ++perfRenderFrames; else ++perfOtherFrames;
            if (renderedThisFrame) perfGameRender += Time.unscaledDeltaTime * 1000; else perfGameOther += Time.unscaledDeltaTime * 1000;
            double ms = Time.unscaledDeltaTime * 1000;
            if (ms < 500)
            {
                if (renderedThisFrame) emaWith = emaWith < 0 ? ms : emaWith * .9 + ms * .1;
                else emaWithout = emaWithout < 0 ? ms : emaWithout * .98 + ms * .02;
            }
            Load();
            renderedThisFrame = false;
            if (!CameraServer.HasClient)
            {
                if (HasResources) Release();
                listAt = -10;
                return;
            }
            Vessel v = FlightGlobals.ActiveVessel;
            float now = Time.realtimeSinceStartup;
            if (v != listVessel || now - listAt > 1)
            {
                Discover(v);
                listVessel = v;
                listAt = now;
                var entries = new List<CameraFormat.Entry>();
                foreach (Source s in sources) entries.Add(s.Entry);
                CameraServer.SendList(CameraFormat.List(v != null ? v.vesselName : "", entries));
            }
        }

        private bool HasResources
        {
            get
            {
                if (copies != null) return true;
                foreach (RenderTexture t in targets) if (t != null) return true;
                return false;
            }
        }

        public void LateUpdate()
        {
            List<CameraFormat.Request> asked = CameraServer.Requests();
            if (asked.Count == 0)
            {
                if (HasResources) Release();
                if (CameraServer.HasClient) CameraServer.SendStatus(CameraFormat.Status("idle", ""));
                Perf();
                return;
            }
            float now = Time.realtimeSinceStartup;
            int inFlight = readbacks + Interlocked.CompareExchange(ref encoding, 0, 0);
            if (now - renderAt < 1f / (float)rateCap - 0.004f) return;
            if (inFlight >= MaxInFlight)
            {
                ++perfSkippedFull;  // the pipeline is full: the GPU or the encoder lags
                return;
            }
            // The asked cameras take turns: the due one rendered longest ago, if a client of it has room for a frame.
            CameraFormat.Request pick = null;
            Source source = null;
            float oldest = float.MaxValue;
            bool unknown = false;
            foreach (CameraFormat.Request r in asked)
            {
                Source s = sources.Find(x => x.Entry.Id == r.Id);
                if (s == null)
                {
                    unknown = true;
                    continue;
                }
                string key = CameraServer.Key(r);
                float at;
                if (!keyRenderAt.TryGetValue(key, out at)) at = -10;
                if (now - at < 1f / r.Fps - 0.004f || at >= oldest) continue;
                ++dueFrames;
                if (!CameraServer.WantsFrame(key))
                {
                    ++busyFrames;  // its clients are still sending the last frame: the link backs up
                    continue;
                }
                pick = r;
                source = s;
                oldest = at;
            }
            if (pick == null)
            {
                if (unknown) Problem(sources.Count == 0 ? "no cameras on this vessel" : "unknown camera");
                return;
            }
            Vector3 pos;
            Quaternion rot;
            if (!Pose(source, out pos, out rot))
            {
                Problem("camera transform not found");
                return;
            }
            int w = pick.Width, h = pick.Height;
            if (reduced && w > ReducedWidth)  // fall back to 640 x 360 (same aspect) while the game or the link struggles
            {
                h = Math.Max(CameraFormat.MinHeight, (int)Math.Round(h * (double)ReducedWidth / w)) & ~1;
                w = ReducedWidth;
            }
            int slot = Slot(w, h);
            if (slot < 0) return;
            target = targets[slot];
            if (!EnsureCopies(w, h)) return;
            if (!diagnosed)
            {
                diagnosed = true;
                Diagnose(pos, rot, source.Entry.Fov);
            }
            lastProblem = null;
            CameraServer.SendStatus(CameraFormat.Status("streaming", ""));
            var watch = Stopwatch.StartNew();
            RenderTexture previous = RenderTexture.active;
            RenderTexture.active = target;
            GL.Clear(true, true, Color.black);  // never the GPU's leftovers where nothing draws
            RenderTexture.active = previous;
            float shadows = QualitySettings.shadowDistance;
            QualitySettings.shadowDistance = 0;  // no shadow maps for the small picture (restored before KSP renders)
            try
            {
                if (copies[Galaxy] == null) Sky(pos, rot, source.Entry.Fov, (float)w / h);
                Vector3 scaledPos = ScaledSpace.LocalToScaledSpace(pos);
                for (int i = 0; i < copies.Length; ++i)
                {
                    Camera c = copies[i];
                    if (c == null) continue;
                    c.targetTexture = target;
                    c.aspect = (float)w / h;
                    c.fieldOfView = source.Entry.Fov;
                    c.ResetWorldToCameraMatrix();
                    c.ResetProjectionMatrix();
                    c.transform.rotation = rot;
                    if (i == Galaxy) c.transform.position = originals[i] != null ? originals[i].transform.position : Vector3.zero;
                    else if (i < Far) c.transform.position = scaledPos;  // scaled space and EVE's scaled layers
                    else c.transform.position = pos;
                    if (i == Scaled) seam.Before(c, originals[i]);  // a few reflection calls, restored right after
                    try
                    {
                        c.Render();
                    }
                    finally
                    {
                        if (i == Scaled) seam.After();
                    }
                    if (i == Galaxy) Sky(pos, rot, source.Entry.Fov, (float)w / h);  // over the stars, under planets / scene
                }
            }
            finally
            {
                QualitySettings.shadowDistance = shadows;
            }
            double renderMs = watch.Elapsed.TotalMilliseconds;
            renderAt = now;
            keyRenderAt[CameraServer.Key(pick)] = now;
            renderedThisFrame = true;
            perfRenderMs += renderMs;
            perfRenderMax = Math.Max(perfRenderMax, renderMs);
            ++perfFrames;
            string id = source.Entry.Id, key2 = CameraServer.Key(pick);
            int frame = ++seq;
            bool zlib = pick.Zlib;
            var asked2 = Stopwatch.StartNew();
            perfInFlightMax = Math.Max(perfInFlightMax, inFlight + 1);
            if (SystemInfo.supportsAsyncGPUReadback)
            {
                // The target's own layout, no conversion on the GPU: BGRA or RGBA by its graphics format, swapped by
                // Rgb565 on the pool thread (a blue / black picture is what a red / blue mix-up looks like). The slot stays
                // busy until the read-back lands; renders meanwhile go to the other slots.
                bool bgra = Bgra(target);
                RenderTexture mine = target;
                slotBusy[slot] = true;
                ++readbacks;
                AsyncGPUReadback.Request(target, 0, req =>
                {
                    --readbacks;
                    if (targets[slot] == mine) slotBusy[slot] = false;
                    perfReadbackMs += asked2.Elapsed.TotalMilliseconds;
                    if (req.hasError) return;
                    var data = req.GetData<byte>();
                    byte[] copy = Buffers.Take(data.Length);  // the native array lives only during this callback
                    data.CopyTo(copy);
                    Encode(copy, bgra, key2, id, frame, w, h, zlib, renderMs, asked2);
                });
            }
            else
            {
                perfSync = true;
                previous = RenderTexture.active;
                RenderTexture.active = target;
                var read = new Texture2D(w, h, TextureFormat.RGBA32, false);
                read.ReadPixels(new UnityEngine.Rect(0, 0, w, h), 0, 0, false);
                RenderTexture.active = previous;
                byte[] raw = read.GetRawTextureData();
                Destroy(read);
                perfReadbackMs += asked2.Elapsed.TotalMilliseconds;
                Encode(raw, false, key2, id, frame, w, h, zlib, renderMs, asked2);
            }
            Perf();
        }

        /// <summary>RGB565 (+ zlib, in Strips parallel strips) on a pool thread, never on Unity's thread; the buffers
        /// come from and go back to the pool.</summary>
        private void Encode(byte[] rgba, bool bgra, string key, string id, int frame, int w, int h, bool zlib, double renderMs, Stopwatch since)
        {
            Interlocked.Increment(ref encoding);
            WaitCallback job = _ =>
            {
                byte[] pixels = null, packed = null;
                try
                {
                    var watch = Stopwatch.StartNew();
                    pixels = Buffers.Take(w * h * 2);
                    CameraFormat.Rgb565(rgba, w, h, bgra, pixels);
                    Buffers.Give(rgba);
                    rgba = null;
                    int[] mean = CameraFormat.MeanRgb(pixels);
                    double convertMs = watch.Elapsed.TotalMilliseconds;
                    byte[] message;
                    int bytes;
                    if (zlib)
                    {
                        packed = Buffers.Take(CameraFormat.MaxZlib(pixels.Length));
                        bytes = CameraFormat.Zlib(pixels, pixels.Length, packed, Strips);
                        message = CameraFormat.Frame(id, frame, w, h, true, renderMs, (int)since.Elapsed.TotalMilliseconds, packed, bytes);
                    }
                    else
                    {
                        bytes = pixels.Length;
                        message = CameraFormat.Frame(id, frame, w, h, false, renderMs, (int)since.Elapsed.TotalMilliseconds, pixels, bytes);
                    }
                    double totalMs = watch.Elapsed.TotalMilliseconds;
                    lock (perfLock)
                    {
                        perfMean = mean;
                        perfEncodeMs += totalMs;
                        perfConvertMs += convertMs;
                        perfZlibMs += totalMs - convertMs;
                        perfBytes += bytes;
                    }
                    CameraServer.SendFrame(key, frame, message);
                }
                catch (Exception e)
                {
                    KSPLogQueue.LogWarning(Tag + "cameras: frame not encoded: " + e.Message);
                }
                finally
                {
                    Buffers.Give(rgba);
                    Buffers.Give(pixels);
                    Buffers.Give(packed);
                    Interlocked.Decrement(ref encoding);
                }
            };
            if (!ThreadPool.QueueUserWorkItem(job)) job(null);
        }

        /// <summary>Once a minute while streaming: frames, render cost on Unity's thread (CPU side of Camera.Render),
        /// read-back latency (frames until the GPU hands the picture back: waiting, not work), encoding on the pool thread,
        /// size, and the game's mean frame time for frames with and without a camera render (the whole cost, GPU
        /// included).</summary>
        private void Perf()
        {
            float now = Time.realtimeSinceStartup;
            if (now - perfSince < 60) return;
            if (perfFrames > 0)
                lock (perfLock)
                {
                    long sent = CameraServer.BytesSent;
                    double seconds = now - perfSince;
                    Debug.Log(Tag + string.Format(System.Globalization.CultureInfo.InvariantCulture,
                        "cameras perf: {0} frames in {1:F0} s ({2:F1} fps), render {3:F2} ms (max {4:F2}), read-back latency " +
                        "{5:F1} ms ({13}), encode {6:F1} ms (pool thread: RGB565 {17:F1}, zlib {18:F1} in {19} strips), {7:F0} KB " +
                        "per frame, {8:F0} KB/s sent; game frame {9:F2} ms with a render, {10:F2} ms without ({11} / {12} frames); " +
                        "mean colour of the last frame {14}; rate cap {15:F1}/s, size {16}; pipeline up to {20} frames, full {21} times",
                        perfFrames, seconds, perfFrames / seconds, perfRenderMs / perfFrames, perfRenderMax,
                        perfReadbackMs / perfFrames, perfEncodeMs / perfFrames, perfBytes / 1024.0 / perfFrames,
                        (sent - perfBytesSent) / 1024.0 / seconds,
                        perfRenderFrames > 0 ? perfGameRender / perfRenderFrames : 0, perfOtherFrames > 0 ? perfGameOther / perfOtherFrames : 0,
                        perfRenderFrames, perfOtherFrames, perfSync ? "ReadPixels" : "async",
                        perfMean == null ? "--" : "R " + perfMean[0] + " G " + perfMean[1] + " B " + perfMean[2],
                        rateCap, reduced ? "reduced (" + ReducedWidth + " wide)" : "as asked",
                        perfConvertMs / perfFrames, perfZlibMs / perfFrames, Strips, perfInFlightMax, perfSkippedFull));
                    perfBytesSent = sent;
                }
            perfSince = now;
            perfFrames = perfRenderFrames = perfOtherFrames = 0;
            perfRenderMs = perfRenderMax = perfReadbackMs = perfGameRender = perfGameOther = 0;
            lock (perfLock) perfBytes = 0;
            lock (perfLock) perfEncodeMs = perfConvertMs = perfZlibMs = 0;
            perfInFlightMax = perfSkippedFull = 0;
        }
    }
}
