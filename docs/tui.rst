Terminal HMI (ksptui)
=====================

``ksptui`` is the flight display in a terminal: macOS Terminal, a Linux or Raspberry Pi console over SSH, Windows
Terminal / PowerShell. It is a second executable in ``hmi-cpp/`` that links only ``ksphmi_core`` (no SDL), so it
reads the same sources as ``ksphmi`` (kRPC, KSP 2 Redux, the Pi's GAME / SIMULATOR switch, the demo) and formats
values with the same code (``fmt``, ``cautions``, ``events``). Everything is drawn with characters and escape codes
by its own small VT layer; there is no curses dependency. The design was approved on 2026-12-06 (decisions D1 to
D10 of the terminal HMI proposal).

Phase 1 drew the read-only scenes; phase 2 adds every flight scene and **commands** (SAS, switches, action groups,
throttle, warp, staging, abort, MechJeb), sent only when ``[tui] commands = true`` (see `Commands`_); phase 3 shows
the CAMERAS frames as pictures (see `Pictures`_).
``ksptui`` never runs on the Pi's two HMI screens; on the Pi it is for SSH or a spare tty only, at lower priority than
``ksphmi``.

Running it
----------

.. code-block:: bash

   ./ci tui --demo            # simulated orbit, no game
   ./ci tui --sim             # tools/kspsim headless on 127.0.0.1, read over kRPC
   ./ci tui                   # the game ([krpc] settings, discovery)
   ./ci tui --sim-host kspKontrollerPi.local   # the Pi's simulator (kspsim-web.service, kRPC 50010/50011)
   ./ci test_tui              # golden frames and engine tests, no terminal needed

Options (``ksptui --help``): ``--tier t0|t1|t2|t3`` overrides the detected tier, ``--theme stock|phosphor|amber``,
``--pictures auto|kitty|sixel|half|cells|off`` (CAMERAS, `Pictures`_),
``--scene N`` (1-9, 11 or a name), ``--demo-scene vab|sph|tracking`` (a demo facility screen), ``--no-motion`` (steady master caution), ``--hide-addresses`` (no IP address or host name on the
waiting screens; a build with ``-DKSPHMI_HIDE_ADDRESSES=ON`` always hides them), ``--seconds N``, ``--log FILE``
``--dump WxH`` (one frame as text, without a terminal) and ``--exec "CMD; CMD"`` (command lines run as if typed after
``:``; with ``--dump`` they run on the first flight sample and the frame is taken 1.5 s later, after the source sent
them). The log goes to a file because the screen is the terminal: ``build/hmi-logs/ksptui.log`` with ``./ci tui``.

**The game on another computer** (the usual case on the Mac: KSP runs on the gaming PC). ``[krpc] address`` is
``localhost`` by default and ``ksptui`` finds the game by discovery: a broadcast to UDP 50002 that only
**KSPSerialIO** answers, so the PC needs the plugin in its ``GameData`` and the game running. Without it (or on a
network that drops broadcasts) LINK SEARCH stays on ``kRPC at localhost:50000: Connection refused`` and the waiting
screen says ``Game on another PC? ./ci tui --address HOST``. Give the PC's LAN address or name in any of these ways:

.. code-block:: bash

   ./ci tui --address 192.168.1.20                    # this run only (disables discovery)
   KSPHMI_KRPC_ADDRESS=gaming-pc.local ./ci tui       # environment, as the Pi's ~/dev/run/ksphmi/env
   printf '[krpc]\naddress = "192.168.1.20"\n' > hmi-cpp/config.local.toml   # every run (not committed)

On the PC, kRPC must listen on **Any** address (``address = 0.0.0.0``, as ``tools/krpc/settings.cfg`` sets it), and the firewall must
let TCP 50000/50001 (and UDP 50002 for discovery) in from the LAN. When the address is right but refused, the
waiting screen says ``Refused? kRPC must listen on Any``.

**The Pi's simulator from another computer.** ``kspsim-web.service`` on the Pi (control page ``:8090``,
``docs/simulator.rst``) serves kRPC on **50010/50011** and the scene context on UDP 50012, not the game's
50000-50002, so neither discovery nor ``--address`` reaches it. ``--sim-host HOST`` connects to it there with the
same settings as the Pi screen's SIMULATOR choice (badge *SIMULATOR*, no discovery); the scenario is picked on the
control page. ``--sim-host`` and ``--address`` exclude each other. Commands still need ``[tui] commands = true``.

Keys: **F1** to **F9** and **F11** pick a scene, **F10** quits; where F-keys do not arrive (some SSH clients, a VT100)
press **Esc** then a digit (**Esc 0** quits) or type ``:scene vessel``. **Ctrl+C** quits, **Ctrl+T** cycles the theme,
**Ctrl+L** redraws, **:** opens the command line, **F12** held for a second arms STAGE / ABORT. The mouse (SGR
reports, modes 1000, 1002 and 1006) clicks the F-key bar, every ``[ button ]``, ``( )`` choice, ``[x]`` box and list
row, drags the throttle bar, and the wheel zooms ORBIT and MAP.

Settings, in ``config.toml``:

.. code-block:: toml

   [tui]
   fps = 10            # 1-30; halved by itself while the output backs up (slow SSH), restored after 5 s
   theme = "stock"     # stock | phosphor | amber
   bell = false        # terminal bell when a master caution starts
   notify = false      # desktop notification (OSC 9 and OSC 777) when a master caution starts
   commands = false    # game commands (SAS, staging, throttle, MechJeb); see "Commands"

Scenes
------

Every scene reads the same Snapshot as ``ksphmi``; the sources poll the cockpit switches, MechJeb, the contracts, the
map and docking data only while the matching scene shows (``Source::set_cockpit`` and the others, as ``ksphmi`` does).
Out of flight the waiting screens show (LINK SEARCH, LINK LOST, NOT IN FLIGHT, the SIMULATOR source's LINK SEARCH),
except the facility screens below.

* **GLANCE**: altitude, apoapsis and speed in a 3 x 5 big-digit font (background-coloured spaces, five rows; bold
  seven-segment digits in heavy box drawing, 3 x 3 cells, at 80 x 24 and for the side values; double-height DECDHL
  lines on the VT100). Half blocks are not used for digits: Terminal.app leaves a seam above the upper half, periapsis, time to node, delta-v left,
  fuel / EC / monopropellant / throttle bars, the master caution and the next two events.
* **INSTRUMENTS**: the NavBall in half blocks from the vessel's attitude quaternion and the navigation vectors
  (prograde, normal, radial, target, maneuver), altitude, flight tiles, resources with 1/8-cell bars and an EC trend
  sparkline, staging, a braille orbit thumbnail with the planned orbit dashed, NEXT EVENTS, the master caution and
  the SAS / RCS / switch / throttle state.
* **ORBIT** (F3): a braille plot of the orbit in its own plane (**i**), edge-on with the body's north up (**v**,
  side) or the body's moons and their orbits (**s**, system); the vessel, Ap / Pe labels, the maneuver node and the
  planned orbit dashed, the target and the closest approach, SOI encounters, moons off the plot as edge arrows with
  their distance. **+** / **-** / the wheel zoom, the arrows pan, **0** resets. Beside it ELEMENTS (with an
  altitude-over-one-period sparkline) and NODE, whose buttons open MECHJEB's Maneuver Planner and Node Executor.
* **MAP** (F4): the map report (``KSPHMIFlight.MapView``, or ``map_from_snapshot`` over kRPC) ray-cast into a
  half-block picture. Without KSP's live map camera (the demo, an older plugin) MAP shows **FIT VIEW**: its own
  camera above the vessel's orbit plane, far enough that the vessel's body and that orbit fill the panel (the body
  about two thirds of its height). With the camera (``KSPHMIFlight.MapCamera``) it starts in **FOLLOW GAME** and
  **f** toggles FREE; **←→** turn the view, **+** / **-** / the wheel zoom. Bodies use their real looks when the
  source sent them (held at runtime, never in the repository), else the game's map colour, lit by the Sun; the
  ground track over one period is a thin line of half-block pixels on the body. Orbit patches (planned ones dashed)
  are braille dots, drawn only off the bodies: a braille cell cannot also hold a half-block body. Vessel markers
  get labels beside them where they overlap no other label, marker or body centre (the active vessel and the
  target first); a vessel without room keeps its marker alone. The BODIES tree (click or **↑↓**) moves the view to
  a body; VESSELS lists the map's vessels.
* **COCKPIT** (F5): SAS with its ten modes (keys **1**-**0**, **t** toggles SAS), SYSTEMS check boxes (**r** RCS,
  **g** gear, **u** lights, **b** brakes, **p** panels, **a** antennas, plus radiators, bays, wheels, intakes, chutes),
  the ten action groups, THROTTLE · WARP (click or drag the bar, **z** full, **x** cut; the warp rates as radio
  buttons, **,** **.** **/**), STAGING · ABORT with the guard (LOCKED / ARMED and the F12 hold bar) and the next
  stage's parts, and the COMMAND LINE log. A control shows "sent" until the game confirms it and "rej" when it did
  not (``CockpitInput``).
* **MECHJEB** (F6): the nine modules on the left (click, or **↑↓** and **Enter**; **Tab** moves between the list and
  the page), the module page as a form from ``KSPHMIFlight.MechJebReport``: the STATUS line, ARM, flags as ``[x]``,
  numbers with ``[-]`` / ``[+]`` (**←→**) and a value field (**Enter** opens the keypad: digits, **.**, **-**,
  **Enter** sets, **Esc** cancels), choices and the ascent path with ``◂`` / ``▸``, and the actions as
  ``[ BUTTONS ]``. ENGAGE needs ARM first, in MechJebInput's 5 s window. Without MechJeb the page says why.
* **DOCKING** (F7): a braille crosshair (rings, axes, the target port as a plus, the steering error as a cross) and
  APPROACH (distance, closing speed against the safe speed with a bar, lateral offset and drift, yaw / pitch / roll,
  ALIGNED and ON AXIS boxes, TOO FAST).
* **CONTRACTS** (F8): the contracts by deadline (active first) with done / required counts and the countdown; the
  selected one (click or **↑↓**) shows its requirements as ``[x]`` done, ``[!]`` failed, ``[ ]`` open, indented by
  depth, and its rewards and penalties. Read-only: contracts are accepted in the game.
* **CAMERAS** (F9): what the vessel's cameras see, from the plugin's camera channel (synthetic frames with
  ``--demo``), as a picture (see `Pictures`_) with the vessel, the camera, the frame size, rate and age above it and
  the cameras listed under it (beside it at 80 x 24). **↑↓**, a click on a row or ``:camera next|prev|N`` picks the
  camera; that only changes which view the plugin renders, so it is never gated.
* **VESSEL** (F11, or ``:scene vessel``): the vessel wireframe (``KSPHMIFlight.VesselWire``) in braille, coloured by
  fuel left and slowly turning, a parts summary (active, dead, empty, the hottest part), RESOURCES and STAGES.
* **Facility screens** (out of flight, whatever the F-key): the VAB / SPH ship report (mass, cost, parts, crew, the
  stages with delta-v, TWR and burn) and the Tracking Station's fleet (vessels with type, body and Ap / Pe, decaying
  ones amber; funds, science, reputation and the active contracts). Both are read-only.

Layouts: every scene is designed for **80 x 24** (compact) and **120 x 40** (standard) and centred in larger windows;
below 80 x 24 a "terminal too small" screen says what is needed. The master caution is a program-driven 1 Hz
reverse-video toggle (not the terminal's blink attribute); ``--no-motion`` keeps it steady.

Tiers
-----

At start ``ksptui`` reads ``TERM``, ``COLORTERM``, ``TERM_PROGRAM`` and ``WT_SESSION``, then asks the terminal for
Device Attributes (DA1) and the synchronized-output mode (DECRQM 2026), waiting at most 200 ms. Each tier only
changes how things are drawn, never what is shown:

======  ===============  ==============================================================================
Tier    Typical           What it draws
======  ===============  ==============================================================================
t0      VT100, serial     ASCII and DEC Special Graphics lines, bold / reverse / underline, DECDHL hero line
t1      Linux console     16 colours (our VGA palette set with OSC P, restored on exit), Bayer-dithered
                          pictures, half-cell bars, no braille. Safe pairs only, since a user palette may
                          remap any index: colour as foreground on the default background (SGR 39 / 49),
                          title bar, selection and fills as reverse video, no dim, never fg index = bg index
t2      xterm-256color    256 colours snapped to the colour cube (the first 16 follow the user's profile)
t3      truecolor         24-bit colour; Terminal.app on macOS 26, iTerm2, Ghostty, kitty, WezTerm,
                          Windows Terminal
======  ===============  ==============================================================================

Pixel pictures (the kitty graphics protocol, sixel) are drawn only in CAMERAS (`Pictures`_). At T0 every symbol has an ASCII or DEC stand-in
(``◆`` and ``·`` from the DEC set, ``◇`` ``o``, ``★`` ``*``, arrows ``<`` ``>``), so no ``?`` reaches a VT100.

Pictures
--------

Phase 3 (2026-12-07) draws the CAMERAS frames. ``[tui] pictures`` (or ``--pictures``) chooses how; ``auto`` picks
the best the terminal offers:

=========  ==================================================================================================
Mode       How the frame is drawn
=========  ==================================================================================================
``kitty``  the kitty graphics protocol (kitty, Ghostty, WezTerm, Konsole): RGB scaled to at most 640 pixels wide,
           zlib-compressed, base64 in 4 KB chunks, image id 1 replaced in place for every new frame and deleted when
           the scene changes or the program quits. The terminal scales it to the picture's cells.
``sixel``  DEC sixel (iTerm2, foot, WezTerm, xterm ``-ti vt340``, mlterm): the 6 x 6 x 6 colour cube, run-length
           coded, sized from the cell size the terminal reports (``CSI 16 t``; 7 x 14 pixels a cell when it does not
           answer, so the image never spills out of its cells). A full redraw paints over it when the scene changes.
``half``   characters: ``▀`` half blocks, two pixels a cell (any t1-t3 terminal; dithered on the Linux console)
``cells``  characters: one background-coloured space a pixel. Gapless where half blocks leave seams between rows:
           **Terminal.app**, which has neither pixel protocol, gets this mode with ``auto``
``off``    no picture (the cameras are still listed); always at t0
=========  ==================================================================================================

``auto`` sends the kitty graphics query (a 1 x 1 image that is never stored) and ``CSI 16 t`` ahead of the DA1 probe
on t2 / t3 terminals other than Terminal.app, then uses kitty if it answered OK, sixel if DA1 lists attribute 4, else
``cells`` on Terminal.app and ``half`` elsewhere. Inside tmux or screen (``TMUX``, ``TERM=screen*`` / ``tmux*``) the
pixel protocols do not pass through, so ``auto`` stays with characters; force ``--pictures kitty`` if a passthrough is
set up. The log names the result (``pictures sixel (kitty graphics no, sixel yes, cell 9x18 px)``). A pixel picture is
sent only for a new frame, a moved area or a redraw (resize, **Ctrl+L**); the frame rate back-off applies to it as to
the cells. The phosphor and amber themes tint character pictures only.

Commands
--------

Phase 2 sends game commands through the HMI's own logic and the same ``Source::command`` queue as ``ksphmi``
(``tui_control.hpp``): COCKPIT controls through ``CockpitInput`` (ARM then STAGE inside its window, ABORT as two
presses), MechJeb settings and actions through ``MechJebInput`` (``KSPHMIFlight.MechJebSet`` / ``MechJebAction``),
the throttle as ``Command::SetThrottle`` (``KSPHMIFlight.SetThrottle``; KSP 2 Redux has no such key and drops it) and
warp N as steps of warp up / down. **Nothing is sent** unless:

* ``[tui] commands = true`` in the settings (off by default; the status bar says CMD ON / CMD OFF). It is separate
  from ``[input] hmi_shortcuts``, which only turns on ksphmi's own Ctrl shortcuts, so enabling one never enables
  the other;
* the source has a game link, the game is in flight, and the snapshot is fresh (under 3 s); a kerbal on EVA has no
  SAS, staging or throttle;
* the game side allows it: facility and KSP 2 Redux commands need their plugin opt-ins (``HmiSceneCommands = 1`` in
  ``config.xml``, Redux ``HmiCommands``). KSP 1 flight commands go over kRPC (the KSPHMIFlight service), which has
  no opt-in of its own yet: there ``[tui] commands`` and the kRPC connection are the only gates.

Otherwise the status line says why ("refused: commands are off ([tui] commands = false)") and nothing is
queued. Every send and every refusal is logged (``send: gear toggle (click)``, ``refused: ...``).

**STAGE and ABORT are LOCKED** until armed. Hold **F12** for one second where the terminal reports key releases (the
kitty keyboard protocol: kitty, Ghostty, WezTerm, foot, recent iTerm2; ``ksptui`` asks with ``CSI ? u`` and turns
event types on with ``CSI > 2 u``), or type ``STAGE`` / ``ABORT`` in capitals on the command line anywhere. The arm
lasts 5 s and one ``stage`` / ``abort`` (typed in lower case, or a click on ``[ STAGE ]``) uses it; then it locks
again. Terminal.app does not report releases: there only the typed word arms.

The **command line** (``:``) takes ``help``, ``clear``, ``sas [on|off|MODE]``, ``rcs`` / ``gear`` / ``lights`` /
``brakes`` / ``panels`` / ``antennas`` / ``radiators`` / ``bays`` / ``wheels`` / ``intakes`` ``[on|off]``,
``chutes``, ``ag N``, ``throttle N|full|cut|+N|-N``, ``warp 0-7|up|down|stop``, ``stage``, ``abort``, ``scene NAME``,
``view inertial|side|system``, ``zoom in|out|reset``, ``follow``, ``body N``, ``contract N`` and
``mj page|arm|flag|step|edit|set|choice|path|do ...``; several lines join with ``;``. **Tab** completes verbs and
their first word (again for the next candidate), **↑** / **↓** walk the history, **Esc** closes. Clicks run the same
lines (``sas prograde``, ``mj do ascent.engage``), so a click and a typed command are logged alike.

Screen engine
-------------

Scenes draw into a back buffer of cells (code point, 24-bit colours, attributes; ``tui_cells.hpp``). A drawn frame is
tinted for the mono themes, converted to the tier (``tui_gfx.hpp``) and compared with the front buffer: only changed
cells are written, cursor moves and SGR changes merged, as one ``write()`` per frame, wrapped in synchronized output
(``CSI ? 2026 h`` / ``l``) when the terminal answered for it. Start: alternate screen 1049, hidden cursor, mouse
modes 1000 and 1006. Exit, ``SIGTERM`` / ``SIGHUP``, a crash signal (``SIGSEGV``, ``SIGABRT``, ...), ``std::terminate``
or a closed Windows console restore everything. Resizes come from ``SIGWINCH`` (Windows: console buffer events and
a size check every frame) and redraw at once.

=====================  =======================================================================================
File                   Role
=====================  =======================================================================================
``tui_term.*``         raw mode, alternate screen, restore hooks, capability guess and probe (POSIX + Win32)
``tui_cells.*``        cell buffer, UTF-8, the diffing VT encoder
``tui_gfx.*``          eighth-block bars, sparklines, braille, half blocks, big digits, dithering, tier conversion
``tui_input.*``        keys (xterm, VT100 PF, Linux console F-keys, kitty), Esc + digit, SGR mouse, probe answers
``tui_scenes.*``       themes, status and F-key bars, command line row, layouts, GLANCE, INSTRUMENTS, waiting
``tui_draw.hpp``       the scenes' drawing helpers: the layout ``Area``, buttons and click targets (``Hit``)
``tui_orbit.cpp``      ORBIT and DOCKING
``tui_map.cpp``        MAP
``tui_panels.cpp``     COCKPIT, MECHJEB, CONTRACTS, VESSEL, CAMERAS and the facility screens
``tui_control.*``      commands: the guard, the gate, command line parsing and completion, keys, the Controller
``tui_main.cpp``       the program: settings, source, frame loop, bell / notification, window title
=====================  =======================================================================================

Tests
-----

``ksptui_tests`` (``./ci test_tui``, also part of ``./ci test_hmi``) renders every scene (ORBIT in its three views,
COCKPIT with an armed guard, the MECHJEB form, the command line open, the VAB and Tracking Station screens) from
fixed demo snapshots at each tier and both sizes and compares the text and the attribute map with
``hmi-cpp/tests/data/tui_<size>_<tier>.txt`` (braille cells are masked: their dots depend on floating-point rounding).
After an intended change, regenerate them with ``KSPTUI_UPDATE_GOLDEN=1 build/hmi-cpp/ksptui_tests`` and review
the diff. A change of the demo orbit (``DemoSource::sample``) also changes these files. Other tests cover the
encoder, the input decoder (kitty key events, mouse motion), the capability guess, colours per tier, address
hiding, and the commands: the guard's hold and time-out, the gate's refusals (nothing queued with commands off),
STAGE / ABORT locked until armed, command line parsing, completion and history, throttle / warp / action group
commands and the click targets a frame registers.

``./ci tui --sim --commands --exec "throttle 60" --dump 120x40`` proves the path to kspsim without a terminal
(``--commands`` writes ``[tui] commands = true`` into the simulator's settings file): the frame shows the
throttle at 60 % and ``build/hmi-logs/ksptui.log`` the ``send:`` line. Without ``--commands`` the same run is refused.

Platforms
---------

* **macOS**: built with the HMI (``./ci build_hmi``); Terminal.app on macOS 26 takes 24-bit colour and DECDHL.
* **Linux / Raspberry Pi**: built with the HMI; ``./ci deploy_hmi`` installs it on the Pi (see `Raspberry Pi`_).
* **Windows**: the MSYS2 build makes ``ksptui.exe``; it needs a real console (Windows Terminal or the classic
  console, Windows 10 1809 or later for VT processing), not mintty. It switches the console to UTF-8 and VT
  input/output and restores both on exit.

Not yet checked on a device: the Pi's console, Windows, terminals other than Terminal.app, the F12 hold in a kitty
protocol terminal, and the commands against the real game (they were checked against kspsim).

Raspberry Pi
------------

``./ci deploy_hmi`` (and ``./ci install_hmi`` on the Pi itself) ships ``ksptui`` with ``ksphmi``: the cross build
(``./ci build_hmi_pi``), or the slower build on the Pi without a cross compiler, makes ``ksptui`` and
``ksptui_tests``; they go to ``~/.local/share/ksphmi.next`` with the HMI's programs (``ksptui_tests`` only in the full
test tier of a major release, ``./ci deploy_hmi --full``; :doc:`building` "Pi test tiers"). Before anything is
installed the Pi runs a smoke frame without a terminal, ``ksptui --demo --dump 80x24 --log /dev/null``, which must
exit 0 and draw the F-key bar, and in the full tier ``ksptui_tests`` (the golden frames, from the staged
``tests/data``). Only when every test of
both programs passes does ``ksptui`` replace ``~/.local/bin/ksptui`` by rename, the previous one kept as
``ksptui.prev`` (as ``ksphmi`` and ``ksphmi.prev``); a ksptui failure stops the deploy before the install and leaves
both installed programs untouched. The tests run at nice 15 and the idle I/O class like the HMI's.

``ksptui`` is **not a service**: no unit, no autostart, nothing starts it. ``ksphmi.service`` keeps the first
priority on the Pi (repo rule 11). ``./ci smoke_hmi`` (also the end of a deploy) draws one ``--dump`` frame of the
installed ``ksptui`` at nice 15 and reports ``PASS ksptui --dump frame``, or a WARN when it is missing or fails; a
ksptui problem never fails the HMI's smoke test.

Run it by hand, never on the HMI screens (``ksphmi`` owns both HDMI outputs; do not switch them to a text console):

.. code-block:: bash

   ssh -t ksphmi .local/bin/ksptui --demo         # the demo, no game
   ssh -t ksphmi ksptui                           # when ~/.local/bin is on the PATH of SSH commands
   # the same game and GAME / SIMULATOR switch as the HMI (its kRPC address and private settings):
   ssh -t ksphmi 'set -a; . ~/dev/run/ksphmi/env; KSPHMI_LOCAL_CONFIG=~/dev/run/ksphmi/config.local.toml nice .local/bin/ksptui'

``-t`` is required: without a terminal ``ksptui`` only prints how to run it. Started bare, it reads
``~/.local/share/ksphmi/config.toml`` (found from ``<bin>/../share/ksphmi``) and finds the game by discovery; the
last line adds the HMI's ``~/dev/run/ksphmi/env`` and ``config.local.toml``. ``nice`` keeps it below ``ksphmi``.
Its log goes to the temporary folder unless ``--log FILE`` is given. Over SSH the tier follows the computer's
terminal (``TERM``, the probe). On the Linux console of a spare tty (a serial console, or a screen the HMI does not
use) ``TERM=linux`` selects **t1**: 16 colours with its own VGA palette (OSC P, restored on exit), half-cell bars,
no braille, F-keys from the console's own sequences (or **Esc** then a digit).
