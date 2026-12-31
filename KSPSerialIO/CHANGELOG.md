# Changelog

* **0.19.43.0**: 20261231
  Review fixes. Axes: after docking (the active vessel absorbed by the other one) or after the active vessel was
  destroyed, the board's and the HMI keyboard's axes stayed disconnected; the hook now follows the vessel by reference,
  since a destroyed Unity object compares equal to null. Loading a flight with the board connected no longer switches
  gear, brakes, lights, abort and groups 1-10 off: only a switch that is ON is applied at start. Linux and macOS: the
  serial reader no longer spins on a tty that hung up. Cameras (TCP 50004): a connection reset before it was accepted no
  longer ends the listener. Hmi: `SetThrottle` / `NudgeThrottle` ignore NaN; terrain tiles and reliefs are written to a
  temporary file first; a SCANsat map being encoded is not drawn a second time.
  Needs a game check: dock with the board connected, and load a landed vessel with its gear down.
* **0.19.42.0**: 20261213
  Linux PC host (the PC moves from Windows 11 + WSL2 to Kubuntu 26.04; KSP runs mostly under Steam Proton, sometimes
  native). Port discovery: under Proton wine may create `HKLM\HARDWARE\DEVICEMAP\SERIALCOMM` without any value, which
  used to mean "no port at all"; an empty key now falls back to `SerialPort.GetPortNames()` (a key with only Bluetooth
  values still does not). A native Linux game (`KSP.x86_64`) also probes `/dev/ttyACM*` and `/dev/ttyUSB*` (the
  UNO R4 is `/dev/ttyACM0`), which an old Mono's `GetPortNames` may miss. The merge is `KSPSerialIO.SerialPortList`
  (plain C#, tested in tools/plugin-shipreport-tests). KSP.log: `KSPSerialIO[LINK] the registry lists no serial
  port; using SerialPort.GetPortNames()` (once). The perf line's memory API (psapi/kernel32) is absent on native
  Linux and macOS: the first failure logs `KSPSerialIO: perf memory: no Windows API on this platform` once and is
  never retried; `ws_mb` then comes from `Process.WorkingSet64`, `private_mb=-1`. KSPSerialIO.Hmi.csproj finds the
  game's assemblies in `KSP_Data/Managed` (native Linux) or the macOS app bundle when `KSP_x64_Data/Managed` is
  missing. Windows behaviour is unchanged.
  Needs a game check on the Linux PC (Proton and native) with the board on /dev/ttyACM0.
* **0.19.41.0**: 20261212
  SCANSAT scene for the HMI (user, 2026-12-11: "a Scansat Screen with all of its features to discover points of
  interest in the map ... the map rendered in the HMI screen, similar to how Scan sat map is displayed in game").
  New `ScansatBridge` (KSPSerialIO.Hmi) reads SCANsat by reflection, so SCANsat stays optional: once a second it
  rebuilds `ScansatCache` with the active body's coverage per scan type, the altimetry legend, resources, the vessel's
  scanners, anomalies and waypoints (`ScansatFormat`, format v1). Maps are drawn by SCANsat itself with its own
  `SCANmap` (as its cockpit-screen maps are), read back in 64-row strips under a frame budget and encoded to PNG on a
  pool thread. New `KSPHMIFlight` procedures: `ScansatRevision`, `ScansatReport`, `ScansatSite(lat, lon)`,
  `ScansatMap(request)`, `ScansatMapPart(hash, offset)` and `ScansatAction(command)`. Without SCANsat the report says
  `state=missing` and the HMI hides the scene. `ScansatAction` ("target.set LAT LON", "target.clear") sets SCANsat's
  landing target only with the new config.xml key `HmiScansatTarget` = 1 (`HmiScansatTarget`, plain C#, tested in
  tools/plugin-shipreport-tests); default 0, the shipped file and a missing key: it answers "off" and SCANsat is not
  touched. HMI side (same branch): the SCANSAT flight scene, between MAP VIEW and GLANCE, in every skin and on the
  touch screen's MAIN SCREEN sheet; kspsim serves synthetic SCANsat data. Needs a game check with SCANsat installed.
* **0.19.40.0**: 20261212
  The editor ship report carries a pre-launch checklist and the facility limits (VAB phase 2, docs/hmi.rst
  "Pre-launch checklist"; user, 2026-12-12: checklist on both screens). `EditorChecks` runs KSP's own Engineer's
  Report tests on the main thread, on every ship event and at most every 2 s otherwise, grouped into seven checks
  (control, crew, power, chute, antenna, staging, fuel); a failing test's level follows KSP's severity (CRITICAL is
  `bad`, WARNING and NOTICE are `warn`). The fuel tests read KSP's static flow graph, rebuilt from the same ship
  first, as the Engineer's Report does. Limits as the Engineer's Report reads them: parts against the VAB/SPH level,
  mass, height and width against the launch pad/runway level, cost against the funds; none in sandbox, no cost in
  science mode. New optional lines `chk=` and `lim=` in format v1 (older readers skip them); no chk= line for an
  empty craft or when the tests throw (logged once). Format tested against hmi-cpp/tests/data/ship_report_checklist.txt
  in tools/plugin-shipreport-tests. Needs a game check. Build fix before any deploy (no version bump: this version
  never built where KSP is installed): `EditorChecks.cs` lacked `using RUI.Algorithms;` for KSP's
  `SCCFlowGraphUCFinder`, so KSPSerialIO.Hmi did not compile (machines without KSP skip that project).
* **0.19.39.0**: 20261211
  Ctrl + numpad 1-8 choose the HMI's skin again (user, 2026-12-11: "Re-enable the key combination of Ctrl + numpad
  (0 to n) to change skins"): 1 Classic, 2 Apollo, 3 Steampunk, 4 KSP1, 5 KSP2, 6 Terminal, 7 8-bit, 8 16-bit. They
  work with the numpad remote off (the default since 0.19.37.0): `NumpadRemoteKeys` now stays enabled, reads only
  those chords while `HmiNumpadRemote` is not 1, and while Ctrl is held counts no other numpad key. Plain numpad 1-5
  still choose a skin only with the remote on. The decision is `HmiNumpadRemote.SkinFor` (plain C#, tested in
  tools/plugin-shipreport-tests). `skin=K` in `KSPHMIFlight.RemoteKeys` now runs 1-8 (format unchanged; an older HMI
  ignores 6-8). KSP 1 binds no numpad digit, so the chord never reaches the game as a key of its own; KSP's default
  THROTTLE_DOWN is Left Ctrl, so Right Ctrl leaves the throttle alone. HMI side (same branch): the HMI window's own
  Ctrl + numpad 1-8 choose the same skins, with `[input] hmi_shortcuts` off and with two displays. Needs a game check.
* **0.19.38.0**: 20261205
  MAP VIEW never depends on opening the game's map view (user, 2026-12-05: approaching the Mun the Pi showed no Mun,
  only icons and a `MUN ·5` pin; Parallax Continued / Kopernicus load a body's scaled colour map only while the game
  shows it, a 4 x 4 placeholder otherwise). `BodyLooks` now decides every capture with `BodyLookRetry` (plain C#,
  tested in tools/plugin-shipreport-tests): a capture whose pixels are flat (a placeholder blitted at full size) is
  neither stored nor saved and is retried with a back-off (5 s doubling to 2 min); an SOI change, a vessel switch or
  entering the map view (`onVesselSOIChanged`, `onVesselChange`, `OnMapEntered`) make retries due at once; and a body
  near the vessel (its body, the target, the moons, the parent) without any look while its colour map is a
  placeholder is loaded through the mod's own on-demand loader by reflection (Parallax
  `ScaledOnDemandComponent.scaledBody.Load()`, Kopernicus `ScaledSpaceOnDemand.LoadTextures()`; one body per 10 s,
  three tries per body), captured in the same frame and left to that loader to unload by its own rules. KSP.log:
  `body look of X: asked <path> for its colour map (try N, M ms)`, `the capture is a placeholder ... not kept`.
  The HMI learns of a new look through `KSPHMIBodies.Revision` as before. HMI side (same branch): a body without a
  colour map is drawn in its game colour lifted to stay visible, in the game's flight view FOLLOW GAME frames the
  active vessel's body and orbit instead of KSP's distant map framing, and cluster pins leave the focused body's
  centre clear (markers over a small focused disc are see-through). Needs a game check.
* **0.19.37.0**: 20261205
  The numpad scene remote is off by default (user, 2026-12-05: the touch screen runs the HMI's scenes and the
  numpad / Ctrl keys interfered with the game). New config.xml key `<int name="HmiNumpadRemote">0</int>` (shipped 0;
  a missing key is 0): only with 1 does `NumpadRemoteKeys` read numpad * / 0-9 Enter in flight; otherwise it
  disables itself before its first Update, never reads a key, logs `numpad remote off` once and
  `KSPHMIFlight.RemoteKeys` reports every count as 0 (format unchanged). The decision is `KSPSerialIO.HmiNumpadRemote`
  (plain C#, tested in tools/plugin-shipreport-tests with the shipped config.xml). The HMI's own Ctrl shortcuts are
  off by default too (`[input] hmi_shortcuts = false` in hmi-cpp/config.toml, always off with two displays).
* **0.19.36.0**: 20261205
  LAUNCH from the HMI's touch screen (user, 2026-12-05: a big LAUNCH! key on the VAB / SPH editor panel does exactly
  what the editor's own Launch button does; the HMI arms it on the first press and sends on the second). New target
  `launch` for the facility command on UDP 50002: `KSPHMI/1 GO <nonce> launch confirm`. `HmiSceneCommand.Plan` gives
  `Launch` only in the VAB / SPH (else `refused not_in_editor`, never from flight); `HmiSceneCommand.LaunchCheck`
  answers `refused empty_craft` (no parts: KSP's root-part mode keeps the button locked), `busy dialog` (a popup is
  open), `busy locked` (the button is not interactable or EDITOR_LAUNCH is locked, e.g. during the launch sequence),
  `refused confirm_required` (no confirm), else `ok`. Then `HmiFacilityCommands` invokes `EditorLogic.launchBtn`'s
  onClick, the scene-wired `EditorLogic.launchVessel()` read from Assembly-CSharp: ship name, the craft's auto-save,
  crew manifest, the stock `PreFlightCheck` (part count / size / mass limits, experimental parts, funds, facility
  operational, no control source, launch site clear with its recover dialog) with its own dialogs on the PC, and the
  editor's launch site (VAB: launch pad, SPH: runway). Still off unless `HmiSceneCommands` is 1 in config.xml.
  Plugin tests (tools/plugin-shipreport-tests/launch_command_v1.txt, shared with kspsim), kspsim (`launch` from
  vab / sph moves the simulated ship to the pad in flight) and docs updated. Needs a game check.
* **0.19.35.0**: 20261205
  MechJeb RENDEZVOUS shows what MechJeb's Rendezvous Autopilot and Rendezvous Planner windows show (user,
  2026-12-05, with an in-game screenshot of both). Report v1 keys (read by the bridge, no MechJeb reference):
  `rendezvous.autowarp` (both windows' Auto-warp is `core.Node.Autowarp`), `rendezvous.phasing_altitude`
  (`MechJebModuleRendezvousGuidance.phasingOrbitAltitude`, metres), `rendezvous.planner_error`, `rendezvous.same_soi`
  and, while the target is in the vessel's SOI, the planner's readouts `rendezvous.target_pe/_ap`, `orbit_pe/_ap`,
  `relative_inclination`, `closest_approach_in`, `closest_approach_separation` (`MechJebRendezvous`: Orbit.PeA/ApA,
  `OrbitExtensions.RelativeInclination`, `NextClosestApproachTime`, `Separation`, as its WindowGUI). Actions
  `rendezvous.align_planes`, `establish_orbit`, `hohmann`, `match_velocities`, `get_closer`, `remove_nodes` call the
  same `OrbitalManeuverCalculator` methods with the same arguments as the window's buttons (read from its IL) and
  refuse with MechJeb's own messages. Fixture, plugin tests, kspsim and docs updated. Needs a game check.
* **0.19.34.0**: 20261205
  Facility commands from the HMI's touch screen (user, 2026-12-05: at the Space Center the touch screen opens the KSC
  buildings like the game's own KSC view; VAB / SPH / Tracking Station / facility dialogs have a SPACE CENTER key).
  New request on the scene context port, UDP 50002: `KSPHMI/1 GO <nonce> <target>[ confirm]`, one reply
  `KSPHMI/1 GO <nonce> <status>[ <reason>]` echoing the nonce (statuses ok, disabled, invalid, refused, busy, unsaved,
  failed; a repeated nonce gets the same reply and never acts twice). Targets: space_center, vab,
  sph, launchpad, runway, tracking_station, mission_control, astronaut_complex, research, administration. Off by
  default: only with `<int name="HmiSceneCommands">1</int>` in PluginData/KSPSerialIO/config.xml (an existing
  config.xml keeps working and stays read-only); the web HMI still forwards it only from a PIN-unlocked session.
  The text and the decision table are `HmiSceneCommand` (KSPSerialIO.dll, no game types, tested in
  tools/plugin-shipreport-tests against hmi-cpp/tests/data/facility_command_v1.txt, which kspsim reads too); the game
  side is `HmiFacilityCommands` in KSPSerialIO.Hmi.dll (built against the install's Assembly-CSharp), which mirrors
  the stock clicks read from Assembly-CSharp: buildings through `SpaceCenterBuilding.OnLeftClick()` (VAB / SPH /
  Tracking Station save `persistent` and load their scene, launch pad / runway open the vessel selection dialog,
  the four dialogs open; damaged or locked buildings get the stock repair menu / popup), refused while
  `KSC_FACILITIES` is locked or a popup is open; back from a facility dialog or the launch dialog through the
  despawn event the Space Center's Escape key fires; back from the editor through its own exit button (save, KSC),
  refused as `unsaved` while the craft has changes since its last save (EditorLogic's undo level, read by
  reflection; unreadable = unsaved) unless the HMI confirms with a second press, and then KSP's own exit dialog asks
  on the PC; back from the Tracking Station through its leave button. Only from SPACECENTER, EDITOR and TRACKSTATION,
  never in flight. KSP.log: `KSPSerialIO[HMI] facility command <target> from <peer> in <scene>: <status>`.
* **0.19.33.0**: 20261205
  CAMERAS: straight seam across the planet (user, 2026-12-05: in daylight over Kerbin, clouds and atmospheric tint
  on one side, plain olive planet on the other; the seam moved with the flight camera). Scatterer's scaled-mode
  atmosphere (`ScaledDepthBufferScatteringContainer`, shared `SkyNode.scaledDepthBufferScatteringMaterial`) is a
  screen-space pass whose `_CameraToWorld`, `currentVP` and `_scaledAtmosphereScreenBounds` scatterer sets from the
  game's Camera ScaledSpace; our ScaledSpace copy drew it with those. New `CameraSeamFix` (reflection, no mod
  reference): `follow` recomputes the three values for the copy around its render (scatterer's own
  `UpdateScreenBounds`) and restores the saved ones; `exclude` switches the pass off for the copy only (fallback, or
  forced); `off`. Config `CameraCloudSeamFix` in the Hmi PluginData config.xml; KSP.log `cameras: cloud seam fix:
  follow|exclude|off (reason)` once. Needs a game check in scaled mode (above ~160 km over Kerbin, daylight).
  Editor SAS / RCS over three pages (style review S-030; the HMI merged KSP's CREW and CARGO editor screens into one
  CREW & CARGO page in batch 3). In the VAB a board or HMI press now steps BUILD -> ACTIONS -> CREW (& CARGO) and
  back, never CREW <-> CARGO: the merged page opens KSP's CREW screen, and from either CREW or CARGO SAS goes to
  BUILD and RCS to ACTIONS. The step is `EditorPages.Step` (ShipReportFormat.cs, no game types, tested in
  tools/plugin-shipreport-tests); kspsim mirrors it (`editor_step`). The ship report is unchanged (`editor=crew` or
  `editor=cargo`, seats and inventories on every screen).
* **0.19.32.0**: 20261204
  Game freezes and CAMERAS frame rate (user, 2026-12-04: "the game FREEZES a few seconds when I activate action group
  1 and when the first stage separates"; KSP.log `vessel view rev 3..8` at 4.2-6.5 s each, three per change; CAMERAS
  "asked 8, ~6 fps", HMI showing 640x360). VESSEL: Unity's thread only reads now, in a gather spread over frames (3 ms
  each, between parts; mesh arrays cached per Unity mesh); `VesselViewBuild` transforms, filters, builds the outline
  hulls and the wireframe text on a pool thread and Unity's thread publishes. The 1 s / 4 s re-measures compare a
  `VesselSignature` (renderers, meshes, poses of renderers, skinned bones and engines within 2 cm) first and skip the
  rebuild when nothing moved. `VesselWireFormat`: same text, ~30x faster (single pass per part, flat arrays, a
  multiplicative-hash map instead of `Dictionary<long, int>`, whose XOR hash collided on edge keys): a 42-part,
  684 k-triangle test vessel 5.2 s -> 0.18 s under .NET 8. The log line splits Unity-thread and pool-thread time.
  CAMERAS: pipelined, up to 3 frames in flight in a ring of targets (0.19.30.0 waited for each read-back); a client
  keeps the newest finished frame; pooled buffers; managed zlib encoder (dynamic Huffman, pixel-aligned LZ77,
  parallel strips joined by sync flushes) instead of Mono's DeflateStream, which ignored the fastest level (21-44 ms
  live; 5.4 ms / 3 ms in 4 strips for 960 x 540 under .NET 8, same size); load rule retuned (budget 200 ms of
  overhead a second, 640-px fallback only above 35 ms per render, back under 25 ms: the old 14 ms limit tripped on
  every normal 960 x 540 render). The HMI SIZE row shows `640x360 OF 960x540` while the fallback is on. Camera server
  threads log through KSPLogQueue. VesselModelExport untouched (its trigger now follows the published revision).
* **0.19.31.0**: 20261204
  VESSEL 3D model: holes and crumpled engines (user, 2026-12-04). The vessel budget (60 000 triangles) was one
  per-mesh cap for every placed mesh (~520 on the 207-instance Orion: a 5 m tank, the pod and each engine bell got
  what a bolt got) and vertex clustering left cracks. Now `VesselModelFormat.Allocate` shares the budget by visual
  importance: each distinct mesh is measured once on the pool thread (`MeshSimplifier` error curve, kept across
  exports), one common error in metres is chosen so the placed total fits (curved bells and nozzles get more, flat
  tank walls fewer), meshes under 0.6 % of the vessel's size are dropped, the previous error is kept on staging so
  decimated meshes are reused. `MeshSimplifier` (new `VesselModelSimplify.cs`) is a quadric error edge collapse
  that keeps closed surfaces closed, borders, hard edges and UV seams (each side keeps its own UV); clustering is
  only the last resort. KSP.log gets `vessel model budgets` lines (error, placed total, per mesh original->kept/
  budget, instances, size, method). Checked offline on the Orion rebuilt from its original .mu meshes; needs a
  live export with this plugin.
* **0.19.30.0**: 20261204
  CAMERAS: sky, size and load (user, 2026-12-04, live with 0.19.26.0: "sky black, ground black, only a bluish
  horizon band that moves with the flight camera"; "raise the resolution"; game frame +10-17 ms per render). The
  matrix / position fixes of 0.19.28.0 address the moving band. Scatterer, EVE and TUFX render only for the game's own
  cameras (scatterer's sky checks `Camera.current` against its near camera), so the copies now get a plain
  atmospheric sky over the galaxy layer (GL quads, colour from the body's `AtmosphereFromGround.waveLength`, faded by
  daylight and altitude). New one-off log line `cameras: layers alone; ...`: coverage and mean colour of each copied
  layer rendered alone and the components / command buffers on the game's cameras, to explain the black ground
  (Parallax terrain) in the next session. Load control: the render rate is capped from the measured game-frame
  overhead (80 ms a second), and the picture falls back to 640 px wide while that overhead passes 14 ms or the link
  backs up. The HMI asks for 960 x 540 by default (`[cameras]`). Read-back stays async, encoding on a pool thread.
* **0.19.28.0**: 20261204
  CAMERAS fixes from the first live session (user, 2026-12-04; docs/plugin.rst "Camera channel"). "CAMERAS
  disconnects every few seconds": the Pi and the Mac HMI both connected and 0.19.26.0 kept one client, so they
  replaced each other every 3 s; `CameraServer` now serves up to 4 clients, each with its own request and frame
  slot (same camera and size share frames), and refuses a fifth with a status line (the HMI backs off). "The
  background is the in-flight camera's": the copies now reset the view / projection matrices `CopyFrom` copied
  (scatterer / Deferred custom matrices kept them looking where the flight camera looks), the target is cleared to
  black first, the galaxy copy sits where the real galaxy camera is and the scaled-space / EVE copies at
  `ScaledSpace.LocalToScaledSpace` of the part camera; the flight cameras are found disabled ones too ("Camera 00
  missing" in IVA). Cost (+9 to +17 ms per rendered game frame, render 2.6 ms CPU): shadow maps off for the camera
  renders (`QualitySettings.shadowDistance` 0, restored), MSAA off, the asked cameras take turns within 15 renders a
  second. "Blue / black picture": read-back now in the target's own layout with an explicit BGRA / RGBA swap, the
  setup line logs the target's graphics format, colour space and Camera 00's path / HDR, the perf line the last
  frame's mean colour; the fixture carries a colour bar that the plugin encodes and the HMI decodes colour by colour.
  The copies never touch Camera.main, the MainCamera tag, FlightCamera, InternalCamera or input, stay disabled and
  are destroyed with the scene (the lost part menus come from ProbeControlRoom's DelayedIVACameraSwitch exception).
* **0.19.27.0**: 20261204
  MAP VIEW globe "cut into sections" since the clouds (user, 2026-12-04; Pi at 894 km: horizontal bands with hard
  seams in surface and clouds, 20 fps). Root cause in `BodyLooks`' strip readback, not in the HMI: on D3D
  (`SystemInfo.graphicsUVStartsAtTop`) `ReadPixels`' rect y counts render-texture rows from the top, so strip `Row`
  holds texture rows `H - Row - n .. H - Row`; they were stored as `Row .. Row + n`, which placed every strip of a map
  read in several strips (the strip height adapts to the 3 ms budget) in reverse order. Maps read in one strip were
  right, which is why it showed only on large ones: Kerbin's 2048 x 1024 colour map, Mun / Minmus and both cloud
  layers. Proven offline on the live dump: reordering the strips makes the captured cumulonimbus continuous and it
  matches the source DDS (correlation 0.91, 0.29 flipped). The fixed captures replace the banded ones by hash at the
  next session. HMI in the same change: cloud textures halved to at most 1024 x 512 and the layers that turn
  together merged into one tinted texture (one blended shell instead of two 2048 x 1024 ones; the Pi's frame went
  from about 8 to 27 ms with the clouds). `KSPSerialIO.dll` only changes version.
* **0.19.26.0**: 20261204
  CAMERAS: the vessel's cameras on the Pi (user, 2026-12-04: a CAMERAS flight scene after INSTRUMENTS; docs/hmi.rst
  "CAMERAS scene", docs/plugin.rst "Camera channel"). New `CameraStreamer` (flight) + `CameraServer` (TCP 50004, its
  own channel, not kRPC): lists the active vessel's cameras (RasterPropMonitor `JSIExternalCameraSelector`,
  HullcamVDS `MuMechModuleHullCamera*`, docking ports, claws; by reflection, no dependency) and, only while the HMI asks
  (`v1 want id=... fps w h z`), renders that one camera with copies of KSP's flight cameras (RPM's FlyingCamera recipe)
  into a RenderTexture at the asked size and rate (clamped to 1-15 fps, 64x36-960x540), reads it back with
  AsyncGPUReadback and sends RGB565 + zlib from a pool thread; one frame in flight, never a queue. `v1 stop` or a lost
  client releases everything. Once a minute while streaming: `cameras perf: ... render X ms ..., game frame A ms with a
  render, B ms without`. kRPC's DockingCamera service was not usable: it wraps only the DockingCamKURS (OLDD) mod,
  not installed. Format v1 `CameraFormat` (plain C#), shared fixture `hmi-cpp/tests/data/camera_stream_v1.txt` (plugin
  tests, HMI parser, kspsim's camera server). `KSPSerialIO.dll` only changes version. No serial packet or firmware
  change. Game-side cost still to be read from the perf line in a game session.
* **0.19.24.0**: 20261204
  MAP VIEW draws the game's EVE clouds (user, 2026-12-04: "the planet shows no clouds, while the game renders them";
  docs/hmi.rst "MAP VIEW scene", docs/plugin.rst). New `BodyClouds` (flight and Tracking Station) finds
  EnvironmentalVisualEnhancements' cloud layers by reflection (`Atmosphere.CloudsObject` with a `layer2D` shell, no
  reference to EVE: without it there are none) and `BodyLooks` captures each layer's `_MainTex` like the colour maps
  (GPU blit, strips at most about 3 ms a frame, PNG on a pool thread, PluginData/BodyLooks) as the RGBA detail look
  `BODY#clouds:LAYER` (alpha the cover, rows in EVE's texture v order; EVE alpha maps become white with the masked
  channel as alpha). New `KSPHMIBodies.Clouds` (format v1, `CloudFormat`, shared fixture
  `hmi-cpp/tests/data/body_clouds_v1.txt`, synthetic): per layer its altitude, `_Color`, the geographic-to-texture
  frame at UT from EVE's own `CloudsPQS.GetMainRotationAtUT` and its turn (axis, rate) over the body, so the HMI
  propagates EVE's independent cloud rotation. Older HMIs never ask for either. HMI in the same change:
  `CloudPoller`, cloud textures through `BodyDetailPoller` (alpha kept, disk cache), translucent shells drawn over
  the surface (mesh in the layer's texture frame inside the sphere cache, or composited per ray), lit by the Sun
  (dark at night); an older plugin or no EVE: no clouds. Clouds are never baked into the colour map. Test:
  `map_view_draws_the_games_cloud_layers_lit_by_the_sun` (synthetic layer). `KSPSerialIO.dll` only changes version.
  No serial packet or firmware change.
* **0.19.23.0**: 20261204
  The game's own icons for the HMI's KSP1 Stock skin, and the map's launch sites (user, 2026-12-04: "with the KSP1
  Stock skin the HMI must use the same icons as the original game"; "in MAP VIEW the launch site icons are not
  drawn"; docs/hmi.rst "The game's own icons", docs/plugin.rst). New `GameArt` (flight, Tracking Station) finds the
  icon textures through the live objects: `MapView.UINodePrefab`'s `MapNode.iconSprites` (the `OrbitIcons` sheet;
  which icon each vessel type / marker uses from the game's own `MapNode.GetIconIndex`, KSP 1.12's table read from
  the IL as fallback), FinePrint `ContractDefs.sprites` (waypoint icons) and the `NavBall` vector transforms,
  `NavBallBurnVector.vectorProgr` and `NavBallCursor` (the `navBall_vectors` sheet, the level indicator); copies
  each texture with one GPU blit and reads back the part its icons use in strips over frames; saves PNG atlases and
  their description in PluginData/GameArt. `KSPHMIBodies.GameArt` / `GameArtPart` serve them (format v1,
  `GameArtFormat`; shared fixture `game_art_v1.txt` with synthetic atlases from `tools/gameart/synthetic_atlas.py`).
  The game's art never enters the repository and only travels to the user's own HMI. `MapViewReport` adds `site`
  lines: every `FinePrint.WaypointManager` waypoint (launch sites, runway and KSC are waypoints `launchsite` /
  `runway` / `ksc` in KSP; contract and custom waypoints with icon and colour), shown as KSP decides (visible,
  `SiteNode.showNode`, site filter bit). HMI in the same change: `GameArtPoller` (disk cache
  `~/.cache/ksphmi/gameart`, keyed by hash: fetched once per install), `GameIcons`; ksp1 draws the game's icons in
  MAP VIEW, ORBIT and the NavBall, other skins (and ksp1 with an older plugin) keep the drawn ones; MAP VIEW draws the
  sites in every skin. `tools/managed-inspect/il` prints branch and switch targets with IL_ALL=1. `KSPSerialIO.dll`
  only changes version. No serial packet or firmware change.
* **0.19.22.0**: 20261204
  MAP VIEW Kerbin aligned with the game, and the game's normal map (user, 2026-12-04, plugin 0.19.21.0 + HMI d887948:
  "the planet is still a texture, not a 3D body"; "the ship on the KSC pad is over the sea"; docs/hmi.rst "MAP VIEW
  scene", docs/plugin.rst). Root cause: no geometry error (the vessel's position against the report's lon0 / lon90
  gives lat -0.097, lon -74.55, as kRPC; u0 0.25 / u90 1 is KSP's `u = 1 - (lon - 90) / 360`). Kerbin never had a
  colour map: Parallax Continued's `Custom/ParallaxScaled` samples `_ColorMap` and keeps `_MainTex` a 4 x 4 white
  placeholder for ever, and `BodyLooks` took `_MainTex` first, saw a placeholder and gave up, so the Pi wrapped the
  stock illustration (invented continents) round the sphere. Now `BodyLookFormat.ChooseColour` prefers `_ColorMap`
  and skips placeholders to the next property; `swirl` / `control` textures are no colour map (Jool's
  `_SwirlRotationControlTexture` was read as rainbow stripes). New: the scaled normal map (`_BumpMap`, Parallax
  `UnpackScaleNormal` with `_PlanetBumpScale`) is captured like the colour map (linear blit, strips over frames, at
  most 1024 x 512) and served as the detail look `BODY#normal` (`KSPHMIBodies.Details/DetailPart`): geographic normals
  (R east, G north, B up) from the mesh's measured tangent / binormal (`BodyLookFormat.GeographicNormals`). Older HMIs
  never ask for it. HMI in the same change: without a game colour map the map is coloured from the relief (real
  coastlines, sea by depth, land by height, polar ice) instead of the illustration; the normal look lights the
  surface per texel (shade texture at its size over the mesh, per pixel when ray-cast), the relief stays for the
  outline. Tests: landmark under the vessel after the body turned, relief coastline, normal-map lighting (synthetic).
  Clouds: KSP's map view shows the EVE `layer2D` cloud layers, not captured yet. `KSPSerialIO.dll` only changes
  version. No serial packet or firmware change.
* **0.19.21.0**: 20261204
  MAP VIEW bodies with real relief and orientation checked against the game (user, 2026-12-04: "bodies must be real
  3D bodies, Minmus' surface is not flat"; "if I look at Mexico I must see Mexico"; docs/hmi.rst "MAP VIEW scene",
  docs/plugin.rst). New `BodyReliefs` (flight): `KSPHMIBodies.Relief(name)` answers a 512 x 256 global height map
  (`v1 relief name W H sig ocean base64`, int16 metres) sampled from the live PQS (`GetSurfaceHeight`, Kopernicus
  and Parallax terrain included) at most 3 ms a frame, after the DESCENT tiles, saved in PluginData/BodyReliefs;
  `v1 pending` meanwhile, `v1 none` without terrain. Shared fixture `hmi-cpp/tests/data/body_relief_v1.txt`
  (synthetic). `MapViewReport` logs each body's texture u at longitude 0 / 90 and v at the north pole once. HMI in the
  same change: `BodyReliefPoller` (disk cache `~/.cache/ksphmi/looks/<name>-relief.txt`), meshes raised by the
  heights at true scale, light per texel from the terrain's normals (a shade texture multiplied over the map, redrawn
  when the Sun moves a quarter degree over the body; per pixel when ray-cast), no rim over a relief. The orientation
  was checked live (two dumps 9.8 s apart orbiting Minmus against kRPC's latitude / longitude): axes, the body's
  turning and the propagated orbit agree to 0.01 degrees; the test keeps those dumps. Not yet tried in the game.
  `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.20.0**: 20261204
  Body looks like KSP's map view (user, 2026-12-04: "in MAP VIEW Kerbin looks horrible; in the game it looks
  perfect"; Pi screenshot: a blurry Kerbin smeared into horizontal bands; docs/hmi.rst "The game's own looks", "MAP
  VIEW scene", docs/plugin.rst). Root cause: the game had no look of Kerbin at all (Parallax Continued loads a scaled
  colour map only while the body is in view, a 4 x 4 placeholder otherwise, and `BodyLooks` skipped it silently every
  two minutes), so the Pi wrapped the stock illustration round the sphere; its foreshortened limb, stretched over a
  hemisphere and mirrored, made the bands; and the real looks were only 256 x 128. `BodyLooks` now watches every body
  once a second and captures a colour map as soon as it is loaded: one GPU blit to up to 2048 x 1024, read back in
  strips over frames (at most about 3 ms a frame), then on a pool thread a 512 x 256 v1 look and a PNG detail look
  (`BodyLookFormat`, RGBA when the alpha channel is the oceans' gloss mask), both saved in PluginData/BodyLooks.
  Placeholders and materials without a colour map are logged once (with the shader's texture properties); a
  material without `_MainTex` / `_ColorMap` falls back to its largest wide non-normal/height/detail texture (Jool's
  `Terrain/Gas Giant` had none of the two: the next session's log tells which property it uses). New
  `KSPHMIBodies.Details()` (`v2 name=WxH:hash:bytes ...`) and `DetailPart(name, hash, offset)` (`v2 hash total
  offset base64`, 192 KiB a part). Shared fixture `hmi-cpp/tests/data/body_look_detail_v2.txt` (synthetic). HMI in
  the same change: MAP VIEW asks for the detail look of the bodies it draws large (`BodyDetailPoller`, one part per
  poll, cached in `~/.cache/ksphmi/looks/<name>-<hash>.png`, zlib-decoded; at most two held), textures the sphere
  with it, adds a soft sun glint on water (per vertex through a gloss texture on the mesh, per pixel when ray-cast),
  uses finer meshes for large spheres, takes KSP's texture layout as the default (u 0.25 at longitude 0, 1.0 at 90
  east) and wraps the stock illustration from the disc's inner 63 degrees. Not yet tried in the game: a body gets
  its look the first time the game shows it (its map view). `KSPSerialIO.dll` only changes version. No serial
  packet or firmware change.
* **0.19.19.0**: 20261204
  VESSEL view artifacts on a live vessel (user, 2026-12-04, plugin 0.19.16.0: a Rodan pod with chutes on a Bagorah
  tank; docs/hmi.rst "VESSEL 3D model", "VESSEL wireframe"). Plugin: a renderer whose materials all use a depth mask
  shader (`DepthMask` of KSPCommunityPartModules' `ModuleDepthMask` on the pod's parachute doors and Tundra engine
  bells, ReStock's `Depth Mask`; `VesselViewFormat.IsMaskShader`) is skipped like an effect in the wireframe and the
  3D model: it draws nothing in the game, but with no `_MainTex` or `_Color` it was exported as a flat white patch
  over the pod. A material without `_Color` takes `_TintColor`. The wireframe's edge decimation ranks edges by angle
  times length (log scale) instead of angle alone: a Wolfhound's bolts and brackets took its whole edge budget and
  the WIRE view showed its bell as a lone ellipse. HMI (Pi only): the 3D model's painter's sort orders triangles by
  their nearest corner (then their centre) instead of their centre; a tank's 3 m wall triangles were drawn under its
  own interior seen through the open top (a dark band with orange triangles below the decoupler). `--vessel-spin
  DEG` holds the VESSEL drawing at one angle for offline renders. The white patch needs this plugin and a new
  export; the other two need only the HMI. `KSPSerialIO.dll` only changes version. No serial packet or firmware
  change.
* **0.19.18.0**: 20261204
  MAP VIEW colours and orbit lines like KSP's map (user, 2026-12-04, Pi screenshots: every body but Kerbin a grey dot,
  grey orbit lines, the outer planets' orbits crossing the view as long straight lines when zoomed on Kerbin; docs/hmi.rst
  "MAP VIEW scene"). `KSPHMIFlight.MapView` body lines: `color` is now the body's `OrbitRendererBase.nodeColor`
  (`OrbitRenderer.Start` sets it from `PSystemManager.OrbitRendererDataCache`; `OrbitDriver.orbitColor`, sent until
  now, is always grey), and bodies and vessels send `fade=LOWER,UPPER` (the renderer's `lowerCamVsSmaRatio` /
  `upperCamVsSmaRatio`) when they differ from KSP's 0.03 / 25. The HMI draws an orbit line only while camera distance
  / |sma| lies between them (`OrbitRendererBase.SplineOpacityUpdate` / `getCamVsSmaRatio`, read from the IL). HMI-only
  in the same change: icons behind a body (vessels, Ap/Pe, impact, nodes, bodies) are faded to 50 % instead of hidden
  (`MapNode.NodeUpdate`, `GameSettings.MAPNODE_BEHINDBODY_OPACITY`: the "no vessel on the pad" report: KSP's map
  framing looked at the pad through Kerbin), the overlay line gets a backing, and MAP VIEW draws every tick (30 fps,
  was 20). Not yet tried in the game. `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.17.0**: 20261204
  VESSEL view (user, 2026-12-04; docs/hmi.rst "VESSEL panel", "VESSEL 3D model", key table). The STAGE colour mode is
  gone from every skin (scene and INSTRUMENTS panel): the modes are REAL, WIRE, FUEL, HEAT, STATE (Ctrl+0 / numpad 0,
  the buttons, `--vessel-mode`; an old `--vessel-mode stage` logs a warning and starts on REAL). The wireframe format
  keeps each part's inverse stage and the stage count (`p=stage,root`, `stages=`) for format stability; they existed
  only for those colours and are now parsed and unused. The 3D switch (solid model or wireframe) gets a key on the
  game PC: `NumpadRemoteKeys` counts numpad Enter (`view=N` in `KSPHMIFlight.RemoteKeys`; KSP 1 binds nothing to
  `KeypadEnter`, checked in the install's `settings.cfg`, where numpad "." turns out to be KSP's NAVBALL_TOGGLE: numpad "." no longer jumps to REAL and `real=` stays 0;
  user, 2026-12-04), and
  the HMI applies it like Ctrl+7 outside MAP VIEW with a `numpad remote: VESSEL 3D switch xN` line. The switch now
  affects FUEL / HEAT / STATE only: REAL is always the 3D model and WIRE always lines, so there it is ignored (logged)
  and the VESSEL scene's 3D lamp stays dark; in a data mode the lamp is lit for 3D and dark for the wireframe, and the
  drawing's corner tag says `3D` / `WIRE`. Nothing new is persisted. `KSPSerialIO.dll` only changes version. No
  serial packet or firmware change.
* **0.19.16.0**: 20261204
  MAP VIEW on the pad and in low flight (user, 2026-12-04, just launched: "looks weird", black space, a V of two
  straight lines, no Kerbin; docs/hmi.rst "MAP VIEW scene"). `KSPHMIFlight.MapView` / `MapCamera` outside the map
  (`map=0`) now send `framing=map` and the pose KSP's map view opens with instead of the flight camera's (79 m
  behind the rocket): the heading, pitch, distance and focus `MapView` saved when the map was left (private
  `camHdg` / `camPitch` / `camDistance` / `camFocusTarget`, restored by `enterMapView`; read by reflection) put
  through `PlanetariumCamera.LateUpdate`'s rotation (`AngleAxis(camHdg + Planetarium.InverseRotAngle, up) *
  AngleAxis(camPitch, right)`, eye at `back * distance`; read from the IL with `tools/managed-inspect` il
  `IL_ALL=1`). Patch lines keep `MapView.PatchColors` (the renderer's `patchColor` read half as bright, 004346 for
  00858b, in the flight view), and a landed, splashed or pre-launch vessel sends no patches (KSP's map draws no
  orbit for it). The HMI (Pi-only parts need no plugin): Kerbin is always drawn (ray-cast per pixel when the eye is
  within two radii), a sub-orbital arc ends at the surface with an IMPACT ring, points inside a body are hidden,
  no orbit line on the ground, vessels counted by KSP's filter. Not yet tried in the game. `KSPSerialIO.dll` only
  changes version. No serial packet or firmware change.
* **0.19.15.0**: 20261204
  VESSEL 3D model fixes (docs/hmi.rst, "VESSEL 3D model"; user, 2026-12-04: black patches on a 78-part "Payload
  Lander", a 47.5 ms frame in the game). Root cause of the patches, found in the live model: decimation by vertex
  clustering kept the first vertex's UV for every vertex it merged, so on a decimated tank (the vessel's cap was about
  160 triangles per mesh) most triangles stretched across the whole texture atlas and showed its black gaps (a 21 m
  core tank had 52 vertices with UVs from its seams). `VesselModelFormat.Decimate` now merges vertices only inside
  the same 1/8 UV square (`UvCells`), so seams and atlas islands stay apart; each merged vertex keeps the cell's
  position (no cracks) and the UV and normal of its member nearest to it; degenerate triangles are judged by
  position. The hitch: decimating and encoding a big mesh took tens of ms on Unity's thread (60 800 triangles: 36 ms
  in .NET 8). `VesselModelExport` now only copies mesh arrays and reads textures back on Unity's thread; decimation,
  text encoding and hashing run on a pool thread (`ModelJob`, no Unity objects), and a step is not started when the
  slowest of its kind would push the frame past the 4 ms budget. The finish line adds the slowest steps
  (`slowest steps: mesh read X ms NAME (N verts), texture read-back Y ms NAME (WxH), finish Z ms; pool thread W ms`).
  Format v1 unchanged (meshes get new keys once). `NumpadRemoteKeys` counts numpad "." (`real=N` in
  `KSPHMIFlight.RemoteKeys`): the HMI's VESSEL drawing jumps to its new REAL mode and back (user, 2026-12-04: modes
  REAL / WIRE / FUEL / HEAT / STAGE / STATE, REAL first). `KSPSerialIO.dll` only changes version. No serial packet or
  firmware change. Not yet tried in the game.
* **0.19.14.0**: 20261204
  MAP VIEW on the Pi (docs/hmi.rst, "MAP VIEW scene"; user, 2026-12-04: "a scene that can rotate and shows exactly
  what the game's map view shows"): new procedures `KSPHMIFlight.MapView` and `MapCamera` (format v1,
  `MapViewFormat`, plain C#; `MapViewReport` fills it on Unity's thread inside the call, at most twice a second, at
  most 40 vessels and two body texture mappings per build). The report holds every body (radius, mu, SOI,
  atmosphere, orbit colour and draw flag, spin, the surface directions of longitude 0 / 90 and the colour map's
  texture u there from the scaled-space mesh, elements and orbit plane), the vessels (KSP's map filter, type,
  situation, orbit colour and draw mode, landed ones as a surface position), the active vessel's patches from its
  `PatchedConicSolver` and each maneuver node's flight plan (elements, start / end UT and transitions, closest
  approach, the renderer's colour and dotted material), the nodes, the target, `MapView.PatchColors` /
  `TargetPatchColors`, warp, pause and `PlanetariumCamera` (focus, distance, heading, pitch, field of view, eye,
  forward, up), every vector in KSP's inertial frame (`Planetarium.Zup.LocalToWorld(world.xzy)`). The first
  orbit of a session logs a frame check (`map view frame check: |kspPos - planePos| = N m`), and every 120 builds
  `map view perf: ...`. `NumpadRemoteKeys` adds numpad 6 / 7 (`map=` / `focus=`, FOLLOW GAME / FREE and focus).
  Shared fixture `hmi-cpp/tests/data/map_view_v1.txt` (a synthetic Kerbin-Mun transfer with a maneuver node). Read
  only. Not yet tried in the game. `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.13.0**: 20261204
  VESSEL 3D model (docs/hmi.rst, "VESSEL 3D model"; user, 2026-12-04: show the real vessel in 3D, rendered by the
  HMI): new procedures `KSPHMIFlight.VesselModel` (manifest), `VesselModelMesh(key)` and `VesselModelTexture(key)`
  (format v1, `VesselModelFormat`, plain C#). On every revision the wireframe publishes, `VesselModelExport` exports
  the renderers the wireframe kept, as they are in flight (placed in the root part's frame, current variant and
  switches, scale, animation pose, skinned meshes baked, procedural meshes by content): per distinct mesh its
  vertices, normals, UVs and submesh triangles, decimated by vertex clustering to 6 000 triangles per mesh and 60 000
  per vessel, keyed by FNV-1a 64 of its text; per material its main texture, scaled to at most 128 px by a GPU blit
  and read back (`ReadPixels`), sent as a base64 24-bit BMP keyed by its hash, plus `_Color`. The work is spread over
  frames (4 ms per frame on Unity's thread, logged as `vessel model rev N: ... frames, busiest X ms`); meshes and
  textures already exported are reused, so staging costs only the manifest. The manifest names the wireframe's
  revision once every key is in `VesselModelCache` (48 MB store, emptied when full). Fixtures
  `hmi-cpp/tests/data/vessel_model_v1.txt` (the synthetic wireframe rocket, written by the plugin tests) and
  `vessel_model_kerbal_x_v1.txt` (synthetic solids fitted to the Kerbal X wireframe by `tools/vessel_model_fixture.py`;
  the Pi's `--demo` model and kspsim's). Not yet tried in the game. `KSPSerialIO.dll` only changes version. No serial
  packet or firmware change.
* **0.19.12.0**: 20261204
  DESCENT ground map from the game's own terrain (docs/hmi.rst, "DESCENT view"; user, 2026-12-04: "a real landing
  map"). New procedure `KSPHMIFlight.TerrainTile(body, level, x, y)` (format v1, `TerrainTiles` + plain
  `TerrainFormat`): 64 x 64 cells of heights, ground colours and biomes sampled from the body's live PQS
  (`GetSurfaceHeight`, the PQS mods' `OnVertexBuild` colour pass, `ScienceUtil` biomes), so stock, Kopernicus and
  Parallax terrain all work. A tile not built yet is queued ("v1 pending") and sampled on Unity's main thread at
  most 3 ms per frame; each finished tile is logged with its cost and saved under
  `GameData/KSPSerialIO/PluginData/TerrainTiles/BODY-SIG/` (SIG hashes the radius and PQS mods). The Descent report
  (format v1 kept: readers ignore unknown words) gains `slope=` (degrees at a land site), `depth=` (sea depth at a
  splashdown), `terrain=SIG` and `sites=` (launch sites, the Space Center as KSC, visible contract waypoints).
  Shared fixtures `hmi-cpp/tests/data/terrain_tile_v1.txt` and `descent_report_v1.txt` (synthetic). `BodyLooks`
  also reads `_ColorMap`: Parallax Continued's scaled shader keeps the colour map there for every stock body, so
  Kerbin never had a look. The SPLASHDOWN-with-"Grasslands" report on Kerbin (1.33 N 60.57 E) was right about the
  water (79 m deep) and only KSP's coarse biome map says land; the Pi now labels it "WATER, Grasslands biome".
  Not yet tried in the game: tile cost per cell and the PQS colour pass on every mod need a session.
  `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.11.0**: 20261204
  Contract popups and finished contracts (docs/hmi.rst, "CONTRACTS scene"; user, 2026-12-04): `KSPHMIFlight.Contracts`
  now also lists the contracts finished since the player was last at the Space Center, as KSP's own list does
  (`ContractSystem.ContractsFinished` plus just-finished ones still in `Contracts`, `DateFinished` at or after
  `ContractsSpaceCenterClock.Since`: the UT when the Space Center scene loaded or was left; before any visit this
  session, the UT of the first scene loaded with a game; NaN at the main menu). Contract lines gain `id=` (ContractID),
  `state=active|completed|failed|cancelled|expired|...` and `finished=UT` (format v1 kept: readers ignore unknown
  words, a line without `state=` is active). The shared fixture gains a completed and a failed contract. The Pi
  polls the report in every flight scene and announces changes in a popup (contract completed / failed with rewards
  or penalties, requirement met); finished cards are marked COMPLETED / FAILED. Not yet tried in the game.
  `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.10.0**: 20261204
  VESSEL wireframe (docs/hmi.rst, "VESSEL wireframe"; user, 2026-12-04: the HMI's vessel drawing must look like
  the mod Vessel Viewer): new procedures `KSPHMIFlight.VesselWire` and `VesselWireState` (format v1,
  `VesselWireFormat`, plain C#). `VesselViewReport` measures, with the side view's triggers, revision and 1 s / 4 s
  settle re-measures, every enabled mesh's triangle edges in the root part's frame (`SkinnedMeshRenderer` through
  `BakeMesh` with an unscaled TRS; unreadable meshes as their bounding box; effect renderers, the TransparentFX layer,
  launch clamps and meshes outside the colliders skipped), welded on a centimetre grid, deduplicated and decimated
  sharpest-first to 900 edges per part and 16 000 per vessel, with each part's inverse stage, root flag and engine
  (first `ModuleEngines`, first thrust transform, propellant class). The state, twice a second: Vessel Viewer's
  fuel and heat inputs (its rules ported, MIT, Copyright (c) 2014 PeteTimesSix), `PartState`, engine thrust and
  sqrt(mass), centre of mass. Fixtures `hmi-cpp/tests/data/vessel_wire_v1.txt` / `vessel_wire_state_v1.txt`
  (synthetic rocket, plugin tests) and `vessel_wire_kerbal_x_*v1.txt` (stock Kerbal X through `tools/craft_wire.py`
  and the formatter, the Pi's `--demo` vessel and kspsim's). `VesselShape` / `VesselState` stay for older HMIs. Not
  yet tried in the game. `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.9.0**: 20261203
  CONTRACTS scene (docs/hmi.rst, "CONTRACTS scene"; user, 2026-12-03): new procedure `KSPHMIFlight.Contracts`
  (format v1, `ContractsReport` + plain `ContractsFormat`): the career's active contracts with their parameter tree
  (state, optional, depth), agency, prestige, acceptance and deadline dates and rewards, plus funds, reputation,
  science and the game mode; rebuilt on Unity's thread at most once a second, read only. KSP's rich-text tags and
  line breaks are removed. Shared fixture `hmi-cpp/tests/data/contracts_report_v1.txt` (plugin tests, HMI parser,
  demo, kspsim). Numpad remote: numpad 1-5 choose the Pi HMI's skin (`RemoteKeys` gains `skin=K skins=N`;
  KSP ignores Ctrl, so the Pi's Ctrl+1..5 could not be sent from this keyboard). VESSEL side view: the shape is
  measured again 1 s and 4 s after each rebuild and republished only if it changed; right after a scene load the
  meshes still stand in the model's rest pose (a Tundra Rodan pod showed its closed nose shroud open, a bump on the
  rocket's tip). `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.8.6**: 20261202
  MechJeb scene, phase 2 (docs/hmi.rst, "MechJeb scene"; user, 2026-12-02): every module of the approved menu now
  has a page on the Pi. Report format v1 gains the keys `node.*`, `maneuver.*`, `landing.*`, `rendezvous.*`,
  `docking.*`, `target.*`, `translatron.*`, `spaceplane.*`, `airplane.*` and `smartass.*` (readers ignore unknown
  keys, so the version stays 1) and `MechJebAction` gains the node executor, Maneuver Planner, landing,
  rendezvous, docking, Translatron, spaceplane and airplane actions, each the call MechJeb 2.15.3's own window
  makes (read from its IL). New `MechJebObjects.cs`: `MechJebInfo` (next node, target, autoland state, runway
  name), `MechJebHmi` (landing target through `SetPositionTarget`, airplane holds through `Enable*Hold`, Smart
  A.S.S. target then `Engage`, runway index), `MechJebPlanner` (the Maneuver Planner's own operations, time
  selector and node placement) and `MechJebActions`. `all.disengage` now stops every autopilot the HMI can
  engage. Not yet tried in the game. `KSPSerialIO.dll` only changes version. No serial packet or firmware change.
* **0.19.8.5**: 20261202
  DESCENT view (docs/hmi.rst, "DESCENT view"; user, 2026-12-02): new procedure `KSPHMIFlight.Descent` (format v1,
  `DescentReport`): the ballistic path from now to the first point where it meets the real terrain or the sea, on
  the rotating body, without drag (KSP's orbit up to the next periapsis, `CelestialBody.TerrainAltitude` under each
  point after the body has turned, bisection), with the impact time, site (latitude, longitude, height, land or
  water, biome), speed over the ground and its downward part, radar altitude, gravity, mass, the running engines'
  full-throttle thrust and 49 profile samples; rebuilt at most twice a second. When MechJeb's landing predictions
  are already running, their landing time and site (with drag) are added (`MechJebBridge.LandingPrediction`, read
  only). 0.19.8.4 was never installed, so its body looks ship in this version too. `KSPSerialIO.dll` only changes
  version. No serial packet or firmware change.
* **0.19.8.4**: 20261202
  Body looks (docs/hmi.rst, "Planet art"): the Pi drew every body from its stock illustration, so Duna stayed red
  with BodyThemes' "Duna is alive" (user, 2026-12-02). `BodyLooks` (flight and Tracking Station) reads the colour
  map each body's map-view sphere is painted with (scaled-space material `_MainTex`, after every theme and visual
  mod), reduces it to 256 x 128 RGB through a RenderTexture and keeps it in `BodyLookCache`, saved to
  `GameData/KSPSerialIO/PluginData/BodyLooks/<name>.rgb` because Kopernicus loads far bodies' textures on demand.
  New service `KSPHMIBodies` (flight and Tracking Station): `Revision()`, `List()` (`v1 W H name=hash ...`) and
  `Look(name)` (`v1 W H hash base64`). EVE clouds are not part of that map. `KSPSerialIO.dll` only changes
  version. No serial packet or firmware change.

* **0.19.8.3**: 20261202
  Numpad remote, part 2 (docs/hmi.rst, "Numpad scene remote"): `NumpadSceneKeys` becomes `NumpadRemoteKeys` and
  also counts numpad 8, 9 and 0 (the HMI keyboard's Ctrl+8 / Ctrl+9 / Ctrl+0: ORBIT side view, ORBIT system zoom,
  VESSEL fuel / heat). KSP ignores Ctrl in its bindings, so Ctrl+digit on the game PC would also fire action
  groups 8-10; the numpad keys are unbound. New `KSPHMIFlight` procedure `RemoteKeys()` returns every count,
  format v1 `v1 steps=N side=N system=N vessel=N`; `SceneSteps()` stays for 0.19.8.2 clients. `KSPSerialIO.dll`
  only changes version. No serial packet or firmware change.

* **0.19.8.2**: 20261202
  Numpad scene remote (docs/hmi.rst, "Numpad scene remote"): in flight, `NumpadSceneKeys` counts presses of the
  numpad `*` (+1, next HMI flight scene) and `/` (-1, previous), keys KSP 1 leaves unbound. New `KSPHMIFlight`
  procedure `SceneSteps()` returns the running count; the Pi streams it and steps by the change between samples.
  `KSPSerialIO.dll` only changes version. No serial packet or firmware change.

* **0.19.8.1**: 20261118
  MechJeb report fixes (docs/hmi.rst, "MechJeb scene"): `ascent.t_minus` is reported only while a timed launch is
  armed (MechJeb 2.15.3's `TimedLaunch`); otherwise `TMinus` holds a stale value and the key is now omitted, which
  the HMI reads as "no countdown". `thrust.flameout_safety_pct` is a fraction (0.05 = 5 %) as the contract says:
  MechJeb's `FlameoutSafetyPct` is a percent, so the bridge divides by 100 on read and multiplies by 100 on
  `MechJebSet`. The shared fixture drops `ascent.t_minus` (an idle vessel); kspsim omits it outside its 30 s
  countdown. `KSPSerialIO.dll` only changes version. No serial packet or firmware change.

* **0.19.8.0**: 20261116
  MechJeb scene, plugin side (docs/hmi.rst, "MechJeb scene"): `KSPSerialIO.Hmi.dll` reads and changes the active
  vessel's MechJeb by reflection, so MechJeb stays optional (no compile-time reference). `MechJebBridge` (flight
  `KSPAddon`) finds `MuMech.MechJebCore`, takes the vessel's master core (`VesselExtensions.GetMasterMechJeb`) and
  rebuilds report format v1 twice a second (`mj=missing|nocore|error:TEXT|ok`; a member the installed MechJeb lacks
  is omitted). New `KSPHMIFlight` procedures: `MechJebRevision`, `MechJebReport`, `MechJebSet(key, value)` and
  `MechJebAction(action)`; actions mirror MechJeb 2.15.3's Ascent Guidance window (engage / disengage as that
  window, launch to rendezvous / target plane with its countdown times, abort timed launch). In phase 1
  `all.disengage` stops only the ascent autopilot (the only module the bridge drives); later modules add theirs.
  The report text comes from the shared `MechJebFormat`.
  `KSPSerialIO.dll` only changes version. No serial packet or firmware change.

* **0.19.7.3**: 20261116
  HMI throttle readout: `KSPHMIFlight.Throttle()` returns the main throttle KSP applies to the active vessel
  (`ctrlState.mainThrottle`). kRPC's `Control.Throttle` reads kRPC's own pilot state: it stayed 0.0 in every
  skin while a live vessel flew at full throttle. The HMI streams the new procedure and keeps kRPC's value with an
  older plugin. `KSPSerialIO.dll` only changes version. No serial packet or firmware change.

* **0.19.7.2**: 20261116
  VESSEL panel, second live test (Orion V on the pad, Bluedog parts): launch clamps and towers (`LaunchClamp`) are
  ground equipment and no longer drawn (the FASA launch tower was a 58 m slab beside the rocket); the side view
  uses the root part's forward axis when the vessel is wider that way, so side boosters stand beside the core
  instead of covering it; a mesh reaching well outside its part's colliders is skipped and logged once with its
  shader (`vessel view: skipped mesh`), after a ~25 m non-plume mesh on each Bluedog RL79; transparent render
  queue materials count as effects. `KSPSerialIO.Hmi.csproj` references `UnityEngine.PhysicsModule`.
  `KSPSerialIO.dll` only changes version. No serial packet or firmware change.

* **0.19.7.1**: 20261116
  VESSEL panel fix from the first live test (92-part Orion V with Waterfall): part outlines skip renderers whose
  materials all use effect shaders (`Waterfall/`, particle or additive), so engine plumes no longer stretch the
  vessel (KS-107 outlines reached 63 m below the engine plate, RL79 ones 10 m sideways). `KSPSerialIO.dll` only
  changes version. No serial packet or firmware change.

* **0.19.7.0**: 20261116
  VESSEL panel on the HMI: `KSPSerialIO.Hmi.dll` adds `KSPHMIFlight.VesselShape` (one convex side-view outline per
  part from its model meshes, rebuilt on vessel change, part count change or `onVesselWasModified`) and
  `VesselState` (fuel and heat percent per part, twice a second), text format v1 shared with the Pi parser and
  kspsim (`hmi-cpp/tests/data/vessel_*_v1.txt`). `KSPSerialIO.dll` only changes version. No serial packet or
  firmware change.

* **0.19.6.0**: 20261116
  HMI keyboard as a remote KSP keyboard. New kRPC service `KSPHMIFlight` (flight scene) in `KSPSerialIO.Hmi.dll`:
  `SetAxes` stores the held W/S A/D Q/E J/L I/K H/N keys in `HmiKeyboard` (0.5 s expiry), which `AxisInput`
  applies only where the board's joystick is neutral; `SetThrottle` / `NudgeThrottle` change
  `FlightInputHandler.state.mainThrottle` once, like Z / X / Shift / Ctrl. The other keys use stock kRPC.
  No serial packet or firmware change.

* **0.19.5.1**: 20261115
  HMI keyboard: `KSPHMI.Press("SAS"|"RCS")` feeds the board's `EditorNavigation`, so T/R on the Pi or a
  desktop HMI step the VAB editor screens like the board's SAS/RCS. In flight the HMI toggles SAS/RCS through
  kRPC's `Control`. No serial packet or firmware change.

* **0.19.5.0**: 20261115
  Editor modes on the Pi: action assignments, seat manifests, inventory capacity and named staging parts.
  A dedicated editor serial owner routes SAS/RCS to synchronized screen navigation.
  Both existing Apollo and Classic skins are extended without a visual redesign.

* **0.19.4.1**: 20261115
  `KSPSerialIO.Hmi.dll` fixes from the first live VAB test (stock Kerbal X, KSP 1.12.5). Stage delta-v and TWR follow
  the delta-v app's situation the way the app picks them (sea level / altitude / vacuum fields of `DeltaVStageInfo`,
  body and situation from `DeltaVGlobals.deltaVAppValues`): the "actual" fields read before do not follow a vacuum
  selection (Duna vacuum: 2328 m/s and TWR 5.15 instead of the app's 2452 and 5.42). New `kasl=` line (format v1,
  optional for readers): each stage's delta-v at Kerbin sea level whatever the app shows, from the burn segments'
  vacuum delta-v and the engines' Isp at 1 atm, so the Pi's mission delta-v does not depend on the app's body. Stage
  events follow KSP's staging list (the Kerbal X's stage-0 parachute was missing) and fall back to the part's
  staging icon; disagreements with `inverseStage` are logged once as `ship report check:`. Crew counts only the
  current ship's parts (after New it reported the previous ship's crew=3 with no parts). The build writes
  `KSPSerialIO.Hmi.xml` and `./ci install` copies it next to the DLL (kRPC warned "No documentation found" at every
  launch); `./ci verify` compares it. `KSPSerialIO.dll` is unchanged apart from the version.

* **0.19.4.0**: 20261115
  New assembly `KSPSerialIO.Hmi.dll` (installed in `GameData/KSPSerialIO/Plugins`) with the kRPC service `KSPHMI`
  for the Raspberry Pi's VAB screen (phase 1 of the editor ship report): `Revision()` and `ShipReport()`, available in
  the editor scene. The report (text format v1: ship, situation of KSP's delta-v app, mass, cost, funds, parts, crew,
  size, engines, per-stage delta-v / TWR / burn / events, or `dv=pending`) is built on Unity's main thread on
  `onEditorShipModified`, craft load, new craft, `onDeltaVCalcsCompleted` and the delta-v app's situation change, and
  cached; RPCs only read the cache. It targets .NET 4.7.1 because kRPC 0.7 is a .NET 4 assembly, and compiles against
  the install's `KSP_x64_Data/Managed` and `GameData/kRPC/KRPC.Core.dll` (`./ci build_KSPSerialIO`). `KSPSerialIO.dll`
  is unchanged apart from the version and still has no kRPC dependency: without kRPC only the new DLL fails to load.
  Log tag `KSPSerialIO[HMI]`.

* **0.19.3.16**: 20261114
  Fix the link silence detection: it measured silence from the last queued packet, which is never older than
  200 ms while flying, so a board that stopped answering mid-flight stayed `link_state=up` for minutes
  (board-dead-1923: no rx from 19:16:26, no `lost:` line). Silence now counts from the start of the current
  sending run (or the last received byte), and pauses over 1 s (scene loads) still do not count as a loss.

* **0.19.3.15**: 20261114
  Add read-only HMI scene discovery over UDP 50002, including space-center facility UI events.
  The Pi shows dedicated preparation checklists for VAB, SPH, Mission Control, Astronaut Complex,
  R&D, Administration, Tracking Station and Space Center. The simulator supports all views.

* **0.19.3.14**: 20261114
  SAS and RCS are toggle buttons on the board (pins 2 and 9): every change of their ControlPacket bit is one press
  and now toggles the vessel's SAS / RCS (`ToggleGroup`) instead of copying the bit (`SetGroup`). Copying lost
  presses after SAS / RCS had been changed in the game (T / R), because the board's bit already matched. The first
  packet of a link or flight only seeds the bits (as for the stage button), and SAS / RCS are no longer forced to
  the board's bit when entering flight or switching vessels. Each toggle is logged as `KSPSerialIO[CTRL]`.
  Firmware: the SAS / RCS buttons flip their own bit on each press (no longer the opposite of AGSAS / AGRCS), and
  the action group 1 switch is disabled (`CG1PIN -1`; nothing is wired and an open input meant group 1 ON).

* **0.19.3.13**: 20261108
  Fix a game crash (UnityPlayer.dll access violation in Mesh.Internal_Create <- TextMeshProUGUI.Awake <-
  DebugScreenConsole.OnMemoryLogUpdated <- Debug.Log <- KSPSerialPort.LogBoardDebug / SerialWorker, 10 of 10 Unity
  crash reports). Root cause: KSP's in-game debug console creates Unity UI objects for every log line, which is
  illegal off the main thread, and the plugin called Debug.Log from its serial reader thread (and the supervisor and
  sender threads). All plugin logging now goes through `KSPLogQueue.Log`: on the main thread it writes directly, on
  any other thread it enqueues the line (bounded to 2000, drops the oldest and then logs a "dropped n lines" warning)
  and the main thread drains up to 50 lines per frame from Update and flushes the queue on scene unload and quit.
  Tags and formats are unchanged; worker-thread lines may appear a frame or so late. New `./ci verify` check
  `no direct Debug.Log`.
* **0.19.3.12**: 20261108
  Stage button hardened. The press is latched when its ControlPacket arrives (the board holds the bit only 150 ms)
  and applied on the next game frame, so a slow or stalled frame cannot skip it; a press older than 1 s is dropped
  as stale. New log lines `KSPSerialIO[CTRL] stage press received` (packet arrived) and, when applied,
  `stage button: ... age_ms=N`; a press that arrives but is never applied is now visible in the log.
* **0.19.3.11**: 20261103
  Automatic reconnection. A link supervisor thread (started with the flight scene, stopped on scene unload)
  declares the link lost when the writer fails 3 times, when the board sends nothing for 3 s, or when the port
  closes, then retries every 2 s without limit, on the last port first and then on every other non Bluetooth
  port (the board may come back under another COM number): open, 300 ms settle, handshake, 1.5 s for the reply.
  It also takes over when the first discovery at scene load finds nothing. While the link is down the main thread
  sends and applies nothing and never blocks; on reconnect telemetry and controls resume with no scene reload and
  the stage button is re-seeded so a held button cannot stage. Log lines: `KSPSerialIO[LINK] lost: ...`,
  `searching attempt n: ...`, `candidate <port>: ...`, `reconnected on <port> after n attempts, m ms down`.
  The perf line gains `link_state=<up|searching>` and `reconnects=<n>`.
  Review fixes: the silence test only counts once telemetry has been queued since the link came up (measured from
  the last queued packet, the board idles 2 s after the last valid packet) and the 10 s start grace also applies after
  a connection made in Awake, so a long vessel load no longer causes a false loss; the axes are hooked again when
  the link becomes ready (late reconnect with the same vessel id); a stopped supervisor no longer touches the
  port, reader, writer or `DisplayFound` of the next scene, and scene cleanup waits up to 300 ms for it.

* **0.19.3.10**: 20261103
  The KSPSerialIO[BOARD] line also carries the LED matrix frame (`matrix=` as 24 hex digits, one byte per column),
  so the log shows what the matrix displayed. Matches the firmware that draws splash, fuel, stage, horizon,
  vertical speed and SAS screens, and resets the board when the USB link stays dead for 20 s.
* **0.19.3.9**: 20261103
  The board sends a DebugPacket (id 102) once per second and the plugin writes it to KSP.log as a
  `KSPSerialIO[BOARD]` line (uptime, loop and send times, packet counters, buffers, reset cause), plus a
  `REBOOT detected` line when the uptime drops. The last line before a freeze shows what the firmware was doing.
* **0.19.3.8**: 20261103
  The perf line gains `rx_bytes` and `rx_age_ms` (bytes received from the board in the window and time since
  the last chunk), so a board that stops talking can be told apart from a plugin that stops reading.
  The firmware now has a 2 s watchdog: if its loop stalls the board resets itself.
* **0.19.3.7**: 20261103
  The stage button now behaves exactly like the space bar: it only calls `StageManager.ActivateNextStage()`
  and no longer toggles the Stage action group (before and 150 ms after the press), which could confuse
  other mods such as MechJeb's ascent autopilot. Each press logs a `KSPSerialIO[CTRL]` line with the stage
  and the current throttle.
* **0.19.3.6**: 20261103
  Every port open, close and shutdown step now logs a line starting with `KSPSerialIO[PORT]` (with thread
  and time), including `OnDestroy` and `OnApplicationQuit`. A `closing port` line without a following
  `closed in N ms` line means `Close()` hung. Used to find why the board stops answering after KSP exits.
* **0.19.3.5**: 20261103
  The stage button (Arduino pin 2) stages the vessel once per press; the first packet after connecting only
  seeds the button state, so a button that is already down no longer stages by itself. New throttle mode 4
  (`ThrottleEnable`): keyboard throttle works and the potentiometer takes over only when it moves. The
  default is now 0 (keyboard only) because a floating analog input read a constant 18 % that came back
  whenever the throttle was cut. The initial action group sync no longer aborts on a failing part module.
* **0.19.3.4**: 20261103
  Telemetry is written by a background thread. The first performance run showed that each
  `Port.Write` blocked the main thread for about 20 ms, five times a second, costing 9 % of every frame.
  The main thread now only queues the packet (newest wins). The perf line gains `writes`, `write_avg_ms`
  and `write_max_ms` and reads process memory with the Windows API, because Mono returned 0.
* **0.19.3.3**: 20261103
  The `PerfLog` line is now a list of `key=value` pairs for easy parsing, and adds process memory
  (working set, private), managed heap size, garbage collections per generation and process CPU usage.
* **0.19.3.2**: 20261103
  Optional performance log (`PerfLog` in config.xml): every 10 s it writes how long the plugin takes per
  frame, how much of that is vessel sampling and packet sending, and the game's own frame time. The
  harmless read error when a port is closed no longer dumps a stack trace.
* **0.19.3.1**: 20261103
  The plugin now asserts DTR on its serial port. Native-USB boards such as the Arduino UNO R4 only
  transmit while DTR is high, so without it the handshake never got a reply and no LED lit. The default
  `BaudRate` in config.xml is now 115200 to match the sketch.
* **0.19.3.0**: 20261103
  Merged the functional changes of upstream zitron-git/KSPSerialIO 0.19.0 to 0.19.3b into this
  cross-platform (PsimaxSerial) fork:
  * Seven navball vector fields in `VesselData` (prograde, maneuver, target and normal headings;
    upstream 0.19.1). The packet grows from 200 to 214 bytes, so the Arduino struct must be updated.
  * Those angles are 16-bit fixed point, degrees times 50 (upstream 0.19.2).
  * Removed the "disengage SAS while steering" block, which fought with the axis input (upstream
    0.19.3b). `SASTol` in config.xml is now unused.
  * Not ported: the `\.\COMn` port name workaround (PsimaxSerial already adds that prefix), the
    OpenNETCF serial code and the always-on checksum debug logging.
  Fork fixes since 0.18.7: single-reader serial thread and parser hardening, 25-byte ControlPacket,
  per-port isolation during discovery, Bluetooth ports skipped and bounded send failures.

* **0.20.0.0**: 20180105
  This is my first edit, removing stuff I don't need and testing the build process.
* **0.18.6.1**: 20170304
  This release just updates to the upstream 0.18.6 release.
* **0.18.2.2**: 20160809
  I'm still getting the hang of making the new serial handling code work
  properly, sorry. This release is a minor change to the serial port
  initialisation and teardown, ensuring the port is created properly every
  time the flight scene loads, and is torn down properly without memory leaks
  when the flight scene exits. This should make it more stable across
  multiple scene changes.
* **0.18.2.1**: 20160721
  * Move inbound packet processing out of worker back in to main thread.
  * Serial worker thread uses while loop instead of nested calls,
    fixing segfaults on Linux.
* **0.18.2**: 20160719
  * Initial port of upstream 0.18.2.
  * Replace original serialport library with PsiMaxSerial.
  * Replace serial event listener with threaded Stream BeginRead/EndRead loop.
