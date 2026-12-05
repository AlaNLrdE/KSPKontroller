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
    /// The camera channel's socket side (TCP CameraFormat.Port, docs/plugin.rst "Camera channel"): one listener thread,
    /// one client at a time (a new connection replaces the old one), a reader thread per client for its request lines
    /// and a sender thread that writes the newest list, status and frame. Unity is never touched here: the streamer
    /// (main thread) reads Request and hands over finished messages. Frames are never queued: a frame waits in one
    /// slot until the previous one is written, and the streamer renders no new frame while one waits (FrameBusy), so
    /// a slow link lowers the frame rate instead of adding latency.
    /// </summary>
    public static class CameraServer
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private static readonly object Gate = new object();
        private static Thread listener;
        private static TcpClient client;
        private static int generation;
        private static CameraFormat.Request request;
        private static byte[] listMessage, statusMessage, frameMessage;
        private static string lastList, lastStatus;
        private static long bytesSent;

        /// <summary>A client is connected.</summary>
        public static bool HasClient { get { lock (Gate) return client != null; } }

        /// <summary>The client's last request (null: none yet, or it disconnected).</summary>
        public static CameraFormat.Request Request { get { lock (Gate) return request; } }

        /// <summary>A frame is waiting to be written.</summary>
        public static bool FrameBusy { get { lock (Gate) return frameMessage != null; } }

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

        /// <summary>The camera list; written when it differs from the last one sent (and to every new client).</summary>
        public static void SendList(string text)
        {
            lock (Gate)
            {
                if (text == lastList) return;
                lastList = text;
                listMessage = CameraFormat.Message('L', text);
                Monitor.PulseAll(Gate);
            }
        }

        public static void SendStatus(string text)
        {
            lock (Gate)
            {
                if (text == lastStatus) return;
                lastStatus = text;
                statusMessage = CameraFormat.Message('S', text);
                Monitor.PulseAll(Gate);
            }
        }

        /// <summary>A finished frame message (any thread). Dropped when no client is connected.</summary>
        public static void SendFrame(byte[] message)
        {
            lock (Gate)
            {
                if (client == null) return;
                frameMessage = message;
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
                Debug.Log(Tag + "cameras: listening on TCP " + CameraFormat.Port);
            }
            catch (Exception e)
            {
                Debug.LogWarning(Tag + "cameras: TCP " + CameraFormat.Port + " unavailable: " + e.Message);
                return;
            }
            while (true)
            {
                TcpClient c;
                try { c = server.AcceptTcpClient(); }
                catch (Exception e)
                {
                    Debug.LogWarning(Tag + "cameras: accept failed: " + e.Message);
                    Thread.Sleep(1000);
                    continue;
                }
                c.NoDelay = true;
                c.SendTimeout = 5000;
                int mine;
                lock (Gate)
                {
                    if (client != null) client.Close();
                    client = c;
                    mine = ++generation;
                    request = null;
                    frameMessage = null;
                    listMessage = lastList != null ? CameraFormat.Message('L', lastList) : null;
                    statusMessage = lastStatus != null ? CameraFormat.Message('S', lastStatus) : null;
                    Monitor.PulseAll(Gate);
                }
                Debug.Log(Tag + "cameras: client " + c.Client.RemoteEndPoint);
                new Thread(() => Read(c, mine)) { IsBackground = true, Name = "KSPHMI cameras read" }.Start();
                new Thread(() => Write(c, mine)) { IsBackground = true, Name = "KSPHMI cameras send" }.Start();
            }
        }

        private static void Drop(TcpClient c, int mine, string why)
        {
            lock (Gate)
            {
                if (generation != mine) return;
                client = null;
                request = null;
                frameMessage = null;
                Monitor.PulseAll(Gate);
            }
            try { c.Close(); } catch (Exception) { }
            Debug.Log(Tag + "cameras: client gone (" + why + ")");
        }

        private static void Read(TcpClient c, int mine)
        {
            var line = new StringBuilder();
            var buffer = new byte[512];
            try
            {
                NetworkStream s = c.GetStream();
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
                            if (generation != mine) return;
                            request = r;
                        }
                    }
                }
                Drop(c, mine, "closed");
            }
            catch (Exception e)
            {
                Drop(c, mine, e.Message);
            }
        }

        private static void Write(TcpClient c, int mine)
        {
            try
            {
                NetworkStream s = c.GetStream();
                while (true)
                {
                    byte[] list, status, frame;
                    lock (Gate)
                    {
                        while (generation == mine && client != null && listMessage == null && statusMessage == null && frameMessage == null)
                            Monitor.Wait(Gate);
                        if (generation != mine || client == null) return;
                        list = listMessage;
                        status = statusMessage;
                        frame = frameMessage;
                        listMessage = statusMessage = null;
                    }
                    if (list != null) s.Write(list, 0, list.Length);
                    if (status != null) s.Write(status, 0, status.Length);
                    if (frame != null) s.Write(frame, 0, frame.Length);
                    lock (Gate)
                    {
                        if (frame != null && frameMessage == frame) frameMessage = null;
                        bytesSent += (list != null ? list.Length : 0) + (status != null ? status.Length : 0) +
                                     (frame != null ? frame.Length : 0);
                    }
                }
            }
            catch (Exception e)
            {
                Drop(c, mine, e.Message);
            }
        }
    }

    /// <summary>
    /// The vessel's cameras for the HMI's CAMERAS scene (docs/hmi.rst "CAMERAS scene"): RasterPropMonitor's
    /// JSIExternalCameraSelector cameras, HullcamVDS cameras, docking ports and claws. While a client asks for a camera
    /// (and only then) it renders that one camera, at the asked size and rate, into a RenderTexture with copies of
    /// KSP's flight cameras (galaxy, scaled space, local scene: RPM's FlyingCamera recipe), reads it back with
    /// AsyncGPUReadback, and a pool thread turns it into RGB565 (+ zlib) for CameraServer. Each render draws the scene
    /// again, which costs game frame time: one camera at a time, low resolution, a few frames a second, measured in the
    /// "cameras perf" log line (render time on Unity's thread, and the game's frame time with and without a render).
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class CameraStreamer : MonoBehaviour
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const int HiddenLayers = (1 << 16) | (1 << 20);  // IVA / kerbal layers, as RPM's FlyingCamera hides them
        private static readonly string[] SourceNames =
            { "GalaxyCamera", "Camera ScaledSpace", "Camera VE Underlay", "Camera VE Overlay", "Camera 01", "Camera 00", "FXCamera" };

        private class Source
        {
            public CameraFormat.Entry Entry;
            public Part Part;
            public PartModule Module;
        }

        private readonly List<Source> sources = new List<Source>();
        private float listAt = -10;
        private Vessel listVessel;

        private RenderTexture target;
        private Camera[] copies;
        private bool farSkipped;
        private float renderAt = -10;
        private bool readbackPending;
        private int seq;
        private string lastProblem;

        // perf, logged once a minute while streaming
        private float perfSince;
        private int perfFrames, perfRenderFrames, perfOtherFrames;
        private double perfRenderMs, perfRenderMax, perfReadbackMs, perfEncodeMs, perfGameRender, perfGameOther;
        private long perfBytes, perfBytesSent;
        private bool renderedThisFrame;
        private readonly object perfLock = new object();  // the pool thread adds encode time and size

        public void Awake()
        {
            CameraServer.EnsureStarted();
            perfSince = Time.realtimeSinceStartup;
        }

        public void OnDestroy()
        {
            Release();
            CameraServer.SendList(CameraFormat.List("", new List<CameraFormat.Entry>()));
            CameraServer.SendStatus(CameraFormat.Status("paused", "not in flight"));
        }

        private void Release()
        {
            if (copies != null)
                foreach (Camera c in copies)
                    if (c != null) Destroy(c.gameObject);
            copies = null;
            if (target != null)
            {
                target.Release();
                Destroy(target);
                target = null;
            }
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

        private static Camera Find(string name)
        {
            foreach (Camera c in Camera.allCameras)
                if (c.name == name) return c;
            return null;
        }

        private bool EnsureCopies(int w, int h)
        {
            if (target != null && (target.width != w || target.height != h)) Release();
            if (target == null)
            {
                target = new RenderTexture(w, h, 24, RenderTextureFormat.ARGB32) { name = "KSPHMI camera" };
                if (!target.Create())
                {
                    Release();
                    return false;
                }
            }
            if (copies != null)
            {
                bool lost = false;
                foreach (Camera c in copies) lost |= c == null;
                if (!lost) return true;
                Release();
                return EnsureCopies(w, h);
            }
            // KSP 1.9+ on Direct3D draws the local scene with Camera 00 alone (RPM skips Camera 01 there too).
            farSkipped = SystemInfo.graphicsDeviceVersion.StartsWith("Direct3D", StringComparison.Ordinal) &&
                         Versioning.fetch != null && (Versioning.fetch.versionMajor > 1 || Versioning.fetch.versionMinor >= 9);
            copies = new Camera[SourceNames.Length];
            int made = 0;
            for (int i = 0; i < SourceNames.Length; ++i)
            {
                if (i == 4 && farSkipped) continue;
                Camera source = Find(SourceNames[i]);
                if (source == null) continue;
                var go = new GameObject("KSPHMI camera " + SourceNames[i]);
                Camera c = go.AddComponent<Camera>();
                c.CopyFrom(source);
                c.cullingMask &= ~HiddenLayers;
                c.enabled = false;
                c.targetTexture = target;
                c.aspect = (float)w / h;
                copies[i] = c;
                ++made;
            }
            if (!farSkipped && copies[4] != null && copies[5] != null) copies[5].nearClipPlane = copies[4].farClipPlane;
            if (made == 0 || copies[5] == null)
            {
                Problem("no flight camera to copy (Camera 00 missing)");
                Release();
                return false;
            }
            return true;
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
            renderedThisFrame = false;
            if (!CameraServer.HasClient)
            {
                if (target != null) Release();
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

        public void LateUpdate()
        {
            CameraFormat.Request r = CameraServer.Request;
            if (r == null || r.Stop)
            {
                if (target != null) Release();
                if (r != null) CameraServer.SendStatus(CameraFormat.Status("idle", ""));
                Perf(false);
                return;
            }
            Source s = sources.Find(x => x.Entry.Id == r.Id);
            if (s == null)
            {
                Problem(sources.Count == 0 ? "no cameras on this vessel" : "unknown camera");
                return;
            }
            float now = Time.realtimeSinceStartup;
            if (readbackPending || CameraServer.FrameBusy || now - renderAt < 1f / r.Fps - 0.004f) return;
            Vector3 pos;
            Quaternion rot;
            if (!Pose(s, out pos, out rot))
            {
                Problem("camera transform not found");
                return;
            }
            if (!EnsureCopies(r.Width, r.Height)) return;
            lastProblem = null;
            CameraServer.SendStatus(CameraFormat.Status("streaming", ""));
            var watch = Stopwatch.StartNew();
            for (int i = 0; i < copies.Length; ++i)
            {
                Camera c = copies[i];
                if (c == null) continue;
                c.transform.rotation = rot;
                if (i == 1) c.transform.position = ScaledSpace.LocalToScaledSpace(pos);
                else if (i >= 4) c.transform.position = pos;  // galaxy and the VE layers: rotation only, like RPM
                c.fieldOfView = s.Entry.Fov;
                c.Render();
            }
            double renderMs = watch.Elapsed.TotalMilliseconds;
            renderAt = now;
            renderedThisFrame = true;
            perfRenderMs += renderMs;
            perfRenderMax = Math.Max(perfRenderMax, renderMs);
            ++perfFrames;
            string id = s.Entry.Id;
            int w = r.Width, h = r.Height, frame = ++seq;
            bool zlib = r.Zlib;
            var asked = Stopwatch.StartNew();
            if (SystemInfo.supportsAsyncGPUReadback)
            {
                readbackPending = true;
                AsyncGPUReadback.Request(target, 0, TextureFormat.RGBA32, req =>
                {
                    readbackPending = false;
                    perfReadbackMs += asked.Elapsed.TotalMilliseconds;
                    if (req.hasError) return;
                    Encode(req.GetData<byte>().ToArray(), id, frame, w, h, zlib, renderMs, asked);
                });
            }
            else
            {
                RenderTexture previous = RenderTexture.active;
                RenderTexture.active = target;
                var read = new Texture2D(w, h, TextureFormat.RGBA32, false);
                read.ReadPixels(new UnityEngine.Rect(0, 0, w, h), 0, 0, false);
                RenderTexture.active = previous;
                byte[] raw = read.GetRawTextureData();
                Destroy(read);
                perfReadbackMs += asked.Elapsed.TotalMilliseconds;
                Encode(raw, id, frame, w, h, zlib, renderMs, asked);
            }
            Perf(true);
        }

        private void Encode(byte[] rgba, string id, int frame, int w, int h, bool zlib, double renderMs, Stopwatch since)
        {
            WaitCallback job = _ =>
            {
                try
                {
                    var watch = Stopwatch.StartNew();
                    byte[] pixels = CameraFormat.Rgb565(rgba, w, h);
                    if (zlib) pixels = CameraFormat.Zlib(pixels);
                    lock (perfLock)
                    {
                        perfEncodeMs += watch.Elapsed.TotalMilliseconds;
                        perfBytes += pixels.Length;
                    }
                    CameraServer.SendFrame(CameraFormat.Frame(id, frame, w, h, zlib, renderMs,
                                                              (int)since.Elapsed.TotalMilliseconds, pixels));
                }
                catch (Exception e)
                {
                    Debug.LogWarning(Tag + "cameras: frame not encoded: " + e.Message);
                }
            };
            if (!ThreadPool.QueueUserWorkItem(job)) job(null);
        }

        /// <summary>Once a minute while streaming: frames, render cost on Unity's thread, read-back wait, encoding, size,
        /// and the game's mean frame time for frames with and without a camera render.</summary>
        private void Perf(bool streaming)
        {
            float now = Time.realtimeSinceStartup;
            if (now - perfSince < 60) return;
            if (perfFrames > 0)
            lock (perfLock)
            {
                long sent = CameraServer.BytesSent;
                double seconds = now - perfSince;
                Debug.Log(Tag + string.Format(System.Globalization.CultureInfo.InvariantCulture,
                    "cameras perf: {0} frames in {1:F0} s ({2:F1} fps), render {3:F2} ms (max {4:F2}), read-back {5:F1} ms, " +
                    "encode {6:F1} ms, {7:F0} KB per frame, {8:F0} KB/s sent; game frame {9:F2} ms with a render, " +
                    "{10:F2} ms without ({11} / {12} frames)",
                    perfFrames, seconds, perfFrames / seconds, perfRenderMs / perfFrames, perfRenderMax,
                    perfReadbackMs / perfFrames, perfEncodeMs / perfFrames, perfBytes / 1024.0 / perfFrames,
                    (sent - perfBytesSent) / 1024.0 / seconds,
                    perfRenderFrames > 0 ? perfGameRender / perfRenderFrames : 0, perfOtherFrames > 0 ? perfGameOther / perfOtherFrames : 0,
                    perfRenderFrames, perfOtherFrames));
                perfBytesSent = sent;
            }
            perfSince = now;
            perfFrames = perfRenderFrames = perfOtherFrames = 0;
            perfRenderMs = perfRenderMax = perfReadbackMs = perfEncodeMs = perfGameRender = perfGameOther = 0;
            lock (perfLock) perfBytes = 0;
        }
    }
}
