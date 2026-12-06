Raspberry Pi HMI development
============================

Scope and build graph
---------------------

``hmi-cpp`` is the production HMI, implemented in C++17 with SDL2 and SDL2_ttf. It reads KSP through
the kRPC mod (with the plugin's ``KSPHMI`` / ``KSPHMIFlight`` / ``KSPHMIBodies`` services), the KSPSerialIO UDP
context responder and the plugin's camera channel. On the Pi one process drives two portrait screens (a touch
screen and the main screen, :doc:`../hmi` "Two displays"); everywhere else one screen. Vessel controls (touch and
clicks on the cockpit panel, MechJeb and the main-screen sheet, the remote keyboard) and the touch screen's facility
commands go only through the source's command queue to its telemetry thread.
Python remains in tests and development tools; there is no Python/pygame production HMI runtime.

.. uml:: ../diagrams/components_hmi.puml

``CMakeLists.txt`` separates ``ksphmi_core`` (model support, geometry, configuration, network/client and
sources), ``ksphmi_ui`` (SDL drawing, skins, output and PNG) and the ``ksphmi`` executable. Unit tests
link the core; rendering tests link the UI; optional Python kiosk tests inspect boot-file transformations.
Although core does not link SDL, the current top-level CMake configuration still requires the SDL
development packages to configure the project.

Source map
----------

.. list-table:: Modules and responsibilities
   :header-rows: 1
   :widths: 26 44 30

   * - Module
     - Responsibility
     - Boundary to preserve
   * - ``main.cpp``
     - CLI parsing, source/output lifetime, SDL events, frame cadence and benchmark/screenshot modes; the
       ``Screen`` objects of two displays (``open_screens``, one window, renderer, Canvas and Display each).
     - Rendering resources stay on this thread.
   * - ``dualscreen.*`` / ``touchinput.*``
     - Which DRM connector is which SDL display, panel rotation, finger-to-canvas mapping for a turned panel.
     - Pure geometry, tested through both rotations.
   * - ``controlstrip.*`` / ``touchsheet.*`` / ``touchstatus.*``
     - The touch screen's control strip, MAIN SCREEN sheet and status bar (painted on its overlay).
     - Every button at least 90 px; a sheet button carries the main scene's own hit.
   * - ``facilitytouch.*``
     - The touch panel outside flight: KSC facility keys, the editor panel with LAUNCH!, link status.
     - Facility commands are sent once from the telemetry thread; the reply is published in the snapshot.
   * - ``config.hpp`` / ``config.cpp``
     - Supported TOML-like settings, application-directory lookup and environment overrides.
     - This is a small project parser, not a full TOML implementation.
   * - ``net.*``, ``netinfo.*``, ``discovery.cpp``, ``scenes.*``
     - Socket RAII and the POSIX/Winsock helpers, IPv4 lookup, interface information, broadcast discovery
       and UDP context.
     - Source socket waits stay off the render thread. ``NetInfo`` uses a worker for DNS/interface lookup;
       ``line()`` reads cached text only, and destruction signals shared worker state without joining DNS.
   * - ``pb.*`` / ``krpc.*``
     - Protobuf wire codecs, paired TCP connections, procedures and stream-result table.
     - Protocol errors and transport errors remain distinct.
   * - ``telemetry.*`` / ``model.hpp``
     - Live/demo sources, stream groups and immutable display snapshots.
     - No SDL calls from telemetry workers.
   * - ``keyboard.*`` / ``cockpitinput.*``
     - Remote KSP keyboard and cockpit panel clicks: Commands, held state, ARM / guards, click confirmation.
     - No SDL; the display thread only queues Commands, the telemetry thread sends them.
   * - ``cockpit.*``
     - Cockpit panel layout, hit test and composition over a skin's ``CockpitPainter``; the shared scene ribbon.
     - One layout for every skin; materials stay in each skin.
   * - ``mechjeb.*`` / ``mechjebinput.*``
     - MechJeb report v1 parser (``KSPHMIFlight.MechJebReport``); fields, steps, keypad, ARM and click
       confirmation of the MechJeb scene.
     - No SDL; a missing key is unknown, never 0. Unknown keys are ignored, other versions rejected.
   * - ``mechjebpage.*``
     - MechJeb module list / menu and every module page (layout, sheets, hit test, keypad overlay), landscape and
       touch portrait, composed over a skin's ``CockpitPainter``.
     - One layout per screen size, page and ascent path; no values drawn without a report.
   * - ``shipreport.*``
     - VAB ship report model and parser (format v1 from ``KSPHMI.ShipReport``), percent decoding, labels.
     - Reject unknown versions and malformed fields; ignore unknown line kinds (later phases).
   * - ``vec.*``, ``navmath.*``, ``orbitview.cpp``
     - Quaternions, frame transforms and conic projection/geometry.
     - Explicit frame and unit conventions.
   * - ``canvas.*`` / ``fmt.*``
     - Primitives, fonts, texture/clip helpers and value formatting.
     - Restore rendering state; centralize units and negative-zero handling.
   * - ``display.*`` / ``apollo.*`` / ``flightdeck.*`` / ``gameskin.*`` / ``retroskin.*`` / ``retro_pixel.*`` / ``retro_bit16.*`` / ``pixfont.*`` / ``steampunk.*`` / ``steamdials.*`` / ``orbitart.*`` / ``segments.*``
     - Screen composition, skins, cached instrument art and digital readouts.
     - Consume snapshots without network calls.
   * - ``orbitscene.*``, ``dockingscene.*``, ``vesselscene.*`` / ``vessel*``, ``camerascene.*`` /
       ``camerafeed.*``, ``contractscene.*`` / ``contractpopup.*``, ``mapscene.*`` / ``mapview.*``,
       ``glancescene.*``, ``descent*`` / ``terrain.*``, ``tracking.*`` / ``fleet.*``, ``waitglobe.*``
     - One flight scene or screen family each: layout (landscape and main-screen portrait), hit test and painting;
       their models and parsers (camera stream, map report, vessel model, terrain tiles, fleet).
     - Parsers have no SDL; layouts are checked by the render tests and the layout audit.
   * - ``navball.*`` / ``gauges.*``
     - Navigation globe, marker projection, smoothing and gauge geometry.
     - Cache static work; distinguish orientation from speed reference frame.
   * - ``intro.*``
     - Boot intro hand-over: waits for mpv's ``eof-reached`` over ``/run/ksphmi-intro/mpv.sock``, sends ``quit``.
     - Linux only, before SDL video; every wait is bounded and a failure only logs a warning.
   * - ``fbdev.*``, ``png.*``, ``splash.*``, ``bootstate.*``
     - Linux framebuffer transfer, PNG artifacts, the animated boot splash and its pure boot-stage logic
       (``boot_view``) with the probes and the ``ksphmi.ready`` hand-over file.
     - Hardware output differs from off-screen testing. Probes run on a worker at 2 Hz; drawing only reads
       ``BootView``. ``SplashPainter`` must keep animated drawing inside ``Layout::dynamic()`` rectangles.

Sources, state and concurrency
------------------------------

.. uml:: ../diagrams/classes_hmi.puml

``Source`` owns a worker and publishes a synchronized ``shared_ptr<const Snapshot>``. Consumers keep
a stable sample while another sample is built. ``latest()`` returns the newest published object; it
does not wait for a fresh network response or offer a history of every sample.

``KrpcSource`` runs connection/retry and vessel sessions. ``krpc::Client`` additionally owns a stream
reader that records the latest encoded result per stream ID. The source thread performs synchronous
RPC calls and decodes/assembles snapshots; the render thread only observes published state. Shutdown
sets stop flags, closes active sockets to wake blocked work and joins workers through their lifetimes.

.. uml:: ../diagrams/state_hmi.puml

``Connecting`` means no working live session yet. ``NoVessel`` is a connected non-flight condition
and can carry facility context; a null active vessel is not a broken connection. ``Flight`` carries
vessel data. A stale flight snapshot (default age greater than 3 s) is a quality condition, not an
additional enum member. The display can indicate stale data while the source diagnoses/reconnects.

``DemoSource`` generates an accelerated Kepler orbit and navigation/systems data locally. It is useful
for graphics and numerical checks but does not exercise sockets. Use kspsim for real client protocol
coverage. :doc:`../communication` describes the connect sequence and error types.

Telemetry groups and invalidation
---------------------------------

Mandatory session data identifies the vessel and its orbit/body. Navigation and systems add optional
markers, resources and staging. Missing target, a singular surface speed frame or unavailable stage
delta-v must suppress only the affected value; optional setup retries later rather than recreating
every stream on every sample. Transport failures still end the connection and trigger reconnection.

Resource values are vessel totals in KSP units. Zero capacity means absent, zero amount with capacity
means empty, and an unavailable optional value is unknown. Stage/resource collections must be rebuilt
after stage or topology changes such as docking and decoupling. Vessel names are live values, not
immutable labels fetched once at connection time.

Maneuver rendering uses the node's post-burn orbit sampled at the node time in the body's non-rotating
frame. Node key changes and periodic refresh invalidate its cached state. It does not estimate the
post-burn trajectory from a screen-space arrow.

Navigation conventions
----------------------

Model distances are metres, speeds m/s and times seconds. Snapshot inclination is degrees and true
anomaly is radians. The serial protocol's fixed-point angles are not used by this model.

The attitude quaternion maps vessel axes (right, forward, down) into surface axes (up, north, east).
NavBall speed markers use the selected orbit/surface/target **speed** reference frame, not a vessel
co-moving orbital frame that would make the measured speed zero. Keep these conventions next to new
vector math and exercise limiting attitudes, roll and hidden-hemisphere clipping.

ORBIT uses Cartesian vessel position/velocity in the body's non-rotating frame with view axes fixed
for the vessel/body. A small RCS impulse in a nearly circular orbit can rotate apsides without moving
the spacecraft; therefore neither camera nor live marker is anchored to periapsis direction. Curves,
labels and markers are clipped to the panel interior, including hyperbolic or distant geometry.

Frame pipeline and caching
--------------------------

.. uml:: ../diagrams/activity_hmi_frame.puml

Each frame processes SDL input, reads the newest snapshot, chooses its skin/screen, draws and presents.
``Canvas`` scales layout with screen height. Fonts/glyph atlases and static instrument art are cached;
needles, live values, orbit markers and the navigation globe update dynamically. ``Canvas::polygon``
accepts convex polygons: split concave icons and ring sectors into convex pieces.

Apollo's ``FlightDeck`` renderer composes the approved A/B design using source/runtime assets
under ``assets/apollo`` and the licensed Barlow Condensed face. Nine-sliced mounting plates,
black modules, glass windows and the annular NavBall bezel are baked into static art.
``flight_layout(canvas, true)`` is the single Apollo right-column geometry source. A scoped
``Display::orbit_body`` callback replaces only the body material, preserving world geometry,
inertial axes, conics and clipping. It is restored along with the label callback on all exits.
``OrbitArt`` shares the body-keyed ``assets/bodies`` catalog across all three themes.
Classic/Steampunk use colour materials; Apollo uses cached green-phosphor luminance
and a size-cached scanline/vignette mask. ``orbit_crt`` scopes
the entire shared renderer's palette (including markers and maneuver dashes), and is restored
with the material/label callbacks. All colour filtering and mask pixel generation happen only
when creating a cached texture, never via per-frame image readback. The catalog covers
all 17 original-system bodies. Each cache retains at most one texture per colour mode,
keyed by normalized body name; sphere-of-influence changes replace the material. A missing
custom body's optional BMP falls back to neutral shading, while missing stock artwork
raises a packaging error. Both inertial and fallback conic paths use these materials;
body names no longer obscure Classic's detailed globe.
The waiting/no-vessel illustration uses a separate ``OrbitArt`` cache owned by the skin
on the live renderer (never the temporary static-art renderer). It shares the flight
material choice but is labelled as link search, with no fabricated vessel/orbit state.
Facility cards also consume ``SteampunkArt`` instead of drawing their former local grey
plates. Dynamic caution legends live outside the static cache so alert changes cannot
leave a second legend underneath.
The NavBall's label atlas key includes the active font path, and redraw restores the last
frame's font so full and cached animation frames remain pixel-identical across skin switches.

Steampunk's ``SteamDial`` models keep value/range/unit calibration separate from drawing.
Static dial textures, ticks and scales are baked into ``ApolloSkin``'s panel cache; live
needles and exact readouts use the current snapshot. ``steam_dial_fraction`` rejects
non-finite values and invalid spans before geometry. The generated tube housing is
three-sliced around a separately computed live resource-fill rectangle. Artwork and
production generation prompts are retained under ``assets/steampunk``.

``GameSkin`` implements the approved KSP1 Stock / KSP2 Redux renderers for all screen
families using shared telemetry models. Its cached panel keys include size, state,
facility/editor mode and the visible native resource names/page; live values and
selected action-group/manifest contents do not rebuild art. Native Canvas primitives
provide raised/flat frames, tabs, icons and an odometer, while generated empty bezel
annuli surround the shared quaternion-driven NavBall. KSP1 uses the stock degree grid;
KSP2 uses the pole-safe Flight Deck grid. The shortened globe rectangle reserves space
for node values, reference controls and SAS modes. Scoped fonts and material hooks keep
all five skins isolated. Unknown/non-finite history samples never reach draw geometry.

The optional layer cache stores a full frame and the background under the globe; ``animate()`` can
then redraw only the NavBall between telemetry samples. Any changed data/skin/screen requires a full
draw. ``Canvas`` wrappers restore target/clip state because SDL state is target-dependent. The default
configuration disables this cache: measurements on the Pi GPU found it slower than a full redraw.
Do not infer target performance from CPU rendering in Docker.

Two screens
-----------

With two displays ``main.cpp`` opens one full-screen SDL window per connector, each with its own GL renderer,
``Canvas``, ``Display`` and skin caches. Each Display draws into a render-target texture of the portrait scene;
``Screen::compose`` copies it to the window turned by the panel's rotation, plus the touch screen's strip overlay.
Fingers arrive in panel coordinates and ``finger_to_canvas`` turns them back. The touch screen only owns COCKPIT and
MECHJEB in flight and the touch panel outside it; the main screen owns every other scene and has no touch, so its
painters draw mode controls as lamps (``Canvas::main_of_two``) and the touch screen's sheet sends the same hits a
click on the main screen would. A new control on a main-screen scene therefore needs a sheet button too
(``touchsheet.hpp``), and a new painter primitive must report its boxes to the layout audit (``Canvas::Owned``,
``Canvas::layout_box``; :doc:`../hmi` "Commands"). Without the Pi: ``ksphmi --demo --dual`` (two windows) and
``--dual --screenshot F.png`` (``F-touch.png`` + ``F-main.png``).

Outputs and service lifecycle
-----------------------------

* SDL window mode runs on a development desktop; on the Pi the service selects kmsdrm and requests
  automatic output, trying the accelerated path before fbdev fallback.
* fbdev renders to an ARGB8888 software surface and copies changed rows to Linux ``/dev/fb0`` in its
  supported format. It unblanks the display at startup and periodically; console cursor behavior is
  a separate OS configuration concern.
* Off-screen mode uses software surfaces for tests, benchmarks and PNG screenshots, without a monitor.
  It cannot prove mode setting, scanout or physical visibility. ``Output`` explicitly flushes SDL's
  software command queue before copying a surface to fbdev or saving it as PNG. The ``screenshots``
  CTest runs the real CLI after warm-up with SDL batching enabled/disabled for all five skins,
  checking that the final PNG contains the NavBall rather than only the earlier drawing commands, and both
  portrait frames of ``--dual --screenshot`` with an empty ``XDG_CACHE_HOME``.
* macOS supports SDL and off-screen rendering, system font fallback and native executable lookup.
  Selecting Linux fbdev there raises an explicit error.

The Pi user unit ``ksphmi.service`` executes ``~/.local/bin/ksphmi`` and restarts after process
exit. A separate system service from ``setup-kiosk.sh`` (``ksphmi-splash.service`` running
``systemd/ksphmi-intro.sh``) plays the intro video with mpv on DRM and holds its last frame; before SDL video starts
the HMI waits for the end of the video on mpv's IPC socket ``/run/ksphmi-intro/mpv.sock``, makes mpv quit (it is
DRM master until then) and takes the display (``intro.*``). Without mpv or the video the same service animates the
old loading screen until the HMI writes its ready file after the first presented frame (see :doc:`../hmi`).
Lingering allows the user service to start at boot. Root-required kiosk changes are run by the user.
Use ``ssh ksphmi`` (configured locally); do not embed the Pi's address or account in source/docs.
``ksphmi.service`` has the Pi's highest priority and every other unit yields (:doc:`../hmi` "Deploy"); after a
deploy the smoke test (``./ci smoke_hmi``) checks the running service, the screen sizes, the first frame and fresh
USR1 screenshots.

Configuration layers and operations
-----------------------------------

The installed defaults live in ``~/.local/share/ksphmi/config.toml``. The unit points
``KSPHMI_LOCAL_CONFIG`` at ``~/dev/run/ksphmi/config.local.toml`` for persistent user overrides, and loads
``~/dev/run/ksphmi/env`` for the installer-provided server address. ``KSPHMI_APP_DIR`` fixes application-directory
lookup; without it the binary also finds ``<bin>/../share/ksphmi``. Sources and the Pi's own builds live in the
``~/dev`` workspace; ``./ci install_hmi`` builds and installs there, ``./ci deploy_hmi`` from the PC/Mac. Explicit CLI switches override their corresponding effective options; a recognized runtime
context skin can override configured skin selection. See :doc:`../hmi` for the full CLI and precedence.

Build and test on a supported host:

.. code-block:: bash

   ./ci build_hmi
   ./ci test_hmi
   ./ci hmi --demo --size 1280x800 --screenshot build/hmi-review.png
   ./ci test_hmi_container
   ./ci hmi_desktop

On Windows these targets build natively with MSYS2 UCRT64 (WSL only when MSYS2 is missing). Docker
targets use their own Linux environment; Windows Docker usage has not been validated yet. Stop a desktop before automated tests sharing
its architecture's build directory. The complete verification matrix is in :doc:`../testing`.

Adding a displayed value
------------------------

#. Define its units, reference frame and unavailable state in the model.
#. Add the call/stream to telemetry, using optional failure isolation when appropriate.
#. Add the consumed procedure to kspsim and make the value controllable in the test app.
#. Format centrally and render in the appropriate panel without per-frame RPC or expensive static work.
#. Add meaningful value/geometry or clipping tests; inspect screenshots at supported sizes and all five skins,
   on one display and on both portrait screens (``--dual``), and run the layout audit.
#. Run the actual C++ client against the stand-in. Use real KSP for API behavior the simulator cannot
   establish, and the real Pi for driver behavior and performance.

Values from the editor do not come from ``SpaceCenter``: they are fields of the ``KSPHMI`` ship report
(``KSPSerialIO.Hmi.dll``). Add them to the plugin's ``ShipReportFormat``, ``shipreport.cpp``,
``tools/kspsim/ships.py`` and the fixture ``hmi-cpp/tests/data/ship_report_v1.txt`` together; ``ShipReportPoller``
in ``telemetry.cpp`` already fetches the text only when ``KSPHMI.Revision`` changes. The ``[vab]`` settings
(target and destinations) are read by ``Display``, so the apollo panel art depends only on size and config.
