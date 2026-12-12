Simulator (testing without KSP)
===============================

``tools/kspsim`` stands in for KSP and both mods, so the Arduino panel and the Raspberry Pi HMI can be tested
without starting the game:

.. code-block:: text

   kspsim (PC) --- KSPSerialIO protocol, USB serial ------------ Arduino UNO R4 (unchanged firmware)
               \-- kRPC protocol, TCP 50000/50001 on the LAN --- Raspberry Pi HMI (unchanged code)

Both sides run the code they run with the game: the board gets the same handshake and 214-byte ``VesselData``
every 200 ms (the plugin's default ``refresh``), and the Pi's ``KrpcSource`` talks to a server that answers
the kRPC protocol (version 1, krpc 0.7 client). Nothing has to be reconfigured: the Pi already points at the
PC on port 50000. KSP must be closed (it owns the serial port and the kRPC ports); the simulator checks.

Running it
----------

.. code-block:: bash

   ./ci sim                      # window; first Arduino USB port; kRPC on all interfaces
   ./ci sim --port COM5          # a given serial port
   ./ci sim --no-board           # only the Pi        (--no-krpc: only the board)
   ./ci sim --headless           # no window, one status line every 2 s
   ./ci sim --node 250,900       # a 250 m/s prograde maneuver node 900 s ahead (the HMI's dashed orbit)
   ./ci sim --scene vab --ship heavy  # start in the VAB with a sample editor ship (KSPHMI service)
   ./ci sim --redux-orbit        # also answer KSP 2 Redux's KSP2ORB1 orbit report on UDP 50003
   ./ci sim --docking            # a targeted docking port approaching (the HMI's DOCKING scene)
   ./ci sim --scenario mun_transfer --web-port 8090   # an HMI scenario and the web control page
   ./ci test_sim                 # tests, also part of ./ci verify
   ./ci deploy_sim_web --install # kspsim on the Raspberry Pi as kspsim-web.service (see below)

kspsim is **standard library only**: its kRPC wire codec is ``tools/kspsim/krpcproto.py`` (the KRPC.proto
messages, proto3 encoding), not the krpc package's generated ``KRPC_pb2`` and ``google.protobuf``. Any
``python3`` 3.9 or later runs it, the Pi's own included; the krpc package stays a test dependency (the stock
client drives the stand-in in ``test_kspsim.py``, which also checks byte equality with ``KRPC_pb2``).

The first time Python listens on the LAN, Windows asks whether to allow it: allow it on **private** networks,
or the Pi cannot connect.

The window
----------

* **Game**: *Flight*; *Space center* (the board gets no telemetry and goes idle, the HMI shows
  ``NOT IN FLIGHT``); *KSP closed* (kRPC ports closed: the HMI shows ``OFFLINE`` and reconnects when the
  game "starts" again). *HMI skin* (``config`` / ``classic`` / ``apollo`` / ``steampunk`` / ``ksp1`` / ``ksp2`` / ``terminal`` / ``bit8`` / ``bit16``, or ``--skin``) adds
  ``skin=<name>`` to the UDP 50002 context reply: the Pi HMI switches its look at once (``config`` sends no
  field, as KSPSerialIO, so the HMI's own setting decides). Changes are logged as ``HMI skin ...``. A change
  of this field also releases a skin chosen with a key on the HMI (the latest request wins, :doc:`hmi`).
  *VAB ship* picks what the ``KSPHMI`` kRPC service (``KSPSerialIO.Hmi.dll`` in the game) reports in the VAB and
  SPH: ``kerbal_x`` (330 m/s short of a Mun landing), ``pending`` (delta-v not computed yet), ``heavy`` (launch
  TWR 0.74, sandbox: no funds), ``empty`` (no parts, as after New: the Pi shows EMPTY CRAFT) or ``none`` (no service, as without the DLL: the Pi keeps its VAB cards). Each
  choice is a new revision; outside the editor scenes the service answers kRPC's "not available in game scene"
  error. Same as ``--ship`` / ``Simulator.set_ship``; the samples are in ``tools/kspsim/ships.py``.
* **Scenario** loads a new vessel, as switching vessels in KSP does (the HMI re-opens its streams):
  on the pad, an 80 x 250 km orbit, a sub-orbital arc falling back through the atmosphere, an escape
  trajectory (hyperbolic, the HMI shows ``Escape``).
* **Time warp** 1x to 1000x, or *Pause* to hold every value still.
* **Set the current vessel**: apoapsis, periapsis (km), inclination, position on the orbit (degrees from
  the periapsis: 0 = at Pe, 180 = at Ap), name and stage fuel. *Apply* moves the same vessel onto that orbit
  (no vessel switch) and it keeps flying from there; impossible requests (Ap below Pe, a point under the
  surface, beyond the sphere of influence) are refused with the reason. *Read current* fills the fields
  from the vessel, to change one value and keep the rest.
* **Maneuver node**: prograde, normal and radial-out delta-v (m/s) and the time to the node (s); *Create /
  update node* and *Delete node* change what kRPC ``Node`` / ``Node.orbit`` answer at once (the HMI's dashed
  orbit and NavBall node marker follow within about 2 s), and the tab shows the node's dV, T- and the
  predicted Ap/Pe after the burn. ``--node DV,SECONDS`` creates one at start. Changes are logged to
  ``build/kspsim.log`` (``maneuver node created / updated / deleted``).
* **Manual values**: tick *Manual mode* and the physics freezes; every value the board and the HMI receive
  (altitude, vertical / orbital / surface speed, Ap, Pe, times to Ap / Pe, inclination, eccentricity, period,
  semi-major axis, true anomaly, G, situation) starts from its current value and is sent exactly as typed,
  even when the set makes no physical sense. ``inf`` and ``nan`` are accepted, to test how the screens cope;
  the board never receives them (VesselData carries 0, as the plugin would). Untick to resume the physics
  from where the vessel was. Without manual mode every value comes from the flight model, so they change
  as the vessel moves (on the 80 x 250 km orbit the vertical speed swings between about +250 and -250 m/s).
* On the pad the apoapsis is about 0 m and the periapsis about -598 km: that is the "orbit" of a point
  turning with the surface, and KSP shows the same values.
* **Controls**: while ControlPackets arrive the board drives the vessel and the window only mirrors what it
  sends (throttle, SAS, RCS, lights, gear, brakes, action groups, pitch/roll/yaw). Without the board, or
  3 s after it goes quiet, the window's own throttle, switches, STAGE button and *Stick (hold)* buttons
  (pitch / yaw / roll at full deflection while held) take over. The *Vessel* box shows the attitude
  (pitch, heading, roll) and what steers it: the launch guidance, SAS off, or the SAS mode and its error.
  *Use the board's throttle* (on by default; ``--no-board-throttle``) can be unticked: the engine then
  follows the window's slider while everything else still comes from the board. A throttle axis that
  does not rest at 0 % (the panel's reads about 19 %) otherwise keeps the engine burning, as it would in KSP.
* **Game state / LEDs** tab: what KSP reports as active in ``VesselData.ActionGroups`` (SAS, RCS, lights,
  gear, brakes, abort, action groups 1-10) and the SAS mode (the icon of the SAS matrix screen). Change it as
  keys in the game would, without touching the board: the SAS, RCS and group 1 LEDs follow. The board's
  bits are applied the way KSPSerialIO 0.19.3.14 does: a change of the SAS / RCS bit is one button press and
  toggles the state (the board flips its bit on each press), the other bits set their level when they change,
  and the first packet of a link only seeds them. So a state changed in this tab survives the keep-alives and
  the next board press still toggles it (see :doc:`firmware`, *Feature status*).
  The *caution / warning triggers* pin G force, stage fuel and ``MaxOverHeat`` (overheat is sent, but the
  firmware does not use it) over the flight model and manual mode; the firmware thresholds are shown next
  to them, and a line below says which LEDs the board should light with the values it is receiving.
* **Board tests** tab: one button per LED matrix screen sends a ``DisplayCommand`` (id 2), which forces that
  screen for 4 s (*Keep it* repeats it every 3 s; *Automatic* hands back). *Pause telemetry* stops every frame
  to the board: it should go idle after 2 s (its last packet arrives about 2 s into the pause) and reset
  itself after 30 s; the link then reconnects and ends the pause. Untick earlier and the next ``VesselData``
  reconnects it. *Bad checksum* and *wrong size* frames should raise ``rx_bad_cs`` and ``rx_bad_size`` in the
  next DebugPacket; *Re-handshake* repeats the handshake on the open port. The event list shows what was sent
  and what the board reported (counters that grew, a reboot and its cause), and the matrix picture is the one
  in the last DebugPacket.
* Link panels: board state, packets each way, bad frames, the board's DebugPacket decoded (uptime, loops,
  loop and send maxima, receive counters, reset cause, flags); the kRPC clients connected with their calls
  and streams.

The flight model
----------------

``physics.py`` is deliberately small: a planar orbit around Kerbin (real radius, gravitational parameter,
rotation and 70 km atmosphere), RK4 integration, exponential air density with drag, a rotating surface to
stand on and land on, and three identical stages of about 4.8 km/s each. The STAGE bit stages on its rising
edge, like the plugin.

Attitude is a full 3D orientation (the vessel's forward and top axes in the inertial frame) even though the
orbit is planar. The rule for what points the vessel and its engine:

* Until the vessel is **steered** it follows a fixed ascent guidance (straight up, a gradual turn to the
  horizon by 45 km, then prograde), so a launch needs only the throttle: full throttle from the pad reaches
  orbit unattended. The vessel becomes steered, until the next scenario load, as soon as SAS is on (game
  state) or a pitch / yaw / roll input exceeds 5 % (board axes or the window's stick buttons).
* Once steered, the engine thrusts along the nose. Only the part in the orbital plane acts, so a normal or
  anti-normal burn changes nothing but the attitude (the inclination is reported, not modelled).
* **SAS on** slews to the selected mode's direction at up to 20 deg/s, accelerating and braking at 20 deg/s2
  (a 180 degree turn takes about 10 s), and keeps the roll. Stability assist stops the rotation and holds.
  Prograde / retrograde follow the NavBall speed mode (``speed_mode`` 0 orbit, 1 surface, 2 target:
  ``relative_*``); normal (south for these eastward orbits, as ``TransformDirection``) and radial follow that
  prograde. Target / anti-target use ``target_*`` and maneuver uses the node's burn vector; without a target or
  node they hold. Mode numbers are ``Simulator.sas_mode`` 1-10 (KSP ``AutopilotMode`` + 1), mapped to the kRPC
  ``SASMode`` enum by ``Control.get_SASMode``.
* **Stick input** (overrides SAS while held, as in KSP) applies 40 deg/s2 per full axis; without SAS the
  rotation is damped (about 27 deg/s at full input, stopping within 2 s after release). Landed, the attitude
  turns with the surface; on rails (a tick longer than 10 s) there is no rotation and SAS snaps to its
  direction.
* ``Vessel.report()`` gives pitch / heading / roll relative to the surface (NavBall); kRPC's
  ``Flight.rotation`` is ``attitude_rotation`` of them (vessel axes right, forward, down in the surface
  frame up, north, east) and VesselData carries them in ``Pitch`` / ``Roll`` / ``Heading``, with
  ``ProgradePitch/Heading`` (speed-mode prograde), ``NormalHeading``, ``ManeuverPitch/Heading`` and
  ``MNTime`` / ``MNDeltaV`` (node) and ``TargetPitch/Heading`` / ``TargetDist`` / ``TargetV`` as the plugin
  fills them. SAS on/off, mode changes, "on target" (within 1 degree) and the switch from guidance to
  steering are logged to ``build/kspsim.log``.

SAS, RCS, lights, gear, brakes, abort and the custom action groups go into ``ActionGroups`` from the game state
(above), which is what the board's LEDs show.

For the HMI's cockpit panel the kRPC server also answers the ``Control`` properties without a board bit (reaction
wheels, solar panels, antennas, radiators, cargo bays, intakes, stage lock: ``Simulator.panel``), which systems
are fitted (``Parts`` lists from ``Simulator.fitted``: reaction wheels, solar panels, antennas and lights by
default), two parachutes (``Simulator.chutes``, kRPC ``ParachuteState``; ``SafeState`` safe below 250 m/s, risky
below 500 m/s in the atmosphere, unsafe above 70 km), ``Control.Parachutes``, ``Get/SetActionGroup``,
``set_SpeedMode``, ``Part.Stage`` / ``Part.Title`` for the next stage and ``SpaceCenter.WarpRate``.

For the HMI's MechJeb scene it serves ``KSPHMIFlight.MechJebRevision`` / ``MechJebReport`` / ``MechJebSet`` /
``MechJebAction`` from a simulated MechJeb (``tools/kspsim/mechjeb.py``, ``Simulator.mechjeb``): the report starts
byte for byte as the shared fixture ``hmi-cpp/tests/data/mechjeb_report_v1.txt`` (revision 42) and every changed
value is a new revision. ``MechJebSet`` answers like the plugin: ``unknown key``, ``read only`` (``ascent.enabled``,
``status``, ``t_minus``, ``classic.auto_turn_start_altitude``), ``invalid value`` (not a finite number, a flag
other than 0/1, a path or stage out of range) or ``ok``. Actions change ``ascent.enabled`` / ``status`` (the
timed launches also start a 30 s ``t_minus``, which ``abort_timed_launch`` clears). ``MechJebSim.set_state``
switches to ``missing`` or ``nocore`` (then every call answers ``unavailable``).

Not modelled: flight around other bodies (the Mun and Minmus are targets, encounters and Tracking Station entries only) and sphere of influence changes, torque from RCS or reaction wheels (one fixed
rotation rate), real targets (``target_*`` values only), electric charge use beyond a slow drain. A maneuver node has a fixed UT (it
counts down) and prograde / normal / radial-out delta-v; its ``Node.orbit`` is the reported state coasted to
the node by 3D Kepler propagation (``physics.propagate3``) plus that delta-v along KSP's node axes.

Extending it
------------

* Every value sent comes from ``Simulator.reported()`` (the flight model's ``Vessel.report()``, overlaid with the
  manual values, then the game state (``action_groups``, ``sas_mode``) and the forced values). A new reported
  value goes into ``REPORTED_FIELDS`` and ``report()``; the window's manual panel picks it up by itself.
* Board-side test packets (``display_frame``, ``bad_checksum_frame``, ``decode_debug``) and the firmware
  thresholds (``GCAUTION`` ... ``LINKRESET_S``) are in ``arduino.py``; keep them in step with ``KSPIODemo9.ino``.
  ``BoardLink._session`` takes any object with ``read``/``write``, so ``test_kspsim.py`` runs it against a
  fake board.
* A new HMI value read through kRPC: add the procedure to ``KrpcServer._space_center`` (names and types are
  in the krpc client stubs, ``krpc/services/spacecenter.py``) and to ``test_hmi_client_end_to_end``.
* A new ``VesselData`` field or packet change: ``VESSEL_DATA`` / ``VESSEL_FIELDS`` in ``arduino.py`` mirror the
  firmware struct; ``test_sizes_match_the_firmware`` fails when they drift.


Editor modes
------------

``./ci sim --scene vab --editor-mode construction|actions|crew|cargo`` serves the selected VAB mode through the
existing KSPHMI report. The window's editor-mode and action-group selectors update its revision. In the editor
the board still receives a neutral 5 Hz heartbeat: SAS advances and RCS reverses the four modes, while stage,
axes and action-group levels leave simulated flight controls unchanged. A new serial link seeds retained bits
instead of treating them as presses. Reports include sample named stage components, actions, seats and inventory
data shared with ``hmi-cpp/tests/data/editor_report_v1.txt``. The scene switch resets the input baseline.


HMI coverage
------------

Every procedure the HMI calls (``hmi-cpp/src/telemetry.cpp`` and ``krpc.cpp``) is answered, with synthetic data or
the shared fixtures in ``hmi-cpp/tests/data``, never the game's own art or saves. The control page's *What kspsim
served* table lists every procedure called with its call and error counts (``KrpcServer.stats``): an error there
is a gap to fill. The audit of 2026-12-04 (native ``ksphmi`` against each scenario and scene) found these missing
and added them:

==========================  ==============================================================================
Service                     Added
==========================  ==============================================================================
KRPC                        ``Paused`` (the stream-silence probe; the control page pauses the clock)
SpaceCenter                 ``Stage`` TWR, burn time, start/end mass, thrust and Isp (STAGING); ``Satellites``
                            (Mun, Minmus) and both moons' bodies and orbits; ``Vessel.Type``, ``Crew``,
                            ``CrewCount`` and ``CrewMember`` trait/experience (EVA kerbal card); ``Camera.Mode``
                            (the map key); warp mode and rails/physics factors with their setters (the , . /
                            keys); outside flight too: ``UT``, ``Funds``, ``Science``, ``Reputation``,
                            ``ContractManager.ActiveContracts`` and ``Vessels`` (a synthetic six-vessel fleet for
                            the Tracking Station)
KSPHMIFlight                ``RemoteKeys`` / ``SceneSteps`` (the numpad remote, pressed from the control page;
                            the plugin serves real keys only with ``HmiNumpadRemote`` 1, off by default);
                            ``Descent`` live from the flight model in the descent scenario (fixture fields, the
                            synthetic terrain's signature so ``TerrainTile`` tiles belong to it); ``MapView`` /
                            ``MapCamera`` pick a fixture per scenario (pad, suborbital, Mun)
                            ``Scansat*`` (the SCANSAT scene, ``tools/kspsim/scansat.py``): the shared report
                            fixture, a synthetic site readout, maps drawn in SCANsat's projections from made-up
                            terrain on a worker thread (``pending`` meanwhile) and the target actions;
                            ``--no-scansat`` answers as a game without SCANsat, ``--scansat-target-off`` as the
                            plugin with ``HmiScansatTarget`` 0
KSPHMIBodies (new)          ``Revision``, ``List``, ``Look`` (512 x 256), ``Details`` / ``DetailPart`` (1024 x 512
                            PNGs, Kerbin's sea as the gloss alpha, 512 x 256 ``BODY#normal`` maps), ``Relief``
                            (256 x 128 heights), all made from the HMI's own bundled illustrations
                            (``hmi-cpp/assets/bodies``) as described below; ``Clouds`` (no layers: the
                            illustrations have their clouds painted in), ``GameArt`` / ``GameArtPart`` (the atlases of
                            ``tools/gameart/synthetic_atlas.py``, ``game_art_v1.txt``); ``tools/kspsim/bodies.py``
==========================  ==============================================================================

Already served before: KSPHMI (editor report, ``Press``), the rest of KSPHMIFlight (contracts with
``finish_contract``, terrain tiles, vessel shape/state, wireframe, 3D model, MechJeb report/settings/actions,
rendezvous planner readouts and actions, throttle and keyboard axes), the SpaceCenter flight subset, maneuver nodes, Mun encounters and the UDP 50002
scene context. Not modelled: a Sun above Kerbin (Kerbin is the root body), real terrain or art.

**Facility commands** (plugin 0.19.34.0, :doc:`hmi` "Facility commands"): the context port also answers the touch
screen's ``KSPHMI/1 GO <nonce> <target>[ confirm]`` as KSPSerialIO does (``tools/kspsim/facility.py``, the same
fixture as the plugin's tests) and moves the simulated scene: a building opens its scene, LAUNCH PAD / RUNWAY only set
``launch_dialog``, SPACE CENTER leaves a dialog, the editor or the Tracking Station. ``Simulator.facility_commands``
(off = the plugin's ``HmiSceneCommands`` 0) and ``editor_unsaved`` (the first SPACE CENTER from the editor answers
``unsaved``) model the plugin's guards. ``launch`` (plugin 0.19.36.0, :doc:`hmi` "Launch from the editor") from
``vab`` / ``sph`` with ``confirm`` loads the ``pad`` physics scenario and switches to ``flight`` (no runway in the
physics: the SPH launches to the pad too); ``editor_dialog`` (``busy dialog``), the ``empty`` sample ship
(``refused empty_craft``) and a missing ``confirm`` (``refused confirm_required``) give the plugin's refusals, from the
shared fixture ``tools/plugin-shipreport-tests/launch_command_v1.txt``.

**Body looks from the HMI's own art** (2026-12-04; the procedural 64 x 32 noise maps before it looked like a blocky
noise planet on the Pi). ``tools/kspsim/bodies.py`` unwraps each body's bundled illustration
(``hmi-cpp/assets/bodies/<key>.bmp``, our own generated art) into an equirectangular map: the front hemisphere as
MAP VIEW's ``equirect_from_disc`` does (the disc's inner 63 degrees), the back as the same disc turned half round
the axis through longitude 90 (no mirrored continents), blended over 15 degrees at longitude +/-90; the
illustration's light (ambient + Lambert from the upper left, fitted to ``kerbin.bmp``) is divided out. Kerbin's
clearly blue texels are the sea (gloss alpha); the relief and normal maps follow the art's coasts (land rises
inland, sea floors fall away, clouds left out of the decision) with the art's texture as fine bumps; airless bodies
get gentle relief from brightness. No cloud layer: the illustrations have clouds painted in. The maps take about
10 s of pure Python on the PC (more on the Pi), on a background thread started by the first ``KSPHMIBodies`` call;
each body is listed when ready (``Revision`` bumps, as the plugin's capture) and the result is kept in
``~/.cache/kspsim/bodies-<crc>.json`` (``$KSPSIM_BODIES_CACHE``; the crc covers ``bodies.py`` and the BMPs).
The HMI caches the simulator's art apart from the game's (``docs/hmi.rst`` "Pi screen source").

Scenarios
---------

``tools/kspsim/scenarios.py`` holds ready-made situations; ``--scenario NAME`` starts in one and the window's *HMI
scenario* box and the web control page switch at runtime. Each first resets the world (no node, no target, a ship
with Jebediah, all contracts active, no pending events, 1x warp, running), then sets up:

=====================  ========================================================================================
``pad``                Kerbal X on the pad, engines off (the pad's MAP VIEW fixture)
``ascent``             full throttle off the pad; the launch guidance flies toward orbit
``orbit``              80 x 250 km orbit (the default)
``mun_transfer``       100 km circular orbit, the Mun targeted, an ~841 m/s prograde node placed so the coast
                       meets the Mun's sphere (ORBIT's encounter, closest approach, SOI change)
``descent``            suborbital fall: live ``Descent`` report and synthetic ``TerrainTile`` ground (DESCENT)
``eva``                Valentina Kerman on EVA by the pad (the kerbal card)
``contracts``          orbit; contract 2101 completes after 8 s and 2103 fails after 16 s (the HMI's popups)
``suborbital``,        the flight model's other starts, without a descent report
``escape``
``space_center``,      facility scenes (UDP context): the Space Center, the VAB with the Kerbal X editor report,
``vab``,               the Tracking Station (career values, fleet, Mun and Minmus) and the Astronaut Complex
``tracking_station``,
``astronaut_complex``
=====================  ========================================================================================

Other modules add their own with ``scenarios.register(name, title, apply, group="flight", hmi_scene=...,
description=...)``; ``apply(sim)`` runs after the reset. The names ``docking`` (DOCKING scene) and ``cameras``
(CAMERAS scene) are reserved for that (``scenarios.HOOKS``); the control page lists them as not installed until
their modules register them.

Web control page
----------------

.. figure:: images/readme-kspsim-web.png
   :alt: kspsim web control page with scenarios, simulation state and flight controls
   :width: 90%

   The control page (``--scenario mun_transfer --web-port``, Chrome headless, dark mode).

``--web-port PORT`` (``--web-host``, default all interfaces) serves ``tools/kspsim/webcontrol.py``, a standard
library HTTP page without external scripts: scenarios, pause/resume, time warp, scene, throttle, STAGE, SAS/RCS
and the other game flags, SAS mode, the Mun as target, a maneuver node, contract completion or failure, the HMI's
numpad remote (scene steps, side/system views, map keys), every HMI skin by name and ``config`` (all sent as
``skin=`` on the context channel, the one in force highlighted; the numpad skin keys 1-5 remain as the API action
``remote`` with key ``skin``, not as buttons, because a key would hold until the context value changes), the VAB ship; and what is going on: the
vessel, pending events, the kRPC clients connected (name, address, calls, streams) and every procedure served.
``GET /api/state`` and ``POST /api/action`` (``{"action": ..., "value": ...}``) are the same as JSON for scripts.
POSTs must be same-origin JSON. There is no PIN: the page drives the simulator only, never the game; use
``--web-host 127.0.0.1`` where the LAN must not reach it. It links to the browser HMI on the simulator
(``--hmi-url``, default ``https://{host}:8443/?game=sim``).

On the Pi: kspsim-web.service
-----------------------------

The simulator also runs on the Raspberry Pi as a user unit, beside the Pi's own HMI (which follows the game PC
unless its *Pi screen* switch below says SIMULATOR) and its other web services (8080 TV control, 8443 ``ksphmi-web``, 50380 mailbox):

.. code-block:: bash

   ./ci deploy_sim_web --install   # once: copy, check, install and enable tools/systemd/kspsim-web.service
   ./ci deploy_sim_web             # later updates (interactive only, under the Pi's deploy lock)

* Priority: the unit runs at ``Nice=15``, the idle I/O class and low CPU/IO weights, because ``ksphmi`` has top
  priority on the Pi (user, 2026-12-05); a busy simulator yields to the Pi's own screens.
* Code: ``tools/kspsim`` and ``hmi-cpp/tests/data`` in the repository's layout under ``~/.local/lib/kspsim``
  (``kspsim.next`` is loaded with the Pi's ``python3`` and every scenario applied before it replaces the old copy,
  kept as ``kspsim.prev``). Log ``~/dev/run/kspsim/kspsim.log`` (``KSPSIM_LOG``) and the journal
  (``journalctl _SYSTEMD_USER_UNIT=kspsim-web.service``).
* Ports: control page **8090**, kRPC **50010/50011**, scene context **UDP 50012**, never the game's 50000-50002.
  Nothing on the Pi needs installing: no krpc or protobuf package.
* Links: ``http://kspKontrollerPi.local:8090/`` (control page) and ``https://kspKontrollerPi.local:8443/?game=sim``
  (the browser HMI on the simulator).
* ``?game=sim`` makes ``ksphmi_web.py`` (``--sim-address``, ``--sim-ports``, ``--sim-web-port``; ``--no-sim``
  refuses it) report the simulator's ports in ``/api/session`` and bridge the page's ``/ws/sim/tcp/PORT`` and
  ``/ws/sim/udp/PORT`` sockets to kspsim instead of the game PC; the HMI's fixed context port 50002 maps to 50012.
  **Decision (2026-12-04): a simulator session is not read-only and needs no PIN**, because its commands only
  reach kspsim; the game PC's read-only rules and PIN are unchanged, and ``/ws/`` never reaches the simulator nor
  ``/ws/sim/`` the game. The page's badge then reads *SIMULATOR* and opens the control page.
* **Pi screen: GAME / SIMULATOR** (user, 2026-12-04): the page's header switches the Pi's own screen
  (``ksphmi.service``) between the game and this simulator, live. kspsim runs with ``--pi-source-file
  ~/dev/run/ksphmi/source.toml``; the ``pi_screen`` action (``{"action": "pi_screen", "value": "game"|"sim"}``)
  writes ``source = "..."`` there atomically, and ``/api/state``'s ``pi_screen`` shows the requested choice and
  what ksphmi applied (``source.applied``: "showing SIMULATOR", "switching...", or "ksphmi has not answered").
  Without the option the page has no switch. Details: ``docs/hmi.rst`` "Pi screen source".
* A desktop HMI (Mac, PC) can follow the Pi's simulator too with ``[krpc] address`` the Pi and ``rpc_port = 50010``,
  ``stream_port = 50011``; its scene context still asks 50002, so facility screens need the browser HMI.
