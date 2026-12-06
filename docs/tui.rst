Terminal HMI (ksptui)
=====================

``ksptui`` is the flight display in a terminal: macOS Terminal, a Linux or Raspberry Pi console over SSH, Windows
Terminal / PowerShell. It is a second executable in ``hmi-cpp/`` that links only ``ksphmi_core`` (no SDL), so it
reads the same sources as ``ksphmi`` (kRPC, KSP 2 Redux, the Pi's GAME / SIMULATOR switch, the demo) and formats
values with the same code (``fmt``, ``cautions``, ``events``). Everything is drawn with characters and escape codes
by its own small VT layer; there is no curses dependency. The design was approved on 2026-12-06 (decisions D1 to
D10 of the terminal HMI proposal).

Phase 1 is **read-only**: no command ever reaches the game. Commands (SAS, staging, throttle, warp) come in phase 2
behind the HMI's existing gates. ``ksptui`` never runs on the Pi's two HMI screens; on the Pi it is for SSH or a
spare tty only, at lower priority than ``ksphmi``.

Running it
----------

.. code-block:: bash

   ./ci tui --demo            # simulated orbit, no game
   ./ci tui --sim             # tools/kspsim headless on 127.0.0.1, read over kRPC
   ./ci tui                   # the game ([krpc] settings, discovery)
   ./ci test_tui              # golden frames and engine tests, no terminal needed

Options (``ksptui --help``): ``--tier t0|t1|t2|t3`` overrides the detected tier, ``--theme stock|phosphor|amber``,
``--scene N``, ``--no-motion`` (steady master caution), ``--hide-addresses`` (no IP address or host name on the
waiting screens; a build with ``-DKSPHMI_HIDE_ADDRESSES=ON`` always hides them), ``--seconds N``, ``--log FILE``
and ``--dump WxH`` (one frame as text, without a terminal). The log goes to a file because the screen is the
terminal: ``build/hmi-logs/ksptui.log`` with ``./ci tui``.

Keys: **F1** to **F9** pick a scene, **F10** quits; where F-keys do not arrive (some SSH clients, a VT100) press
**Esc** then a digit (**Esc 0** quits). **Ctrl+C** quits, **Ctrl+T** cycles the theme, **Ctrl+L** redraws. A mouse
click on the F-key bar picks that scene (SGR mouse reports, mode 1006).

Settings, in ``config.toml``:

.. code-block:: toml

   [tui]
   fps = 10            # 1-30; halved by itself while the output backs up (slow SSH), restored after 5 s
   theme = "stock"     # stock | phosphor | amber
   bell = false        # terminal bell when a master caution starts
   notify = false      # desktop notification (OSC 9 and OSC 777) when a master caution starts

Scenes
------

Phase 1 draws GLANCE (F1), INSTRUMENTS (F2) and the waiting screens (LINK SEARCH, LINK LOST, NOT IN FLIGHT, and the
SIMULATOR source's LINK SEARCH). ORBIT, MAP, COCKPIT, MECHJEB, DOCKING, CONTRACTS and CAMERAS show a "coming in
phase 2" panel.

* **GLANCE**: altitude, apoapsis and speed in a 3 x 5 big-digit font (background-coloured spaces, five rows; bold
  seven-segment digits in heavy box drawing, 3 x 3 cells, at 80 x 24 and for the side values; double-height DECDHL
  lines on the VT100). Half blocks are not used for digits: Terminal.app leaves a seam above the upper half, periapsis, time to node, delta-v left,
  fuel / EC / monopropellant / throttle bars, the master caution and the next two events.
* **INSTRUMENTS**: the NavBall in half blocks from the vessel's attitude quaternion and the navigation vectors
  (prograde, normal, radial, target, maneuver), altitude, flight tiles, resources with 1/8-cell bars and an EC trend
  sparkline, staging, a braille orbit thumbnail with the planned orbit dashed, NEXT EVENTS, the master caution and
  the SAS / RCS / switch / throttle state (read-only).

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

Pixel graphics (kitty graphics protocol, sixel) are phase 3.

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
``tui_input.*``        keys (xterm, VT100 PF, Linux console F-keys), Esc + digit, SGR mouse, probe answers
``tui_scenes.*``       themes, status and F-key bars, layouts, GLANCE, INSTRUMENTS, waiting screens
``tui_main.cpp``       the program: settings, source, frame loop, bell / notification, window title
=====================  =======================================================================================

Tests
-----

``ksptui_tests`` (``./ci test_tui``, also part of ``./ci test_hmi``) renders every phase 1 scene from a fixed demo
snapshot at each tier and both sizes and compares the text and the attribute map with
``hmi-cpp/tests/data/tui_<size>_<tier>.txt`` (braille cells are masked: their dots depend on floating-point rounding).
After an intended change, regenerate them with ``KSPTUI_UPDATE_GOLDEN=1 build/hmi-cpp/ksptui_tests`` and review
the diff. A change of the demo orbit (``DemoSource::sample``) also changes these files. Other tests cover the
encoder, the input decoder, the capability guess, colours per tier and address hiding.

Platforms
---------

* **macOS**: built with the HMI (``./ci build_hmi``); Terminal.app on macOS 26 takes 24-bit colour and DECDHL.
* **Linux / Raspberry Pi**: built with the HMI; ``./ci deploy_hmi`` installs it on the Pi (see `Raspberry Pi`_).
* **Windows**: the MSYS2 build makes ``ksptui.exe``; it needs a real console (Windows Terminal or the classic
  console, Windows 10 1809 or later for VT processing), not mintty. It switches the console to UTF-8 and VT
  input/output and restores both on exit.

Not yet checked on a device: the Pi's console, Windows, and terminals other than Terminal.app.

Raspberry Pi
------------

``./ci deploy_hmi`` (and ``./ci install_hmi`` on the Pi itself) ships ``ksptui`` with ``ksphmi``: the cross build
(``./ci build_hmi_pi``), or the slower build on the Pi without a cross compiler, makes ``ksptui`` and
``ksptui_tests``; both go to ``~/.local/share/ksphmi.next`` with the HMI's programs. Before anything is installed the
Pi runs ``ksptui_tests`` (the golden frames, from the staged ``tests/data``) and a smoke frame without a terminal,
``ksptui --demo --dump 80x24 --log /dev/null``, which must exit 0 and draw the F-key bar. Only when every test of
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
