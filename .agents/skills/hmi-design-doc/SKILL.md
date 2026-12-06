---
name: hmi-design-doc
description: Rendering every HMI screen in every skin without the game and turning them into a design document (Markdown + HTML + PDF) for designers or an AI design reviewer. Use when someone asks for HMI screenshots, a gallery, a design review package, or to regenerate /Users/alan/Claude_Designs on the Mac.
---

## What exists (2026-12-04, build 99384d8)

The first design document lives OUTSIDE the repo, on the Mac, in `/Users/alan/Claude_Designs/` (`README.md`
there). It has 424 renders (5 skins x ~85 screens + 6 splash states), a manifest with the exact command behind
each image, four chapters (`drafts/`), hand-written parts (`parts/`: intro, issues found, reviewer brief) and
the tools that rebuild everything:

1. `tools/render_all.sh` (about 9 min at JOBS=8; repo path at the top),
2. `python3 tools/redact_address.py` (hides the display's LAN address, see below),
3. `python3 tools/assemble.py` (joins parts + drafts, maps image placeholders to renders, gallery, index),
4. `python3 tools/build_doc.py` (stdlib Markdown subset -> `design.html`, then headless Chrome -> `design.pdf`).

Never commit renders to the repo: they are large, and some states may carry game art if made from a live session.

## Rendering without the game

* Target the Pi's screens: `--dual` (two portrait canvases, below) since the Pi drives two monitors; one landscape
  screen (a Pi with one monitor, desktops): `--size 2520x1680` with `--screenshot` (off-screen = SDL software renderer, as on the Pi).
  `--screenshot` never shows GPU-renderer differences; for those use the live SIGUSR1 shot (raspberry-pi-hmi skill).
* Always `XDG_CACHE_HOME=<empty dir>` and `--no-audio`: both binaries read the cache first, and a cache filled by a
  real session puts game art (planet colour maps, icons, meshes) into the renders.
* Flight scenes: `ksphmi --demo --skin S --flight-scene X` (instruments, cameras, cockpit, mechjeb, orbit, docking,
  vessel, contracts, map). Extra demos: `--demo-eva`, `--demo-tracking`, `--demo-descent` (opens on INSTRUMENTS
  with the DESCENT panel), `--demo-cameras N`; sub-states: `--orbit-side`, `--orbit-system`, `--mechjeb-page P`,
  `--vessel-mode`, `--vessel-3d on` (`auto` is off with the software renderer), `--map-camera`.
* `--demo` raises popups on a timer: REQUIREMENT MET about 2-7 s, CONTRACT COMPLETED about 7-17 s. Use
  `--seconds 1.5` or `--seconds 19` for clean frames, 3 or 9 to capture a popup on purpose.
* States `--demo` cannot reach (waiting, no vessel, stale + cautions, facility cards, VAB reports, editor modes,
  docking states, MechJeb keypad/sheet 2, map camera states): `KSPHMI_SHOTS=DIR build/hmi-cpp/ksphmi_render_tests
  [name-substring]` writes them for every skin in about 70 s, no rebuild. It takes ONE substring filter. Some
  writers are fixed at 1920x1080 or 1260x840; record the real size. `instrument_review` writes `SKIN_vab.png` and
  `vab_review` overwrites it: run `instrument_review_screenshots_on_request` alone into its own folder.
* Splash: `ksphmi --splash --screenshot F --size 2520x1680 --splash-state system|network|offline|hmi|ready|failed`.
* ksphmi's PNGs are stored almost uncompressed (about 12.7 MB at 2520x1680): recompress losslessly (Pillow
  `save(optimize=True)` about 0.4 MB, `sips -s format png` about 0.5 MB) and check pixels are unchanged.
* Run `ksphmi` from its build folder (`cd build/hmi-cpp`): fonts load from `./assets` relative to the working
  directory, so a copy elsewhere (e.g. a "before" binary in a scratch folder) falls back to a plain background.
  Keep a before binary as `build/hmi-cpp/ksphmi-before` instead. Before/after captures of one fix, 2026-12-05:
  `/Users/alan/Claude_Designs/proposals/p1/followup/<skin>/{before,after}-*.png`.
* zsh does not split flags kept in a variable: loops over flag sets fail silently; write them as a bash script.
* Re-rendering a branch after merging main (2026-12-05, P2 on e1aea28): copy `proposals/p2/tools/render_set.sh` and
  `extra.sh`; their second size is 1280x800 (16:10), so swap in 1600x1200 when a 4:3 set is asked for, and drop the
  ksp1 `KSPHMI_GAME_ART` block when "no game art" must also exclude the synthetic atlas. Build out of tree with
  `-DKSPHMI_HIDE_ADDRESSES=ON` so waiting/no-vessel frames carry no address (no redaction step needed).
  ~480 images, ~680 MB, about 6 min at JOBS=7. Output is `OUT/full/<skin>/` + `OUT/preview/<skin>/`.
* A short re-render of a few scenes (2026-12-05, P2 on 8ac8d8e, `proposals/p2/onmain2/`): `proposals/p2/tools/render_onmain2.py WORKTREE OUT` renders INSTRUMENTS, ORBIT, MAP VIEW (follow), DESCENT and
  DESCENT in ORBIT for 5 skins x 2520x1680 / 1920x1080 / 1600x1200 (75 PNGs, 83 MB, ~4 min at 6 jobs) straight into
  `OUT/<skin>/<screen>-<size>.png` + manifest.json, from the worktree's own `build/hmi-cpp/ksphmi` (no address
  screens, so no hidden-address build), temp files removed as it goes. `timeout` does not exist on macOS.
* On the Mac, `python3 tools/verify.py` FAILs `sim: tests` with "module 'krpc' has no attribute 'connect'" when the
  system Python lacks the kRPC client: an environment gap, not the branch (all `./ci test_hmi` ctests still pass).
* Text-size census (2026-12-05, S-001/S-002): text sizes are nominal (cap = 0.47-0.50 x size, Crimson Pro 0.40;
  `type_ramp` in canvas.hpp). To list every string drawn below a size, patch `Canvas::text` locally (not committed)
  to `fprintf(stderr, ...)` size units, px, face and string when an env var is set, build into a scratch build dir,
  revert the source, and run `ksphmi --demo --flight-scene X --seconds 1.5 --screenshot F` per skin/scene. Steampunk
  and Apollo letter tracked labels one glyph per call, so group by position; VAB/facility states need the render tests.

* Rendering on the PC (WSL/Linux, 2026-12-05): `./ci build_hmi` unpacks SDL2 into `build/hmi-cpp-deps`; run
  `build/hmi-cpp/ksphmi` (from that folder) with `LD_LIBRARY_PATH=<deps>/root/usr/lib/x86_64-linux-gnu:<same>/pulseaudio`,
  `KSPHMI_FONT=<deps>/root/usr/share/fonts/truetype/freefont/FreeSansBold.ttf`, `SDL_VIDEODRIVER=dummy
  SDL_AUDIODRIVER=dummy`, a fresh `XDG_CACHE_HOME` per run and an absolute `--screenshot` path; 240 frames (5 skins x
  16 scenes x 3 sizes) take about 40 s with `xargs -P 12`. The same env runs `ksphmi_render_tests` directly (one
  substring filter) in about a minute. `montage -tile 4x -geometry 480x` makes per-skin contact sheets to review.
* Layout audit (visual QA 2026-12-05, docs/design-reviews/visual-qa-20261205.md): `ksphmi_render_tests layout_audit`
  draws ~1000 cases (5 skins x 3 landscape sizes, main / touch portrait, touch panel, strip / sheet, popups) and fails
  on text off screen or cut, a legend outside its key, a title off its band / tab, anything crossing a frame border or
  straddling a title band, overlapping keys or texts (~50 s). `KSPHMI_LAYOUT_CASE=substring` and
  `KSPHMI_LAYOUT_REPORT=FILE`. A new painter primitive must report itself: `Canvas::Owned own(c, {LayoutBox::Frame
  | Key, rect, band, label_area, title})` around its lettering, `c.layout_box({LayoutBox::Cover, r})` for anything
  opaque drawn over earlier content (popup, plate, lit face), or the audit reads art-then-live legends as overlaps.
  It cannot see bars, needles or pictures: keep reading contact sheets (one reviewer agent per skin family found 60+
  items the audit cannot see). Split a mixed diff into commits with `git apply --cached` of selected `git diff -U1`
  hunks (no patchutils in WSL).
* Text fitters that scale the size linearly (`size * room / width`) can overflow by a few pixels now that
  upper-case text is tracked (S-008, Canvas::tracking): step down until `text_width` really fits, and let tracking
  go (Canvas::NoTracking) before a label is shortened with "...".

* Two screens (the Pi's dual setup): `ksphmi --demo --dual --screenshot /abs/F.png` writes `F-touch.png`
  (1080x1920) and `F-main.png` (1680x2520), portrait canvases as the viewer sees them; `--size` is ignored there.
  `--flight-scene X` picks the main screen's scene, except `cockpit` / `mechjeb`, which pick the touch screen's
  (the main screen then shows INSTRUMENTS). `--touch-sheet controls|scenes` opens the MAIN SCREEN sheet;
  `--dual --demo-scene space_center|vab|...` gives the touch facility panel (VAB: LAUNCH!) beside the main
  screen's portrait facility / editor screen; `--dual --demo-waiting search|lost|noflight|sim` both waiting
  screens. MechJeb pages beyond the first sheet (RENDEZVOUS planner) only come from `KSPHMI_SHOTS=DIR
  ksphmi_render_tests touch_portrait_mechjeb_review` (`<skin>_touch_mechjeb_*.png`, 1080x1700 scene area without
  status bar and strip, every skin).

## README screenshots (2026-12-05)

The curated set in `docs/images/readme-*.png` and its provenance table live in `docs/images/README.md`; that
file has the exact command behind each image. Rules and lessons:

* No Pillow in WSL: compose and shrink with ImageMagick (`convert A -resize x1000 a.png; convert a.png
  -background '#0b0d10' -gravity east -splice 24x0 a2.png; convert a2.png b.png +append out.png`). Plain
  `-strip -define png:compression-level=9` is enough for flat skins (KSP1/KSP2/Classic ~100-280 KB at 1000 px
  high); Apollo's brushed metal and Steampunk's brass need `+dither -colors 160..192` to stay under ~400 KB.
  A resized PNG gains anti-aliasing colours and can grow: quantise after resizing, never before.
* The normal build prints this PC's real LAN address and host name on the main waiting screen: render waiting
  states from a `-DKSPHMI_HIDE_ADDRESSES=ON` build (configure `build/hmi-cpp-hidden` with the env of `ci`'s
  `hmi_env`: `PKG_CONFIG_PATH`, `PKG_CONFIG_SYSROOT_DIR`, `CXXFLAGS=-I<deps>/root/usr/include/x86_64-linux-gnu`,
  `LDFLAGS=-Wl,-rpath-link,...`; build only `--target ksphmi`, ~2 min) and run that binary from `build/hmi-cpp`
  so `./assets` resolves. The touch screen's waiting panel shows only the demo's fixed sample `192.168.1.20`.
* Set `HOME` to the empty cache dir as well as `XDG_CACHE_HOME` (body looks, terrain and game-art caches also
  fall back to `$HOME/.cache`), and leave `KSPHMI_GAME_ART` unset.
* kspsim's web control page: `python -m kspsim --headless --no-board` on spare ports (`--rpc-port 51000
  --stream-port 51001 --context-port 51002 --camera-port 51004 --web-port 18090`), then Windows Chrome from WSL
  `chrome.exe --headless=new --hide-scrollbars --user-data-dir='C:\Temp\X' --screenshot='C:\Temp\x.png'
  --window-size=1280,1000 --virtual-time-budget=4000 http://localhost:18090/` (WSL's localhost is reachable from
  Windows; the page follows Windows' dark mode). Stop kspsim by PID: `pkill -f` with a pattern that also appears
  in your own shell command kills that shell (exit 144).
* Docker (for the old `./ci hmi_desktop` desktop capture) is not installed in WSL: no current capture of the Tk
  desktop exists.

## Privacy

The waiting and no-vessel screens print "This display: <LAN IP> (<hostname>)". Since 3d12417 a build configured with
`-DKSPHMI_HIDE_ADDRESSES=ON` draws "(address hidden)" instead (waiting / LINK SEARCH / no-vessel, boot splash; the
splash's address is a fixed sample anyway). `tools/render_all.sh` (2026-12-05) builds that configuration itself into
`$REPO/build/hmi-cpp-hidden-addresses` (render tests target only, about 2 min cold), renders the two screens from it
as `01-waiting-hidden-address` / `02-no-vessel-hidden-address` per skin (no "note", so `redact_address.py` leaves them
alone) and stops early if the checkout lacks the option: the main checkout only has it once the HMI P1 branch is
merged; until then run with `REPO=<worktree>`. `REPO` and `OUT` are overridable; the tools find their folder from
their own path, so a copied folder (`tools/ parts/ drafts/`) rebuilds a separate document without touching the
reviewed one. Back up any tool you change as `<file>.bak` (the folder is outside git). The normal build's screens
still need redacting before sharing (`tools/redact_address.py`: picks the LARGEST text row in the bottom 12 %, because
Classic/Apollo/Steampunk put the build line above it and KSP1/KSP2 below; refills each row with that row's
background, never with copied rows, which ghost the neighbouring line). Check the result on a contact sheet.

## Writing the document

* Delegate in parallel: one agent renders (writes manifest.json), three write chapters from code + docs + their
  own renders (visual system; flight scenes A; flight scenes B; facilities). All read-only on the repo, output
  only under the document folder, image placeholders `renders/preview/<skin>/<NN>-<name>.jpg` mapped later.
* Mark owner-approved decisions as "Approved by the owner (date)", open to critique with a stated reason, and
  end with a reviewer brief that fixes criteria, constraints (software renderer, no bundled game art, data
  honesty) and a table answer format (ID, location, criterion, observation, proposal in u, priority, effort).
* Verify the issues the chapter agents report against a render before listing them as confirmed.
* PDF checks without poppler: compile a small PDFKit tool (`swiftc -framework PDFKit -framework AppKit`;
  `swift script.swift` fails to link AppKit in JIT) and Read the page PNGs. Headless Chrome `--screenshot` of
  an HTML anchor deep in a long page comes out blank. Do not use `loading="lazy"` images: Chrome may print
  them empty.
* Waiting screens with a planet need a look cache, but not kspsim: point `KSPHMI_LOOK_CACHE` at a temp dir holding a
  synthetic `Kerbin-<fnv1a32 of the PNG bytes, 8 hex>.png` (any 256x128 RGBA PNG) and `Kerbin%23normal-<hash>.png`
  (flat 128,128,255), as the render tests' FakeLookCache does, then `ksphmi --dual --demo-waiting search`. In bash
  use `env KSPHMI_LOOK_CACHE=... ./ksphmi`: an assignment produced by `${VAR:+X=Y}` is not an assignment.
* Retro skins (2026-12-06): `terminal` is variant `RetroVariant::Terminal` of `RetroSkin` (`hmi-cpp/include/retroskin.hpp`,
  `src/retroskin.cpp`); `bit16` is the reserved name of the next variant. Capture it with
  `--skin terminal` like any other skin (`--screenshot` turns its glyph flicker off; the code rain of the waiting
  screens depends on `--seconds`, so two captures at different seconds differ). Its one-hue rule is checked by the
  render test `terminal_skin_is_one_hue_on_every_scene_with_rain_and_flicker` (every non-background pixel has
  g >= r and g >= b; `KSPHMI_SHOTS=DIR` saves `terminal_hue_*.png`). The approved proposal mockups are on the Mac in
  `/Users/alan/Claude_Designs/proposals/retro-skins/` (`index.html`, `full/`, the generators `tools/mock.py` and
  `tools/pixfont.py`); real renderer captures go to `real/terminal/` there, never into the repo.
  Its controls are a text console's own (2026-12-06, `include/retro_terminal.hpp`, `src/retro_terminal.cpp`:
  character frames, `[ CMD ]`, `( ) / (*)` radio lists, `[ON ]` toggles, `[LOCKED]` guards, `[####....]` bars, a
  function-key strip); captures of that version are in `real/terminal-v2/`. When reviewing it, a control that
  reads as another skin's widget in green (a lever, a boxed key, an icon tile, a card) is a defect. A skin replaces
  a control's whole drawing through hooks with do-nothing defaults (`CockpitPainter::cockpit` / `module_row` /
  `badge` / `meter`, `ChromeStyle::painter`), always on the shared layout's rectangles so hit tests hold.
  `bit8` ("8-BIT", 2026-12-06, `RetroVariant::Bit8`; `include/retro_pixel.hpp`, `src/retro_pixel.cpp`,
  `src/retro_bit8.cpp`, the faces in `src/pixfont.cpp`) is captured with `--skin bit8`: every capture must have only
  its 15 palette colours and identical 4x4 pixel blocks (render test
  `bit8_frames_use_only_the_palette_on_whole_pixel_blocks`; `KSPHMI_SHOTS=DIR` saves `bit8_*.png`). Captures go to
  `real/bit8/` on the Mac; shoot the waiting screens from a `-DKSPHMI_HIDE_ADDRESSES=ON` build (a second build
  directory, `cmake -S hmi-cpp -B build/hmi-cpp-hidden -DKSPHMI_HIDE_ADDRESSES=ON`), or they show the LAN address.
  In dual captures MECHJEB and COCKPIT are touch-screen scenes: `mechjeb-main.png` shows INSTRUMENTS. Read the
  PNGs at half size with nearest-neighbour; a smooth downscale invents colours. On one landscape screen the pixel
  size follows the screen (`pixel_scale_of(skin, w, h)`: 4 at 2520x1680, 3 at 1920x1080 and 1600x1200, 2 at
  1280x800), so check blocks of that size there. The waiting screens' prompt line blinks at 1 Hz: half of the
  captures show none. A key legend ending in ".." is a defect (`bit8_key_legends_are_never_cut_with_dots`).
  `bit16` ("16-BIT", 2026-12-06, `RetroVariant::Bit16`; `include/retro_bit16.hpp`) is captured the same way with
  `--skin bit16` into `real/bit16/`: blocks of 3 px on the Pi's screens (2 at 1280x800), 63 palette colours
  (`bit16::palette()`), dither only between neighbouring steps of one ramp, lower case in names and prose
  (tests `bit16_*`; `KSPHMI_SHOTS=DIR` saves `bit16_*.png`). The header clock ticks during a capture: two
  captures of one scene can differ in a digit, so compare runs twice before calling a difference a regression.
