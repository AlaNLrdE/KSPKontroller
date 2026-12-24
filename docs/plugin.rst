KSP plugin
==========

For component ownership, synchronization and extension guidance, see :doc:`development/plugin`.
The channel inventory and UDP scene-context contract are in :doc:`communication`.

Lifecycle
---------

#. **Main menu**: ``SettingsNStuff.Awake`` loads ``config.xml``.
#. **Flight scene load**: ``KSPSerialPort.Awake`` looks for the controller (see the discovery
   diagram in :doc:`protocol`). If it was already found in an earlier flight, only the port object
   and the reader thread are recreated.
#. **Flight scene start**: ``KSPSerialIO.Start`` opens the port, hooks ``AxisInput`` into the
   active vessel and pushes the current switch state to it.
#. **Every frame**: ``KSPSerialIO.Update`` (below) and ``KSPSerialPort.Update``.
#. **Scene unload**: ``KSPSerialIO.OnDestroy`` calls ``PortCleanup`` to stop the reader thread
   and close the port.

.. uml:: diagrams/activity_plugin_update.puml

Settings (``config.xml``)
-------------------------

.. list-table::
   :header-rows: 1
   :widths: 25 15 60

   * - Key
     - Type
     - Meaning
   * - ``DefaultPort``
     - string
     - Port tried first, for example ``COM3``. Other ports are then scanned.
   * - ``BaudRate``
     - int
     - Serial baud rate. It must be 115200 to match the sketch: the UNO R4 did not answer at other rates.
   * - ``refresh``
     - double
     - Minimum seconds between telemetry packets.
   * - ``HandshakeDelay``
     - int (ms)
     - Wait after opening a port before talking, for boards that reset on open.
   * - ``HandshakeDisable``
     - int
     - ``1`` skips the handshake and trusts only ``DefaultPort``, for both initial connection and retries.
       An empty, busy or absent configured port never falls back to another device.
   * - ``PerfLog``
     - int
     - ``1`` logs the plugin's cost per frame every 10 s (see below). Default 0 when the key is missing.
   * - ``HmiSceneCommands``
     - int
     - ``1`` lets the Pi HMI's touch screen open Space Center buildings and go back to the Space Center
       (``KSPHMI/1 GO`` on UDP 50002, :doc:`hmi` "Facility commands", 0.19.34.0) and, from 0.19.36.0, launch the
       editor's craft with target ``launch`` (only in the VAB / SPH and only with ``confirm``, which the HMI sends on
       the second press of its armed LAUNCH! key; the plugin presses the editor's own Launch button, so KSP's
       pre-flight checks and dialogs run as for a mouse click; :doc:`hmi` "Launch from the editor"). Default 0 (the
       shipped file and a missing key): the HMI's facility keys answer "off" and the game is not touched.
   * - ``HmiNumpadRemote``
     - int
     - ``1`` turns on the numpad scene remote (``NumpadRemoteKeys``, :doc:`hmi` "Numpad scene remote"): in flight
       numpad ``*`` ``/`` ``0``-``9`` and Enter are counted and handed to the HMI. Default 0 since 0.19.37.0 (the
       shipped file and a missing key; user, 2026-12-05: the touch screen runs the HMI's scenes and the keys
       interfered with the game): it logs ``numpad remote off`` once and reads only Ctrl + numpad 1-8, the HMI's skin
       keys (0.19.39.0, always on; :doc:`hmi` "Remote keyboard"); every other count in ``KSPHMIFlight.RemoteKeys``
       stays 0.
   * - ``HmiScansatTarget``
     - int
     - ``1`` lets the HMI's SCANSAT scene set and clear SCANsat's landing target on the active vessel's body (its
       SET TARGET / CLEAR TARGET key, ``KSPHMIFlight.ScansatAction``, :doc:`hmi` "SCANSAT scene", 0.19.41.0). Default 0
       (the shipped file and a missing key): the scene is read only, the key answers "off" and SCANsat is not touched.
   * - ``SASTol``
     - double
     - Obsolete since 0.19.3. It is still read so existing files load, but SAS is no longer switched off while steering.
   * - ``PitchEnable``, ``RollEnable``, ``YawEnable``, ``TXEnable``, ``TYEnable``,
       ``TZEnable``, ``WheelSteerEnable``, ``ThrottleEnable``, ``WheelThrottleEnable``
     - int
     - Axis mode, see below.

Axis modes
~~~~~~~~~~

.. list-table::
   :header-rows: 1
   :widths: 10 90

   * - Value
     - Behavior
   * - 0
     - Always use KSP's own value; the controller is ignored.
   * - 1
     - Always use the controller's value.
   * - 2
     - Use KSP's value unless it is zero, then use the controller's.
   * - 3
     - Use the controller's value unless it is zero, then use KSP's.

Writing without blocking the game
---------------------------------

A serial write can block for tens of milliseconds: the first performance run measured about 20 ms per
telemetry packet, five times a second, which took 9 % of every frame. ``KSPSerialPort.TrySendPacket``
therefore only builds the frame and queues it. A background thread (``SenderWorker``) writes it. Only the
newest frame is kept, because an older telemetry packet is useless. After three consecutive failed writes
the thread closes the port and sets ``LinkFailed``. The handshake still writes synchronously, because it
runs once during scene load.

Reading the port safely
-----------------------

``SerialWorker`` issues one read at a time and waits for it to complete, so the parser state is
only touched by one thread. The parser rejects zero-length packets, stops at the announced
size, and any exception in the worker is logged and resets the parser instead of leaving it
stuck. Before capture or publication, checksum-valid controls must be exactly 25 bytes and handshakes
exactly 4 bytes. Wrong-size packets are discarded without changing buttons, controls, pending valid packets
or handshake state; fixed-size decoding must never reuse bytes left in the shared buffer. A completed,
validated packet is handed to the main thread through ``NewPacketBuffer`` guarded by
``SerialMutex``. Before replacing that latest-value buffer, the reader captures STAGE rising edges and
both SAS/RCS transitions in ``ButtonEvents`` with their receive timestamps. The first packet after a
reset establishes the baseline; pending presses are cleared on reconnect or flight initialization.
Unity consumes every queued press in order, while analog axes and level switches use the latest packet.
STAGE requests older than one second are discarded using their actual receive time.

Port discovery and failures
---------------------------

With handshake enabled, discovery probes the last known port when present, then ``DefaultPort`` and
remaining ports. Each candidate is verified in isolation: an open failure, write timeout or missing reply
closes that port before moving on. Bluetooth modem ports (``\Device\BthModem*``) are skipped because they
open but never answer, and candidates are not probed twice.

With ``HandshakeDisable = 1``, discovery does not enumerate ports: it tries only the configured
``DefaultPort``, even if enumeration would not list it. Empty or whitespace-only configuration produces
no candidates. Connection and reconnection also reject any other candidate before constructing or
opening it, so failure of the trusted port cannot send telemetry to an unrelated device.

Telemetry is only sent while a controller was found (``DisplayFound``). If sending fails three times in
a row, ``LinkFailed`` stops main-thread send/application until the background supervisor restores
connectivity. It closes/reprobes the link and retries during the same flight, logging transitions
rather than blocking and throwing on every frame. The write timeout is 250 ms.

Measuring the plugin's cost
---------------------------

With ``PerfLog`` set to 1 in ``config.xml`` (the default file enables it) the plugin writes one line to
``KSP.log`` every 10 seconds while a vessel is active. It is a list of ``key=value`` pairs so that a
script or a profiler can parse it:

.. code-block:: text

   KSPSerialIO: perf window_s=10.0 parts=142 frames=600 frame_ms=16.67 fps=60.0 upd_avg_ms=0.021 upd_max_ms=0.85 upd_share_pct=0.126 samples=50 sample_avg_ms=0.310 sample_max_ms=0.85 send_avg_ms=0.004 send_max_ms=0.05 writes=50 write_avg_ms=19.80 write_max_ms=20.4 ws_mb=27700 private_mb=28100 gc_heap_mb=1200 gc0=12 gc1=3 gc2=0 proc_cpu_pct=96

.. list-table::
   :header-rows: 1
   :widths: 25 75

   * - Key
     - Meaning
   * - ``window_s``, ``parts``, ``frames``
     - Length of the window, parts of the active vessel and frames rendered in it.
   * - ``frame_ms``, ``fps``
     - Average frame time of the whole game in the window.
   * - ``upd_avg_ms``, ``upd_max_ms``
     - Time spent in ``KSPSerialIO.Update`` per frame. It includes sampling the vessel and sending the
       packet, but not ``AxisInput`` or the reader thread.
   * - ``upd_share_pct``
     - The plugin's Update time as a percentage of the window: the fraction of every frame it takes.
   * - ``samples``, ``sample_avg_ms``, ``sample_max_ms``
     - Telemetry samples taken and the time to read the vessel into ``VData``. This is the only part
       that grows with the number of parts.
   * - ``send_avg_ms``, ``send_max_ms``
     - Time the main thread spends queueing the packet for the writer thread. Should be a few microseconds.
   * - ``writes``, ``write_avg_ms``, ``write_max_ms``
     - Writes done by the background writer thread and how long each took. This time is **not** spent
       in the game's frame; a value near the 250 ms write timeout means the board is not reading.
   * - ``ws_mb``, ``private_mb``
     - Working set and private memory of the whole KSP process, in MB (read with the Windows API;
       Mono's ``Process.WorkingSet64`` returns 0 there). Under Steam Proton wine provides that API. A native
       Linux or macOS game has no ``psapi.dll``: the plugin logs ``KSPSerialIO: perf memory: no Windows API on this
       platform`` once, then reports ``ws_mb`` from ``Process.WorkingSet64`` and ``private_mb=-1``.
   * - ``gc_heap_mb``, ``gc0``, ``gc1``, ``gc2``
     - Managed heap size and the garbage collections of each generation during the window.
   * - ``proc_cpu_pct``
     - CPU used by the whole process in the window, where 100 is one full core.

To compare the game with and without the plugin, fly the same craft in the same place both times:

#. ``./ci deploy`` and fly for a minute; the ``perf`` lines are written to ``KSP.log``. Then ``./ci save_log a_all`` keeps that log, because KSP overwrites it on the next launch.
#. Close KSP, run ``./ci disable_mod``, fly the same craft again and ``./ci save_log b_no_plugin``.
#. ``./ci enable_mod`` puts the plugin back.

The log line only exists while the plugin runs, so the frame rate of the run without the plugin has to
come from outside the plugin: an external overlay (the NVIDIA or Steam counter) or a profiler such as
KSPPerf.

Automatic reconnection
----------------------

A link supervisor runs on its own background thread (never the main thread) and brings the link back
without reloading the scene. It treats the link as lost when any of these happens:

* the writer thread reports ``LinkFailed`` after repeated send failures;
* no bytes arrive from the board for ``LinkTimeoutMs`` (3000 ms) while the link was up;
* the port is closed or throws;
* the initial discovery found nothing.

While in the flight scene it then repeats, every ``RetryIntervalMs`` (2000 ms) and without an attempt limit:

#. Close the old port.
#. Build the candidate list: the last known port first, then the configured ``DefaultPort``, then every
   non-Bluetooth port of the registry key ``HKLM\HARDWARE\DEVICEMAP\SERIALCOMM`` (Windows, and wine under Steam
   Proton). When that key is missing, unreadable or empty (Proton may create it without any value), the names of
   ``SerialPort.GetPortNames()`` are used instead. A native Linux game (``KSP.x86_64``) also lists
   ``/dev/ttyACM*`` and ``/dev/ttyUSB*`` (the UNO R4 is ``/dev/ttyACM0``), which an old Mono's ``GetPortNames``
   may miss (0.19.42.0, ``SerialPortList``). The list is rebuilt on each attempt because the board may come back
   under a different COM number after a reset.
#. For each candidate: open it with ``DtrEnable = true``, wait 300 ms, send the handshake (id 0, bytes 1, 2, 3)
   and wait up to 1500 ms for 3, 1, 4. If there is no reply, close it and try the next one.

On a reply the link resumes at once. The firmware treats any valid packet, a handshake included, as a reconnection
(see :doc:`firmware`), so nothing else needs to be reset. Only the handshake proves that a port belongs to
the board: USB has no "reconnect" request, a CDC serial port simply disappears and reappears with the bus.

.. uml:: diagrams/state_link_recovery.puml

The supervisor logs with the tag ``KSPSerialIO[LINK]``:

.. list-table::
   :header-rows: 1
   :widths: 45 55

   * - Line
     - Meaning
   * - ``lost: <reason> | port=<name>``
     - The link was declared lost and why.
   * - ``searching attempt <n>: <candidates>``
     - Start of attempt ``n`` with the ports that will be tried.
   * - ``candidate <name>: opened``
     - The port opened.
   * - ``candidate <name>: open failed: <msg>``
     - The port could not be opened (busy, gone).
   * - ``candidate <name>: no handshake reply``
     - Opened but it is not the board (or the board is still booting).
   * - ``candidate <name>: handshake ok``
     - The board answered 3, 1, 4.
   * - ``reconnected on <name> after <n> attempts, <ms> ms down``
     - The link is up again.
   * - ``the registry lists no serial port; using SerialPort.GetPortNames()``
     - Logged once: the SERIALCOMM key exists but is empty (seen under Steam Proton).
   * - ``could not list /dev serial devices: <msg>``
     - Native Linux only: ``/dev`` could not be read; the other sources still apply.

``./ci verify`` counts these lines in ``KSP.log`` (see ``check_reconnect_log`` in ``tools/verify.py``).

State exposed to other code
---------------------------

.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Member
     - Meaning
   * - ``KSPSerialPort.DisplayFound``
     - A controller answered the handshake.
   * - ``KSPSerialPort.VData``
     - Telemetry that is sent on every refresh.
   * - ``KSPSerialPort.VControls``
     - Latest decoded controls. ``VControlsOld`` holds what was already applied.
   * - ``KSPSerialPort.ControlReceived``
     - A new control packet is waiting to be applied.

Editor ship report (``KSPSerialIO.Hmi.dll``)
--------------------------------------------

Since 0.19.4.0 the mod ships a second assembly, ``GameData/KSPSerialIO/Plugins/KSPSerialIO.Hmi.dll``, for the
Raspberry Pi's VAB screen (:doc:`hmi`, *VAB ship report*). It adds the kRPC service ``KSPHMI`` and is the only
part of the mod that references kRPC: ``KSPSerialIO.dll`` is unchanged and has no kRPC dependency
(``./ci verify`` checks the sources and the built DLL). Without kRPC in the game only the new DLL fails to load.

* ``EditorShipReport`` (``KSPAddon`` for the editors) builds the report on Unity's main thread on
  ``onEditorShipModified``, a craft load, a new craft, ``onDeltaVCalcsCompleted`` (KSP finished the stock
  ``VesselDeltaV`` of ``EditorLogic.fetch.ship``) and ``onDeltaVAppAtmosphereChanged``, and stores it in
  ``ShipReportCache``. The revision increases only when the text changes, and once more when the editor is left
  (the report is then empty).
* ``HmiService`` (``[KRPCService(Name = "KSPHMI", GameScene = GameScene.Editor)]``) has ``Revision() -> uint``
  and ``ShipReport() -> string``, which only read the cache, and ``Press(string)`` (0.19.5.1), the HMI
  keyboard's SAS / RCS: it calls ``EditorNavigation.Press(7|6)``, the same step as a board press, which only
  queues it for ``EditorShipReport.Update``. No RPC touches KSP objects directly.
* ``HmiFlightService`` (``KSPHMIFlight``, ``GameScene.Flight``, 0.19.6.0) is the HMI keyboard in flight:
  ``SetAxes(pitch, yaw, roll, x, y, z)`` stores held keys in ``HmiKeyboard`` (main assembly, plain C#, 0.5 s
  expiry) and ``SetThrottle`` / ``NudgeThrottle`` change ``FlightInputHandler.state.mainThrottle`` once, like
  KSP's Z / X / Shift / Ctrl. ``AxisInput`` first applies the board's axes by their ``*Enable`` modes, then a
  held key on each axis the board leaves neutral (link down, mode 0 or a centred joystick), so the board's
  joystick always wins. ``tools/button-events-tests`` tests ``HmiKeyboard``.
* ``VesselViewReport`` (``KSPAddon`` for flight, 0.19.7.0) builds the HMI's VESSEL panel:
  per-part convex outlines from the model meshes, rebuilt on a vessel or part-count change and on
  ``onVesselWasModified`` (measured again 1 s and 4 s later and republished only if it changed, 0.19.9.0: the
  first frames still show the meshes' rest pose), and fuel / heat percentages twice a second, into
  ``VesselViewCache``. Threading (0.19.32.0; 0.19.30.0 did it all in one frame and froze a 42-part vessel's game
  4.5-6.5 s, three times per staging or action group): Unity's thread only *reads*, in a gather spread over frames
  (at most ``FrameBudgetMs`` = 3 ms each, checked between parts): each mesh's vertices and triangles once (cached per
  Unity mesh while its vertex count holds), the matrices to the root frame, the collider boxes and the skinned
  meshes' baked pose. ``VesselViewBuild`` (plain C#, ``tools/plugin-shipreport-tests``) transforms, drops outliers,
  builds the hulls and the wireframe text on a pool thread; Unity's thread publishes the result (and starts the 3D
  model export, unchanged). The 1 s / 4 s re-measures first compare a ``VesselSignature`` (per renderer its
  visibility, mesh id, vertex count and pose, the skinned bones' and the engines' poses, within 2 cm / 0.01) with
  the last gather's and read the meshes only when it moved. ``VesselWireFormat`` itself got about 30 times faster
  (one pass per part instead of two, flat arrays, a multiplicative-hash map: ``Dictionary<long, int>`` hashed an edge
  key as its two halves XORed and collided by the thousand), with the same text (a verbatim copy of the old code in
  the tests checks it). Log per rebuild: ``vessel view rev N: P parts; wireframe K parts, E engines, C chars; Unity's
  thread U ms over F frames (busiest B ms; M meshes read R ms, skinned bakes S ms; publish Q ms), pool thread W ms
  (transform, outline, edges and text), T ms from start to publish``; per re-measure ``vessel view: re-measure
  unchanged (signature U ms ...)`` or ``vessel view re-measure unchanged: ...`` when the meshes were read.
  ``KSPHMIFlight.VesselShape`` / ``VesselState`` only read it. ``VesselViewFormat`` (plain C#) holds the hull,
  the fuel and heat rules and text format v1 (:doc:`hmi`, *VESSEL panel*). Since 0.19.10.0 the same rebuilds also
  measure the Vessel Viewer wireframe (every enabled mesh's triangle edges in the root part's frame, welded on a
  centimetre grid, deduplicated and decimated to 900 edges per part and 16 000 per vessel, plus inverse stages, the
  root flag and engines) and refresh its state (Vessel Viewer's fuel and heat inputs, ``PartState``, engine thrust,
  centre of mass) twice a second: ``KSPHMIFlight.VesselWire`` / ``VesselWireState``, ``VesselWireFormat`` (plain C#,
  :doc:`hmi`, *VESSEL wireframe*). Since 0.19.13.0 every published revision also starts ``VesselModelExport``: the
  renderers the wireframe kept, as they are in flight, exported over several frames (4 ms per frame on Unity's
  thread, which only copies mesh arrays and reads textures back; since 0.19.15.0 decimation and encoding run on a
  pool thread) as distinct meshes (vertices, normals, UVs, submesh triangles, decimated without merging across UV
  seams to 6 000 triangles per mesh and 60 000 per vessel) and main textures (a GPU blit to at most 128 px read back with ``ReadPixels``), each keyed by
  its content hash and kept in ``VesselModelCache``: ``KSPHMIFlight.VesselModel`` / ``VesselModelMesh(key)`` /
  ``VesselModelTexture(key)``, ``VesselModelFormat`` (plain C#, :doc:`hmi`, *VESSEL 3D model*). No service ``Id`` is set,
  so kRPC assigns one and cannot clash with another mod's.
* ``MechJebBridge`` (``KSPAddon`` for flight, 0.19.8.0) serves the HMI's MechJeb scene (:doc:`hmi`, *MechJeb
  scene*) without referencing MechJeb: it finds ``MuMech.MechJebCore`` in ``AssemblyLoader.loadedAssemblies``,
  takes the active vessel's master core from ``MuMech.VesselExtensions.GetMasterMechJeb`` and rebuilds the report
  twice a second (and on the frame after a change) into ``MechJebCache``. ``KSPHMIFlight.MechJebRevision`` /
  ``MechJebReport`` only read the cache; ``MechJebSet`` and ``MechJebAction`` run on Unity's thread and mark it
  dirty. ``all.disengage`` stops every autopilot the HMI can engage (ascent, node executor, landing, rendezvous,
  docking, Translatron, autoland, airplane holds, Smart A.S.S.; 0.19.8.6). The phase 2 modules (0.19.8.6) go through
  ``MechJebObjects.cs`` (game types): ``MechJebInfo`` builds the numbers MechJeb keeps in no member (next node,
  target, autoland state, runway name), ``MechJebHmi`` routes settings that need a MechJeb method (landing target,
  airplane holds, Smart A.S.S. target, runway), ``MechJebPlanner`` drives the Maneuver Planner's own operations and
  ``MechJebActions`` runs each action as MechJeb's window does. Rendezvous (0.19.35.0, user 2026-12-05: show what
  MechJeb's Rendezvous Autopilot and Rendezvous Planner windows show) adds the report keys ``rendezvous.autowarp``
  (``core.Node.Autowarp``), ``rendezvous.phasing_altitude`` (metres), ``rendezvous.planner_error``,
  ``rendezvous.same_soi`` and, while the target is in the vessel's SOI, the planner's readouts
  ``rendezvous.target_pe`` / ``target_ap``, ``orbit_pe`` / ``orbit_ap``, ``relative_inclination``,
  ``closest_approach_in`` and ``closest_approach_separation``; the actions ``rendezvous.align_planes``,
  ``establish_orbit``, ``hohmann``, ``match_velocities``, ``get_closer`` and ``remove_nodes`` call the same
  ``OrbitalManeuverCalculator`` methods with the same arguments as the planner window's buttons and refuse with
  MechJeb's own messages. ``MechJebMembers`` (plain C#) holds the key to member map, the cached reflection accessors (``Editable*``
  through ``.Val``) and the cache, tested by ``tools/plugin-shipreport-tests`` against the v1 fixture. The log says
  ``mechjeb: <state> (MechJeb X)`` on each state change and ``mechjeb: <key>: ... has no <member>`` once per
  member the installed MechJeb lacks.
* ``ContractsReport`` (0.19.9.0) serves the HMI's CONTRACTS scene and its contract popups (:doc:`hmi`,
  *CONTRACTS scene*): ``KSPHMIFlight.Contracts`` walks ``ContractSystem.Instance.Contracts`` on Unity's thread
  inside the call, at most once a second, keeping the ``Active`` ones with their parameter tree (untitled hidden
  parameters skipped, their children kept), rewards, agency, prestige and dates, plus ``Funding`` / ``Reputation``
  / ``ResearchAndDevelopment`` and the game mode. From 0.19.11.0 (user, 2026-12-04) it adds, like KSP's own list,
  the contracts finished since the player was last at the Space Center: ``ContractsFinished`` and any not yet
  moved there, whose ``DateFinished`` is at or after ``ContractsSpaceCenterClock.Since``, each once (by
  ``ContractID``), with ``id=``, ``state=`` and ``finished=``. ``ContractsSpaceCenterClock`` (a
  ``KSPAddon.Startup.Instantly`` object kept across scenes) records that UT on ``GameEvents.onLevelWasLoaded``
  for ``SPACECENTER`` and on ``onGameSceneLoadRequested`` while leaving it; before any Space Center visit in the
  session, the UT of the first scene loaded with a game; NaN (nothing finished listed) at the main menu. It logs
  ``KSPSerialIO[HMI] contracts: finished ones listed from UT ...`` each time it is set by a scene load. Read only:
  it never accepts, cancels or changes a contract. A failure is logged once per message and keeps the last report.
  ``ContractsFormat`` (plain C#: ``StateWord``, ``ShowFinished``) writes text format v1, removes KSP's rich-text
  tags and line breaks, and is tested by ``tools/plugin-shipreport-tests`` against
  ``hmi-cpp/tests/data/contracts_report_v1.txt``.
* ``TerrainTiles`` (0.19.12.0, a ``KSPAddon.Startup.Flight`` object) serves the DESCENT ground map's terrain
  (:doc:`hmi`, *DESCENT view*; user, 2026-12-04: "as realistic as possible, from the game's own world"):
  ``KSPHMIFlight.TerrainTile(body, level, x, y)`` answers a tile it holds, else queues it and answers
  ``v1 pending``. ``Update`` samples the queue on Unity's main thread for at most 3 ms per frame (a
  ``Stopwatch``, checked every 8 cells): each cell's height is ``pqsController.GetSurfaceHeight`` at
  ``GetRelSurfaceNVector(lat, lon)`` minus the PQS radius (what ``CelestialBody.TerrainAltitude`` does), its
  colour comes from running every PQS mod's ``OnVertexBuild`` on the build data that height pass left in
  ``PQS.vbData`` (by reflection, like ``PQS.Mod_OnVertexBuild``; a mod that throws without a real quad is left out
  for that body and logged once), its biome from ``ScienceUtil.GetExperimentBiome``. Stock, Kopernicus and
  Parallax planets all work the same way because the live PQS is sampled, never loose files. Each finished tile is
  logged with its cost (``KSPSerialIO[HMI] terrain tile Kerbin-SIG/7_66_63: 4096 cells in N ms over F frames (U
  us per cell)``), kept in memory (192 tiles) and saved under ``GameData/KSPSerialIO/PluginData/TerrainTiles/
  BODY-SIG/`` so it is sampled once per terrain; ``SIG`` hashes the body's radius and PQS mods, so a terrain mod
  change starts a new folder. ``TerrainFormat`` (plain C#) writes the text and the Descent report's ``sites=``
  (launch sites from ``PSystemSetup.LaunchSites``, the Space Center's pad as ``ksc``, and visible contract
  waypoints from ``FinePrint.WaypointManager``) and is tested against ``hmi-cpp/tests/data/terrain_tile_v1.txt``
  and ``descent_report_v1.txt``. The Descent report itself also gains ``slope=`` (four ``TerrainAltitude`` samples
  20 m around the site), ``depth=`` (the sea's depth at a splashdown) and ``terrain=SIG``. Game-derived tiles never
  go into the repository; fixtures and the demo are synthetic.
* ``BodyLooks`` reads the colour map from the scaled-space material's ``_MainTex`` and, since 0.19.12.0, from
  ``_ColorMap``: Parallax Continued's scaled shader keeps it there and replaces every stock body's material
  (Parallax_StockPlanetTextures), so Kerbin and the other stock bodies never had a look (only OPM's planets, on
  Kopernicus' ``_MainTex``). Since 0.19.20.0 a material with neither falls back to its largest wide texture whose
  name is not a normal, height, detail or similar map; with none the log lists the shader's texture properties
  (``no colour map on shader ... (textures: ...)``), and a placeholder (Parallax / Kopernicus load the real map
  only while the body is in view) is logged once and skipped. A watch looks once a second for a body whose colour
  map changed (texture instance or size) and captures it then: one ``Graphics.Blit`` into a RenderTexture of the
  detail size (largest power of two up to 2048 x 1024), read back with ``ReadPixels`` in strips over the following
  frames (strip height adapted so a frame spends at most about 3 ms; the log line gives frames, busiest and total
  ms), then on a pool thread the 512 x 256 v1 look (box average), the PNG (``BodyLookFormat``: Sub filter,
  ``DeflateStream``, stored blocks if Mono lacks zlib; RGBA only when the alpha is a mask) and both files
  (``<name>.rgb``, ``<name>-<hash>.png``). Every body is read again every 10 minutes (a theme may repaint a texture
  in place); unchanged hashes change nothing. ``KSPHMIBodies.Details`` / ``DetailPart`` serve the PNGs from disk a
  part at a time (:doc:`hmi`, *The game's own looks*).
  0.19.22.0: ``BodyLookFormat.ChooseColour`` tries ``_ColorMap`` before ``_MainTex`` and skips a placeholder to the
  next property (Parallax keeps ``_MainTex`` a 4 x 4 white texture for ever, so 0.19.21.0 never captured Kerbin);
  ``swirl`` / ``control`` textures are never a colour map (Jool's ``_SwirlRotationControlTexture``). The scaled
  normal map (``ChooseNormal``: ``_BumpMap``, ``_NormalMap``, ``_Normal``) is captured the same way into a linear
  RenderTexture at up to 1024 x 512 and converted on the pool thread (``GeographicNormals``: Unity's
  ``UnpackScaleNormalRGorAG``, x = R x A, y = G, times ``_PlanetBumpScale``; the tangent / binormal of the scaled mesh's
  vertex at longitude 0, measured once per capture, give their east / north parts) to an RGB PNG of geographic
  normals, served as the detail look ``BODY#normal`` (no v1 look). The log line says ``normals`` and the measured
  frame (``tangent -1E 0N, binormal 0E 1N`` on a KSP UV sphere).
  0.19.24.0: EVE cloud layers. ``BodyClouds`` finds EnvironmentalVisualEnhancements by reflection (assembly
  ``Atmosphere``, ``Atmosphere.CloudsObject`` via ``Resources.FindObjectsOfTypeAll`` at most every 5 s; members
  ``Name``, ``Body``, ``Layer2D``, ``cloudsPQS``, ``Clouds2D.CloudRenderingMaterial`` / ``Altitude()``,
  ``CloudsPQS.GetMainRotationAtUT``; another EVE without them logs ``clouds: EVE ... members differ`` once, no EVE
  means no layers). Each loaded layer with a map-view shell has its ``_MainTex`` (2D only; an ``ALPHAMAP_1`` alpha
  map becomes white with the masked channel as alpha) captured like the colour maps (blit, strips at most about 3 ms
  per frame, PNG on a pool thread, ``PluginData/BodyLooks``) into the RGBA detail look ``BODY#clouds:LAYER`` (up to
  2048 x 1024; rows in EVE's ``v`` order, ``v`` = 0 first, no flip: the cloud shader samples
  ``v = acos(y) / pi``). ``KSPHMIBodies.Clouds`` (``CloudFormat``, fixture ``hmi-cpp/tests/data/body_clouds_v1.txt``)
  lists the layers: altitude, ``_Color``, the frame ``C = M x G`` (``M`` the inverse of EVE's main rotation at
  ``UT``, ``G`` the geographic directions in the scaled body's frame) and the turn over 60 s (``C0^T C1`` as axis and
  rate), which the HMI propagates. EVE loads a body's layers only while the camera is near it: a body gets its
  clouds the first time the game shows them; the texture stays in PluginData. KSP.log: ``clouds: N EVE map-view
  layers loaded (...)`` and ``body look of BODY#clouds:LAYER captured, ... clouds from ...``.
  0.19.27.0: on D3D (``SystemInfo.graphicsUVStartsAtTop``) ``ReadPixels``' rect y counts render-texture rows from
  the top: strip ``Row`` of height ``n`` holds texture rows ``H - Row - n`` to ``H - Row``. Before, every map read
  in several strips (large ones: the strip height adapts to the frame budget) was stored with its strips in reverse
  order, horizontal bands on the Pi's globe (Kerbin's colour map and clouds).
  0.19.38.0 (user, 2026-12-05: approaching the Mun the Pi showed no Mun): MAP VIEW no longer depends on the player
  opening the game's map view. ``BodyLookRetry`` (plain C#, ``BodyLookTests.cs``) decides every capture: a capture
  whose pixels are flat (a placeholder blitted at full size) is neither stored nor saved and is retried with a
  back-off (5 s, doubling to 2 min); an SOI change, a vessel switch or entering the map view
  (``onVesselSOIChanged``, ``onVesselChange``, ``OnMapEntered``) make retries due at once. A body near the vessel
  (its body, the target, the moons, the parent) that has no look while its colour map is a placeholder is loaded
  through the scaled-space mod's own on-demand loader by reflection (Parallax ``ScaledOnDemandComponent.scaledBody
  .Load()``, Kopernicus ``ScaledSpaceOnDemand.LoadTextures()``; one body per 10 s, three tries per body), captured in
  the same frame and left to that loader to unload by its own rules. KSP.log: ``body look of X: asked <path> for its
  colour map (try N, M ms)`` and ``the capture is a placeholder ... not kept``. Until then the HMI draws the body in
  its game colour (:doc:`hmi`, *MAP VIEW scene*).
* ``BodyReliefs`` (0.19.21.0, flight) builds a body's global relief for MAP VIEW when the Pi asks
  (``KSPHMIBodies.Relief(name)``): 512 x 256 heights from ``PQS.GetSurfaceHeight`` (``BodyLookFormat.ReliefCell``:
  KSP latitude / longitude of each cell), sampled at most 3 ms per frame and only while ``TerrainTiles`` has nothing
  queued, logged with its cost (``relief of X: ... us per cell``), kept in memory (6) and saved in
  ``PluginData/BodyReliefs/NAME-SIG.txt`` (``SIG`` = the terrain signature, as for the tiles). ``MapViewReport``'s
  texture mapping also logs, once per body, the texture ``u`` at longitude 0 / 90 and ``v`` at the north pole (the
  HMI takes the map's top row as north).
* ``GameArt`` (0.19.23.0, flight and Tracking Station) copies the game's own icons for the HMI's KSP1 Stock skin
  (:doc:`hmi`, *The game's own icons*; user, 2026-12-04: "the HMI must use the same icons as the game"). It finds
  them through the live objects, never by file: the map icons are ``MapView.UINodePrefab``'s ``MapNode.iconSprites``
  (protected array, read by reflection; the ``OrbitIcons`` sprite sheet, sprites ``OrbitIcons_Ship``,
  ``OrbitIcons_Ap`` ...), and which icon each vessel type and marker uses comes from the running game's own
  ``MapNode.GetIconIndex`` (``GameArtFormat.KspIconIndex`` holds KSP 1.12's table, read from the IL, as a fallback;
  a difference is logged); the waypoint icons are FinePrint's ``ContractDefs.sprites`` (a private dictionary by icon
  id, plus their ``marker`` background); the NavBall markers are the textures on the ``NavBall`` component's vector
  transforms (``progradeVector`` ... ``radialInVector``, ``progradeWaypoint`` / ``retrogradeWaypoint`` = target /
  anti-target, ``NavBallBurnVector.vectorProgr`` = maneuver; the ``navBall_vectors`` sheet) and the
  ``NavBallCursor`` level indicator: a UI image's sprite, a sprite renderer's, or a mesh renderer's main texture
  with the mesh's UV bounds through the material's tiling / offset and colour. These textures are not readable:
  each one is copied with one ``Graphics.Blit`` into a RenderTexture and the part its icons use is read back with
  ``ReadPixels`` in 64-row strips over the following frames (at most about 1 ms a frame), then a pool thread writes
  the RGBA PNG atlas ``PluginData/GameArt/<texture>-<hash>.png`` and the description ``gameart.txt``
  (``GameArtFormat``: atlas size, hash, KSP's grid cell when all its icons share one size; per icon its key, rect,
  KSP index and the game's tint). It looks again every 3 s and captures a texture again only when the texture or the
  rectangles change. ``KSPHMIBodies.GameArt`` / ``GameArtPart`` serve them (format v1, shared fixture
  ``hmi-cpp/tests/data/game_art_v1.txt`` with SYNTHETIC atlases drawn by ``tools/gameart/synthetic_atlas.py``). Log:
  ``game art NAME captured, WxH (N icons, cells CxC) in F frames``, ``game art: no texture found for navball.X``.
  The game's art never enters the repository: it stays in the user's install and goes only to the user's own HMI.
* ``MapViewReport`` 0.19.23.0 adds ``site`` lines: every ``FinePrint.WaypointManager`` waypoint (KSP turns each
  launch site, the runway and KSC into a waypoint with id ``launchsite`` / ``runway`` / ``ksc`` in
  ``SiteNode.SetupWaypoint``; contract and custom waypoints keep their icon id and colour), with body, latitude,
  longitude, altitude and ``shown`` as KSP decides it (the waypoint's ``visible``, ``SiteNode.showNode`` and the
  map filter's site bit 8192). Anomalies are not map markers in KSP and are not sent. Log ``map view sites: ...``.
* ``MapViewReport`` (0.19.14.0) serves the HMI's MAP VIEW scene (:doc:`hmi`, *MAP VIEW scene*; user, 2026-12-04:
  "show exactly what the game's map view shows"): ``KSPHMIFlight.MapView`` builds, on Unity's thread inside the
  call and at most twice a second, every ``FlightGlobals.Bodies`` entry (radius, ``gravParameter``, sphere of
  influence, atmosphere, ``orbitDriver.orbitColor``, whether its orbit renderer draws, rotation rate, the surface
  directions of longitude 0 and 90 from ``GetWorldSurfacePosition``, the texture ``u`` there from the nearest
  scaled-space mesh vertex, measured once per body and at most two bodies per build), at most 40 vessels (the
  active one, the target, then the nearest; ``MapViewFiltering.CheckAgainstFilter``, ``VesselType`` and situation
  in snake case, the orbit renderer's colour and draw mode; landed ones as a position turning with their body),
  the active vessel's patches from its ``PatchedConicSolver`` (``patches`` while ``activePatch``, then each
  maneuver node's ``nextPatch`` chain: elements, ``StartUT`` / ``EndUT``, ``patchStartTransition`` /
  ``patchEndTransition``, ``closestTgtApprUT``; the colour and dotted material from
  ``PatchedConicRenderer.FindRenderingForPatch``, else ``MapView.PatchColors``), the maneuver nodes (UT and
  ``DeltaV``), the target, ``MapView.PatchColors`` / ``TargetPatchColors``, ``TimeWarp.CurrentRate``, the pause
  and ``PlanetariumCamera`` (focus ``MapObject``, distance, ``camHdg`` / ``camPitch``, field of view, and the
  camera transform's eye, forward and up). Every vector is converted into KSP's inertial frame with
  ``Planetarium.Zup.LocalToWorld(world.xzy)`` (``Orbit.getPositionFromTrueAnomaly`` places a relative position at
  ``world = rel.xzy`` with ``rel = Zup.WorldToLocal(inertial)``, read from its IL), orbits also carry
  ``OrbitFrame.X`` / ``Y``, so the Pi never depends on KSP's angle conventions. The first orbit of a session logs
  ``KSPSerialIO[HMI] map view frame check: |kspPos - planePos| = N m`` (KSP's own position against the reported
  plane: it must be near 0) and every 120 builds ``map view perf: N builds, X ms mean, Y ms max``. The revision
  grows when the text changes. ``KSPHMIFlight.MapCamera`` returns only the camera line, cheap enough for every HMI
  sample. Read only. ``MapViewFormat`` (plain C#) writes text format v1 and is tested by
  ``tools/plugin-shipreport-tests`` against ``hmi-cpp/tests/data/map_view_v1.txt``, generated from the synthetic
  game in ``MapViewSample.cs`` (``map_scenario.py``: Kerbol, Kerbin, the Mun, Minmus, a Mun transfer node).
  ``NumpadRemoteKeys`` adds numpad 6 / 7 (``map=`` / ``focus=``: the scene's FOLLOW GAME / FREE and focus; only
  with ``HmiNumpadRemote`` = 1 since 0.19.37.0).
  Since 0.19.16.0, outside the map (``map=0``) the camera line carries ``framing=map`` and the pose KSP's map view
  opens with instead of the flight camera's: the heading, pitch, distance and focus ``MapView`` saved when the map
  was left (its private ``camHdg`` / ``camPitch`` / ``camDistance`` / ``camFocusTarget``, which ``enterMapView``
  restores; read by reflection, ``PlanetariumCamera``'s own values when missing), put through
  ``PlanetariumCamera.LateUpdate``'s rotation (``AngleAxis(camHdg + Planetarium.InverseRotAngle, up) *
  AngleAxis(camPitch, right)``, the eye at ``back * distance`` in the pivot's scale). Patch lines keep
  ``MapView.PatchColors`` (the renderer's ``patchColor`` read half as bright in the flight view) and a landed,
  splashed or pre-launch vessel has no patches (KSP's map draws no orbit for it).
* ``ShipReportFormat`` writes the text (format version 1, documented in :doc:`hmi`) and has no game types, so
  ``tools/plugin-shipreport-tests`` tests it against ``hmi-cpp/tests/data/ship_report_v1.txt``.
* ``MechJebFormat`` (plain C#) holds the MechJeb report format v1 (:doc:`hmi`, *MechJeb scene*): the keys, their
  kinds and read-only marks, the actions, the report text and the parsing of set values. The same test project
  checks it against ``hmi-cpp/tests/data/mechjeb_report_v1.txt``.

Stage values come from ``DeltaVStageInfo``. The situation and body are the delta-v app's own
(``DeltaVGlobals.fetch.deltaVAppValues``: ``body``, ``situation``), and each stage's delta-v and TWR are picked the
way the app's ``GetSituationDeltaV`` / ``GetSituationTWR`` pick them: ``deltaVatASL`` / ``TWRASL`` for sea level,
``deltaVActual`` / ``TWRActual`` for altitude, ``deltaVinVac`` / ``TWRVac`` for vacuum (0.19.4.0 always read the
"actual" fields, which do not follow a vacuum selection: with Duna vacuum it reported 2328 m/s and TWR 5.15 for the
Kerbal X's Poodle stage that the app showed as 2452 and 5.42). Burn time is ``stageBurnTime`` (fuel flow does not
depend on pressure). Without app values (``DeltaVGlobals`` not ready) the old inference remains: the situation
from ``onDeltaVAppAtmosphereChanged`` or the first stage with thrust, the body from ``thrust / (mass * TWR)``.

The ``kasl=`` line (0.19.4.1) gives each stage's delta-v at Kerbin sea level whatever the app shows: each burn
segment of ``deltaVCalcs`` scales its ``dVinVac`` by the flow-weighted specific impulse of its ``activeEngines`` at
1 atm (``atmosphereCurve.Evaluate(1)``) over their vacuum Isp; KSP keeps propellant flow fixed, so the same masses
burn and delta-v scales with Isp (``ShipMath.AtPressure``, tested with the Kerbal X's engines: 257, 2764 and
631 m/s). When the app's body is the home body the plugin compares it with KSP's ``deltaVatASL`` and logs
``ship report check: stage N Kerbin ASL x vs KSP y`` if they differ by more than 2 m/s.

Stage events (what each stage fires) follow KSP's staging list (``StageManager.Instance.Stages``: each group's
``inverseStageIndex`` and the parts of its icons, symmetry counterparts of grouped icons included), so a part
fires where the player sees it; parts without an icon (a heat shield with staging off) fire nothing. The kind comes
from the modules (engines, launch clamps, decouplers, parachutes, fairings), else from ``Part.stagingIcon``
(``PARACHUTES``, ``DECOUPLER_*``, ``*_ENGINE``, ...). 0.19.4.0 used every part's ``inverseStage`` and missed the
Kerbal X's stage-0 parachute; the root cause was not confirmed in the game, so a part whose staging-list stage
differs from its ``inverseStage`` is logged once (``ship report check: <part> (chutes) staged in 0, inverseStage
N``). Without a staging list (it is built a frame after a change) the parts' ``inverseStage`` is used.

Crew counts only the editor crew manifest's kerbals in parts of the current ship (``PartCrewManifest.PartID``
against ``Part.craftID``), at most each part's capacity: after New, KSP keeps the previous ship's manifest, and
0.19.4.0 reported ``crew=3`` for an empty ship. If no manifest entry matches a part, the manifest's crew capped at
the seats is used (``ShipMath.CrewAboard``).

The facility is ``EditorDriver.editorFacility``, the building the player is in, as for the UDP context
(``HmiContext``). Loading a craft from the other building's tab (``EditorLogic.ShipToLoadSelected`` calls
``EditorLogic.SwitchEditor``, which re-inits the editor in ``VehicleAssemblyBuilding`` or ``SpaceplaneHangar``)
moves the player to that building: kRPC logs ``Game scene switched to ... EditorVAB`` without a KSP scene change,
and both the context and the report then say ``vab``. The Pi shows the SPH static cards only while the facility
is ``sph`` (phase 1).

The build writes ``KSPSerialIO.Hmi.xml`` (XML documentation of the service and procedures) next to the DLL, and
``./ci install`` copies it to ``Plugins/``: kRPC reads it for its service documentation and otherwise warns
``No documentation found for ...KSPSerialIO.Hmi.dll`` at every launch. ``./ci verify`` (*ship report: installed*)
compares both files with the build.

The project targets .NET 4.7.1, not 3.5 like ``KSPSerialIO.dll``: kRPC 0.7.0's assemblies are built for the
.NET 4 runtime (``mscorlib`` 4.0), and KSP 1.12's Unity runs .NET 4.x code. It compiles against the install's
``KSP_x64_Data/Managed`` (the old ``Includes/`` predate the stock delta-v API) and ``GameData/kRPC/KRPC.Core.dll``,
read-only. There is deliberately no ``KSPAssemblyDependency`` on kRPC: kRPC declares no ``KSPAssembly``
attribute, so KSP could refuse to load the DLL even with kRPC installed. The log tag is ``KSPSerialIO[HMI]``
(``ship report rev N: ...`` on each change; a failure is logged once per distinct message).

.. _plugin-camera-channel:

Camera channel
--------------

0.19.26.0 (0.19.28.0: several clients, rendering fixes): the Pi's :ref:`CAMERAS scene <hmi-cameras>` shows what the vessel's cameras see. ``KSPSerialIO.Hmi.dll``
(not kRPC: kRPC's string / bytes calls would share the telemetry connection and Unity's per-frame kRPC budget):

* ``CameraServer`` (static, threads only, never Unity): listens on TCP ``CameraFormat.Port`` (50004, every
  interface, like kRPC) once the first flight scene loads. Up to ``MaxClients`` (4) clients at once (0.19.28.0: in
  0.19.26.0 a new connection replaced the old one and the Pi and the Mac HMI kicked each other out every 3 s; a fifth
  client gets ``v1 status paused reason=too many camera clients (4)`` and is closed, and the HMI backs off). Each
  client has a reader thread, its own request (camera, rate, size, zlib) and a sender thread for its newest list,
  status and frame. Clients asking for the same camera and size share frames. A frame waits in one slot per client
  until the previous one is written; a busy client misses frames, so a slow link lowers its own rate instead of
  queueing. KSP_x64.exe's Windows firewall rule (per program) covers the port like 50000-50002.
* ``CameraStreamer`` (``KSPAddon`` Flight): while a client is connected it lists the active vessel's cameras once a
  second (RPM ``JSIExternalCameraSelector``, HullcamVDS ``MuMechModuleHullCamera*``, ``ModuleDockingNode``,
  ``ModuleGrappleNode``; read by reflection, so neither mod is a dependency) and sends the list when it changes. Only
  while clients ask for cameras (``v1 want id=... fps=N w=W h=H z=1``) it renders them in ``LateUpdate``: one render
  per game frame at most, at most 15 a second in all, the asked cameras taking turns (the one rendered longest ago
  first, each at most at its own rate, only when one of its clients has room for a frame).
* Rendering (0.19.28.0, after "the background is the flight camera's"): private copies of KSP's flight cameras,
  found by name among all cameras, disabled ones too (``Camera 00`` is off in IVA): ``GalaxyCamera`` (at the real
  galaxy camera's position: the skybox cube is centred there), ``Camera ScaledSpace`` and EVE's ``Camera VE
  Underlay / Overlay`` (at ``ScaledSpace.LocalToScaledSpace`` of the part camera's position), ``Camera 01`` (skipped
  on Direct3D from KSP 1.9, as RPM does), ``Camera 00`` and ``FXCamera`` (at the part camera's position), all with
  the part camera's rotation, field of view and aspect, composited in that order over a target cleared to black.
  ``ResetWorldToCameraMatrix`` / ``ResetProjectionMatrix`` after ``CopyFrom`` and before every render: ``CopyFrom``
  copies a custom view / projection matrix (scatterer, Deferred), with which a copy keeps looking where the flight
  camera looks whatever its transform says. Shadow maps are off for these renders (``QualitySettings.shadowDistance``
  0, restored before KSP renders), MSAA off; HDR and the rendering path stay the flight camera's.
* Sky (0.19.30.0, live: "sky black, ground black, only a bluish horizon band"): scatterer draws its sky and
  scattering only for the game's own cameras (its ``SkySphereLocalRenderer.OnWillRenderObject`` checks
  ``Camera.current`` against its near camera; its command buffers sit on Camera 00 / Camera 01), EVE and TUFX hook the
  game's cameras too, so the copies cannot get them without re-implementing scatterer. Instead a plain atmospheric sky
  is drawn over the galaxy layer: an 8 x 8 grid of GL quads (``Hidden/Internal-Colored``, alpha-blended), colour from
  the body's ``AtmosphereFromGround.waveLength`` (scattering ~ 1 / wavelength^4: Kerbin blue, Duna red), brighter at
  the horizon, faded by daylight (Sun elevation) and by altitude through ``atmosphereDepth``.
* Seam across the planet (0.19.33.0, user 2026-12-05: in daylight over Kerbin a straight line with clouds and
  atmospheric tint on one side, plain olive planet on the other, moving with the flight camera). In scaled mode
  (``SkyNode.inScaledSpace``, PQS inactive) scatterer draws the atmosphere as a screen-space pass,
  ``ScaledDepthBufferScatteringContainer.scaledDepthScatteringMR`` with the shared
  ``SkyNode.scaledDepthBufferScatteringMaterial``, whose ``_CameraToWorld``, ``currentVP`` and
  ``_scaledAtmosphereScreenBounds`` ``SkyNode.UpdateGraphicsUniforms`` computes from its own camera (the game's
  ``Camera ScaledSpace``). The ScaledSpace copy drew it with the game camera's rays and rectangle. ``CameraSeamFix``
  (by reflection, no reference to Scatterer.dll): **follow** (default) sets the three values for the copy right before
  its render (scatterer's own ``UpdateScreenBounds``) and writes the saved values back after it; **exclude** switches
  that renderer off for the copy's render only (fallback when members are missing or a call throws); **off** leaves
  it alone. Forced with ``CameraCloudSeamFix`` = ``follow`` / ``exclude`` / ``off`` in the Hmi assembly's PluginData
  ``config.xml`` (``GameData/KSPSerialIO/Plugins/PluginData/KSPSerialIO.Hmi/config.xml``, ``<string
  name="CameraCloudSeamFix">exclude</string>``). KSP.log says once which path runs: ``cameras: cloud seam fix:
  follow|exclude|off (reason)``. EVE's 2D cloud ``HalfSphere`` and its raymarched volumetrics were checked and
  are per camera already (``DeferredRaymarchedRendererNotifier`` gives every camera its own renderer).
* Diagnosis for the next session: once per setup ``cameras: layers alone; GalaxyCamera covers N% mean R G B,
  <path> HDR|LDR clear <flags> near far mask, command buffers N, components [...]; ...``: each copied layer rendered
  alone into a 64 x 36 target cleared to magenta (coverage = pixels it drew) and what scatterer / EVE / Parallax / TUFX
  hang on the game's own camera. The black ground (Parallax terrain) is still to be explained from that line.
* Load control (0.19.30.0, retuned 0.19.32.0): moving averages of the game's frame time with and without a camera
  render give the overhead per render; the render rate is capped at ``200 ms / overhead`` a second (2-15; 80 ms
  before), and the size falls back to 640 px wide when the overhead passes 35 ms or the clients' links are busy for
  half the due frames (back after 30 s under 25 ms and 20 %). 0.19.30.0 fell back above 14 ms, but a 960 x 540
  render costs the live game 15-27 ms (deferred rendering, scatterer), so it flipped to 640 x 360 every minute and its
  cap held ~5 fps (user, 2026-12-04: "asked 8, ~6 fps, the HMI shows 640x360"). The perf line adds ``rate cap N/s,
  size as asked | reduced``; the HMI's SIZE row shows ``640x360 OF 960x540`` (warning colour) while reduced.
* Pipeline (0.19.32.0): up to 3 frames between render and send, each rendered into its own target of a ring; a
  slot is free again when its read-back lands, so a new render starts while earlier frames wait for the GPU (40-80 ms)
  or encode. 0.19.30.0 rendered only after the previous read-back (one frame in flight). A client keeps the newest
  finished frame (a newer one replaces an unsent older one; frames may finish out of order). Read-back copies, RGB565
  and zlib buffers come from a pool (1-2 MB a frame otherwise fed Mono's stop-the-world collector).
* Never touched: ``Camera.main``, the ``MainCamera`` tag (the copies are ``Untagged``), ``FlightCamera``,
  ``InternalCamera``, input or raycasts. The copies are disabled (Unity never renders them on its own; ``eventMask``
  0), rendered only by ``Camera.Render()``, and destroyed with their GameObjects when no client streams and when the
  flight scene closes (``OnDestroy``).
* Read-back: ``AsyncGPUReadback`` in the target's own layout (no GPU conversion); ``B8G8R8A8_*`` targets are
  swapped to RGB on the pool thread (``CameraFormat.Rgb565(..., bgra)``); ``ReadPixels`` only without async support.
  The perf line's read-back time is latency (frames until the GPU hands the picture back), not work on Unity's
  thread. RGB565 (top row first) and zlib run on a pool thread, never on Unity's. zlib is ``CameraFormat.Zlib``
  (0.19.32.0), plain managed code: greedy LZ77 on pixel boundaries (4-byte hash, 32 KB window) with dynamic
  Huffman codes, cut into 1-4 strips (a quarter of the logical cores) encoded in parallel, each ending in an empty
  stored block (zlib's sync flush) so they simply follow each other. Mono's ``DeflateStream`` ignored
  ``CompressionLevel.Fastest`` (21-44 ms per 960 x 540 frame live); the new encoder measures 5.4 ms single-threaded,
  3 ms in 4 strips on a synthetic 960 x 540 frame under .NET 8 (same size as .NET's own zlib at its fastest level).
* Log (tag ``KSPSerialIO[HMI]``): ``cameras: listening on TCP 50004 (up to 4 clients)``, ``cameras: client ... (N
  connected)`` / ``client ... gone (why), N left`` / ``refused``, ``cameras: rendering with <cameras copied>; target
  <graphics format>, colour space, Camera 00 <rendering path> HDR|LDR clear <flags>, <graphics API>`` once per setup,
  ``cameras: <why paused>`` once per reason, and once a minute while streaming ``cameras perf: N frames in T s (F
  fps), render X ms (max Y), read-back latency R ms (async|ReadPixels), encode E ms (pool thread: RGB565 C, zlib Z in
  N strips), K KB per frame, S KB/s sent; game frame A ms with a render, B ms without (n / m frames); mean colour of
  the last frame R G B; rate cap N/s, size ...; pipeline up to D frames, full P times``: the
  render time is the CPU side on Unity's thread; A - B is the whole cost of a camera frame (GPU included); the mean
  colour tells a colour mix-up (an all blue / black picture) from the log.
* Measured live with 0.19.26.0 (user, 2026-12-04, one camera at 640 x 360, before the shadow / matrix changes):
  6.5-7.1 fps, render 2.6-3.2 ms, read-back latency 48-69 ms, encode 4-8 ms, 9-46 KB per frame, game frame +9 to
  +17 ms on rendered frames (43.9 against 34.6 ms). The GPU side of the extra scene render dominates: shadow maps are
  now skipped; read the next perf line before raising rates.
* Format v1 (``CameraFormat``, plain C#, tested by ``tools/plugin-shipreport-tests`` ``Cameras`` against
  ``hmi-cpp/tests/data/camera_stream_v1.txt``, also read by the HMI and kspsim): see the class comment and
  :ref:`CAMERAS scene <hmi-cameras>`.


Editor serial ownership
-----------------------

From 0.19.5.0 ``EditorSerialLink`` owns the common transport in the editor, alongside the flight-only owner
``KSPSerialIO``. Discovery and reopens stay on the supervisor thread; Unity sends neutral telemetry and routes
only fresh SAS/RCS press events to ``EditorNavigation``. ``KSPSerialIO.Hmi`` subscribes on its main-thread addon
and requests the stock editor screen; it remains the only assembly referencing kRPC. The main assembly exposes
only a plain C# event. The port closes on leaving the editor, and packet/control/button state is cleared before
the next scene. See :doc:`hmi` for the optional editor report fields and the retained Apollo/Classic skins.
