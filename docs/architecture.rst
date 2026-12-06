System architecture
===================

KSPKontroller has three production projects: the Arduino panel firmware, the KSPSerialIO game mod
(with its kRPC extension ``KSPSerialIO.Hmi.dll``), and the C++ HMI that runs on a Raspberry Pi with one
landscape monitor or two portrait monitors (a touch screen and a main screen). The game is the authority for
vessel state. The panel supplies physical control input over serial. The HMI presents telemetry and, through
its touch screen, sends commands of its own: cockpit-panel controls through kRPC, MechJeb settings and
actions through the ``KSPHMIFlight`` service, and Space Center facility commands (including LAUNCH) on the
scene context port. Every HMI command path is confirmed by the game's next reply, never assumed.

System boundary
---------------

.. uml:: diagrams/system_components.puml
   :caption: Production components and their communication boundaries.

There are two independent telemetry paths. KSPSerialIO samples KSP into a fixed-size serial packet for
the Arduino. The HMI obtains richer data directly from the separate kRPC mod. It does not decode the
Arduino packet or depend on the Arduino being plugged in. KSPSerialIO also supplies a small UDP scene
context service, because kRPC's active vessel alone cannot identify Space Center building dialogs. The same
port accepts facility ``GO`` commands from the touch screen, but only when ``HmiSceneCommands`` is 1 in the
plugin's ``config.xml`` (off by default). ``KSPSerialIO.Hmi.dll`` adds three kRPC services that serve what
stock kRPC lacks: ``KSPHMI`` (VAB/SPH ship report, editor scene), ``KSPHMIFlight`` (MAP VIEW, vessel
model and wireframe, cameras, contracts, descent terrain, MechJeb) and ``KSPHMIBodies`` (planet looks for
MAP VIEW and the waiting screens).

.. list-table:: Runtime ownership
   :header-rows: 1
   :widths: 23 32 45

   * - Project
     - Owns
     - Does not own
   * - ``arduino-sketch/KSPIODemo9``
     - Pin sampling, button debounce, control packets, LEDs, matrix and board recovery.
     - KSP vessel state or the Pi display.
   * - ``KSPSerialIO``
     - Serial transport, Unity-side telemetry and control application, scene context.
     - The kRPC server, which is a separate mod.
   * - ``KSPSerialIO.Hmi.dll``
     - The ``KSPHMI``, ``KSPHMIFlight`` and ``KSPHMIBodies`` kRPC services; facility and launch commands.
     - The kRPC server itself, or the serial link.
   * - ``hmi-cpp``
     - kRPC client, immutable display snapshots, instrument geometry, skins, one or two screens, touch
       input and the commands the touch screen sends. Also built for WebAssembly (browser HMI) and iOS.
     - Arduino switches, or any vessel state it has not read back from the game.
   * - ``tools/kspsim`` (development support)
     - Simulated vessel state, Tk test GUI, web control page and stand-ins for both host protocols,
       the HMI's kRPC services and the facility commands. Also runs on the Pi (``kspsim-web.service``).
     - Unity, real flight physics, the Pi's drivers or hardware timing.

Deployment views
----------------

.. uml:: diagrams/deployment.puml
   :caption: Physical deployment in the game setup.

The mod is a .NET Framework 3.5 assembly loaded by Unity/Mono. Its serial library is
``PsimaxSerial.dll``. The firmware is built for the UNO R4 WiFi's Renesas RA4M1. The Pi runs the
``ksphmi`` C++17 executable under a systemd user service; its output can use SDL kmsdrm/OpenGL or
fall back to Linux fbdev. With both HDMI connectors connected, one ``ksphmi`` process opens two
full-screen windows: the 15.6in touch panel on ``HDMI-A-1`` (a 1080x1920 portrait canvas) and the 16in
main panel on ``HDMI-A-2`` (1680x2520 portrait), each with its own renderer, ``Canvas`` and ``Display``.
With one monitor it draws one landscape screen. The Pi also serves the browser HMI
(``ksphmi-web.service``, HTTPS 8443) and can run the simulator (``kspsim-web.service``, control page on
8090). Configuration and deployment commands are in :doc:`building` and :doc:`hmi`.

.. uml:: diagrams/deployment_desktop.puml
   :caption: Development deployment when KSP, the panel and the Pi are unavailable.

The Docker desktop runs the real Tk test app and C++ executable on a virtual X11 screen. noVNC
transports their pixels and user input to the browser. It is not a web rewrite of the HMI. Both apps
share container loopback; only browser port 6080 is published on the host's loopback address.

Data paths
----------

Panel input to vessel
~~~~~~~~~~~~~~~~~~~~~

#. Firmware samples enabled pins and updates ``ControlPacket``. SAS/RCS button presses flip bits;
   the bits represent toggle events across successive packets rather than authoritative game states.
#. The serial reader assembles and validates frames, then hands received data to the main thread.
#. The plugin decodes control state, detects relevant edges and applies changes on Unity's main thread.
#. ``AxisInput`` merges analog values with KSP's input according to each configured axis mode.
#. Later telemetry reflects the actual resulting game state back to the panel LEDs.

The startup baseline matters: a held stage button or a seeded SAS/RCS bit must not become a new press
just because a session reconnects. See :doc:`development/plugin` for those safeguards.

Vessel to HMI
~~~~~~~~~~~~~

#. ``KrpcSource`` connects the RPC and stream sockets to the kRPC mod.
#. A vessel session registers streams and reads navigation, systems and orbit data.
#. The source publishes a ``shared_ptr<const Snapshot>`` through its synchronized latest-value slot.
#. The display thread reads that snapshot without waiting for network I/O, selects the screen and skin,
   and draws through ``Canvas`` (once per screen when there are two: the touch screen's scene, control
   strip and status bar, and the main screen's scene).
#. ``Output`` presents through SDL, copies software pixels to fbdev, or saves an off-screen PNG.

The HMI has its own model; ``Snapshot`` is not a wire struct. Optional values distinguish unavailable
data from valid zero values. A failed optional marker or stage delta-v must not tear down a healthy
vessel session. A flight snapshot older than three seconds is considered stale by the model helper.

Editor ship to HMI
~~~~~~~~~~~~~~~~~~

#. In the VAB/SPH, ``KSPSerialIO.Hmi.dll`` builds a text report of the ship on editor and delta-v events,
   on Unity's main thread, and caches it with a revision number.
#. The kRPC mod serves it as the ``KSPHMI`` service (editor scene only); its procedures only read the cache.
#. While the UDP context says ``vab``, the HMI's source thread polls ``KSPHMI.Revision`` twice a second over
   the same RPC connection, fetches ``KSPHMI.ShipReport`` when the revision changes and publishes the parsed
   report in ``Snapshot.ship``.
#. The display draws it instead of the VAB cards; without it (no DLL, no kRPC, parse error) the cards stay.

Touch screen to game
~~~~~~~~~~~~~~~~~~~~

#. A finger on the touch panel arrives in panel coordinates; ``finger_to_canvas`` turns it back into the
   portrait canvas (``rotation`` 90 or 270).
#. COCKPIT keys become ``Command`` entries on the source worker's queue, which calls
   ``SpaceCenter.Control`` (SAS, stage, action groups, throttle ...); a lamp lights only when the game's
   stream reports the new value (sequence diagram in :doc:`hmi`, "Cockpit panel").
#. MECHJEB keys call ``KSPHMIFlight.MechJebSet`` / ``MechJebAction``; the next MechJeb report shows the result.
#. At the Space Center, the facility panel's keys send ``KSPHMI/1 GO <nonce> <target>`` on UDP 50002;
   the plugin plans, checks and acts on Unity's main thread and answers once per nonce.

These paths are independent of the panel's serial input; both show the game's resulting state.

Execution and synchronization
-----------------------------

.. list-table:: Execution contexts
   :header-rows: 1
   :widths: 25 43 32

   * - Context
     - Work
     - Boundary
   * - Unity main thread
     - Game API access, control application, received-packet dispatch, UDP context replies.
     - Background logs are marshalled through ``KSPLogQueue``.
   * - Serial reader worker
     - One outstanding read, parser progression, receive-time button edges and discovery handshake handling.
     - ``SerialMutex`` protects packet handoff; ``ButtonEvents`` locks its event queue.
   * - Serial sender worker
     - Blocking serial writes and write-failure accounting.
     - Latest pending telemetry frame, protected by ``sendLock``.
   * - Serial link supervisor
     - Failure detection, candidate enumeration and reconnect attempts.
     - Generation and stop event prevent obsolete workers from reconnecting.
   * - Arduino foreground loop
     - Receive, controls, debug reporting and matrix updates.
     - Library interrupts handle hardware work; there is no application worker-thread model.
   * - HMI source thread
     - Synchronous RPC calls, source state transitions and bounded UDP context reads.
     - Publishes immutable snapshots.
   * - kRPC stream reader
     - Stores the latest result for each stream ID and wakes waiters.
     - Mutex, condition variable and shutdown flags.
   * - HMI network identity worker
     - Resolves the configured server and enumerates local interfaces every 15 seconds.
     - Publishes cached text under a mutex; owns shared state until any pending DNS lookup ends.
   * - HMI display thread
     - SDL events, interpolation, drawing and presentation.
     - Owns rendering resources; no RPC calls in the frame loop.

Latest-value slots bound backlog: an obsolete telemetry frame or display snapshot is less useful than
the newest state. They are not durable event queues. STAGE rising edges and SAS/RCS bit transitions
use a separate receive-time event queue so replacing the latest controls cannot erase presses.
STAGE events expire after one second; this is not a general command acknowledgement mechanism.

Failure domains
---------------

The serial link, kRPC session and UDP context are separate failure domains. A missing Arduino should
not prevent HMI telemetry; an unavailable context reply should not stop drawing a valid vessel. A
missing kRPC connection cannot be repaired merely by successfully receiving UDP context.

Firmware has three recovery layers: a two-second input idle timeout, a two-second hardware watchdog
when the foreground loop stops, and a 30-second no-valid-packet reset after it has connected before.
The host serial supervisor uses its own silence and retry timers. The Pi service restarts a crashed
process; ``KrpcSource`` reconnects a lost server inside the still-running process. These mechanisms
solve different failures and must not be conflated.

Compatibility and design constraints
------------------------------------

* Serial packet layouts are shared contracts across C#, firmware and simulator. There is no negotiated
  field schema: changing a layout requires coordinated changes and size checks.
* The kRPC protocol version is 1 for the supported 0.7.0 client/server pairing. The C++ implementation
  encodes protobuf directly and uses the subset needed by the HMI.
* The ship report text has its own version (``v=1``); the Pi rejects other versions and ignores unknown line
  kinds, so fields can be added without breaking an older display. Only ``KSPSerialIO.Hmi.dll`` depends on kRPC.
* The serial transport can control the game. The UDP context service answers scene/discovery queries; its
  facility ``GO`` commands act only with ``HmiSceneCommands = 1``, refuse anything outside the right scene and
  never repeat a nonce. The kRPC server is a wider external API: the HMI's own discipline (commands confirmed
  by the game's reply) does not restrict other clients. The browser HMI's service forwards only read-only
  kRPC calls unless a session is unlocked with the Pi's PIN.
* Rendering must fit the target hardware budget. Static art and glyphs are cached; target measurements
  decide whether full-frame or layer-cache rendering is faster.
* Simulation proves logic and protocol behavior. It cannot prove electrical wiring, USB-driver behavior,
  Unity integration, physical display output or Pi performance.

Detailed design
---------------

Read :doc:`communication` for the channel contracts, :doc:`protocol` and :doc:`vesseldata` for the serial
layout, and the individual development guides for implementation details:

* :doc:`development/arduino`
* :doc:`development/plugin`
* :doc:`development/raspberry-pi`
* :doc:`testing`
