Raspberry Pi HMI
================

The Arduino panel keeps KSPSerialIO and its serial port for buttons, LEDs and potentiometers. Next to it a
Raspberry Pi 4 runs ``ksphmi``, the flight display: telemetry tiles, a NavBall, the orbit, resources and staging,
the vessel's cameras, a clickable cockpit panel, MechJeb, the real 3D vessel, contracts, KSP's map view and the
Space Center's facilities, in five skins (KSP1 Stock, KSP2 Redux, Apollo, Classic, Steampunk). On the Pi it drives
**two portrait monitors** from one process: a touch screen that is the only control surface while playing, and a
large main screen. The code lives in ``hmi-cpp/`` (C++17, SDL2); it is cross-compiled on the PC and deployed to
the Pi over SSH (``./ci deploy_hmi``). The same program also runs on one landscape monitor (a PC, a Mac, a TV), in
a web browser and on an iPhone.

For module boundaries, threads, telemetry models and extension guidance, see
:doc:`development/raspberry-pi`. The complete TCP/UDP contracts are in :doc:`communication`.

.. _hmi-setups:

Display setups
--------------

The layout follows the screens ``ksphmi`` finds at start (``[display] dual``, see `Two displays`_):

.. list-table::
   :header-rows: 1
   :widths: 22 78

   * - Setup
     - What it shows
   * - **Two displays** (the Pi)
     - One ``ksphmi`` drives both monitors, both mounted portrait. The **touch screen** (15.6in 1920x1080 panel on
       board HDMI0 = ``HDMI-A-1``, turned to a 1080x1920 canvas) shows in flight COCKPIT and MECHJEB with a
       **status bar** on top (link, top caution, vessel) and a **control strip** at the bottom (``<`` / ``>`` step
       the main screen's scene; its name opens the **MAIN SCREEN sheet** with that scene's controls and a scene
       picker). Outside flight it becomes a **touch panel**: the KSC facility keys at the Space Center, the craft,
       its contracts, the editor pages and **LAUNCH!** in the VAB / SPH (`Facility commands`_), or a readable link
       status while waiting. The **main screen** (BOE 16in 2520x1680 on board HDMI1 = ``HDMI-A-2``, turned to a
       1680x2520 canvas, no touch) shows every other flight scene, the facility and editor screens and the waiting
       screens in portrait layouts; it has no scene ribbon and no scene indicator, and its mode buttons are drawn
       as status lamps, never as buttons (they are worked from the touch screen's sheet).
   * - **One display**
     - Any single monitor (the Pi with one screen, ``./ci hmi`` on the PC or Mac, the Docker desktop): every scene
       in its landscape layout at the monitor's native resolution, a scene ribbon below the header and clickable
       controls on the same screen.
   * - **Browser**
     - The same C++ HMI compiled to WebAssembly, served by the Pi over HTTPS (read-only unless unlocked with a
       PIN; `HMI in the browser`_).
   * - **iPhone**
     - The same HMI built for iOS (:doc:`development/ios`).

.. figure:: images/readme-dual-apollo.png
   :alt: The touch screen with COCKPIT, status bar and control strip beside the main screen with INSTRUMENTS
   :width: 100%

   Two displays in flight (Apollo skin, ``ksphmi --demo --dual``): the touch screen with COCKPIT, the status bar
   and the control strip, and the main screen with INSTRUMENTS in its portrait layout (status lamps, no ribbon).

.. figure:: images/readme-instruments-classic.png
   :alt: INSTRUMENTS in the Classic skin on one landscape display
   :width: 100%

   One display (Classic skin, 1680x1120): the same scene in its landscape layout with the scene ribbon.

Scenes. In flight there are ten scenes; the order is the ribbon's on one display:

.. list-table::
   :header-rows: 1
   :widths: 18 18 64

   * - Scene
     - Two displays
     - Content
   * - INSTRUMENTS
     - main
     - telemetry tiles, NavBall, resources, NEXT EVENTS, staging, ORBIT and VESSEL thumbnails
       (:ref:`INSTRUMENTS <hmi-instruments>`)
   * - CAMERAS
     - main
     - the vessel's cameras streamed from the game (:ref:`CAMERAS <hmi-cameras>`)
   * - COCKPIT
     - touch
     - a clickable switch panel: SAS modes, staging and abort, systems, action groups, throttle, warp, view
       (:ref:`cockpit panel <hmi-cockpit>`)
   * - MECHJEB
     - touch
     - MechJeb's modules as a list, each with its own page; ascent, maneuvers, rendezvous autopilot and planner,
       docking, landing and more (:ref:`MechJeb scene <hmi-mechjeb>`)
   * - ORBIT
     - main
     - the orbit in an inertial view, a side view and the system zoom, with nodes, target and encounters
   * - DOCKING
     - main
     - port alignment and approach (:ref:`DOCKING <hmi-docking-scene>`)
   * - VESSEL
     - main
     - the real 3D vessel or a wireframe, with fuel, heat and state colours (:ref:`VESSEL <hmi-vessel-scene>`)
   * - CONTRACTS
     - main
     - active contracts, their requirements and completion pop-ups (:ref:`CONTRACTS <hmi-contracts>`)
   * - MAP VIEW
     - main
     - KSP's map view: planets with the game's own colours, relief and clouds, patched conics, nodes, vessels;
       it can follow the game's camera (:ref:`MAP VIEW <hmi-map-view>`)
   * - SCANSAT
     - main
     - SCANsat's own map of the body, as the game draws it, with anomalies, waypoints, the landing target and the
       vessel's track; points of interest nearest first, a zoom inset and what SCANsat knows of a site; only with
       SCANsat installed (:ref:`SCANSAT <hmi-scansat>`)
   * - GLANCE
     - main
     - the few values read in a glance at hero sizes (`GLANCE scene`_)

DESCENT (a ground map of the real terrain inside INSTRUMENTS and ORBIT, :ref:`hmi-descent`) and a kerbal on EVA
(:ref:`hmi-eva`) are states of those scenes, not scenes of their own. Outside flight the HMI shows the Space
Center and each facility, the VAB / SPH ship report and editor pages, the Tracking Station's fleet, and the
waiting screens (LINK SEARCH, LINK LOST, NOT IN FLIGHT; `Facility and waiting screens`_).

**Input.** On the Pi the touch screen is the only control surface; there is no keyboard. The HMI's own Ctrl
shortcuts and the plugin's numpad scene remote are **off by default** (``[input] hmi_shortcuts``,
``HmiNumpadRemote``; `Remote keyboard`_), so neither interferes with the game; only Ctrl + numpad 1-8, the skin
keys, stay on. Changing the game (SAS, staging,
facility doors, LAUNCH!, MechJeb) from the HMI also needs the plugin's opt-in settings (:doc:`plugin`).

**Without the game.** ``ksphmi --demo`` flies a demo vessel, ``--dual`` opens both portrait screens as two
windows, ``--screenshot F --size WxH`` renders off-screen (``--dual --screenshot F.png`` writes ``F-touch.png`` and
``F-main.png``), and ``./ci sim`` serves the real protocols from the simulator (:doc:`simulator`).



Why kRPC and not KSPSerialIO
----------------------------

KSPSerialIO serves exactly one serial port (the first board that answers the handshake), and the Pi would have
to pretend to be a USB serial device. Instead the Pi talks over the LAN to the `kRPC <https://krpc.github.io/krpc/>`_
mod running inside KSP. kRPC gives far more than ``VesselData`` (any vessel, orbit, body or part value) and can
also send commands. What stock kRPC lacks (the VAB report, MechJeb, the vessel model, body looks, map camera,
flight keys) the plugin's own ``KSPSerialIO.Hmi.dll`` adds as kRPC services; the scene context and the touch
screen's facility commands use the plugin's UDP port 50002 and the camera pictures their own TCP port 50004.

.. code-block:: text

   KSP (PC) --- KSPSerialIO --- USB serial (COM5) --- Arduino UNO R4: buttons, LEDs, LED matrix
            |-- kRPC server (+ KSPHMI services) --- TCP 50000/50001 --\
            |-- scene context / facility commands --- UDP 50002 -------+-- LAN -- Raspberry Pi 4: ksphmi
            \-- camera channel --- TCP 50004 -------------------------/          HDMI-A-1 touch, HDMI-A-2 main


How it works
------------

``ksphmi`` separates source and display execution; a live kRPC client also owns a stream-reader thread.
The two application roles are:

* a **source** (``src/telemetry.cpp``) publishes immutable ``Snapshot`` objects. ``KrpcSource`` connects to
  kRPC, opens streams on the active vessel and re-opens them when the vessel or the sphere of influence changes;
  a stream transport failure or three seconds without incoming stream results ends the session, even when
  cached values and the RPC channel remain available. Identical values arriving normally count as activity;
  repeatedly reading the cache does not refresh the channel's receive timestamp.
  It reconnects forever, so starting the Pi before KSP is fine. ``DemoSource`` flies an 80 x 250 km Kerbin
  orbit, so the screens can be worked on without the game.
* the **display** (``src/display.cpp``, SDL2 + SDL2_ttf) draws the latest snapshot at ``fps`` frames per second.
  The layout is in units of the screen height, so it fits the 2520x1680 monitor, a TV, a Mac or a PC screen.
  The HMI is always full screen at the display's native pixel resolution, read from SDL at start-up on every
  platform (no size settings; HiDPI pixels on macOS). When the window or display changes size while it
  runs, the canvas and every size-dependent cache are rebuilt for the new size. ``--size`` only sizes
  off-screen frames (``--screenshot``, ``--bench``, ``--offscreen``) and ``--windowed`` exists only for the
  virtual-desktop test harnesses (``tools/hmi-container``).
* **input**: touches and mouse clicks on the scenes, the control strip and the touch panel (``src/touchinput.cpp``,
  ``controlstrip.hpp``, ``touchsheet.hpp``, ``facilitytouch.hpp``); actions that change the game are queued for the
  telemetry thread, which sends them over kRPC or UDP. A keyboard on the HMI's own computer is a remote KSP
  keyboard with the game's default flight bindings (``src/keyboard.cpp``, :ref:`hmi-keyboard`); the Pi has none.
* **screens**: one ``Display`` per screen. With two displays each screen has its own SDL window, renderer,
  ``Canvas`` and skin caches (`Two displays`_).

**Text sizes** (style review S-001, owner 2026-12-05). A text size in the code is a nominal size in layout units
(1u = 1 % of the screen height): ``Canvas::font`` opens the face at ``int(0.6875 * int(size * u))`` points. It is
neither the font's own line height (0.77-0.94 of the size) nor the cap height: capitals measure 0.47-0.50 of the
size in FreeSans/Arial Bold, Barlow Condensed, Roboto Condensed, Chakra Petch and Cinzel, and 0.40 in Crimson Pro
(measured 2026-12-05 at 2520x1680); the terminal skin's IBM Plex Mono SemiBold is about 0.48 by its own metrics
(not measured on the panel). On the 15-inch panel 1u = 2.11 mm, so at 1 m a cap of *c* units subtends
7.25 *c* arcmin and a size *s* about 3.5 *s* arcmin. The type ramp (``type_ramp`` in ``include/canvas.hpp``) gives
each tier by size and by the cap height it must reach:

=========  =====  ==========  ======  ==================================================================
Tier       Size   Cap target  Angle   Use
=========  =====  ==========  ======  ==================================================================
HERO       6.4u   3.1u        22'     one or two values per scene
CRITICAL   4.6u   2.2u        16'     values read in a glance: tiles, caution word
VALUE      3.4u   1.65u       12'     other values, list rows
LABEL      2.6u   1.25u       9'      labels, panel titles, ribbon, scene indicator
CAPTION    2.2u   1.05u       7.6'    units, column headers, sub-lines; the floor for data (``VALUE_FLOOR``)
=========  =====  ==========  ======  ==================================================================

The render test ``type_ramp_cap_heights_meet_their_targets`` checks every shared face within 8 % of each cap target.
The approved 3.2u STALE tag and scene indicator have a cap of 1.55u, so they subtend 11 arcmin (not 16): their
size stays, only the rationale changed. Crimson Pro needs about 21 % larger sizes for the same caps.


Two displays
------------

The Pi 4 drives two monitors from **one** ``ksphmi`` process, both mounted portrait (user decisions and the
dual-display review of 2026-12-05, ``docs/design-reviews/dual-display-review-20261205.md``). COCKPIT and MECHJEB
have portrait layouts on the touch screen; on the main screen all eight of its flight scenes, the facility and
editor screens and the waiting screens have portrait layouts:

* **Touch screen**, board HDMI0 = DRM connector ``HDMI-A-1``: the 15.6in 1920x1080 touch panel (wch.cn
  27c0:0859, hid-multitouch), turned 90 degrees to a 1080x1920 canvas. In flight it shows COCKPIT and MECHJEB plus a
  **control strip** along the bottom: ``<`` / ``>`` step the main screen's scene, its name opens a picker of
  every main-screen scene (one row each, just above the strip), and COCKPIT / MECHJEB pick the touch screen's own
  scene. Buttons are at least 90 px (about 12 mm); while the picker is open any press outside a row closes it.
  While playing this panel is the only way to operate the Pi. The strip and its picker exist **only in flight**
  (user, 2026-12-05): outside flight the touch screen shows that scene's own controls (see `Facility commands`_). In
  flight the scene name opens the **MAIN SCREEN sheet** (D-001) and a **status bar** runs along the top (D-002); see
  *Touch sheet and status bar* below.
* **Main screen**, board HDMI1 = ``HDMI-A-2``: the BOE 2520x1680 (3:2, no touch), turned 90 degrees to a
  1680x2520 canvas. Every other flight scene (INSTRUMENTS, CAMERAS, ORBIT, DOCKING, VESSEL, CONTRACTS, MAP VIEW,
  GLANCE, with DESCENT and EVA inside them) and the facility / editor screens. The numpad remote, when turned on
  in the plugin (``HmiNumpadRemote``), acts on it; the HMI's Ctrl shortcuts are always off with two displays.

With exactly one monitor connected nothing changes: one screen, every scene, the landscape layouts.

* **Touch screen**: scene content only. Its flight scenes draw no header (vessel, status, LIVE) and no scene
  ribbon (``Canvas::touch_panel``): the control strip is the navigation, so no tab there can switch a scene the
  touch screen does not own. In flight COCKPIT and MECHJEB use **portrait layouts** that fill the 1080x1760
  canvas above the strip (``cockpit_layout`` / ``mechjeb_layout`` when ``touch_panel`` and taller than wide), with
  their own unit (since D-002 the canvas is 1080x1700, between the 60 px status bar and the strip): the canvas is 92u wide (1u = 11.7 px, about 2.1 mm on the 15.6in panel, as on the main screen),
  so the type ramp and the census floor read the same. COCKPIT: ATTITUDE CONTROL across the width, STAGING &
  ABORT beside RECOVERY, SYSTEMS beside ACTION GROUPS, then THROTTLE · TIME WARP · VIEW in two rows; vertical
  sizes stretch together to the canvas height; no key caps (the panel has no keyboard). MECHJEB (redesign approved
  by the user, 2026-12-05): a 7.8u page bar, then either the **module list** or one module's page at full height.
  The list (``MechJebInput::home``, ``--mechjeb-page menu``) is nine full-width rows, title and one-line description,
  in flight-phase order (``MJ_HOME_ORDER``: ASCENT, MANEUVER PLANNER, NODE EXECUTOR, RENDEZVOUS, DOCKING, LANDING,
  TRANSLATRON, SPACEPLANE, SMART A.S.S.); a green bar, dot and FLYING / RUNNING while that module's autopilot runs;
  dimmed with the reason when it cannot act now (``mj_module_unavailable``: RENDEZVOUS / DOCKING without a target,
  LANDING on the ground, NODE EXECUTOR without a node). A row opens its page; every page has **< MODULES** at the
  bar's left (``MjControl::Back``). The bar's right end holds a red **DISENGAGE** (``all.disengage``) drawn and
  answering only while an autopilot runs (``mj_any_engaged``), else MechJeb's state. Leaving the scene and coming
  back reopens the last module (``MechJebInput::reset``). Without MechJeb data one sentence covers the page
  ("MECHJEB NOT ON THIS VESSEL", "MECHJEB IS NOT INSTALLED", "NO MECHJEB DATA"). The module page is one column with
  1.7 times taller rows (7.8u; readouts keep 1u, captions 1.25 times larger) and, when it needs several sheets, a
  full-width PAGE n/m key naming the next sheet's first group. A group goes to the first sheet with room for it, so a
  long group moved on does not leave half a sheet empty (SPACEPLANE: HOLDS under AUTOPILOT, AUTOLAND on sheet 2).
  FLIGHT's captions sit right-aligned just above their own windows, the four windows share one pattern; the
  steppers' - / + are drawn bars (``stepper_glyph``), not font glyphs; text readouts (BURN TIME as MechJeb writes it,
  "24s"; target names) are right-aligned in the value column (visual QA 2026-12-06). RENDEZVOUS holds MechJeb's two windows: AUTOPILOT (target, ARM / ENGAGE /
  DISENGAGE, final distance, max phasing orbits, max closing speed, auto-warp, status) and PLANNER (target and
  current orbit Pe x Ap, relative inclination, time to and separation at closest approach, MechJeb's message, ALIGN
  PLANES, ESTABLISH NEW ORBIT AT [km], INTERCEPT WITH HOHMANN TRANSFER, MATCH VELOCITIES AT CLOSEST APPROACH, GET
  CLOSER, REMOVE ALL NODES, auto-warp), one sheet each on the touch screen and side by side on one landscape screen.
  Planner buttons need no ARM (they only place nodes, like CREATE NODE). Every button is at least 90 px both ways.
  Outside flight the touch screen has no strip and draws its own portrait **touch panel** over the
  whole 1080x1920 canvas (`Facility commands`_); ``main.cpp`` rebuilds the touch view on each change (log
  ``display touch: portrait layout`` / ``landscape layout`` / ``touch panel``), carrying the contract popup queue over.
* **Main screen**: in flight all eight of its flight scenes (INSTRUMENTS, GLANCE, ORBIT, MAP VIEW, VESSEL, CAMERAS, DOCKING, CONTRACTS) use **portrait layouts** filling the 1680x2520 canvas
  (``set_main_portrait``: the canvas is 107u wide, 1u = 15.7 px = 2.11 mm on the 16in BOE panel, the unit of the
  text-size census, so the type ramp keeps its physical sizes; ``main_portrait(c)``). Outside flight the facility screens (Space
  Center, each building, the Tracking Station; ``has_main_portrait_screen``) are portrait too: the title, then the
  SPACE PROGRAM strip in two rows (``PROGRAM_STRIP_PORTRAIT_U``), the building's data and the checklist's three cards
  each across the width (``facility_portrait``); the Tracking Station's radar across the width (as large as in
  landscape) above the fleet list. Render: ``ksphmi --dual --demo-scene space_center|tracking_station|... --screenshot
  F.png``. The editor (VAB / SPH with a ship report) too:
  construction stacks the delta-v group (or KSP1 / KSP2's STAGES) across the width above DESTINATIONS and VEHICLE,
  the actions / crew / cargo pages stack their two tables (``--demo-scene vab [--demo-editor actions|crew]``).
  KSP1 / KSP2 (visual QA 2026-12-06): STAGES rows at most 8u apart, captions, VEHICLE labels and the basis line at
  2.2-2.3u, COST and FUNDS with thousands separators, and the header says SPH in the Spaceplane Hangar.
  The waiting screens too (2026-12-05: closing the game left LINK SEARCH letterboxed on the main screen): LINK
  SEARCH, LINK LOST, NOT IN FLIGHT and the SIMULATOR's LINK SEARCH, in every skin, keep their type sizes and wrap
  their sentences to the width (``wrap_words``). Classic: a 1.8 times larger illustration under the header, the
  headline and sentences below it; Apollo / Steampunk: the TELEMETRY LINK frame down to the build line, the dial 1.75
  times larger, the annunciator under it; KSP1 / KSP2: LINK SEARCH across the width, LINK STATUS and CONNECTION side
  by side below it, detail, network and build lines at the foot (their SIMULATOR badge moves into the header's
  second row, clear of slot B). The badge is lettered in the skin's typeface; Apollo puts it at the first lamp row's
  height between the name plate (or the flight clock) and the lamp grid, Steampunk's main screen in the lamp band
  between its two pairs of lamps (``ApolloSkin::badge_slot``, visual QA AP-17 / SP-26). Apollo and Steampunk say
  LINK LOST in red after a lost link and name the port really asked (the simulator's 50010; AP-16 / AP-18). The
  touch panel's STATUS block is centred in its frame and the GAME REPLY line reads ``NOTHING ASKED OF KSP YET``
  (K1-04 / K2-45); Steampunk's LINK bulb and legend are centred as one group (SP-27). Render: ``ksphmi --dual --demo-waiting search|lost|noflight|sim --screenshot F.png``.
  No main-screen state is letterboxed now (``has_main_portrait_screen`` is every state outside flight;
  test_screenshots.py checks each waiting state, a facility and the editor). The boot splash and intro are not
  ksphmi's dual screens (``ksphmi-splash.service`` on the framebuffer, mpv on DRM, before ksphmi starts) and are
  unchanged. ``main.cpp`` rebuilds the main view on each switch (log ``display main: portrait layout`` /
  ``landscape layout``). The skins' headers take two rows on the narrow canvas (Apollo / KSP1 / KSP2: vessel name
  and body / situation, then clock or odometer and status; Classic: name, then body / situation and clock;
  Steampunk: plates, then its lamps). **No scene indicator and no scene ribbon** on the main screen (user,
  2026-12-05: the touch screen's strip and MAIN SCREEN sheet already pick its scene; ``Canvas::main_of_two``):
  INSTRUMENTS' header has no arrows and no "INSTRUMENTS 1/8" (``scene_indicator`` is empty, so its arrows take no
  click), the vessel name takes the freed room from the left (KSP1 / KSP2 at the 3.4u of slot A as on their other
  scenes, Apollo's vessel window from the left edge, Classic up to the clock), and ``ribbon_layout`` has no tabs
  (no tab click either) with an empty ribbon at 10.8u, so every scene's panels start at 12.4u as INSTRUMENTS' do.
  One screen keeps both.
  **Controls are status lamps on the main screen** (D-007 of the dual-display review, 2026-12-05): nothing there can
  be touched (the MAIN SCREEN sheet works the scenes' controls), so the main screen keeps showing which mode is
  active but draws no button affordance and no key hint. INSTRUMENTS' NavBall rows (KSP1 / KSP2's SAS RCS ORBIT
  SURFACE TARGET and HOLD ... NODE, Classic's SAS mode gadgets) and the VESSEL panel's REAL / WIRE / FUEL / HEAT /
  STATE, and the scenes' lamps (ORBIT's SIDE VIEW / SYSTEM, MAP VIEW's FOLLOW GAME / FREE / FOCUS / RESET VIEW /
  ZOOM, VESSEL's 3D and modes, CAMERAS' PREV / NEXT, CONTRACTS' NEXT PAGE, DOCKING's lamps, KSP's VAB page row) are
  drawn as lamps: unlit, a recessed dark well with a dim legend (Classic ``theme::BG``; KSP1 / KSP2 a faint rim
  instead of the raised rail, face and highlight line, ``Paint::indicator``); lit, a flat face in the mode's colour.
  Controls without a state are not drawn at all (user, 2026-12-05): CAMERAS' PREV / NEXT (the camera list starts
  under the title instead), CONTRACTS' NEXT PAGE (the page number stays where it was; pages turn by themselves) and
  MAP VIEW's FOCUS / RESET VIEW / ZOOM IN / ZOOM OUT (the data rows start under FOLLOW GAME / FREE). Test
  ``main_screen_of_two_draws_no_action_keys_and_no_key_hints`` checks every main scene in every skin for action keys and
  key hints (Ctrl+n, CTRL -, Alt+n). Apollo's annunciators and
  Steampunk's jewels already are lamps and keep their look. No key caps (``CockpitPainter::keycap`` draws nothing
  there) and no MAP VIEW "DRAG / NUMPAD" hints. Their clicks do not act (``Display::instruments_hit``,
  ``orbit_hit``, ``vessel_hit``, ``cameras_hit``, ``contracts_hit``, ``docking_hit``, ``glance_hit`` answer nothing;
  ``map_hit`` keeps only the view itself). One screen keeps its buttons and key caps. Test:
  ``main_portrait_controls_are_status_lamps_without_key_hints_in_every_skin``.
  INSTRUMENTS (``instruments_portrait``, also behind ``flight_layout`` so the SAS buttons, STALE tags and the
  contract popup follow): the telemetry tiles across the width (Classic in four columns), the NavBall across the
  width with a larger globe (``Navball::globe_geometry``; about 15-28 % larger radius than in landscape), then
  RESOURCES / NEXT EVENTS / STAGING down the left column and ORBIT (taller than in landscape) above VESSEL on the
  right. A kerbal on EVA, KSP 2 (no STAGING) and S-022's KERBAL card reflow inside the same columns. GLANCE
  (``glance_scene_layout``): the caution band, NEXT EVENT and ALTITUDE / VERTICAL across the width, then the apsis
  row and the THROTTLE / LOWEST RESOURCE / SAS row; its big values are 1.3x their landscape size. ORBIT
  (``orbit_scene_layout``): the view across the width (taller than the landscape scene's), ORBIT DATA below it in
  two columns (the rows continue at the top of the second) with SIDE VIEW / SYSTEM along its foot. MAP VIEW (``map_scene_layout``): the view across the width (larger than in landscape), MAP CAMERA below it with the landscape column's buttons and CAMERA on the left and MAP DATA / NEXT EVENTS / CLUSTERS in a wider second column. VESSEL (``vessel_scene_layout``): the view with its mode buttons across the width (a larger drawing), VESSEL DATA below it in two columns as wide as the landscape one. CAMERAS (``cameras_scene_layout``): KSP's 16:9 picture across the whole width (narrower margins, about the landscape picture's size), VESSEL CAMERAS below it with PREV / NEXT and up to ten list rows on the left and the facts on the right; on the main screen of two displays the rows are 6.6u tall with letters that grow with them. DOCKING (``docking_scene_layout``): the indicator across the width (its well as large as the landscape one, its scale and legend letters 1.35 times larger), then PORTS across the width, APPROACH (as wide as the landscape column) beside an equally tall ALIGNMENT ERRORS, and the five lamps along the foot. GLANCE: the ALTITUDE · VERTICAL block has a title and each caption on its value's line. CONTRACTS (``contracts_scene_layout``): the PROGRAM strip in two rows (wider readouts; the page and NEXT PAGE beside ACTIVE / NEXT DEADLINE), the cards in one column across the width. Tests:
  ``main_portrait_*`` in ksphmi_render_tests (panels inside the canvas without overlaps, every text in its panel and
  never smaller than in landscape, SAS lamps and scene lamps reached through rotation 90 and 270 without acting, no
  scene indicator, ribbon or tab click on the main screen).
  Render: ``ksphmi --demo --dual --skin S --flight-scene instruments|glance|orbit|contracts|docking|cameras|vessel|map --screenshot F.png``. The strip's ``<`` / ``>`` / picker list only the main screen's own scenes
  (``Canvas::scene_mask``); one screen keeps all ten in its ribbon and INSTRUMENTS' counter.
  A ribbon tab or a COCKPIT / MechJeb button that names a scene switches the screen that lists it.

**Touch sheet and status bar** (D-001, D-002, D-003 of the dual-display review, 2026-12-05; ``touchsheet.hpp``,
``touchstatus.hpp``). Both are painted on the strip's overlay and only on the touch screen of two displays; one
screen is unchanged.

* **MAIN SCREEN sheet** (D-001). The main screen has no touch, so the controls its scenes draw are offered here.
  Tapping the scene name on the strip opens (or closes) a sheet sitting on the strip: a title
  (``MAIN SCREEN · MAP VIEW``), the tabs **CONTROLS** / **SCENES** and **CLOSE**, then large buttons (>= 100 px
  tall) for the main screen's current scene. The SCENES tab is the picker (one row per main-screen scene; a pick
  closes the sheet). CONTROLS per scene: VESSEL and INSTRUMENTS: REAL / WIRE / FUEL / HEAT / STATE and 3D MODEL /
  WIREFRAME (dimmed in REAL / WIRE or without a 3D view); ORBIT: SIDE VIEW / SYSTEM; MAP VIEW: FOLLOW GAME / FREE,
  FOCUS (vessel, body, target), RESET VIEW, ZOOM OUT / ZOOM IN and an arrow pad that replaces the drag (each press
  turns the camera as a drag of a twelfth of the view, 15 degrees, through ``MapControl::drag``); CAMERAS: PREV /
  NEXT and one row per camera (``n/N name``, up to six around the selected one; "NO CAMERAS ON THIS VESSEL"
  without); CONTRACTS: PREV PAGE / NEXT PAGE. DOCKING and GLANCE have no controls: the sheet opens on SCENES.
  Lit buttons repeat the state (mode, view, camera). Every button carries the main scene's own hit (``MapHit``,
  ``OrbitHit``, ``VesselHit``, ``CamerasHit``, ``ContractsHit``; ``ContractsHit::PrevPage`` is the sheet's only
  addition) and ``main.cpp`` hands it to the same handler a click on the main screen uses (``orbit_action``,
  ``vessel_action``, ``map_action``, ``cameras_action``, ``contracts_action``), which go on through ``apply_keys``
  like Ctrl+0..9. The sheet is modal but brief: the cockpit above it is dimmed and a press there only closes it
  (never a cockpit command), COCKPIT / MECHJEB on the strip close it, ``<`` / ``>`` keep it open for the new scene,
  and it closes by itself after 10 s untouched or when flight ends. Log: ``click: strip sheet open``,
  ``click: sheet map``, ``touch sheet closed (idle or out of flight)``. ``--touch-sheet controls|scenes`` starts
  with it open (screenshots).
* **Status bar** (D-002). The touch screen's flight scenes draw no skin header, so a 60 px bar
  (``status_bar_height``: h / 32) across the top of the portrait canvas carries its state; COCKPIT and MECHJEB
  fill the 1080x1700 between bar and strip (every button still >= 90 px). Left to right: the link lamp (LIVE
  green, ``STALE 12s`` amber, SEARCHING / LINK LOST) with the SIMULATOR badge (moved here from the scene's centre
  badge), the top caution of the shared order in long words (``PE SURFACE`` on a red band with a square, the others
  amber with a triangle, ``+N`` for the hidden ones, ``NO CAUTION`` dark) computed from the same inputs as the main
  header in the current skin (``caution_fuel``: KSP1 / KSP2 judge the lowest native propellant), then the vessel
  and its situation. The overlay is repainted only when the bar's text or the skin changes. Out of flight (landscape
  letterbox) there is no bar.
* **Skin chrome** (visual QA 2026-12-06, K1-06 / K2-42 / AP-22 / SP-28). The status bar, the control strip and the
  MAIN SCREEN sheet take the skin's typeface and colours (``chrome_style(skin)`` in ``touchstatus.hpp``: Apollo's
  Barlow Condensed on charcoal with the CRT green, Steampunk's Cinzel on iron with brass rims and the cream plate,
  KSP1's Roboto Condensed greys with lime, KSP2's Chakra Petch navy with green, Classic's theme colours);
  ``main.cpp`` passes the touch Display's skin. The caution band and the SIMULATOR badge keep their amber / red.
* **Popups** (D-003). In dual mode the touch screen's Display neither queues nor draws contract popups
  (``Display::contract_popup`` returns on a ``touch_panel`` canvas), so no press on a control is taken as a
  dismiss; the main screen shows them as before (held during burns, R-013). While the main screen shows one, the
  status bar's right slot shows it as one line (``CONTRACT COMPLETED · Rescue ...``,
  ``ContractPopups::shown``); a tap on that line dismisses it on both screens; a tap elsewhere on the bar does
  nothing. The SIMULATOR badge is the only other overlay and lives in the bar.

Tests (``ksphmi_render_tests``): ``touch_layout_keeps_a_status_bar_above_the_portrait_scene``,
``touch_sheet_hits_every_button_through_both_rotations`` (every main scene, both tabs, rotation 90 and 270, each
button >= 90 px, its action from a finger on its centre), ``touch_sheet_paints_in_every_skin_overlay``,
``touch_status_bar_shows_the_header_caution_and_link`` (LIVE, PE SURFACE +1, PE ATMO, STALE / NO DATA, SIMULATOR,
the skin's fuel input, the notice and its tap) and ``contract_popups_go_to_the_main_screen_only_in_dual_mode``
(five skins). ``KSPHMI_SHOTS`` saves ``dual_touch_sheet_*.png`` and ``dual_touch_status_*.png``.

Settings (``hmi-cpp/config.toml``; override in ``~/dev/run/ksphmi/config.local.toml``)::

   [display]
   dual = "auto"            # auto: two screens on the Pi console when both connectors are connected
                            # on: always (desktop: two windows); off: one screen whatever is connected
   [display.touch]
   connector = "HDMI-A-1"   # DRM connector name, or an SDL display index "0", "1"
   rotation = 90            # 90 | 270 (0 = not turned): clockwise turn of the picture on the panel
   scale = 1.0              # render scale 0.25-1 of the scene (the GPU stretches it)
   idle_fps = 10            # full redraws per second while untouched (0 = [display] fps)
   scenes = "cockpit,mechjeb"
   size = "1920x1080"       # panel size for off-screen frames and desktop windows only
   [display.main]
   connector = "HDMI-A-2"
   rotation = 90
   scale = 1.0              # e.g. 0.75 if the GPU runs short
   idle_fps = 0
   scenes = ""              # "" = every flight scene the touch screen does not list
   size = "2520x1680"

If a monitor is mounted the other way round, set that screen's ``rotation = 270``.

**How it works** (``hmi-cpp/src/main.cpp`` ``Screen`` / ``open_screens``, ``dualscreen.hpp``,
``controlstrip.hpp``). ``dual = "auto"`` takes two screens only on a console (no ``DISPLAY`` /
``WAYLAND_DISPLAY``), with an SDL output, when both connectors read ``connected`` in ``/sys/class/drm``. SDL 2.32's
KMSDRM driver (checked in its source) opens the first DRM card with a connected connector and adds one SDL display per
connected connector in ``drmModeGetResources`` order (connector id: ``HDMI-A-1`` 35, ``HDMI-A-2`` 44 on the Pi);
displays have no names, so ``pick_display`` takes the connector's position and checks it against that display's
size, falling back to the one display whose size is the connector's preferred mode (the first line of its sysfs
``modes``). KMSDRM keeps one GBM/EGL surface and CRTC per window and page-flips each window on its own, so each
screen is a full-screen SDL window with its own GL renderer (its own Canvas, Display, skin caches and textures). The
log names the choice: ``display touch: connector HDMI-A-1 -> SDL display 0 (connector order, size matches)``. Any
failure (fewer displays, no GPU renderer, a window that does not open) falls back to one screen as before.

Each screen's Display draws into a render-target texture of the scene's size times ``scale``
(``Canvas::set_screen``: ``set_target(nullptr)`` inside the painters returns to that texture, not to the window).
Before present, ``Screen::compose`` clears the window and copies the scene texture, and on the touch screen the
strip overlay (a transparent canvas-sized texture repainted only when the strip changes), with
``SDL_RenderCopyExF`` turned by ``rotation`` degrees about the destination centre (``panel_dest``). Fingers arrive
in panel (landscape) coordinates, normalised 0..1; ``finger_to_canvas(nx, ny, pw, ph, rotation)``
(``touchinput.hpp``) turns them back: with 90 the canvas's top-left corner is the panel's top-right corner. A press
on the strip acts there; elsewhere it is scaled into the scene's own pixels and handled as on one screen. Each
start logs ``display <name>: <w>x<h> rot <deg> scale <s>`` and the scene rectangle; the per-minute ``perf`` line
is per screen (``perf (touch): ...``). ``SIGUSR1`` saves both portrait canvases as the viewer sees them (not
turned): the main screen's as ``ksphmi-shot.png`` (the name single-screen diagnostics already read) and the touch
screen's as ``ksphmi-shot-touch.png``. Each full-screen window asks for its connector's native mode (the first in
``/sys/class/drm/*/modes``) when KMSDRM's desktop mode differs: with two monitors the console left the 2520x1680
panel at 1920x1080. Sizes are always measured on the window, never on the selected render target (SDL2's
``SDL_GetRendererOutputSize`` answers the target's size).

**Testing without the Pi.** ``ksphmi --demo --dual`` opens two portrait desktop windows side by side (mouse clicks
on the strip work); ``--dual-rotated`` opens windows shaped like the panels with the pictures turned as on the
Pi. ``ksphmi --demo --dual --screenshot out.png`` writes ``out-touch.png`` (1080x1920) and ``out-main.png``
(1680x2520) off-screen; ``--flight-scene mechjeb`` (or ``cockpit``) starts the touch screen there. ``SDL_VIDEODRIVER=dummy`` runs the window path headless. Tests: ``touch_finger_on_a_panel_turned_*``
and ``dual_screen_*`` in ``ksphmi_tests``; in ``ksphmi_render_tests`` ``dual_screen_*`` (the turned copy on the
software renderer, the strip painter, the screen texture; ``KSPHMI_SHOTS`` saves the strip and picker),
``touch_screen_*`` and ``main_screen_ribbon_*`` (no header or tab on the touch screen, the main screen's own scenes)
and ``touch_portrait_*`` (every control placed, at least 90 px, taps through both rotations, text inside its group and
above the census floor, every MechJeb page and sheet, five skins); and
``tests/test_screenshots.py`` (both portrait frames from the CLI with an empty ``XDG_CACHE_HOME``).

**Cost and open points.** The main screen's portrait scene is as many pixels as one 2520x1680 screen, and the
touch screen's portrait scenes add 1080x1700 below the 60 px status bar, plus one full-panel textured copy per
screen and frame and one strip overlay copy; each window waits for its own page flip, so two windows at 60 Hz still
allow the 30 fps loop. The touch screen redraws at ``idle_fps`` while nobody touches it (an interaction, a held
cockpit control, a popup or MechJeb activity draws every tick). Every skin's static art exists once per screen (GPU
memory roughly doubles for it). The first Pi run with both monitors (build 176879a) found the native-mode and
re-layout problems described above, fixed since; the post-deploy smoke test passes on the dual-display Pi. Still to
confirm on the Pi: the touch orientation on the mounted panel (``rotation = 270`` if it is reversed) and GPU time
with both screens (the per-screen ``perf (touch)`` / ``perf (main)`` lines). Rollback without a deploy:
``dual = "off"`` in ``config.local.toml``.


Facility commands
-----------------

.. figure:: images/readme-dual-vab-ksp2.png
   :alt: The VAB touch panel with LAUNCH! beside the main screen's ship report
   :width: 100%

   The VAB on two displays (KSP2 Redux skin, ``ksphmi --dual --demo-scene vab``): the editor touch panel with
   LAUNCH! and SPACE CENTER, and the main screen's ship report.

Outside flight the touch screen of two displays shows a portrait **touch panel** (user decisions 2026-12-05) in the
skin's materials (all five skins; ``facilitytouch.hpp``, drawn by each skin through ``paint_touch_panel`` with its
``CockpitPainter``), without header, ribbon, control strip or contract popup:

* **Space Center**, its four facility dialogs (Mission Control, Astronaut Complex, R&D, Administration) and the
  **Tracking Station**: KERBAL SPACE CENTER with VAB, SPH (BUILD), LAUNCH PAD, RUNWAY (LAUNCH), TRACKING STATION,
  MISSION CONTROL (OPERATIONS), ASTRONAUT COMPLEX, R&D, ADMINISTRATION (PROGRAM) and a full-width SPACE CENTER key.
  The place the game is in is lit green; inside a dialog or the Tracking Station every key but SPACE CENTER is veiled,
  lightly (36/255, visual QA CL-16: the cockpit's veil left the legends at about 3:1), so they stay readable.
* **VAB / SPH**: the craft (parts, mass, delta-v, crew from the ship report, two columns), ACTIVE CONTRACTS (user,
  2026-12-05: what to build for; each contract's title, its first open required parameter as NEXT:, the time to its
  deadline and its rewards, from the facility screens' 5 s ``FleetPoller`` read, which now runs in the VAB too:
  ``Contract.DateDeadline``, ``FundsCompletion``, ``ReputationCompletion``, ``ScienceCompletion``, ``Parameters`` /
  ``ContractParameter.Title``; whatever the game refuses is left out, never guessed; the target body has no kRPC
  call and shows only where the title names it; MORE CONTRACTS pages a longer list), EDITOR PAGES BUILD / ACTIONS /
  CREW & CARGO in one row (the current page lit; a press sends the board's SAS / RCS editor step through
  ``KSPHMI.Press``, one step forward or back as ``EditorPages`` counts, S-030; the SPH has no pages, as for the
  board), and at the bottom **LAUNCH!** beside SPACE CENTER. LAUNCH! takes two presses: the first arms it (red,
  ARMED: PRESS AGAIN with a 5 s countdown, nothing sent; a double tap within 0.4 s only arms), the second within those 5 s sends ``launch confirm``
  (`Launch from the editor`_); a late second press arms it again.
* Anywhere else (LINK SEARCH, LINK LOST, NOT IN FLIGHT): a readable status with a LINK lamp, the server and the
  reason, never a letterboxed copy of the main screen.

Every key is at least 90 px both ways. The GAME REPLY group at the bottom answers each press with one line below its
title band: ASKING KSP: VAB until the reply (the key itself lit amber), then OPENING VAB / BACK TO THE SPACE CENTER,
KSP IS BUSY or UNSAVED CRAFT (led by the amber caution triangle), FACILITY KEYS ARE OFF, CLOSE THE FACILITY FIRST,
NO ANSWER FROM KSPSerialIO (led by the red square). It has no key of its own (visual QA 2026-12-05: a lamp-shaped
"KSP" key there sat on the title band and read as a button). The main screen keeps its facility screens.

**Protocol** (KSPSerialIO 0.19.34.0, scene context port UDP 50002): request ``KSPHMI/1 GO <nonce> <target>[
confirm]``, one reply ``KSPHMI/1 GO <nonce> <status>[ <reason>]`` echoing the nonce. Targets: ``space_center vab
sph launchpad runway tracking_station mission_control astronaut_complex research administration``, and ``launch``
(0.19.36.0, see `Launch from the editor`_). Statuses: ``ok`` (reason ``here`` when already there), ``disabled``,
``invalid``, ``refused`` (``scene``, ``facility_open``, ``launch_dialog``, ``leave_the_editor_first``,
``leave_the_tracking_station_first``, ``scenario``, ``not_in_editor``, ``empty_craft``, ``confirm_required``),
``busy`` (``locked``, ``dialog``, ``search_text``), ``unsaved``, ``failed`` (``no_hmi_dll``, ``no_building``,
``no_facility``, ``exception``). The HMI sends each press once from the telemetry
thread (``KrpcSource::go_one`` / ``send_go``: 0.6 s for the reply to its own nonce, a random first nonce per run) and
publishes the answer in ``Snapshot::facility_reply`` (``no_reply`` when none came). The plugin answers a repeated nonce
with its last reply without acting again. Text, parsing and the decision table: ``HmiSceneCommand`` (KSPSerialIO.dll,
no game types), tested with the shared fixture ``hmi-cpp/tests/data/facility_command_v1.txt`` by
tools/plugin-shipreport-tests and tools/kspsim; ``tools/verify.py`` ``check_facility_command`` checks that plugin, HMI
and kspsim agree.

**Safety.** Read-only by default: only with ``<int name="HmiSceneCommands">1</int>`` in
``GameData/KSPSerialIO/PluginData/KSPSerialIO/config.xml`` (:doc:`plugin`) does the plugin act; otherwise every
request answers ``disabled``. The web HMI's proxy forwards no datagram but the plain context request unless the page
was unlocked with the PIN (``?game=sim`` excepted), so a read-only browser gets no answer. Commands act only in the
SPACECENTER, EDITOR and TRACKSTATION scenes, never in flight, and only where the stock UI would take the same click:

==================== ==========================================================================================
From                 What the plugin does (``HmiFacilityCommands``, KSPSerialIO.Hmi.dll, read from Assembly-CSharp)
==================== ==========================================================================================
Space Center         a building key: ``SpaceCenterBuilding.OnLeftClick()`` on the building of that type (VAB / SPH /
                     Tracking Station save ``persistent`` and load their scene, LAUNCH PAD / RUNWAY open the vessel
                     selection dialog, the dialogs open; a damaged or locked building gets the stock repair menu or
                     popup); ``busy`` while ``KSC_FACILITIES`` is locked or a popup is open, as the mouse click is
facility dialog      SPACE CENTER: the despawn event the Space Center's Escape key fires; other keys ``refused``
launch dialog        SPACE CENTER: ``onGUILaunchScreenDespawn`` (Escape's path; ``busy`` while its search has text)
VAB / SPH            SPACE CENTER: the editor's own exit button (``EditorLogic.exitBtn``: save, then the Space Center);
                     with unsaved changes (EditorLogic's undo level since the last save, read by reflection;
                     unreadable counts as unsaved) the first press answers ``unsaved`` and the HMI arms SPACE CENTER
                     for 8 s; the confirming press clicks the button, and KSP's own exit dialog (save / exit / cancel)
                     then asks on the PC, so a craft is never dropped silently
Tracking Station     SPACE CENTER: its own leave button (save, then the Space Center)
VAB / SPH            ``launch`` (confirmed): the editor's own Launch button, see `Launch from the editor`_
==================== ==========================================================================================

Launch from the editor
^^^^^^^^^^^^^^^^^^^^^^

User decision 2026-12-05: on the VAB / SPH touch panel a big LAUNCH! key does exactly what the editor's own Launch
button does (the VAB launches to the launch pad, the SPH to the runway, as the game picks the editor's launch site).
The HMI arms the key on the first press (ARMED) and sends ``KSPHMI/1 GO <nonce> launch confirm`` only on the second;
the plugin acts only on a request that carries ``confirm`` and only with ``HmiSceneCommands`` = 1.

The plugin (``HmiFacilityCommands``, KSPSerialIO 0.19.36.0) invokes ``EditorLogic.launchBtn``'s click, whose
scene-wired listener is ``EditorLogic.launchVessel()`` (read from Assembly-CSharp): it takes the ship name from the
editor's name field, auto-saves the craft, builds the crew manifest and runs the stock ``PreFlightCheck`` (part count,
size and mass limits of the launch facility, experimental parts, funds, facility operational, no control source,
launch site clear). Every warning and the "launch site occupied" recover dialog therefore appear on the PC, exactly as
for a mouse click; nothing is bypassed. The decision before the click (``HmiSceneCommand.Plan`` / ``LaunchCheck``,
shared fixture ``tools/plugin-shipreport-tests/launch_command_v1.txt``, also read by kspsim):

============================ ===================================================================================
Reply                        When
============================ ===================================================================================
``refused not_in_editor``    the game is not in the VAB / SPH (Space Center, a dialog, flight, ...)
``refused empty_craft``      the editor's ship has no parts (KSP's root-part mode keeps its Launch button locked)
``busy dialog``              a popup is open (a pre-flight warning, the recover dialog, the exit dialog, ...)
``busy locked``              the Launch button is not interactable or ``EDITOR_LAUNCH`` is locked (``EditorLogic``'s
                             own gate, e.g. while the launch sequence runs or a part is held)
``refused confirm_required`` the request had no ``confirm``
``refused scenario``         a non-resumable scenario (as every facility command)
``ok``                       the button was pressed; the game's own checks may still stop the launch with a dialog
============================ ===================================================================================

``ok`` means the click happened, not that the craft is on the pad: the HMI learns the outcome from the scene (the
context reply turns ``flight``), or a later ``busy dialog`` while KSP's warning is up. ``./ci sim`` answers ``launch``
from ``vab`` / ``sph`` the same way and moves the simulated ship to the pad in flight (``Simulator.editor_dialog``
models a popup; the ``empty`` sample ship answers ``empty_craft``). To check in the game: VAB to the pad, SPH to the
runway, an occupied site's dialog, an over-limit craft's pre-flight warning, and the new vessel's name and crew.

KSP.log: ``KSPSerialIO[HMI] facility command <target> from <peer> in <scene>: <status>[ <reason>]``; the Pi's journal:
``facility: go vab -> ok (queued N ms, UDP N ms)`` and ``click: touch VAB``. Without the game: ``ksphmi --demo --dual
--demo-scene space_center|vab|sph|tracking_station|mission_control|...`` (``--demo-editor actions|crew``) answers the
keys as the plugin would (the demo VAB craft counts as unsaved), and ``./ci sim`` answers ``KSPHMI/1 GO`` on its
context port and moves the simulated scene (``tools/kspsim/facility.py``). Renders: ``--dual --screenshot F.png`` with
an empty ``XDG_CACHE_HOME``; tests ``touch_panel_*`` (ksphmi_render_tests, ``KSPHMI_SHOTS`` saves
``touch_<skin>_<scene>.png``) and ``facility_command_*`` (ksphmi_tests). To check in the game: each building's click
(facility names, damaged buildings, the launch dialog), the editor's unsaved-craft dialog and the exits' saves.


.. _hmi-instruments:

INSTRUMENTS scene
-----------------

The first flight scene and the HMI's classic view: the header (vessel, body / situation, clock, link and caution),
the telemetry tiles, the NavBall with SAS mode lamps, resources, NEXT EVENTS, the staging queue, a small ORBIT
diagram and the VESSEL drawing. Each skin draws its own arrangement of the same data (`Settings`_ describes the
skins); on the main screen of two displays it is a portrait layout (`Two displays`_). The paragraphs below describe
the shared parts.

The ten flight metrics occupy a compact two-column block in the upper left (less than 40% of screen height),
leaving resource gauges and a read-only staging queue below them. Each resource is a classic car fuel gauge:
a chrome bezel around a white face, a 110-degree arc across the upper half from E (left) to F (right) with
major ticks at E, 1/4, 1/2 (longest), 3/4 and F, a red mark below 10% and an amber mark below 25%, a red
needle on a charcoal hub in the lower centre, a dark-grey resource symbol (lightning bolt, fuel pump, O2
droplet, MP tank, solid booster, Xe), and an odometer-style window with the percentage (light digits, amber or
red when low). The resource label and the vessel-wide amount/capacity go under the dial, for ElectricCharge,
LiquidFuel, Oxidizer and MonoPropellant; SolidFuel and XenonGas appear when installed. Zero capacity means not
installed (dark-grey face, no needle, ``N/A``), an empty installed tank shows the needle at E and 0%, and
unavailable telemetry shows a light-grey face, no needle and ``--``. The static faces are drawn once per size,
state and resource (``src/gauges.cpp`` holds the pure geometry); each frame draws only the needle, the hub,
the window digits and the labels. Quantities use KSP resource units. The queue shows the current stage number
and up to four remaining activation stages with part counts and KSP's stage delta-v. Resource and stage streams
refresh at 2 Hz, and their collections are rebuilt when the vessel's parts or staging queue changes (including
docking/decoupling). If KSP temporarily rejects creation of a stage delta-v stream, only the missing
streams are retried every 0.5 seconds; working resource and stage streams remain subscribed. These displays
do not activate stages or transfer resources.

The flight layout places compact orbital data on the left, a smaller ORBIT diagram at the upper right,
and a stock-inspired NavBall below it. ``src/navball.cpp`` renders the blue/brown sphere and graduations
from kRPC's surface-frame attitude quaternion, including inverted and vertical flight. Fixed boresight,
heading, pitch/roll, Orbit/Surface/Target speed, SAS/RCS, throttle, G-force, all six orbital direction markers,
target/anti-target and maneuver markers follow the game's live telemetry. SAS mode buttons are read-only
status indicators. Zero-velocity frames and missing targets/nodes hide their undefined markers.
The maneuver readout includes remaining delta-v, countdown, progress and an estimated burn duration/start
using current mass, available thrust and specific impulse; this estimate assumes a constant engine configuration
and is not a staging-aware copy of KSP's burn prediction. Missing navigation telemetry leaves the orbital data
usable. On the launch pad kRPC refuses some values (the surface speed frame is singular, a stage may have no
delta-v): each optional value fails on its own and is retried, the attitude and the session stay up.
The simulator's manual fields include attitude, speed mode (0 orbit, 1 surface, 2 target), target vectors and
node/engine parameters.

Apoapsis markers are omitted when the conic cannot supply a finite position near the parabolic limit,
for both the current orbit and the maneuver preview.

ORBIT's white ring is the measured vessel position relative to the body's centre, projected into a fixed
inertial view plane. The source streams ``Vessel.position`` and ``Vessel.velocity`` in the body's
``non_rotating_reference_frame`` and fixes the view axes while following that vessel/body. The conic is
derived from the same position, velocity and gravitational parameter, so it rotates together with its apsides
without rotating the camera. This avoids apparent vessel jumps during RCS docking in near-circular orbits,
where true anomaly and the periapsis direction are ill-conditioned. Ap/Pe are hidden for effectively circular
orbits without a meaningful apsis direction. This is a 2D inertial projection, not a surface-longitude map;
switching vessels or bodies initializes a new view. The clip still contains unbounded escape trajectories. The
scale and offset fit the drawn extent (body, vessel, current and planned conics, with exact projected ellipse
bounds) to the plot area's full width and height; the axes never move. ORBIT is 27u tall (22u before), which
shrinks the NavBall globe by about 8 % (634 to 582 px at 2520x1680) and keeps it the largest element.

With a maneuver node, ORBIT also draws the orbit that results from it, as KSP's map view does: an orange
(Apollo CRT: dimmer green)
dashed line (dash and gap 1.2% of the panel height, constant on screen) with its own small orange Ap/Pe
markers and a diamond at the burn point; the current orbit stays solid. The source reads the first node's
``Node.orbit`` with ``Orbit.position_at`` / ``Orbit.velocity_at`` at the node's UT in the same
``non_rotating_reference_frame``, so the dashed conic shares the fixed view axes. Only the node's identity, UT
and prograde/normal/radial delta-v are streamed (2 Hz); the post-burn state is fetched again when they change,
and every 2 s while the node exists (KSP re-plans it from the current orbit, e.g. during the burn). The dashed
polyline is cached per node state and (0.5%-quantised) scale. A post-burn orbit that leaves the sphere of
influence or escapes is drawn from the node to the SOI boundary (``CelestialBody.sphere_of_influence``) or
towards the asymptote, inside the clip. The view widens to include the planned orbit, at most 20 times the
current one. A node placed after an SOI change (another body), or any kRPC error, hides only the dashed orbit
(retried after 1 s). On the first node of a session the log says ``maneuver orbit: periapsis ... agrees with
kRPC``, or warns ``frame mismatch?`` when the state vectors disagree with kRPC's own periapsis.
``./ci sim --node 250,900`` adds a 250 m/s prograde node 900 s ahead in the simulator; ``--demo`` has one.

Target, closest approach and encounters (KSP 1 kRPC only; the Redux source leaves these snapshot fields empty).
When ``SpaceCenter.target_vessel`` or ``target_body`` orbits the same body as the active vessel (a moon of the
current body counts: Ike while orbiting Duna; a vessel around another planet does not), ORBIT draws its orbit as
a solid line in the target colour, built from ``Orbit.position_at`` / ``velocity_at`` at the current UT in the
same non-rotating frame and fixed view axes, with the NavBall's target mark (a ring with four ticks) at its
position and its name; a target body is also drawn as a small disc. The closest approach comes from
``Orbit.next_closest_approach(target.orbit)`` on the post-maneuver orbit when a node exists (as KSP), else the
current one: the ``ClosestApproach`` object's ``ut``, ``position`` and ``target_position`` in the same frame
(an older kRPC without it falls back to ``Orbit.time_of_closest_approach`` and ``position_at``). As in the map
view, two chevrons point at each other, the vessel's (blue, or orange on the planned orbit) from above and the
target's from below, joined by a dotted line and labelled with the separation. This install's kRPC has no
``time_of_closest_approach`` / ``distance_at_closest_approach``.

An encounter is a sphere of influence entry into a moon of the current body: ``Orbit.time_to_soi_change`` (NaN
without one) and ``Orbit.next_orbit`` of the current orbit, and of ``Node.orbit`` for the planned path. KSP's
``position_at`` of a future patch around another body adds that body's *current* position, so the patch is not
read from ``next_orbit``: the HMI reads the vessel's and the moon's states at the entry time from their orbits
around the current body and builds the patch as a conic of the moon's gravitational parameter. The current or
dashed planned orbit ends at the entry; the patch inside the sphere is drawn (solid, or dashed when planned) in
the encounter colour around the moon's outline at the entry time, with KSP-like SOI entry/exit icons (a ring with
a notch pointing in or out) and the encounter periapsis labelled ``Pe <altitude>`` (amber below the surface).
With an encounter of the target, the closest approach markers are hidden, as in KSP. Skins set
``Display::orbit_style`` (ksp1/ksp2: the map view's violet target and warm encounter colours; a CRT-styled ORBIT
maps them to dim phosphor green). These values are read on the telemetry thread about once a second, and at once
when the target or the node list changes; each failing part is dropped alone and logged once
(``target orbit unavailable: ...``, ``closest approach unavailable: ...``, ``encounter unavailable: ...``).
In the simulator the target body is the Mun (``target_enabled``), on a 12 Mm circular orbit, with closest
approaches and Mun encounters computed from the coasting vessel or node orbit.

The view fit has hysteresis, so optional content that comes and goes (a node, a target, an encounter) does not
rescale ORBIT abruptly: the held extent grows at once to contain new content and shrinks only after the content
has filled less than 60% of it for 2 s (snapshot time). A new body, vessel axes or panel size refits at once.
The scale stays quantised in 0.5% steps; the geometry itself is never smoothed.


.. _hmi-cautions:

Link status and cautions
------------------------

Every skin uses one link vocabulary (R-007, ``link_status()`` in ``include/cautions.hpp``): ``SEARCHING`` in amber
before the first link, ``LINK LOST`` in red only after a link dropped (``Snapshot::link_lost``, set by
``Source::publish``; the link-lost sound plays then), ``NO DATA 10s`` in amber (connected, but no new sample for
3 s: the game froze or the link stalled), ``LIVE`` in green in flight and ``CONNECTED`` in green outside flight.
Apollo's engraved ``NO LINK`` lamp lights amber while searching and red only for a lost link. A periapsis inside the atmosphere is
orange and one below the surface red while falling (plain on the ground and climbing out).

Every skin has one caution window (owner, 2026-12-05): Apollo's fourth header lamp (unlit it reads ``CAUTION``),
Steampunk's CAUTION jewel, the KSP1/KSP2 status button and, in Classic, the header word, which shows the top
caution in place of ``LIVE``. All follow one order (``include/cautions.hpp``): NO LINK > NO DATA > PE SURF >
PE ATMO > LOW PWR > LOW FUEL > ESCAPE; NO LINK reads SEARCHING (amber) or LINK LOST (red), PE SURF is red, the
rest amber; the periapsis cautions are off
on the ground, and PE SURF warns only while the vessel falls faster than 10 m/s (``falling()``): every ascent has a
periapsis below the surface, and a red caution all the way up hid LOW PWR and LOW FUEL. The legend carries the count of the other active cautions (``NO DATA +3``), shrunk to fit its
window. Each skin keeps its own words (KSP1/KSP2: PE SURFACE, LOW POWER) and fuel measure (KSP1/KSP2
the lowest native propellant, the others LiquidFuel). PERIAPSIS readouts are amber inside the atmosphere and red
below the surface while falling in every skin; Apollo and Steampunk resource readouts take their threshold colour; Steampunk's
lit UPLINK/SAS/RCS jewels are green, amber and red belong to the caution jewel.

kRPC updates streams from ``FixedUpdate``, which stops while the game is paused (Esc menu), so a paused game
leaves the stream channel silent. After 3 s of silence the client asks ``KRPC.Paused`` over the RPC socket: a
paused game keeps the session (asked again every 3 s), otherwise the channel counts as dead and the session
reconnects. Before this check every pause reconnected the Pi every ~6 s (2026-12-01: 265 drops in 30 min of pause).


GLANCE scene
------------

The eleventh and last flight scene (style review S-031, ``docs/design-reviews/approved-20261205-3.md``; ``src/glancescene.cpp``):
the few numbers needed at a distance during ascent, burns and landings, at the type ramp's HERO and CRITICAL sizes,
from the same data as INSTRUMENTS. Rows: a caution band (the top caution and ``+N`` on its colour, 6.4u), NEXT EVENT
(name, an m:ss countdown, delta-v and burn time) beside ALTITUDE and VERTICAL speed (6.4u), APOAPSIS / PERIAPSIS /
STAGE delta-v with their countdowns, then a THROTTLE bar, the LOWEST RESOURCE with its LOW / CRIT word and the SAS
mode. On one display it follows MAP VIEW in the ribbon (``<`` from INSTRUMENTS wraps to it); on the main screen of
two displays the rows stack across the portrait canvas (``glance_portrait``) and the big values are 1.3 times their
landscape size. It has no controls (the MAIN SCREEN sheet opens on SCENES). ``--flight-scene glance``.


.. _hmi-cockpit:

Cockpit panel
-------------

COCKPIT turns a screen into a clickable switch panel (approved 2026-11-16; design proposal with mockups, in
Spanish: `Tablero de cabina <https://claude.ai/artifact/EE5hSyVGXevZa6o73wNuYS>`_). With two displays it is the
touch screen's main scene, in a portrait layout between the status bar and the control strip (`Two displays`_); on
one display it is a tab of the scene ribbon. The scene is kept while the HMI runs (also across screen-size
rebuilds); ``[display] flight_scene`` or ``--flight-scene cockpit`` choose the first one. Outside flight every skin shows its usual facility, VAB or waiting screens.

Every skin draws the same layout (``cockpit_layout`` in ``src/cockpit.cpp``, five groups and a bottom strip) with
its own materials through a ``CockpitPainter``: Apollo's lamp tiles, white group lines, segment windows and a bat
toggle on a hex nut; Steampunk's bulbs and brass plates; Classic's cards; the KSP 1 / KSP 2 buttons and title
bars. Static art (frames, housings, unlit legends, key caps) is cached with the skin's panel; lit lamps, lever
positions, values and click feedback are drawn live.

.. list-table::
   :header-rows: 1
   :widths: 22 40 38

   * - Group
     - Controls (KSP key engraved under each)
     - Shown state (kRPC)
   * - Attitude control
     - SAS ``T``, RCS ``R``, reaction wheels; the ten SAS modes (``Alt+1`` ... ``Alt+0``); speed reference
       ORBIT / SURFACE / TARGET
     - ``Control.SAS``, ``SASMode`` (white when the mode is set but SAS is off), ``ReactionWheels``,
       ``SpeedMode``; TGT / ANTI / NODE and TARGET are veiled without a target or node
   * - Staging & abort
     - ARM, then STAGE (``Space``); guarded ABORT (``Backspace``)
     - the NEXT stage number (KSP's current stage - 1: the current stage is the last one activated, 6 on the pad
       with stages 5..0; ``--`` at 0), the part titles it activates (``Part.Stage == current - 1``), ``StageLock``,
       ``Abort``
   * - Recovery
     - DEPLOY (``Control.Parachutes = true``), guarded CUT (``Parachute.Cut`` on open chutes)
     - STOWED / ARMED / OPEN / CUT from every ``Parachute.State``; SAFE / RISKY / UNSAFE from KSP's own
       ``Parachute.SafeState`` (worst of the stowed or armed chutes); the parachute count
   * - Systems
     - gear ``G``, lights ``U``, brakes ``B`` (held), solar panels, antennas, radiators, cargo bays, intakes
     - the ``Control`` property; grey "NOT FITTED" when ``Parts`` has no such part (legs + wheels for gear)
   * - Action groups
     - custom groups 1-10 (keys ``1`` ... ``0``)
     - ``Control.GetActionGroup``
   * - Throttle · time warp · view
     - FULL ``Z`` / CUT ``X``, ``,`` ``/`` ``.``, MAP ``M``, QUICK SAVE ``F5``, guarded QUICK LOAD (``F9``)
     - throttle %, ``SpaceCenter.WarpRate``

**A click is the key.** ``CockpitInput`` (``src/cockpitinput.cpp``, no SDL) turns a click into the same
``Command`` the key produces, into the same queue (at most 16); only the telemetry thread calls kRPC. New commands:
``ToggleControl`` (``ReactionWheels``, ``SolarPanels``, ``Antennas``, ``Radiators``, ``CargoBays``, ``Intakes``),
``SpeedMode``, ``DeployChutes`` and ``CutChutes``. In flight a command thread sends each queued command as soon as
it arrives, on the telemetry connection (``krpc::Client::invoke`` serializes calls) with the vessel's ``Control``
object looked up once, so a click waits at most for the one call in progress, not for a telemetry iteration. A
click on a switch or action group already knows the state its lamp shows and writes the other state in one call
(``Command::set``); the keys still read the state first. The log shows each command's time in the queue and in
kRPC (``key: Lights on (queued 2 ms, kRPC 48 ms)``). Over Wi-Fi a kRPC call takes about 50 ms (up to about 250 ms)
against a few ms over Ethernet: a wired Mac or PC answers clicks fastest. Mouse coordinates are converted to
canvas pixels (HiDPI);
a touch screen's primary finger works the same way (see "Touch screen" below). BRAKES act while the button is held; losing focus,
changing scene or leaving flight releases them.

**Lamps follow the game, never the click.** A pressed control shows a "sent" outline until the snapshot reports
the change (switch flipped, mode selected, stage number changed, chute state changed). No change within 2.5 s
blinks the control amber for 1.2 s (for example a SAS mode KSP refused); the log says why (``key ... not
applied``). Controls whose result the game does not report (throttle, warp, map, saves) only flash "sent".

**Dangerous controls.** STAGE needs ARM first (a 5 s window, one stage per arming; STAGE without ARM blinks the
ARM lamp). ABORT, CUT and QUICK LOAD have a guard: the first click lifts it, the second within 5 s acts,
but a press in the first 0.4 s is taken as the same double tap and ignored (``CockpitInput::GUARD_SETTLE``). A closed guard
shows ARM's pattern (R-027): a solid plate in the skin's key cap colour 0.8u inside the stripes, the legend on it
(QUICK LOAD reads LOAD over its F9 cap) and the cover's glint only across the plate's top-left corner. The keys
(``Space``, ``Backspace``, ``F9``) act exactly as in KSP.

**INSTRUMENTS buttons (R-010, owner 2026-12-05).** The INSTRUMENTS rows drawn as buttons act like the panel's
controls: KSP1 / KSP2's SAS RCS ORBIT SURFACE TARGET row (4u tall, the node windows above moved up 1.4u) and HOLD ...
NODE row, the Classic and Apollo SAS mode rows, Steampunk's SAS MODE and SPEED REF jewels. ``instrument_buttons()``
(``src/display.cpp``) places them for every skin from ``flight_layout()``; the skins draw them there and
``Display::instruments_hit`` gives the clicked control to the same ``CockpitInput::press`` and command queue. They
stay lit from the game's reported state only.

**Ribbon tabs (R-011).** Each tab's click area (``ribbon_tab_hits()``) keeps the tab's columns and reaches up into
the skin's empty band above the ribbon and down to the panels (KSP1 / KSP2 6.0u to 15.8u, Apollo 10.9u, Classic
11.0u and Steampunk 7.0u to 16.4u); the art is unchanged. ``KSPHMI_SHOTS`` makes ``ksphmi_render_tests ribbon_tab``
save ``SKIN_ribbon_hits.png`` with the old (red) and new (green) rects outlined, for review only.

**Data only while shown, never blocking.** ``Source::set_cockpit`` tells the telemetry thread whether the panel is
on screen; ``CockpitStreams`` (``src/telemetry.cpp``) exist only then. Everything read per sample is a stream:
switch states, groups, abort, stage lock, warp rate, the part lists (which systems are fitted, the parachutes, all
parts) and the current stage, so a sample makes no synchronous call. The work that needs calls (adding those
streams, one State and SafeState stream per parachute, at most 16, and reading ``Part.Stage`` / ``Part.Title``
when the current stage or the part set changes) is queued and run within 40 ms per sample. From a laptop on Wi-Fi
a kRPC call takes about 50 ms: the first version scanned 90 parts in one go and delayed the first sample and every
queued click by seconds. Every value is optional: a failing call blanks that control, never the session.

**Touch screen.** The Pi's 15.6in 1920x1080 monitor has a USB multitouch panel (hid-multitouch). Under SDL
KMSDRM SDL reads it through evdev but synthesizes no mouse events from it (the touch has no window), so ksphmi reads
``SDL_FINGER*`` itself on every platform (``touchinput.hpp``): the first finger of a direct touch device is the
left button (tap = click, drag = MAP VIEW drag), other fingers only pinch (``SDL_MULTIGESTURE``). The HMI sets
``SDL_HINT_TOUCH_MOUSE_EVENTS=0`` and, once a touch screen is known, drops mouse events marked
``SDL_TOUCH_MOUSEID`` (Windows' own emulation), so a tap is never two clicks. A macOS trackpad is an indirect device
and keeps acting as the mouse. At start and every 2 s (panels plugged later; SDL adds them through udev) each new
device is logged once: ``touch device: <name> (id N)``. Tests: ``touch_*`` in ``ksphmi_tests``. With two displays the
fingers belong to the touch screen and are turned through its rotation (see "Two displays").

**Mouse on the Pi.** A USB mouse also works: under SDL KMSDRM SDL reads it through evdev. The full-screen HMI hides the cursor; moving the mouse shows it until 3 s without motion. The fbdev
fallback output has no SDL input events: there the panel is operated with the engraved keys. On KSP 2 Redux the
new commands are logged as not supported (no ``KSP2KEY`` verb yet); the other controls work.

.. uml:: diagrams/seq_cockpit_click.puml

Tests: ``ctrl_plus_and_minus_step_the_flight_scene_without_moving_the_throttle``, ``cockpit_clicks_*``,
``cockpit_stage_needs_arm_and_guards_need_two_clicks``, ``cockpit_lamps_follow_the_game_never_the_click``,
``cockpit_commands_reach_krpc`` (core); ``cockpit_layout_fits_every_screen_without_overlaps`` (3:2, 16:9, 4:3
and the Mac's 2940x1846; every control placed, no overlaps, hit test) and
``cockpit_renders_inside_its_groups_in_every_skin`` (render). ``KSPHMI_SHOTS=DIR`` also writes
``SKIN_cockpit.png`` and ``SKIN_cockpit_clicks.png`` (armed, guard lifted, sent and rejected) for review;
``--demo --flight-scene cockpit`` shows the demo vessel's panel. ``tools/kspsim`` serves every procedure above
(``KrpcTest.test_cockpit_panel_procedures``).


.. _hmi-mechjeb:

MechJeb scene
-------------

.. figure:: images/readme-touch-ksp1.png
   :alt: Touch screen: MechJeb module list, rendezvous planner and the Space Center facility panel
   :width: 100%

   Touch screen pages (KSP1 Stock skin): MechJeb's module list, the RENDEZVOUS planner sheet (scene area
   only) and the KERBAL SPACE CENTER facility panel.

MechJeb's autopilots from the HMI, through the plugin's own kRPC service (no KRPC.MechJeb). Nine modules in
flight-phase order: ASCENT, MANEUVER PLANNER, NODE EXECUTOR, RENDEZVOUS, DOCKING, LANDING, TRANSLATRON, SPACEPLANE
and SMART A.S.S. Each module page mirrors that MechJeb window's options; ENGAGE needs ARM first (the cockpit
panel's 5 s window), values are edited with an on-screen numeric keypad or − / + steps. Two layouts:

* **Touch screen of two displays** (portrait, the usual way to fly it): a **module list** of nine full-width rows,
  then one module's page at full height with **< MODULES** to go back and a red **DISENGAGE** while an autopilot
  runs (details under `Two displays`_). RENDEZVOUS shows MechJeb's Rendezvous Autopilot and Rendezvous Planner
  windows as two sheets (plugin 0.19.35.0).
* **One display** (landscape): the MODULES menu on the left third beside the chosen module's page (*Menu beside
  the module* below); the RENDEZVOUS windows side by side.

History: designed and approved 2026-11-16 (mockups, in Spanish: `Escena MechJeb
<https://claude.ai/artifact/Bz6w131YJtZfeRaCCtNcKG>`_; Ascent Guidance first), phase 2 with every other module on
2026-12-02 (plugin 0.19.8.6), the menu beside the module on 2026-12-03, the touch module list and the rendezvous
planner on 2026-12-05. Not yet tried in the game for every module: the plugin's CHANGELOG marks what needs a game
check. ``--flight-scene mechjeb --mechjeb-page P`` (``menu`` is the module list on the touch screen) renders a page
without the game.

**Engaged autopilot** (R-031, owner 2026-12-05). While a module flies the ship (``mj_module_flying``: engaged,
MANEUVER PLANNER's planned nodes never count) a white lit chip ``AUTOPILOT ENGAGED  ·  ASCENT`` (3u, several modules
joined with ``+``) replaces the version string on the page bar, that module's menu row gets a 0.8u green bar at its
left and its running dot grows to a 1.6u ring. Option buttons keep their green fill.

**Menu beside the module** (user, 2026-12-03: "replace the three left rectangles with a menu like MechJeb's to pick
ASCENT GUIDANCE or DOCKING, and show the chosen one's options where the middle and right rectangles are"). The
scene is no longer a grid of tiles with pages behind it: the left third is a MODULES group with the nine modules
as buttons (the shown one lit white; a dot at the left turns green while ``mj_module_engaged`` says its autopilot
runs), and the rest is the chosen module's full page. There is no **< MECHJEB** button any more. The scene opens on
the module last shown (Ascent Guidance first; ``--mechjeb-page menu`` means Ascent Guidance); choosing another
module disarms ARM and closes the keypad. The page's groups flow down two columns (three when the detail area is
at least 3 x 44u wide), the group with ARM / ENGAGE first (``Flow`` and ``page_groups`` in ``mechjebpage.cpp``);
groups that do not fit go to a second sheet, reached with **PAGE n/m >** on the page bar (``MjControl::Sheet``,
``MechJebInput::sheet``, wrapped by ``mechjeb_layout``). On the Pi's 3:2 screen Ascent Guidance (GUIDANCE and
THRUST), the Maneuver Planner (WHEN) and Spaceplane (HOLDS) have two sheets. The art cache key holds page, path and
sheet. ``mj_module_lines`` (the tiles' summaries) is kept for tests but no longer drawn. The paragraphs below
describe the groups; the page bar and the tiles they mention are this layout's.

**Service.** ``KSPSerialIO.Hmi.dll`` reads and changes MechJeb by reflection (``MuMech.MechJebCore`` of the active
vessel), so MechJeb stays an optional mod: without it the scene says so and shows no values. Procedures of
``KSPHMIFlight`` (flight scene, Unity's thread):

* ``uint MechJebRevision()``: increments when the report text changes (refreshed twice a second).
* ``string MechJebReport()``: the report below.
* ``string MechJebSet(string key, string value)``: ``ok``, ``unknown key``, ``read only``, ``invalid value`` or
  ``unavailable`` (no MechJeb / no core). Keys and units are the report's.
* ``string MechJebAction(string action)``: ``ascent.engage``, ``ascent.disengage``, ``ascent.launch_rendezvous``,
  ``ascent.launch_target_plane``, ``ascent.abort_timed_launch``, ``all.disengage``; same replies. Actions and
  settings are applied on Unity's thread (kRPC runs procedures there).

**Report format v1** (fixture ``hmi-cpp/tests/data/mechjeb_report_v1.txt``, shared by the plugin's format tests,
the HMI parser and kspsim). The first line is ``v=1 rev=N mj=STATE`` plus ``version=X`` when installed; ``mj`` is
``ok``, ``missing`` (MechJeb not installed), ``nocore`` (no MechJeb part or core on the vessel) or
``error:TEXT``. Every other line is one ``key=value``; a key the installed MechJeb lacks is omitted and its control
stays unknown, never zero. Values are numbers in SI units (metres, m/s, seconds, degrees, pascals, fractions 0-1,
flags 0/1) or percent-encoded text. Readers ignore unknown keys, so later modules add lines without a new version.

On the plugin side ``MechJebFormat.cs`` (``KSPSerialIO.Hmi``, plain C# without game or MechJeb types) holds the
key list with each key's kind (flag, number, integer, text) and read-only mark, the actions, the report text,
number formatting (invariant culture, at most six decimals, trailing zeros trimmed, ``nan`` when not finite) and
the parsing of ``MechJebSet`` values; the reflection bridge only reads and writes MechJeb members.
``tools/plugin-shipreport-tests`` (``./ci verify``, *ship report: plugin format*) requires its keys to match the
fixture's in order and its report to reproduce the fixture byte for byte.

Keys map to MechJeb 2.15.3 members (reflected on the shared install, 2026-11-17): ``AS`` is
``MechJebCore.AscentSettings`` (``MechJebModuleAscentSettings``), ``TC`` ``MechJebCore.Thrust``
(``MechJebModuleThrustController``), ``SC`` ``MechJebCore.Staging`` (``MechJebModuleStagingController``), ``AP``
``MechJebCore.Ascent`` (``MechJebModuleAscentBaseAutopilot``). ``Editable*`` fields carry their SI value in
``.Val``; the display multiplier only scales ``.Text``. RO = read only.

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Keys
     - MechJeb 2.15.3 member
   * - ``ascent.enabled`` (RO), ``ascent.status`` (RO, text), ``ascent.t_minus`` (RO, s, only while a timed
       launch is armed)
     - ``AP`` enabled state, ``AP.Status``, ``AP.TMinus`` (reported only while ``AP.TimedLaunch`` is true; absent
       otherwise, which the HMI reads as "no countdown", never 0)
   * - ``ascent.path`` (0 Classic, 1 GravityTurn, 2 PVG)
     - ``AS.AscentTypeInteger``
   * - ``ascent.altitude``, ``ascent.inclination``, ``ascent.lan``
     - ``AS.DesiredOrbitAltitude``, ``AS.DesiredInclination``, ``AS.DesiredLan``
   * - ``ascent.launch_phase_angle``, ``ascent.launch_lan_difference``, ``ascent.warp_count_down``
     - ``AS.LaunchPhaseAngle``, ``AS.LaunchLANDifference``, ``AS.WarpCountDown``
   * - ``ascent.classic.auto``, ``ascent.classic.auto_turn_start_altitude`` (RO)
     - ``AS.AutoPath``, ``AS.AutoTurnStartAltitude``
   * - ``ascent.classic.turn_start_altitude`` / ``_velocity``, ``turn_end_altitude``, ``turn_end_angle``,
       ``turn_shape_exponent``
     - ``AS.TurnStartAltitude``, ``TurnStartVelocity``, ``TurnEndAltitude``, ``TurnEndAngle``,
       ``TurnShapeExponent`` (GravityTurn uses the same start altitude / velocity)
   * - ``ascent.pvg.desired_apoapsis``, ``desired_attach_alt``, ``desired_fpa``, ``pitch_start_velocity``,
       ``pitch_rate``
     - ``AS.DesiredApoapsis``, ``DesiredAttachAlt``, ``DesiredFPA``, ``PitchStartVelocity``, ``PitchRate``
   * - ``ascent.force_roll``, ``vertical_roll``, ``turn_roll``, ``roll_altitude``
     - ``AS.ForceRoll``, ``VerticalRoll``, ``TurnRoll``, ``RollAltitude``
   * - ``ascent.limit_aoa``, ``max_aoa``, ``limit_qa``, ``max_qa`` (Pa·deg)
     - ``AS.LimitAoA``, ``MaxAoA``, ``LimitQaEnabled``, ``LimitQa``
   * - ``ascent.corrective_steering``, ``corrective_steering_gain``
     - ``AS.CorrectiveSteering``, ``CorrectiveSteeringGain``
   * - ``ascent.autostage``, ``last_stage``, ``autodeploy_solar_panels``, ``autodeploy_antennas``,
       ``skip_circularization``
     - ``AS.Autostage`` (property), ``LastStage``, ``AutodeploySolarPanels``, ``AutoDeployAntennas``,
       ``SkipCircularization``
   * - ``thrust.limit_q`` / ``max_q``, ``limit_overheat``, ``limit_acceleration`` / ``max_acceleration``,
       ``limit_throttle`` / ``max_throttle``, ``limit_min_throttle`` / ``min_throttle``, ``smooth_throttle``
     - ``TC.LimitDynamicPressure`` / ``MaxDynamicPressure``, ``LimitToPreventOverheats``, ``LimitAcceleration`` /
       ``MaxAcceleration``, ``LimitThrottle`` / ``MaxThrottle``, ``LimiterMinThrottle`` / ``MinThrottle``,
       ``SmoothThrottle``
   * - ``thrust.prevent_flameout`` / ``flameout_safety_pct`` (fraction 0..1, 0.05 = 5 %),
       ``prevent_unstable_ignition``, ``differential_throttle``
     - ``TC.LimitToPreventFlameout`` / ``FlameoutSafetyPct`` (a percent in MechJeb: the bridge divides by 100 on
       read and multiplies by 100 on ``MechJebSet``), ``LimitToPreventUnstableIgnition``, ``DifferentialThrottle``
   * - ``staging.autostage_limit``, ``pre_delay``, ``post_delay``, ``clamp_thrust_pct``, ``autostaging_once``
     - ``SC.AutostageLimit``, ``AutostagePreDelay``, ``AutostagePostDelay``, ``ClampAutoStageThrustPct``,
       ``AutostagingOnce``
   * - ``staging.hot_staging`` / ``hot_staging_lead_time``, ``drop_solids`` / ``drop_solids_lead_time``
     - ``SC.HotStaging`` / ``HotStagingLeadTime``, ``DropSolids`` / ``DropSolidsLeadTime``
   * - ``staging.fairing_max_q``, ``fairing_min_altitude``, ``fairing_max_flux``
     - ``SC.FairingMaxDynamicPressure``, ``FairingMinAltitude``, ``FairingMaxAerothermalFlux``

**Phase 2 keys** (same rules; the fixture now shows a vessel with one node, a target vessel and a landing target).
Module names are MechJebCore fields (``Node``, ``Landing``, ``Target``, ``Airplane``, ``Thrust``), computer modules
found with ``GetComputerModule`` (``MechJebModuleRendezvousAutopilot``, ``...DockingAutopilot``, ``...Translatron``,
``...SpaceplaneAutopilot``, ``...SpaceplaneGuidance``, ``...SmartASS``) or the bridge's own objects (``Info``,
``Planner``, ``Hmi``).

.. list-table::
   :header-rows: 1
   :widths: 40 60

   * - Keys
     - MechJeb 2.15.3 member or source
   * - ``node.enabled`` (RO), ``node.state`` (RO; 0 warp/align, 1 lead, 2 burn, 3 idle), ``node.autowarp``,
       ``node.lead_time`` (s), ``node.rcs_only``, ``node.kill_roll``
     - ``Node.Enabled``, ``State``, ``Autowarp``, ``LeadTime``, ``RCSOnly``, ``KillRollRotation``
   * - ``node.count``, ``node.next_in`` (s), ``node.next_dv`` (m/s), ``node.burn_time`` (text) (RO; the last three
       only while a node exists)
     - ``Info``: the vessel's maneuver nodes, ``Node.NextNodeBurnTime()``
   * - ``maneuver.operation`` (0 circularize, 1 apoapsis, 2 periapsis, 3 Ap + Pe, 4 inclination, 5 match planes,
       6 transfer to target, 7 match velocity), ``maneuver.time_ref`` (MechJeb's TimeReference number),
       ``maneuver.time_refs`` (RO, the ones the operation offers, ``2,3,4,1``), ``maneuver.lead_time`` (s),
       ``maneuver.time_altitude`` (m), ``maneuver.apoapsis``, ``maneuver.periapsis`` (m), ``maneuver.inclination``
       (degrees), ``maneuver.error`` (RO text)
     - ``Planner``: ``MechJebModuleManeuverPlanner._operation`` / ``_operationId`` (shared with MechJeb's window),
       each operation's static ``_timeSelector`` (``_allowedTimeRef``, ``_currentTimeRef``, ``LeadTime``,
       ``CircularizeAltitude``), ``NewApA`` / ``NewPeA`` (Apoapsis, Periapsis and Ellipticize), ``NewInc``
   * - ``landing.enabled``, ``landing.status`` (RO), ``landing.touchdown_speed``, ``landing.deploy_gears``,
       ``landing.limit_gears_stage``, ``landing.deploy_chutes``, ``landing.limit_chutes_stage``,
       ``landing.rcs_adjustment``
     - ``Landing.Enabled``, ``Status``, ``TouchdownSpeed``, ``DeployGears``, ``LimitGearsStage``, ``DeployChutes``,
       ``LimitChutesStage``, ``RCSAdjustment``
   * - ``landing.target_set`` (RO), ``landing.target_lat``, ``landing.target_lon`` (degrees, only while set)
     - ``Hmi``: ``Target.PositionTargetExists``, ``targetLatitude`` / ``targetLongitude``; a write calls
       ``Target.SetPositionTarget(mainBody, lat, lon)``
   * - ``rendezvous.enabled``, ``rendezvous.status`` (RO), ``desired_distance`` (m), ``max_phasing_orbits``,
       ``max_closing_speed`` (m/s)
     - ``MechJebModuleRendezvousAutopilot``: ``Enabled``, ``status``, ``desiredDistance``, ``maxPhasingOrbits``,
       ``maxClosingSpeed``
   * - ``rendezvous.autowarp`` (plugin 0.19.35.0)
     - ``Node.Autowarp``: both rendezvous windows' Auto-warp toggle writes the node executor's flag, so it is
       ``node.autowarp`` under a second name (a write to either changes both)
   * - ``rendezvous.phasing_altitude`` (m, the planner's "Establish new orbit at N km")
     - ``MechJebModuleRendezvousGuidance.phasingOrbitAltitude`` (private ``EditableDoubleMult``, km on screen,
       metres in ``.Val``)
   * - ``rendezvous.planner_error`` (RO text), ``rendezvous.same_soi`` (RO, only with a target),
       ``rendezvous.target_pe`` / ``target_ap``, ``orbit_pe`` / ``orbit_ap`` (m), ``relative_inclination``
       (degrees), ``closest_approach_in`` (s), ``closest_approach_separation`` (m) (RO, only with a target in the
       vessel's SOI)
     - ``Rdv`` (``MechJebRendezvous``), computed as ``MechJebModuleRendezvousGuidance.WindowGUI`` does: the window
       shows them only while ``Target.NormalTargetExists`` and ``TargetOrbit.referenceBody`` is the vessel's;
       ``TargetOrbit.PeA`` / ``ApA``, the vessel's ``orbit.PeA`` / ``ApA``,
       ``OrbitExtensions.RelativeInclination(orbit, target)``, ``NextClosestApproachTime(orbit, target, now) - now``,
       ``Separation(orbit, target, that time)``; now is ``core.VesselState.time``. ``planner_error`` keeps the last
       planner action's refusal until the next success
   * - ``docking.enabled``, ``docking.status`` (RO), ``speed_limit``, ``force_roll`` / ``roll``,
       ``override_safe_distance`` / ``safe_distance``, ``override_target_size`` / ``target_size``
     - ``MechJebModuleDockingAutopilot``: ``Enabled``, ``status``, ``speedLimit``, ``forceRol`` / ``rol``,
       ``overrideSafeDistance`` / ``overridenSafeDistance``, ``overrideTargetSize`` / ``overridenTargetSize``
   * - ``target.name`` (text), ``target.distance`` (m), ``target.speed`` (m/s) (RO, only with a target)
     - ``Info``: ``Target.Name``, ``Distance``, ``RelativeVelocity``
   * - ``translatron.mode`` (RO; 0 off, 1 keep orbital, 2 keep surface, 3 keep vertical, 4 direct),
       ``translatron.speed``, ``translatron.active_speed`` (RO), ``translatron.kill_h``
     - ``Thrust.Tmode``, ``MechJebModuleTranslatron.trans_spd``, ``Thrust.TransSpdAct``, ``Thrust.TransKillH``
   * - ``spaceplane.enabled``, ``spaceplane.status`` (RO), ``spaceplane.runway`` / ``runway_name`` (RO),
       ``glideslope``, ``approach_speed``, ``touchdown_speed``, ``max_bank``, ``brake_on_landing``
     - ``MechJebModuleSpaceplaneAutopilot``: ``Enabled``, ``AutolandApproachStateToHumanReadableDescription()``,
       ``MechJebModuleSpaceplaneGuidance.runwayIndex`` into the static ``runways``, ``glideslope``,
       ``approachSpeed``, ``touchdownSpeed``, ``maximumSafeBankAngle``, ``bBreakAsSoonAsLanded``
   * - ``airplane.enabled`` (RO), ``airplane.heading_hold`` / ``heading``, ``altitude_hold`` / ``altitude`` (m),
       ``vspeed_hold`` / ``vspeed``, ``speed_hold`` / ``speed``, ``roll_hold`` / ``roll``
     - ``Airplane.Enabled``, ``Enable*Hold()`` / ``Disable*Hold()`` (through ``Hmi``), ``HeadingTarget``,
       ``AltitudeTarget``, ``VertSpeedTarget``, ``SpeedTarget``, ``RollHoldEnabled`` / ``RollTarget``
   * - ``smartass.target`` (MechJeb's Target number, 0 off ... 22 up), ``force_roll`` / ``roll``,
       ``surface_heading``, ``surface_pitch``, ``surface_roll``, ``auto_disable``
     - ``Hmi``: sets ``target`` and ``mode = Target2Mode[target]``, then ``Engage(true)``, like its buttons;
       ``forceRol``, ``rol``, ``srfHdg``, ``srfPit``, ``srfRol``, ``autoDisableSmartASS`` (a change re-engages a
       running hold)

**Phase 2 actions**, each the call MechJeb's own window makes (read from its IL): ``node.execute_one`` /
``node.execute_all`` (``Node.ExecuteOneNode`` / ``ExecuteAllNodes`` with the Maneuver Planner as controller;
``unavailable`` without nodes), ``node.abort``; ``maneuver.create`` (the operation's nodes after the last node, as
its Create), ``maneuver.replace`` (in place of the last one, as its Change), ``maneuver.remove_all``
(``VesselExtensions.RemoveAllManeuverNodes``); ``landing.land_target`` (``LandAtPositionTarget``; needs a target),
``landing.land_somewhere``, ``landing.stop``, ``landing.target_ksc`` (``SetTargetKSC``); ``rendezvous.engage`` /
``docking.engage`` (their window module added as a user; need a target), ``*.disengage``; the Rendezvous
Planner's buttons, each with ``MechJebModuleRendezvousGuidance``'s own calls and arguments (``OrbitalManeuverCalculator``,
then ``VesselExtensions.RemoveAllManeuverNodes`` and ``PlaceManeuverNode``): ``rendezvous.align_planes``
(``DeltaVAndTimeToMatchPlanesAscending`` when ``AscendingNodeExists``, else ``...Descending``),
``rendezvous.establish_orbit`` (radius = ``phasing_altitude`` + body radius: below the apoapsis radius
``DeltaVToChangeApoapsis`` at now + 30 s and ``DeltaVToCircularize`` at the next patch's apoapsis; above the
periapsis radius the same with the periapsis; otherwise ``DeltaVToCircularize`` at ``NextTimeOfRadius``),
``rendezvous.hohmann`` (``DeltaVAndTimeForHohmannTransfer(orbit, target, now, NaN, false, false, true, true)``, its
first burn), ``rendezvous.match_velocities`` (``DeltaVToMatchVelocities`` at the next closest approach),
``rendezvous.get_closer`` (``DeltaVToInterceptAtTime(orbit, now, target, 100, 10, true)``, placed now),
``rendezvous.remove_nodes``. Without a target or with the target in another SOI they answer ``unavailable`` and
``rendezvous.planner_error`` holds MechJeb's own message ("Select a target to rendezvous with." / "Rendezvous target
must be in the same sphere of influence."); an exception from MechJeb's calculator leaves its message there;
``translatron.off``,
``keep_orbital``, ``keep_surface``, ``keep_vertical``, ``direct`` (``SetMode``), ``translatron.exec`` (the target
speed becomes the active one), ``translatron.panic`` (``PanicSwitch``: kills the burn and stages away);
``spaceplane.autoland`` (the chosen runway, ``Autoland``), ``spaceplane.off``; ``airplane.engage`` /
``airplane.disengage``. A setting the bridge's objects refuse (a time reference the operation does not offer, a
latitude out of range, a runway index past the list) answers ``invalid value``.

GravityTurn-only settings (pitch at turn start, intermediate apoapsis, hold time) are added as ``ascent.gt.*`` once
their 2.15.3 members are confirmed by reflection, under the same rule.

MechJeb scene: HMI
^^^^^^^^^^^^^^^^^^

``FlightScene::MechJeb`` is the third scene of the cycle (``--flight-scene mechjeb``, ``[display] flight_scene``)
and has the third ribbon tab; the ribbon (``ribbon_layout`` / ``paint_ribbon`` in ``src/cockpit.cpp``) is shared with
the cockpit panel. ``--mechjeb-page NAME`` (``menu``, ``ascent``, ``maneuver``, ``node``, ``landing``,
``rendezvous``, ``docking``, ``translatron``, ``spaceplane``, ``smartass``) opens on that page (screenshots).

**Model** (``include/mechjeb.hpp``, core): ``parse_mechjeb_report`` reads report v1: the first line's ``v``,
``rev``, ``mj`` and ``version``; every other line one ``key=value``, percent-decoded; CRLF and unknown keys are
accepted, any other version or a line without ``=`` rejects the report. ``MechJebReport::number`` / ``flag`` return
nothing for a missing key, text or ``nan``: a control without a value shows an empty window or an unlit lamp, never
0. ``demo_mechjeb_report()`` serves the fixture's values to ``--demo`` (a core test keeps it equal to the fixture).

**Controls** (``include/mechjebinput.hpp``, core, no SDL): ``mj_fields()`` gives each key its label, display unit
and scale (km, %, degrees), step, decimals and range. ``MechJebInput`` keeps the page (menu / Ascent Guidance) for
as long as the HMI runs; leaving the scene disarms, closes the keypad and forgets pending changes, never the page.
A click becomes ``Command::MechJebSet`` (``key``, SI ``text``) or ``Command::MechJebAction`` in the same queue and
command thread as the keys. Steppers move one step per left click and ten per right click (not Shift: the left
Shift key ramps the throttle in flight; user, 2026-11-17), clamped to the range and rounded to the field's decimals;
a right click anywhere else does nothing; flags write the other
state; the path selector writes ``ascent.path``. ENGAGE AUTOPILOT and the two timed launches need ARM first (5 s,
one action per arming); DISENGAGE and ABORT TIMED LAUNCH do not. A change shows "sent" until a report carries the
value (``ascent.enabled`` for engage/disengage), "rejected" after 3 s without it, and at once when the plugin's
reply is not ``ok``: ``KrpcSource`` publishes the last reply in ``Snapshot::mechjeb_reply``, and the page shows it
for 5 s (``ALTITUDE: INVALID VALUE``). A click on a value opens the keypad (``Keypad``): its first digit replaces
the shown value, ``-`` toggles the sign, DEL / CANCEL / SET; SET checks the range (and whole numbers) before
sending and otherwise says why. While it is open it is modal, and the physical keys 0-9, ``.``, ``-``,
Backspace, Enter and Esc type into it (Esc only closes it); every other key stays a KSP key.

**Pages** (``include/mechjebpage.hpp``, ``src/mechjebpage.cpp``): ``mechjeb_layout`` places everything from the
screen size, page and ascent path alone, ``mechjeb_hit`` finds the control under a click (only keypad keys while
it is open) and ``paint_mechjeb`` draws it with the skin's ``CockpitPainter``: Classic cards, Apollo lamp tiles
and segment windows, Steampunk bulbs and brass, the KSP 1 / KSP 2 buttons. The menu is a 3 x 3 grid of module
tiles in the approved order (Ascent Guidance first, Smart
A.S.S. last). The Ascent Guidance page has a page bar (**< MECHJEB**, title, MechJeb's state) and the groups
TARGET ORBIT, ASCENT PATH (CLASSIC / GRAVITY TURN / PVG and the chosen path's settings), GUIDANCE, THRUST,
STAGING & FINISH and LAUNCH (ARM, ENGAGE AUTOPILOT, DISENGAGE, the timed launches, status with ``T-``, and the
flight's apoapsis, periapsis, altitude and vertical speed from the snapshot). Without data (``mj=missing``,
``nocore``, ``error``, or no report: an older plugin, the scene just opened) the bar says so, every setting is
veiled and no value is drawn. Apollo and the KSP skins cache the static art per screen size, page and path.

**Phase 2 pages** (2026-12-02): the same page bar and three columns of groups (``module_layout`` in
``src/mechjebpage.cpp``); controls are the same lamps, steppers and windows, plus choice lamps
(``MjControl::Choice``: a lamp that writes one value of an integer setting) and read-only windows
(``MjReadout``). Actions come from one table, ``mj_actions()`` (its first five are Ascent Guidance's): an action that
starts an autopilot needs ARM first and is lit green while the report says it runs (``confirm`` key and value).
LAUNCH TO RENDEZVOUS and LAUNCH TO TARGET PLANE never turn green (``MjActionInfo::lit``): the report only has
``ascent.enabled``, which ENGAGE AUTOPILOT shows, not which launch started the autopilot.
``mechjeb_status`` builds each page's STATUS line. Menu tiles light their state lamp from ``mj_module_engaged``
and show up to four live lines of their module (``mj_module_lines``: target orbit and status, the planner's
operation and next node, the landing target, the rendezvous target and distance, the Translatron mode, the
runway and holds, Smart A.S.S.'s attitude), "--" for what the report lacks (user, 2026-12-02: the menu looked
empty). A tile click opens its page.

* **Maneuver Planner**: OPERATION (eight choices), PARAMETERS (new apoapsis, periapsis, inclination), WHEN (MechJeb's
  time references; the ones the operation does not offer are veiled, from ``maneuver.time_refs``; after a time, at an
  altitude), NODES (CREATE NODE, REPLACE LAST NODE, REMOVE ALL NODES, node count, the planner's error as STATUS) and
  EXECUTE (ARM, EXECUTE NEXT NODE, ABORT, time to node, delta-v).
* **Node Executor**: settings (autowarp, RCS only, kill roll, lead time), the next node (count, time, delta-v, burn
  time) and EXECUTE (ARM, EXECUTE NEXT NODE, ABORT, EXECUTE ALL NODES, state, FLIGHT).
* **Landing Guidance**: TARGET (latitude and longitude: typing one sets the target; TARGET KSC), OPTIONS (touchdown
  speed, gear and chutes with their stage limits, RCS adjustment), AUTOPILOT (ARM, LAND AT TARGET, STOP, LAND
  SOMEWHERE, status, FLIGHT). The DESCENT view still shows MechJeb's predicted site while its predictions run.
* **Rendezvous** (2026-12-05: MechJeb's Rendezvous Autopilot and Rendezvous Planner windows, line for line):
  AUTOPILOT and PLANNER, see "Two displays" for their contents. **Docking**: TARGET (name, distance, relative
  speed), SETTINGS, AUTOPILOT (ARM, ENGAGE, DISENGAGE, status).
* **Translatron**: SPEED (target speed, EXEC, active speed, kill horizontal speed), MODE (ARM; OFF, KEEP ORBITAL,
  KEEP SURFACE, KEEP VERTICAL, DIRECT and PANIC need ARM except OFF), STATE (mode and active speed, FLIGHT).
* **Spaceplane**: AUTOLAND (runway index and name, glideslope, approach and touchdown speeds, maximum bank, brake on
  touchdown), HOLDS (heading, altitude, vertical speed, speed, roll: a lamp and its target each), AUTOPILOT (ARM,
  AUTOLAND, AUTOLAND OFF, ENGAGE HOLDS, DISENGAGE HOLDS, status, FLIGHT).
* **Smart A.S.S.**: ORBITAL, SURFACE and TARGET choice lamps (a choice engages at once, like MechJeb's buttons; OFF
  releases), SURFACE ATTITUDE (heading, pitch, roll) and OPTIONS (force roll, auto disable, status).

**Telemetry**: ``Source::set_mechjeb`` tells the telemetry thread whether the scene is shown; only then
``MechJebPoller`` calls ``KSPHMIFlight.MechJebRevision`` every 0.5 s and ``MechJebReport`` only for a new revision
(one or two calls per 0.5 s, never a loop per setting). A kRPC error or a rejected report clears the report (the
scene says "no data" and why) and is retried after 5 s, logged once per reason (``mechjeb: no data (...)``); a new
report state is logged as ``mechjeb: report revision N, ok, MechJeb 2.15.3.0``, each command as ``mechjeb:
MechJeb ascent.altitude=90000 -> ok (queued 1 ms, kRPC 48 ms)``.

Tests: ``mechjeb_report_*``, ``mechjeb_fields_format_step_and_validate``, ``mechjeb_keypad_*``,
``mechjeb_clicks_send_settings_and_wait_for_the_report``, ``mechjeb_engage_needs_arm_and_keypad_sets_values``,
``mechjeb_poller_fetches_on_revision_change_and_commands_reach_krpc``,
``mechjeb_phase2_pages_send_choices_and_actions`` (core);
``mechjeb_layout_fits_every_screen_and_every_control_is_hit`` (every page, every path, the keypad, at 1260x840,
1920x1080, 2520x1680, 2940x1846 and 1024x768) and ``mechjeb_renders_inside_its_groups_in_every_skin`` (render).
``KSPHMI_SHOTS=DIR`` writes ``SKIN_mechjeb_menu.png``, ``SKIN_mechjeb_ascent.png``, ``SKIN_mechjeb_ascent_sheet2.png``, ``SKIN_mechjeb_keypad.png`` and
``SKIN_mechjeb_PAGE.png`` for every phase 2 page;
``--demo --flight-scene mechjeb`` shows the fixture's values. ``tools/kspsim`` simulates MechJeb
(``KrpcTest.test_mechjeb_procedures``, :doc:`simulator`).


VESSEL panel
------------

The flight screen's right column comes from ``flight_layout`` in ``display.cpp`` for every skin and test.
The Classic/Steampunk profile uses a 34u ORBIT / VESSEL row, a 30u-wide VESSEL panel and the NavBall below.
The approved Apollo Flight Deck profile uses a 33u top row in the screen's right half, with 43 percent of
that row's width assigned to VESSEL and the remaining height assigned to the NavBall.
VESSEL draws the active vessel the way the KSP mod Vessel Viewer does (github.com/linuxgurugamer/VesselViewer,
MIT, Copyright (c) 2014 PeteTimesSix; user, 2026-12-04: "it must look like Vessel Viewer"): every mesh's triangle
edges as one-pixel coloured lines on black, no fill, turning slowly about the vessel's long axis (12 degrees a
second, Vessel Viewer's "Medium" spin, with its fixed -15 degree isometric tilt), orthographic. The scale fits the
bounding cylinder about the spin axis (engine cones at full thrust included), so the size never pumps while it
turns. Five modes: REAL first (the default since 0.19.15.0: the 3D model's own textures and colours; see
:ref:`VESSEL 3D model <hmi-vessel-model>`), WIRE (neutral grey lines; neither has a legend) and three with Vessel
Viewer's rules (ported in ``src/vesselwire.cpp`` and ``VesselWireFormat.cs``), chosen with the panel's REAL / WIRE /
FUEL / HEAT / STATE buttons (a row under the title) or stepped with Ctrl+0 / numpad 0; each of the three has its own legend under the
drawing (Vessel Viewer's Stage rainbow was a fourth until the user dropped it, 2026-12-04; the format still carries
each part's inverse stage and the stage count, which the HMI parses and no longer colours by;
``--vessel-mode stage`` now logs a warning and starts on REAL):

* **FUEL** (Vessel Viewer's *Resources*): over all the part's resources, the sum of amount/max of those holding
  more than 2 units divided by the number of resources; red (empty) to yellow (half) to green (full), grey 0.2
  for a part without resources or with all of them at 2 units or less.
* **HEAT**: internal temperature over its maximum when it is hotter than the skin, else skin over skin maximum,
  cubed; ``(0.2 + 0.8 t, 0.2, 0.2 (1 - t))``.
* **STATE**: the root part magenta; ``PartStates`` ACTIVE blue, DEACTIVATED red, DEAD grey, IDLE green, any other
  red.

Every mode also draws Vessel Viewer's engine cones on engines above 1 % thrust (from the thrust transform along
the exhaust, offset and length ``sqrt(part mass)``, the length times the thrust fraction, pulsing +0..20 % every
1.3 s; liquid fuel and oxidizer orange, solid red, air-breathing pink, xenon blue, monopropellant white, any other
magenta) and the centre of mass as a magenta square with a diamond inside on a black square. The drawing is a CPU
raster (``WireRaster``: clipped Bresenham lines, ARGB) uploaded as a streaming texture and redrawn at most 15
times a second (``VESSEL_WIRE_HZ``) or when the data, the mode or the size changes; render tests hold the spin
and the pulse (``Display::hold_vessel_spin``). Measured on the PC: 0.6-0.8 ms per raster for 16 000 edges (the
Kerbal X demo on a 1100 x 830 drawing), and the 1920 x 1080 VESSEL scene renders in 2.7 ms against 4.9 ms for the
old shaded side view (``--bench 300 --offscreen``). Not yet measured on the Pi 4 (several times slower than the PC
in software): about 5-10 % of a core is expected for a full-budget vessel at 15 Hz.

Without the wireframe (``KSPSerialIO.Hmi.dll`` older than 0.19.10.0, or KSP 2 Redux) the panel falls back to the
older shaded side view, one convex outline per part: **FUEL** fills each tank from the bottom to its propellant
level (every resource except ElectricCharge, Ablator, IntakeAir and Ore); parts without tanks are outlines only;
**HEAT** colours each part blue, green, yellow, orange and red by the hotter of its internal and skin
temperature, as a percentage of its maximum (REAL and WIRE show the fuel view there; STATE says it needs the new
plugin). Parts are drawn farthest
first, shaded like vertical cylinders (``Canvas::gradient_polygon``, ``clip_between_x``), with colours derived from
the skin's ``VesselStyle``, a faint 1-2-5 metre grid and a scale bar. The panel clips to its well and restores the
caller's clip in both drawings. Without data it says ``NO VESSEL DATA``. On the shorter NavBall panel the apollo
readout rows close up above the SAS MODE lamps, and the classic globe moves and then shrinks so the speed box and
the HDG caption fit (``Navball::globe_geometry``).

``KSPSerialIO.Hmi.dll`` (0.19.7.0) measures the side view the way Vessel Viewer measures parts: each part's enabled
model meshes (at most 256 vertices per mesh, the bounding box of an unreadable mesh; since 0.19.7.1 not the
renderers whose materials all use effect shaders, ``Waterfall/``, particle or additive: engine plumes reached tens
of metres below the engines) projected on the root part's right/up plane (forward/up when the vessel is wider
that way, 0.19.7.2), then a convex hull of at most 32 points. Launch clamps and towers are skipped, and so is a
mesh reaching well outside its part's colliders (logged once as ``vessel view: skipped mesh``). ``VesselViewReport``
rebuilds that shape only when the active vessel, its part count or ``onVesselWasModified`` change, measures it
again 1 s and 4 s later (published only if it changed: right after a scene load the meshes still stand in the
model's rest pose, before KSP applies the parts' animation states, so a Tundra Rodan pod showed its closed nose
shroud open), and refreshes fuel and heat twice a second; ``KSPHMIFlight.VesselShape`` / ``VesselState`` only read
its cache. The telemetry thread (``VesselViewPoller``) calls ``VesselState`` every 0.5 s and ``VesselShape`` only
when the state's revision differs from the shape it holds. A missing service (older DLL) or text that does not
parse empties the panel, is logged once per reason and retried after 5 s; the session continues. Text format
version 1, two decimals, invariant culture::

   v=1 rev=12 parts=3
   p=0.00,-1.30:18.60,1.30:18.60,0.00:20.00          depth, then x:y points (metres)
   p=0.25,-1.80:9.50,1.80:9.50,1.80:13.30,-1.80:13.30
   ...
   v=1 rev=12
   s=-1:30,48:20,-1:93                                fuel:heat per part, shape order (fuel -1 = no tanks)

``hmi-cpp/tests/data/vessel_shape_v1.txt`` and ``vessel_state_v1.txt`` are the shared fixture: the plugin's
formatter must write them exactly (``tools/plugin-shipreport-tests``), the HMI parses them and kspsim serves
them. ``./ci verify`` (*vessel view: contract*) checks that the three agree.

.. _hmi-vessel-wire:

VESSEL wireframe
^^^^^^^^^^^^^^^^

``KSPSerialIO.Hmi.dll`` 0.19.10.0 measures the wireframe in ``VesselViewReport`` with the side view (same
triggers, same revision, the 1 s / 4 s settle re-measures included): for every part except launch clamps, every
enabled ``MeshFilter`` + ``MeshRenderer`` and every ``SkinnedMeshRenderer`` (``BakeMesh``; in Unity 2019.4 the baked
vertices already carry the transform's scale, so they are placed with an unscaled TRS of the renderer's transform),
skipping effect renderers, depth masks (0.19.19.0, below), the TransparentFX layer (as Vessel Viewer) and meshes far
outside the part's colliders as the side view does; an unreadable mesh gives its bounding box's twelve edges. ``VesselWireFormat`` (plain C#)
then works per part in the root part's frame: vertices rounded to centimetres and welded on that grid (split
normals and UV seams disappear), each unique triangle edge once, and decimation to an edge budget that keeps the
edges that draw the most line first: the angle between the edge's two triangles (borders and explicit lines count
as 180 degrees) times its length, on a log scale of four ranks per doubling, the last rank evenly spaced, so a
thinned cylinder keeps its rims and ribs. The length is there since 0.19.19.0: ranked by angle alone, a live
Wolfhound's bolts and brackets (short, 90 degrees) took the part's whole budget and its bell (2 m ribs, 15 degrees)
drew only its rims; the WIRE view showed an engine as an ellipse (user, 2026-12-04). Budgets: at most ``PartEdgeBudget`` = 900 edges per
part and ``VesselEdgeBudget`` = 16 000 per vessel (every part scaled down together when a vessel exceeds it, never
below 24 edges): the Kerbal X demo (64 parts, about 110 000 triangle edges before welding) keeps 15 963 edges in
319 kB of text; a 200-part vessel stays near the same budget, well under 1 MB. Per part also its inverse stage
(kept in format v1 although the HMI no longer has a STAGE mode), the root flag and its engine (Vessel Viewer's: the first ``ModuleEngines`` and its first thrust transform, with
the propellant class). ``KSPHMIFlight.VesselWire`` / ``VesselWireState`` only read ``VesselViewCache``; the plugin
logs ``vessel view rev N: ... wireframe K parts, E engines, C chars; Unity's thread U ms over F frames ..., pool thread
W ms ...`` on every rebuild (0.19.32.0: the heavy work runs on a pool thread, :doc:`plugin`).

The telemetry thread's ``VesselWirePoller`` calls ``VesselWireState`` every 0.5 s and ``VesselWire`` only when the
state's revision is not the geometry it holds (log ``vessel wireframe: K parts, E edges, G engines, C chars
(revision N)``). A missing procedure (an older plugin) or text that does not parse is logged once
(``vessel wireframe unavailable (side view instead): ...``), retried after 5 s, and the older ``VesselViewPoller``
fills the panel meanwhile. Format version 1, integers only::

   v=1 rev=12 parts=18 stages=6             header: revision, parts, stage count (unused)
   p=5,0                                    a part: inverse stage, root (1) or not (0)
   x=45:-940:0,36:-905:0,...                its points, x:y:z in cm (root frame: x right, y along the stack)
   e=0:1,1:2,...                            its edges, index pairs into its own points
   g=0:-935:0:0:-1000:0:L                   its engine: thrust transform in cm, exhaust direction in 1/1000,
   ...                                      class L / S / A / X / M / O (zero or more g= lines per part)

   v=1 rev=12 parts=18 engines=4            state, same revision, part and engine counts
   s=-1:380:a,640:110:i,...                 per part fuel (permille, -1 grey), heat t (permille), PartState
   g=850:122,0:71,...                       per engine (the g= lines in order): thrust permille, sqrt(mass) cm
   c=0:-550:0                               centre of mass, cm, root frame

Readers ignore line kinds they do not know. ``hmi-cpp/tests/data/vessel_wire_v1.txt`` and
``vessel_wire_state_v1.txt`` are the format's contract fixture (a synthetic 18-part rocket built from lathed
primitives in ``tools/plugin-shipreport-tests/VesselWireTests.cs``): the plugin's formatter writes them byte for
byte (``KSPHMI_WRITE_FIXTURES=1`` rewrites them after a deliberate change), the HMI parses them and embeds them
(``src/vesselwire_fixture.cpp``, checked against the files). ``vessel_wire_kerbal_x_v1.txt`` and its state are the
stock Kerbal X at launch, the ``--demo`` vessel and what kspsim serves: ``tools/craft_wire.py`` (stdlib) reads the
stock craft and the Squad part configs and ``.mu`` models from the game install (read only; variants'
``GAMEOBJECTS``, engine shrouds without a part below and the model root's own transform as KSP handles them) into a
mesh dump under ``build/``, and the plugin test program formats it with the plugin's own formatter::

   python3 tools/craft_wire.py "$KSPDIR" "Ships/VAB/Kerbal X.craft" build/vessel-wire/kerbal_x.json
   dotnet build/plugin-shipreport-tests/bin/PluginShipReport.Tests/release/PluginShipReport.Tests.dll \
       --wire-dump build/vessel-wire/kerbal_x.json hmi-cpp/tests/data/vessel_wire_kerbal_x

Only derived line data of a stock craft enters the repository, never meshes or mod assets. Not yet seen with live
game meshes: check the plugin's ``vessel view rev`` lines (chars, ms) and the HMI's ``vessel wireframe`` line.

.. _hmi-vessel-model:

VESSEL 3D model
^^^^^^^^^^^^^^^

The real vessel, in 3D, rendered by the HMI (user, 2026-12-04: "show the real 3D vessel", hybrid design): the plugin
exports the meshes as they are in flight once per structure change, the HMI draws them on its GPU in real time with
the wireframe's spin, tilt and fit, lit and textured. Five modes (user, 2026-12-04; STAGE dropped the same day), in this order on the buttons of
every skin (VESSEL scene and INSTRUMENTS panel) and for ``Ctrl+0`` / numpad 0: **REAL** (the first and default:
the 3D model with its textures and material colours, lit, no tint and no legend, whatever the 3D switch says; without a
model, an older plugin or a software renderer, the wireframe with a one-line note), **WIRE** (the wireframe only, in
neutral grey lines, Vessel Viewer's "White"), and **FUEL / HEAT / STATE**, Vessel Viewer's colours, drawn as
the solid 3D model or the wireframe as the 3D switch says (in 3D they tint the real look: 30 % white plus 70 % of the
mode colour, multiplied into texture and material colour). ``Ctrl+"."`` (a keyboard on the HMI only: numpad ``.`` is KSP's
NAVBALL_TOGGLE, so the remote does not use it since 0.19.17.0) jumps to REAL and, pressed again, back to the mode before; ``--vessel-mode real|wire|fuel|...``. The engine cones and the centre-of-mass marker are drawn over it. The wireframe stays the alternative
for the data modes (the **3D switch**: ``Ctrl+7`` outside MAP VIEW, numpad Enter on the game PC through the numpad
remote, the VESSEL scene's **3D** button; ``[display] vessel_view = "3d" | "wire"`` and ``--vessel-view`` pick the
first state, nothing is saved) and the
fallback: a plugin before 0.19.13.0, a model not yet exported for the wireframe's revision, SDL's software renderer
(``[display] vessel_3d = "auto"`` draws 3D only with a GPU renderer; ``"on"`` also in software, as the render tests
and screenshots do; ``"off"`` never; ``--vessel-3d``) or an atlas the renderer refused. A small ``3D`` / ``WIRE`` tag
in the drawing's corner says which view a data mode shows whenever there is a choice (every skin, panel and scene).

**The 3D switch's scope** (user, 2026-12-04; the Pi has no keyboard, so the switch was effectively always on): it
affects FUEL / HEAT / STATE only. REAL is always the 3D model and WIRE always lines, so the mode names keep their
meaning whatever the switch says; there the switch is ignored (``VESSEL view: 3D switch ignored in REAL (it applies
to FUEL / HEAT / STATE)`` in the log) and the VESSEL scene's **3D** lamp stays dark. In a data mode the lamp is lit
for the 3D model and dark for the wireframe (``Display::vessel_view_lamp``; also dark when no 3D view can be shown).

**Plugin** (``KSPSerialIO.Hmi.dll`` 0.19.13.0, ``VesselModelExport``): every revision the wireframe publishes starts an
export of the renderers the wireframe kept (same filters: effect shaders, depth masks, TransparentFX, launch clamps,
meshes outside the colliders), so variants, B9 switches, TweakScale, animation poses (the 1 s / 4 s settle re-measures) and
procedural meshes (fairings) appear as the game shows them; skinned meshes are baked. Per distinct mesh: vertices,
normals, UVs and one triangle list per submesh, simplified to a budget per mesh (below; since 0.19.31.0). Per material: ``_Color``
and the ``_MainTex`` texture scaled by the GPU (``Graphics.Blit`` into a temporary ``RenderTexture``, KSP's textures
are not CPU-readable) to at most 128 px a side and read back with ``ReadPixels``. Unity's thread only copies each
mesh's arrays and reads each texture back, in steps of at most ``FrameBudgetMs`` = 4 ms per frame (a step is not
started when the slowest one of its kind so far would overrun the frame); decimation, encoding and hashing run on a
pool thread (``ModelJob``, copies only, no Unity object). The export logs ``vessel model rev N: I instances, M meshes
(n new), T textures (t new), K kB new, ... F frames, busiest X ms, Y ms in all; slowest steps: mesh read A ms NAME
(V verts) (R reads), texture read-back B ms NAME (WxH), finish C ms; pool thread D ms (measure, decimate, encode, J
jobs)``, preceded by the budget lines below.

*Triangle budget and simplifier* (0.19.31.0, ``VesselModelFormat.Allocate``, ``MeshSimplifier``): the vessel keeps
``VesselTriangleBudget`` = 60 000 placed triangles (what the HMI's CPU z-buffer renders on the Pi in about 25-40 ms),
shared by visual importance instead of one cap for every mesh:

* Each distinct mesh (one Unity mesh, however often it is placed) is measured once on the pool thread: the quadric
  simplifier runs it down as far as it goes and records its *error curve*, how many triangles it keeps for a given
  error (root-mean-square distance to the original surface's planes). Curves are kept by mesh, so a re-export reads
  nothing.
* ``Allocate`` picks one error in metres for the whole vessel (each mesh's curve scaled by its largest placed scale),
  the smallest for which the placed total (triangles times instances) fits. Flat, big surfaces reach it with few
  triangles (a 5 m tank wall), curved ones need more (engine bells, nozzles, domes): on the Orion an RL79 bell kept
  216 of 2 184 triangles x6, the 16 m core tank 604 of 2 016, the LES nozzles 392 of 7 488. A mesh smaller than
  ``TinyFraction`` = 0.6 % of the vessel's bounding diagonal (or than the error) is dropped (bolts, rivets, small
  antennas); a kept mesh gets at most ``MeshTriangleBudget`` = 6 000 and at least ``MinMeshTriangles`` = 8 (or its
  own count). The previous export's error is kept while it still fits and fills at least three quarters of the
  budget, so staging reuses every decimated mesh (keys by mesh and budget).
* ``MeshSimplifier`` is a quadric error edge collapse (Garland-Heckbert, half-edge collapses: no new positions, every
  kept vertex keeps its own normal and UV). Positions are welded (a millionth of the mesh's size); the Unity vertices
  at one place are its wedges (vertices with one UV and normals within ~25 degrees merge, so faceted surfaces turn
  smooth). Interior vertices move anywhere; open-border vertices only along the border (a perpendicular plane in the
  quadric keeps rims); UV-seam / hard-edge vertices (two wedges) only along the seam, each wedge onto the matching
  one, so a seam never takes one side's UV; seam corners, cone tips and non-manifold places never move. The link
  condition keeps closed surfaces closed (the old clustering left T-junction cracks and holes) and no collapse may
  turn a triangle over. Vertex clustering (``Cluster``, the pre-0.19.31.0 method, cells split by normal octant and
  1/8 UV square) only finishes a mesh the collapses could not bring down to its budget.
* KSP.log: ``vessel model budgets rev N: error E mm over S m, P of 60000 triangles placed (I instances), M meshes, D
  dropped below 0.6 % of the vessel``, then lines of ``NAME ORIGINAL->KEPT/BUDGET xINSTANCES SIZE m METHOD`` per mesh,
  biggest budget first (METHOD ``kept``, ``qem``, ``qem+cluster``, ``cached``, ``dropped``).
* Cost (.NET 8 on the PC, Unity's Mono is slower): measuring all 82 Orion meshes (289 000 triangles, one of 64 600)
  1.8 s and decimating them 1.1 s more, on the pool thread, once per vessel; Unity's thread only copies arrays as
  before.

*Black patches* (fixed in 0.19.15.0, found in a live 78-part vessel): before, a decimation cell kept its first
vertex's UV for every vertex it merged, so on a heavily decimated tank most triangles stretched across the whole
texture atlas and showed its unused black areas (KSP's part textures are atlases with black gaps); a 21 m core tank
came out as 52 vertices whose UVs belonged to its seams. The HMI, separately, cuts triangles that cross a texture
repeat (below). *The 47.5 ms frame* of that export was decimation on Unity's thread (a 60 800-triangle mesh takes
36 ms to decimate and encode in .NET 8, more in Unity's Mono), now on the pool thread. Meshes are
reused by Unity object, vertex count, bounds and budget, textures by object: after the first export, staging or a
settle re-measure only rebuilds the manifest. ``VesselModelCache`` keeps every text by key (emptied at the start of
an export once it passes 48 MB) and the last finished manifest, which names the wireframe's revision only once every
key it lists is in the cache.

**HMI** (``src/vesselmodel.cpp``, no SDL; ``Display::draw_model``): the telemetry thread's ``VesselModelPoller``
fetches the manifest when the wireframe's revision is not the model held (once a second while the plugin is still
exporting: meanwhile the wireframe is drawn), then every key it does not hold, from the disk cache or the game, at
most 40 ms per sample so the loop keeps its pace, and publishes the model (``Snapshot::vessel_model``) only when
complete. The disk cache is ``$KSPHMI_MODEL_CACHE``, else ``$XDG_CACHE_HOME/ksphmi/models``, else
``~/.cache/ksphmi/models`` (``%LOCALAPPDATA%`` on Windows): ``KEY.mesh`` / ``KEY.tex``, the texts as received,
checked against their key on every read (a bad file is deleted and fetched again); game-derived data never enters the
repository. On the first draw ``build_model_geometry`` flattens the model into the root part's frame (normals through
the cofactor matrix, winding turned for mirroring transforms) and packs every texture into one atlas (cell 0 white
for untextured submeshes; 128 px cells, smaller when the renderer's largest texture would be exceeded; UVs outside
0..1 wrapped per triangle into their cell, half-texel inset against bleeding), uploaded once as a static texture. KSP
tiles textures (UVs past 1) and an atlas cell cannot repeat: a triangle that crosses a whole-number UV line is cut
along it (Sutherland-Hodgman, up to 8 repeats a side) and each piece samples its own repeat of the cell
(``ModelGeometry::cut_triangles``; the live 78-part vessel: 713 triangles, 5 100 pieces). At most 15 times a second
(``VESSEL_MODEL_HZ``) or when the data, mode or size change, ``project_model`` transforms, lights (ambient plus a
light from the upper left front) and tints every vertex, and the frame is drawn with **hidden surfaces resolved by a
depth buffer** (``[display] vessel_depth = "zbuffer"``, the default since 2026-12-04):

- ``rasterize_model`` (core, no SDL) rasterizes every triangle on the CPU into a plot-sized ARGB raster with a float
  z-buffer, in two passes: visibility (the depth plane only, the nearest triangle's index per pixel; top-left fill
  rule, so shared edges never crack nor double) and shading (each covered pixel once: the triangle's interpolated
  vertex colour times a bilinear texel of the CPU copy of the atlas). The projection is orthographic, so affine
  interpolation is exact. Back faces are kept and lit with the normal turned round (**two-sided lighting**): a
  single-sided panel seen from inside (an interstage or fairing through its open top, a decimation hole) shows its
  lit inner side instead of vanishing; a back face is half a pixel of depth farther than a front face at the same
  place, so a panel modelled twice (one per side) never z-fights.
- ``ModelRenderer`` runs projection and rasterization on a thread of its own (one job at a time, the geometry shared
  read-only); the UI thread only uploads the rectangle that changed (``ModelRaster::dirty``: this drawing's and the
  last one's bounds) into a streaming texture with ``SDL_UpdateTexture``, so a slow render never costs a frame. A new
  mode, plot size or held spin is rendered at once on the UI thread (one slower frame on a button press); render tests
  run it inline (``Display::set_vessel_render_thread(false)``).
- The **painter's sort** stays as the fallback (``vessel_depth = "painter"``, ``--vessel-depth painter``, or a renderer
  without streaming textures): back faces dropped (Unity's front faces are clockwise on screen), the rest sorted
  farthest first by each triangle's nearest corner (ties by its centre) and one textured ``SDL_RenderGeometry`` call
  into a plot-sized target texture (drawn directly every frame when the renderer has none). No order is right where
  one part encloses another, so it draws black triangles across interstages and fairings (below).

Why not the GPU's own depth buffer: SDL_Renderer has none, and a raw GL path would cover only the Pi (SDL KMSDRM /
``opengl`` on V3D) and WSL; the Mac and iOS run SDL's Metal renderer and the browser WebGL. The CPU z-buffer is the
same code on every target and is unit tested (``vessel_model_depth_buffer_resolves_interpenetrating_quads``: two
quads passing through each other, right on both halves whatever the order). Every frame copies the texture and draws
the engine cones and centre-of-mass marker over it. While the spinning VESSEL
drawing (3D or wireframe, scene or INSTRUMENTS panel) is on screen the frame loop draws every tick
(``Display::vessel_spinning``), not only when a 10 Hz sample arrives: the drawing moves between samples, and with
both views cached the extra frames are cheap. ``SDL_RenderGeometry`` (SDL 2.0.18 or newer; the PC's deps carry 2.30, the
Pi's sysroot 2.32) keeps everything on SDL_Renderer, so the 3D view works on every target (Pi KMSDRM/GLES, Linux,
macOS, iOS, Windows) without a GL path of its own.

**Cost of the depth buffer** (2026-12-04, the live 43-part "Orion": 53 442 triangles, 1500 x 1170 plot at 2520 x 1680,
``KSPHMI_DEMO_VESSEL=<dump> ksphmi_tests vessel_model_projection_cost`` prints ``VESSEL_MODEL_ZBUFFER_MS``): on the PC
(i7-13620H, WSL) projection 0.8-1.2 ms and rasterization 7.5 ms per render (visibility 5 ms: 33 000 triangle setups,
220 000 row spans, 490 000 pixel tests; shading 80 000 pixels 2.4 ms); the Kerbal X demo 7.5 ms. On the render thread
under ``--bench 300 --windowed`` (WSLg OpenGL) 13 ms per render, and the UI thread's VESSEL draw fell from 2.6 ms
(painter, geometry submitted 15 times a second) to 0.6 ms (0.7 ms upload per render). The Pi 4's A72 ran the painter's
projection of the Kerbal X 2.3 ms against the PC's 0.6-1.0 ms: expect 25-40 ms per render on its render thread (up to
60 % of one of its four cores at 15 Hz) and the UI thread unchanged at 30 frames a second; to confirm with the perf
line (``vessel 3D N renders, project X ms`` is the render thread's time, ``submit Y ms`` the upload) after a deploy.
Rows are spanned from the edge crossings, pixels tested branch-free, and floor/ceil done without libm (x86-64 without
SSE4.1 has no rounding instruction).

**Cost** of the live 78-part vessel (56 755 triangles after the cuts, 1 024 px atlas of 41 textures), measured on the
PC (WSL, x86) with ``KSPHMI_DEMO_VESSEL`` and ``--bench 400 --windowed --size 2520x1680`` on WSLg's OpenGL: a render
(projection 2.8 ms, geometry into the target 6-7 ms including the batch flush) 15 times a second, and frames in
between cost what the scene costs without the model (present CPU 2.1 ms against 1.6 ms with the 3D view off; before
the cache 4.3 ms, the geometry submitted every frame). The perf line adds ``vessel 3D N renders, project X ms, submit
Y ms`` and ``--bench`` prints ``model_renders``, ``model_project_ms`` and ``model_render_ms``. On the Pi (2026-12-04,
before the cache) the VESSEL scene logged 600 frames a minute at draw 10.5 ms and present 7-9 ms: the loop redrew
only on new samples (``rate_hz`` = 10) and every frame submitted the whole geometry; the estimate now is about 15 ms
for a render frame and the scene's own 4-6 ms for the others, 30 frames a second. Still to confirm on the Pi.

Earlier numbers (synthetic models): projecting the Kerbal X demo (19 964 triangles, 9 982 drawn) takes 0.7 ms and
a full 60 000-triangle budget 1.5-1.8 ms (``ksphmi_tests`` prints ``VESSEL_MODEL_PROJECT_MS``); building the geometry
and atlas 1.5 ms once. The 1920 x 1080 VESSEL scene renders in 0.6 ms with 6.1 ms present on WSLg's OpenGL renderer
(wireframe: 0.5 + 5.2 ms) and 4.8 ms in SDL's software renderer (wireframe 1.8 ms; ``--bench 150``). Estimate for the
Pi 4 (Cortex-A72, about 5-6 times slower than this PC on this kind of code): 4 ms per projection for the demo vessel
and about 10 ms for a full budget, at 15 Hz 6-15 % of one core, plus one ~13 000-vertex geometry upload per frame;
to be measured with ``--bench`` on the Pi. Bytes: the demo model is 442 kB of text (35 meshes, 5 textures of 64 px)
and arrives in 38 ms over loopback; a second start reads it from the disk cache (0 bytes, 7 ms). A live vessel with
128 px textures should be 1-3 MB on its first flight and only its manifest afterwards.

Format v1, integers only. The manifest (``KSPHMIFlight.VesselModel()``)::

   v=1 rev=12 parts=18 instances=18 meshes=15 textures=2 tris=1532
   i=PART,MESH,r00:r01:r02:r10:r11:r12:r20:r21:r22,tx:ty:tz,TEX/RRGGBB;TEX/RRGGBB
                       wireframe part (same revision's order), mesh key, 3x3 rotation and scale in 1/10000, translation
                       in mm into the root part's frame, one material per submesh (texture key or "-", base colour)

A mesh (``VesselModelMesh(key)``; ``""`` for a key the plugin does not hold)::

   v=1 mesh=KEY verts=N tris=T subs=S
   b=x0:y0:z0:x1:y1:z1          bounds in micrometres (mesh space)
   p=x:y:z,...                  positions, 0..65535 across the bounds
   n=x:y:z,...                  normals in 1/127 (empty: smoothed from the triangles)
   u=u:v,...                    UVs in 1/4096 (empty: none)
   t=a:b:c,...                  one line per submesh, Unity's winding

A texture (``VesselModelTexture(key)``)::

   v=1 texture=KEY w=W h=H
   d=BASE64                     a 24-bit BMP (rows bottom-up), at most 128 px a side

A mesh's KEY is FNV-1a 64 of everything after its header line, a texture's of its BMP bytes (16 hex digits). The
shared fixtures are *bundles* (the manifest, then every mesh and texture it names): ``vessel_model_v1.txt`` is the
format's contract (the wireframe fixture's synthetic rocket as placed meshes with two generated 16 px textures, written
byte for byte by ``tools/plugin-shipreport-tests``, ``KSPHMI_WRITE_FIXTURES=1`` rewrites it; parsed by the HMI tests,
round-tripped through kspsim's writer ``tools/kspsim/vesselmodel.py``). ``vessel_model_kerbal_x_v1.txt`` is the
*Artifacts found on a live vessel* (user, 2026-12-04, a Rodan pod on a Bagorah tank, plugin 0.19.16.0; dumped and
rendered offline as below, ``--vessel-spin DEG`` holds the spin so before/after frames compare):

- A flat **white patch** over the pod's front: the parachute doors' depth masks. KSPCommunityPartModules'
  ``ModuleDepthMask`` (also on Tundra engine bells; ReStock has its own) gives a mask mesh the ``DepthMask`` shader,
  which writes only depth so the hull behind it is hidden and draws no colour; it has no ``_MainTex`` nor
  ``_Color``, so the export sent it as a plain white mesh. Since 0.19.19.0 a renderer whose materials are all depth
  masks (``VesselViewFormat.IsMaskShader``: the name without spaces contains ``DepthMask``) is skipped like an effect,
  in the wireframe and the model. A material without ``_Color`` takes ``_TintColor`` when it has one.
- The tank looked **transparent below the decoupler** (a dark band with orange triangles): the painter's sort. The
  tank's wall is 48 triangles 3.2 m tall and its open top shows a well floor and an orange dome; sorted by centres, the
  wall's (halfway down) were farther than those of the interior's near side (higher, so nearer from above), and the
  interior was drawn over the wall. Sorting by the nearest corner puts the wall's top edge first. Splitting big
  triangles was tried and dropped: it fixed the band but interleaved coplanar details (an RCS tank's ribs, a pipe on
  the tank, skirt tabs) into zigzags and dashes.
- The **engine missing in WIRE**: the edge ranking above.

*Artifacts on the "Orion"* (user, 2026-12-04, 43 parts; Pi screenshots and the dump rendered offline
in REAL and FUEL at five spins; parts isolated by filtering the manifest's ``i=`` lines):

- **Black triangles across the white cone** below the service module: the cone is the Amun-Ra ICPS decoupler
  (``SWSLSICPSDecoupler``), an interstage shell 5 m wide that encloses the Daleth-IV DHSS upper stage (dark LH2 tank)
  and its engine. Its big panels and the enclosed stage's small triangles cannot be ordered: by nearest corner the
  enclosed stage's triangles were drawn after (over) the shell. Not a procedural fairing (no
  ``ModuleProceduralFairing`` on this vessel), but fairings fail the same way. Fixed by the z-buffer.
- **Dark and green fragments around the engine cluster and at the base**: the same with the NR-U3 engine mount
  (``ModuleJettison`` shroud) around six RL79s and the Kerbodyne cluster adapter around five KS-107s, tank interiors
  through open tops, and flags under the tank walls. Fixed by the z-buffer; flags now show.
- **Holes and crumpled engines**: decimation. The vessel budget (60 000 triangles) was shared per instance with one cap
  for all meshes (``MeshBudget``): with 207 instances the cap came out at about 520 triangles per mesh, so a 5 m tank, the
  pod and each engine bell got as many triangles as a bolt, and vertex clustering left T-junction cracks. The
  two-sided z-buffer shows the lit inside through a crack instead of black. Fixed in the plugin 0.19.31.0 (budget by
  importance, quadric edge collapse, above); checked offline by rebuilding the Orion from its parts' original ``.mu``
  meshes (matched to the dump by bounds, scratch only) through the old and the new pipeline: the old one reproduced
  the dump's cap (536), the new one gives round engine bells and a closed pod at the same 60 000 triangles. Needs the
  new plugin in the game for a live export.

Both HMI fixes work on the current export; the white patch needs a plugin with the mask rule and a new export (any
vessel change, or the next scene load).

``--demo`` model and what kspsim serves: synthetic solids (a lathe per part, an oriented box for flat parts, generated
textures) fitted to the Kerbal X wireframe fixture by ``python3 tools/vessel_model_fixture.py`` (stdlib;
``--check`` compares), so no game mesh or texture enters the repository. Check a live vessel with the plugin's
``vessel model rev`` lines and the HMI's ``vessel 3D model`` and ``vessel 3D`` lines.

*Reproducing a live vessel offline*: dump it read-only over kRPC (``KSPHMIFlight.VesselWire()``,
``VesselWireState()``, ``VesselModel()`` and every key it names) into a scratch folder as ``vessel_wire.txt``,
``vessel_wire_state.txt`` and ``vessel_model.txt`` (the bundle: manifest, then each mesh and texture text), never into
the repository, and point ``KSPHMI_DEMO_VESSEL`` at it: ``--demo`` then shows that vessel
(``KSPHMI_DEMO_VESSEL=DIR ksphmi --demo --flight-scene vessel --vessel-3d on --vessel-mode real --size 2520x1680
--seconds 1 --screenshot F``, or ``--bench``; ``--vessel-spin DEG`` holds the drawing at one angle).

**Scene lettering** (user, 2026-12-03: "the font in COCKPIT PANEL, MECHJEB, ORBIT and CONTRACTS is very small;
only INSTRUMENTS reads well"). Every scene drawn through a ``CockpitPainter`` (cockpit panel, MechJeb, ORBIT,
DOCKING, VESSEL, CONTRACTS, the Tracking Station) letters text at ``readable_units(units)``: under 2.8u it is 40 % larger,
at least 1.95u and at most 2.8u. Each painter's ``text()`` and ``measure()`` apply it (and the Apollo / Steampunk
lamp legends), so layouts keep their order of sizes and text with a room still shrinks to fit it. The scene
ribbon is 4.4u tall with 3.6u tabs, as wide as the ribbon allows (at most 17u). Its ``< CTRL -`` / ``CTRL + >`` captions
and the scenes' Ctrl+n key caps are drawn only where those shortcuts work (``Canvas::shortcut_hints``: ``[input]
hmi_shortcuts`` on and one display).


.. _hmi-docking-scene:

DOCKING scene
-------------

A docking port alignment indicator (user, 2026-12-04), the concept of NavyFish's Docking Port Alignment Indicator
mod (DPAI; not installed, none of its code or art) drawn in our own skins. The sixth flight scene, between ORBIT and
VESSEL (reached as every scene: the ribbon on one display, the touch screen's strip with two); ``--flight-scene docking``. Read only, KSP 1
only (kRPC); KSP 2 shows "NO DOCKING DATA IN KSP 2".

**Which ports.** The own port is KSP's "Control From Here" part when that part is a docking port, else the first
free (``ready``) port facing the target, else the first port; a vessel without ports uses its own centre and axes
(``Vessel.ReferenceFrame``, the same axes). The target is the targeted docking port, else the target vessel's
nearest free port, else that vessel's centre of mass (no axis: no alignment, roll or cone). No plugin command
picks a port, so the scene has no selection buttons: it names the ports it uses in PORTS (``CONTROL`` or ``FACING
TARGET``, ``NEAREST FREE``, a port state other than ready) with the hint "chosen in KSP: Control From Here, Set as
Target", and the HMI log says ``docking: own ... , target ...`` whenever the choice changes.

**Data** (``DockingStreams`` in telemetry.cpp, only while the scene shows: ``Source::set_docking``, forwarded by the
Redux source). Five 2 Hz streams (``TargetDockingPort``, ``TargetVessel``, ``TargetBody``,
``Parts.Controlling``, ``Parts.DockingPorts``) say when to choose again; the choice takes a few synchronous calls
(at most 8 ports per vessel; again every 5 s while it is automatic). The geometry is streamed at 15 Hz in the own
port's ``DockingPort.ReferenceFrame`` (x right, y out of the port, z out of its bottom): the target port's
``Position``, ``Direction``, its bottom axis (``TransformDirection((0, 0, 1), target frame, own frame)``) and its
part's ``Velocity``, or the target vessel's ``Position`` / ``Velocity``; port states and the docked part at 2 Hz.
A failing call (the target left physics range, a port was destroyed) drops the geometry and chooses again; a
refused call shows "NO DOCKING DATA" with kRPC's message. The web service allows the ``DockingPort_Position /
Direction / Rotation`` reads.

**Geometry** (``solve_docking`` in docking.cpp, pure and unit tested). On screen right is +x and up is -z, looking
out of the port. Lateral offset = (x, -z) of the target; closure = the range rate; drift = the lateral velocity.
Alignment: the target's axis reversed should be our +y; ``yaw = atan2(a.x, a.y)``, ``pitch = atan2(-a.z, a.y)``
with ``a = -direction`` tell where to steer. Roll brings the two ports' tops (-z) together. The approach cone is
the angle of our port off the target port's axis. Lamps: **ALIGNED** pitch and yaw under 2 degrees, **ON AXIS**
inside a 3 degree cone or within 0.15 m of the axis, **ROLL OK** under 5 degrees, **DOCKED** the own port docked
and, 2u apart from these four good lamps (R-032), the red **TOO FAST** closing faster than ``docking_speed_limit``
(a tenth of the distance per second, 0.2 to 5 m/s). An ALIGNMENT ERRORS value outside its lamp's tolerance (pitch
or yaw 2 degrees, roll 5 degrees, off axis 3 degrees and 0.15 m) is amber, inside it green.

**Screen** (``docking_scene_layout`` / ``paint_docking_scene``, one layout for every skin with its
``CockpitPainter``). The ALIGNMENT frame holds a dark well (light drawing in every skin): crosshair, half and full
scale rings whose scale follows the target and its drift (0.5, 1, 2, 5, 10 ... m: ``docking_scale``), the target
port as a square (blue, green on axis; an arrowhead on the rim when off scale), its drift over the next 10 s (amber
arrow), the alignment marker (magenta ring with wings, 20 degrees at the rim, green when aligned), our boresight and
the roll index on the rim (green under 5 degrees). Beside it PORTS (own, target, vessel), APPROACH (distance,
closure, safe speed, ahead, lateral X / Y, drift X / Y), ALIGNMENT ERRORS (pitch, yaw, roll, off axis) and the five
lamps. Without geometry the well says why: READING DOCKING PORTS..., NO DOCKING DATA, NO TARGET, TARGET IS A BODY,
DOCKED (to the part held), NO GEOMETRY.

**Without the game**: ``--demo`` runs a synthetic approach (``demo_docking``: 60 m out, closing over 135 s, then
docked for 15 s, looping; it starts mid approach). ``./ci sim --docking`` (kspsim ``--docking``,
``tools/kspsim/docking.py``, the same numbers) targets a port on "Demo Station" approaching the controlling port;
without it kspsim's vessel has no port and no target. ``./ci test_hmi --sim`` runs the HMI against it and checks
the ``docking:`` log line. Tests: ``docking_solution_from_synthetic_port_frames`` (two ports placed in a world frame
under several rotations), ``docking_scale_and_speed_limit``, ``docking_demo_approach_closes_then_docks``,
``docking_scene_fits_every_screen_in_every_state`` (every skin and size, eleven states; ``KSPHMI_SHOTS=DIR`` writes
``SKIN_docking_approach.png``, ``_close`` and ``_no_target``), kspsim ``test_docking_procedures``. Not yet checked
against the live game: the signs of pitch, yaw and roll against KSP's own view of a real approach.


.. _hmi-vessel-scene:

VESSEL scene
------------

A flight scene of its own for the VESSEL panel (user, 2026-12-03: "does VESSEL have a dedicated screen with *
and /? if not, add it"), between DOCKING and CONTRACTS; ``--flight-scene vessel``. The spinning wireframe (``Display::vessel_contents``;
the shaded side view with an older plugin) fills a VESSEL VIEW frame, with REAL / WIRE / FUEL / HEAT / STATE buttons
(a click picks a mode, Ctrl+0 or numpad 0 step through them; the same setting as the panel's). The VESSEL DATA
column lists the part and tank counts, the hottest part (% of its maximum: amber from 65 %, red from 85 %), the
engines firing, mass and thrust, every resource the vessel
carries with amount / capacity, percentage and a bar, the stage KSP fires next (delta-v, TWR, burn time) and the
total delta-v of every stage. A kerbal on EVA shows its card and name, trait and level instead. Layout
``vessel_scene_layout``, hits ``vessel_scene_hit``; test ``vessel_scene_fits_every_screen_in_every_skin``
(``KSPHMI_SHOTS=DIR`` writes ``SKIN_vessel_scene.png``, ``SKIN_vessel_scene_heat.png`` and ``_state``).
With plugin 0.19.13.0 the drawing is the real vessel in 3D (:ref:`VESSEL 3D model <hmi-vessel-model>`); the **3D** button left of the
``Ctrl+0`` key cap is the 3D switch's lamp (lit while a data mode shows the 3D model; dark for the wireframe, in REAL
and WIRE, or when there is no 3D view to offer); a click on it, Ctrl+7 or numpad Enter switch FUEL / HEAT / STATE to
the wireframe and back. Test ``vessel_3d_view_draws_the_model_and_falls_back_to_the_wireframe`` (``KSPHMI_SHOTS``:
``SKIN_vessel_scene_3d_MODE.png`` and ``SKIN_vessel_panel_3d.png``).


.. _hmi-cameras:

CAMERAS scene
-------------

What the vessel's cameras see (user, 2026-12-04): the second flight scene, after INSTRUMENTS; ``--flight-scene
cameras`` / ``[display] flight_scene``. With two displays it is a main-screen scene and PREV / NEXT and the camera
list are on the touch screen's MAIN SCREEN sheet. Plugin 0.19.26.0 (``CameraStreamer``, :doc:`plugin` "Camera channel").

* **Which cameras.** Every camera of the active vessel the plugin knows: RasterPropMonitor's
  ``JSIExternalCameraSelector`` parts (``ExtCam1`` ..., the camera object RPM puts under ``cameraContainer``),
  HullcamVDS ``MuMechModuleHullCamera`` parts (its ``cameraTransformName`` / ``cameraForward`` / ``cameraUp`` /
  ``cameraPosition``, when installed), docking ports (``ModuleDockingNode.nodeTransform``, looking out of the port)
  and claws (``ModuleGrappleNode.nodeTransform``). The user's "Elios light" (TerranArmada save) has no RPM or Hullcam
  part: its camera is the claw. kRPC's own ``DockingCamera`` service was not used: it only wraps the DockingCamKURS
  (OLDD) mod's camera parts, which this install does not have, so ``DockingCamera.Available`` is false here.
* **How.** The plugin renders the chosen camera only while the HMI asks for it (the scene is shown): copies of KSP's
  flight cameras (``GalaxyCamera``, ``Camera ScaledSpace``, the EVE ``Camera VE Underlay/Overlay``, ``Camera 01``
  where KSP still has it, ``Camera 00``, ``FXCamera``: RasterPropMonitor's ``FlyingCamera`` recipe, IVA layers
  16 / 20 hidden) draw into a RenderTexture at the asked size, ``AsyncGPUReadback`` brings it back without stalling
  Unity (``ReadPixels`` where the GPU cannot), and a pool thread turns it into RGB565 + zlib. Scatterer / TUFX /
  EVE effects attached to the main camera as command buffers are not copied (as in RPM's monitors).
  **Scatterer seam** (plugin 0.19.33.0; user, 2026-12-05: a straight seam across the planet, clouds and tint on one
  side, plain planet on the other, moving with the flight camera): scatterer's scaled-mode atmosphere is a
  screen-space pass set up from the game's ``Camera ScaledSpace``, so the copy drew it with the game camera's rays.
  The plugin's ``CameraSeamFix`` re-aims that pass at each copy around its render (``follow``), or switches it off
  for the copy only (``exclude``); ``CameraCloudSeamFix`` in the Hmi assembly's config.xml forces either or
  ``off`` (:ref:`camera channel <plugin-camera-channel>`).
* **Transport.** Its own TCP connection to the game PC (the kRPC address, ``[cameras] port``, default 50004), not
  kRPC: a frame never waits behind telemetry, telemetry never behind frames, and the plugin's rate limit gives
  backpressure (a frame waits in one slot until the last one is written; no queue, so a slow link lowers the frame
  rate instead of adding latency). The HMI connects only while the scene shows and sends ``v1 stop`` when it is
  left. Up to four HMIs at once (the Pi and the Mac), each with its own camera (plugin 0.19.28.0; 0.19.26.0 kept one
  and they kicked each other out every 3 s). A connection the plugin ends at once (``too many camera clients``,
  refused, closed) backs off 3, 6, 12, 24, 30 s; a healthy one (frames, or over 10 s) resets it. Format v1 in
  ``camerafeed.hpp`` / ``CameraFormat.cs``; shared fixture ``tests/data/camera_stream_v1.txt`` (list, a frame
  header, its pixels in hex: a colour bar the HMI test decodes colour by colour, and a status line).
* **Cost.** ``[cameras]`` fps 8, 960 x 540 by default since plugin 0.19.30.0 (user, 2026-12-04; was 640 x 360; the
  plugin clamps to 1-15 fps, 64 x 36 - 960 x 540 and falls back to 640 x 360 by itself while the game's frame cost or
  the link struggles, so frames of either size arrive). Offline at 960 x 540: 1012 KB raw, 179-317 KB with zlib level 1
  on the two screenshots (deflate 12-16 ms in CPython, inflate 4-5 ms); the live 640 x 360 frames were 14-46 KB, so
  expect about 30-100 KB at 960 x 540 (0.3-0.8 MB/s at 8 fps). Measured
  offline on two real KSP screenshots scaled to 640 x 360: RGB565 is 450 KB raw, 83-157 KB with zlib level 1
  (deflate 2.5-4.7 ms in CPython's zlib, inflate 1.1-1.6 ms), so about 0.7-1.3 MB/s at 8 fps; 480 x 270 is 48-94 KB.
  The game-side cost (the extra scene render, ~ a camera's draw calls) is logged by the plugin once a minute while
  streaming: ``cameras perf: N frames ..., render X ms (max Y), read-back, encode, KB per frame, KB/s sent; game frame
  A ms with a render, B ms without``. Not yet measured in the game (it was closed while this was written): read that
  line before raising the defaults.
* **Screen.** The picture large on the left, letterboxed on black, with ``n/N  name`` on it, ``SWITCHING CAMERA...``
  until the new camera's first frame and ``FRAME n s OLD`` past two seconds. On the right PREV / NEXT (key caps
  Ctrl+6 / Ctrl+7; numpad 6 / 7 through the remote; a touch on the picture is NEXT), the camera list (a click picks
  one; pages of rows keep the chosen camera shown), and PART, KIND, FIELD, FRAME AGE (green, amber past 1 s), RATE
  (received fps and the asked rate), SIZE (frame size and KB per frame), GAME RENDER (the plugin's render time on
  Unity's thread; amber past 8 ms) and LINK. Empty states: ``NO CAMERA LINK`` (refused / timed out: plugin older than
  0.19.26.0 or the port blocked), ``CONNECTING TO THE CAMERAS...``, ``NO CAMERAS ON THIS VESSEL``, ``WAITING FOR THE
  FIRST FRAME`` / ``CAMERA PAUSED`` (the plugin's status reason), ``NO CAMERAS IN KSP 2``. The browser HMI has no
  camera channel (its web service relays kRPC and the context only): it shows ``NO CAMERA LINK``.
* **Texture.** One streaming ARGB8888 texture of the frame's size (``Display::camera_image``, through
  ``gpu::create``), updated only when the frame changes (the frame is held by ``shared_ptr``, so a new frame can never
  reuse an old address), freed by ``release_unused`` when the scene is left. The frame loop draws a full frame for
  each new picture and four times a second for the frame age, not every tick.
* **Demo and simulator.** ``--demo`` shows three synthetic cameras (``--demo-cameras N``, 0 = none: the empty
  state); kspsim serves the channel with synthetic frames on TCP 50004 (``--camera-port``, ``--no-cameras``).
  Tests: ``camera_stream_v1_parses_the_shared_fixture``, ``camera_pixels_decode_rgb565_and_zlib``,
  ``camera_selection_keeps_the_camera_by_id``, ``tcp_camera_feed_streams_from_the_channel_and_stops_when_hidden``
  (core), ``cameras_scene_shows_the_picture_in_every_skin_and_reuses_its_texture`` (render; ``KSPHMI_SHOTS=DIR``
  writes ``SKIN_cameras.png``), kspsim ``CameraChannelTest`` and the plugin's ``Cameras`` format test.


.. _hmi-contracts:

CONTRACTS scene
---------------

A flight scene for the current contracts (user, 2026-12-03), after VESSEL and before MAP VIEW.
``--flight-scene contracts`` / ``[display] flight_scene`` start on it. It is read only.

* **SPACE PROGRAM** strip: funds, reputation, science (``--`` where the game keeps none), the number of active
  contracts and the soonest deadline's countdown. A NEXT PAGE button and ``PAGE n/m`` when there are pages.
* **CONTRACTS**: a card per contract, soonest deadline first and those without one last: one to three stars
  (prestige), the title (red when a parameter has failed), required top-level parameters done / in all, the
  deadline countdown (``T-8d 4h``; amber under five KSP days, red under one, ``NO DEADLINE`` for world firsts),
  the agency, the completion rewards (``FUNDS +73,002   SCI +30   REP +18``) and the parameter tree, indented
  by depth: a green dot when complete, a red cross when failed (red text), a ring when still to do, ``(OPTIONAL)``
  after optional ones. Cards fill one column then the next (two columns when the list is 120u wide or more);
  a card taller than the list keeps the rows that fit and a ``+N MORE`` line.
* **Finished contracts** (user, 2026-12-04: "like the stock game"): after the active ones, the most recently
  finished first, come the contracts completed, failed, cancelled or expired since the player was last at the
  Space Center. A lit badge replaces the countdown, in the skin's lamp colour and lettering: ``COMPLETED`` green,
  ``FAILED`` / ``CANCELLED`` / ``EXPIRED`` red, others amber; the title is dimmed and a lost contract shows its
  penalties in red (``FUNDS -4,400   REP -5``). The ACTIVE count and NEXT DEADLINE leave them out. They disappear
  once the player is back at the KSC (a recovery, a "fast travel"): the plugin's rule, see below.
* Pages turn every 12 s by themselves; a click or touch on the list or on NEXT PAGE turns one at once
  (``Display::next_contracts_page``), so a Pi without a keyboard needs nothing else.
* Empty list: ``READING CONTRACTS...`` before the first answer; ``NO CONTRACT DATA`` with the reason and the
  plugin version it needs (0.19.9.0) when ``KSPHMIFlight.Contracts`` fails; ``SANDBOX GAME: NO CONTRACTS`` /
  ``SCIENCE MODE: NO CONTRACTS``; ``NO ACTIVE CONTRACTS`` in a career without any; ``NO CONTRACTS IN KSP 2``
  when the game is KSP 2 (Redux has none; the Redux source passes the scene to its kRPC fallback).

The telemetry thread asks ``KSPHMIFlight.Contracts`` in every flight scene, for the popups: every 2 s, every
second while CONTRACTS is shown (``Source::set_contracts``, ``ContractsPoller``; the plugin rebuilds it at most
once a second), and parses the text only when it changed. A server error or a text that does not parse keeps the
last report, says why (``contracts unavailable: ...``, logged once per reason) and is retried after 10 s; a
reconnection or leaving flight forgets it (a vessel switch or an SOI change does not). Deadlines count down from
the vessel's UT (``Snapshot::ut``), so they move between reports. Text format v1 (``ContractsFormat`` in the
plugin, ``contracts.hpp`` here), one record per line, text percent-encoded UTF-8, unknown words and lines ignored::

   v=1 mode=career count=6                  mode: career, science, sandbox, ... or none; count: contract lines
   ut=5012345.67                            the game's UT when it was built
   funds=152340.5                           funds / reputation / science: only when the game keeps them
   contract title=Explore%20Duna. agent=... prestige=2 accepted=4100000 advance=0 completion=180000 failure=0
            science=30 reputation=45 reputation_failure=0 id=2104 state=active   (deadline=UT when it has one)
   param depth=0 state=complete optional=0 title=Fly%20by%20Duna  the last contract's tree, depth first
   contract title=... id=2106 state=failed finished=5012000.5   a finished contract: when it left the active state

``id`` is KSP's ``ContractID`` (contracts are matched across reports by it, else by title and agency); ``state``
is ``active``, ``completed``, ``failed``, ``cancelled``, ``expired`` (deadline missed), ``withdrawn`` or another
lower-case ``Contract.State`` name; a line without ``state`` (plugin 0.19.9.0) is active. **Which finished
contracts are listed** (plugin 0.19.11.0): those whose ``DateFinished`` is at or after the UT of the player's last
Space Center visit, taken when the Space Center scene has loaded and again when it is left, so a contract
finished in flight stays until the player is back at the KSC, and one finished at the KSC itself (a recovery
completes it there) is gone in the next flight. Before any Space Center visit in this game session, the UT of the
first scene loaded with a game counts; nothing finished is listed at the main menu (``ContractsSpaceCenterClock``).

.. _hmi-contract-popups:

**Contract popups** (user, 2026-12-04: "a popup of about 10 s, in any flight scene, like KSP's messages"). Each
new report goes through a ``ContractWatcher`` (``contracts.hpp``): a contract active in the previous report and
finished in this one (or new and finished after the previous report was built) gives ``CONTRACT COMPLETED`` with
its rewards (``FUNDS +42,300    REPUTATION +7.5``, science too), or ``CONTRACT FAILED`` / ``CANCELLED`` /
``EXPIRED`` with its penalties in red (``NO PENALTY`` when there are none); a parameter of a contract still active
that became complete gives ``REQUIREMENT MET`` (failed: ``REQUIREMENT FAILED``) with the parameter and the
contract's title. The first report after a connection or after coming back to flight is only a baseline, so a
reconnection never announces what was already finished; a report older than the previous one (a quickload, a
revert) or of another game mode announces nothing either. Events carry rising sequence numbers in
``Snapshot::contract_events``; the Display (``ContractPopups``, ``contractpopup.hpp``) queues those it has not
seen and shows them one after another over whatever flight scene is up, in every skin, drawn last with the skin's
``CockpitPainter`` (frame, lettering at ``readable_units``): a contract for 10 s, a requirement for 5 s, a bar
along the bottom emptying meanwhile and ``+N MORE`` while others wait (at most 12; a burst drops the oldest
waiting requirement notices first). The popup docks over the VESSEL panel (R-013, owner 2026-12-05:
``contract_popup_rect`` takes ``flight_layout()``'s VESSEL rectangle in the skin's profile), the least critical live
panel, so it never covers the metric tiles: headline on two lines, title and requirement wrapped (the last line ends
with ``...``), one reward per line. Queued popups are **held** while the throttle is above 0 or a maneuver node is
less than 60 s away (``contract_popups_held``; not for a kerbal on EVA): nothing shows or expires then, and the
popup that waited gets its full time once the burn is over. A click or
touch on it dismisses it and goes no further; a click elsewhere reaches the scene as usual, and once the popup is
gone it blocks nothing. While a popup is up (and for the frame after it) every frame is drawn in full, since a
NavBall-only frame would paint the globe over it. ``--demo`` shows one: two seconds in the rescue contract's last
requirement is met, at four seconds the contract completes (``DEMO_PARAM_AT`` / ``DEMO_DONE_AT``), so
``--screenshot`` with ``--seconds 3`` shows ``REQUIREMENT MET`` and ``--seconds 9`` ``CONTRACT COMPLETED`` when the
demo's throttle is closed; the demo flies at 42 % throttle, so its popups are held (the render test
``contract_popups_show_over_every_flight_scene_and_go`` captures them with the throttle at 0).

``hmi-cpp/tests/data/contracts_report_v1.txt`` is the shared fixture: the plugin's formatter writes it exactly
(``tools/plugin-shipreport-tests``), the HMI parses it (``contracts_report_v1_parses_the_shared_fixture``), the
demo source shows it (moved to the demo's UT) and kspsim serves it (``KrpcTest.test_mechjeb_procedures``, which
also finishes a contract with ``KrpcServer.finish_contract(id, state)``, the transition the Pi announces). It holds
four active contracts, one completed and one failed.
Tests: ``contracts_report_rejects_other_versions_and_keeps_unknown_words``,
``contracts_report_states_and_plugin_0_19_9_lines``, ``contract_events_from_two_reports``,
``contract_watcher_never_announces_the_first_report``, ``contracts_poller_keeps_the_last_report_through_errors``,
``contracts_poller_turns_a_completion_into_one_event`` (core),
``contracts_scene_fits_every_screen_and_pages_every_card_once`` (render: every skin and size, six and thirty
contracts, every empty-list reason; ``KSPHMI_SHOTS=DIR`` writes ``SKIN_contracts.png`` and
``SKIN_contracts_page2.png``), ``contract_popups_queue_one_after_another`` and
``contract_popups_show_over_every_flight_scene_and_go`` (render: INSTRUMENTS, COCKPIT PANEL and CONTRACTS in every
skin and size; ``SKIN_contract_popup.png``).


.. _hmi-map-view:

MAP VIEW scene
--------------

.. figure:: images/readme-dual-map-ksp1.png
   :alt: The MAIN SCREEN sheet on the touch screen beside MAP VIEW on the main screen
   :width: 100%

   MAP VIEW on the main screen, worked from the touch screen's MAIN SCREEN sheet (KSP1 Stock skin, demo data
   with the bundled body illustrations; ``--dual --flight-scene map --touch-sheet controls``).

The ninth flight scene (user, 2026-12-04: "a MAP VIEW scene that can rotate and shows exactly what the game's
map view shows"), after CONTRACTS and before SCANSAT; ``--flight-scene map``. With two displays its camera keys
(FOLLOW GAME / FREE, FOCUS, RESET VIEW, ZOOM and an arrow pad instead of the drag) are on the touch screen's MAIN
SCREEN sheet. A perspective 3D view like KSP's map, drawn with the same colours and markers
in every skin (the skin only frames it and letters the MAP CAMERA column):

* **Bodies** as spheres lit by the Sun (``MapRenderer``: a UV sphere through ``SDL_RenderGeometry``, back faces
  culled, a soft terminator and a dark night side), textured with the game's own colour map (KSPHMIBodies, the
  looks the ORBIT art uses; without them the stock illustration of ``assets/bodies`` wrapped round the sphere, or
  a plain sphere in the orbit colour) and turned as the game turns them (spin rate and the surface directions of
  longitude 0 / 90 from the report, the texture ``u`` there measured by the plugin), with an atmosphere halo
  fading on the night side, the Sun as a glowing disc, a star field fixed in space, and bodies too small to see
  as KSP's small round icons. Every body carries its name (hidden ones do not). A body the eye is close to
  (within two radii) or whose centre is behind the eye is **ray-cast** per pixel instead (``ray_cast_sphere``:
  the same light, colour map with bilinear sampling and mapping, an atmosphere glow past the limb and a haze
  towards it), at about 200,000 rays over the view scaled up smoothly: a mesh there folds behind the eye, its flat
  faces stand kilometres above the true surface and its outline leaves the halo's circle. So Kerbin is drawn
  however low the camera is (user, 2026-12-04, on the pad: "no Kerbin at all").
  A body drawn 40 px or more in radius gets the game's **detail look** (plugin 0.19.20.0, see
  :ref:`body looks <hmi-body-looks>`; user, 2026-12-04: "in MAP VIEW Kerbin looks horrible, in the game it looks perfect"):
  ``want_body_detail`` asks the telemetry thread for it, ``BodyDetailPoller`` serves it from the disk cache or
  downloads it, and the sphere is textured from it (up to 2048 x 1024 instead of the 512 x 256 look). When its
  colour map carries the oceans' mask the water gets KSP's soft sun glint: a Blinn-Phong highlight per vertex
  added through a half-size gloss texture (``SDL_BLENDMODE_ADD``) on the mesh, per pixel (no ``pow``) when
  ray-cast. Large spheres are finer meshes (40 x 80 above 320 px radius). The cached sphere textures are keyed
  by the map they used, so a detail look arriving redraws them once; the detail looks of bodies no longer drawn
  large are dropped (at most two held, about 10 MB each). The halo, the rim and the cached square follow the
  sphere's projected limb (the circle where the eye's tangents touch it, projected): off the view's axis a sphere
  is an ellipse larger than its angular radius, and a circle of that radius left a dark ring inside Minmus and
  cut the disc at the square's edges (the Pi, 2026-12-04; fixture ``tests/data/map_view_minmus_v1.txt``).
  **Relief** (plugin 0.19.21.0; user, 2026-12-04: "bodies must be real 3D bodies, Minmus' surface is not flat"):
  for the same bodies ``BodyReliefPoller`` fetches ``KSPHMIBodies.Relief(name)``, a 512 x 256 global height map
  sampled from the game's own terrain (``v1 relief name W H sig ocean base64``, int16 metres, rows north first,
  column 0 at longitude -180; ``v1 pending`` while the plugin samples it, ``v1 none`` without terrain), cached in
  ``~/.cache/ksphmi/looks/<name>-relief.txt`` and shown from the disk at once in later sessions (checked with the
  game once per session). ``parse_body_relief`` turns it into normals at true vertical scale (no exaggeration: Minmus'
  6 km on 60 km, Kerbin's under 1 %). The mesh's vertices are raised by the heights (the outline carries the
  mountains; seas stay at 0), and the light comes from a 512 x 256 shade texture (the terrain's normals against the
  Sun in the body's frame, redrawn when the Sun moves a quarter degree over the body: about every 15-30 s)
  multiplied over the map (``SDL_BLENDMODE_MOD``); the ray-cast sphere lights each pixel with the same normals. No
  rim is drawn over a relief. Orientation is checked against the live game (``map_view_turns_the_bodies_as_the_game_does``,
  two dumps 9.8 s apart with kRPC's latitude / longitude of the vessel: the report's axes, the HMI's turning of the body
  and the vessel's propagated orbit agree to 0.01 degrees). Without the game's look Kerbin uses the stock
  illustration wrapped as a map: its longitudes now come from the disc's inner 63 degrees (the foreshortened limb
  stretched into horizontal bands: the Pi's screenshot of 2026-12-04) and the default texture mapping is KSP's
  (``u`` 0.25 at longitude 0, 1.0 at 90 east, as the live game reports).
  **Alignment and the game's normal map** (plugin 0.19.22.0; the Pi, 2026-12-04: the KSC pad over open sea). The
  geometry was right (the pad's position against ``lon0`` / ``lon90`` gives lat -0.097, lon -74.55, as kRPC; ``u0``
  0.25 / ``u90`` 1 is KSP's ``u = 1 - (lon - 90) / 360``, CBAttributeMapSO's layout, ``v`` 1 at the north pole):
  the texture was the stock illustration, whose continents are invented, because Kerbin never had a game look
  (Parallax keeps ``_MainTex`` a placeholder; the plugin now reads ``_ColorMap``). Without a game colour map a body
  with a relief is now coloured from it (``relief_colour_map``: seas blue by depth, land green to grey by height,
  snow on the highest, polar ice; 1024 x 512 in the colour map's ``u`` layout): the real coastlines, the pad on the
  coast. The illustration remains only for bodies with neither. MAP VIEW also asks for ``BODY#normal``, the game's
  scaled normal map as geographic normals (R east, G north, B up; up to 1024 x 512, same ``u`` / ``v`` as the colour
  map); with it the shade texture is built from those normals at their size (the relief's 512 x 256 otherwise) and
  the ray-cast sphere lights each pixel with them, capped by the smooth sphere's light so peaks on the night side
  stay dark. This is what shows mountains and craters from orbit in the game. Tests:
  ``map_view_puts_the_texture_landmark_under_the_vessel`` (a synthetic landmark placed by KSP's own layout lies round
  the vessel's icon after the body turned 600 s, mesh and ray-cast), ``map_view_without_a_colour_map_draws_the_reliefs_coastlines``,
  ``map_view_lights_the_games_normal_map``. ``map_view_live_dump_shot`` reproduces a Pi frame offline from live
  files kept out of the repository (``KSPHMI_LIVE_MAP``, ``KSPHMI_LIVE_RELIEF``, ``KSPHMI_LIVE_LOOK``,
  ``KSPHMI_LIVE_NORMAL``, ``KSPHMI_SHOTS``).
  **Clouds** (plugin 0.19.24.0; user, 2026-12-04: "the planet shows no clouds, while the game renders them"). KSP's
  map view draws EnvironmentalVisualEnhancements' ``layer2D`` cloud shells (StockVolumetricClouds: Kerbin's base
  layer at 2.2 km and the cumulonimbus at 10 km, Duna's dust, Eve, Jool, Laythe). ``CloudPoller`` reads
  ``KSPHMIBodies.Clouds`` (format v1, fixture ``tests/data/body_clouds_v1.txt``: ``v1 clouds UT`` + per layer its
  name, body, texture detail look, altitude, ``_Color`` tint, the geographic-to-texture frame ``C`` at ``UT`` and its
  turn ``axis`` / ``rate``) every 10 s while a body is drawn large; MAP VIEW then asks for each layer's texture, the
  detail look ``BODY#clouds:LAYER`` (RGBA, alpha the cover, rows from EVE's ``v`` = 0; ``make_cloud_detail`` keeps
  the alpha, cached like the looks, at most three layers per body). The layer's frame now is
  ``C x Rot(axis, rate x (t - UT))`` (``cloud_frame``: EVE turns its layers over the body by their own speed, so the
  HMI propagates the game's own rotation instead of polling it), and a geographic direction samples the texture as
  EVE's shader does (``cloud_uv``: ``u = 0.5 + atan2(c.x, c.z) / 2 pi``, ``v = acos(c.y) / pi``). Each layer is a
  translucent shell ``altitude`` above the surface, lowest first: a mesh laid out in the layer's own texture frame
  (no seam crosses a face; back faces culled; drawn with the sphere into its cache, the cloud frame part of the cache
  key) or, ray-cast, the ray's intersection with the shell composited over the surface. Lit by the Sun per vertex /
  pixel like EVE's shader (``_MinLight`` 0: dark at night, never brighter there than by day), times the tint
  (saturating, as EVE's ``_Color`` above 1 does) and its alpha. Cloud textures are halved to at most 1024 x 512 on
  decoding and the layers of a body that turn together (same frame and rate: Kerbin's two) are merged into one
  tinted texture, so a sphere redraw blends one shell (the Pi went from about 8 to 27 ms a frame with two
  2048 x 1024 layers while FOLLOW GAME moved the view every frame). An older plugin, or a game without EVE, answers
  nothing or no layer: no clouds. The colour map never has clouds baked in. Test
  ``map_view_draws_the_games_cloud_layers_lit_by_the_sun`` (a synthetic layer turned and propagated 5000 s: its cloud
  disc over the sub-camera point, white by day, dark at night, mesh and ray-cast; ``KSPHMI_SHOTS`` writes
  ``map_clouds_off_*`` / ``map_clouds_on_*`` before/after frames).
* **Orbits**: every body's orbit in its colour (``color`` = the renderer's ``nodeColor``, plugin 0.19.18.0: Duna
  red, Eve purple...; the line at 75 % of it, KSP's at half) and the orbits KSP draws for other vessels (the
  target's in KSP's target colour), each fading away behind its object as KSP's do. An orbit line shows only while
  the camera's distance from its pivot over the orbit's \|sma\| lies between the renderer's
  ``lowerCamVsSmaRatio`` and ``upperCamVsSmaRatio`` (``fade=``, else KSP's 0.03 and 25;
  ``OrbitRendererBase.SplineOpacityUpdate``): near Kerbin the outer planets' orbits (long straight lines across the
  view) go, from the whole system the moons' orbits go. Lines behind a body are hidden by it (a ray-sphere test per
  point), and so are points inside it (deeper than 10 % of its radius, or under the surface on its far side).
* **Icons behind a body** (vessels, Ap/Pe, impact, encounter, closest approach, nodes, body dots and names) are
  drawn at half opacity, not hidden: KSP's ``MapNode.NodeUpdate`` raycasts each icon against the scaled planets
  and fades it to ``GameSettings.MAPNODE_BEHINDBODY_OPACITY`` (0.5). On the pad KSP's map framing often looks at
  the vessel through Kerbin (the live camera after pressing M did too): MAP VIEW used to draw no vessel at all
  (user, 2026-12-04). Points deeper than 10 % inside a body stay hidden. The overlay line (FOLLOW GAME / FREE
  CAMERA) has a dark backing and its box is reserved before any label is placed.
* **The active vessel's patched conics** in the colours KSP's renderer uses: the current patch whole when it is
  closed, the next patches up to their end or the sphere of influence, the flight plan after the maneuver nodes
  dashed where KSP uses its dotted material. A patch whose periapsis is under the surface ends where it meets the
  surface going down (``surface_crossing``), as KSP's line disappears into the planet: a sub-orbital hop is an
  arc from the vessel over its apoapsis to an ``IMPACT`` ring (and the event's countdown), its periapsis not
  shown. Landed, splashed or on the pad there is no orbit line (KSP draws none), only the vessel on the surface.
  Patches are placed as KSP's ``PatchRendering`` does with its default ``CONIC_PATCH_DRAW_MODE = 3`` (RELATIVE,
  read from ``UpdatePR`` / ``GetScaledSpacePointFromTA``): a patch around the vessel's body, one of its ancestors,
  the camera focus's body (a focused body itself, a focused vessel's body) or a body holding it is drawn around
  that body's current position (focused on Minmus, the Minmus flyby hyperbola and its ``Pe`` sit around Minmus:
  user, 2026-12-04, the Pi drew it far away at the ghost); a patch that ends the plan is fixed where its body is at
  the patch start; any other patch is drawn point by point where it really runs relative to its body's parent
  (``point + B(ut) - parent(ut) + parent(now)``), with the encountered body's ghost ring and name where KSP puts
  it: at the flyby's periapsis (``PatchRendering`` ``UTcb = UTpe``, ``MapPatch::ghost_ut``), where the path bends
  round it, not at the sphere-of-influence entry (user, 2026-12-18: on a Mun transfer the ghost sat thousands of
  km from the flyby and its ``Pe``). Patches are never hidden by the zoom fade of other orbits.
* **Markers**: ``Ap`` / ``Pe`` pins on every patch that reaches them, with altitude and countdown (an impact
  periapsis in red); ``AN`` / ``DN`` of the current patch against the target's plane with the relative
  inclination; closest approach on each patch (an orange chevron on the vessel's path, a magenta one on the
  target's, separation and countdown); maneuver nodes on their patch with delta-v and countdown; SOI
  ``ENCOUNTER <BODY>``, ``ESCAPE`` and ``IMPACT`` rings where patches end; the vessels by type (``vessel_glyph``)
  as KSP's map filter shows them, the target and the active vessel on top and named. A pin the active vessel's
  icon would cover (the vessel at periapsis) rises above it on a stalk, clear of the pins already drawn, and a
  later pin rises above a lifted one; marker labels keep off a focused disc smaller than 30 % of the view where
  they can, and a cluster pin's leader line stops at every pin it passes (visual QA 2026-12-06). Label positions
  (``labelplace.hpp``): right, left, above, below, then the four corners, then the same twice farther out; with
  nothing free, the position inside the view that covers the least.
* **Camera** (``MapControl``): FOLLOW GAME mirrors KSP's map camera (``KSPHMIFlight.MapCamera`` every sample: its
  focus, eye, forward, up and field of view), moved with its focus and smoothed between samples (0.12 s), so the Pi
  shows the view the player sees. When the game is in its flight view it shows what KSP's map view would show if
  opened now, ``FOLLOW GAME (GAME IN FLIGHT VIEW: MAP FRAMING)`` and GAME VIEW ``FLIGHT: MAP FRAMING``: the plugin
  (0.19.16.0, ``framing=map``) sends the pose the map opens with (the heading, pitch, distance and focus KSP saved
  when the map was left; 200 scaled units, 1,200 km, after a launch); with an older plugin, which sends the
  flight camera there (79 m behind the rocket on the pad, black space), the HMI uses KSP's map distance
  (``distance`` x 6000 m, ``MapControl::STOCK_SCALED_SPACE``) and pitch from above the vessel's longitude.
  Since 0.19.38.0 (user, 2026-12-05: approaching the Mun the Pi showed the Mun as a speck under the vessel's markers)
  the flight-view framing keeps the plugin's direction but takes its distance from the active vessel's body and orbit
  (``map_fit_distance``), so that body fills the view; in the game's map view FOLLOW GAME stays exact. Cluster pins
  leave the focused body's centre clear (``pin_clear_of_disc``), markers over a small focused disc are drawn at
  55 %, and a body without any colour map yet is drawn in its game colour lifted to stay visible on the black sky
  (``visible_body_color``). FREE orbits the focus (VESSEL, its BODY or the TARGET: FOCUS / Ctrl+7 / numpad 7)
  from 35 degrees above the equator at a distance that fits its orbit: drag (mouse or finger; half the view's
  height turns 90 degrees), wheel or pinch (``SDL_MULTIGESTURE``) to zoom, ZOOM IN / ZOOM OUT, RESET VIEW.
  Dragging or zooming in FOLLOW GAME takes over from the game's view; FOLLOW GAME (Ctrl+6 / numpad 6) goes back.
  The camera survives screen rebuilds and skin changes. ``--map-camera free,YAW,PITCH,KM,FOCUS`` starts FREE
  (screenshots); the Pi has no keyboard, so its keys are the numpad remote and touch or a USB mouse.
* **MAP CAMERA** column: mode, focus, distance, pitch and heading, whether the game is in its map; the source
  (``KSP MAP (PLUGIN)`` or ``kRPC ONLY`` with why), patches and planned patches, vessels shown by KSP's map
  filter of all reported (not only those inside the view), the target and the next events (node, closest
  approach, encounter, escape, impact) soonest first.

**Data.** While the scene is shown the telemetry thread asks ``KSPHMIFlight.MapView`` twice a second and
``KSPHMIFlight.MapCamera`` every sample (``Source::set_map``, ``MapPoller``; the Redux source passes the scene to
its kRPC fallback). A report whose text did not change keeps its arrival time. The HMI propagates every conic
itself between reports (``MapOrbit``: mean anomaly ``mna + n (t - epoch)``, Kepler's equation for ellipses and
hyperbolas, the plane from ``p`` / ``q``), at game time ``report UT + (now - arrival) x warp`` (paused: frozen),
so motion stays smooth at the frame rate. A server error (an older plugin) keeps the last report, says why
(``map view unavailable: ...``, once per reason) and retries after 10 s. **Older plugin**: the scene draws
``map_from_snapshot`` instead, what kRPC gives: the current body, its moons, the vessel's orbit, the maneuver
node's orbit and the target (kRPC's left-handed body frame turned into the map's: y and z swapped), without KSP's
camera, colours or other vessels, and says ``kRPC ONLY: UPDATE KSPSerialIO.Hmi FOR KSP'S MAP DATA``.
Text format v1 (``MapViewFormat`` in the plugin, ``mapview.hpp`` here), one record per line, names
percent-encoded, ``-`` for none, unknown words and lines ignored::

   v=1 rev=7 ut=1000000 warp=1 paused=0 scene=flight sun=Kerbol filter=-1 build_ms=0.8
   colors patch=4dd2ff,ffa13a,... target=ff5ad7,...           MapView.PatchColors / TargetPatchColors
   camera focus=Kerbal%20X kind=vessel map=1 fov=60 distance=1500 hdg=-60 pitch=35 pivot=X,Y,Z eye=X,Y,Z
          fwd=X,Y,Z up=X,Y,Z                                   pivot from the Sun, eye from the pivot; map=0
                                                               framing=map: the pose the map opens with
   body name=Kerbin parent=Kerbol radius= mu= soi= atmo= color=RRGGBB spin=RAD/S north= lon0= lon90= u0= u90=
        [fade=LOW,HIGH] pos=X,Y,Z orbit=1 body=Kerbol sma= ecc= inc= lan= argpe= mna= epoch= p=X,Y,Z q=X,Y,Z
   vessel name= type=ship situation=orbiting body=Kerbin active=1 target=0 shown=1 orbit=1 fixed=0 color=
          [fade=LOW,HIGH] pos= [ORBIT]                         pos from its body; fixed: on the ground
   patch plan=0|1 i=N start=UT end=UT|- from=initial|maneuver|encounter|escape to=final|encounter|escape|
         maneuver|impact color= dashed=0|1 approach=UT|- ORBIT
   node i=0 ut=UT dv=PROGRADE,NORMAL,RADIAL
   target kind=vessel|body|other name=Kerbin%20Station

Every vector is in KSP's inertial frame (right-handed, z towards the north poles), metres or unit vectors;
``position(nu) = p (1 - e^2) / (1 + e cos nu) (cos nu p + sin nu q)``, hyperbolas with a negative ``sma``.
``hmi-cpp/tests/data/map_view_v1.txt`` is the shared fixture: a synthetic game computed once by
``tools/plugin-shipreport-tests/map_scenario.py`` (Kerbol, Kerbin, the Mun and Minmus on their stock orbits; the
vessel in a 100 km orbit with a prograde node ten minutes ahead, a transfer to the Mun, a 179 km flyby and the
orbit after it; a target station, debris, a Mun probe and a landed flag), written by the plugin's formatter
(``MapViewSample.cs`` + ``MapViewTests.cs``), parsed by the HMI (``map_view_v1_parses_the_shared_fixture``:
every propagated position meets the reported one, the flight plan is continuous, the encounter sits on the Mun's
sphere of influence), shown by ``--demo`` (``mapview_fixture.cpp`` embeds it; it moves on from its UT) and served
by kspsim with its camera (``KSPHMIFlight.MapView`` / ``MapCamera``, ``KrpcTest``).
``map_view_suborbital_v1.txt`` and ``map_view_pad_v1.txt`` come from a live report of the user's game
(2026-12-04, a rocket 1.3 km above the KSC pad on a sub-orbital arc; stock Sun, Kerbin and its moons kept,
Kerbin moved along its orbit so the Sun lights the pad, vessels renamed, the camera replaced by the map framing,
``framing=map``); the pad one is the same vessel landed as an older plugin reports it (its patch still listed,
the flight camera). ``ksphmi --demo --flight-scene map --map-report FILE`` shows any saved report (dump one with
the venv's krpc client: ``conn.ksphmi_flight.map_view()``).

**Cost** (PC, WSL x86-64, software renderer, ``ksphmi --bench 60 --offscreen --flight-scene map``): at 2520x1680
the transfer seen from 30,000 km 4.4 ms per frame, Kerbin filling the view from 1,400 km 6.6 ms (20 ms when its
sphere is rasterised every frame), 1920x1080 2.3 to 5 ms; INSTRUMENTS at 2520x1680 7.7 ms for comparison. A
sphere larger than 240 px is drawn once into a texture at screen size (the part inside the view) and copied 1:1
until the view, its turn or the light moved a visible step (``MapRenderer::SphereCache``: a view-sized target,
at most three, freed when the body is not drawn from it or the scene changes); textures for the colour maps are
made once per look. The scene redraws every tick (30 fps, as VESSEL 3D): until 2026-12-04 it redrew only when
50 ms had passed, which skipped every other 33 ms tick and held the Pi at 20 fps (1200 frames a minute, draw 3 ms,
present 3.4 ms) although a frame costs far less than a tick.

Needs the game (not yet tried): the frame check line in KSP.log, KSP's real patch colours and dotted plan,
the texture longitude mapping (``u0`` / ``u90``), FOLLOW GAME against KSP's camera (heading, pitch, field of
view, focus switching with Tab), the map framing against the view the map really opens with (``framing=map``:
same heading and distance as KSP's map right after pressing M) and the filter. KSP's KSC and launch-site markers
(``MapView.CreateKSCNode`` / ``CreateLaunchSiteNodes``) are not drawn yet. Ray-cast cost on the PC: 8 ms per redraw at
2520x1680 (140,000 rays, one per 4x4 pixels; the frame 10 ms with the smooth scaled copy), 7 ms at 1920x1080,
redrawn only when the eye moved about a pixel's worth at the surface or the view turned a pixel; Pi still to
measure (expect about four times that). Layout ``map_scene_layout``, hits ``map_scene_hit``. Tests:
``map_report_rejects_other_versions_and_keeps_unknown_words``, ``map_orbit_propagates_like_ksp_elements``,
``map_control_follows_the_game_and_takes_over_on_a_drag``, ``map_projector_projects_and_hides_behind_spheres``,
``map_scene_draws_the_encounter_patch_where_ksp_does``, ``map_scene_puts_the_mun_ghost_where_the_flyby_bends``
(render: the fixture's flight plan flown, 3 patches), ``map_view_ghost_of_a_mun_flyby_sits_at_its_periapsis``,
``map_from_snapshot_is_what_krpc_gives``, ``map_poller_reads_the_report_and_the_camera``,
``map_keys_and_numpad_counts``, ``map_follow_outside_the_game_map_uses_ksp_map_framing`` (core),
``map_scene_fits_every_screen_in_every_skin`` (render: every skin and size, FOLLOW GAME, the transfer and Kerbin
close up FREE, the kRPC fallback; ``KSPHMI_SHOTS=DIR`` writes ``SKIN_map_follow.png``, ``SKIN_map_transfer.png``,
``SKIN_map_kerbin.png`` and ``SKIN_map_krpc.png``) and ``map_scene_shows_the_planet_and_a_suborbital_arc_near_the_surface``
(render: the map framing on the pad fixtures, Kerbin ray-cast 60 km above the vessel filling the view's bottom,
the arc's IMPACT and no periapsis, no orbit line on the pad; ``SKIN_map_suborbital_follow.png``,
``SKIN_map_suborbital_close.png``, ``SKIN_map_pad_follow.png``).

**Launch sites, KSC and waypoints** (plugin 0.19.23.0; user, 2026-12-04: "the launch site icons are not drawn"): the
map report's ``site`` lines (``MapSite``: launch sites incl. Making History's and mods', the runway, KSC, contract
and custom waypoints) are drawn on their body's surface, turning with it, in every skin, where KSP shows them
(``shown``) and only while their body is at least 2.5u across (KSP fades waypoints with the camera's distance),
faded behind a body like every map icon. ksp1 uses the game's own icons; the other skins a drawn tower / strip /
roofed block, or a pin in the waypoint's colour. ``MapFrameInfo::sites`` counts them. Flags and landed vessels are
vessels of the report. Anomalies are not shown (KSP's map does not show them either).


.. _hmi-scansat:

SCANSAT scene
-------------

The tenth flight scene (user, 2026-12-11: "a Scansat Screen with all of its features to discover points of interest
in the map ... the map rendered in the HMI screen, similar to how Scan sat map is displayed in game"), after MAP VIEW
and before GLANCE; ``--flight-scene scansat``; ``src/scansatscene.cpp`` (layout, hits, paint) and
``src/scansatcontrol.cpp`` (what the keys change). It needs the SCANsat mod and plugin 0.19.41.0: the tab, its
ribbon key and its step in the scene order are there only while the report says SCANsat is installed
(``scansat_available``), so a game without SCANsat, KSP 2 and an older plugin never show it. With two displays it
is a main-screen scene and its keys are on the touch screen's MAIN SCREEN sheet.

**The map is SCANsat's own.** The plugin asks SCANsat to draw the map with its own ``SCANmap`` (the code path of its
cockpit-screen maps), reads the finished texture back in strips and sends it as a PNG (``KSPHMIFlight.ScansatMap`` /
``ScansatMapPart``), so colours, palettes, the grey of what no scanner has seen and the projections are the game's.
The HMI only scales it (letterboxed 2:1) and draws its overlays on top:

* **Map keys:** ALTIMETRY, SLOPE, BIOME, VISUAL; RECT, KAV-VII (Kavrayskiy VII), POLAR; the resource overlay (the first resource
  of the report, ``ORE`` in stock) and COLOUR / grey, as SCANsat's big map window offers.
* **Overlays**, the same in every skin: anomalies (``!`` identified, ``?`` only detected), waypoints (diamonds, the
  landing target as a crosshair), the vessel and its name, and TRACK: the vessel's past ground positions that the
  HMI itself recorded while in flight (up to 600 points, a new one every quarter degree, cleared on a body change;
  not a prediction). TRACK, SITES and WAYPOINTS switch each overlay.
* **Legend:** the altimetry palette from the report's legend with its height range, and the share of the body the
  shown type has scanned.

**Zoom inset.** A rect map of 5X to 80X (20X first, ZOOM - / ZOOM +) around the focus, drawn by SCANsat too, with a
scale bar and ``DRAWING %`` while SCANsat composes it. The focus is the selected point of interest, a point pressed
on the big map (MAP POINT), the arrow pad's pan, or VESSEL, which follows the vessel on a grid of a sixteenth of the
inset so it is redrawn only now and then. The line under it says what is locked on.

**POINTS OF INTEREST.** Anomalies, waypoints and the landing target of the body, nearest the vessel first, each with
its state (IDENTIFIED, DETECTED, WAYPOINT, TARGET), great-circle distance and bearing; < PREV and NEXT > step the
list (and wrap), a row selects one. **SELECTED SITE** shows what SCANsat knows of the focus
(``KSPHMIFlight.ScansatSite``): position, biome, elevation, slope, the resource's abundance and whether it is the
target, each only where it has been scanned. **SCANNERS** lists the vessel's SCANsat parts, their scan types and
their altitude band with the best altitude and the vessel's own; **COVERAGE** a bar per scan type.

**SET TARGET / CLEAR TARGET** sets SCANsat's landing target on the focus (or clears it when the focus is the target)
through ``KSPHMIFlight.ScansatAction``. It changes the game, so like the HMI's other control switches it is off by
default: only with ``<int name="HmiScansatTarget">1</int>`` in the plugin's config.xml (:doc:`plugin`) does SCANsat
change; otherwise the key answers ``SET TARGET IS OFF`` for a few seconds and nothing is touched.

**Polling** (``ScansatPoller``). In flight the report's revision is checked once a second while the scene shows and
every 5 s while it is hidden (to know whether to show the tab), and the report (coverage, scanners, points of
interest) is read only when it moves; maps and the site are asked only while the scene shows, a map again when its
request changes (body, type, projection, resource, colour, zoom focus) and every 30 s so new coverage appears. While SCANsat draws, the scene shows the last picture or ``DRAWING``. Report
format v1 is shared by the plugin (``ScansatFormat``), the HMI (``src/scansat.cpp``) and kspsim
(``tools/kspsim/scansat.py``) and tested by all three against ``tests/data/scansat_report_v1.txt`` (synthetic,
never game data); ``tools/verify.py`` checks the contract. kspsim draws its maps from made-up terrain;
``--no-scansat`` and ``--scansat-target-off`` show the hidden tab and the off answer.


.. _hmi-game-icons:

The game's own icons (KSP1 Stock skin)
--------------------------------------

User, 2026-12-04: "with the KSP1 Stock skin the HMI must use the same icons as the original game". With plugin
0.19.23.0 the ``ksp1`` skin (Ctrl+4) draws, instead of its drawn glyphs:

* **MAP VIEW**: KSP's map icons from its ``OrbitIcons`` sprite sheet (``MapNode.iconSprites``): the vessel types
  (ship, probe, station, base, lander, rover, plane, relay, EVA, flag, debris, asteroid / comet = space object,
  unknown, deployed science), Ap, Pe (with KSP's caption above), AN (caption right), DN (left), the maneuver node,
  SOI encounter and escape, impact, closest approach (own and target), small bodies, launch site, runway and KSC,
  and FinePrint's waypoint icons over their ``marker``. White icons are tinted as KSP tints them at runtime (the
  map's marker and orbit colours), faded behind bodies.
* **ORBIT** (panel and scene): Ap / Pe / AN / DN, the vessel and the closest approach marks.
* **NavBall**: KSP's ``navBall_vectors`` markers (prograde, retrograde, normal, anti-normal, radial out / in,
  target / anti-target, maneuver) and the ``NavBallCursor`` level indicator, in their own colours.

How it travels: the plugin copies the textures from the running game (``GameArt``, :doc:`plugin`) and
``KSPHMIBodies.GameArt`` describes them: ``v1 gameart``, ``atlas NAME W H HASH BYTES CELLW CELLH SOURCE`` and
``sprite KEY ATLAS X Y W H INDEX TINT SOURCE`` lines (keys ``map.vessel.TYPE``, ``map.ap`` ..., ``map.icon.N`` for
every KSP index, ``waypoint.ID``, ``navball.KIND``); ``GameArtPart(name, hash, offset)`` sends an atlas PNG 192 KiB
at a time. ``GameArtPoller`` (telemetry thread, flight) publishes the art cached on disk at once
(``~/.cache/ksphmi/gameart/gameart.txt`` and ``<atlas>-<hash>.png``, ``$KSPHMI_GAME_ART_CACHE``), asks for the
description every 30 s and downloads only atlases whose hash it does not hold: once per game install. ``GameArt``
decodes the atlases and marks an icon *coloured* when a tenth of its visible pixels are not grey (NavBall markers
keep their colours; grey icons take the HMI's tint); ``GameIcons`` (display thread) keeps one texture per atlas
(``gpu::``) and draws each icon as a textured quad in the Canvas batch. ``Display::game_icons()`` is non-null only for
ksp1 with art: every other skin, and ksp1 with an older plugin (no ``GameArt``: logged once, retried every 60 s) or
an icon missing from the art, keep the drawn icons. Journal: ``game art: N icons (C coloured) in A atlases from the
game|the disk cache``, ``game art: A atlases ready``.

Where the art goes: **only between the user's own machines.** It is read from the user's own KSP install while it
runs, kept in the mod's ``PluginData/GameArt`` there, sent over the LAN to the user's own Pi / Mac HMI and cached
there. Game-derived images are never committed: the repository holds only the synthetic atlas
``hmi-cpp/tests/data/game_art_v1.txt`` (drawn by ``tools/gameart/synthetic_atlas.py``, ``--png DIR`` to look at
it), which the plugin's format test, the HMI's parser and its render tests share. Screenshots with it:
``KSPHMI_GAME_ART=hmi-cpp/tests/data/game_art_v1.txt ksphmi --demo --skin ksp1 --flight-scene map|vessel|cameras|docking|contracts --screenshot F``,
or ``KSPHMI_SHOTS=DIR ksphmi_render_tests ksp1_draws_the_games_own_icons`` (``game_icons_SKIN_SCENE_before|after.png``).
Tests: ``game_art_fixture_parses_and_decodes_the_synthetic_atlases``,
``game_art_poller_downloads_once_then_reads_the_disk_cache``, ``map_report_reads_the_launch_sites_and_waypoints``
(core), ``ksp1_draws_the_games_own_icons_and_other_skins_keep_theirs`` (render).


.. _hmi-descent:

DESCENT view
------------

When the active vessel comes down (user, 2026-12-02: "a special view when the course is an impact or a landing"),
ORBIT, in the flight panel and in the full-screen ORBIT scene, shows the **DESCENT** view instead of the orbit. It
opens when the path meets the ground and the vessel falls (vertical speed below -1 m/s, so a launch on its way up
keeps the orbit), stays open through a hover (up to +15 m/s) and closes on the ground or when the path clears
the ground again (``descent()`` in ``descent.cpp``). Numpad 9 / Ctrl+9 (SYSTEM) still shows the system.

* **Profile**: altitude over ground distance from the point under the vessel to the impact, with the terrain
  under the path, the sea (bodies with an ocean), the atmosphere and its entry, the impact cross with its
  countdown (above the cross, raised, moved to the other side or under the path until the trajectory and the
  other labels keep clear of it), the suicide-burn diamond and MechJeb's landing (``MJ``) when its predictions run. The badge reads
  ``LANDING`` or ``SPLASHDOWN`` (``IMPACT`` when land or water is unknown) with the biome, and the radar altitude.
* **Ground map** (ORBIT scene only; user, 2026-12-04: "a real landing map", the profile above stays as it was): a
  shaded relief of the real terrain around the path from the plugin's terrain tiles (below): hillshade (light from
  the north-west, relief exaggerated 1.5-6x by the heights in view), the ground's own colours as the game paints
  them (else a hypsometric tint: lowland green to snow on bodies with a sea, grey regolith elsewhere), the sea in
  blue by depth, contour lines (about eight across the heights in view), biome borders (dotted) and biome names.
  Over it: a faint graticule, the ground track from the profile's own samples (the real, curved track) with time
  ticks (5 s to 10 min, at most seven), the vessel labelled ``SHIP lat lon``, the impact cross with a callout
  (``IMPACT lat lon``, the site's name, height or sea depth, slope: green under 10 degrees, amber to 20, red
  ``STEEP`` above), MechJeb's site with drag joined to the vacuum impact by a dashed line, launch sites (the Space
  Center as ``KSC``) and contract waypoints in view, a north arrow, a scale bar in km and, bottom left, the
  heights in view and the contour step (``LOADING TERRAIN n%`` while tiles arrive). Labels take the first free
  place around their point (right, above, below, left, then the four corners, then all eight twice as far) clear
  of the track itself, the marks and each other, with a dark backing, in the skin's own face; biome names have
  the same backing (visual QA 2026-12-06: cream on light ground was unreadable). The window
  (``descent_window`` in ``terrain.cpp``) holds the path and MechJeb's site with a 35 % margin, at least 24 km
  across, equal distances across and up; it moves in 25 % steps of size and 1/40 of it in position, so the map
  texture (built at half the map's size, once per window, terrain revision, look and colour mode: no per-pixel
  work per frame) is rebuilt only now and then. Without tiles (a plugin older than 0.19.12.0, KSP 2) the ground
  comes from :ref:`the game's look <hmi-body-looks>` (``GROUND: GAME COLOUR MAP, NO RELIEF``) or stays plain.
* **Site**: on a splashdown the site reads ``WATER`` unless the biome is a wet one (Water, Shores, ...): KSP's
  biome map is coarse, so a coastal inlet 79 m deep on Kerbin (1.33 N 60.57 E, 2026-12-04) is still
  ``Grasslands``; the badge then says ``SPLASHDOWN`` with ``WATER, Grasslands biome`` and the site height ``SEA
  LEVEL (79 m deep)`` instead of a bare ``Grasslands`` and ``0 m`` (``descent_site_name``). Land or water comes from
  the terrain height, which is right; only the label was misleading.
* **Readouts**: in the panel, two lines (impact time and speed, burn time and height); in the ORBIT scene's data
  column a ``LANDING`` / ``SPLASHDOWN`` section: impact in, impact speed (and its downward part), site, impact
  latitude / longitude (``IMPACT AT``), site height (or sea level and depth), site slope, range, radar altitude, suicide burn (time and height above the ground), burn time and TWR, atmosphere
  entry, MechJeb's landing time or a ``DRAG not included`` warning on bodies with an atmosphere. NEXT EVENTS'
  ``SURFACE`` takes the terrain impact.

The suicide burn assumes full thrust straight against the fall, constant mass and no drag: it starts
``m v^2 / 2T`` above the ground (``v`` the impact speed without the burn), lasts ``v sqrt(1 - 1/TWR) / (T/m - g)``,
and with a TWR at or below 1 the view says ``CANNOT STOP``.

``KSPSerialIO.Hmi.dll`` (0.19.8.5) ``KSPHMIFlight.Descent`` builds the path on Unity's main thread, at most twice a
second: KSP's own orbit (``Orbit.getPositionAtUT``, current patch, up to the next periapsis), each point's ground
``CelestialBody.TerrainAltitude`` after the body has turned for that long (clamped to sea level on bodies with an
ocean), the first crossing refined by bisection; the impact speed over the ground from the Jacobi integral of the
rotating frame (exact without drag), its vertical part from the orbit; the biome from ``ScienceUtil``; the full
throttle thrust of the running engines here and now; and, when MechJeb's ``MechJebModuleLandingPredictions`` is
already running (its landing autopilot or Landing Guidance; the plugin never enables it), its landing time and site,
which include drag. The telemetry thread (``DescentPoller``) asks for it only while the vessel is off the ground
with a periapsis below 25 km. Text format version 1, invariant culture, one line::

   v1 none                                  nothing to show (path clears the ground, on the ground; error=... optional)
   v1 source=path in=141.2 lat=2.1 lon=47.47 ground=2332.5 water=0 ocean=0 biome=Midland%20Craters
      speed=470.8 down=121.6 radar=11580 elevation=1830 g=1.5871 mass=4200 thrust=60000 range=59800
      [mj_in=150.3 mj_lat=2.08 mj_lon=47.9] profile=0,13881,1830,2.1,30;...;59800,2332,2332,2.1,47.47

``in`` seconds to the impact; ``ground`` the impact site's height; ``speed`` / ``down`` m/s; ``radar`` the vessel's
height over the ground or sea; ``g`` at the site; ``mass`` kg; ``thrust`` N; ``range`` m; from 0.19.12.0 (older readers ignore them):
``slope`` degrees at a land site, ``depth`` m of sea at a splashdown, ``terrain`` the body's terrain signature
(8 hex digits: ``TerrainTile`` serves this body) and ``sites`` the landmarks, ``kind:lat:lon:name`` separated by
``;`` (kind ``ksc``, ``site`` or ``waypoint``, name percent-encoded, at most 24). ``profile`` holds 49
samples evenly in time from now to the impact: ground distance from the point under the vessel, altitude above sea
level, ground height, latitude, longitude. Without the service (an older DLL, KSP 2) the conic to sea level stands
in (``SEA LEVEL, NO DRAG``): inertial ground distance, no terrain, no map, the navball's thrust and mass.

**Terrain tiles** (``KSPHMIFlight.TerrainTile(body, level, x, y)``, KSPSerialIO.Hmi 0.19.12.0, text format v1;
plugin side in :doc:`plugin`, ``TerrainTiles``). The plugin samples the body's live PQS (stock, Kopernicus and
Parallax terrain alike): each cell's height and the colour the game paints that ground with, and its biome. Level
``L`` cuts the body into ``2^(L+1)`` columns from longitude -180 and ``2^L`` rows from the north pole, ``180 / 2^L``
degrees square, 64 x 64 cells each (cell centres), levels 0 to 11::

   v1 tile body=Mun level=9 x=700 y=255 size=64 sig=1a2b3c4d ocean=0 heights=B64 colors=B64 biomes=A,B biome=B64
   v1 pending                     queued or being sampled on Unity's main thread: ask again later
   v1 none [error=...]            no terrain (no PQS) or no such tile

``heights``: little-endian int16 metres (the sea bed below 0), rows north first; ``colors``: RGB bytes (all zero:
no colour); ``biome``: one byte per cell indexing ``biomes`` (255 none). ``TerrainPoller`` (telemetry thread,
every half second while the Descent report names a ``terrain`` signature) works out the map's window
(``descent_window``, aspect 3.2), wants the coarse tiles (two levels up: the window in one or two tiles) and then the
fine ones (``terrain_level``: a tile spans about half the window), nearest the centre first; it reads up to 8 a
poll from the Pi's disk cache (``$KSPHMI_TERRAIN_CACHE``, else ``$XDG_CACHE_HOME/ksphmi/terrain`` or
``~/.cache/ksphmi/terrain``, ``BODY-SIG/L_X_Y.txt``: each tile is fetched once per body and terrain) and asks the
plugin for up to 2 more. ``TerrainSet::at`` samples the finest level that covers a point, bilinear between cells.
A missing procedure (older plugin) is retried every 30 s, logged once (``terrain tiles unavailable (plain ground
map)``). The plugin spends at most 3 ms of a frame sampling and logs each tile's cost; a 64 x 64 tile is 4096
PQS evaluations (measure it in the game: ``terrain tile ... us per cell`` in KSP.log). A coarse global tile set
exported once per body is a follow-up.

Tests: ``descent_report_parses_and_rejects_none_or_malformed``, ``suicide_burn_stops_at_the_ground``,
``descent_view_opens_only_while_coming_down``, ``descent_poller_reads_the_plugin_and_falls_back_on_an_older_one``,
``descent_report_v1_fixture_has_the_map_words``, ``descent_site_name_says_water_when_the_biome_map_says_land``,
``terrain_tile_fixture_parses_as_the_plugin_wrote_it``, ``terrain_windows_levels_and_tiles``,
``terrain_set_samples_the_finest_tiles_it_has``, ``terrain_poller_fetches_caches_and_falls_back_on_an_older_plugin``,
``demo_descent_has_synthetic_terrain_under_its_map`` (core), ``descent_view_in_the_panel_and_the_orbit_scene_in_every_skin``
(render; ``KSPHMI_SHOTS=DIR`` writes ``SKIN_descent_scene.png``), the plugin tests (``TerrainTests.cs``) and
kspsim's ``test_descent_map_terrain_tiles``; fixtures ``descent_report_v1.txt`` and ``terrain_tile_v1.txt``
(synthetic). ``--demo-descent`` flies a lander towards the Mun's equator over synthetic cratered ground
(``demo_terrain_tile``: value-noise hills, craters with rims at three scales, three biomes; never game data).
kspsim serves ``TerrainTile`` with synthetic ground and ``Descent`` only when ``KrpcServer.descent_report`` is set
(``descent_fixture()``); otherwise it answers like an older plugin.


.. _hmi-eva:

Kerbal on EVA
-------------

When the active vessel is a kerbal on EVA (kRPC ``VesselType.eva``, ``Snapshot::eva()``; user, 2026-12-01: the
VESSEL panel "looked weird" and the NavBall "made no sense"), the flight screen of every skin shows only what a
kerbal has. What it cannot have is not drawn at all, never as a placeholder (``--``, ``N/A``, empty tables):

* **KERBAL** replaces VESSEL: a helmet badge, the kerbal's name, trait and experience level (five diamonds and
  ``LEVEL n``; ``Kerbal`` from ``CrewMember.Trait`` / ``Experience``, read once per session; 2, 8, 16, 32 and
  64 experience points reach levels 1 to 5). There is no side view and no FUEL / HEAT switch; ``KSPHMIFlight``'s
  vessel view is not polled for a kerbal (``Display::kerbal_card``, drawn by ``vessel_contents`` for every skin).
* **NavBall**: kRPC's vessel axes put a kerbal's nose at its head and its belly at its face, so a kerbal standing
  on the ground read pitch +90 and a heading that wandered with every step. ``KrpcSource`` re-bases the attitude
  on the face, head up (``kerbal_attitude``: a quarter turn about the vessel's right axis, then ``euler``), so a
  standing kerbal reads level and the heading is where it looks. SAS, RCS, throttle, the SAS mode row and the
  maneuver node readouts are left out (``Navigation::eva``); speed, the speed mode, G-force and the markers stay.
  Their streams are not opened: no SAS/RCS/throttle/node/mass/thrust reads, no maneuver orbit, no stage list.
* **Resources** are what the kerbal carries, by the game's own names (``Systems::native_resources``, read from
  ``Resources.Names`` again every 5 s because picking up a jetpack changes them): the jetpack's EVA Propellant, or
  ``No propellant carried`` (classic) without one. The four KSP 1 slots it never has are not shown.
* **Staging** is not drawn: NEXT EVENTS (KSP1/KSP2, Apollo, Steampunk) or the resources (classic) take its
  height. The art caches key on EVA, so the static art switches with the vessel.
* **On the ground** (``on_ground()``: landed, splashed or pre-launch, for a kerbal and for any vessel alike) the
  "orbit" is the ballistic arc of the planet's rotation, so the PE SURF / PE ATMO cautions, the classic periapsis
  note and the APOAPSIS / PERIAPSIS / ATMOSPHERE / SURFACE events are dropped. The orbit tiles and ORBIT still show
  the arc.

``--demo-eva`` (``demo_eva()``) shows Alan Kerman, a level 4 pilot walking on Duna with a part-used jetpack; the
render tests draw it in every skin and size (``eva_flight_screen_shows_the_kerbal_and_no_craft_controls_in_every_skin``)
and ``KSPHMI_SHOTS`` saves ``<skin>_eva.png``. A fake kRPC server checks the telemetry side (attitude re-base,
resources, nothing asked of a kerbal that it does not have). The re-based heading was checked against kRPC's
axis convention, not yet against a live kerbal in the game.


Facility and waiting screens
----------------------------

Outside flight the main screen (or the one display) follows the game's scene: the Space Center, each facility
(VAB, SPH, Tracking Station, Mission Control, Astronaut Complex, Research & Development, Administration), the
editor and the waiting screens. Each facility screen has the SPACE PROGRAM strip (date, funds, science, reputation,
contracts, vessels, kerbals in flight) on top, the building's own data from the fleet poll and a preparation
checklist (`Tracking Station screen`_ describes both); in the VAB / SPH the live ship report and its editor pages
replace them (`VAB ship report`_, `Editor mode screens`_). Flight data resumes automatically after launching or
switching to a vessel. With two displays the touch screen shows the matching touch panel (`Facility commands`_).

.. figure:: images/readme-waiting-ksp1.png
   :alt: LINK SEARCH on the touch panel and the main screen, without a cached planet
   :width: 70%

   Waiting for the game on two displays (KSP1 Stock skin, ``--dual --demo-waiting search``, a build with
   ``KSPHMI_HIDE_ADDRESSES``). No planet is drawn: the waiting screens show Kerbin only from the game's cached
   look, never a bundled stand-in.

**Scene context.** KSPSerialIO 0.19.3.15 adds a read-only UDP context responder on port 50002. The Pi sends ``KSPHMI/1`` once per
non-flight sample; the response is ``KSPHMI/1 <scene>``. Facility spawn/despawn events distinguish buildings
that all use KSP's Space Center scene. Deploy both the plugin and HMI to enable these views, and allow UDP
50002 from the Pi through the PC firewall. No serial port is used. A missing responder, unknown scene or
blocked port falls back to the generic waiting screen; flight telemetry still uses kRPC unchanged.
The simulator serves the same context protocol and offers all buildings in its scene selector. The same port carries
the touch screen's facility commands (`Facility commands`_).

**Waiting screens.** Waiting and generic no-vessel screens (LINK SEARCH, LINK LOST, NOT IN FLIGHT) draw a planet only from the game's
own look of Kerbin that an earlier game session left in the look cache (user, 2026-12-05: the built-in stock Kerbin
looked wrong next to the game with its graphics mods). ``src/waitglobe.cpp`` reads the newest ``Kerbin-HASH.png``,
``Kerbin%23normal-HASH.png`` and ``Kerbin%23clouds%3A*-HASH.png`` from ``~/.cache/ksphmi/looks`` (``$KSPHMI_LOOK_CACHE``;
each file checked against its hash, the directory rescanned when it changes, at most every 2 s) and draws it with
MAP VIEW's ray-cast sphere (``render_globe`` in ``mapscene.cpp``: normal-map light, ocean glint, terminator,
atmosphere glow, EVE cloud textures as untinted shells, the clouds' report not being cached), 2x supersampled and
cached as one texture per size. Apollo turns it into green CRT phosphor; Steampunk keeps the colours and bronze bezel.
With no cached look (fresh install) or the simulator as the source, no planet is drawn, never the stock illustration:
Classic centres a small scan ring, the headline, the hint and the wrapped connection details; Apollo / Steampunk drop
the dial and centre the annunciator and sentences in the TELEMETRY LINK frame; KSP1 / KSP2 put the scan ring, the hint
and the details in LINK SEARCH. The boot splash's flat "BOOT" disc is not Kerbin art and is unchanged.
Tests: ``waiting_screens_draw_the_planet_only_from_the_games_cached_look`` (synthetic look in a temp cache; render tests
point ``KSPHMI_LOOK_CACHE`` at an empty dir) and ``waiting_globe_is_map_views_sphere_with_clouds_and_a_terminator``.
Renders without the game: ``ksphmi --demo-waiting search|lost|noflight|sim --screenshot F.png`` (``--dual`` for the
portrait pair) with an empty ``XDG_CACHE_HOME``. With the planet, the animated reticle is explicitly labelled ``LINK SEARCH / ILLUSTRATION`` (Classic too since R-035: 2.2u in
LABEL #7A8CA4, its top 2u below the orbit ring) and does
not imply live orbital telemetry.

KSP1 / KSP2 on the main screen's portrait canvas (visual QA 2026-12-06, W-01 / W-04): ``waiting_portrait()`` puts
LINK SEARCH below the header's second row (12.4u, the flight panels' top) with their 1.4u margins, LINK STATUS and
CONNECTION below it; the planet's caption sits below the dial's bezel at 2.6u, clear of the crosshair (landscape
keeps it in the dial and breaks the vertical crosshair round it). The hint, detail, network and build lines are
lettered 1.25 times larger in portrait (2.6u for the foot lines). The header's second row frames only what it holds:
without slot C (KSP 1's odometer in flight, else the game clock) its frame shrinks to the status button. Tests:
``game_skin_waiting_*``, ``game_skin_header_second_row_frames_only_what_it_holds``.


VAB ship report
---------------

In the VAB the static cards are replaced by a live engineering report of the ship being built, when the game
serves one. It comes from ``KSPSerialIO.Hmi.dll`` (KSPSerialIO 0.19.4.0), a separate assembly that adds the kRPC
service ``KSPHMI`` (see :doc:`plugin`). The Pi uses its existing kRPC connection with no new network port; the Arduino optionally navigates editor modes.

.. uml:: diagrams/seq_vab_report.puml
   :caption: Editor events build and cache the report; the Pi polls the revision and fetches the text on change.

* ``KSPHMI.Revision() -> uint`` increases whenever the report's contents change. While the UDP context says
  ``vab``, the telemetry thread calls it about twice a second (``ShipReportPoller``) and calls
  ``KSPHMI.ShipReport() -> string`` only when it differs from the revision last fetched.
* ``KSPHMI.Press(string button)`` (0.19.5.1) is the keyboard's T / R in the VAB: ``"SAS"`` or ``"RCS"``, any
  other value is an ``ArgumentException``. An older ``KSPSerialIO.Hmi.dll`` lacks it: the key is logged as not
  applied and nothing else changes.
* The procedures exist only in the editor scene (kRPC ``GameScene.Editor``). A missing service (DLL not
  installed, no kRPC), another scene or a report that does not parse leaves ``Snapshot.ship`` empty: the static
  VAB cards stay, the session is not affected, and server errors are retried after 5 s. The log says
  ``ship report unavailable (static VAB cards): ...`` once per distinct reason and
  ``ship report: revision N, <name>, <situation>, K stages`` at INFO for every newly fetched revision (one line per
  revision, so a live session leaves a trace of each change). The SPH keeps its cards until phase 3.

Report text, format version 1 (``hmi-cpp/include/shipreport.hpp``; the shared fixture is
``hmi-cpp/tests/data/ship_report_v1.txt``):

.. code-block:: text

   v=1 rev=57 facility=vab name=Kerbal%20X sit=kerbin_asl
   mass=18.40 dry=6.10 cost=23400 funds=41200 parts=42 crew=1 seats=3 size=11.2,3.8 engines=5
   st=2,1720,1960,1.63,48,engines:3,clamps:1
   st=1,1890,2010,1.41,71,engines:1,decouplers:1
   st=0,1210,1340,0.62,52,engines:1,decouplers:1,chutes:1

* One ``key=value`` group per field, separated by single spaces; one line per group kind. Line 1: version,
  revision, facility, name, delta-v situation (``<body>_<asl|alt|vac>``). Line 2: wet and dry mass (t), cost,
  funds (absent outside career games), parts, crew and seats, height and width (m), engines.
* ``st=`` lines in firing order: stage number, delta-v in the situation of KSP's editor delta-v app, delta-v in
  vacuum (m/s), TWR in that situation, burn time (s), then ``kind:count`` for what the stage fires (engines,
  decouplers, chutes, clamps, fairings). A stage without thrust (TWR 0, and burn 0 without delta-v) gets no TWR or
  burn time: the tables show ``--``, not ``0.00`` / ``0s``. Until KSP finishes its first delta-v calculation the report has a single
  ``dv=pending`` line instead, and the screen says it is calculating.
* ``kasl=stage:dv,...`` (plugin 0.19.4.1 and later, optional): each stage's delta-v at Kerbin sea level, computed
  independently of the situation selected in KSP's delta-v app, so the mission delta-v below never depends on the
  body the player is looking at. Older plugins do not send it; a malformed ``kasl=`` rejects the report.
* Text values are percent-encoded UTF-8: every byte outside ``A-Z a-z 0-9 . _ ~ -`` becomes ``%XX``, so spaces,
  ``=``, ``,`` and ``%`` never appear raw (``Kerbal X`` is ``Kerbal%20X``). Numbers use ``.`` as the decimal
  separator; ``nan`` is an unknown value.
* The Pi rejects any ``v`` other than 1 and any malformed known field (the whole report: a half-read report
  could mislead), and ignores keys and line kinds it does not know (phase 3 adds ``bal=`` and ``sph=``).
* ``chk=key:level[:reason],...`` and ``lim=key:used/limit,...`` (plugin 0.19.40.0 and later, optional, right after
  line 2): the pre-launch checklist and the facility limits, see `Pre-launch checklist`_.

The screen (both skins): the delta-v total in the report's situation (also in the header), exactly as KSP's own
app adds the stages, so it can be compared with the game; the stage table (delta-v, vacuum delta-v, TWR, burn time,
what fires); the destinations; and the vehicle summary.

**Mission delta-v.** Summing every stage in one situation badly understates upper stages (the Kerbal X's stage 2
has 631 m/s at sea level and 2452 m/s in vacuum), so destinations, the target margin and the target tick use a
mission delta-v instead: stages in firing order count at Kerbin sea level while the sea-level delta-v already
counted is below ``[vab] atmosphere_dv`` (1200 m/s, the ascent through the lower atmosphere), and in vacuum after
that. For the stock Kerbal X: 257 + 304 + 372 + 2764 (sea level) + 2452 (vacuum) = 6149 m/s, against KSP's 4328 at
sea level. The sea-level figures come from the ``kasl=`` line, whatever body the app shows; with an older plugin
(no ``kasl=``) the app's situation values stand in, which is exact on Kerbin sea level, and the screen says
``NO KERBIN ASL DATA``. Both skins label the basis (``MISSION ΔV 6149 · ASCENT KERBIN ASL, UPPER STAGES VAC``);
apollo shows it as the MISSION ΔV readout beside TOTAL ΔV and paints the stage-stack bands as each stage's share
of it, classic as a line beside the vacuum total and above the destinations.

**Target.** It follows KSP's delta-v app: on Kerbin it is the configured ``[vab] target``; on another body it is
that body's ``<body>_landing`` for sea level or altitude and ``<body>_orbit`` for vacuum, else the other one of that
body, else the configured target. The screen says why (``TARGET DUNA ORBIT · FROM KSP ΔV APP`` or
``· FROM CONFIG``). Reachable destinations are green, the others red, the target outlined.

**Empty craft and calculating.** KSP never computes delta-v for a ship without parts (the editor after New), so
``parts=0`` with ``dv=pending`` shows ``EMPTY CRAFT · add parts to see the delta-v report`` instead of a
calculating state that would never end. While KSP computes a real ship, a framed amber ``CALCULATING ΔV`` plate
covers the stage table (and apollo lights its ΔV CALC lamp).

The apollo skin keeps its static art (four detailed stage rows, destination lamp housings, the target ring and the target
caption) in the cached panel texture, rebuilt only when the size, the ``[vab]`` settings or the chosen target
change.

TWR colours follow the ``[vab]`` thresholds. Only stages with delta-v are judged; the launch stage is the first one
in firing order with delta-v. Launch stage: red below ``launch_twr_min`` (1.0, it cannot leave the pad), amber below
``launch_twr_warn`` (1.2). Upper stages: amber below ``upper_twr_warn`` (0.8). Apollo shows them as red/amber
segment digits and, in the VAB header, as the LAUNCH TWR and UPPER TWR lamps. The flight annunciators (SAS, RCS,
PE ATMO, LOW FUEL, ...) are not shown in the VAB: only UPLINK / NO DATA / NO LINK, the two TWR lamps and the five
checklist lamps of phase 2 (see "Pre-launch checklist" below).

Reachability never rests on colour alone (R-005): in every skin a destination out of reach ends its legend with
the shortfall (``DUNA ORBIT 5090  -20``, ``reach_mark()`` in ``shipreport.hpp``), and a reachable one with a check
mark drawn as two convex quads (``Canvas::check_mark``), both beside the approved green / red. MISSION delta-v and
TARGET are requirements, drawn in the normal value colour; only MARGIN turns red or green (R-038).

Destinations and the highlighted target are settings (``[vab]`` in ``config.toml``; ``config.local.toml`` may add
destinations or change their delta-v):

.. code-block:: toml

   [vab]
   target = "mun_landing"      # while the app shows Kerbin
   launch_twr_min = 1.0        # launch stage red below
   launch_twr_warn = 1.2       # launch stage amber below
   upper_twr_warn = 0.8        # upper stages amber below
   atmosphere_dv = 1200        # mission delta-v: sea-level ascent before stages count in vacuum

   [vab.destinations]          # m/s from the Kerbin launch pad, at most 12
   kerbin_orbit = 3400
   minmus_orbit = 4490
   mun_orbit = 4570
   minmus_landing = 4670
   ike_orbit = 4940
   duna_orbit = 5090
   mun_landing = 5150
   ike_landing = 5330
   eve_orbit = 5850
   dres_orbit = 6260
   duna_landing = 6540
   dres_landing = 6690

Names use ``a-z``, ``0-9`` and ``_`` (shown upper case, ``_`` as a space); values must be between 0 and 100000, as
must ``atmosphere_dv`` (0 counts every stage in vacuum). A target that is not a destination is a configuration
error naming the key and the file, as is a TWR threshold that is not a number between 0 and 100 or a
``launch_twr_min`` above ``launch_twr_warn``.

The shipped values are cumulative from the pad, from the widely used community delta-v map of the Kerbol system
(KSP 1.x, by u/Kowgan and contributors), **without aerobraking**: low Kerbin orbit 3400; Mun transfer 860, low orbit
310, landing 580; Minmus transfer 930, low orbit 160, landing 180; Kerbin escape 950, then Duna transfer 130,
capture 250, low orbit 360, landing 1450 (Ike from the Duna capture: 30, low orbit 180, landing 390); Eve transfer
90, capture 80, low orbit 1330; Dres transfer 610, low orbit 1300, landing 430. Aerobraking at Duna or Eve saves most
of their capture and landing figures. Each body other than Kerbin has an orbit and a landing entry (Eve only its
orbit: landing there means aerobraking), so the app-driven target always finds one. The earlier table's
``mun_flyby = 4310`` did not match the map (3400 + 860 = 4260); the flybys and keostationary were dropped to stay
within the twelve destinations both skins lay out.

Without the game: ``./ci sim --scene vab --ship kerbal_x`` (or ``pending``, ``heavy``, ``empty``, ``none``) serves sample ships
(:doc:`simulator`). Review screenshots of both skins: ``KSPHMI_SHOTS=DIR ./ci test_hmi`` writes
``classic_vab*.png`` and ``apollo_vab*.png`` from the shared sample and from the live stock Kerbal X reports in
``hmi-cpp/tests/data/ship_report_kerbal_x*.txt`` (app on Kerbin sea level and on Duna vacuum; the latter with the
values KSP's app showed), plus the empty-craft and calculating states.


Change readout
--------------

After each edit in the VAB, the main screen says for ten seconds what that edit did to the ship: **LAST EDIT
MISSION DELTA-V +212 m/s, LAUNCH TWR 1.95 TO 1.88, MASS +1.20 t, PARTS +3**. It is worked out on the Pi alone from
two ship reports (no plugin change, no new kRPC call) and shown in every skin and on the terminal HMI.

* **What is compared.** ``ShipChangeTracker`` (``hmi-cpp/include/shipreport.hpp``) keeps the last settled report
  (not ``dv=pending``). The next settled report of a new revision is compared with it, so an edit is measured
  across KSP's recalculation. ``Source::publish`` runs it for every source (kRPC, KSP2 Redux, demo, simulator) and
  puts the result in ``Snapshot::ship_change``.
* **The figures.** ``change_items`` gives, in this order and only when they moved at the precision the screens
  show: the mission delta-v (``[vab] atmosphere_dv`` as for the destinations, whole m/s), the launch stage's TWR
  (two decimals, "1.95 TO 1.88"), the wet mass (two decimals, t) and the part count. A figure that did not move
  is left out; when none moved, nothing is shown.
* **Colours.** Mission delta-v up is green, down amber. The launch TWR is green or amber when its ``[vab]`` level
  moves (OK, amber, red; no TWR counts as red), red when it moves into the red range, and plain when the level
  stays. Mass and parts are plain: the edit, not the readout, decides whether they are good.
* **When it goes.** Ten seconds after the report it describes (``SHIP_CHANGE_SECONDS``). A new ``dv=pending``
  report hides it at once (the next edit is under way). Another craft (name), another facility or another
  situation of KSP's delta-v app, an empty craft (New) or leaving the editor start again without a readout: there
  is nothing comparable. A new revision whose figures did not move (crew, action groups, another editor page)
  keeps it as it is.
* **Where.** In a free part of each skin's header, drawn over the skin after every frame
  (``Display::ship_change_readout``), in the skin's face and colours:

  - Classic: the subtitle row, right of VEHICLE ASSEMBLY / CONSTRUCTION.
  - Apollo: a dark window between the name plate and the lamp grid, on up to three lines.
  - Steampunk: the band under the header plates (landscape), or the lamp band between its two pairs of lamps
    (main screen of two displays).
  - KSP1, KSP2, terminal, 8-bit and 16-bit: on the main screen of two displays, the header's second row between
    the game clock and the status button; on one landscape screen the header has a single row, so for its ten
    seconds the readout covers slot B (VAB / CONSTRUCTION) and the clock.

  Where the room is short it uses shorter labels (EDIT, DELTA-V, TWR) and then drops figures from the end (parts
  first): the mission delta-v is always shown. The touch screen of two displays keeps its own editor panel, and
  the SIMULATOR badge keeps its place (the readout takes the wider side of it).
* **Terminal HMI.** ``ksptui``'s SHIP screen has a ``LAST EDIT`` line under the situation, with the same figures.

Review screenshots of every skin, landscape and portrait: ``KSPHMI_SHOTS=DIR ./ci test_hmi`` writes
``SKIN_vab_change_landscape.png`` and ``SKIN_vab_change_portrait.png`` (the Kerbal X after a bigger upper tank).

Pre-launch checklist
--------------------

VAB phase 2 (decided by the user 2026-12-12: the checklist goes on both screens). Before launch the Pi says what
KSP's own Engineer's Report would flag, and how close the ship is to the limits of the building and the pad.

* **The plugin's checks** (``EditorChecks``, KSPSerialIO.Hmi 0.19.40.0). It runs KSP's Engineer's Report tests
  (``PreFlightTests``) on the main thread, on every ship event and at most every two seconds otherwise, keeps only
  those the editor facility runs (VAB or SPH), and groups them into seven checks, written in this order:

  ======== ========================================================= ===================================
  Check    KSP tests                                                 Reasons
  ======== ========================================================= ===================================
  control  NoControlSources                                          ``no_control``
  crew     MissingCrew                                               ``no_crew``
  power    ElectricConsumerAndNoCharge, BatteryAndNoCharge,          ``no_charge``, ``no_generator``,
           ChargeAndNoBattery                                        ``no_battery``
  chute    ParachutePresent, ParachuteOnEngineStage,                 ``no_chute``, ``chute_engine_stage``,
           ParachuteOnFirstStage                                     ``chute_first_stage``
  antenna  AntennaPresent, RequiredIScienceDataTransmitter            ``no_antenna``
  staging  DecouplerFacing, DecouplersBeforeClamps,                  ``decoupler_facing``,
           EnginesJettisonedBeforeUse                                ``decoupler_before_clamps``,
                                                                     ``engine_dropped``
  fuel     ResourceContainersReachable, ResourceConsumersReachable   ``unreachable``
  ======== ========================================================= ===================================

  A failing test's level follows KSP's severity: CRITICAL is ``bad``, WARNING and NOTICE are ``warn`` (so a crewed
  ship without a parachute is a warning, as in the game). A check keeps its worst test and that test's reason. The
  fuel tests read KSP's static flow graph, rebuilt from the same ship before they run. If KSP throws, the plugin
  logs it once and sends no ``chk=`` line.
* **The limits.** ``lim=`` gives ``parts``, ``mass``, ``height``, ``width`` (``GameVariables`` at the editor
  building's and the launch site's upgrade level, as the Engineer's Report reads them) and ``cost`` against the
  funds; ``-1`` means no limit (a fully upgraded building). Sandbox games send no ``lim=`` line.
* **On the Pi** (``preflight_checklist``, ``hmi-cpp/include/shipreport.hpp``). The seven checks, then two judged on
  the Pi from the stage table with the ``[vab]`` TWR thresholds (``launch_twr``, ``upper_twr``), then ``limits``,
  which fails on the first figure over its limit (parts, mass, height, width, cost). ``checklist_summary`` gives
  "ALL CLEAR", "2 WARNINGS  1 FAIL" or "CHECKING"; ``checklist_problems`` lists what fails, then what warns.
  ``limit_suffix`` puts the limit beside each vehicle figure ("PARTS 42 / 255", "MASS 18.4 t / 140.0 t").
* **Where** (user, 2026-12-12: "both, as in the mockup"). The main screen of every skin gets a PRE-LAUNCH CHECKS
  group with one chip per check (a lamp bar, the check's name and OK, the reason, or FAIL / WARN in the level's
  colour) and the summary; it takes the slack at the foot of the stage table (classic and apollo: one row of chips
  in portrait, two in landscape; KSP1, KSP2, terminal, 8-bit and 16-bit: a group above DESTINATIONS in portrait, at
  the foot of the left column in landscape). The limits sit beside the vehicle figures (MASS, PARTS, COST, HEIGHT /
  WIDTH as the skin shows them) and the figure turns red when it is over. The touch screen's editor panel has a
  PRE-LAUNCH CHECKS group right above LAUNCH!: the summary in its title row, then only what fails or warns, failures
  first, with the reason ("+N MORE ON THE MAIN SCREEN" past three lines); the contracts list keeps three a page.
  Apollo lights its five spare header lamps (NO CONTROL, NO POWER, NO CHUTE, STAGING, LIMITS: amber for a warning,
  red for a failure, dark while the check passes or is not known); steampunk puts them in its caution jewel, a
  failure before a warning. The terminal HMI's SHIP screen has a ``CHECKS`` line and one line per problem, and the
  limits beside MASS, COST, PARTS, HEIGHT and WIDTH. An older plugin sends neither line: the screens stay as they
  were and the touch panel says the checks need KSPSerialIO 0.19.40.0 or later.
* **Simulator.** ``kspsim --scene vab --ship checked`` is the Kerbal X with one warning (no generator) and one
  failure (a decoupler facing the wrong way); ``--ship grounded`` fails or warns on every check and is over every
  limit of a level-1 VAB. ``hmi-cpp/tests/data/ship_report_checklist.txt`` is the shared fixture: the plugin's
  format test writes it, the Pi's parser reads it and kspsim's ``checked`` sample matches it.


Editor mode screens
-------------------

The approved Apollo and Classic skins retain their existing colours, lettering, frames, annunciators and
readouts. The design mockups approved on 2026-11-15 describe information and navigation, not a replacement skin.
KSPSerialIO 0.19.5.0 adds four VAB screens:

* **Construction:** the existing delta-v report, with component titles and quantities below each stage's
  metrics (engines, decouplers, parachutes, clamps and fairings). KSP's staging list remains authoritative;
  unstaged parts are excluded, and stages without delta-v, including parachutes, remain visible.
* **Action groups:** stock Stage, Gear, Lights, Brakes, Abort, SAS and RCS, and custom groups 1-10, with assigned
  action counts and the panel control that drives them in flight. The detail panel follows the group selected
  in KSP and lists its part/module actions. Only SAS and RCS currently have enabled physical inputs; the stage
  and custom-group-1 pins remain disabled. The display does not execute these actions in the editor.
* **Crew:** each current-ship part and seat, assigned kerbal, stock role and experience level, or an empty seat;
  assigned/free totals and the role counts. Seat indices come from the manifest, not a compact crew list.
* **Cargo:** stored part stacks, quantity, slot and owning inventory, mass and packed volume, plus each stock
  inventory's used mass/volume, capacities and slots. Inventory totals are KSP's own cached totals; item mass
  comes from its stored snapshot. Unknown data, an unlimited capacity and an empty inventory are distinct.

The Pi follows ``onEditorScreenChange``. The Arduino **SAS** button requests the next stock editor panel and
**RCS** the previous one, cyclically: Construction, Action groups, Crew, Cargo. Requests run on Unity's thread,
are queued across UI transitions, and only the stock screen-change event acknowledges them. A rejected request
times out after two seconds without changing the reported mode. Selecting a panel directly in KSP is always
authoritative. Lists rotate every eight seconds with a page indicator; construction stage rows also rotate,
and long component lists rotate within their stage. No extra panel input is needed to reach overflow rows.

``EditorSerialLink`` owns the existing serial transport in the editor, starts discovery on the supervisor
thread, and sends a neutral VesselData heartbeat at 5 Hz. Receive-time SAS/RCS edges go to ``EditorNavigation``;
STAGE, analog axes and action-group levels do not control the editor. Presses older than one second are dropped.
Leaving the editor closes the port; scene initialization clears axes, control levels, publication flags and
pending presses before flight can consume them. The firmware and serial packet layouts do not change.
**KSP now owns the serial port in the editor as well as in flight: close KSP before external board probes.**

The existing ``KSPHMI.Revision`` / ``ShipReport`` procedures carry optional format-v1 lines (old readers ignore
them; a new reader defaults to Construction for old reports):

.. code-block:: text

   editor=actions,custom1
   ac=custom1,Communotron%2016,Toggle%20antenna
   seat=1,Mk1-3%20Pod,0,Valentina%20Kerman,Pilot,1
   seat=1,Mk1-3%20Pod,1,,,0
   inv=1%3A0,Mk1-3%20Pod,3,0.022000,0.050000,84.000,120.000
   cargo=1%3A0,0,Repair%20kit,2,0.010000,20.000
   sp=2,engines,LV-T30%20Reliant,3

``editor`` contains mode and selected-group code. ``ac`` contains group, part title and action caption.
``seat`` contains part id, part title, zero-based seat, name (empty for free), role and level. ``inv`` contains
part-id/module-index key, title, slot count, used mass, mass capacity, used volume and volume capacity.
``cargo`` contains inventory key, zero-based slot, title, quantity, stack mass and stack volume. ``sp`` contains
stage number, event kind, part title and quantity. Mass is in tonnes, volume in litres; ``nan`` is unknown and
capacity ``-1`` means unlimited. The parser rejects malformed known fields and dangling inventory/stage links.
Crew, action and inventory lines remain available while delta-v is pending. They are collected at 2 Hz because
not every editor dialog sends ``onEditorShipModified``; the revision advances only when the text changes.

``hmi-cpp/tests/data/editor_report_v1.txt`` is shared by plugin formatting, Pi parsing and simulator tests.
``./ci sim --scene vab --editor-mode actions`` also exposes mode/group controls in its window. Its serial link
sends the same neutral heartbeat in the editor and routes SAS/RCS to mode changes without changing flight state.
``KSPHMI_SHOTS=DIR ./ci test_hmi`` writes ``classic_editor_*.png`` and ``apollo_editor_*.png`` from the real
renderers with simulator fixture data. The native Windows build (MSYS2) sees the variable directly; with the
WSL fallback set it inside WSL (the Windows wrapper does not forward arbitrary environment variables).


Tracking Station screen
-----------------------

In the Tracking Station (scene context ``tracking_station``) the HMI replaces the static cards with a live view
(user, 2026-12-02: the screen "felt empty"), drawn by ``paint_tracking_station`` (``src/tracking.cpp``) in every
skin through its ``CockpitPainter``:

* **SPACE PROGRAM** strip: game date, funds, science, reputation, active contracts, vessel count and kerbals in
  flight. A figure the save does not have (sandbox: no funds, reputation or contracts) is left out.
* **KERBOL SYSTEM** scope: Kerbol in the middle, each planet on its orbit at its real longitude (square-root
  distance scale, so Moho and Eeloo both fit) with the number of vessels at it or its moons. A radar sweep turns
  every 6 s and planets with vessels flash as it passes. The scope is a dark well in every skin; body names sit on a
  dark plate so rings and the sweep do not cross them.
* **FLEET** list: COMING DOWN first (periapsis inside the atmosphere or under the surface while still in flight,
  debris last), then one group per body in planet order, each planet followed by its moons, Kerbol's own vessels
  last; crewed vessels first in a group, debris and derelicts dimmed. Rows show KSP's map symbol for the vessel
  type, the crew, the situation and Ap x Pe. A list longer than the panel pages every 8 s (``fleet_pages``): a page
  never ends on a group heading, and a page that starts inside a group repeats its heading.

``FleetPoller`` (telemetry thread) reads it only from stock kRPC (``SpaceCenter``: ``Vessels``, each vessel's name,
type, situation, crew and orbit, the star's satellites and their positions, ``Funds`` / ``Science`` /
``Reputation`` / ``ContractManager``) every 5 s: about 8 calls per vessel. A vessel that vanishes mid-read is
skipped; a failed read keeps the last fleet, logged once. Without a fleet (KSP 2 Redux, a kRPC error) the skin's
static cards stay. ``--demo-tracking`` (``demo_tracking()``) shows a career fleet without the game; the render
test ``tracking_station_shows_the_fleet_in_every_skin`` draws it in every skin and size.

The other facility screens (not the VAB, which has its ship report) poll the same fleet (style review S-029): the
SPACE PROGRAM strip on top, the building's own data on the left half (``paint_facility_data``, tracking.cpp) and the
checklist on the right. Space Center: vessels in flight per body and those coming down; Mission Control: the active
contracts and their titles (``Contract.Title``, one call per contract); Astronaut Complex: kerbals in flight and the
crewed vessels; R&D: science; Administration: funds, reputation, science; SPH: aircraft in flight. Not sent outside
flight, so named in one dim line instead: contract deadlines and rewards (``KSPHMIFlight.Contracts`` is a
``GameScene.Flight`` service), the kerbal roster, the tech tree and active strategies (neither stock kRPC nor the
plugin reports them). Render test ``facility_screens_show_the_buildings_own_data_in_every_skin``.

This is the stock-kRPC base of the roadmap's Tracking Station phase 1 below: the ``FleetReport`` of the ``KSPHMI``
service (next events per vessel, CommNet, power and stranded-crew alerts, the selected vessel with its ORBIT
diagram) is still to come and would extend this screen.


Facility screens roadmap (history)
----------------------------------

Status (2026-12-05): VAB phase 1 and the editor-mode screens are done (`VAB ship report`_, `Editor mode screens`_);
the Tracking Station and the other facilities show the stock-kRPC fleet and program data (`Tracking Station
screen`_), and the touch screen opens the facilities and launches (`Facility commands`_). 2026-12-12: VAB phase 2,
the pre-launch checklist and limits (`Pre-launch checklist`_), is built on every screen; it needs KSPSerialIO
0.19.40.0 in the game. Not built: the SPH variant, the
``FleetReport`` /
``CrewReport`` services. The original plan follows for reference.

Three facility screens were designed and approved on 2026-11-15 (proposals with mockups of both skins, written
in Spanish: `VAB <https://claude.ai/artifact/5FMkLW25dQJmWzRf6r291g>`_, `Tracking Station
<https://claude.ai/artifact/8KnQXpYxJKR2x4R8dCPerd>`_, `Astronaut Complex
<https://claude.ai/artifact/BMZVd6PmfMXHEiUBtaFhsv>`_). All three extend the same kRPC service ``KSPHMI`` in
``KSPSerialIO.Hmi.dll``; each report carries a format version and a revision, and the Pi falls back to the static
cards when a procedure is missing. Implement them in this order, each merged before the next starts:

#. **VAB, phase 1** (this section above). Phase 2: live pre-launch checklist (control, power, parachute, antenna,
   decouplers, TWR) and facility limits (parts, mass, height, width vs. VAB/launch pad level; cost vs. funds),
   with the apollo lamps NO CONTROL / NO POWER / NO CHUTE / STAGING / LIMITS (see "Pre-launch checklist"). Phase 3: thrust offset and CoM shift full to dry,
   and the SPH variant (CoM vs. CoL).
#. **VAB screens per editor mode** (decided by the user 2026-11-15; mockups of both skins and the named staging
   component breakdown were approved; keep the real Apollo and Classic skin artwork). One Pi screen per KSP editor mode: *Construction* (the current delta-v report),
   *Action groups* (custom groups 1-10 and the stock groups Stage, Gear, Lights, Brakes, Abort, SAS, RCS with
   their actions, and which Arduino panel control drives each in flight), *Crew* (seats per part, assigned kerbals
   with role and level, free seats) and *Cargo* (inventories: stored parts, mass and volume against capacity).
   Navigation: the Pi follows the editor mode automatically (EditorLogic's editor screen), and the Arduino SAS and
   RCS buttons step to the next / previous screen while in the VAB. That needs the plugin to open the serial link
   in the editor too (``EditorSerialLink`` in 0.19.5.0), so it must be tested with the board. Order:
   after VAB phase 1 is merged, before Tracking Station phase 1.
#. **Tracking Station, phase 1**: ``FleetRevision``/``FleetReport`` (next events of every vessel by absolute UT:
   maneuver nodes with delta-v, Ap/Pe, SOI changes, stock alarms; fleet alerts: Pe in atmosphere or under the
   terrain, no CommNet link, low or empty EC, stranded crew; debris excluded) and
   ``SelectionRevision``/``SelectionReport`` (selected vessel with the ORBIT diagram). The Pi computes
   countdowns from the game clock, so the report does not change every second. Phase 2: selected body, transfer
   windows, fleet counts, delta-v left only when KSP has computed it. Thresholds, event count and transfer
   targets in ``config.toml``. To confirm in game: SOI patches of unloaded vessels and the selection event.
#. **Astronaut Complex, phase 1**: ``CrewRevision``/``CrewReport`` in the Space Center scene (roster with role,
   level, XP to next level and status or vessel; free crew by role; best available per role with a fixed table of
   what each stock level unlocks; capacity vs. complex level, next hire cost, applicants; lamps CREW LOST,
   CREW CAP, NO PILOT). Phase 2: kerbals close to the next level, XP pending recovery, suggested mission.


Settings
--------

``hmi-cpp/config.toml`` (installed to ``~/.local/share/ksphmi`` on the Pi) holds the defaults: kRPC ports and sample rate, ``fps``,
screen size (0 = the monitor's own), ``day_hours`` (6 for the KSP calendar, 24 for Earth time) and
``[input] hmi_shortcuts`` (default ``false``: the keyboard's Ctrl shortcuts are off, always off with two displays;
see :ref:`hmi-keyboard`).
``format.day_hours`` must be a finite positive integer within the C++ ``int`` range; zero, negative,
fractional and out-of-range values are rejected with the configuration filename before the display starts.
The binary finds it through
``KSPHMI_APP_DIR`` (the unit sets ``~/.local/share/ksphmi``), else next to or one level above itself, else
``<bin>/../share/ksphmi`` (the installed ``~/.local/bin/ksphmi``), so a build tree under ``build/hmi-cpp`` uses
the repo's file. On the Pi, ``~/dev/run/ksphmi/config.local.toml`` (``KSPHMI_LOCAL_CONFIG``) overrides any key
and is never touched by an install; ``~/dev/run/ksphmi/env`` holds
``KSPHMI_KRPC_ADDRESS``, which ``./ci deploy_hmi`` sets to the PC's mDNS name (``<hostname>.local``)
when the Pi resolves it to the address the SSH session comes from, so a DHCP change needs no
redeploy; otherwise to the PC's address as the Pi sees it, or to ``HMI_KRPC_ADDRESS`` if set. The HMI resolves
the name again at every reconnect (user, 2026-11-16: Mac, PC and Pi reach each other by name). Options (``ksphmi --help`` describes each): ``--address --config FILE --desktop --windowed --monitor auto|N --fps N
--skin NAME --no-audio --layer-cache auto|on|off --dual --dual-rotated``; off-screen and benchmark ``--size WxH
--screenshot FILE --seconds S --offscreen --bench N [--bench-anim]``; demo states (no game needed) ``--demo
--demo-eva --demo-descent --demo-tracking --demo-cameras N --demo-scene SCENE --demo-editor PAGE --demo-waiting W
--flight-scene X --mechjeb-page P --orbit-side --orbit-system --vessel-mode M --vessel-view 3d|wire --vessel-3d
--vessel-heat --vessel-depth --vessel-spin --map-camera ... --map-report FILE --touch-sheet controls|scenes``; and
``--splash [--splash-state S]`` for the boot splash. Two displays: ``[display] dual`` with ``[display.touch]`` /
``[display.main]`` (`Two displays`_). ``--bench N --bench-anim`` keeps one sample and turns only the attitude, so it times
NavBall-only frames (full frames when the cache is off).

**PC on Ethernet and Wi-Fi (prefer_mac).** A PC connected both ways announces its mDNS name with one address
at a time (2026-11-18: ``Alan-TR.local`` answered its Ethernet ``.17`` and Wi-Fi ``.29`` in turn, ``getent`` on
the Pi returns a single address), so re-resolving the name flipped the endpoint
(``Redux endpoint ... is .29 (was .17)`` and back). ``[krpc] prefer_mac = "aa:bb:cc:dd:ee:ff"`` (or
``KSPHMI_PREFER_MAC``; ``:`` or ``-`` separators, any case) names the PC's **Ethernet** MAC. Then, when the
configured address is a name, the HMI (``hmi-cpp/src/endpoint.cpp``) reads the Linux neighbour table
``/proc/net/arp`` after each resolution, skipping incomplete rows (flags ``0x0``, ``00:00:00:00:00:00``):

#. the address shown with that MAC on the same /24 as the name's answers wins (``(preferred MAC, was ...)``)
   and is remembered;
#. while the remembered Ethernet address is in use and still answers, it stays even when its row expired and
   mDNS points at Wi-Fi (``remembered preferred MAC``);
#. otherwise the address in use stays while it answers (the link worked recently, or the table holds a
   complete row for it) or while the name still returns it (``kept``): equivalent answers never flip it;
#. only when it neither answers nor is returned any more does the HMI move to the name's answer
   (``resolved``), e.g. Ethernet unplugged or a new LAN.

The kernel only learns a MAC after traffic to that address, so the HMI sends one empty UDP datagram (port 9,
discard) to every other answer, and the Ethernet address wins at the next resolution once mDNS has named it.
Without ``/proc/net/arp`` (macOS, Windows), with a numeric address or with ``prefer_mac`` unset the old rule
applies: the resolver's first answer. The rule covers the Redux source and kRPC (``kRPC endpoint NAME is IP
(...)``, also used for the UDP 50002 context requests); a discovered kRPC number gives way to the configured name
as soon as a connection to it fails, so a LAN change never keeps a stale number. The MAC is private to each
installation: never commit it. On the Pi put it in ``~/dev/run/ksphmi/config.local.toml``::

    [krpc]
    prefer_mac = "aa:bb:cc:dd:ee:ff"

and restart ``ksphmi.service`` (``systemctl --user restart ksphmi``). Not in ``~/dev/run/ksphmi/env``: every
``./ci deploy_hmi`` and ``./ci install_hmi`` rewrites that file with only ``KSPHMI_KRPC_ADDRESS``. ``KSPHMI_PREFER_MAC`` suits a Mac or
PC shell. The log line ``KSP 2 Redux UDP source at ...,
preferring the PC's Ethernet MAC`` confirms it. Reading the MAC: on the PC, PowerShell ``Get-NetAdapter``
(``MacAddress`` of the Ethernet adapter); or on the Pi ``ping -c1 <Ethernet IP>`` then ``ip neigh show``.

On macOS, the launcher opens full screen at the selected display native resolution, with Retina
rendering enabled. The Windows desktop and WSLg behavior below remains platform-specific.

**Logs of ./ci hmi.** On every platform (Mac, Windows, Linux/WSL) ``./ci hmi`` also writes the HMI's output to
``build/hmi-logs/ksphmi-DATE.log`` and ``build/hmi-logs/latest.log`` (the 20 newest are kept), so a session can be
read after the window closes (user, 2026-12-04: a STAGE press on the Mac could not be checked afterwards). The Pi
logs to its journal instead.

**Running the HMI on the game PC.** ``./ci hmi`` builds the HMI and starts it with ``--desktop``:
``[display] monitor`` (``auto`` by default, or a display index; ``--monitor``) picks the SDL display, and
``auto`` takes the last one when several are connected, so KSP1 or KSP2 keeps the primary monitor
(display 0). On Windows the HMI is built natively with MSYS2 UCRT64 (see "Building on this PC"): a
secondary monitor is filled with an ``SDL_WINDOW_FULLSCREEN_DESKTOP`` window (no video mode change; the
game keeps its own screen), a single monitor gets a plain window, and the game's kRPC server is
``127.0.0.1``. The log line ``display N of M (monitor ...), full-screen desktop`` shows the choice.

Without MSYS2, ``./ci hmi`` falls back to WSL and sets ``KSPHMI_WSLG=1``: there ``--desktop`` always
opens a plain window, because WSLg (2026-11-15, secondary monitor at 175% scale) showed nothing for
full-screen, borderless or maximized X11 windows. WSLg reports that monitor in physical pixels while
Windows places windows in logical units, so the window is anchored at the display origin and ``./ci hmi``
passes the monitor's logical work area minus the title bar (``HMI_TITLE_BAR``, 32) as ``--size``. A new
WSLg window may open behind the active Windows window: click its taskbar icon. WSL uses NAT networking
here, so ``127.0.0.1`` is WSL itself: without ``--address`` or ``--demo``, ``./ci hmi`` targets the Windows
host (the default route's gateway) and exports it as ``KSPHMI_REDUX_ADDRESS`` for the KSP2 Redux backend.
kRPC listens on ``0.0.0.0`` (50000/50001, context UDP 50002) and the Redux endpoint binds UDP 50003 on all
interfaces; Windows Firewall must allow inbound traffic from the WSL subnet. WSLg's multi-monitor support
is limited: the log line ``display N of M`` shows what SDL actually sees. On the Pi a single HDMI display
keeps index 0.

``steampunk`` (approved 2026-11-16) uses generated brass-and-iron artwork, nine-sliced
copper pipe frames, dark petrol enamel, convex-glass instrument faces, an ornate bronze
NavBall bezel, and bundled Cinzel headings / Crimson Pro figures (SIL Open Font License).
The revised reference concept is stored at ``docs/design/steampunk-v2/concept.png``;
it is artwork, not a capture of the running HMI. Ten circular instruments form two rows
of five, with telemetry-driven gold needles and exact numerical readouts underneath.
Each dial has a fixed labelled scale; an out-of-range needle stops at the scale end and
shows ``LIMIT`` without clamping the numerical readout. Missing/non-finite measurements
have no needle, and escaping orbits have no apoapsis/period needle. A compact header
uses amber jewel lamps and a priority warning indicator. Glass sight tubes show vessel
resource fractions, followed by a live altitude/speed history and read-only staging. History keeps up to 180 seconds of received telemetry and resets when
the vessel/body changes or UT goes backwards; before two samples it says it is collecting.
The shared right-column layout keeps ORBIT and VESSEL above the NavBall. Editor and facility
screens use the same artwork. Classic keeps its original appearance; Apollo has its own Flight Deck materials.
Select it with ``[display] skin = "steampunk"`` or ``--skin steampunk`` (Ctrl+3 with ``[input] hmi_shortcuts``).

Facility checklist cards use each skin's generated
panel material. Steampunk's changing caution legend is drawn only in the live pass,
with an unavailable-clock placeholder outside flight. Critical warnings remain red,
and VAB destination jewels retain green/red reachability and a circular selection ring.

Visual QA of the dual screens (2026-12-06, ``docs/design-reviews/visual-qa-dual-20261206.md``): a Steampunk bulb
lamp's legend starts 0.45u clear of the bulb's rim; when a legend would fall below 1.95u beside a full-size bulb, the
bulb shrinks first (down to 0.6 of its size). In the cockpit (``CockpitPainter::bulb_lamps``) each group of lamps
(SAS / RCS / WHEELS, the SYSTEMS switches, the chute states, the chute safety) is lettered at one size with one
bulb size, the four chute state lamps stand in one column across their block, and a SYSTEMS switch whose legend
would be lettered below 1.6u beside its bulb (the touch panel's narrow cells) carries the legend across the cell
and its bulb at the top-left corner of the lever. The DESCENT countdown chips and ``INERTIAL`` sit inside the ORBIT
well's top band (the pipe rail holds only the name plate); STAGING's column headers sit below its plate; the header
has no aluminium groove; the waiting screen centres its lamp and legend as one group. Apollo's waiting scope has no
square CRT glass, and on both the vertical hair stops above the 1.5u ``LINK SEARCH / ILLUSTRATION`` caption.
Tests: ``ksphmi_skins_qa_tests`` (``tests/test_skins_qa.cpp``).

``KSPHMI_SHOTS=DIR ./ci test_hmi`` now captures the three skins' waiting/no-vessel
screens, every facility, VAB report variants, editor modes and flight cautions. These
are fixture-driven renderer captures, not game sessions; review them together when
changing shared artwork rather than checking only the flight screen.

The source PNGs, runtime BMPs, typefaces, licenses and generation notes live under
``hmi-cpp/assets/`` and travel with ``config.toml`` during deployment. BMP loading uses
SDL2 itself (no new runtime image library). Static art is baked once per size/screen;
normal telemetry frames draw the live values and plots only. Font atlases are keyed by
family and size. See ``assets/steampunk/README.md`` for provenance and demo capture commands.

``[display] skin`` selects ``auto`` (shipped default), ``apollo``, ``steampunk``, ``classic``,
``ksp1``, ``ksp2``, ``terminal``, ``bit8`` or ``bit16`` (the last three are never picked by ``auto``). ``auto`` follows the game that answers (user, 2026-11-16): ``ksp1`` (KSP1 Stock) when
kRPC answers for KSP 1, ``ksp2`` (KSP2 Redux) when the Redux UDP endpoint answers, and ``ksp1`` before any game.
Each source marks its snapshots (``Snapshot::game``); a ``source = "auto"`` HMI switches with the game.

Terminal (retro) skin
^^^^^^^^^^^^^^^^^^^^^

``terminal`` (owner, 2026-12-06) is the first of three retro skins (``bit8`` and ``bit16`` are below):
a green phosphor console of lettering and stroked lines on black. Select it with ``[display] skin = "terminal"``,
``--skin terminal`` or Ctrl+Shift+1 (with ``[input] hmi_shortcuts``; Ctrl+Shift+2 is ``bit8``, Ctrl+Shift+3 is ``bit16``).
``RetroSkin`` (``include/retroskin.hpp``) holds the variant, its palette, typeface and materials; ``RetroPainter``
gives the shared compositions (COCKPIT, MECHJEB, ORBIT, MAP, VESSEL, DOCKING, CONTRACTS, GLANCE, CAMERAS, the touch
panel, popups) the same materials. Its screens use the KSP skins' geometry.

* **One hue** (decision D1). Six brightness steps and nothing else: background ``#010602``, FAINT ``#0E3A1A`` (unlit
  rims, grids; never text), DIM ``#259040`` (captions, frames, stale values), INK ``#40DC60`` (legends, lines), VALUE
  ``#96FFA0`` (live values) and HOT ``#DCFFD7`` (lit and selected items, cautions and warnings). A caution is HOT
  between double ``=`` rules with the outlined triangle, a warning adds the outlined square and a 1 Hz blink of the
  rules; planned (maneuver) items are dashed in VALUE. No amber, red, blue or violet anywhere, the touch chrome,
  popups, STALE tags and the SIMULATOR badge included.
* **Nothing is filled** except in the background colour. All lettering is in capitals.
* **A text console's own controls** (owner, 2026-12-06: the first version's levers, key mosaics, icon tiles and
  card frames were the other skins' widgets stroked in green). ``include/retro_terminal.hpp`` /
  ``src/retro_terminal.cpp`` hold them; all are lettering and strokes on the typeface's character grid:

  * frames are character borders, ``+--[ TITLE ]------+`` with ``|`` sides (strokes on the cell pitch, the title
    lettered); readout tiles are ``CAPTION ........`` over the value, numeric windows a dot leader up to the value;
  * a push button is ``[ STAGE ]``, lit or selected ``>[ STAGE ]<`` in HOT over a cursor rule; a choice is a radio
    item ``( ) HOLD`` / ``(*) PRO`` (``(-)`` when it cannot be used now; a row of narrow keys drops to ``HOLD`` /
    ``>PRO<``); a toggle is ``[X] SAS`` or, on COCKPIT, ``SAS ........ [ON ]`` / ``[OFF]`` / ``[N/A]`` (not
    fitted) / ``[ ? ]`` (unknown); an indicator is ``* LIVE`` / ``- OPEN``; action groups read ``AG01 [*]``;
  * guards (ABORT, CUT, LOAD, ARM) are a hatch-of-slashes rule over and under the word and ``[LOCKED]``, opening to
    ``[ARMED] > CONFIRM`` in HOT; they are lettered inside the control's Key box, so they never flicker;
  * bars are ``[####......]`` with stroked hashes; MechJeb's module list is a text menu (``-`` / ``*`` / ``>``
    markers, ``[RUNNING]`` / ``[FLYING]``); a finished contract reads ``[COMPLETED]`` / ``[FAILED]``;
  * VAB destinations are a listing: ``[OK] KERBIN ORBIT 3400`` in HOT when reached, ``[--] MUN ORBIT 4570 -1340``
    in DIM with the shortfall, ``[..]`` while computing, ``>`` and a cursor rule on the target;
  * the touch chrome is a console status line (``* LIVE | NO CAUTION | vessel``, a caution ``! PE ATMO !`` between
    double rules, a popup as ``> ... [ OK ]``), a function-key bar (``F1 PREV <<``, ``F2 MAIN SCREEN``, ``F3 NEXT
    >>``, ``F4`` / ``F5 TOUCH``; the shown one ``>COCKPIT<``) and text menus (``> 03  ORBIT ..... <``).

  Hit testing is unchanged: every control is drawn inside the rectangle the shared layout gives it
  (``cockpit_layout``, ``ControlStrip``, ``TouchSheet``, the status bar's slots). The other skins do not change:
  they keep the default of each hook (``CockpitPainter::cockpit``, ``module_row``, ``badge``, ``meter``;
  ``ChromeStyle::painter``, a ``ChromePainter``, null for them). The NavBall, ORBIT, MAP and VESSEL wire art is
  as before.
* **Enforced on the canvas.** While the skin is shown ``Display`` sets ``Canvas::retro``: every colour drawn through
  the canvas is mapped onto the ramp, fills become outlines, text is drawn in capitals and textures are refused
  unless the code says they are already in the ramp (``Canvas::RetroTextures``). So shared drawing code cannot break
  the rule; the render test ``terminal_skin_is_one_hue_on_every_scene_with_rain_and_flicker`` checks every scene on
  the landscape, main portrait and touch portrait canvases pixel by pixel.
* **Wire bodies.** The NavBall is a wire globe (the horizon brightest, a denser net on the ground half); ORBIT, MAP
  VIEW and the waiting screen draw wire globes even when the game's body art is cached. VESSEL shows the wireframe
  only, its colours reduced to the ramp by brightness; the textured 3D view is not offered. CAMERAS shows the feed
  as a one-bit ordered dither (4x4 Bayer) in INK on the background; the DESCENT ground map is green by brightness.
* **CRT effects** (decision D2; ``[display] crt_effects``, default ``true``). Scanlines and a vignette are one static
  texture per screen size, blended last over the frame (and over the NavBall square of a NavBall-only frame); glow
  is computed once when the static art is built (a half-resolution box blur added back); live lines get a wider
  FAINT stroke under them. Nothing is blurred per frame. ``false`` gives plain strokes.
* **Glyph flicker** (``[display] glyph_flicker``, default ``true``). A few times a second one to three letters of
  the cached art's captions, titles and static labels show a katakana glyph for 80 to 150 ms, in the letter's own
  cell (cleared in the background colour, so no text moves). Never a live value, unit, time, caution, link status,
  a key's or lamp's legend, or any text with a figure in it. The swaps are a function of the time alone;
  ``Display::flicker_stamp`` lets the frame loop repaint only when a swap starts or ends. ``--screenshot`` turns it
  off.
* **Code rain** on the waiting screens (LINK SEARCH, LINK LOST, NOT IN FLIGHT and the simulator's, main and touch):
  falling columns of glyphs with a HOT head and a tail fading through VALUE, INK, DIM and FAINT, behind the link
  texts. Glyphs are blitted 1:1 from one pre-coloured atlas; at most 700 cells are lit (about 500 on the 1680x2520
  main screen). The rain keeps out of the cached lettering and of where the previous frame lettered its live
  texts, which also sit on background-coloured covers. The boot splash does not rain.
* **Glyphs.** The katakana, digits and symbols of the flicker and the rain are our own 5x7 bitmaps, drawn for this
  project in ``src/retroskin.cpp`` (original artwork: no font file and no third-party glyph set).
* **Typeface.** IBM Plex Mono SemiBold (``assets/fonts/IBMPlexMono-SemiBold.ttf``, SIL OFL 1.1, licence text beside
  it: Copyright 2017 IBM Corp., Reserved Font Name "Plex"); ``$KSPHMI_RETRO_FONT`` or a file
  ``assets/fonts/terminal.ttf`` replaces it, and Chakra Petch is the fallback when it is missing. It is packaged
  with the other faces: every build and bundle takes ``assets/fonts/*.ttf`` whole.

The Pi's frame time with this skin (the full-screen overlay blend and the rain on the software renderer) has not
been measured yet.

8-BIT (pixel) skin
^^^^^^^^^^^^^^^^^^

``bit8`` (owner, 2026-12-06; display name "8-BIT") is the second retro skin: an 8-bit home-console era look in an
original style (no logo, character, sprite, screen layout, font or hardware palette of any console or game). Select
it with ``[display] skin = "bit8"``, ``--skin bit8`` or Ctrl+Shift+2; ``auto`` never picks it. The code is in
``include/retro_pixel.hpp``, ``src/retro_pixel.cpp`` (pipeline, sprites, touch chrome), ``src/retro_bit8.cpp``
(``PixelPainter``, ``PixelSkin``) and ``include/pixfont.hpp`` / ``src/pixfont.cpp`` (the glyph tables);
``RetroSkin::draw`` only hands over to ``PixelSkin``.

* **Pixel pipeline** (shared by every pixel variant; ``bit16`` plugs in with its own ``PixelStyle``). The whole
  frame is drawn on a logical canvas of W/s x H/s pixels (``Canvas::set_pixels``: main 420x630, touch 270x480; a
  remainder of other sizes is left black) and copied to the screen once per frame with nearest-neighbour by exactly
  ``s`` (``Canvas::present_pixels``). The pixel size ``s`` is chosen per screen (``pixel_scale_of(skin, w, h)``):
  4, or 3, or 2 when the logical canvas would be too small for the layouts. Rule: a landscape screen needs a
  logical height of at least 360 pixels, a portrait one a logical width of at least 270. So both Pi screens and
  2520x1680 draw at 4, 1920x1080 and 1600x1200 at 3, 1280x800 at 2; the block test checks the chosen size. The canvas unit ``u`` is divided as well, so every layout and shared composition
  runs unchanged. ``Display::draw`` chooses the mode before its layer cache, so the cached art, the layer and the
  NavBall-only ``animate()`` path all live in logical pixels. Without render targets the skin falls back to
  ``terminal`` with a warning.
* **Palette.** ``Canvas::Retro::flat``: every colour drawn is replaced by the nearest of 15 (``#000000``,
  ``#FCFCFC`` ink, ``#BCBCBC`` edge, ``#7C7C7C`` dim and stale values, ``#202848`` key, ``#58D854`` good,
  ``#F8B800`` caution and titles, ``#E43418`` warning, ``#3CBCFC`` accent, ``#0070EC``, ``#0058F8``, ``#00A844``,
  ``#AC6418``, ``#7C3C00``, ``#B894FC`` planned); shapes under half alpha are not drawn, the others are opaque;
  gradients become their mean colour; primitives are drawn on whole pixels (no feathering); textures are blocked
  unless made by the skin. The render test ``bit8_frames_use_only_the_palette_on_whole_pixel_blocks`` checks every
  pixel of several scenes on both screens, and that the frame is constant inside every 4x4 block.
* **Lettering.** Our own bitmap faces behind ``Canvas::font`` / ``text`` / ``text_width``: 5x7 in a 6 px cell at
  1x, 2x and 3x, and a 3x5 tiny face (4 px cell) for sizes under 7 logical px or at most 2.0 ``u``. Capitals only; a
  character without a glyph is drawn as a box, and the test ``bit8_faces_cover_every_character_the_scenes_draw``
  lists any such character. Measured text gets 2 px of leading, since the faces have none.
* **Controls in the skin's own idiom** (owner, 2026-12-06), through whole-control hooks of ``CockpitPainter``
  (``sas_mode``, ``choice``, ``group_key``, ``guard_cover``, ``vessel_3d``; defaults keep the other skins as they
  were): windows are dialog boxes (white rule, grey inner rule, notched corners, amber title in the top rule); SAS
  MODE, the speed reference and MechJeb's choices are menu entries with our own 7x7 icons, the chosen one shown by
  palette swap with a blinking arrow cursor; switches are the word pair ON / OFF with the active word swapped;
  guards are a striped tile with a padlock and LOCK that flips to the key; action groups are numbered slots;
  meters are rows of blocks, with icon sprites for the resources; the header and the touch status bar are score
  lines (a tiny label over its value); the strip's previous / next are chunky arrow sprites. Hit boxes are the
  same layouts (logical rects; ``main.cpp`` divides a screen point by ``Canvas::pixels()``).
  It also takes the hooks the terminal skin introduced: ``module_row`` (MechJeb's menu column as menu entries,
  green blocks for a working module; the touch screen's module list as a list window of entries with the blinking
  cursor and RUNNING / FLYING on a working one), ``badge`` (a finished contract as a lit tile), ``meter`` (GLANCE's throttle
  as a block meter) and ``ChromeStyle::painter`` (``pixel_chrome``: the touch chrome through the shared entry
  points, on the overlay's logical canvas).
* **Text that does not fit.** A key or lamp legend is never cut with dots: it takes the tiny face, then two rows,
  then its short form from ``pixel::short_legend`` (whole words and standard abbreviations: STOW, ANT, RAD, BAY,
  INTK; a narrow keycap shows ``^6`` for Ctrl+6). Free text is cut after a whole word when at least two fifths of it
  stay and nothing with a figure is dropped; only then is a text cut inside, ending in "..". A row of cells shares
  one face for its values and one for its captions. The test ``bit8_key_legends_are_never_cut_with_dots`` walks
  every key legend of every scene. The VAB's destinations are two-row keys: the name over its delta-v, with the
  shortfall as its own red text or a check.
* **Waiting screens** are a title screen in our own style: a twinkling starfield (three palette steps, a few dozen
  single pixels), a planet's limb with a small rocket over it (two flame frames) and the status as a prompt line
  blinking at 1 Hz ("SEARCHING FOR KSP"); link state, detail, network and build lines stay as they were.
* **No 3D, no photographs** (decision D5). The NavBall is a two-tone disc computed per logical pixel from the
  attitude with sprite markers (``Navball::Wire::disc`` / ``symbol``); planets are procedural two-tone sprite globes
  (``pixel::globe``, also MAP VIEW through ``Canvas::Retro::globe``); VESSEL offers WIRE / FUEL / HEAT / STATE only
  and a 3D request shows the wire view; a camera feed is reduced to four grey-green steps with a 4x4 ordered dither
  at the size it is shown at (``pixel::feed``).

The Pi's frame time with this skin has not been measured yet.

16-BIT (retro) skin
^^^^^^^^^^^^^^^^^^^

``bit16`` (owner, 2026-12-06; display name "16-BIT") is the third retro skin: a 16-bit home-console era look in an
original style (no logo, character, sprite, screen layout, font or hardware palette of any console or game). Select
it with ``[display] skin = "bit16"``, ``--skin bit16`` or Ctrl+Shift+3; ``auto`` never picks it. It is a variant on
the pixel pipeline of ``bit8`` (logical canvas, nearest-neighbour upscale, the canvas's flat palette guard) with its
own code: ``include/retro_bit16.hpp``, ``src/retro_bit16.cpp`` (palette, ramps, materials, ``Bit16Painter``, the
touch chrome), ``src/retro_bit16_screens.cpp`` (``Bit16Skin``: header, INSTRUMENTS, waiting screens, facilities,
editor) and ``src/pixfont_tall.cpp`` (the tall face). ``terminal``, ``bit8`` and the five older skins are unchanged.

* **Logical pixel 3x3** on the Pi's portrait screens (main 560x840, touch 360x640). Other sizes follow the rule of
  ``pixel_scale_of(skin, w, h)``: 3 at 2520x1680 and 1920x1080, 2 at 1280x800; never coarser than ``bit8`` on the
  same screen.
* **Colour** is one palette table of 63 colours (``bit16::palette()``): named ramps of 4 to 6 steps from light to
  dark (window, key, sky, ground, sea, land, good, caution, warning, accent, metal, violet) plus single colours
  (space ``#080818``, gold titles, planned violet, white and dim ink). Between two **neighbouring** steps of one
  ramp a 4x4 ordered dither (``bit16::shade``); nothing is blended and there is no alpha gradient. Windows are
  banded without dither; keys, bars, gems, dials and spheres are dithered. Light comes from the upper left. The
  tests ``bit16_frames_use_only_the_palette_on_whole_pixel_blocks`` and
  ``bit16_dither_mixes_only_neighbouring_steps_of_one_ramp`` check both.
* **Lettering**: the 3x5 and 5x7 faces of ``bit8`` where text is small, and the **tall face** (6x10 dots in a 7 px
  cell, with lower case and descenders; ``pixfont::Face::Tall``) from 10 logical pixels up, at 2x and 3x for large
  values. Names and prose keep their case; labels are written in capitals by their callers. Every text has a
  one-pixel dark drop shadow (``Canvas::Retro::shadow``); the dark legend of a lit key has a light edge in its
  ramp instead (``Canvas::Retro::emboss``, set by the key for its own legend). ``Canvas::Retro::tall`` selects
  these faces in ``Canvas::bitmap_font``. A shared composition's caption (two units or less) never takes a face
  wider than 1.2 units a character (``bit16::caption_face``).
* **Controls are its own**, not another skin's keys recoloured: panels are bevelled menu windows with a gold title
  and rule; keys are bevelled ramp pads that sink and light when on (the legend moves one pixel with them); choice
  lists (SAS MODE, the speed reference, MechJeb's modules, the MAIN SCREEN sheet) are menu rows with a gem bullet,
  and the chosen row lies under a highlight bar with a pointing glove; switches are slide switches; action groups
  are item slots holding a gem that lights with a dithered glow; readouts are inset wells; meters are ramp-filled
  bars with a highlight line, and VESSEL RESOURCES are round dials (the face is cached by radius, the needle is
  live; a panel too low for dials shows bars); guards are bevelled hazard covers with a padlock; STAGING is an
  equipment list (a gem a stage, the burning stage under the highlight bar); the touch status bar is a status
  window with orb lamps; the control strip has large pads with shaded arrow sprites. Touch hit areas are the
  shared layouts' own.
* **NavBall and planets** are lit, dithered spheres computed per logical pixel (``bit16::navball_pixels``; the
  globes are cached by body, radius and degree of spin) with a terminator and a glint. Orbit lines carry a
  one-pixel shadow line (``Canvas::Retro::line_shadow``, set only around the orbit view).
* **Waiting screens** are a title screen: a starfield in three layers that drift at different speeds (only here),
  a planet's lit limb, a sprite rocket and a prompt line with a "next" triangle blinking at 1 Hz.
* **Decision D5**: a camera feed is shown in its own hues, quantised to the grey, blue, green and brown ramps with
  the ordered dither at the logical size it is shown at (``bit16::feed``). The VESSEL view stays the schematic
  (the 3D view is off in every retro skin), and planets are the skin's own synthetic spheres, never game art.

The Pi's frame time with this skin has not been measured yet. The dithered materials are built as small textures
each frame they are drawn (keys, bars, gems); only the globe, dial face and title limb pixels are cached.

KSP1 Stock and KSP2 Redux themes
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Approved concepts live in ``docs/design/ksp-stock-themes``. ``ksp1`` uses
moulded grey frames, raised/inset controls, green condensed figures, a live mechanical
altitude odometer, resource pictograms and a generated silver/graphite NavBall bezel.
``ksp2`` uses dark navy cards, blue-violet title bands, technical Chakra Petch
lettering, cyan units, green active states and a segmented dark NavBall ring.
Both retain the current orbital physics and show the shared body catalog in colour.
Both use the shared complete stock-style degree grid, with twelve meridians around
the zenith and compass bearings between columns on broken meridians.

The full scene families use their own chrome: flight metrics/resources/next events/staging,
link search and no-vessel state, all eight facility checklists, VAB construction, actions,
crew and cargo. Flight-only instruments are absent outside flight. Editor mode strips
show the game-selected mode (the single screen only: with two displays the main screen's portrait editor has no
BUILD / ACTIONS / CREW & CARGO strip, the touch screen's editor panel has those keys, and the tables and VEHICLE
take its room; user, 2026-12-05); the existing keyboard and report service remain unchanged.
The construction report preserves the actual app and mission delta-v, destination
selection, TWR warning thresholds, named stage events and capacity/cost figures.

The header odometer keeps seven digits and steps its unit (m, km, Mm, Gm, label drawn from the choice) so a
high orbit never pins at 9999999 m (``fmt::odometer``). Below the resources, **NEXT EVENTS** (user, 2026-12-01;
it replaced an altitude/speed history that repeated the metric tiles and ORBIT) lists what happens next, soonest
first, with a ``T-`` countdown and a detail: MANEUVER (node delta-v and burn time), APOAPSIS, PERIAPSIS, ATMOSPHERE
(amber) and SURFACE (red, sea level without drag or terrain) on a descending conic, ``SOI <BODY>`` with the
periapsis there, and CLOSEST approach with the target's name; planned (post-maneuver) entries are cyan with
``(PLAN)``. Time warp above 1x shows in the title band (``get_WarpRate`` streamed with the flight data, so it
no longer needs the cockpit scene). ``flight_events()`` (``events.cpp``) computes them from one
sample: apsides and node from kRPC's own times, atmosphere/surface crossings from Kepler's equation on the current
conic (the period for closed orbits, ``mu`` for open ones), SOI and approach from their UT. A periapsis under the
surface is not listed: SURFACE comes first. Events within max(2 s, 1 %, warp/4) of each other (a node on an
apsis) keep their listing order instead of swapping rows between samples.
Apollo and Steampunk show the same list (R-017, owner 2026-12-05, extending the 2026-12-01 decision) in place of
their FLIGHT HISTORY: Apollo's glass well letters the names in the panel's legend face and the countdown in
seven-segment digits (``H:MM:SS``, ``D:HH:MM`` with a ``D:H:M`` tag past 999 hours; windows and ghost segments are
cached art), Steampunk the names in Cinzel and the ``T-`` times in 3.1u Crimson Pro. Details appear where they fit
whole at 2.2u.

**STAGING / READ ONLY** (user, 2026-12-01) is split in two. The left half details the stage that burns now:
delta-v, burn time, TWR (amber under 1 on the active stage), Isp, thrust and full > empty mass, from kRPC's
``Stage`` (current gravity and atmosphere). When the active stage has no delta-v (a decoupler stage) it details the
next stage that has some, titled ``NEXT BURN``. The right half keeps the per-stage rows (stage, parts, delta-v,
ACTIVE/STAGED/PENDING) for every other stage. KSP 2 Redux sends no stage data, so with that game source the panel
is not drawn at all and NEXT EVENTS takes its height; the art cache key includes the game for that reason.

**ORBIT** (user, 2026-12-01; symbols checked against KSP 1 map view captures). Shared by every skin's ORBIT panel:

* KSP's map pins with the label inside: the vessel's Ap / Pe (olive; Pe amber in the atmosphere, red under the
  surface) with height and ``T-``, the planned orbit's (orange, times from the node), the target vessel's (teal),
  and AN / DN relative to the target (green, with the relative inclination). AN / DN come from the two orbit normals;
  kRPC's frames are left-handed, so the ascending node is opposite ``n_target x n_vessel`` (checked against
  ``Orbit.TrueAnomalyAtAN``). KSP 2 Redux's handedness is unverified: AN / DN are not drawn there.
* The vessel's icon by ``Vessel.Type`` (ship, probe, station, lander, rover, base, relay, plane, EVA, flag,
  asteroid, debris), the node as a ring with its delta-v and countdown, the burn as a thick arc centred on the node,
  closest approach as orange / magenta hourglasses with a two-colour dotted link, distance and ``T-``.
* Time ticks along the current orbit (about eight per period, ``+10m`` labels in the ORBIT scene), the
  atmosphere's top as a dotted ring with ATM / IMPACT pins on a descending conic, the moons (planets around the Sun)
  with their orbits and spheres of influence (``CelestialBody.Satellites``, read about once a second), a scale bar,
  the Sun's direction on the plot edge and, with a target, SEP / REL INC / PHASE in the top left corner.
* De-collision (visual QA 2026-12-06, SIM-01 / CL-01 / CL-03): a pin whose legend would sit on the vessel icon (Pe
  with the vessel at periapsis, IMPACT and Ap beside a kerbal) grows its stem, up to 2.4u, toward the first free side;
  apsis pins are drawn only from an eccentricity of 5e-5 (ORBIT DATA's 0.0000 is a circle); the time ticks' labels
  are lettered after the pins and tags, across the trajectory away from the body, and only where they cover no pin,
  tag, icon or label (over the planet is allowed).
* Ctrl+8: side view (equatorial plane edge-on, north up, equator dashed; markers behind the body hidden). Ctrl+9:
  system zoom (frames the moons and their spheres; the vessel's markers hide when its orbit is a few pixels wide).

The **ORBIT flight scene** (fourth ribbon tab, ``--flight-scene orbit``) shows the same view full size with
detail on (larger labels, tick times, CLOSEST), an ORBIT DATA column (orbit, node, target with AN / DN times and
phase, moons, next events) and SIDE VIEW / SYSTEM buttons (``--orbit-side`` / ``--orbit-system`` start with them).

Skin and game source are independent: either skin works with KSP1 kRPC or Redux UDP.
Resource lists use actual Redux names instead of inventing LiquidFuel/Oxidizer slots;
more than six native resources page at eight-second intervals. Missing, absent and empty
resources remain distinct. Static cache identity includes resource names/page, scene,
editor mode and display size, but never live values or selected action-group contents.
Typeface and orbit hooks are restored on exit, including exceptional exits.

Bundled OFL fonts and generated source/runtime bezels live under ``assets/fonts``,
``assets/ksp1`` and ``assets/ksp2``; exact production prompts are recorded there. Canvas
builds the panel chrome once per cache key. Normal frames update live values/plots and
navigation geometry. Renderer tests capture both skins in every scene family and check
cache reuse, native resource names, keyboard shortcuts and NavBall-only animation.
Apollo Flight Deck
^^^^^^^^^^^^^^^^^^

Apollo Flight Deck (approved 2026-11-16) implements proposal A's light painted aluminum
mounting plates, steel fasteners, charcoal inset modules, smoked instrument windows,
Barlow Condensed headings and green seven-segment readings, combined with proposal B's
black/stainless NavBall bezel. The globe carries the same full markings as Classic and
Steampunk (bearing columns with their pitch ladders, compass labels and parallels; the single local ladder
with sparse meridians of the first version looked incomplete and fanned out with the nose straight up,
user 2026-11-16), quaternion-driven attitude, volume lighting and live markers.
Its side instruments are speed, heading, pitch, roll, throttle and G-force, plus the next
maneuver node's remaining delta-v and time to node (empty without a node), as Classic and Steampunk show it. SAS mode lamps
run along the bottom. Flight warnings use the header's priority caution window:
stale data, surface/atmosphere periapsis, low power, escape, then fuel.

``flightdeck.cpp`` composes the flight screen with equal-width halves and ten metric
modules in two rows. It uses the Apollo profile of ``flight_layout()`` for ORBIT / VESSEL
and the NavBall. Resources remain vessel totals in KSP units; staging is read-only.
The altitude/speed plot records up to 180 seconds of received telemetry, shows a collecting
state before two samples, and resets on a different vessel name/body or UT rewind.
Static art is cached per size/screen. The same materials and heading face extend to
waiting, facility and editor screens. Select it with Ctrl+2 or ``--skin apollo``.

Data columns sit on one charcoal module (#0D1010, style review S-019): ORBIT DATA (P1-A), DOCKING's PORTS /
APPROACH / ALIGNMENT ERRORS, VESSEL DATA, the CAMERAS facts and MAP CAMERA's rows. ``CockpitPainter::data_module``
lays it in the cached scene art and returns the module's painter (labels #EBECE0, values #9BF28B, captions
#96A294, planned values #F6BE3E); other skins get their own painter back and draw nothing. Text left on the light
plate uses the plate inks ``theme::PLATE_GOOD`` / ``PLATE_CAUTION`` / ``PLATE_WARNING`` (S-018, at least 4.7:1).

ORBIT retains the inertial view axes, live Cartesian ship position, physically scaled
body radius, conics and maneuver dashes of the shared renderer. Apollo supplies a separate
surface-material callback. All three themes select detailed artwork by the snapshot's
body name from the shared ``assets/bodies`` catalog. Classic and Steampunk show the
colour material; Apollo draws the
whole ORBIT screen as a green phosphor CRT, including the planet, atmosphere, orbital and
maneuver curves, markers and annotations. The maneuver retains dashes and a dimmer green
intensity. Green vector under-strokes supply glow; a size-cached scanline/vignette mask
suggests the tube face. The green planet texture is converted once from source luminance,
with no image readback or per-pixel colour conversion in the telemetry loop.

The catalog covers all 17 original-system bodies, including the Sun, planets and moons.
``Sun`` / ``Kerbol`` and ``Mun`` / ``The Mun`` share their corresponding material. KSP 1 names its star ``Sun``
internally (kRPC, the VAB report); the HMI shows it as Kerbol everywhere (``fmt::body``, ``destination_label``). The
cache includes the body key and CRT mode, so changing sphere of influence switches the
image without retaining the previous world. Each cache holds only the most recent body
per colour mode to bound Pi memory use.

Custom systems can supply ``assets/bodies/<key>.bmp`` (lowercase ASCII name; spaces
become underscores). An unknown body without supplied artwork uses a neutral shaded
sphere, never Kerbin geography; path separators and traversal names are rejected. Stock
assets missing from a package produce a clear error. Source PNGs, 512px runtime BMPs,
production prompts and generation notes live in ``assets/bodies``. These are illustrations,
not exact cartographic terrain maps or a live cloud/lighting sensor. Body name, Ap/Pe altitude,
semi-major axis, eccentricity and inclination come from the current snapshot. Material
callbacks, the CRT palette and clipping restore the caller's state on every exit.

.. _hmi-body-looks:

**The game's own looks** (KSPSerialIO.Hmi 0.19.8.4) replace those illustrations whenever the game has one, so
themes and visual mods show on the Pi (user, 2026-12-02: Duna stayed red with BodyThemes' "Duna is alive"). The
plugin's ``BodyLooks`` reads the colour map each body's map-view sphere is painted with (scaled-space material
``_ColorMap`` (Parallax Continued's scaled shader; first since 0.19.22.0, as Parallax leaves ``_MainTex`` a white
placeholder), else ``_MainTex``, a placeholder skipped for the next property, else the largest wide
texture whose name is not a normal, height or detail map, after every theme and mod) as a 512 x 256 (256 x 128
before 0.19.20.0) equirectangular RGB map, saved under ``GameData/KSPSerialIO/PluginData/BodyLooks``: Parallax and
Kopernicus load a body's scaled colour map only while it is in view (a 4 x 4 placeholder otherwise, logged once),
so a body gets its look the first time the game's own map view (or the flight camera) shows it, and keeps it.
Since 0.19.38.0 MAP VIEW no longer depends on opening the game's map view: ``BodyLookRetry`` never stores a flat
capture (a placeholder blitted at full size) and retries it with a back-off (5 s doubling to 2 min), an SOI change,
a vessel switch or entering the map view make the retries due at once, and a body near the vessel (its body, the
target, the moons, the parent) without any look while its colour map is a placeholder is loaded through the mod's
own on-demand loader by reflection (Parallax ``ScaledOnDemandComponent.scaledBody.Load()``, Kopernicus
``ScaledSpaceOnDemand.LoadTextures()``; one body per 10 s, three tries per body), captured in the same frame and
left to that loader to unload. KSP.log: ``body look of X: asked <path> for its colour map (try N, M ms)``. The
``KSPHMIBodies`` service (flight and Tracking Station) serves ``Revision()``, ``List()`` (``v1 W H name=hash ...``)
and ``Look(name)`` (``v1 W H hash base64``); ``BodyLookPoller`` polls the revision every 2 s and fetches changed
looks three at a time, the current body first.

The **detail looks** (0.19.20.0) are the same capture at up to 2048 x 1024 (the largest power of two the source
has): ``Details()`` lists them (``v2 name=WxH:hash:bytes ...``) and ``DetailPart(name, hash, offset)`` serves the
PNG 192 KiB at a time (``v2 hash total offset base64``, ``""`` once the hash changed). The PNG is RGBA when the
colour map's alpha is a mask (2-98 % of the texels above half: KSP's scaled maps keep the oceans' gloss there); the
HMI takes the bluer side of the mask as water, whichever way round a mod stores it. ``BodyDetailPoller`` fetches
only what MAP VIEW asks for (the two bodies drawn largest within 20 s), one part per telemetry poll, checks the
FNV-1a hash, keeps the file in ``~/.cache/ksphmi/looks/<name>-<hash>.png`` (``$KSPHMI_LOOK_CACHE``; one file per
body, older ones deleted) and decodes it with zlib (an HMI built without zlib keeps the small looks). A 2048 x 1024
Kerbin is about 3 MB of PNG (some 16 parts, a few seconds once; later sessions read the disk) and 10 MB in
memory plus 10 MB of GPU texture while shown. Format fixture: ``tests/data/body_look_detail_v2.txt`` (synthetic,
written by the plugin tests). ``render_body_disc`` (``src/bodylooks.cpp``) turns a look into a
lit sphere seen from the equator (light from the upper left, darkened limbs) that ``OrbitArt`` draws in place of
the illustration, in every skin (Apollo still converts it to green phosphor); the atmosphere haze and the Tracking
Station scope's planet dots take the look's average colour. Without the service (older DLL, KSP 2) the
illustrations stay. EVE clouds are not in that map: a cloud-covered theme (EveVenus) shows its surface. MAP VIEW
draws EVE's cloud layers separately from 0.19.24.0 (``KSPHMIBodies.Clouds`` and the ``BODY#clouds:LAYER`` detail
looks, *MAP VIEW scene*).

Assets, source PNGs, opaque runtime BMPs, font license, generation prompts and capture
commands are recorded in ``hmi-cpp/assets/apollo/README.md``. The approved source renders
are stored under ``docs/design/apollo-flight-deck/`` as concept art, never runtime evidence.
Try ``./ci hmi --demo --skin apollo --size 1920x1080 --seconds 3 --screenshot build/apollo-flight-deck.png``.

The skin can change while the HMI runs: the context reply on UDP 50002 may carry an optional field,
``KSPHMI/1 <scene> skin=<name>``. Only the simulator sends it (its *HMI skin* selector, or ``--skin``);
KSPSerialIO never does, so with the game ``[display] skin`` decides (``auto``: the game's own look). The HMI asks for the context about once a
second in every state, flight included (telemetry thread, 0.15 s timeout). Known skin in the reply > the
setting; each skin keeps its caches, built the first time it is shown. Changes are logged
(``ksphmi.display: skin: apollo (context, was classic)``).

Between a skin key (Ctrl+1 to Ctrl+5, the numpad remote) and the context field **the latest request wins**
(``SkinChoice`` in ``display.hpp``). A key holds while the field repeats the same value in every reply; a *change*
of the field, also to no field at all (the simulator's ``config``), releases the key, so the new context skin, or
the setting, is shown; a key pressed after that wins again until the field changes once more. The field counts as
absent before the first reply: an absent first value changes nothing, a first value that names a skin applies
unless a key is pressed after it. With the game the field is always absent, so a key holds until the HMI restarts,
as before. One or two unanswered context requests keep the last value (three in a row clear it), so a lost
datagram neither flips the skin nor releases a key. The default skin is the one line ``skin = ...`` in
``hmi-cpp/config.toml``.

The Pi initiates all connections, so a DHCP change of its own address does not affect the display.
If the configured PC address stops working, the HMI broadcasts ``KSPHMI/1`` on UDP 50002 to the local
IPv4 network and retries kRPC at the responding KSPSerialIO server; only private, link-local or loopback
peers are accepted. This reuses the scene responder;
no additional plugin or Pi address registry is needed. Both machines must be on the same broadcast network,
with UDP 50002 and kRPC TCP 50000/50001 allowed. With multiple KSP PCs the first responder is selected.
If broadcast is blocked, the configured address remains the fallback; use a DHCP reservation for that case.
Set ``krpc.discovery = false`` in the local configuration, or use ``--address``, to pin a specific server.
The SSH alias is separate: use a DHCP reservation or a resolvable hostname to keep administrative access stable.


.. _hmi-keyboard:

Remote keyboard
---------------

The Pi has no keyboard: there the touch screen is the HMI's input, and this section matters for a desktop HMI
(``./ci hmi``, the Docker desktop, a Mac) or a USB keyboard plugged into the Pi for diagnosis.
This is the keyboard of the computer the HMI itself runs on (SDL key events of the HMI's own window: a desktop
HMI on the Mac, Linux or the PC, or a USB keyboard on the Pi), never the game PC's keyboard while KSP has the
focus: KSP's window gets those keys and the HMI never sees them. The only path from the game PC's keyboard to the
HMI is the plugin's numpad scene remote below, off by default since plugin 0.19.37.0.

Keys follow KSP's default flight bindings (read from ``GameSettings`` in ``Assembly-CSharp.dll``), letters and
digits by the character on the user's layout, ``, . /`` also by physical position.

**HMI shortcuts off by default** (user, 2026-12-05: the touch screen runs the scenes and the HMI, and the
shortcuts interfered with the game). The Ctrl rows of the table (Ctrl+1 ... Ctrl+0, Ctrl+".", Ctrl+M,
Ctrl+"+" / Ctrl+"-") work only with ``[input] hmi_shortcuts = true`` in ``config.toml`` / ``config.local.toml``
and one display; with two displays (``[display] dual``) they are always off. Off, such a chord does nothing: no
HMI action, nothing sent to KSP, and that Ctrl press never ramps the throttle. The log says which at start:
``keyboard: HMI Ctrl shortcuts on`` / ``off ([input] hmi_shortcuts)`` / ``off (two displays)``. Every other key
in the table (KSP's flight keys) keeps working in the HMI window, as does the MechJeb keypad's typing:


.. list-table::
   :header-rows: 1
   :widths: 30 70

   * - Key
     - Action (flight unless noted)
   * - ``T`` / ``R``
     - SAS / RCS toggle (kRPC ``Control``). In the VAB: ``KSPHMI.Press``, the board's editor navigation (SAS next
       screen, RCS previous)
   * - ``F`` (held)
     - SAS inverted while held (toggle on press and release)
   * - ``Z`` / ``X``
     - throttle full / cut (``KSPHMIFlight.SetThrottle``)
   * - Left Shift / Left Ctrl (held)
     - throttle up / down at KSP's rate, 50 % per second (``KSPHMIFlight.NudgeThrottle``); Ctrl starts after
       0.25 s and never for a Ctrl+digit chord
   * - ``W S`` / ``A D`` / ``Q E`` (held)
     - pitch / yaw / roll
   * - ``H N`` / ``I K`` / ``J L`` (held)
     - translate forward-back / down-up / left-right
   * - Space, Backspace
     - stage (``Control.ActivateNextStage``), abort
   * - ``G`` / ``U`` / ``B`` (held)
     - gear toggle / lights toggle / brakes while held
   * - ``1`` ... ``0``
     - custom action groups 1 ... 10
   * - Alt (Option) + ``1`` ... ``0``
     - SAS mode in the HMI's SAS MODE order: HOLD, PRO, RET, N+, N-, R+, R-, TGT, ANTI, NODE
   * - ``,`` / ``.`` / ``/``
     - time warp down / up / to 1x: physics warp while it is active or rails warp is not allowed, rails
       otherwise (kRPC's rails setter also cuts the throttle, so physics warp is stopped through its own factor)
   * - ``M``
     - map view toggle (kRPC ``Camera.Mode``: ``Map`` enters it, any other mode only leaves it, keeping the
       flight camera)
   * - F5 / F9 (held 1 s)
     - quicksave / quickload
   * - Ctrl+1 / Ctrl+2 / Ctrl+3 / Ctrl+4 / Ctrl+5
     - classic / apollo / steampunk / ksp1 / ksp2 skin until the HMI exits, over the context reply and ``[display] skin``
   * - Ctrl+Shift+1 / Ctrl+Shift+2 / Ctrl+Shift+3
     - terminal / bit8 / bit16 skin
   * - Ctrl+M
     - mute / unmute the HMI's own :ref:`cockpit sounds <hmi-audio>`; consumed by the HMI (plain ``M`` stays
       KSP's map view) and never ramps the throttle
   * - Ctrl+6 / Ctrl+7
     - :ref:`MAP VIEW <hmi-map-view>`: FOLLOW GAME / FREE camera, next focus (vessel, its body, the target); Ctrl+7
       steps the focus only on MAP VIEW and is the VESSEL 3D / wire switch on every other scene; on
       :ref:`CAMERAS <hmi-cameras>` Ctrl+6 / Ctrl+7 are the previous / next camera
   * - Ctrl+0
     - VESSEL drawing: next mode, REAL, WIRE, FUEL, HEAT, STATE (``--vessel-mode M`` picks the first one;
       ``--vessel-heat`` = ``--vessel-mode heat``)
   * - Ctrl+"."
     - VESSEL drawing: REAL; pressed again, back to the mode before (numpad ``.`` on the game PC does the same; the
       HMI never sends it to KSP, plain ``.`` stays warp up)
   * - Ctrl+7 (outside MAP VIEW and CAMERAS)
     - VESSEL drawing's 3D switch: the :ref:`3D model <hmi-vessel-model>` or the wireframe for FUEL / HEAT / STATE
       (``--vessel-view 3d|wire`` picks the first one; only when the 3D view is available). REAL is always 3D and
       WIRE always the wireframe: there the switch is ignored (logged) and its lamp dark. Numpad Enter on the game
       PC does the same (plugin 0.19.17.0)
   * - Ctrl+"+" / Ctrl+"-"
     - next / previous flight scene: instruments, :ref:`CAMERAS <hmi-cameras>`, the clickable :ref:`cockpit panel <hmi-cockpit>`, the
       :ref:`MechJeb scene <hmi-mechjeb>`, ORBIT, :ref:`VESSEL <hmi-vessel-scene>`,
       :ref:`CONTRACTS <hmi-contracts>`, :ref:`MAP VIEW <hmi-map-view>` or GLANCE (the 10th, last: from INSTRUMENTS
       Ctrl+"-" wraps to it; the top caution, the next event with its m:ss countdown, altitude, vertical speed,
       apoapsis, periapsis, stage delta-v, throttle, lowest resource and SAS mode at hero sizes; style review S-031).
       The "+" of a Spanish layout, "=" of a US one and the keypad +/- all work;
       the chord never ramps the throttle
   * - 0-9, ``.``, ``-``, Backspace, Enter, Esc
     - while the MechJeb scene's numeric keypad is open: type into it, delete, SET, CANCEL (Esc then only closes the
       keypad and never quits the HMI)
   * - Esc
     - quit the HMI (``q`` is roll left; on macOS Cmd+Q also quits)

Auto-repeat is never a new press. Losing window focus releases every held key. The display thread only queues
commands (at most 16) and publishes the held-key state; the telemetry thread sends them on its own kRPC
connection and logs ``key: ...`` or why a key was not applied. Held axes are repeated with
``KSPHMIFlight.SetAxes`` every telemetry tick and once with zeros on release; the plugin drops values older
than 0.5 s and applies them only where the board's joystick is neutral, so the joystick always wins (see
:doc:`plugin`). kRPC's own ``Control`` axes and throttle are not used: kRPC applies them in its fly-by-wire
callback, where that priority cannot be enforced, and its throttle stays latched while the client is
connected. Outside flight only ``T`` / ``R`` in the VAB do anything. An older ``KSPSerialIO.Hmi.dll`` lacks
``KSPHMIFlight`` (0.19.6.0) or ``KSPHMI.Press`` (0.19.5.1): those keys are logged as not applied.

**Skin keys: Ctrl + numpad 1-8.** Always on, on the game PC's keyboard in flight (plugin 0.19.39.0) and in the
HMI window (user, 2026-12-11: "Re-enable the key combination of Ctrl + numpad (0 to n) to change skins"): 1 Classic,
2 Apollo, 3 Steampunk, 4 KSP1, 5 KSP2, 6 Terminal, 7 8-bit, 8 16-bit (``KEYPAD_SKINS``); numpad 0 and 9 choose none.
They need neither the numpad remote nor ``[input] hmi_shortcuts``, and work with two displays: a skin never reaches
the game, and KSP 1 binds no numpad digit. The plugin counts them as the remote's ``skin=K skins=N`` (below) even
with the remote off, and while Ctrl is held counts no other numpad key. Use Right Ctrl on the game PC: KSP's default
THROTTLE_DOWN is Left Ctrl, which lowers the throttle while held. In the HMI window the numpad chord replaces
Ctrl+6 / 7 / 8 / 9's views; the main row's Ctrl+digits keep theirs. An older plugin counts only numpad 1-5, and only
with the remote on.

**Numpad scene remote.** Off by default since plugin 0.19.37.0 (``<int name="HmiNumpadRemote">1</int>`` in
the plugin's ``config.xml`` turns it back on, see :doc:`plugin`; off, the plugin reads only the Ctrl + numpad skin
keys above and every other count stays 0). When on: on the game PC's keyboard, in flight, the numpad works as the HMI keyboard's view keys
(unbound in KSP 1, except numpad ``.``, KSP's default NAVBALL_TOGGLE, which the remote leaves alone; the numpad ``+`` / ``-`` are KSP's camera zoom, and the main keyboard's ``/`` stays warp to 1x): ``*`` / ``/`` step the flight scene forward / back like Ctrl+"+" / Ctrl+"-", numpad ``8`` / ``9`` toggle
ORBIT's side view and its system zoom like Ctrl+8 / Ctrl+9, numpad ``0`` steps the VESSEL mode once per press like
Ctrl+0, numpad ``6`` / ``7`` switch MAP VIEW between FOLLOW GAME and FREE and step its focus like Ctrl+6 / Ctrl+7
(plugin 0.19.14.0: ``map=N focus=N`` in the report; on CAMERAS they step the camera back / on, one per press, no
plugin change: every other numpad key already has a job in ``settings.cfg`` or the remote), numpad Enter flips the VESSEL 3D switch like Ctrl+7 outside MAP VIEW
(plugin 0.19.17.0: ``view=N``; KSP 1 binds nothing to ``KeypadEnter``, checked in the install's ``settings.cfg``;
on MAP VIEW it is logged and ignored, as Ctrl+7 is the focus there), and
numpad ``1``-``5`` choose the skin like Ctrl+1..5 (Classic, Apollo, Steampunk, KSP1, KSP2; plugin 0.19.9.0, in
flight; user, 2026-12-03: "Ctrl+1 / Ctrl+2 do not change the skin as with a keyboard on the Pi"). Not
Ctrl+digit on the PC: KSP ignores modifiers in its bindings (``ExtendedInput.GetKeyDown`` checks the key code
only), so those would also fire action groups 8-10. Num Lock must be on (off, Windows reports arrow keys).
``KSPSerialIO.Hmi`` (``NumpadRemoteKeys``) counts the presses while KSP has the focus and
``KSPHMIFlight.RemoteKeys`` hands the counts out as one stream, format v1 ``v1 steps=N side=N system=N vessel=N
skin=K skins=N map=N focus=N real=N view=N`` (``skin``: the last skin key pressed, 1-8 since 0.19.39.0, ``skins``: how many; the HMI picks skin K when ``skins``
changes)
(``SceneSteps``, the scene count alone, for 0.19.8.2). The HMI acts on the change of each count between samples
(``SceneRemote``; an even number of toggle presses cancels out), so presses between two samples are all applied
and nothing is acknowledged. A sample without the counts keeps the baseline for 10 s, so a failed sample loses no
press; the first sample after connecting is only a baseline. Every remote action is logged
(``numpad remote: ...``). The counts are their own stream, never part of the navigation sample. An older plugin
has neither procedure and nothing changes.


.. _hmi-audio:

Audio
-----

The HMI plays its own cockpit sounds (phase 1, user-approved 2026-11-21, mailbox #978/#980), synthesized in
code at startup; no sound files and no SDL2_mixer, so the Pi sysroot needs no new package. ``src/audio.cpp``
(``ksphmi_core``, no SDL) holds the logic and ``src/audioout.cpp`` (``ksphmi_ui``) the device.

**Genre.** Every skin sounds like an Apollo-era spacecraft and Mission Control (user, 2026-11-21: the first
version's blips sounded like a cheap video game). Skins may vary materials, never the genre, and no cue is a
plain sine or square blip. All sounds are physically inspired synthesis rather than recordings: seeded noise,
resonant band-pass filters, envelopes, an S-band voice-loop channel (300-3400 Hz after a soft ``tanh``
saturation) and a small Schroeder cabin reverb (four damped combs, two all-passes). Synthesis was chosen over
NASA archive clips because the Quindar tones are pure sines by definition (the texture comes from the loop
static around them), archive recordings carry voices and lossy-codec artefacts, and code is deterministic,
unit-testable, a few kilobytes and free of licence questions. Everything is computed once at startup (about
3 MB of float samples, mostly the 16 s ambient loop); the audio callback only adds samples.

.. list-table::
   :header-rows: 1
   :widths: 22 18 60

   * - Cue
     - Category
     - When
   * - radar ping: a soft 1.18 kHz sonar return (noise-excited resonance plus a slightly falling, jittered
       carrier), two darker echoes at 0.31 and 0.62 s, a faint receiver-hiss bed
     - feedback
     - the waiting screen's LINK SEARCH scan dot completes a turn; softer (0.45) in NoVessel than while
       connecting
   * - lamp click: an annunciator relay tick (strike and bounce through 0.9 / 2.9 / 5.2 kHz resonances),
       very low level
     - feedback
     - each time the 1 Hz waiting annunciator lights, only while connecting (State::Connecting)
   * - link acquired: squelch opening on band-limited loop static that rises and settles, the 2525 Hz Quindar
       intro tone (250 ms) over it
     - events
     - once on the edge Connecting/NoVessel to Flight
   * - link lost: the 2475 Hz Quindar release tone (250 ms), then static decaying into a squelch tail
     - alerts
     - once on the edge into Connecting from Flight or NoVessel (the link is really gone); leaving flight for
       the Space Center or an editor keeps the link and plays no link cue
   * - cabin ambience: ECS fans (filtered pink noise with a noisy blade-pass band), coolant pumps (brown noise
       with ~4.3 Hz strokes), a faint 400 Hz AC hum with harmonics and slow modulation; a seamless 16 s loop
     - ambient
     - always while audio is on (the category is on by default)

``AudioDirector`` gets each frame's state, skin, whether the waiting screen is shown and the time the painters
drew with, and returns the cues. The scan dot angle and the lamp blink come from the same functions the skins
draw with (``waiting_sweep_angle``, ``waiting_lamp_lit``), so a ping lands within one frame of the dot's
crossing and cannot drift from the picture. There is no cue on the first frame (startup), none when the skin
changes mid-sweep, and identical cues closer than 150 ms are dropped. The frame loop only queues cues into a
lock-free single-producer/single-consumer ring; the SDL audio callback (48 kHz, 16-bit stereo, 512-sample
buffer, 8 voices) mixes them. A missing device or audio subsystem is one log line and silence, never a
startup failure; an opened one is logged as ``audio: device "NAME" (driver D), 48000 Hz, 2 ch, 512 samples``.
Screenshots, ``--bench`` and ``--offscreen`` never open a device.

``[audio]`` settings (gains are finite and within 0..1, otherwise the configuration is rejected):

=============  =========  ======================================================================
Key            Default    Meaning
=============  =========  ======================================================================
``enabled``    ``true``   ``false`` (or ``--no-audio``) opens no device
``volume``     ``0.6``    master gain
``alerts``     ``1.0``    link lost
``feedback``   ``0.8``    radar ping, lamp click
``events``     ``0.7``    link acquired
``ambient``    ``0.5``    the cabin ambience
``device``     ``""``     SDL output device name; ``""`` = the system default
``dump_dir``   ``""``     a directory: each run records its whole session as
                          ``ksphmi-audio-YYYYmmdd-HHMMSS.wav`` there
=============  =========  ======================================================================

**Dumps.** The device keeps a ring buffer of the last 60 s of the exact mixed samples it played (about 11 MB).
``kill -USR2 <pid>`` sets a flag; the frame loop then writes them to ``$XDG_RUNTIME_DIR/ksphmi-audio.wav``
(``/tmp`` without it) and logs ``audio dump: PATH``. ``./ci hmi_audio_dump`` does that on the Pi over SSH and
copies the file to ``build/audio-dumps/``. With ``dump_dir`` a background thread appends what is new every
0.25 s and rewrites the WAV header each time, so the file stays valid if the HMI is killed. Reads copy the ring
in 16384-sample chunks, so the audio callback never waits for a whole 60 s copy.

**Previews.** ``./ci hmi_audio_previews`` builds the HMI and runs ``ksphmi_audio_preview``, which writes 48 kHz
mono 16-bit WAV files to ``build/audio-previews/`` without a device or KSP: ``radar-ping``, ``lamp-click``,
``link-acquired`` and ``link-lost`` (dry, as synthesized), ``ambient-loop`` (one 16 s loop) and
``telemetry-link-scene`` (30 s through the real ``AudioDirector`` and ``Mixer`` at the default gains: link
search on the ksp1 waiting screen, link acquired at 13 s, lost at 21 s). It prints peak, RMS and loudest-400 ms
RMS per file, and fails (also as the ``audio_preview`` ctest) when a file reaches -1 dBFS or clips.


Rendering and GPU memory
------------------------

The kRPC wire protocol (protocol version 1, the same as the krpc 0.7 clients) is encoded by hand in
``src/pb.cpp`` / ``src/krpc.cpp`` instead of libprotobuf: a few hundred lines, no ``protoc`` step, no library
version coupling. Shapes are batched into ``SDL_RenderGeometry`` calls, text comes from per-size glyph atlases
(FreeSansBold), the NavBall labels are pre-rendered once into a sprite atlas and drawn as foreshortened, rotated
quads with limb fading, and the NavBall lighting is one texture per size. A frame is redrawn only when a new
snapshot arrives (or the screen animates: waiting view, stale counter). The HMI replaced a Python/pygame version
in November 2026: on the Pi 4 it uses about 43 % of one core against 91 % for the Python one.

Between two 10 Hz samples only the NavBall moves (its attitude is smoothed at ``fps``). With the **layer cache**
(``[display] layer_cache``: ``auto`` = on with a GPU renderer, ``on``, ``off``; ``--layer-cache``) every new
snapshot, skin or screen is drawn into a full-screen render target, and the pixels under the globe square are
kept just before the globe is drawn. An in-between frame copies that layer, puts those pixels back and redraws,
clipped to the globe square, only what depends on the smoothed attitude: globe, lighting, labels, markers and
whatever is drawn over them (rim, boresight, the classic speed box). Readouts and lamps stay in the layer. Render
tests require the composed frame to equal a full redraw pixel for pixel in both skins. Without render targets
(``fbdev``, software) every frame is a full redraw, as before. The ``perf:`` log line (every 60 s) splits the
frames: ``full N at X ms, navball-only M at Y ms``, and gives the CPU time spent inside ``present`` next to its
wall time (a long present with little CPU is the wait for the page flip, not work).
The shipped ``config.toml`` sets ``layer_cache = "off"``: on the Pi GPU, copying the cached layer
cost more than a full redraw. ``auto`` describes an available selection mode, not the shipped setting.

**GPU texture memory.** Every texture goes through ``gpu::create`` / ``gpu::from_surface`` / ``gpu::destroy``
(``src/gputextures.cpp``), which count them: the ``perf:`` line ends with ``textures N, MB M (peak P, target
sizes T, failed F)`` and ``--bench`` prints ``textures= texture_mb= texture_peak_mb=``. On the Pi watch the
driver's own figure too: ``for f in /proc/$(pgrep -x ksphmi)/fdinfo/*; do grep -h drm-total-memory $f; done``.
What the HMI keeps at 2520x1680 (4 bytes per pixel):

* the active skin's full-screen panel art, 16.9 MB (KSP1, KSP2, Apollo and Steampunk each keep their own once
  shown, so switching back costs nothing); the layer cache target, 16.9 MB, when it is on;
* MAP VIEW: one view-sized render target per cached sphere (about 8.5 MB), at most three, plus a ray-cast
  streaming texture per close body (under 1 MB) and the bodies' colour maps; all freed when another scene is shown;
* VESSEL 3D: the model atlas (square, 1024 px = 4 MB typical, at most 4096 px) and the plot-sized render target (freed
  when the model is not drawn); the wireframe's streaming texture, plot sized;
* small ones: glyph atlases (one per font size), gauge faces (at most 41), NavBall labels and lighting, ORBIT art,
  the descent map. Measured totals (``--bench`` off-screen, without the layer): 6 to 12 MB classic, 22 to 32 MB
  Apollo / KSP1 on any scene.

Two failure modes seen on the Pi (2026-12-04, SDL 2.32 ``opengl`` renderer on Mesa v3d): (1) SDL's GL renderers
keep one framebuffer object per render-target *size* and never detach a texture from it, and ``glDeleteTextures``
only detaches from the bound framebuffer, so a destroyed target stays allocated until another target of the same
size is drawn into. MAP VIEW's sphere caches were sized to the sphere's square, so every zoom or camera step
pinned one more dead texture: the HMI held 4 GB of GPU buffers after 50 minutes (``drm-total-memory``; v3d buffers
are shmem, counted as "shared" RAM), then Mesa logged ``Failed to allocate device memory for BO``.
``gpu::destroy`` now detaches a GL target from its framebuffer before deleting it (on llvmpipe 200 sizes went from
+970 MB to +36 MB), and the sphere caches use one view-sized texture each. (2) When Mesa cannot allocate a
texture, SDL still returns one (its GL error checks run only with a debug context): the KSP1 art drawn from it did
nothing and the previous screen's art (MAP VIEW) stayed under the "waiting for game" screen. ``gpu::create``
reads ``glGetError`` after the upload and returns null; GameSkin and the Apollo/Steampunk skins then draw a plain
background (never the previous art) and retry the build every second; a failed gauge face is not cached.
The Pi test binaries draw with SDL's software renderer (``ksphmi_render_tests``, ``--screenshot`` off-screen) and
use no GPU memory while the live HMI runs.


Output on the Pi and diagnostics
--------------------------------

On the Pi there is no desktop. The current service sets ``KSPHMI_OUTPUT=auto`` and
``SDL_VIDEODRIVER=kmsdrm``: it first tries an accelerated SDL renderer and falls back to Linux fbdev when
that path cannot open. The GPU path needs the working Mesa EGL/GLES stack and DRM access. The old
pygame attempt left the screen black; that historical result does not describe the current C++ GPU path.

With fbdev selected, SDL draws into an ARGB8888 software surface and only changed rows are copied to
``/dev/fb0`` (RGB565 or XRGB8888). This fallback needs neither EGL nor DRM master. Explicit
``KSPHMI_OUTPUT=fbdev`` forces it; ``KSPHMI_OUTPUT=sdl SDL_VIDEODRIVER=kmsdrm`` selects SDL output.
The framebuffer can be left *blanked* (``/sys/class/graphics/fb0/blank`` = 4, powered down; it happened after
the kmsdrm attempts): frames are then written but nothing shows, while the HMI log looks healthy. The HMI
unblanks it (``FBIOBLANK`` ioctl, no root needed) at start and every 30 s. ``./ci verify`` (``hmi: screen``)
reads the output from the HMI's latest ``screen WxH (...)`` journal line: for fbdev it checks that value;
for SDL KMSDRM ``fb0/blank`` stays 4 by design, so it checks that an HDMI connector
(``/sys/class/drm/card*-HDMI-*``) is ``connected`` with ``dpms`` ``On``; an unknown output is a warning.
The console underneath (fbcon, tty1) still blinks its cursor into the framebuffer between frames; only
root can turn that off, hence the tmpfiles rule below. With blinking off the cursor is never redrawn and the
next frame covers it. The waiting screens show this display's own address (the one it uses to reach the
kRPC server first) and the server it looks for, to find the Pi without a keyboard. Each network identity
cache refreshes on a background worker every 15 seconds. Drawing reads only the cached text, initially
showing a lookup message, so slow DNS cannot stall waiting-screen animation or SDL events. Destruction
signals the worker without waiting for a system DNS lookup; its shared state survives until the lookup ends.

A build configured with ``-DKSPHMI_HIDE_ADDRESSES=ON`` (default ``OFF``) draws no IP address or host name on
any screen: the waiting / LINK SEARCH screens of every skin, their kRPC server line and connection detail, and
the boot splash read "(address hidden)" instead, so screenshots, streams and photos of the display can be
shared. That includes the touch screen's STATUS panel outside flight (``touch_status_lines()``), which before
the visual QA of 2026-12-06 still printed the server and the connection error in full. Logs keep the addresses.
``shown_address()`` in ``netinfo.hpp`` is the one place that decides; ``Display`` registers the configured kRPC
host name with ``add_hidden_name()``, so screens drawn without the config hide it too. With the simulator as the
source the STATUS panel says "WAITING FOR KSPSIM, THE SIMULATOR" (the main screen says it follows kspsim), and
the Classic waiting screens carry the "KSP KONTROLLER" title with LINK SEARCH / LINK LOST / NOT IN FLIGHT.

``kill -USR1 <pid>`` makes a running HMI save its next frame, read back from the screen's own renderer
(GPU included), to ``$XDG_RUNTIME_DIR/ksphmi-shot.png`` (``/tmp`` without it) and log ``live screenshot:``.
``--screenshot`` renders off-screen in software, which can differ from what the Pi's GPU shows.

The service log is read with ``journalctl _SYSTEMD_USER_UNIT=ksphmi.service`` (``./ci hmi_logs``): Raspberry
Pi OS keeps no per-user journal, so ``journalctl --user`` finds nothing.


KSP 2 Redux source
------------------

The same HMI also shows KSP 2 Redux, through the KSPKontroller plugin of the KSP2 Redux workbench (a separate
repository; its ``docs/HMI-REDUX.md`` is the plugin side of this contract). It is not kRPC: the plugin answers
UDP requests on port 50003 of the game PC, one datagram per request, each echoing the request's nonce.
``source = "redux"`` (or ``KSPHMI_SOURCE=redux``, which older Pi drop-ins set) uses only Redux;
``source = "auto"`` also runs the kRPC source and shows it whenever Redux has not answered for a second, so
one binary serves both games. The PC address is ``krpc.address`` / ``KSPHMI_KRPC_ADDRESS`` unless
``KSPHMI_REDUX_ADDRESS`` is set; there is no discovery. Code: ``hmi-cpp/src/redux_source.cpp``, tests
``hmi-cpp/tests/test_redux.cpp`` (ctest ``redux``, loopback only).

=============================== =====================================================================
Request                         Reply
=============================== =====================================================================
``KSP2HMI1|KSP2HMI2 N``         snapshot; v2 adds NavBall axes/markers, throttle, SAS mode and native
                                resource totals (names hex-encoded)
``KSP2SHIP N``                  ``\n`` + the VAB ship report v1 (this page's format), or ``-``
``KSP2VSHP N`` / ``KSP2VSTA N`` ``\n`` + VESSEL shape / state v1 (``tests/data/vessel_*_v1.txt``), or ``-``
``KSP2KEY N name value``        ``queued``, ``disabled``, ``invalid`` or ``busy``
``KSP2HOLD N p y r x y z t``    ``queued``, ``disabled`` or ``invalid``
``KSP2ORB1 N``                  ``KSP2ORB1 N`` + space + orbit report v1 (ORBIT state vectors), or ``-``;
                                no reply at all from older plugins or with stale game data
=============================== =====================================================================

The game answers only while its snapshot is younger than 500 ms, and the HMI drains late datagrams before
each request, so one delayed reply never shifts later nonces. The VAB report is asked for at 2 Hz in the VAB;
the VESSEL state at 2 Hz in flight, and the shape only when the state's revision differs from the shape held.

The remote keyboard sends each command once (``sas rcs stage gear lights brakes abort group sasmode
throttle_full throttle_cut warp_up warp_down warp_stop quicksave quickload map``; ``group`` is 1-10, ``sasmode``
the kRPC ``SASMode`` number) and never resends a lost one. Held keys go every tick while held, then once with
zeros: six axes in FlightCtrlState signs and the throttle ramp direction (-1, 0, 1). The plugin applies them
only with its opt-in ``HmiCommands`` setting (``disabled`` otherwise), on Unity's main thread, drops commands
older than 1 s and releases held keys 0.5 s after the last one. In the VAB, T / R step the Pi's editor page as
the board's SAS / RCS do. Redux has no public quickload: F9 is logged as not available. While Redux is silent,
keys go to the kRPC fallback exactly as without Redux.

**Orbit report (KSP2ORB1 v1).** In flight the HMI asks ``KSP2ORB1 N`` about once a second (the plugin samples
the report at 2 Hz; ``ReduxOrbitTracker::PERIOD``) and takes only the reply echoing its nonce. The reply is
one line of at most 4096 bytes, single spaces, no trailing space: ``ut body mu px py pz vx vy vz mask``, then
the groups the mask bits select, in this order: 1 maneuver (``ut soi px py pz vx vy vz``, the post-burn state
at the node; ``soi`` <= 0 = unbounded), 2 target (``name isBody radius px py pz vx vy vz``), 4 closest
approach (``ut planned vessel_xyz target_xyz``, only with a target), then ``n`` (0-4) encounters of
``body radius mu soi ut planned cx cy cz px py pz vx vy vz`` (``c`` the moon centre at the SOI entry, ``p``/``v``
the vessel relative to the moon). Names are lowercase hex of UTF-8 (``-`` = empty), flags are ``0``/``1``,
numbers are C# ``R`` invariant text (an exponent such as ``1E-05`` may appear) and always finite; absent
groups are omitted, never zero-filled. ``-`` means no orbit data. ``parse_redux_orbit`` rejects anything
else (token counts, hex, flags, mask or ``n`` out of range, trailing tokens, oversize) and the exchange keeps
waiting, so a bad datagram never ends the source thread. The tracker fills ``orbit_state``,
``maneuver_orbit``, ``target_orbit``, ``approach`` and ``encounters`` of each snapshot from the last good
report while it is younger than 3 s (``STALE``) and for the snapshot's vessel and body; a newer vessel or body,
``-``, leaving flight or losing the link drops it at once, and ORBIT returns to its scalar view. No reply never
affects the ``KSP2HMI`` snapshot. The view axes are fixed per vessel/body from ``r x v``, as in the kRPC source.

The vectors are in Redux's ``UniverseModel.Zup`` frame, inertial and centred on the current body (spin axis
+z by its name; its handedness is not verified at runtime), and the HMI does not convert them: ORBIT only
projects on view axes derived from ``n = r x v``, and for a reflection ``M`` the cross product gives
``(Mr) x (Mv) = -M n``, so the axes follow the mirror and the projected picture is unchanged. The render test
``redux_orbit_report_draws_congruently_in_a_reflected_frame`` proves it: mirroring z or y, or swapping y and z
(kRPC's y-up), draws identical pixels; mirroring x or swapping x and y turns the view plane in itself and keeps
every marker distance. The golden body from the KSP2 workbench's spec is ``hmi-cpp/tests/data/redux_orb1_v1.txt``
(``redux_orb1_maneuver_v1.txt`` the maneuver-only example); kspsim's encoder round-trips both
(``./ci sim --redux-orbit`` answers KSP2ORB1 from the simulated orbit, :doc:`simulator`).
``KSPHMI_REDUX_PORT`` moves the UDP port for loopback tests only.


One-time setup
--------------

On the Pi (Raspberry Pi OS Lite 64-bit, bookworm, wired to the same LAN), as your user:

.. code-block:: bash

   # compiler, CMake and the SDL2 / SDL2_ttf development packages, plus the font the HMI draws with
   sudo apt install -y build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev fonts-freefont-ttf
   sudo loginctl enable-linger $USER        # start the user service at boot, nobody logged in
   # stop the text console's cursor blinking over the HMI frames (now and at every boot)
   echo 'w /sys/class/graphics/fbcon/cursor_blink - - - - 0' | sudo tee /etc/tmpfiles.d/ksphmi-cursor.conf
   sudo systemd-tmpfiles --create /etc/tmpfiles.d/ksphmi-cursor.conf

``./ci deploy_hmi`` and ``./ci install_hmi`` apply the kiosk boot at their end whenever the installed
``setup-kiosk.sh`` differs from the one last applied (``/etc/ksphmi-kiosk.applied`` holds its sha256): the script
runs over ``ssh -t`` (locally for ``install_hmi``) and sudo asks for the Pi user's password. Without a terminal, or with ``NO_KIOSK=1``, it only prints the command. It never
reboots the Pi; do that yourself so the boot changes take effect. By hand (``--undo`` reverts all of it except
lingering):

.. code-block:: bash

   sudo sh ~/.local/share/ksphmi/systemd/setup-kiosk.sh && sudo reboot

The script is idempotent and keeps SSH, the network and the serial console. It:

* edits ``cmdline.txt`` (backup ``cmdline.txt.ksphmi-backup``, written once): keeps ``console=tty1`` and adds
  ``quiet loglevel=3 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false
  rd.systemd.show_status=false plymouth.enable=0``, which keep kernel and systemd text off the screen. Everything
  else (``root=``, ``ds=nocloud``, the Wi-Fi country) is kept. **Never use** ``console=ttynull``: on the Pi 4 it
  hung the boot before the journal was written (black screen with the backlight on, no network, nothing to read
  afterwards; 2026-11-15). The script removes it if an older version added it;
* makes the journal persistent (``/etc/systemd/journald.conf.d/50-ksphmi-persistent.conf``; Raspberry Pi OS keeps
  it in RAM by default), so ``journalctl -b -1`` shows a boot that failed before SSH came up;
* adds ``disable_splash=1`` (no rainbow) and ``avoid_warnings=1`` (no under-voltage icon over the HMI) to
  ``config.txt`` (backup ``config.txt.ksphmi-backup``);
* writes the fbcon ``cursor_blink`` tmpfiles rule and masks ``getty@tty1`` (no login prompt);
* installs ``mpv`` (``apt-get install -y --no-install-recommends mpv``, only when it is missing; without network
  it warns and the boot shows the fallback loading screen until the script runs again). ``/etc/ksphmi-mpv.installed``
  records that the script installed it, so ``--undo`` removes it again;
* installs the udev rule ``/etc/udev/rules.d/99-ksphmi-fb.rules`` (tags only the DRM framebuffer
  ``ATTR{name}=="vc4drmfb"``: the firmware's ``simplefb`` is ``fb0`` from about 4.5 s and is replaced by
  ``vc4drmfb`` at about 6.4 s) and the **system** unit ``ksphmi-splash.service`` (from ``hmi-cpp/systemd/``, with
  the user and home filled in): ``Type=simple``, ``DefaultDependencies=no``, ``After=local-fs.target``,
  ``WantedBy=sysinit.target``, no ``Before=`` on the boot or the logins and no device dependency (with a monitor
  detected late, ``dev-fb0.device`` timed out and the old unit never ran), ``RuntimeDirectory=ksphmi-intro``,
  ``RuntimeMaxSec=660``, ``TimeoutStopSec=3``, running ``~/.local/share/ksphmi/systemd/ksphmi-intro.sh`` as the
  HMI user with the groups ``video``, ``render`` and ``audio`` (``KSPHMI_BIN=~/.local/bin/ksphmi`` for the
  fallback loading screen);
* enables lingering and warns when ``ksphmi.service`` is not enabled yet (``./ci install_hmi`` or
  ``./ci deploy_hmi`` does that).

What the screen shows at boot: black while the firmware and kernel start (no rainbow, no logo, no text), then the
intro video ``hmi-cpp/assets/intro/KSPKontroller_pi_Intro.mp4`` (10 s, 1276x720 H.264 with AAC sound) once, with
its sound on the HDMI monitor, and its last frame until the HMI's first frame.

``ksphmi-intro.sh`` writes ``/run/ksphmi-intro/starting``, waits up to 20 s for a connected HDMI connector
(``/sys/class/drm/card*-HDMI-A-*/status``; a 4K monitor is often detected late), then starts mpv on the KMS device
(``/dev/dri/by-path/platform-gpu-card``, else ``/dev/dri/card1``) with ``--vo=gpu --gpu-context=drm`` (V3D scales
the video to the monitor's native mode; ``--vo=drm`` would scale on the CPU), ``--profile=fast``
``--hwdec=v4l2m2m-copy`` (first boot, 2026-11-16: with the default high-quality scaling to 4096x2160 and
software decoding the picture ended ~3 s after its sound; with these it ends 0.2 s after), 
``--audio-device=alsa/hdmi:CARD=vc4hdmi0,DEV=0`` (``--audio-fallback-to-null=yes``: no sound card, still the
video), ``--keep-open=always``, ``--no-terminal`` (its log goes to ``~/dev/run/ksphmi/intro-mpv.log``) and
``--input-ipc-server=/run/ksphmi-intro/mpv.sock``, and removes ``starting`` once the socket exists. Settings in
``~/dev/run/ksphmi/intro.env`` (read by the unit): ``KSPHMI_BIN``, ``KSPHMI_INTRO_VIDEO``, ``KSPHMI_INTRO_AUDIO``,
``KSPHMI_INTRO_DRM``, ``KSPHMI_INTRO_HWDEC``, ``KSPHMI_INTRO_VO``, ``KSPHMI_INTRO_LOG``.

Hand-over from the video: mpv is DRM master while it holds the last frame, so SDL's kmsdrm cannot open the display
until mpv quits. Before SDL video starts, ``ksphmi`` (Linux kiosk run only: not ``--splash``, ``--screenshot``,
``--offscreen``, ``--bench``, ``--windowed`` or ``--desktop``) checks ``/run/ksphmi-intro`` (``intro.cpp``): it
waits for ``mpv.sock`` while ``starting`` exists (40 s at most), asks ``eof-reached`` every 0.2 s until it is true
(15 s at most, so the video is never cut unless something hangs), sends ``quit`` and waits up to 2 s for mpv's
socket and the unit's directory to disappear. It logs ``boot intro finished, taking the display`` or a warning with
the reason; any failure lets the HMI go on. The script exits when mpv does (or kills it when ``ksphmi.ready``
appears, or after 10 minutes), and systemd removes the directory. Between mpv's exit and the HMI's first frame the
screen is black for a moment (the console is silent).

.. uml:: diagrams/seq_hmi_intro.puml
   :caption: mpv plays the intro and holds its last frame; the HMI waits for the end, makes mpv quit, then opens
      the display.

Fallback loading screen: without mpv or the video, ``ksphmi-intro.sh`` waits up to 30 s for the DRM framebuffer
(``/sys/class/graphics/fb0/name`` is ``vc4drmfb``) and runs ``ksphmi --splash``, the animated loading screen, until
the HMI has drawn its first frame:

* header: "KSPKontroller", "FLIGHT DISPLAY · RASPBERRY PI" and, top right, ``T+ mm:ss.s`` since power-on
  (``CLOCK_BOOTTIME``, so it includes the firmware and kernel time);
* left: the planet with an ascent trajectory that climbs from the surface to the dashed target orbit as the boot
  progresses (35 % while the system services start, 62 % while waiting for the network, 86 % while the HMI
  launches, 100 % "Orbit reached"), the percentage and a status message;
* right: the BOOT SEQUENCE card, one row per stage with a detail and a status pill (OK, a pulsing "···" for the
  active stage, "--" pending, OFF, FAIL): KERNEL, DISPLAY (``HDMI WxH · /dev/fb0``), SYSTEM (until
  ``multi-user.target`` is active), NETWORK (interface and IPv4 address; "offline" in amber after 40 s, which
  never blocks the boot) and HMI (``ksphmi.service`` waiting, starting, first frame drawn);
* bottom: a five-segment bar and a footer with the host name and "SSH available while booting".

If the HMI has not drawn a frame 45 s after power-on its row turns to FAIL, the percentage reads "HMI FAILED" and
the message shows the command to read its log (``ssh <hostname>  →  journalctl --user -u ksphmi``). The splash
keeps drawing, so a late HMI still takes over. Review every stage without a Pi with
``./ci hmi --splash --screenshot build/splash.png --size 2520x1680 --splash-state STAGE`` (``system``,
``network``, ``offline``, ``hmi``, ``ready``, ``failed``).

The splash redraws about 8 times a second with the software renderer; the static parts are drawn once per size
and kept in a copy, each frame restores and redraws only the animated regions, and the framebuffer write skips
unchanged rows. Probes run on a worker at 2 Hz (``systemctl is-active``, ``getifaddrs``, ``/proc``), never per
frame; no D-Bus library, no extra packages. ``ksphmi --splash`` reads no settings; it re-applies the video mode
(``FBIOPUT_VSCREENINFO``) because with a silent console nothing else may have set it, and it reopens ``/dev/fb0``
if the device node or the driver behind it changes. Without the font it still fills the screen with the HMI
background. Its journal lines (``journalctl -u ksphmi-splash``) give the start time, the network address and a
final ``splash done (HMI ready) ... draw X ms, write Y ms per frame``.

Hand-over: the user unit ``ksphmi.service`` (lingering, ``WantedBy=default.target``, ``Restart=always``,
``StartLimitIntervalSec=0``) deletes a stale ``ksphmi.ready`` at start and writes it right after its first
presented frame, in ``$XDG_RUNTIME_DIR`` (``/run/user/<uid>/ksphmi.ready`` for a system unit without that
variable). The splash runs as the same user, looks for the file every frame and once more right before each
framebuffer write, and exits within about 125 ms, so both never paint at once; it also exits on ``SIGTERM`` and
after 10 minutes, leaving its last picture. The HMI removes the file when it stops cleanly, and a splash started
while the file exists exits at once. The HMI opens ``/dev/fb0`` without clearing it, rewrites every row one second
after its first frame and at each unblank (start, then every 30 s), so neither the splash nor console text can
survive behind its frames. ``./ci verify`` reports each missing piece in ``hmi: kiosk boot``.

.. uml:: diagrams/seq_hmi_boot.puml
   :caption: The fallback boot splash (no mpv or no video) animates until the HMI writes its ready file after the
      first presented frame.

Do not cut power to shut down Linux; use ``sudo poweroff`` first to avoid filesystem damage.

On the PC: an SSH key copied to the Pi and a ``Host ksphmi`` entry in ``~/.ssh/config`` (``HostName`` = the Pi's
address, ``User``, ``IdentityFile``). The repo never stores the address or the user name; ``HMI_HOST`` overrides
the alias. A DHCP reservation on the router keeps the Pi's address fixed.

In KSP (with KSP closed): kRPC **0.7.0** (built for KSP 1.12.5, protocol version 1, as the HMI's client and
``krpc==0.7.0`` in ``tools/requirements.txt`` for kspsim; the 0.5.x mods speak protocol 0) from
`github.com/krpc/krpc/releases <https://github.com/krpc/krpc/releases>`_, ``GameData/kRPC`` copied as is. The
shipped ``PluginData/settings.cfg`` is empty (kRPC writes defaults on first start, listening on ``127.0.0.1``
only), so it is replaced by copying the repo's complete ``tools/krpc/settings.cfg`` over it:

.. code-block:: bash

   cp tools/krpc/settings.cfg "$KSPDIR/GameData/kRPC/PluginData/settings.cfg"

The template holds every key kRPC 0.7.0 writes, in its own format, with kRPC's defaults plus our choices:
``autoStartServers = True``, ``autoAcceptConnections = True``, ``confirmRemoveClient = False`` and one server
``KSPKontroller HMI`` (``ProtocolBuffersOverTCP``, ``address = 0.0.0.0``, ``rpc_port = 50000``,
``stream_port = 50001``).

.. warning::

   Never hand-write a partial file. kRPC's ``ConfigurationFile.AfterLoad`` copies **every** persistent field, so
   a missing key becomes ``0``/``False`` instead of its default. With ``maxTimePerUpdate`` missing (0) the server
   accepts the Pi's connection but never answers a single RPC: the HMI hung for a whole game session this way.
   The real defaults (``core/src/Configuration.cs``) are ``maxTimePerUpdate = 5000``, ``recvTimeout = 1000``,
   ``tickHoldTimeout = 1000000``, ``adaptiveRateControl = True``, ``blockingRecv = True``,
   ``oneRPCPerUpdate = False``, ``verboseErrors = True``, ``pauseServerWithGame = False``.

The wired LAN is a **Public** network in Windows, and the KSP install
has no firewall rule of its own, so an administrator PowerShell must allow the ports once:

.. code-block:: powershell

   New-NetFirewallRule -DisplayName "KSP kRPC (wk-rea)" -Direction Inbound -Action Allow -Protocol TCP `
     -LocalPort 50000,50001 -RemoteAddress LocalSubnet `
     -Program "C:\Users\alanl\wk\wk-rea\Kerbal Space Program\KSP_x64.exe"

``./ci verify`` (``check_krpc``) checks the mod version against ``tools/requirements.txt``, the server settings
(auto-start, auto-accept, not localhost), fails if ``maxTimePerUpdate`` or ``recvTimeout`` is missing or 0, warns
if ``adaptiveRateControl``/``blockingRecv`` are False or if any key differs from ``tools/krpc/settings.cfg``
(window positions ignored), and checks the firewall rule. ``tools/kspsim`` must not run while KSP does: both want
port 50000 (and COM5).


Deploy
------

Pi layout (user, 2026-11-19): sources and the Pi's own builds live in the ``~/dev`` ``repo`` workspace
(KSPKontroller is ``~/dev/ksp1/KSPKontroller``). The installed HMI is the program ``~/.local/bin/ksphmi`` (the
previous one kept as ``ksphmi.prev``) and hmi-cpp's files (``config.toml``, assets, systemd scripts, sources, test
data) in ``~/.local/share/ksphmi``, staged in ``~/.local/share/ksphmi.next`` while the tests run. Private state is
in ``~/dev/run/ksphmi``: ``env``, ``config.local.toml``, ``intro.env``, ``intro-mpv.log`` and the deploy lock.

``./ci deploy_hmi`` (KSP may be running; it only talks to the Pi over SSH):

#. checks the apt packages above and lingering on the Pi (prints the one-time ``sudo`` command if missing) and
   warns when the console cursor rule is missing;
#. takes the Pi's deploy lock (``~/dev/run/ksphmi/.deploy.lock``: one deploy or install at a time, from the Mac,
   the PC or the Pi);
#. cross-compiles ``ksphmi``, ``ksptui`` (:doc:`tui`, "Raspberry Pi") and their test programs here (``./ci build_hmi_pi``, see :doc:`building`), copies them
   with the ``hmi-cpp/`` files (``config.toml``, ``assets``, ``systemd``, ``tests``, sources) to
   ``~/.local/share/ksphmi.next`` and runs the C++ tests, the kiosk and screenshot tests and a ``ksptui --dump``
   frame there. Only when they all pass does it install ``~/.local/bin/ksphmi`` and ``~/.local/bin/ksptui`` by
   rename (the previous ones kept as ``ksphmi.prev`` and ``ksptui.prev``; nothing starts ``ksptui``) and replace
   ``~/.local/share/ksphmi`` with the staged files. A failure stops here and the running service keeps its old
   binary. Without a cross compiler it warns and builds on the Pi instead (``cmake`` Release, ``-j4``, in
   ``~/.cache/ksphmi-build``, kept for incremental builds), which is much slower;
#. writes ``~/dev/run/ksphmi/env`` (copying ``config.local.toml`` and ``intro.env`` once from the old
   ``~/ksphmi`` when present; the first install also reads the endpoint from the old ``~/ksphmi/env``), disables
   and removes a leftover ``ksphmi-cpp.service`` (the trial unit), installs ``~/.local/share/ksphmi/systemd/
   ksphmi.service`` into ``~/.config/systemd/user``, enables and restarts it;
#. runs the smoke test (below); a FAIL stops the deploy there with a non-zero exit;
#. applies the kiosk boot when it changed.

Smoke test (``./ci smoke_hmi`` alone, the end of ``deploy_hmi`` and ``install_hmi``; ``tools/hmi_smoke.py``). It
is read-only on the Pi apart from one ``SIGUSR1`` and runs every ``ssh`` under a timeout:

#. watches the unit's journal since the new main process started (the system journal with
   ``_SYSTEMD_USER_UNIT=ksphmi.service + USER_UNIT=ksphmi.service``, so systemd's own lines are included) for up
   to 60 s, until the first frame plus 8 s past the start. FAIL when the unit is not active, systemd logged
   ``Main process exited`` / ``code=killed`` / ``code=dumped`` / ``status=11/SEGV``, or ``NRestarts`` grew
   (``Restart=always`` hides a crash loop behind ``active``);
#. compares each connected ``/sys/class/drm/card*-HDMI-A-*`` connector's first (native) mode with the log: one
   screen logs ``screen WxH (SDL KMSDRM ...)``; two displays log ``display touch|main: WxH rot R`` (the portrait
   canvas: the mode turned for rot 90/270) after their panel's ``screen`` line. A different size, or a screen not
   drawn through SDL KMSDRM, is a WARN with the expected and the actual size;
#. requires ``first frame presented`` in that window (FAIL otherwise);
#. sends ``SIGUSR1`` and requires ``$XDG_RUNTIME_DIR/ksphmi-shot.png`` (and ``ksphmi-shot-touch.png`` with two
   displays) rewritten after the signal as complete PNGs (checked with ``python3`` at nice 15) of the canvas size
   (WARN if not), and copies them with the facts and the journal to ``build/hmi-logs/smoke-DATE/``;
#. prints ``==> Smoke: PASS|WARN|FAIL (...)``. On FAIL it prints the last 30 journal lines and how to go back
   (``ln -f ~/.local/bin/ksphmi.prev ~/.local/bin/ksphmi`` and a restart, or ``dual = "off"`` in
   ``config.local.toml`` with two displays) and exits 1; it never rolls back by itself.

``./ci install_hmi`` runs on the Pi itself (Linux/aarch64 only; user, 2026-11-19): it builds ``ksphmi`` and its
test programs natively from that checkout into ``build/hmi-cpp-pi``, then takes the same lock and runs the same
test, install, restart and kiosk steps with local commands instead of SSH (``HMI_HOST=local``). The kRPC endpoint
comes from ``HMI_KRPC_ADDRESS`` or the name already in ``~/dev/run/ksphmi/env``; without either it stops.


**Priority on the Pi** (user, 2026-12-05). ``ksphmi`` has the highest priority on the Pi, then the web HMI; every
other service yields. The units use only what a systemd *user* unit may set without root:

=================================== ===== ===================== ========= ===================
Unit                                Nice  CPUWeight / IOWeight  I/O class OOMScoreAdjust
=================================== ===== ===================== ========= ===================
``ksphmi.service``                  0     1000 / 1000           default   the manager's
``ksphmi-web.service``              5     200 / 200             default   200
``agent-mailbox.service``           10    20 / 20               idle      500
``agent-daemon@.service``           15    20 / 20               idle      500
``kspsim-web.service``              15    20 / 20               idle      500
=================================== ===== ===================== ========= ===================

The weights act only when the user manager has the cpu / io controller delegated (otherwise systemd ignores them);
Nice, the idle I/O class and the OOM score always work. ``./ci deploy_hmi`` and ``./ci install_hmi`` run the Pi's
tests (and any build on the Pi) at nice 15 with idle I/O (``HMI_PI_YIELD`` in ``ci``), so a deploy never starves a
running HMI. Builds belong on the PC (cross-compiled); never build on the Pi while someone is flying. A unit's
settings take effect once it is reinstalled (``./ci deploy_hmi``, ``./ci deploy_hmi_web``, ``./ci deploy_sim_web``).

HMI in the browser
------------------

User decision (2026-12-04): the HMI also runs in any HTML5 browser on the LAN (a PC, a tablet, a phone), served
by the Pi like its LG TV web app. It is the same C++ HMI compiled to WebAssembly with Emscripten (SDL2 and
SDL2_ttf ports), not a stream of the Pi's screen: every page draws its own frames and can show another scene.
Access is **read-only** by default; control of the game needs a PIN set on the Pi, enforced by the Pi's service.

.. code-block:: text

   browser (ksphmi.wasm, pthreads)                 Pi: ksphmi-web.service (ksphmi_web.py, HTTPS 8443)        game PC
   main() -> software frames -> <canvas>  <--- page, ksphmi.js/.wasm/.data (gzip), COOP/COEP headers
   kRPC client (krpc.cpp) --- wss /ws/tcp/50000 --> kRPC request filter (read-only unless unlocked) --> TCP 50000
                          --- wss /ws/tcp/50001 --> stream bytes as they are                           --> TCP 50001
   scene context          --- wss /ws/udp/50002 --> "KSPHMI/1" datagrams only                          --> UDP 50002
   PIN overlay (app.js)   --- POST /api/unlock  --> [web] pin in ~/dev/run/ksphmi/config.local.toml

**The simulator in the browser** (2026-12-04): ``https://<pi>:8443/?game=sim`` targets ``kspsim`` running on the Pi
(``kspsim-web.service``, kRPC 50010/50011, context UDP 50012; ``docs/simulator.rst`` "On the Pi") instead of the game
PC: ``/api/session?game=sim`` reports the simulator's ports and the page's sockets go through ``/ws/sim/tcp/PORT`` and
``/ws/sim/udp/PORT``. Such a session is not read-only and needs no PIN (its commands only reach the simulator); the
game PC's rules below are unchanged, and neither path reaches the other's ports. Its badge reads *SIMULATOR* and
opens the simulator's control page (``http://<pi>:8090/``).

**The page** (``hmi-cpp/web/index.html``, ``app.js``) asks ``/api/session`` for the game's ports and the session
state, writes the HMI's ``config.local.toml`` into its in-memory file system (``[krpc]`` ports, ``discovery =
false``, no audio) and starts ``ksphmi.js`` at the page's pixel size (device pixels, at most 2560x1600; reload the
page after resizing the window). ``main()`` runs in a pthread (``PROXY_TO_PTHREAD``), so the frame loop and the
blocking kRPC client are unchanged; frames are drawn by SDL's software renderer (the framebuffer path) and copied to
the canvas each frame (``src/webout.cpp``), and pointer, wheel and keys reach the HMI as SDL events (clicks on tabs,
the cockpit panel, MAP VIEW drag and zoom, the KSP keys; the browser keeps Ctrl+1..5 for its tabs). Esc never quits.
The disk caches (vessel models, body looks, terrain) persist in the browser's IndexedDB. Browsers cannot reach UDP
or the game PC, and the page never learns where the game is beyond what the Pi tells it.

**Sockets** (``src/webnet.cpp``): every call of ``net.hpp`` (the only socket layer of the HMI) becomes a WebSocket
to the page's own origin: one per TCP connection (``/ws/tcp/<port>``) and one per UDP port (``/ws/udp/<port>``,
kept open across the context socket the HMI opens each second). The WebSockets live on the browser's main thread
(``web/ksphmi_pre.js``); the HMI's threads block on a condition variable as they would on a socket.

**The service** (``hmi-cpp/web/ksphmi_web.py``, Python 3.11+ standard library only: asyncio, ssl and a minimal RFC
6455 WebSocket) serves the bundle with ``Cross-Origin-Opener-Policy: same-origin`` and
``Cross-Origin-Embedder-Policy: require-corp`` (SharedArrayBuffer, needed by pthreads, exists only in such a
cross-origin isolated page, and only over HTTPS or on localhost) and bridges only the game's kRPC ports and the
context port, always to the game PC it chose itself (``KSPHMI_KRPC_ADDRESS`` from ``~/dev/run/ksphmi/env``, else
``[krpc] address`` of the HMI's settings; when that fails it broadcasts the context request on UDP 50002 like the
HMI). The game's kRPC settings stay as they are (TCP): its own "Protobuf over WebSockets" server is not used. A
self-signed certificate is made on first start in ``~/dev/run/ksphmi/web`` (``openssl``, 10 years, the Pi's names
and address): the browser asks once to accept it.

**Security model.** Every page gets a session cookie (``HttpOnly``, ``SameSite=Strict``, ``Secure``). On the RPC
connection the service decodes every kRPC ``Request`` and forwards it only when all its calls are read-only:
getters (``get_*`` / ``Class_get_*``), a fixed list of side-effect-free methods (orbit maths, positions,
``Vessel_Flight``, resources, ``Transform*``), the KSPHMI reports (``ShipReport``, ``MapView``, ``VesselWire``,
``VesselModel*``, ``Contracts``, ``Descent``, ``TerrainTile``, ``RemoteKeys``, ``MechJebReport``...) and
``KRPC.AddStream`` of such a call. Anything else (setters, staging, action groups, ``KSPHMI.Press``,
``KSPHMIFlight.SetThrottle`` / ``SetAxes`` / ``NudgeThrottle`` / ``MechJebAction`` / ``MechJebSet``, quicksave,
calls by numeric id, unknown services) is answered with a kRPC error ("read-only web session: ... refused") in
request order, never reaches the game and is logged (``refused KSPHMIFlight.SetThrottle from ADDRESS session
TAG``). The stream connection forwards nothing after its handshake; the context bridge forwards only the
``KSPHMI/1`` query. The READ-ONLY badge (top right) opens a PIN box; ``POST /api/unlock`` (same-origin JSON only)
compares the PIN with ``[web] pin`` (at least 4 characters) from ``~/dev/run/ksphmi/config.local.toml``, read at
every attempt; five wrong PINs from one address (IPv6: one /64), or 20 from all addresses together, lock unlocking
out for 5 minutes. A longer PIN is still the better defence: use 6 characters or more. A request the game's protobuf
could read differently from the filter (tags above 32 bits, repeated names or argument positions, no call at all, more
than 256 calls) ends the connection. Control is then unlocked for that
page's session only, for 120 minutes (``--unlock-minutes``) or until its badge is clicked again. Without a PIN on
the Pi, control can never be unlocked. Plain HTTP (``--no-tls``) is for tests on localhost only.

.. code-block:: toml

   # ~/dev/run/ksphmi/config.local.toml on the Pi
   [web]
   pin = "4711"

**Build, test, deploy.** The Emscripten SDK lives in ``build/emsdk`` (or ``$EMSDK``), installed once without root
(``git clone --depth 1 https://github.com/emscripten-core/emsdk.git build/emsdk && build/emsdk/emsdk install
latest && build/emsdk/emsdk activate latest``; about 1 GB). ``./ci build_hmi_web`` builds
``build/hmi-cpp-web`` (CMake with ``emcmake``, ``-fwasm-exceptions``, pthreads, ``--preload-file`` of
``config.toml``, the fonts and the BMP assets) and assembles ``build/hmi-web``. Measured 2026-12-04: ``ksphmi.wasm``
3.9 MB (1.4 MB gzip), ``ksphmi.data`` 63 MB (29 MB gzip; the service sends the ``.gz`` copies), ``ksphmi.js``
0.25 MB. A full 1280x800 frame takes 6 to 24 ms in wasm on the PC (Node, ``ksphmi.js --demo --bench``), 13 to 16 ms
at 1920x1080 to 2560x1600, plus the canvas copy: the configured 30 fps hold on a desktop browser; phones are slower.
``./ci test_hmi_web`` runs the service's tests (``tests/test_web_service.py``, also in ``ctest``: read-only
filter, refusal order, PIN, origin checks, bridged ports, static headers) and the whole chain without a browser:
kspsim, the service with ``--no-tls``, and ``ksphmi.js`` in Node (``web/node_run.js``) until it saves a screenshot
of the live flight (``build/hmi-web-test/web-e2e.png``). ``./ci deploy_hmi_web`` (interactive only, under the Pi's
deploy lock) copies the bundle to ``~/.local/share/ksphmi-web`` (previous one in ``ksphmi-web.prev``) and the service
to ``~/.local/lib/ksphmi-web``, and restarts ``ksphmi-web.service`` when it is enabled; ``--install`` installs and
enables the user unit the first time (``hmi-cpp/systemd/ksphmi-web.service``, like ``lgtv-web.service``; port
8443, the TV app keeps 8080 and the mailbox 50380). Then open ``https://<pi>.local:8443/``.

Real Chrome (2026-12-04): Windows Chrome, headless, driven over the DevTools protocol by the Windows Python (its
``--remote-debugging-port`` listens on Windows' own 127.0.0.1, which WSL cannot reach) shows the page's console,
exceptions, ``Module.ksphmiFrames`` and a screenshot; ``--screenshot`` alone with ``--virtual-time-budget`` showed
only the loading text. Errors (the HMI's ERROR lines, exceptions, an abort) appear in a red box on the page; the
loading text goes at the first frame.

Not covered yet: the GPU path (WebGL from a pthread needs OffscreenCanvas; frames are software), sound, touch
pinch zoom and resizing without a reload.


Pi screen source: GAME / SIMULATOR
----------------------------------

User decision (2026-12-04): the Pi's physical screen (``ksphmi.service``) follows either the game (the PC's kRPC
50000/50001, context UDP 50002 with discovery, KSP 2 Redux with ``source = "auto"``) or the simulator running on
the Pi itself (``kspsim-web.service``: ``127.0.0.1``, kRPC 50010/50011, context UDP 50012, no discovery). The
choice is made live, without restarting anything, with the **Pi screen: GAME / SIMULATOR** buttons on the
simulator's control page (``http://<pi>:8090/``, ``docs/simulator.rst``). Default: GAME.

.. code-block:: text

   kspsim control page :8090 --POST pi_screen--> kspsim writes ~/dev/run/ksphmi/source.toml   source = "sim"
   ksphmi SwitchSource (reads it every 0.5 s) --> starts the new target, then stops the old one
                                              --> writes ~/dev/run/ksphmi/source.applied (source, applied, pid)
   control page (every second)               <-- reads source.applied: "showing SIMULATOR" / "switching..."

* ``hmi-cpp/src/sourceswitch.cpp`` (``SwitchSource``) wraps the usual source. The control file comes from
  ``KSPHMI_SOURCE_FILE`` (set by ``ksphmi.service``; empty disables the switch), else ``source.toml`` next to a
  ``KSPHMI_LOCAL_CONFIG`` named ``config.local.toml``; desktops, tests and ``--address`` runs keep the plain source.
* A missing file means GAME; an invalid one keeps the current target (logged once). Each switch is logged
  (``Pi screen source: game -> sim (control file)``). The file lives in the Pi's private state, not the repository
  configuration, so the choice survives restarts of either service.
* **Commands never reach the wrong target**: keyboard commands, held keys and scene flags go only to the current
  target; a switch makes the new target current first, then stops the old one, dropping whatever it still had
  queued. Held keys are released on a switch.
* **Always visible**: while on the simulator every snapshot carries ``source_label = "SIMULATOR"``; every skin and
  scene draws an amber *SIMULATOR* badge at the top centre, and the waiting screen's server line reads
  ``SIMULATOR · kRPC 127.0.0.1:50010`` (the classic skin also says *Waiting for the simulator*).
* **Art never crosses over** (user, 2026-12-04: after a visit to the simulator its stand-in Kerbin stayed on the
  game's LINK SEARCH screen). In memory, ``Display`` keeps the body looks, detail looks, reliefs and game icons of
  one source only (``HeldLooks``, ``src/bodylooks.cpp``, keyed by ``source_label``): a switch drops them (logged as
  ``body looks and game art dropped: the source is now ...``) and every screen draws the bundled illustrations until
  the new source sends its own; within a source, looks are keyed by content hash and reliefs by terrain signature,
  so another game install replaces them. On disk, the simulator target (``KrpcSource::Options::cache_scope =
  "sim"``) caches in ``<dir>-sim`` beside the game's dirs (``~/.cache/ksphmi/looks-sim``, ``terrain-sim``,
  ``gameart-sim``, ``models-sim``): its art never replaces, nor is read as, the game's.
* The browser HMI's ``?game=sim`` is independent of this switch.


Interactive HMI and test app without the Pi
-------------------------------------------

Run both application windows on a Linux desktop, viewed in your browser::

   ./ci hmi_desktop

Open ``http://localhost:6080/vnc.html?autoconnect=true&resize=scale``. Wait for the initial build;
``docker logs -f ksphmi-desktop`` shows startup progress. The left window is the real kspsim test app;
the right window is the actual C++ HMI, with an SDL window on a virtual X11 screen.
The browser displays the desktop through noVNC, rather than reimplementing either app.

Use the test app's scenario buttons, scene selector, HMI skin selector, throttle, resources and manual
fields as usual. Both apps share container loopback: kRPC TCP 50300/50301, scene/skin context UDP 50002.
Discovery is disabled so the HMI stays connected to this simulator. No Arduino or real KSP is needed.
Only the browser port is published, bound to the host's loopback; no kRPC or VNC port is exposed.

The desktop is 3000x1800, scaled to the browser viewport. Use browser fullscreen or noVNC scaling options
for small labels. Move or resize either window with its title bar. Closing either app ends the container.
Logs are under ``build/hmi-container/<platform>/desktop``. Stop and restart after editing code::

   docker stop ksphmi-desktop
   ./ci hmi_desktop

If the desktop is already running, the command prints its URL and keeps the current session.
A new session copies the current source and rebuilds it. This is not hot reload. The desktop and automated
tests share a build directory: stop the desktop before running tests for the same architecture.
The container is removed when stopped; build outputs and logs remain on the host.

``./ci test_hmi_desktop`` exercises the actual Tk skin and throttle controls with both windows running,
checks that the C++ display selects the skin received over UDP and reads the changed throttle over kRPC.
It also checks the noVNC HTTP/WebSocket path to VNC. It runs without publishing browser ports, exits
automatically, and saves ``desktop/smoke.json``.
``tools/verify.py`` reports this result and whether it predates the relevant sources.


Testing without a Raspberry Pi (Docker)
---------------------------------------

Install and start Docker with Linux containers, then run from the repository root::

   ./ci test_hmi_container

This builds a Debian Bookworm environment (the Pi's Debian generation), compiles the actual C++ HMI,
runs all ctest suites and connects the executable to kspsim over loopback. SDL uses its dummy video
backend and software rendering: no display, Pi, Arduino or KSP is required. The source mount is read-only;
the test container has no external network. Only the image build downloads dependencies.

The default platform is ``linux/arm64``. On an ARM64 Mac this avoids CPU emulation; on an x86 PC Docker
needs ARM emulation support (included in Docker Desktop). For faster x86 development, or a 32-bit target::

   HMI_PLATFORM=linux/amd64 ./ci test_hmi_container
   HMI_PLATFORM=linux/arm/v7 ./ci test_hmi_container

Choose the architecture matching the Pi OS when checking ARM compatibility. Builds have separate caches
under ``build/hmi-container/linux-arm64`` (or ``linux-amd64`` / ``linux-arm-v7``). Inspect
``hmi-cpp-sim/flight.png``, ``hmi.log`` and ``kspsim.log`` there; ctest details are under
``hmi-cpp/Testing/Temporary``. A failing build or test makes the command fail.

This checks C++ logic, rendering and the real client wire protocol, including an ARM build when selected.
It does not reproduce the Pi kernel, firmware, systemd boot, physical framebuffer, display blanking or
hardware performance. Test those on the Pi when available. Container timings are not Pi performance
measurements. A full Raspberry Pi OS VM is an optional system integration environment, rather than a
requirement for everyday HMI development. Debian package and transitive Python versions are resolved at
image build time; this environment is repeatable tooling, not a bit-for-bit dependency lock.


Building on macOS
-----------------

With the Xcode command line tools and ``brew install cmake pkg-config sdl2 sdl2_ttf``, ``./ci hmi`` runs the
HMI full screen at the Mac display's native resolution (Esc or ``q`` quits; ``build_hmi`` names exactly these packages when one is missing). ``./ci hmi --demo`` displays simulated data without KSP. Run ``./ci test_hmi`` for native tests;
``./ci hmi --demo --screenshot build/hmi-macos-demo.png --size 1280x800`` saves an off-screen frame.
Native rendering falls back to macOS Arial Bold when the Linux fonts are absent; ``KSPHMI_FONT`` can
select the same font used on the Pi for visual comparisons. Executable-relative configuration lookup
uses the macOS API. Linux fbdev is unavailable on macOS and gives an explicit error; SDL and off-screen
output work. With a scaled Retina mode the size is the full-screen area macOS gives the app in backing
pixels (for example 2940x1846 for "looks like 1470x956" minus the notch band), drawn 1:1 with the
compositor; the boot-splash ready file is Linux only. For the simulator and HMI together in the browser, use ``./ci hmi_desktop``.


Building on this PC
-------------------

On Windows the HMI builds natively with MSYS2's UCRT64 toolchain. Install it once (PowerShell, then the
MSYS2 UCRT64 shell)::

   winget install MSYS2.MSYS2
   pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,SDL2,SDL2_ttf}

When ``C:/msys64/ucrt64/bin/g++.exe`` exists (``MSYS2_UCRT64`` overrides the prefix), ``./ci build_hmi``,
``./ci hmi`` and ``./ci test_hmi`` put ``C:/msys64/ucrt64/bin`` first on ``PATH`` (its compilers and the DLLs
``ksphmi.exe`` loads) and build with CMake and Ninja into ``build/hmi-cpp-win``. pacman may install
``sdl2-compat`` (the SDL2 API on SDL3) for ``SDL2``; the HMI uses only the SDL2 API and works on either.
MSYS2 ships no FreeSans: ``ksphmi`` falls back to ``C:/Windows/Fonts/arialbd.ttf`` unless ``KSPHMI_FONT`` is set,
and ``./ci`` sets it to the Pi's FreeSansBold when a WSL build has unpacked it into ``build/hmi-cpp-deps``.

The port keeps one source tree. ``net.hpp`` / ``net.cpp`` wrap the socket differences (Winsock started once,
``closesocket``, ``select`` for waits, millisecond ``SO_RCVTIMEO``, no ``SIO_UDP_CONNRESET`` errors on the
discovery socket); ``netinfo.cpp`` enumerates adapters with ``GetAdaptersAddresses``; the executable
directory comes from ``GetModuleFileNameW``. The Pi-only parts compile as stubs: ``--splash`` without
``--screenshot`` and the framebuffer fail with a clear message, output ``fbdev`` and ``auto`` draw through SDL,
the boot probes report no systemd and the ready file goes to ``%TEMP%``. CMake links ``ws2_32`` and ``iphlpapi``,
defines ``SDL_MAIN_HANDLED`` and strips ``SDL2main`` and ``-mwindows`` from ``sdl2.pc`` so ``ksphmi.exe`` and
the tests stay console programs with their own ``main``.

Without MSYS2 the same targets re-run themselves inside WSL (``./ci`` prints the install commands above).
Without root there, the SDL2 packages are unpacked into ``build/hmi-cpp-deps`` with ``apt-get download``
(Ubuntu 24.04 names). ``./ci test_hmi --sim`` also starts ``tools/kspsim --no-board --headless`` on
127.0.0.1:50300 and checks that the HMI follows the simulated vessel and saves a frame to
``build/hmi-cpp-sim/flight.png`` (needs ``python3`` with ``krpc`` and ``protobuf``; set ``KSPSIM_PYTHON`` to
choose the interpreter). That end-to-end run is Linux only: on Windows ``./ci test_hmi --sim`` runs the native
tests and then ``./ci test_hmi --sim`` inside WSL.

Tests (``hmi-cpp/tests``, ctest): ``core`` (formatting, Kepler solver, demo source, attitude quaternions and
burn time, label projection and limb fade, front-hemisphere clipping, inertial orbit geometry (RCS cannot move
the vessel ring), resource fractions, gauge geometry and layout, scene replies, discovery address filter and
broadcast, settings layers, protobuf values, the kRPC client against an in-process server, the handshake timeout,
reconnect discovery, launch-pad errors and recovery of temporarily rejected delta-v streams), ``render`` (off-screen layout checks: ten metric tiles below 40 %
of the height, text inside its tile, dials inside the resources panel, ORBIT and NavBall never drawing outside
their panels, apsis labels, facility views, the boot splash, the software frame time) and ``kiosk`` (the boot
file edit of ``setup-kiosk.sh`` and the unit files, when ``python3`` is found).

Orbit projection, orbit tracks and gauge geometry share the plain ``Point2`` coordinate type
from ``vec.hpp``. This avoids GCC ARM ABI compatibility notes for returned
``std::pair<double, double>`` values without disabling compiler diagnostics. Rebuild all
HMI targets together when changing this internal coordinate type.

Integer configuration fields reject non-finite, fractional and out-of-int-range values before
conversion; load errors identify the file and key. Clock telemetry outside the signed 64-bit
range displays ``--``. The core suite checks the exclusive 2^63 boundary and its previous
representable double; the render suite exercises extreme UT in both skins. To check casts
with GCC or Clang on a Linux host with the SDL development packages installed::

   cmake -S hmi-cpp -B build/hmi-ubsan -DCMAKE_BUILD_TYPE=Debug \
     -DCMAKE_CXX_FLAGS="-fsanitize=undefined,float-cast-overflow -fno-sanitize-recover=all" \
     -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=undefined,float-cast-overflow"
   cmake --build build/hmi-ubsan -j4
   ctest --test-dir build/hmi-ubsan --output-on-failure

Measured: about 9 ms per 2520x1680 flight frame on the PC (x86-64, WSL, software renderer).
``ksphmi --bench 20 --offscreen --size 2520x1680`` prints ``HMI_RENDER_MS`` without touching the screen;
``./ci verify`` runs it on the Pi (``hmi: Pi render budget``).


Commands
--------

==========================  ===========================================================================
``./ci hmi --demo``         Build the HMI and run it full screen on this computer with the simulated orbit
``./ci hmi``                Same against KSP on this PC (``--address`` for another one)
``./ci build_hmi``          Build into ``build/hmi-cpp`` (``build/hmi-cpp-win`` with MSYS2 on Windows)
``./ci test_hmi [--sim]``   Build and run ctest; ``--sim`` adds the run against ``tools/kspsim``
``./ci build_hmi_pi``       Cross-compile it for the Pi into ``build/hmi-cpp-pi`` (``./ci hmi_sysroot`` first)
``./ci deploy_hmi``         Cross-build, test the binaries on the Pi in ``~/.local/share/ksphmi.next``, install
                            them (``~/.local/bin/ksphmi``), restart the ``ksphmi`` user service, smoke test
``./ci smoke_hmi``          Smoke test of the running Pi HMI: no crash/restart, display sizes, first frame,
                            USR1 screenshots into ``build/hmi-logs/smoke-DATE/`` (exit 1 on FAIL)
``./ci install_hmi``        On the Pi itself: native build from its checkout, then the same steps as
                            ``deploy_hmi`` with local commands
``./ci build_hmi_web``      The HMI as WebAssembly into ``build/hmi-cpp-web``, the page bundle into ``build/hmi-web``
``./ci test_hmi_web``       The web service's tests and kspsim -> service -> wasm HMI in Node (a screenshot)
``./ci deploy_hmi_web``     Copy the web bundle and service to the Pi, restart ``ksphmi-web`` (``--install`` once)
``./ci hmi_logs [N]``       Last N lines of the service log on the Pi
``./ci hmi_audio_dump``     The Pi HMI's last 60 s of sound (SIGUSR2) as WAV into ``build/audio-dumps/``
``./ci verify``             ``hmi:`` lines: views and resources, local test build current, service state and
                            unit, kRPC address still this PC, screen, cursor, kiosk, Pi render budget
==========================  ===========================================================================

``build_hmi_cpp`` and ``test_hmi_cpp`` are old names of ``build_hmi`` and ``test_hmi`` and still work.
``ksphmi --demo --size 2520x1680 --screenshot out.png`` renders a frame without any window, which is how
screen changes are reviewed (``build/hmi-cpp-win/ksphmi.exe`` with ``C:/msys64/ucrt64/bin`` on ``PATH``
on Windows; inside WSL with the environment ``./ci`` sets up: ``hmi_env`` in ``ci``). ``--dual --screenshot
out.png`` writes both portrait canvases (``out-touch.png`` 1080x1920, ``out-main.png`` 1680x2520). Run renders with
an empty ``XDG_CACHE_HOME``: a cache filled by a game session puts game art into the picture, and game-derived images
are never committed. ``KSPHMI_SHOTS=DIR build/hmi-cpp/ksphmi_render_tests [filter]`` writes the states ``--demo``
cannot reach (facility cards, editor modes, docking states, touch sheets, ...).

**Layout audit** (visual QA 2026-12-05, ``docs/design-reviews/visual-qa-20261205.md``). The render test
``layout_audit_every_scene_keeps_texts_and_keys_inside_their_frames`` (filter ``layout_audit``) draws about a thousand cases (five skins at three landscape sizes, the main and touch portrait
canvases, the touch panel, the strip and sheet, popups) and fails on text off screen or cut, a legend outside its
key, a title off its band or tab, anything crossing a frame border, and overlapping keys or texts (about 50 s;
``KSPHMI_LAYOUT_CASE=substring``, ``KSPHMI_LAYOUT_REPORT=FILE``). Painters report what they draw through
``Canvas::Owned`` / ``Canvas::layout_box``; a new primitive must do the same, or the audit reads its lettering as an
overlap. It cannot see bars, needles or pictures: contact sheets of the renders are still reviewed by eye.
