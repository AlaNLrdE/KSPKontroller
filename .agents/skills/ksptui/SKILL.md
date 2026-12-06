---
name: ksptui
description: Building, running, testing and capturing ksptui, the terminal (TUI) variant of the HMI (hmi-cpp/src/tui_*.cpp, docs/tui.rst) - tiers t0-t3, golden frames, the --dump mode, Terminal.app captures and their gotchas. Use before any work on ksptui or when someone asks for terminal HMI screenshots.
---

## What it is (phase 1, 2026-12-06)

- `ksptui` links only `ksphmi_core` (no SDL): sources come from `DemoSource` / `make_game_source()` (sourceswitch.hpp,
  shared with ksphmi's `make_source`), values from `fmt`, `cautions`, `events`. Never duplicate flight logic in
  `tui_scenes.cpp`; add it to the core and call it from both HMIs.
- READ-ONLY: it never calls `Source::command` / `hold`. Commands are phase 2 and must reuse the HMI's gates.
- Never on the Pi's HMI screens (D8): SSH or a spare tty only, below ksphmi in priority (repo rule 11).
- Files: `tui_term` (raw mode, restore hooks, caps), `tui_cells` (buffer + diff encoder), `tui_gfx` (bars, braille,
  half blocks, big digits, dither, `convert()` per tier), `tui_input` (decoder), `tui_scenes` (layouts), `tui_main`.
  hmi-cpp keeps only `.cpp` in src/ and headers in include/ (verify): no `tui/` subfolders.

## Build, run, test

- `./ci build_hmi` builds it; `./ci tui --demo`, `./ci tui --sim` (kspsim headless on 127.0.0.1:50320/50321),
  `./ci tui` (the game). Log: `build/hmi-logs/ksptui.log` (stderr is redirected: the screen is the terminal).
- `./ci test_tui` = `ksptui_tests` + a `--dump` smoke; ctest runs it as `tui` in `./ci test_hmi` (and on the Pi
  during deploy_hmi's on-Pi tests).
- `ksptui --demo --dump 120x40 [--tier t0] [--scene 1]` prints a frame's text without a terminal: the quickest
  way to look at a layout. DECDHL rows show as `#3` / `#4` prefixes; big digits and full bar cells are
  background-coloured spaces, so they are invisible in a dump.
- Goldens: `hmi-cpp/tests/data/tui_<WxH>_<tier>.txt` (text + attribute map per scene; braille masked to `⠿`).
  Regenerate after an intended change: `KSPTUI_UPDATE_GOLDEN=1 build/hmi-cpp/ksptui_tests`, then read the diff.
  Any change of `DemoSource::sample` changes them too. Colours are not in the goldens (libm rounding differs across
  platforms); colour rules are separate tests.

## On the Pi (deploy_hmi ships it, 2026-12-06)

- `ci`: `HMI_PI_PROGRAMS="ksphmi ksptui"` drives every Pi build path (cross copy + ABI check, native `install_hmi`,
  the on-Pi fallback), the staging copy and the install loop; `ksptui_tests` is in `HMI_PI_TESTS`. Before the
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
