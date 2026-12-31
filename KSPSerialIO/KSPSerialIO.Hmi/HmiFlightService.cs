using KRPC.Service;
using KRPC.Service.Attributes;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// kRPC service for the HMI keyboard in flight (GameScene.Flight). kRPC runs procedures on Unity's main thread.
    /// The held attitude/translation keys go to HmiKeyboard, which KSPSerialIO.AxisInput applies only where the
    /// board's joystick is neutral (kRPC's own Control axes are combined in kRPC's fly-by-wire callback, where the
    /// board's priority cannot be enforced). The throttle keys change FlightInputHandler.state once, exactly like
    /// KSP's Z / X / Shift / Ctrl: kRPC's Control.Throttle would hold the throttle while the client stays connected.
    /// </summary>
    [KRPCService(Name = "KSPHMIFlight", GameScene = GameScene.Flight)]
    public static class HmiFlightService
    {
        /// <summary>The held keys, FlightCtrlState signs (-1..1). Repeat while held: values expire after
        /// HmiKeyboard.Timeout, and a final call with zeros releases them at once.</summary>
        [KRPCProcedure]
        public static void SetAxes(float pitch, float yaw, float roll, float x, float y, float z)
        {
            HmiKeyboard.SetAxes(Time.unscaledTime, pitch, yaw, roll, x, y, z);
        }

        /// <summary>Set the main throttle (0..1) once, like Z (1) and X (0).</summary>
        [KRPCProcedure]
        public static void SetThrottle(float value)
        {
            if (float.IsNaN(value)) return;  // Clamp01 keeps NaN
            FlightInputHandler.state.mainThrottle = Mathf.Clamp01(value);
        }

        /// <summary>The main throttle KSP applies to the active vessel (0..1), after the board, the keyboard and any
        /// autopilot. kRPC's Control.Throttle reads kRPC's own pilot state instead: it stayed 0.0 while a live vessel
        /// flew at full throttle (2026-11-16).</summary>
        [KRPCProcedure]
        public static float Throttle()
        {
            Vessel v = FlightGlobals.ActiveVessel;
            return v != null ? v.ctrlState.mainThrottle : FlightInputHandler.state.mainThrottle;
        }

        /// <summary>The VESSEL panel's side view (format v1): one convex outline per part. Fetch it when
        /// VesselState's revision differs from the shape held. Reads VesselViewCache only.</summary>
        [KRPCProcedure]
        public static string VesselShape()
        {
            return VesselViewCache.Shape;
        }

        /// <summary>Fuel and heat per part (format v1, shape order), refreshed twice a second.</summary>
        [KRPCProcedure]
        public static string VesselState()
        {
            return VesselViewCache.State;
        }

        /// <summary>The VESSEL wireframe (format v1, docs/hmi.rst "VESSEL wireframe"): per part its triangle edges in the
        /// root part's frame (cm), inverse stage, root flag and engine. Rebuilt with the shape (same revision); fetch it
        /// when VesselWireState's revision differs from the one held. Reads VesselViewCache only.</summary>
        [KRPCProcedure]
        public static string VesselWire()
        {
            return VesselViewCache.Wire;
        }

        /// <summary>The wireframe's live state (format v1): per part fuel, heat and PartState, per engine thrust, and the
        /// centre of mass; refreshed twice a second.</summary>
        [KRPCProcedure]
        public static string VesselWireState()
        {
            return VesselViewCache.WireState;
        }

        /// <summary>The VESSEL 3D model's manifest (format v1, docs/hmi.rst "VESSEL 3D model"): every placed mesh of the
        /// wireframe's revision with its transform and materials, by content key. It names the wireframe's revision once the
        /// export (spread over frames) has every mesh and texture; until then it is the previous one. Reads
        /// VesselModelCache only.</summary>
        [KRPCProcedure]
        public static string VesselModel()
        {
            return VesselModelCache.Manifest;
        }

        /// <summary>One mesh of the 3D model by key (format v1); "" for a key the cache does not hold.</summary>
        [KRPCProcedure]
        public static string VesselModelMesh(string key)
        {
            return VesselModelCache.Mesh(key);
        }

        /// <summary>One texture of the 3D model by key (format v1, a base64 BMP of at most 128 px a side); "" for a key the
        /// cache does not hold.</summary>
        [KRPCProcedure]
        public static string VesselModelTexture(string key)
        {
            return VesselModelCache.Texture(key);
        }

        /// <summary>The MechJeb report's revision: it moves when the report text changes (refreshed twice a second).
        /// Reads MechJebCache only.</summary>
        [KRPCProcedure]
        public static uint MechJebRevision()
        {
            return MechJebCache.Revision;
        }

        /// <summary>The MechJeb report (format v1, docs/hmi.rst "MechJeb scene"). Reads MechJebCache only.</summary>
        [KRPCProcedure]
        public static string MechJebReport()
        {
            return MechJebCache.Report;
        }

        /// <summary>Change one MechJeb setting by report key and value (report units): "ok", "unknown key",
        /// "read only", "invalid value" or "unavailable" (no MechJeb or no core on the active vessel).</summary>
        [KRPCProcedure]
        public static string MechJebSet(string key, string value)
        {
            return MechJebBridge.SetValue(key, value);
        }

        /// <summary>Run a MechJeb action (ascent.engage, ascent.disengage, ascent.launch_rendezvous,
        /// ascent.launch_target_plane, ascent.abort_timed_launch, all.disengage): the same replies as MechJebSet.</summary>
        [KRPCProcedure]
        public static string MechJebAction(string action)
        {
            return MechJebBridge.Act(action);
        }

        /// <summary>The numpad scene remote (NumpadRemoteKeys): next-scene (*) presses minus previous-scene (/)
        /// presses. Stream it and step by the change between samples. RemoteKeys() carries it too.</summary>
        [KRPCProcedure]
        public static int SceneSteps()
        {
            return NumpadRemoteKeys.Steps;
        }

        /// <summary>Every numpad remote count (NumpadRemoteKeys), format v1: "v1 steps=N side=N system=N vessel=N"
        /// (* minus /, numpad 8, 9, 0), then skin, skins, map, focus, real and view (NumpadRemoteKeys.Report). Stream it and act on the change of each count between samples.</summary>
        [KRPCProcedure]
        public static string RemoteKeys()
        {
            return NumpadRemoteKeys.Report;
        }

        /// <summary>Where the active vessel comes down (DescentReport, format v1): "v1 none" when its path meets no
        /// ground before the next periapsis or it is on the ground. Rebuilt at most twice a second.</summary>
        [KRPCProcedure]
        public static string Descent()
        {
            return DescentReport.Report();
        }

        /// <summary>One tile of the DESCENT ground map (TerrainTiles, TerrainFormat v1): heights, ground colours and
        /// biomes of `body` sampled from its live terrain. "v1 pending" while it is being sampled (spread over frames;
        /// ask again), "v1 none" without terrain. Tiles are kept in PluginData/TerrainTiles once built.</summary>
        [KRPCProcedure]
        public static string TerrainTile(string body, int level, int x, int y)
        {
            return TerrainTiles.Get(body, level, x, y);
        }

        /// <summary>The active contracts (ContractsReport, format v1, docs/hmi.rst "CONTRACTS scene"): titles, agents,
        /// parameter trees, rewards and deadlines, and the funds, reputation and science. Rebuilt at most once a
        /// second; read only.</summary>
        [KRPCProcedure]
        public static string Contracts()
        {
            return ContractsReport.Report();
        }

        /// <summary>What KSP's map view shows (MapViewReport, format v1, docs/hmi.rst "MAP VIEW scene"): bodies, the
        /// active vessel's patched conics and flight plan in KSP's colours, maneuver nodes, the target, other vessels
        /// and the map camera. Rebuilt at most twice a second; read only.</summary>
        [KRPCProcedure]
        public static string MapView()
        {
            return MapViewReport.Report();
        }

        /// <summary>KSP's map camera alone (format v1, the MapView report's camera line): cheap, for following the
        /// game's camera between MapView reports. Read only.</summary>
        [KRPCProcedure]
        public static string MapCamera()
        {
            return MapViewReport.CameraReport();
        }

        /// <summary>The SCANSAT report's revision: it moves when the report changes, the time aside (rebuilt once a
        /// second). Reads ScansatCache only.</summary>
        [KRPCProcedure]
        public static uint ScansatRevision()
        {
            return ScansatCache.Revision;
        }

        /// <summary>What SCANsat knows of the active vessel's body (ScansatFormat, format v1, docs/hmi.rst "SCANSAT
        /// scene"): coverage per scan type, altimetry legend, resources, the vessel's scanners, anomalies and
        /// waypoints. Reads ScansatCache only; "state=missing" without SCANsat.</summary>
        [KRPCProcedure]
        public static string ScansatReport()
        {
            return ScansatCache.Report;
        }

        /// <summary>What SCANsat knows of one point of the active vessel's body (format v1): scan types, elevation,
        /// slope, biome and the last map's resource, each only where it has been scanned.</summary>
        [KRPCProcedure]
        public static string ScansatSite(double lat, double lon)
        {
            return ScansatBridge.Site(lat, lon);
        }

        /// <summary>A map drawn by SCANsat itself, as in game (format v1): "v1 pending" while it draws (ask again),
        /// "v1 map hash=..." when the PNG is ready for ScansatMapPart, "v1 none reason=..." otherwise.</summary>
        [KRPCProcedure]
        public static string ScansatMap(string request)
        {
            return ScansatBridge.Map(request);
        }

        /// <summary>One chunk of the map PNG with `hash` (GameArtFormat.Part); "" when that map is gone.</summary>
        [KRPCProcedure]
        public static string ScansatMapPart(string hash, int offset)
        {
            return ScansatCache.Part(hash, offset);
        }

        /// <summary>Set or clear SCANsat's landing target ("target.set LAT LON", "target.clear"): "ok", "off"
        /// (HmiScansatTarget is not 1 in config.xml), "unavailable" or "invalid".</summary>
        [KRPCProcedure]
        public static string ScansatAction(string command)
        {
            return ScansatBridge.Act(command);
        }

        /// <summary>Move the main throttle by `delta` (clamped to 0..1), like a frame of held Shift / Ctrl.</summary>
        [KRPCProcedure]
        public static void NudgeThrottle(float delta)
        {
            if (float.IsNaN(delta)) return;
            FlightInputHandler.state.mainThrottle = Mathf.Clamp01(FlightInputHandler.state.mainThrottle + delta);
        }
    }
}
