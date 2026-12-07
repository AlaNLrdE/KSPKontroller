---
name: ksptui
description: Building, running, testing and capturing ksptui, the terminal (TUI) variant of the HMI (hmi-cpp/src/tui_*.cpp, docs/tui.rst) - tiers t0-t3, golden frames, the --dump mode, Terminal.app captures and their gotchas. Use before any work on ksptui or when someone asks for terminal HMI screenshots.
---

## What it is (phases 1 and 2, 2026-12-06)

- `ksptui` links only `ksphmi_core` (no SDL): sources come from `DemoSource` / `make_game_source()` (sourceswitch.hpp,
  shared with ksphmi's `make_source`), values from `fmt`, `cautions`, `events`. Never duplicate flight logic in
  `tui_scenes.cpp`; add it to the core and call it from both HMIs.
- Commands (phase 2) leave only through `Controller` (`tui_control.*`) -> `take()` -> `Source::command`, via the
  core's `CockpitInput` / `MechJebInput` (never a new Command path in a scene). Gate: `[tui] commands` (separate from `[input] hmi_shortcuts` since 2026-12-06), a
  fresh flight snapshot, no EVA (`gate_refusal`); STAGE / ABORT need the `Guard` (F12 held 1 s with kitty key
  releases, or the word typed in capitals; 5 s, one use). `Command::SetThrottle` (percent) was added to the core
  for `throttle N`; `warp N` is steps of WarpUp / WarpDown (`warp 0` = WarpStop). Scenes never send: they register
  `Hit`s (command lines) through `Area::button` / `Area::drag`, and the program runs them.
- Scene files: `tui_orbit.cpp` (ORBIT, DOCKING), `tui_map.cpp` (MAP, ray-cast through `MapProjector`),
  `tui_panels.cpp` (COCKPIT, MECHJEB, CONTRACTS, VESSEL, CAMERAS, facility screens), shared helpers in `tui_draw.hpp`.
  The source polls cockpit / MechJeb / contracts / map / docking only while that scene shows (`scene_polls` in
  `tui_main.cpp`), as ksphmi does.
- Never on the Pi's HMI screens (D8): SSH or a spare tty only, below ksphmi in priority (repo rule 11).
- Files: `tui_term` (raw mode, restore hooks, caps), `tui_cells` (buffer + diff encoder), `tui_gfx` (bars, braille,
  half blocks, big digits, dither, `convert()` per tier), `tui_input` (decoder), `tui_scenes` (layouts), `tui_main`.
  hmi-cpp keeps only `.cpp` in src/ and headers in include/ (verify): no `tui/` subfolders.

## Build, run, test

- `./ci build_hmi` builds it; `./ci tui --demo`, `./ci tui --sim` (kspsim headless on 127.0.0.1:50320/50321),
  `./ci tui` (the game). Log: `build/hmi-logs/ksptui.log` (stderr is redirected: the screen is the terminal).
- `./ci test_tui` = `ksptui_tests` + a `--dump` smoke; ctest runs it as `tui` in `./ci test_hmi` (on the Pi only
  in deploy_hmi's full set, `--full`; the quick set keeps the `--dump` smoke, rule 13).
- `ksptui --demo --dump 120x40 [--tier t0] [--scene 1]` prints a frame's text without a terminal: the quickest
  way to look at a layout. DECDHL rows show as `#3` / `#4` prefixes; big digits and full bar cells are
  background-coloured spaces, so they are invisible in a dump.
- Goldens: `hmi-cpp/tests/data/tui_<WxH>_<tier>.txt` (text + attribute map per scene; braille masked to `⠿`).
  Regenerate after an intended change: `KSPTUI_UPDATE_GOLDEN=1 build/hmi-cpp/ksptui_tests`, then read the diff.
  Any change of `DemoSource::sample` changes them too. Phase 2 cases run through a `Controller`
  (`ctl.update(&s, scene, 1000)`); the test snapshot pins `map_at`, drops `body_looks` (no game art) and uses
  `embedded_vessel_wire()` so the frames do not depend on the cache or the app directory.
- Prove commands without a terminal or the game: `./ci tui --sim --commands --scene cockpit --exec "throttle 60;
  STAGE; stage" --dump 120x40` (`--commands` writes `[tui] commands = true` into the sim settings). In
  `--dump` mode stderr is NOT redirected: the `send:` / `refused:` lines come out on stderr; kspsim's log is
  `build/hmi-logs/kspsim-tui.log`. `--exec` waits for the scene's data (cockpit, MechJeb) before it runs: a MechJeb
  line run right after `scene mechjeb` finds no report yet ("no MechJeb data"), so start with `--scene mechjeb`.
  kspsim answers `Control.ActivateNextStage` since 2026-12-06; the TUI's stage list updates a few seconds later
  (the stages are polled slowly), so check kspsim's log line `stage (kRPC ActivateNextStage)`.
 Colours are not in the goldens (libm rounding differs across
  platforms); colour rules are separate tests.

## On the Pi (deploy_hmi ships it, 2026-12-06)

- `ci`: `HMI_PI_PROGRAMS="ksphmi ksptui"` drives every Pi build path (cross copy + ABI check, native `install_hmi`,
  the on-Pi fallback), the staging copy and the install loop; `ksptui_tests` is in `HMI_PI_TESTS_FULL` (rule 13). Before the
  install the Pi runs `HMI_TUI_SMOKE` on `./build/ksptui` (`--demo --dump 80x24 --log /dev/null`, stdin
  /dev/null, nice 15; must exit 0 and contain `INST`, F2's label). A failure leaves ksphmi and ksptui untouched.
- Installed as `~/.local/bin/ksptui` (`ksptui.prev` kept). No unit, nothing starts it (rule 11); verify's
  `tui: shipped to the Pi` and `tools/test_ci_deploy.py` guard that. `./ci smoke_hmi` adds a WARN-only
  `@@ksptui` line.
- Run: `ssh -t ksphmi .local/bin/ksptui` (`-t` is required; plain `ksptui` only if `~/.local/bin` is on the PATH of
  SSH commands). Bare it reads `~/.local/share/ksphmi/config.toml` via `<bin>/../share/ksphmi` and discovery; for
  the HMI's endpoint and GAME/SIMULATOR switch: `set -a; . ~/dev/run/ksphmi/env;
  KSPHMI_LOCAL_CONFIG=~/dev/run/ksphmi/config.local.toml nice .local/bin/ksptui`. Never on the HMI screens. Never
  write the Pi's address or user anywhere (rule 12): only `ssh ksphmi`.
- Not yet run on the real Pi (2026-12-06): the first deploy_hmi with ksptui is the first aarch64 run of its goldens
  (`-ffp-contract=off` is global, so FMA should not change them).

## Phase 3: pictures (2026-12-07)

- `tui_pixels.*`: CAMERAS frames as kitty graphics (image id 1, replaced per frame, deleted on scene change /
  quit), sixel (6x6x6 cube), `half` blocks or `cells` (bg spaces; Terminal.app via `auto`), `off` at t0.
  `[tui] pictures` / `--pictures`. render() never emits pixels: CAMERAS sets `View::picture` (absolute cells,
  blank under the image) and `picture_output()` in tui_main appends the escape after the cells, between
  DECSC/DECRC. The kitty query + `CSI 16 t` go before DA1 in `Terminal::probe(extra)`.
- Camera choice: `Ui::camera_step` / `camera_pick` (`:camera next|prev|N`, arrows, row clicks) applied to the
  feed in `flush`. Goldens use `fixed_cameras()` (integer pixels, no libm) so they match on every platform.
- Check without kitty: xterm under Xvfb does sixel: `xterm -u8 -ti vt340 -xrm 'XTerm*decTerminalID: vt340'
  -xrm 'XTerm*numColorRegisters: 256'` (+ `LANG=C.UTF-8`, else box lines show as `â`), `import -window root`.
  Kitty output: capture with `script -q -c '... --pictures kitty --seconds 3'` and decode the APC chunks
  (base64, zlib) to s*v*3 bytes.

## The game on another computer (2026-12-06)

- `[krpc] address` defaults to `localhost`; the game is found only by discovery (UDP 50002 broadcast that only
  KSPSerialIO answers). A PC without KSPSerialIO in GameData (or KSP not running) leaves LINK SEARCH on
  `kRPC at localhost:50000: Connection refused` (the Mac, 2026-12-06). Fix: `./ci tui --address HOST`,
  `KSPHMI_KRPC_ADDRESS=HOST`, or `[krpc] address` in the ignored `hmi-cpp/config.local.toml`; kRPC on the PC must
  listen on 0.0.0.0. The waiting screen prints the matching hint (docs/tui.rst "The game on another computer").
- The Pi's web simulator (http://kspKontrollerPi.local:8090/) is kRPC 50010/50011, context 50012: reach it with
  `./ci tui --sim-host kspKontrollerPi.local` (`make_simulator_source`, label SIMULATOR), never `--address`.

## Tiers and terminal facts

- t0 VT100 (DEC graphics via the `DECGFX` attribute, DECDHL lines, reverse video), t1 Linux console (VGA palette set
  with OSC P and restored with OSC R, Bayer dither, no braille), t2 256 colours snapped to the cube 16..255 (the
  first 16 follow the user's profile), t3 truecolor. `--tier` overrides the guess.
- Guess: TERM vt100/linux, COLORTERM, WT_SESSION, TERM_PROGRAM (Apple_Terminal is t3 only from Darwin 25 = macOS 26).
  The probe sends DECRQM 2026 + DA1 and waits up to 200 ms for the DA1 answer.
- Terminal.app (macOS 26): truecolor ok, DECDHL ok, `█` leaves seams between rows (so full cells are
  background-coloured spaces), the 16 ANSI colours follow the user's profile.
- Real captures of 80c0206 (2026-12-06): `▀`/`▄` pairs also leave seams, so 3-row big digits read "80.000" as
  "AN.NNN"; `halfblocks()` draws a cell with both halves the same colour as a background-coloured space and keeps
  `▀`/`▄` for half-on cells. That was not enough: the `▀` glyph does not start at the cell top in Terminal.app,
  so half-block digits always show seams. The 3-row font is now seven segments in heavy box drawing (`segments()`
  in `tui_gfx.cpp`; light lines at t1, DEC lines at t0); never draw text-like shapes with half blocks. At t1 a user palette made the status bar fg == bg (text invisible) and dim unreadable:
  `convert()` now uses only safe pairs (`DEFFG`/`DEFBG` attributes = SGR 39/49, reverse video for highlights and
  fills, no dim); the test `sixteen_colour_tier_never_pairs_a_colour_with_itself` guards it.
- T0 maps every non-ASCII symbol through `dec_line()` / `ascii_map()` in `tui_gfx.cpp`; an unmapped one prints `?`.
  Add the mapping when a scene uses a new symbol (check: `--tier t0 --dump` and `grep -c '?'`).
- Text dumps hide colour: a half-block picture whose two halves are equal is a background-coloured space, so a MAP
  body looks empty in `--dump` (it is not). Look at the attributes or a real capture before "fixing" it.
- MAP (2026-12-06 capture review): never follow `MapReport::camera` when there is no live `Snapshot::map_camera`
  (the demo's report camera sits far out, so the body was a dot). `map_fit_pose` fits the body plus the vessel's
  orbit. Braille and half blocks cannot share a cell: draw the body, mark its cells, put braille dots only off
  them (test the cell of the ROUNDED dot, as `Braille::dot` rounds), then draw markers and labels last, since
  `Braille::blit` fills every blank cell, the spaces inside a label included. `LabelPlacer` lives in the SDL
  `ksphmi_ui` library (canvas.hpp), so ksptui uses its own cell collision check.
- Kitty keyboard protocol: probe with `CSI ? u` (answer `CSI ? flags u` sets `Caps::kitty_keys`), push with
  `CSI > 2 u` (event types: F12 release is `CSI 24;1:3~`), pop with `CSI < u` on every restore path. Terminal.app
  does not answer, so F12 cannot be held there: the typed word arms instead.
- Scoped `Rgb`: `ksphmi::Rgb` (SDL side) and `ksphmi::tui::Rgb` both exist; a file with both `using namespace`
  directives must write `tui::Rgb`.
- Braces: `for (auto [dx, dy] : {std::pair{0, 0}, {1, 0}})` does not compile (no initializer_list deduction);
  use a constexpr array.

## Capturing real Terminal.app windows (Mac)

1. Build first; captures use synthetic data only (`--demo`, `--demo-waiting`) and `--hide-addresses`; never a real
   LAN address or host name.
2. `osascript -e 'tell application "Terminal" to do script "cd <worktree> && ./build/hmi-cpp/ksptui --demo
   --hide-addresses --seconds 12; exit"'`, then set `number of columns` / `number of rows` of that window (120x40 or
   80x24) and read its `id`; find the window whose tabs contain the returned tab rather than trusting `window 1`.
3. `screencapture -o -x -l <window id> out.png`, then crop the 64 px title bar (PIL: `im.crop((0, 64, w, h))`).
4. **Check `~/.zshrc` first** (2026-12-06): the user's `.zshrc` starts `bmbdesk` (a full-screen TUI) in every new
   interactive Terminal window unless `BMBDESK_LAUNCHED` or `CLAUDECODE` is set. `do script` then types the command
   into bmbdesk instead of the shell (its keys rename, trash, ...). Do not use `do script` while that is in place;
   ask the user to run the capture command themselves or to allow a way around it. Do not kill the user's processes.
