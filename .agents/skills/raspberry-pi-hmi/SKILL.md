---
name: raspberry-pi-hmi
description: How to reach, deploy, diagnose and change the Raspberry Pi 4 flight data display (hmi-cpp/, C++ kRPC client, framebuffer output) and the kRPC server it needs inside KSP. Use before any work on hmi-cpp, the Pi itself, kRPC in GameData, or when the Pi screen shows nothing or the wrong thing.
---

## Reach it

- Only as `ssh ksphmi` (alias in `~/.ssh/config`, key `~/.ssh/id_ed25519`). Always `-o BatchMode=yes`. Never put the
  Pi's address or user name in the repo (it is public); `HMI_HOST` overrides the alias.
- `sudo` asks for a password: anything needing root is a command you hand to the user, one block, with why.
- Logs: `./ci hmi_logs` (= `journalctl _SYSTEMD_USER_UNIT=ksphmi.service`). `journalctl --user` finds nothing:
  Raspberry Pi OS keeps no per-user journal. The user is in `adm`, so the system journal is readable.

## Layout on the Pi

- One workspace (user, 2026-11-19): sources and the Pi's own builds in `~/dev` (`repo` workspace from the private
  manifest AlaNLrdE/ksp-manifest; this repo is `~/dev/ksp1/KSPKontroller`, replacing `~/wk/KSPKontroller`).
- Installed HMI: program `~/.local/bin/ksphmi` (previous one `ksphmi.prev`), the terminal HMI `~/.local/bin/ksptui`
  (`ksptui.prev`; no service, nothing starts it: docs/tui.rst "Raspberry Pi"), hmi-cpp's files (`config.toml`, assets,
  systemd scripts, sources, test data) in `~/.local/share/ksphmi`, replaced by every install; staging
  `~/.local/share/ksphmi.next` while the tests run; fallback on-Pi build (deploy_hmi without a cross compiler) in
  `~/.cache/ksphmi-build`. The binary finds its files via `KSPHMI_APP_DIR` or `<bin>/../share/ksphmi`.
- Private state `~/dev/run/ksphmi`: `env` (`KSPHMI_KRPC_ADDRESS`, written by the installer), `config.local.toml`
  and `intro.env` (the user's, never touched), `intro-mpv.log`, `.deploy.lock`. The first install copies
  `config.local.toml`/`intro.env` once from the old `~/ksphmi` and reads the endpoint from the old `~/ksphmi/env`.
- User unit `ksphmi.service` (from `hmi-cpp/systemd/`): `KSPHMI_OUTPUT=auto`, `KSPHMI_APP_DIR=%h/.local/share/ksphmi`,
  `KSPHMI_LOCAL_CONFIG=%h/dev/run/ksphmi/config.local.toml`, `EnvironmentFile=-%h/dev/run/ksphmi/env`,
  `ExecStart=%h/.local/bin/ksphmi`.
- History (2026-11-14, old paths): a Python/pygame runtime (`hmi-pi/`, `~/ksphmi/app`, `~/ksphmi/venv`) ran first,
  then the C++ port ran as `ksphmi-cpp.service`. Measured on the Pi: Python ~91 % of a core, C++ ~43 %. Python was
  dropped. Tests and tooling (`tools/kspsim`, `verify.py`) stay Python.

## Deploy and check

- Only one machine deploys at a time: Mac, PC (`./ci deploy_hmi`) and the Pi (`./ci install_hmi`) all use the same
  `~/.local/share/ksphmi.next`. Two runs at once (2026-11-16) mixed trees and objects (tests SegFault,
  `tar: Cannot mkdir`). Both refuse to start while `~/dev/run/ksphmi/.deploy.lock` is held (taken over after
  30 min). Still take the mailbox `pi-deploy` lock first and announce with INFO to all.
- On the Pi itself (user, 2026-11-19): `./ci install_hmi` builds natively from `~/dev/ksp1/KSPKontroller` into
  `build/hmi-cpp-pi`, then the same lock/tests/install/restart/kiosk steps as deploy_hmi with local commands
  (`HMI_HOST=local`). pi-hub may run it interactively under `pi-deploy` with INFO to all; never headless.
- From the PC/Mac, cross build (2026-11-17, docs/building.rst "Cross-compiling the Pi HMI"): `./ci hmi_sysroot`
  copies about 60 MB from the Pi into build/pi-sysroot (only when its dpkg list changes), and `./ci build_hmi_pi`
  builds in WSL with Ubuntu's cross g++ 13 and Ninja, both unpacked without root (WSL here has no sudo). Measured:
  22 s cold, 6 s for one .cpp, 4 s no-op, against minutes on the Pi. Keep the WSL build tree on ext4
  (~/.cache/ksphmi-cross/...): on /mnt/c the same build took 108 s cold and 26 s as a no-op.
- Kubuntu 26.04 PC (2026-12-06, docs/building.rst "Linux PC host"): cross-build inside an Ubuntu 24.04 distrobox
  (`distrobox create --name ksp-cross --image ubuntu:24.04`, then `distrobox enter ksp-cross -- ./ci deploy_hmi`
  from the checkout). Why: `hmi_unpack_debs` runs `apt-get download` of Ubuntu 24.04's g++-13 cross debs against the
  host's archive, and 26.04's own aarch64 g++ is newer than the Pi's gcc 14 (readelf GLIBCXX check fails). Never
  install `g++-aarch64-linux-gnu` on the 26.04 host: `hmi_cross_env` prefers an installed compiler. The box shares
  $HOME, so the checkout, `~/.ssh` (alias `ksphmi`) and caches are the same. Not yet tried on the real PC.
- Cross gotchas: Debian 13's `asm/*.h` links point into usr/lib/linux/uapi, and `libm.so` is a linker script naming
  libmvec.so.1. The sysroot needs both, plus a `lib -> usr/lib` link. g++ 13's own libstdc++ headers are used;
  its binaries need at most GLIBCXX_3.4.30 (the Pi has 3.4.33), and the readelf ABI check guards that.
  The relocated unpacked binutils need `LD_LIBRARY_PATH=<root>/usr/lib/x86_64-linux-gnu` (libctf).
- `wsl.exe` drops the Linux side's stderr when both streams are redirected to a file from Git Bash (`> f 2>&1`).
  Through a pipe or a terminal it arrives. Do not trust a missing error in a captured log of `hmi_in_wsl`.
- On macOS `deploy_hmi` packs with `COPYFILE_DISABLE=1 tar --no-xattrs --no-mac-metadata`: bsdtar's AppleDouble
  `._*` files stayed in `cpp.new` after `mv cpp.new/*`, so `rmdir cpp.new` failed the copy.

1. `./ci test_hmi` (native MSYS2 here), then `./ci deploy_hmi`: package/linger check (prints the one-time `sudo apt ...`
   command), Pi lock, cross build, copy to `~/.local/share/ksphmi.next`, test programs + kiosk/screenshot tests
   **on the Pi** (rule 13: the quick set by default, `HMI_PI_TESTS_QUICK`; `--full` / `HMI_PI_FULL=1` adds
   `ksphmi_render_tests` and `ksptui_tests`, only for major releases), and a `ksptui --demo --dump 80x24 --log /dev/null` frame that must show
   the F-key bar (`HMI_TUI_SMOKE`; any failure, ksptui's too, stops before the install and the restart, and both old
   programs stay), install `~/.local/bin/ksphmi` and `ksptui` (`HMI_PI_PROGRAMS`; `.prev` of each kept) and
   `~/.local/share/ksphmi`, install the unit, restart. The on-Pi CMake build happens only without a cross
   compiler (WARN). Then the **smoke test** (`tools/hmi_smoke.py`, also alone: `./ci smoke_hmi`, read-only
   except one USR1): up to 60 s of journal since the new process start (system journal, `_SYSTEMD_USER_UNIT` +
   `USER_UNIT` so systemd's `Main process exited, code=killed, status=11/SEGV` lines are in it), NRestarts
   unchanged (`Restart=always` makes a crash loop look `active`), the `screen WxH (SDL KMSDRM ...` / `display
   touch|main: WxH rot R` lines against each connected `/sys/class/drm/card*-HDMI-A-*` first mode (turned for rot
   90/270; a size mismatch is WARN), `first frame presented`, and fresh USR1 shots (`ksphmi-shot.png`,
   `ksphmi-shot-touch.png` in dual) of the canvas size, copied to `build/hmi-logs/smoke-DATE/`. Prints
   `==> Smoke: PASS|WARN|FAIL`; FAIL fails the deploy (before the kiosk step) with the last 30 journal lines and
   the rollback commands (`ksphmi.prev`, `dual = "off"`); it never rolls back itself. Every smoke ssh has a timeout.
   It also draws one `--dump` frame of the installed `ksptui` (`@@ksptui ok|absent|fail`): WARN at worst, never FAIL.
2. `./ci verify` -> `hmi:` lines: views and resources, local ctest build current, service, C++ unit (ExecStart,
   no leftover `ksphmi-cpp.service`), kRPC address (= this PC as the Pi sees it), screen (framebuffer not
   blanked), console cursor rule, kiosk boot, Pi render budget (`ksphmi --bench 5 --offscreen` over SSH);
   `kRPC:` lines: mod version vs `tools/requirements.txt`, server settings, firewall rule.
3. You cannot see the monitor. Say so, and ask the user what the screen shows after any display change.

## Priority on the Pi: ksphmi first (user, 2026-12-05)

ksphmi and its services have the highest priority on the Pi; everything else yields. Only what a systemd *user*
unit may do without root is used (negative `Nice=` needs CAP_SYS_NICE, a lower `OOMScoreAdjust=` needs root):

| Unit | Nice | CPUWeight / IOWeight | I/O class | OOMScoreAdjust |
|---|---|---|---|---|
| `ksphmi.service` | 0 | 1000 / 1000 | default | manager's (lowest possible) |
| `ksphmi-web.service` | 5 | 200 / 200 | default | 200 |
| `agent-mailbox.service` | 10 | 20 / 20 | idle | 500 |
| `agent-daemon@.service` (and the Claude runs it starts) | 15 | 20 / 20 | idle | 500 |
| `kspsim-web.service` | 15 | 20 / 20 | idle | 500 |

- Default weight is 100. `CPUWeight=`/`IOWeight=` act only when the user manager has the cpu/io controller
  delegated: `cat /sys/fs/cgroup/user.slice/user-$(id -u).slice/user@$(id -u).service/cgroup.controllers`
  (bookworm/trixie: cpu yes, io usually not); without it systemd ignores them, harmless. Nice, the idle I/O class
  and the OOM score always work. `ksphmi-splash.service` (system unit) only runs until the HMI's first frame.
- `./ci deploy_hmi` / `install_hmi` run the Pi's tests (and any build on the Pi) at nice 15 + `ionice -c 3`
  (`HMI_PI_YIELD` in `ci`), so a deploy never starves a running ksphmi. Never build on the Pi while ksphmi is in
  use; heavy work waits or moves to the PC.
- Units take effect only once reinstalled on the Pi: `./ci deploy_hmi`, `./ci deploy_hmi_web` and
  `./ci deploy_sim_web` copy theirs, reload and restart; `python3 tools/agent_daemon_install.py --identity pi-hub
  ...` rewrites the daemon's template; `agent-mailbox.service` is copied by hand to `~/.config/systemd/user/`. Then
  `systemctl --user daemon-reload` and restart the daemon and mailbox (pi-hub, with INFO to all).
- Check: `systemctl --user show ksphmi -p CPUWeight,IOWeight,Nice,OOMScoreAdjust` (same for the other units),
  `ps -eo pid,ni,cmd | grep -E 'ksphmi|agent_|kspsim'`, `ionice -p <pid>`, `cat /proc/<pid>/oom_score_adj`.

## Display facts (learned the hard way, 2026-11-14)

- SDL's `kmsdrm` driver (tried through Debian's pygame) needs Mesa EGL/GLES (Lite lacks them: "EGL not
  initialized") and even with them it set the mode and left the screen **black**. Final design: SDL software
  renderer, changed rows copied to `/dev/fb0` (RGB565/XRGB8888, user in group `video`). The unit sets
  `KSPHMI_OUTPUT=fbdev`; `KSPHMI_OUTPUT=sdl SDL_VIDEODRIVER=kmsdrm` is the opt-in GPU path.
- `/sys/class/graphics/fb0/blank` = 4 (powered down) hides every frame while the service and kRPC link look
  healthy: the user saw a dark screen for an hour. The HMI unblanks with the `FBIOBLANK` ioctl (no root) at start
  and every 30 s; `check_hmi` reports it.
- Under SDL KMSDRM fb0/blank stays 4 (normal, not a fault): `hmi: screen` picks the output from the journal's
  `screen WxH (SDL ...|fbdev ...)` line and, for SDL, checks `/sys/class/drm/card*-HDMI-*` status/dpms instead.
- The text console (fbcon, tty1) blinks its cursor into the framebuffer. Only root can stop it: tmpfiles rule
  `w /sys/class/graphics/fbcon/cursor_blink - - - - 0` in `/etc/tmpfiles.d/ksphmi-cursor.conf`. The live
  `cursor_blink` value is no proof: it reads 0 whenever fbcon's timer is stopped (e.g. after an unblank).
- Kiosk boot (2026-11-14, `hmi-cpp/systemd/setup-kiosk.sh`, run by the user with sudo, `--undo` reverts): a
  system `Type=simple` `ksphmi-splash.service` runs `ksphmi --splash` after `dev-fb0.device` (needs the udev rule
  `TAG+="systemd"` on fb0, else the device unit never appears). Since 2026-11-15 it animates the boot (about
  8 fps, probes at 2 Hz) until the HMI writes `$XDG_RUNTIME_DIR/ksphmi.ready` (`/run/user/<uid>/ksphmi.ready`
  for the system unit) after its first presented frame; no `Before=` (a long-running unit ordered before
  `systemd-user-sessions` would hold up SSH and the HMI). The Pi's fb0 is first the firmware's `simplefb`
  (~4.5 s), replaced by `vc4drmfb` (~6.4 s): the udev rule matches `ATTR{name}=="vc4drmfb"` only and the splash
  reopens fb0 when its inode or sysfs `name` changes. Review stages off-line with
  `--splash --screenshot F --size 2520x1680 --splash-state system|network|offline|hmi|ready|failed`. **Never `console=ttynull`** (2026-11-15): it hung the Pi 4 early in boot
  (black screen with backlight on, no ping, nothing in the journal); keep `console=tty1` and silence it with
  `quiet loglevel=3 systemd.show_status=false` (verified: splash at ~7 s, HMI at ~12 s, no text). Never add
  `fbcon=map:`/`nodefer`: with DRM fbdev emulation the mode is set through fbcon's set_par; the splash re-applies
  it with `FBIOPUT_VSCREENINFO` + `FB_ACTIVATE_FORCE`. `./ci deploy_hmi` reruns the script (ssh -t, user types the
  sudo password) when its sha256 differs from `/etc/ksphmi-kiosk.applied`; it never reboots.
- Boot intro video (2026-11-16, replaces the animated splash as the normal boot): `ksphmi-splash.service` now runs
  `systemd/ksphmi-intro.sh` (POSIX sh): mpv (installed by setup-kiosk.sh) plays
  `assets/intro/KSPKontroller_pi_Intro.mp4` once with HDMI audio (`alsa/hdmi:CARD=vc4hdmi0,DEV=0`; card1-HDMI-A-1)
  and `--keep-open=always` holds its last frame. **mpv is DRM master while it shows that frame: SDL kmsdrm cannot
  open the display until mpv exits**, so ksphmi (intro.cpp, before SDL video) waits for `eof-reached` on
  `/run/ksphmi-intro/mpv.sock` (15 s cap), sends `quit` and waits for the unit's RuntimeDirectory to vanish.
  The script writes `/run/ksphmi-intro/starting` while it waits for the monitor so an early HMI waits for the
  socket instead of grabbing DRM first. Never order the unit after `dev-fb0.device`: with the 4K monitor detected
  late the job timed out and the unit never ran (two boots); wait in the script for
  `/sys/class/drm/card*-HDMI-A-*/status` = connected (20 s). Use `--vo=gpu --gpu-context=drm`: `--vo=drm` scales
  on the CPU (1276x720 to 4096x2160). Without mpv/the video the script execs the old `ksphmi --splash`.
  mpv's log (`--no-terminal`) is `~/dev/run/ksphmi/intro-mpv.log`; overrides go in `~/dev/run/ksphmi/intro.env`. Real boots
  2026-11-16: default gpu scaling + software decode put the picture ~3 s behind the sound ("Audio/Video
  desynchronisation" in the log); `--profile=fast --hwdec=v4l2m2m-copy` ends 0.2 s apart. Judge sync from
  `audio EOF reached` vs `[vf] filter input EOF` in that log. To test renders without a reboot, stop
  `ksphmi.service` (user) first: it holds DRM master. Rebooting the Pi needs the user's sudo.
- See what the Pi really shows: `ssh ksphmi 'pkill -USR1 -x ksphmi'`, then copy
  `/run/user/1000/ksphmi-shot.png` (renderer read-back before present). For attitudes the demo never reaches
  (nose straight up), `KSPHMI_SHOTS=DIR` on the render tests writes `<skin>_zenith.png`; the Flight Deck
  NavBall's local ladder lost its heading at the pole (fan of 5 meridians, 2026-11-16).
- Pi that boots to black and no ping: bisect `cmdline.txt` on the SD from Windows (FAT `bootfs` drive); keep the
  known-good line as a backup file next to it. Change one variable per boot; `systemd.mask=UNIT` in cmdline.txt
  disables a unit without root access. A "no signal" monitor plus `Cannot find any crtc or sizes` in dmesg means
  the HDMI cable/monitor was not detected, not a software fault. `/dev/fb0` first appears as `simplefb` (~4.5 s)
  and is replaced by `vc4drmfb` (~6.5 s).
- Render screens on the PC to review them: `./ci hmi --demo --size 2520x1680 --screenshot out.png` (the
  path is relative to the repo), then look at the PNG.
- Static instrument art (dial faces: chrome bezel, shaded face, ticks, E/F, icon, window) is drawn once per
  size, state and resource into a cached texture. Per frame draw only the dynamic needle polygon, the hub and
  text.
- Chrome without images: a disc shaded row by row through grey stops (bright top, dark band just below the
  middle, lighter bottom), a smaller reversed-gradient disc as the inner bevel, a dark seat ring and a short
  white arc highlight top-left. Face shading: concentric circles from a grey rim to white at ~45% inwards.
  Car-gauge needles pivot on a hub below the dial centre: keep the needle tail shorter than the hub radius or
  it pokes into the window underneath.
- `Canvas::polygon` fills convex shapes only: split concave icons such as the lightning bolt into triangles, and
  ring sectors into quads (`gauges::sector` points i and size-1-i share a ray). Render tests and screenshots need
  the `build/hmi-cpp-deps` libraries on `LD_LIBRARY_PATH` and `KSPHMI_FONT` (see `hmi_env` in `ci`).
- Several captions in a row (dial labels): fit one common font size to the narrowest cell, computed when the
  layout changes; a per-frame fit makes the text size jitter.
- Format numbers through `src/fmt.cpp` (no `-0 m`); a value that can be renamed in game (vessel name) must be a
  stream, not read once.
- Optional panels (NavBall marker groups, resources/staging) must fail on their own: on the launch pad kRPC
  raises InvalidOperationException for the singular surface speed frame and for a stage without delta-v. Catch
  per value, retry after 0.5 s, never end the vessel session (`launch_pad_errors_drop_only_the_failing_values`).

- Maneuver orbit (2026-11-14): kRPC 0.7 has `Orbit_PositionAt` / `Orbit_VelocityAt(orbit, ut, frame)`: read
  `Node.orbit` at `Node.ut` in the body's non-rotating frame, so the dashed conic shares ORBIT's view axes. Stream
  only the node key (UT, prograde/normal/radial), refetch on change or every 2 s; cache the dashes per state and
  quantised scale. Not yet seen in the real game: check the log line `maneuver orbit: periapsis ... agrees`.
- Apollo skin (2026-11-14, proposal, `--skin apollo` / `[display] skin`): all static art (brushed grey written
  straight into the surface pixels, frames, labels, lamp housings, segment windows with ghost segments, meter
  scales, bezels) is one full-screen texture per size and screen kind; per frame only lit segments, lit lamps,
  pointers and the plots. Measured 7.1 ms vs 8.6 ms classic (`--bench`, WSL). Segment glow is pre-mixed with the
  glass colour (opaque): translucent triangles are slow on the software renderer. The NavBall keeps its whole
  zone (an inset rect pushed HDG under the mode buttons): its bezel goes around it, in the gaps between zones.
  `KSPHMI_SHOTS=DIR ./ci test_hmi` saves facility / no-vessel / caution screenshots that `--demo` cannot reach.
- Skins switch at runtime (2026-11-14): `Snapshot.skin` comes from an optional ` skin=<name>` field of the UDP
  50002 context reply (kspsim only; KSPSerialIO never sends it), read about once a second in every state from
  `KrpcSource::publish` (telemetry thread). Known context skin > `[display] skin`. Key vs context (2026-12-06,
  `SkinChoice` in display.hpp): the latest request wins. A key (Ctrl+N, numpad remote) holds only while the context
  field repeats its value; a CHANGE of the field (also to none) clears the key. Before that the key always won: on
  the Pi one numpad skin key left "context skin: terminal" in the log and apollo "(keyboard" on screen. A Display is
  rebuilt on a size change: main.cpp `build_view` carries `skin_choice()` over, or the key would come back. 1-2
  unanswered context requests keep the last skin (`KrpcSource::note_context_skin`, 3 clear it). `ApolloSkin` is created the
  first time it is shown and kept, so switching back reuses its panel texture (`builds` stays 1). Navball has
  `chrome` (classic panel, readouts, buttons): apollo turns it off and draws its own around
  `Navball::globe_geometry` (`globe` is already a free function in navball.cpp). `./ci test_hmi --sim` runs
  kspsim with `--skin apollo` and requires `skin: apollo (context` in the HMI log.
- NavBall layer cache (2026-11-14, `[display] layer_cache`, auto = GPU only): full draws go into a render target;
  `Navball::before_globe` fires just before the globe so Display keeps the pixels under `globe_square()`;
  `Display::animate()` = layer + those pixels + `Navball::redraw()` clipped to the square (globe and everything
  drawn after it there: rim, markers, boresight, the classic speed box overlaps the top). SDL resets the clip
  per target: use `Canvas::set_target` / `blit`, never raw `SDL_SetRenderTarget`. `Navball::hold` fixes the
  attitude for pixel tests and `--bench N --bench-anim`. In software the NavBall is ~6.7 of 8.7 ms per frame, so
  the cache saves little there (PC: 8.2 -> 5.5 ms classic, 4.5 ms apollo) and the full-screen copy costs ~1.5 ms.
- WSL can fail with `Wsl/Service/E_UNEXPECTED` for minutes: wait with a background loop on
  `wsl.exe -d Ubuntu -e true`; never `wsl --shutdown` (other agents use it). No PIL in the venv: crop PNGs
  with a stdlib zlib script.
- PC passes, Pi fails a render/layout test (2026-12-05): suspect FMA, not fonts. aarch64 GCC fused a * b + c, x86-64 did not; ORBIT's fit compared a*(1+e) with p/(1-e) (same apoapsis) and the 1-ulp difference switched the view. Now `-ffp-contract=off` + a 1e-9 relative slack. Diagnose: run the cross-built test in /tmp on the Pi with `KSPHMI_LAYOUT_CASE=... KSPHMI_LAYOUT_DUMP=1` (every audited text box) and diff with the PC run.
- ORBIT's plot area is short (about 12 % of the screen height at 3:2): labels belong beside markers (side
  margins are reserved for them); labels above/below a marker at the view's edge leave the clip.

- If AddStream itself rejects stage delta-v, no subscription exists to recover later. Retain the stage object
  for a bounded retry (0.5 s), remove successful subscriptions from the pending set, and clear that set when
  stage/parts topology changes. Do not rebuild working resource or stage streams just to retry delta-v.

- A conic can have a mathematical apoapsis while position(PI) is unavailable (1 - eccentricity <= 1e-6).
  Check the returned position optional before drawing current or maneuver apoapsis markers. The render
  regression uses e = 0.9999995 in both skins; libc++ debug hardening catches unchecked optional access.

- An open stream socket can stop delivering data while RPC stays healthy. Track monotonic arrival of stream
  results and reject cached values after 3 s of channel inactivity. Equal values still count as new arrivals;
  cache reads do not. The fake server can pause updates without closing either socket to test this case.

- Waiting-screen network identity must be cached: getaddrinfo has no portable application deadline and
  must not run under the render thread or its cache mutex. NetInfo refreshes on a worker with shared state;
  destruction signals stop without joining a pending DNS call. Test with a blocked injected query, including
  cached reads, publication after release and destruction before release.

- Validate format.day_hours as finite, positive, integral and within int range before casting configuration
  numbers. A zero day reaches integer division in both clock and duration; generic to_int truncates floats
  and cannot safely reject non-finite or out-of-range input. Config errors must identify the key and file.

## Two displays (touch + main, 2026-12-05; docs/hmi.rst "Two displays")

- One ksphmi drives both monitors: HDMI-A-1 (board HDMI0) = 15.6in 1920x1080 touch panel, HDMI-A-2 (HDMI1) = BOE
  2520x1680; both portrait (rotation 90, per screen `[display.touch]` / `[display.main]` `rotation = 90|270`).
  `[display] dual = auto` switches to two screens only on the console with both connectors `connected` in
  `/sys/class/drm/card0-HDMI-A-*/status`; one monitor = the old single screen, unchanged.
- Read-only facts first: `for d in /sys/class/drm/card*-*; do echo $d $(cat $d/status) $(cat $d/connector_id)
  $(head -1 $d/modes); done` (2026-12-05: HDMI-A-1 id 35 1920x1080, HDMI-A-2 id 44 2520x1680, Writeback-1 61).
- SDL 2.32 KMSDRM: one SDL display per connected connector in connector-id order, **no display names** (name =
  index), one GBM/EGL surface + CRTC per window, each window waits only for its own page flip. A journal at 13:14 that
  day showed "display 1 of 2 ... screen 1920x1080" (order looked reversed or cables were swapped), so `pick_display`
  checks the position against the display's size and falls back to the size of the connector's preferred mode; read
  `display touch: connector ... -> SDL display N (why)` in the journal.
- Each screen renders into a render-target texture (`Canvas::set_screen`; set_target(nullptr) means that texture) and
  `Screen::compose` copies it turned with `SDL_RenderCopyExF`; fingers go through `finger_to_canvas(nx, ny, pw, ph,
  rot)`. The evdev touch has no window: never route fingers by `tfinger.windowID` on KMSDRM.
- Without the Pi: `ksphmi --demo --dual` (two portrait windows), `--dual-rotated` (panel-shaped, turned),
  `--dual --screenshot F.png` -> `F-touch.png` + `F-main.png` (PC check: 1080x1920 + 1680x2520).
- Live shots in dual mode (USR1): the un-turned portrait canvases, main = `ksphmi-shot.png` (1680x2520, as before),
  touch = `ksphmi-shot-touch.png` (1080x1920): `ssh ksphmi 'pkill -USR1 -x ksphmi; sleep 1; cat
  $XDG_RUNTIME_DIR/ksphmi-shot.png' > main.png` and the same with `ksphmi-shot-touch.png`.
- Gotchas fixed 2026-12-05 (journal of the first Pi run): (1) KMSDRM's desktop mode is the CRTC's current mode, and
  fbcon drove the BOE at 1920x1080 with both monitors on: each window now asks for its connector's first sysfs mode
  (`display N: desktop mode ..., native ...: setting the native mode`, SDL_WINDOW_FULLSCREEN). (2) SDL2's
  SDL_GetRendererOutputSize answers the selected render target's size: a SIZE_CHANGED re-layout measured the scene
  texture (1080x608) and logged `screen 1080x608` / `608x1080`; always measure with `window_output_size`.
- Touch screen (2026-12-05, phase 3): flight scenes there draw no header / ribbon (`Canvas::touch_panel`); COCKPIT and
  MECHJEB in flight get portrait layouts filling 1080x1700 (below the status bar) (`cockpit_layout_portrait`, `mechjeb_layout_portrait`;
  MECHJEB's module list is `mechjeb_layout(..., home=true)`, `MechJebInput::home()`, part of the art cache key;
  review shots of the list, no-core state and RENDEZVOUS sheets: `KSPHMI_SHOTS=DIR ./ksphmi_render_tests
  touch_portrait_mechjeb_review_screenshots_on_request` (the test binary takes one test name as its filter))
  with u = width / 92 (`set_touch_portrait`); main.cpp rebuilds the touch view on flight/non-flight changes (logs
  `display touch: portrait layout`). Main screen: no ribbon and no scene indicator (`Canvas::main_of_two`, set from
  `Screen::Role::Main` in main.cpp; test helpers that build a main canvas by hand must set it too). Skin art
  canvases must copy u and the role (`Canvas::same_screen_as`) or the cached art is laid out with h/100.
  Render: `ksphmi --demo --dual --skin S --flight-scene cockpit|mechjeb [--mechjeb-page P] --screenshot F.png` with an
  empty XDG_CACHE_HOME; tests `touch_portrait_*`, `touch_screen_*`, `main_screen_ribbon_*` in ksphmi_render_tests.
  Steampunk lamps with a one-character legend are jewels sized by the narrower side (tall action-group keys).
- Main screen portrait (2026-12-05, group A): all eight of its flight scenes (INSTRUMENTS, GLANCE, ORBIT, MAP VIEW, VESSEL, CAMERAS, DOCKING, CONTRACTS) in flight fill 1680x2520 with u = width / 107
  (`set_main_portrait`, `Canvas::main_portrait`, `main_portrait(c)`; log `display main: portrait layout`); facility screens
  too (`has_main_portrait_screen` = every non-flight state, `facility_portrait`, two-row SPACE PROGRAM strip), the editor (panels stacked) and the waiting screens (LINK SEARCH / LOST, NOT IN FLIGHT, SIMULATOR; sentences via `wrap_words`; render `--dual --demo-waiting search|lost|noflight|sim`; test `main_portrait_waiting_*`): nothing on the main screen is letterboxed. `instruments_portrait(c, flight_deck)` holds the panels and `flight_layout` returns its
  ORBIT / VESSEL / NAVBALL, so code keyed on flight_layout follows. A new portrait scene: add it to
  `has_main_portrait_layout`, branch its layout function on `main_portrait(c)`, start its panels at
  `ribbon_layout(c).ribbon.bottom() + 1.6u` (the main screen's empty ribbon puts that at 12.4u, as INSTRUMENTS).
  Tests `main_portrait_*` compare every string's height with the landscape draw (strings under 3 characters are
  skipped: Steampunk/Apollo letter one glyph per call). test_screenshots.py's dual check expects
  both screens in portrait from the top, and `dual_main_never_letterboxed` every waiting state, a facility and the editor.
- Main screen controls are status lamps (D-007, 2026-12-05): on `Canvas::main_of_two` painters draw `lamp()` as a lamp
  (Classic BG well, KSP `Paint::indicator` / `Paint::control` instead of `button()`), `keycap()` draws nothing, and
  the Display `*_hit` wrappers answer nothing (map: only the view). A new main-screen control must follow (use
  `p.control` in gameskin, never a raw `p.button`). KSP scene art is painted on a cached canvas of its own, so
  `on_text` in render tests never sees KSP's key caps: check KSP with pixels (a button's rail is its outermost column,
  1 px).
- Touch sheet + status bar (D-001..D-003, 2026-12-05; `touchsheet.hpp`, `touchstatus.hpp`, docs/hmi.rst "Touch
  sheet and status bar"): the strip's scene name opens the MAIN SCREEN sheet (CONTROLS / SCENES / CLOSE) whose buttons
  carry the main scenes' own hits into the shared `*_action` lambdas in main.cpp (never duplicate a scene's click
  logic: add the hit kind and route it there). A 60 px status bar (`ScreenLayout::status`) sits above the portrait
  COCKPIT / MECHJEB (now 1080x1700): link lamp, the header's caution, vessel or the main screen's contract popup line.
  Contract popups never draw or queue on a `touch_panel` canvas. Logs: `click: strip sheet open`, `click: sheet ...`.
  Render the sheet with `--touch-sheet controls|scenes`; a caution state with `--demo-descent` (PE SURFACE).
  PE SURFACE needs a falling vessel (`falling()`, under -10 m/s): a test that sets `periapsis < 0` must set
  `vertical_speed = -200` too. Two presses on a guard (ABORT, CUT, LOAD, LAUNCH!) must be 0.4 s apart in a test.
  Run `ksphmi_render_tests` by hand from `hmi-cpp/` (it finds `./assets` there).
- Touch screen outside flight (2026-12-05, docs/hmi.rst "Facility commands"): no control strip (it and its picker
  exist only in flight); `facilitytouch.hpp` panel over the whole 1080x1920 canvas in every skin (KSC keys, editor
  pages + craft, or a status), no header and no popup. Keys -> `Command::GoFacility` -> `KrpcSource::go_one` ->
  UDP 50002 `KSPHMI/1 GO <nonce> <target>[ confirm]`; plugin acts only with `HmiSceneCommands` = 1 in its config.xml
  (an answer `disabled` shows FACILITY KEYS ARE OFF). Editor pages reuse the board's SAS / RCS step (KSPHMI.Press).
  Without the game: `ksphmi --demo --dual --demo-scene space_center|vab|... [--demo-editor actions|crew]`; the
  run's PNG needs `LD_LIBRARY_PATH` / `KSPHMI_FONT` from `hmi_env` (build/hmi-cpp-deps) when SDL2 is not installed.
  A new skin screen kind must be keyed in ApolloSkin::key_for / GameSkin::draw or the cached art of the last
  screen stays under it. Render tests compare on_text output with spaces removed (letter-spaced skins draw glyph runs).
- Lessons from the 2026-12-06 visual QA (scene files): `CockpitPainter::legend_base` is ignored by Classic's lamp
  (clamped to 1.7u), and a font's "-" is a few pixels whatever the size, so MechJeb's steppers draw bars
  (`stepper_glyph`) instead of "-" / "+" legends. Apollo / Steampunk right-align segment windows inside their face:
  put a caption at the face's right (TopRight), not its left, or it ends up far from the digits. Layout-only
  regressions live in `tests/test_qa_scenes.cpp` (its own small `Surface` canvas; no Display needed), registered
  as ctest `qa_scenes`. The three render failures on the Mac (Steampunk STOWED, 1260x840 IMPACT, Classic portrait
  resource labels) predate it (Arial vs FreeSans).
  The CAMERAS main-portrait 1.2u margin is deliberate (test_render requires the picture within 3u of the canvas
  width and as large as the landscape one): the 2.5u margin of SIM-02 needs a design decision first.
- Unverified until pc-hub deploys: two KMSDRM windows on the V3D, the touch orientation on the mounted panel, GPU time
  (`perf (touch)` / `perf (main)` lines). Rollback without a deploy: `dual = "off"` in config.local.toml.

## kRPC (server in KSP, client on the Pi)

- kRPC **0.7.0** for KSP 1.12.5 speaks protocol version 1, as the HMI's own client (`src/krpc.cpp`) and the
  krpc 0.7 Python client kspsim's tests use (0.5.x = protocol 0). Mod version and `tools/requirements.txt` must
  match (`check_krpc`). Web search results were stale (said 0.5.4 was latest): check
  `api.github.com/repos/krpc/krpc/releases` instead.
- The mod ships an empty `PluginData/settings.cfg` (defaults: 127.0.0.1 only). Install the complete template
  `tools/krpc/settings.cfg` (every key, kRPC's own format, server `address = 0.0.0.0`, ports 50000/50001).
  Confirm on the first run from KSP.log `[kRPC]` lines which address it really bound.
- **Never hand-write a partial settings.cfg** (2026-11-14): `ConfigurationFile.AfterLoad` copies every persistent
  field, so missing keys become 0/False, not defaults. `maxTimePerUpdate = 0` = server accepts the client but never
  answers any RPC (HMI hung a whole session). `check_krpc` FAILs on maxTimePerUpdate/recvTimeout missing or 0 and
  WARNs on any difference from the template.
- A TCP connect timeout does not cover the handshake/first RPC: the HMI uses a 5 s TCP timeout plus its own 20 s
  deadline on the whole connect, and logs connect failures.
- The wired LAN is a **Public** network in Windows and the wk-rea KSP has no firewall rule: the user must add
  "KSP kRPC (wk-rea)" in an administrator PowerShell (command in docs/hmi.rst). Creating it yourself is blocked.
- Installing into `GameData/kRPC` is a GameData change: KSP closed, peer `ksp-workbench-*` informed, snapshot
  refreshed with `./ci verify --snapshot`.

## Before the user opens KSP to test the HMI

Run `./ci verify` and read every `hmi:` / `kRPC:` line **before** they launch. If anything the test needs is
missing (mod, firewall, cursor rule), stop them and say so first; do not start monitors for a session that cannot
work. Remind them the board and the HMI only get data once a vessel is **in flight**.

- The RPC and stream sockets can fail independently. Check the stream-reader error before returning cached
  values; otherwise fresh snapshot timestamps can keep frozen telemetry marked LIVE. Test by closing only
  the fake server stream socket after receiving a value, while verifying RPC still answers.

## Real kRPC vs the stand-in

- Real kRPC 0.7 returns **null** for `SpaceCenter.ActiveVessel` at the Space Center (no RPC error): the HMI read
  a null vessel and reconnected in a loop (seen live 2026-11-14). Handle null as NOT IN FLIGHT; kspsim answers
  null too. Any behaviour seen only in the real game goes into `tools/kspsim/krpcserver.py` and a test.

## Building on this PC (native MSYS2, WSL fallback)

- Native Windows build (2026-11-15): MSYS2 UCRT64 at `C:\msys64` (`winget install MSYS2.MSYS2`, then
  `pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,SDL2,SDL2_ttf}`). When
  `C:/msys64/ucrt64/bin/g++.exe` exists, `./ci build_hmi` / `hmi` / `test_hmi` prepend that bin dir to PATH
  (compilers + SDL2.dll at run time) and build with Ninja into `build/hmi-cpp-win`. Native ctest ~21 s
  (WSL on /mnt/c: minutes). `test_hmi --sim` still runs the kspsim part in WSL.
- pacman installed `sdl2-compat` (SDL2 API on SDL3) for SDL2 here; everything passed with it (render tests,
  direct3d11 renderer). Port gotchas: `sdl2.pc` adds `-lSDL2main -mwindows` (GUI subsystem, no console,
  WinMain) - CMake strips both and defines SDL_MAIN_HANDLED. MinGW's `format(printf)` checks the Microsoft
  dialect and warns on `%zu`: use `gnu_printf` under `__MINGW32__`. No `localtime_r` (use `localtime_s`).
  Winsock: SOCKET is unsigned (compare with `net::NO_SOCKET`, never `< 0`), WSAStartup before
  getaddrinfo/gethostname, SO_RCVTIMEO is DWORD ms, disable SIO_UDP_CONNRESET on UDP sockets or an ICMP
  unreachable fails the next recvfrom. All socket calls go through `net.hpp`/`net.cpp`. A refused
  127.0.0.1 connect takes ~2 s on Windows (SYN retries), not instant as on Linux.
- No MSYS2: WSL Ubuntu 24.04 has g++/cmake but no sudo. `./ci build_hmi` / `hmi` /
  `test_hmi` re-run themselves in WSL and unpack SDL2/SDL2_ttf with `apt-get download` + `dpkg -x` into
  `build/hmi-cpp-deps` (PKG_CONFIG_SYSROOT_DIR, `-rpath-link`, LD_LIBRARY_PATH, KSPHMI_FONT). SDL2_ttf.pc names
  harfbuzz/glib include dirs: CMake refuses imported targets whose include dirs do not exist, so ci creates them.
  `build_hmi_cpp` / `test_hmi_cpp` are kept as aliases.
- Building on `/mnt/c` from WSL is slow (minutes); for quick iterations build into `~/` inside WSL.
- Repo inside WSL (`~/dev/ksp1/KSPKontroller`, 2026-12-06): WSL has no `~/.ssh/config` or key, so `ssh ksphmi`
  fails ("Could not resolve hostname") and `./ci` only picks Windows OpenSSH under Git Bash. Deploy from WSL
  with a PATH shim, never by copying the key: a directory holding an executable `ssh` that runs
  `exec /mnt/c/WINDOWS/System32/OpenSSH/ssh.exe "$@"`, then `PATH=<shim>:$PATH ./ci deploy_hmi` (and
  `smoke_hmi`). Worked for the whole deploy, tar over stdin included.
- kspsim runs inside WSL with the Windows venv: `PYTHONPATH=<repo>/build/venv/Lib/site-packages
  PROTOCOL_BUFFERS_PYTHON_IMPLEMENTATION=python` (pure-Python protobuf), or set `KSPSIM_PYTHON`. Then
  `./ci test_hmi --sim`. The WSL system python3 has no krpc: `--sim` dies early without one of those.
- SDL's **software** renderer rasterises each blended triangle through a temporary surface: opaque untextured
  batches must use `SDL_BLENDMODE_NONE`, rectangles `SDL_RenderFillRect`, glyphs `SDL_RenderCopy` (40 -> 9 ms
  per 2520x1680 frame on the PC). The GPU path keeps batched `SDL_RenderGeometry` with feathered edges.
- **Draw blend mode leaks (2026-12-04)**: untextured `SDL_RenderGeometry` / `RenderFillRect` take the renderer's
  draw blend mode. A raw `SDL_SetRenderDrawBlendMode(NONE)` left set (VESSEL 3D target clear, MAP VIEW sphere cache)
  made every later translucent shape opaque on the GPU only (Pi and Mac alike, once that scene had been shown: a
  solid Tracking Station sweep hiding the orbits); the software path reset it on its next opaque batch. `Canvas::flush`
  and `fill_rect` now set the mode on every batch from `Canvas::set_blend` (default BLEND; NONE only to paint onto a
  transparent cache). Never change the renderer's draw blend mode around the Canvas; use `set_blend`. Check: the
  popup shadow beside a contract popup in VESSEL is (10,11,12), not (0,0,0), under `SDL_RENDER_DRIVER=opengl`;
  render test `translucent_shapes_stay_translucent_whatever_blend_mode_was_left_on_the_renderer` (anti-aliased Canvas).
- Never type `cat > file` without a heredoc in a Bash call: it waits on stdin until the tool times out.
- `hmi-cpp/` is LF (`.gitattributes`): it is built on the Pi; the kiosk script and the unit must stay LF.
- Measure on the Pi GPU before keeping a render optimisation: the layer cache (render target + NavBall-only
  frames) matched a full redraw pixel for pixel and helped in software, but on the V3D (kmsdrm/opengl, 2520x1680,
  `--bench 300 [--bench-anim] --layer-cache on|off`) a full redraw took 2.8 ms draw + 11.8 ms present while cached
  frames took 5.3 + 20.5 ms with the same CPU. Default `layer_cache = "off"`.

## Testing when the Pi is unavailable

- `./ci test_hmi_container` builds Debian Bookworm + SDL2 and runs ctest plus the C++ client against kspsim,
  headlessly with no external runtime network. Requires a running Docker engine; default `linux/arm64`,
  override `HMI_PLATFORM=linux/amd64` or `linux/arm/v7`. Sources are read-only; artifacts and separate
  architecture caches live in `build/hmi-container/<platform-with-dashes>/`.
- Use this for logic, rendering and protocol checks. It cannot validate fbdev hardware, kiosk boot or Pi
  performance. Do not claim container tests passed unless Docker actually ran them.
- Docker Desktop on macOS may expose its CLI only under `~/.docker/bin`; the container target adds it
  to PATH when needed. A context skin can arrive before `Display` exists: require the telemetry context
  message and the selected display skin, rather than assuming the display logs `(context)` instead of
  `(config)`. Keep discovery disabled in the isolated simulator run.

## Interactive desktop without the Pi

- `./ci hmi_desktop` starts the actual Tk simulator and C++ SDL window together, accessed through
  `http://localhost:6080/vnc.html?autoconnect=true&resize=scale` (noVNC). Docker publishes only host
  loopback 6080; kRPC 50300/50301 and context UDP 50002 stay inside the container. Discovery is disabled.
- Stop with `docker stop ksphmi-desktop`; rerun the command after source changes to rebuild. Stop the
  desktop before automated tests for that architecture: they share `build/hmi-container/<platform>`.
- `./ci test_hmi_desktop` invokes actual Tk skin/throttle widgets with the real C++ HMI running, checks
  the skin was applied over UDP and the throttle changed over kRPC. `check_hmi_desktop` in verify.py
  reports `desktop/smoke.json` and detects stale results. This covers desktop interaction, not fbdev.
- Container source copies must preserve timestamps for incremental CMake builds. Desktop packages
  (Xvfb, Openbox, x11vnc, noVNC, websockify, python3-tk) belong in the image, not on the Mac.
- `hmi_desktop` is idempotent for a running session: print its URL before building or creating another
  container. A second invocation must not fail with a Docker name conflict or silently replace the session.

## Native macOS builds

- Keep C++17 portable: include `<algorithm>` for min/max and do not capture structured bindings in
  lambdas (C++20). Use ordinary local variables when a lambda needs a pair's members.
- `fbdev.cpp` compiles its Linux implementation only on Linux; other platforms throw a clear error
  for fbdev while supporting SDL and off-screen output. `config.cpp` uses `_NSGetExecutablePath` on
  macOS instead of `/proc/self/exe`; Canvas can use system Arial Bold when Linux fonts are absent.
- Validate native support with `./ci test_hmi` and `./ci hmi --demo --screenshot build/hmi-macos-demo.png`.
  Core tests need loopback sockets; a sandbox that blocks binds can leave the fake server waiting.
- A build tree OUTSIDE `hmi-cpp/` (e.g. `cmake -B ~/wk/devKSP/p2-builds/x`) cannot find `assets/`: ctest then fails
  with "planet material ./assets/bodies/kerbin.bmp: Parameter 'src' is invalid" and vessel fixture counts. Run
  `KSPHMI_APP_DIR=<checkout>/hmi-cpp ctest --test-dir <build>` (and the same for `ksphmi_render_tests`).
- Arial Bold (Mac fallback) is wider than the Pi's FreeSans Bold: a label fitted to a room shrinks more on the Mac,
  so "smaller than landscape" checks fail only there (visual QA T-03, Classic gauge labels). Fit to the room the
  cell really has instead of loosening the check; a label that fits at full size is unchanged on the Pi.
- SDL's software rasteriser (every `--screenshot`, the tests) can leave the pixel row just above a triangle fan's
  horizontal edge open: `Canvas::rounded_rect` showed its backing through the top-left corner (CL-20). Opaque fills
  overlap the corner fans by a row; check corner work with a pixel test, not by eye.
- Every address a screen draws goes through `shown_address()`, also on the touch panel (CL-13): `Display`
  registers the kRPC host with `add_hidden_name()`. Test hidden output with the `hide` overloads
  (`shown_address(text, names, true)`, `touch_status_lines(s, true)`): the test build does not set the option.
- The `screenshots` / `web_service` ctests can fail when several agents build and test in parallel on one Mac;
  `ctest --rerun-failed` passing alone shows it was contention, not the change.
- Link status (R-007): `Snapshot::link_lost` is set in `Source::publish` (Connecting after a published link);
  every skin's header word comes from `link_status()` in `cautions.hpp`. Apollo VAB lamp legends with a reach mark
  (R-005) are part of the art key, so the cached art rebuilds when a destination's shortfall changes.

## VAB ship report (2026-11-15, phase 1)

- In the `vab` scene `ShipReportPoller` (telemetry.cpp) polls `KSPHMI.Revision` at 2 Hz on the session's RPC
  connection and fetches `KSPHMI.ShipReport` only on a new revision. Any `RpcError` (no KSPSerialIO.Hmi.dll, no
  kRPC, other scene) or a rejected text leaves `Snapshot.ship` null: the static cards stay and the session lives.
  Log: `ship report unavailable (static VAB cards): ...` once per reason, `ship report: revision N, ...`.
- Format v1 lives in four places that must agree: the plugin's `ShipReportFormat.cs`, `src/shipreport.cpp`,
  `tools/kspsim/ships.py` and the fixture `hmi-cpp/tests/data/ship_report_v1.txt` (tested by all three;
  `check_ship_report_contract`). Bump `v` for anything an old Pi would misread; new line kinds are ignored.
- Apollo's VAB art is keyed only by size and `[vab]` config (fixed 4 detailed stage rows, the target ring is art), never by
  the ship. `KSPHMI_SHOTS=DIR` writes `classic_vab*.png` / `apollo_vab*.png` from the fixture.
- End to end without the game: kspsim `--scene vab --ship heavy|kerbal_x|pending|none` and
  `ksphmi --address 127.0.0.1 --config <toml with discovery = false and the sim ports> --screenshot`.
- The TOML subset now accepts dotted tables (`[vab.destinations]`); destinations are `name = m/s`, max 12.
- Change readout (2026-12-11, docs/hmi.rst "Change readout"): `ShipChangeTracker` runs in `Source::publish` (every
  source) and fills `Snapshot::ship_change`; `Display::ship_change_readout` draws it after the skin and the source
  badge, in a per-skin header slot (`ApolloSkin::change_slot` for Apollo / Steampunk). Pixel skins letter in fixed
  faces, so units do not shrink there: the fit drops figures from the end. `KSPHMI_SHOTS` writes
  `SKIN_vab_change_{landscape,portrait}.png`; `vab_change_readout_sits_in_a_free_part_of_every_header` checks the slot.
- TWR colours (2026-11-15): `twr_level()` in shipreport.cpp is the one rule for both skins and the apollo LAUNCH TWR /
  UPPER TWR lamps (`[vab] launch_twr_min/launch_twr_warn/upper_twr_warn`); only stages with delta-v are judged. The
  apollo VAB header uses its own lamp table (`VAB_LAMPS`, fitted on its own so the flight lamps keep their size);
  `ApolloSkin::on_lamp` reports every lamp evaluated live for tests.

- Editor modes (0.19.5.0): optional editor/ac/seat/inv/cargo/sp lines keep format v1 backward compatible.
  editor_report_v1.txt is the cross-language fixture. Use the existing skins and include mode in Apollo
  static-art keys, never crew, action or inventory contents. Set KSPHMI_SHOTS inside WSL for real captures.

- Screenshot integration tests must let --seconds end the HMI normally: SIGTERM bypasses main exit and
  does not save --screenshot. Assert that each fresh capture exists before recording smoke.json as passed.

- The Pi is shared with the KSP2 Redux port (C:\Users\alanl\wk\KSP2_decompilation). Its drop-in
  ~/.config/systemd/user/ksphmi.service.d/60-redux.conf overrides ExecStart with a ~/ksphmi-redux build, so
  `./ci deploy_hmi` then installs ~/.local/bin/ksphmi but the screen keeps the Redux binary. Before trusting a
  deploy, check `systemctl --user cat ksphmi.service`; never remove the drop-in without the user. Per-user settings
  (skin etc.) go in ~/dev/run/ksphmi/config.local.toml, which installs never replace.

- `./ci hmi` natively: game on 127.0.0.1; `--desktop` fills a secondary monitor with
  SDL_WINDOW_FULLSCREEN_DESKTOP (plain window when there is only one display). Unverified on the real
  two-monitor setup (only one display was connected when ported).
- `./ci hmi` in WSL (fallback; ci sets KSPHMI_WSLG=1, which keeps the plain anchored window):
  WSL runs with NAT networking, so 127.0.0.1 is WSL, not Windows. Without --address
  it targets the Windows host (default-route gateway) and exports KSPHMI_REDUX_ADDRESS. `--desktop` +
  `[display] monitor = auto` opens a plain window on the last SDL display. WSLg (secondary monitor at
  175%) drew NOTHING for full-screen, borderless or maximized X11 windows there. Its display bounds are
  physical pixels but Windows places windows in logical units: anchor at the display origin, size from the
  Windows work area (ci does it). New windows can open behind the active window (user confirmed visible
  after clicking the taskbar icon). If no WSLg window shows at all, `wsl --shutdown` (ask: it stops all
  WSL users) revived it. Check with a Windows screen capture (CopyFromScreen), not the HMI log.
  Unverified: Windows Firewall for inbound WSL traffic.
- VESSEL panel looks wrong in game: dump `conn.ksphmi_flight.vessel_shape()` with the venv krpc client and
  compare each hull's extents with `part.bounding_box(root.reference_frame)`. Plume FX meshes (Waterfall) sit
  under the part model, stay enabled at zero throttle and stretched outlines tens of metres (fixed 0.19.7.1 by
  skipping effect shaders); kRPC's own bounding boxes include them too, so they are not ground truth.
  0.19.7.2 (user: "se ve perfecto", 2026-11-16) also skips LaunchClamp parts, turns the view to the root's
  forward axis when wider, and skips meshes far outside their part's colliders: struts and fuel lines are
  skipped that way by design (`vessel view: skipped mesh` in KSP.log names each one with its shader).
  Render a dumped shape with a stdlib PNG rasterizer to look at it before asking the user.
- `deploy_hmi` from WSL hung once (2026-12-04, 15+ min) on its last step, the Windows `ssh.exe ... journalctl -n 15`
  print, after the install and restart had worked (since 2026-12-05 the smoke test replaced that print and every
  one of its ssh calls runs under `timeout`, as does `./ci hmi_logs`). Check the Pi directly (`systemctl --user status ksphmi`, the
  binary's mtime, the perf line in the journal); if the new HMI is running, kill only that ssh process and send
  the INFO by hand (the script exits 143 and skips it). Run long deploys with `run_in_background`.
- Checking what the user sees (2026-12-04): Pi live screenshot `ssh ksphmi 'pkill -USR1 -x ksphmi; sleep 1; cat
  $XDG_RUNTIME_DIR/ksphmi-shot.png' > F` (2520x1680 single, 1680x2520 portrait main canvas in dual mode; downscale with `convert -resize 1260x840`, crop details); the Pi
  journal's perf line now carries `textures N, MB M (peak, target sizes, failed)`, and GPU memory per process is in
  `/proc/$(pgrep -x ksphmi)/fdinfo/*` (`drm-total-memory`; v3d BOs count as "shared" RAM in `free`). Live game data:
  the venv krpc client at the WSL default gateway (`ip route | awk '/default/{print $3}'`), read-only; dump
  `conn.ksphmi_flight.map_view()` etc. into the scratchpad for offline replays (`ksphmi --map-report FILE`).
- The browser HMI in a REAL browser from WSL: Windows Chrome headless, `"/mnt/c/Program Files/Google/Chrome/
  Application/chrome.exe" --headless=new --ignore-certificate-errors --enable-logging=stderr --v=0
  --user-data-dir='C:\Temp\X' --screenshot='C:\Temp\x.png' --window-size=1280,800 https://<pi>:8443/`; console
  lines appear as INFO:CONSOLE in stderr. Node-only tests missed both web bugs of 2026-12-04 (IDBFS lookup,
  WebSocket GUID).
- Desktop HMI logs (2026-12-04): `./ci hmi` tees to build/hmi-logs/ksphmi-DATE.log and latest.log (Mac, Windows,
  WSL); ask mac-hub for that file instead of the Terminal scrollback. The Pi: journalctl _SYSTEMD_USER_UNIT=ksphmi.service.
- Which build runs where (2026-12-04): the waiting / LINK SEARCH screen of every skin shows "KSP KONTROLLER HMI build
  <hash>[+] <date>" and the start log line has it too (`build_id()`, generated at build time by
  hmi-cpp/cmake/buildinfo.cmake; "+" = built with uncommitted hmi-cpp changes; "unknown" without git, e.g. hmi-ios).
- Resources on kRPC (2026-12-04): `SystemsStreams` streams the six fixed slots (RESOURCE_NAMES) plus every other
  name from `Resources_get_Names` read at each topology change (LqdMethane and mod propellants were invisible
  before); `hmi_resource_names` appends them after the six, `hmi_resource_label` splits CamelCase
  ("LQD METHANE"). Check a live vessel's names with the venv krpc client before assuming a resource is absent.
  A bump on one part that the game does not show (2026-12-03, Tundra Rodan pod's nose shroud drawn open): the
  shape was measured on the scene's first frames, in the model's rest pose, before KSP applied the part's
  animation (read `ModuleAnimateGeneric` fields with kRPC: `m.field_list`, each `f.name` / `f.value`;
  `animTime` vs the cfg's `closedPosition`). The address from WSL is the default gateway
  (`ip route | awk '/default/{print $3}'`), not 127.0.0.1. Since 0.19.9.0 the shape is measured again 1 s and 4 s
  after each rebuild; a part animated later (shroud, panels) only updates on the next vessel change.
  Game freezes of seconds on staging / action groups (0.19.30.0, 2026-12-04): `vessel view rev N ... T ms` lines of
  4-6 s were the wireframe built on Unity's thread, three times per change. Since 0.19.32.0 the line splits
  `Unity's thread U ms over F frames (busiest B ms ...)` from `pool thread W ms`: a busiest over ~4 ms is a
  regression; re-measures log `re-measure unchanged (signature ...)` when they skip. Benchmarks run offline:
  `tools/plugin-shipreport-tests` prints `vessel wire: ... ms (0.19.30.0: ... ms)` and `camera encode 960x540: ...`.
- ORBIT target / encounter (2026-11-16): this install's kRPC has no `Orbit.time_of_closest_approach` or
  `distance_at_closest_approach`; use `Orbit.next_closest_approach(target_orbit)` (a `ClosestApproach` object:
  `ut`, `distance`, `position(frame)`, `target_position(frame)`; C++ `Orbit_NextClosestApproach`,
  `ClosestApproach_get_UT`, `ClosestApproach_Position`). KSP's `position_at` of a future patch around another
  body adds that body's CURRENT position: build an encounter from the vessel's and the moon's states at the
  entry UT (`time_to_soi_change` is relative to now) read from their orbits around the current body.
  The ORBIT view fit has hysteresis (grows at once, shrinks after 2 s under 60 %): a test that draws a big
  orbit then a small one on the same Display must advance `Snapshot::received` by more than 2 s.
- Names, not IPs (2026-11-16): Pi kspKontrollerPi.local (ssh alias ksphmi), PC <hostname>.local (Windows' own
  mDNS), Mac Alans-MacBook-Air.local. `deploy_hmi` writes the PC name into ~/dev/run/ksphmi/env when the Pi resolves it
  to the PC; the probe uses `ssh -4` because a .local alias makes ssh arrive over IPv6 link-local (fe80::...%eth0,
  unusable by the IPv4-only HMI). Windows' first getaddrinfo of a .local name can fail once (11001/11003): retry.
- PC on Ethernet and Wi-Fi in one LAN (2026-11-17): Dnscache answers <hostname>.local on both, the Redux source
  flipped .17/.29 about 12 times in 30 min. Fix: elevated `tools/windows/mdns-prefer-ethernet.ps1 -Install`
  (firewall group "KSPKontroller mDNS" blocks UDP 5353/5355 on wireless only while wired shares the LAN; SYSTEM
  task re-applies on network events). `verify.py --lan-only` checks it. On the PC itself getaddrinfo of its own
  name lists every adapter (even WSL vEthernet): judge from the Pi (`getent hosts PC.local`) or -Status.
  PowerShell variables are case-insensitive: `$rules` overwrote `$Rules` in the first draft of that script.
  Git Bash `sed -i` rewrites CRLF files as LF: edit docs with Python only.
- Pi IP changed after a reboot (2026-12-05: .56 -> .48 via DHCP): Windows kept the old address for
  kspKontrollerPi.local, so `ssh ksphmi` and ping failed while the Pi was up. Find the Pi by its MAC
  (never written here, the repo is public: the router's client list, or `ip link` on the Pi) with PowerShell `Get-NetNeighbor`, connect by IP with `-o HostKeyAlias=kspKontrollerPi.local`;
  the name resolves again shortly after. A DHCP reservation in the router avoids it. Replugging the
  15.6in monitor's HDMI can reboot the Pi; with no monitor at boot ksphmi falls back to fbdev 1024x768.
- Dual-homed PC (2026-11-18): a PC on Ethernet and Wi-Fi answers its mDNS name with one address at a time, so
  the endpoint flipped (.17 <-> .29); getent returns one address, so picking among answers cannot help. Set the
  PC's Ethernet MAC as `[krpc] prefer_mac` in ~/dev/run/ksphmi/config.local.toml (never .../env: deploy_hmi rewrites
  it; never commit a MAC). endpoint.cpp reads /proc/net/arp (a MAC appears only after traffic, so it pokes the
  other answers with an empty UDP datagram) and stays sticky. A discovered kRPC number now gives way to the
  configured name after one failed connection (the Mac kept a stale 192.168.0.152 for hours after a LAN change).

## Cockpit panel scene (2026-11-16, docs/hmi.rst "Cockpit panel")

- One `cockpit_layout()` for every skin (geometry, hit test, tests); each skin only supplies a `CockpitPainter`
  built from its real helpers (Apollo `lamp`/`frame`/segments, GameSkin `Paint`, Classic theme). Never fork the
  layout per skin; add a painter override instead.
- A lamp is lit only by the snapshot. `CockpitInput` keeps clicks as "sent" until the game reports the change and
  blinks amber after 1.5 s without it. Clicks produce the same `Command` as the key, into the same queue.
- `CockpitStreams` exist only while the panel is shown (`Source::set_cockpit`) and never block the telemetry loop:
  part lists and the current stage are streams; adding streams and the Part.Stage/Title scan run as queued steps
  within 40 ms per sample. A blocking 90-part scan over the Mac's Wi-Fi (~50 ms per call) delayed clicks and the
  first sample by seconds (2026-11-16): never add a per-part synchronous loop to the telemetry thread.
- Click latency: in flight `KrpcSource::command_loop` sends commands on their own thread (shared Client,
  `invoke` holds `rpc_mutex_`), with a cached Control object; panel toggles carry `Command::set` and cost one call.
  Read `key: ... (queued N ms, kRPC N ms)` in the log before blaming the game. The Mac is on Wi-Fi (~50 ms per call,
  spikes ~250 ms), the Pi on Ethernet: compare the two machines' logs, not their absolute speed.
- kRPC 0.7 facts: `Parachute.SafeState` / `Cut` exist; `Control.Parachutes` cannot be set to false; there is no
  `Parts.InStage`, so the next stage is `Part.Stage == CurrentStage - 1` over `Parts.All`.
- Apollo's non-flight panel is light grey with dark `INK`: text over dark wells (scene ribbon, grey veils) must use
  `key_ink()` / `veil_ink()`, not `ink()`. The KSP 1/2 group title bars are about 4.1u tall, so panel content
  starts 4.6u below a frame's top in every skin.
- The Pi has a USB multitouch panel (wch.cn 27c0:0859, /dev/input/event4) on its 1920x1080 monitor. SDL KMSDRM
  sends only SDL_FINGER* for it (no window, so no synthesized mouse): main.cpp drives clicks from the primary finger
  (touchinput.hpp, `touch_*` tests) with SDL_HINT_TOUCH_MOUSE_EVENTS=0. No 'click:' on a tap: check the log's
  `touch device:` line, then `evtest`. A USB mouse works too; the fbdev fallback has no SDL input. The full-screen cursor shows on motion and hides after 3 s.
- On macOS the system `python3` has no `krpc`: run kspsim's tests with `build/venv/bin/python`.
- Never use `M_PI` in hmi-cpp: MSYS2 UCRT64 (the native Windows build) does not define it; use the project's `PI`.
  Also include `<cstdint>` explicitly for `uint32_t`, and never name a variable `near` / `far` (`<windef.h>` macros:
  `expected unqualified-id before '='`); Linux/Pi builds hide both (2026-11-18, endpoint.cpp).
- MechJeb on the shared install is 2.15.3 (MechJeb2.dll, MechJebLib.dll; no KRPC.MechJeb): the MechJeb scene reads it
  through our own KSPHMIFlight procedures by reflection (docs/hmi.rst "MechJeb scene").
- MechJeb 2.15.3 Ascent Guidance (MechJebModuleAscentMenu IL, read with REA inspect_managed_members + a tiny IL
  walker; REA has no managed decompiler on Windows): Engage/Disengage = `Ascent.Users.Add/Remove(menu)` (menu =
  `core.GetComputerModule("MechJebModuleAscentMenu")`); launch buttons only when `LandedOrSplashed` and
  `Target.NormalTargetExists` (rendezvous hidden for AscentType 1): rendezvous = `LaunchingToRendezvous=true`,
  `StartCountdown(vs.time + menu.TimeToPhaseAngle(LaunchPhaseAngle, MainBody, vs.longitude, TargetOrbit))`; plane =
  `MechJebLib.Functions.Astro.MinimumTimeToPlane(rotationPeriod, lat, celestialLongitude, LAN - LaunchLANDifference,
  inc)` -> (time, inclination), countdown + `DesiredInclination.Val = inclination`; abort clears the four
  `LaunchingTo*` and `TimedLaunch`. Launching does not engage the autopilot. `set_AscentType` also calls
  `DisableAscentModules`: write the path through the property, not `AscentTypeInteger`.
  `TMinus` is a countdown only while `AP.TimedLaunch` is true (set by StartCountdown): the bridge omits
  `ascent.t_minus` otherwise. `TC.FlameoutSafetyPct` is a percent (5), the report a fraction (0.05):
  `MechJebMap.Entry.Divisor` converts both ways; check each `*Pct` member's unit before mapping it.
- Reading a managed DLL's members and calls (2026-12-02): `tools/managed-inspect/` (`members` = fields/properties/
  methods, `il` = only call/field/ldstr/ldc.i4 operands as `Type::Member`; README there). This is how the MechJeb
  2.15.3 phase 2 members and each window's engage calls were read. Copy the DLL to a scratch folder first.
- MechJeb 2.15.3 phase 2 (2026-12-02): core fields `Attitude`, `Thrust`, `Target`, `Node`, `Landing`, `Airplane`;
  others via `core.GetComputerModule("MechJebModuleX")`. Autopilots engage with `module.Users.Add(window)` and
  disengage with `Users.Remove(window)` (window = its display module): Rendezvous ->
  MechJebModuleRendezvousAutopilotWindow, Docking -> MechJebModuleDockingGuidance, Airplane ->
  MechJebModuleAirplaneGuidance. Node executor: `Node.ExecuteOneNode(controller)` / `ExecuteAllNodes(controller)` /
  `Abort()` (controller = the Maneuver Planner module). Landing: `Landing.LandAtPositionTarget(guidance)`,
  `LandUntargeted(guidance)`, `StopLanding()`, `SetTargetKSC(core)`; target via `Target.SetPositionTarget(body, lat,
  lon)`; `targetLatitude/Longitude` are EditableAngle (implicit to double). Translatron: `SetMode(TMode)` (OFF,
  KEEP_ORBITAL, KEEP_SURFACE, KEEP_VERTICAL, DIRECT), EXEC = `Thrust.TransSpdAct = trans_spd.Val`, `PanicSwitch()`
  (stages away). Smart A.S.S.: set `target` (Target enum 0-22) then `Engage(true)`; `mode` follows
  `Target2Mode[target]`. Spaceplane: `autoland.runway = runways[guidance.runwayIndex]` then `Autoland(guidance)`,
  `AutopilotOff()`; airplane holds via `EnableHeadingHold()`/`Disable...` etc.
- MechJeb Maneuver Planner (2026-12-02): static `MechJebModuleManeuverPlanner._operation` (Operation instances
  shared with its window), chosen `_operationId`; each operation's static `_timeSelector` has private
  `_allowedTimeRef` (TimeReference values) and `_currentTimeRef` (an index into it), `LeadTime`,
  `CircularizeAltitude`. `MakeNodes(orbit, UT, core.Target)` returns ManeuverParameters (dV, UT), placed with
  `VesselExtensions.PlaceManeuverNode(vessel, orbit, dV, UT)`; Create appends after the last node (its nextPatch
  and UT), Change replaces it.
- MechJeb report contract (2026-12-02): fixture `hmi-cpp/tests/data/mechjeb_report_v1.txt`; keep four copies in step
  (plugin MechJebFormat/MechJebMap, hmi-cpp, kspsim, fixture). The plugin test builds the report from fake classes
  named like MechJeb's members and must match the fixture byte for byte: adding keys means adding fake members too.
- A new member of an aggregate such as `Command` or `MjControl` needs a default initializer (`std::string key{};`):
  clang's -Wmissing-field-initializers otherwise warns at every `{Command::Kind, value}` brace in the code base.
- Apollo/Steampunk frame titles sit on the frame line, a few pixels above the frame rect: an overlay (the MechJeb
  keypad) needs an opaque backdrop about 1u larger than its frame, and text-containment tests must use that backdrop.
- The macOS KSPHMI_SHOTS / --screenshot runs are the quick review loop: `build/hmi-cpp/ksphmi --demo --skin S
  --flight-scene mechjeb --mechjeb-page ascent --size 1024x768 --screenshot X.png` catches cramped 4:3 layouts.
- pi-hub's headless daemon (`tools/agent_daemon.py`) uses Claude Code rules where a deny beats an allow: to permit one command (the exact `systemctl --user restart agent-mailbox.service`), narrow the deny (ksphmi restarts, generic start/stop) instead of adding an allow under a broad deny. `tools/test_agent_daemon.py` runs on Windows too now (msvcrt lock); also run it with `wsl -e python3 -m unittest tools/test_agent_daemon.py`. Substring checks for `start` also match `restart`.
- The daemon is cross-platform (2026-11-18): one per hub (machine), profiles `pi`/`workstation` (`agent_daemon.py --config ... profile` prints them), installers in `tools/agent_daemon_install.py` (always `--dry-run` first; agents never run a real install). Claude Code prefix rules do not catch `git -C <path> push`: deny it with a middle wildcard (`Bash(git -C * push*)`). Windows rule paths are `//c/Users/...`. A text-mode `read_text` already turns CRLF into LF, so do not `.replace('\r\n', ...)` in tests, and never write `\r\n` escapes through a bash heredoc into Python source (they arrived as raw newlines).
- Daemon for another repo (2026-11-18, mailbox #378/#380/#381): keep the *tools home* (KSPKontroller: venv, agent_daemon.py, agent_mailbox.py, configs) apart from the *work repo* (claude -p cwd, Edit and git -C root). `agent_daemon_install.py --repo <work> [--tools-dir <KSPKontroller>]`; foreign repos get the `foreign` profile and run tests only if `<work>/.claude/agent-daemon.json` declares them. Mailbox rules and the prompt use absolute tools-home paths. In Git Bash, `/Users/...` arguments to a Windows python are rewritten to `C:/Program Files/Git/Users/...`: prefix `MSYS_NO_PATHCONV=1` for macOS dry runs.
- Stale daemon pause (2026-11-21, mailbox #673): `pause` records the holder (nearest claude/codex ancestor PID + start time) and the daemon clears the pause when it exits, its PID is reused or the lease is idle >10 min. On Windows the venv `python.exe` is a launcher that starts the real interpreter as a child: `os.getppid()` of the script is that short-lived launcher, never the session, so walk ancestors (ctypes Toolhelp32 + GetProcessTimes) and skip python names. A Windows PPID can point at a reused PID: a parent younger than its child is not the parent. Unreadable process tables or an unreachable server must keep the pause (unknown, not gone).
- Running cross-built tests on the Pi without a deploy (2026-11-21, #622): stage with `git archive HEAD hmi-cpp | tar -x --strip-components=1`, never `git archive HEAD:hmi-cpp` (a subtree archive loses the `hmi-cpp/** eol=lf` attribute and CRLF fixtures fail 5 ksphmi_tests checks); copy build/hmi-cpp-pi/ksphmi_* into build/, `chmod +x` them on the Pi (exec bits are lost from Windows), run under the pi-deploy lock in /tmp and remove it; Git Bash tar needs `--force-local` for C:/ paths. WSL `E_FAIL` at start: the user runs `wsl --shutdown`.
- SSH from WSL (2026-11-22, #1062): the `ksphmi` alias exists only in Windows OpenSSH's config; WSL's `ssh` says "Could not resolve hostname ksphmi". Use `/mnt/c/Windows/System32/OpenSSH/ssh.exe ksphmi ...`, and for git `GIT_SSH_COMMAND=/mnt/c/Windows/System32/OpenSSH/ssh.exe git push ksphmi:dev/run/xfer/KSPKontroller.git ...` (the Mac<->PC transfer repo on the Pi). Verify with `git ls-remote` afterwards.
- Kerbal on EVA (2026-12-01, docs/hmi.rst "Kerbal on EVA"): kRPC's vessel axes on a kerbal put the nose at its head and the belly at its face, so Flight.Pitch reads +90 while it stands; re-base with `kerbal_attitude` (quarter turn about the right axis) and `euler`. Draw only what a kerbal has: no stages, side view, SAS/RCS/throttle/node; resources by native name (EVA Propellant). Every skin's static art cache must key on `s.eva()`. `--demo-eva` / `demo_eva()` is the fixture. The live game is read-only for agents: a background `krpc` poll that waits for `VesselType.eva` can capture real data without touching the game.

- Clickable outside COCKPIT (P2, 2026-12-05): INSTRUMENTS' button rows come from `instrument_buttons(c, skin, eva)`
  (display.cpp, from flight_layout()) and go through `CockpitInput::press` like the panel (R-010); ribbon tabs take
  clicks in `ribbon_tab_hits(c, skin)`, taller than the art (R-011), checked first in main.cpp. Add a new clickable
  INSTRUMENTS control there, not as a rect computed inside one skin's draw code.
- `Rect::inflate(dx, dy)` changes the WHOLE size (pygame): an inset of d per side is `inflate(-2 * d, -2 * d)`.
- Apollo / Steampunk `label()` letter-spaces text one character at a time: a `Canvas::on_text` hook sees single
  letters, so text tests join the strings found inside a rect before looking for a legend.
- ctest from a build dir outside `hmi-cpp/` (e.g. `/Users/alan/wk/devKSP/p2-builds/X`) fails core / render /
  screenshots with "font not found": run it with `KSPHMI_APP_DIR=<worktree>/hmi-cpp ctest --test-dir <build>`.

## VESSEL wireframe (2026-12-04, plugin 0.19.10.0, docs/hmi.rst "VESSEL wireframe")

- Vessel Viewer's look: `src/vesselwire.cpp` (core: parser, VV colour rules, spin/tilt projection, `WireRaster` 1 px
  Bresenham into an ARGB buffer) and `Display::vessel_wire` (streaming texture, redrawn at most 15 Hz or on a data /
  mode / size change). Spin and cone pulse come from `Display::draw`'s `now`: frames drawn at different times differ,
  so test `Screen` calls `hold_vessel_spin(30)` (the layer-cache pixel tests failed by thousands of pixels without
  it). `c_.flush()` before `SDL_UpdateTexture`: the batch may still hold the previous copy of the texture.
- Modes: `VesselMode` (REAL, WIRE, FUEL, HEAT, STATE; `VESSEL_MODES` = 5, STAGE removed 2026-12-04, the wire
  format still carries `p=stage,root` and `stages=`, parsed and unused); `KeyResult::vessel_mode` is a step count
  (Ctrl+0 = 1, numpad 0 = presses since the last sample), `vessel_pick` a clicked button. `--vessel-mode M`
  (`parse_vessel_mode`, any case; `stage` logs a warning and starts on REAL); `--vessel-heat` still works. There is no
  `[display] vessel_mode` config key (only `vessel_3d` and `vessel_view`).
- Fixtures: `vessel_wire_v1.txt` + state = the contract (synthetic rocket generated in
  tools/plugin-shipreport-tests/VesselWireTests.cs; `KSPHMI_WRITE_FIXTURES=1` rewrites; also embedded in
  src/vesselwire_fixture.cpp, test_core compares). `vessel_wire_kerbal_x_*v1.txt` = the `--demo` vessel and kspsim's,
  read from `find_app_dir()/tests/data` (embedded fixture as fallback): regenerate with `tools/craft_wire.py` +
  `PluginShipReport.Tests.dll --wire-dump` (commands in docs/hmi.rst).
- `.mu` gotchas met writing tools/craft_wire.py: KSP replaces a model's root transform (Size1Tank_03.mu's root sits at
  (24, 7.5, 13): tanks scattered until it was ignored); old models carry stray 4-byte values after the root transform
  (skip unknown entry ints, as the reference importer does); the Mainsail v1 (`liquidEngine1-2`, used by the stock
  Kerbal X) exists only under Squad/zDeprecated, whose other parts reuse current names (prefer current ones); a legacy
  `mesh = model.mu` may name no file (KSP takes the folder's .mu); variants hide `GAMEOBJECTS`, ModuleJettison hides
  the shroud with nothing on its bottom node. In Python `self.pos += 4 * self.int()` loses the advance made inside
  `int()` (the target is read first): read into a variable first.
- Cost (PC, WSL): 0.6-0.8 ms per raster for 16 000 edges; the 1920x1080 VESSEL scene 2.7 ms per frame (old shaded
  side view 4.9 ms). Pi frame rate with a full-budget live vessel not yet measured.

## MAP VIEW scene (2026-12-04, plugin 0.19.14.0 / 0.19.16.0, docs/hmi.rst "MAP VIEW scene")

- Files: `mapview.hpp/.cpp` (core: report parser, `MapOrbit` Kepler propagation, `map_from_snapshot` kRPC
  fallback, `MapControl` FOLLOW GAME / FREE camera, `MapProjector` perspective + ray-sphere occlusion),
  `mapview_fixture.cpp` (embedded fixture), `mapscene.hpp/.cpp` (layout, hits, `MapRenderer`: stars, UV spheres via
  `Canvas::triangles`, halos, lines, markers). Plugin `MapViewFormat.cs` (plain) + `MapViewReport.cs` (game).
- Frame: KSP's inertial frame = `Planetarium.Zup.LocalToWorld(world.xzy)` (read from `Orbit.getPositionFromTrueAnomaly`
  IL with `tools/managed-inspect` il: it adds `Zup.WorldToLocal(OrbitFrame vector).xzy` to the body's position).
  Orbits travel as elements plus `OrbitFrame.X` / `Y` (p, q), so the Pi never needs KSP's angle conventions.
  kRPC's body frame is left-handed with y north: swap y and z for the map's frame.
- Patches not around the vessel's current body must be anchored relative to that body (`here(t) + B(start) -
  here(start)`): absolute heliocentric positions put the Mun flyby 200,000 km off (Kerbin moves ~9 km/s).
- The fixture's game is computed by `tools/plugin-shipreport-tests/map_scenario.py` (writes `MapViewSample.cs`);
  `KSPHMI_WRITE_FIXTURES=1` on the plugin tests rewrites `map_view_v1.txt`; then copy it into
  `src/mapview_fixture.cpp` (test_core compares). A grazing flyby needs the transfer apoapsis well past the moon's
  orbit (12.8 Mm for the Mun) or the flyby is almost radial (e ~ 1.0005, through the Mun).
- Software renderer cost: a textured sphere and its translucent halo over a quarter of a 2520x1680 screen cost
  ~15 ms per frame on the PC; a scaled blended `RenderCopy` is just as slow. Large spheres go through a cached
  texture at screen size (only the part inside the view, copied 1:1) redrawn when a quantised key (view, turn,
  light, screen position) changes. Render targets: save `SDL_GetRenderTarget` and the canvas clip, set the clip to
  the whole canvas before `set_target` (it re-applies the clip on the new target), restore both after.
- **GPU texture leak (2026-12-04)**: never size a render target by something that changes per frame (zoom, camera,
  sphere square). SDL 2's GL renderers keep one FBO per target size and never detach; a deleted texture stays
  attached and allocated. MAP VIEW's sphere caches pinned 4 GB of v3d buffers in 50 min, then Mesa logged
  `Failed to allocate device memory for BO` and the KSP1 skin kept stale MAP VIEW art under "waiting for game"
  (SDL hands back a texture without storage: no SDL error). Rules: every texture through `gpu::create` /
  `gpu::from_surface` / `gpu::destroy` (`gputextures.hpp`: counts, glGetError check, FBO detach); full-screen art
  builds draw a plain background and retry each second on failure. Watch it on the Pi:
  `for f in /proc/$(pgrep -x ksphmi)/fdinfo/*; do grep -h drm-total-memory $f; done` (a healthy HMI holds ~85 MB)
  and the perf line's `textures N, MB M (... target sizes T, failed F)`. v3d buffers are shmem: they show as
  "shared" RAM in `free`/`/proc/meminfo` Shmem, not in the process RSS; CmaFree is not the limit.
- Reproduce GL leaks on x86 without the Pi: `LIBGL_ALWAYS_SOFTWARE=1 SDL_RENDER_DRIVER=opengl` (llvmpipe keeps
  textures in process RAM, so VmRSS shows them); WSLg's default d3d12 driver hides them in Windows GPU memory.
- Screenshots: `ksphmi --demo --flight-scene map --map-camera free,-120,20,30000,body --size 1920x1080
  --screenshot F` (follow is the default); `--bench 60 --offscreen` for costs. Markers behind a planet are hidden
  (the follow fixture view hides the node: test markers on the FREE transfer view).
- Live game report into a file and onto the demo (2026-12-04, plugin 0.19.16.0): `build/venv/bin/python` with
  `krpc.connect(address=<WSL default gateway>)`, `conn.ksphmi_flight.map_view()` / `.map_camera()`; then
  `ksphmi --demo --flight-scene map --map-report FILE --map-camera ...`. Never commit the user's vessel names:
  fixtures `map_view_suborbital_v1.txt` / `map_view_pad_v1.txt` were made from such a dump (stock bodies only,
  vessels renamed, Kerbin moved along its orbit so the Sun lights the pad).
- Outside KSP's map, `PlanetariumCamera`'s transform follows the flight camera (|eye| ~ 50 m) while its
  `Distance` / `camHdg` / `camPitch` keep the map's values: the plugin rebuilds the pose the map opens with from
  `MapView`'s saved private `camHdg/camPitch/camDistance/camFocusTarget` (`enterMapView` restores them) and
  `LateUpdate`'s rotation (`AngleAxis(hdg + Planetarium.InverseRotAngle, up) * AngleAxis(pitch, right)`, from
  `tools/managed-inspect` il with `IL_ALL=1`). `framing=map` on the camera line says so; without it (older plugin)
  the HMI uses `distance x 6000` and the pitch from above the vessel's longitude. Not yet checked against the map
  KSP really opens (press M right after reading `map_camera()` and compare).
- FREE yaw/pitch are inertial (z north), not local: `free,-60,10,50,vessel` on a KSC vessel put the eye inside
  Kerbin (nothing drawn). Pick the yaw near the vessel's own longitude (`atan2(pos.y, pos.x)`) for close views.
- Bodies within two radii of the eye (or centre behind it) are ray-cast (`ray_cast_sphere`, streaming texture,
  `MapRenderer::RayCache`, key quantised to about a pixel at the surface): a UV mesh skipped the whole sphere when
  any vertex was behind the eye (the "no Kerbin" bug), its faces sag 1.3 km at 24x48 and an off-axis limb is an
  ellipse, not the halo's circle (black ring). 8 ms per redraw on the PC at 2520x1680. A conic with periapsis
  under the surface ends at `surface_crossing` (IMPACT ring); `Frame::hidden` hides points inside a body.
  KSP's map draws no orbit for landed/splashed/prelaunch vessels.
- KSP's map rules read from the IL (2026-12-04, plugin 0.19.18.0): `MapNode.NodeUpdate` raycasts every icon against
  "Scaled Scenery" and fades it to `GameSettings.MAPNODE_BEHINDBODY_OPACITY` (0.5) behind a body: icons are never
  hidden by a planet (`Frame::marker` sets `dim`, draw with `f.k(colour)`); lines are. On the pad KSP's framing (and
  its live map camera after M) often looks at the vessel through Kerbin: that was "no vessel in MAP VIEW".
  `OrbitRendererBase.SplineOpacityUpdate` shows an orbit only while `PlanetariumCamera.Distance * ScaleFactor / |sma|`
  lies in (lowerCamVsSmaRatio 0.03, upperCamVsSmaRatio 25): without it the outer planets' orbits crossed the view as
  straight lines near Kerbin. `OrbitDriver.orbitColor` is always grey; the colours are the renderer's `nodeColor`
  (from `PSystemManager.OrbitRendererDataCache`), line = nodeColor x 0.5 (`SetColor`). Vessel renderers are grey 0.71.
- Framing check (2026-12-04): a poll of `map_camera()` across the M press showed the framed pose and KSP's live pose
  agree (a few degrees: the live camera was still lerping in). Unity `Space.World` is 0, `Space.Self` 1 in IL.
- Patch placement = KSP's PatchRendering, CONIC_PATCH_DRAW_MODE 3 (settings.cfg; IL of `PatchRendering.UpdatePR`,
  `GetScaledSpacePointFromTA`, `Trajectory.ConvertPointToRelative`): LOCAL around the body now when the patch body is
  the vessel's body, its ancestor, the camera focus's reference body (`MapObject.GetReferenceBody`: a body itself, a
  vessel's main body) or holds it; FINAL patches at SOI entry; else RELATIVE per point
  (`point + B(ut) - B.parent(ut) + B.parent(now)`). Test: `map_scene_draws_the_encounter_patch_where_ksp_does`.
- MAP VIEW redraws every tick (main.cpp `map_due = map`): the old "full frame when 50 ms passed" skipped every other
  33 ms tick and held the Pi at 20 fps.
- `build/managed-inspect/il` may predate `IL_ALL`: rebuild it into the scratchpad
  (`dotnet build -c Release -o $SCRATCH/il tools/managed-inspect/il`) when IL_ALL prints no arithmetic.
- **Body looks in MAP VIEW (2026-12-04, plugin 0.19.20.0)**. A blurry Kerbin smeared into mirrored horizontal bands is
  NOT a UV bug: it is the stock-illustration fallback (`equirect_from_disc`, the disc's limb stretched) because the
  game sent no Kerbin look. Check what the game serves with the venv krpc client (address = WSL default gateway):
  `c.ksphmi_bodies.list()`, `.look(name)` (v1 RGB, save it as a PNG to look at it), `.details()`,
  `.detail_part(name, hash, offset)`; KSP.log `body look of X` lines (captured, placeholder, no colour map + the
  shader's texture properties). Parallax Continued / Kopernicus load a scaled colour map only while the body is in
  view (`ScaledSpaceOnDemand`; a 4x4 `white.dds` otherwise): a body gets its look the first time the game's own map
  view shows it, then PluginData keeps it. Live mapping: Kerbin `u0=0.25 u90=1` (KSP's column 1 - (lon - 90)/360);
  the map fixture's `u90=0.5` is synthetic. Pi: journal `body detail look of X: WxH ... from the game|the disk cache`,
  cache `~/.cache/ksphmi/looks/<name>-<hash>.png`. Offscreen renders use SDL's software renderer, which samples
  geometry textures nearest (blocky); the Pi's GL renderer filters them linearly (blurry at 512 px). Before/after
  frames: `KSPHMI_SHOTS=DIR ksphmi_render_tests map_view_draws` (synthetic planet, never game textures).
- **No Mun in MAP VIEW (2026-12-05, plugin 0.19.38.0)**. Diagnose in this order before blaming the looks: (1) the
  plugin side, read-only kRPC `c.ksphmi_bodies.list()` / `.details()` (PluginData keeps looks across sessions, so a
  body can be served although KSP.log only shows `placeholder` lines this session; `.rgb` files are rewritten on
  every capture, the PNG only when its hash changes, and an unchanged capture logs nothing); (2) the Pi cache
  `~/.cache/ksphmi/looks`: detail PNGs are fetched only for bodies drawn 40 px or more (`want_body_detail`), so a
  missing `Mun-<hash>.png` while the Mun is small is normal; (3) the framing: in the game's FLIGHT view the old
  FOLLOW GAME used KSP's map framing (11.7 Mm from the Mun) and the Mun was ~8 px under the vessel, Ap/Pe, node
  and `MUN ·5` pin. Now: flight view frames the active vessel's body + orbit (`map_fit_distance`, direction from the
  plugin's framing), map view stays exact; cluster pins avoid the focused disc's centre (`pin_clear_of_disc`), markers
  over a focused disc under 3u are drawn at 55 %; a body without any colour map uses `visible_body_color`.
  Plugin: `BodyLookRetry` (flat captures never stored, back-off, Hurry on SOI/vessel/map events) and a forced
  on-demand load for near bodies without any look. On-demand APIs read with the REA tools (2026-12-05): Parallax
  Continued `Parallax.Scaled_System.ScaledOnDemandComponent` (on the scaled body; public field `scaledBody` =
  `ParallaxScaledBody` with public `Load()`, `Unload()`, `LoadAsync()`, `Loaded`, `IsLoading`; it unloads below
  `unloadScreenSizePixels` after `unloadDelaySeconds`, at once below `forceUnloadScreenSizePixels`, sets `_ColorMap`/
  `_BumpMap` through KSPTextureLoader); Kopernicus `Kopernicus.OnDemand.ScaledSpaceOnDemand` (public `LoadTextures()`,
  `UnloadTextures()`, field `isLoaded`; `LateUpdate` unloads after `_unloadTime`, only `_MainTex`/`_BumpMap`; this
  install logs no `[OD]` lines: its OnDemand loader is off). Parallax's `Load()` is synchronous: capture in the same
  Update (`Graphics.Blit` copies before the loader can unload). Frames: `KSPHMI_SHOTS=DIR ksphmi_render_tests
  map_view_keeps_the_focused_body` (`*_map_no_look.png`, `*_map_small_focus.png`, 5 skins, portrait too).
- **Waiting-screen planet (2026-12-05, docs/hmi.rst)**: LINK SEARCH / NOT IN FLIGHT draw Kerbin only from the game's
  look cache (`waitglobe.cpp`, MAP VIEW's `ray_cast_sphere` via `render_globe`), never the stock BMP; no cached
  `Kerbin-*.png` or a SIM source = no planet, text layout instead (art keys carry globe/text). Render tests set
  `KSPHMI_LOOK_CACHE` to an empty dir in main (else this machine's cache leaks into frames); `FakeLookCache` writes a
  synthetic magenta/orange look. Frames: `KSPHMI_SHOTS=D ksphmi_render_tests waiting_screens_draw`.
- **Off-axis spheres (2026-12-04, Minmus)**: in perspective a sphere off the view's axis projects to an ellipse
  larger than `f * R / sqrt(D^2 - R^2)` (8 % at 60 degrees' field): anything drawn as a circle of that radius (rim,
  halo, the cached square) sits inside the mesh or clips it. Use the projected limb circle (centre at
  `C + axis * R^2 / D`, radius `R * sqrt(1 - R^2 / D^2)`). Reproduce a Pi screenshot offline with the live dump:
  `ksphmi --demo --map-report DUMP --flight-scene map --size 1920x1080 --seconds 2 --screenshot X.png` (dump with
  `c.ksphmi_flight.map_view()`; the Pi's size matters: smaller spheres are not cached).
- **Orientation check against the game (0.19.21.0)**: dump `map_view()` twice some seconds apart with kRPC's
  `vessel.flight(body.reference_frame).latitude / longitude` at each; the vessel's direction against the report's
  `lon0 / lon90 / north` must give the game's latitude / longitude, and `MapBody::axes(dt)` must turn the first
  dump's axes onto the second's (`map_view_turns_the_bodies_as_the_game_does`). Relief: `c.ksphmi_bodies.relief(name)`
  (`v1 pending` while sampled), KSP.log `relief of X` and `map view texture mapping of X: ... v ... at the north pole`.

- **"Ship over the sea" (2026-12-04, plugin 0.19.22.0)**: check what texture the Pi really drew before suspecting
  UVs. KSP.log `body look of Kerbin: _MainTex on Custom/ParallaxScaled is a ... placeholder` and no `Kerbin
  captured` + `ksphmi_bodies.list()` without Kerbin = the Pi drew the stock illustration (invented continents).
  Parallax's scaled shader samples `_ColorMap`/`_BumpMap` (source: GitHub Gameslinx/Parallax-Continued
  `Assets/Shaders/Scaled/ParallaxScaled.shader`: mesh `uv`, `UnpackScaleNormal(_BumpMap)` with a TBN from mesh
  tangents) and keeps `_MainTex` white. Geometry check from a dump: vessel `pos` against `lon0/lon90/north` must give
  kRPC's lat/lon; `u = u0 + lon/90deg * remainder(u90 - u0, 1)` (Kerbin 0.25 - lon/360 = KSP's `1 - (lon-90)/360`).
  The Pi's cached relief (`~/.cache/ksphmi/looks/Kerbin-relief.txt`, game-derived: scratchpad only) shows the true
  coast: KSC (-0.097, -74.56) is land at 156 m, sea from about -73.5. Offline Pi frame from live files:
  `KSPHMI_SHOTS=D KSPHMI_LIVE_MAP=dump KSPHMI_LIVE_RELIEF=relief.txt [KSPHMI_LIVE_LOOK=png KSPHMI_LIVE_NORMAL=png]
  ksphmi_render_tests map_view_live_dump_shot` (needs `LD_LIBRARY_PATH` = build/hmi-cpp-deps/root/usr/lib/x86_64-linux-gnu
  and its pulseaudio dir, `SDL_VIDEODRIVER=dummy`): same framing and icons as the Pi's 1260x840 screenshot.
  Normal looks travel as detail looks named `BODY#normal` (R east, G north, B up); the detail poller takes two bodies
  plus their normals, the relief poller ignores `#` names.
- **EVE clouds in MAP VIEW (2026-12-04, plugin 0.19.24.0)**. The install runs EVE Redux 3.2.2 (LGhassen, assembly
  `Atmosphere`) + StockVolumetricClouds (`GameData/StockVolumetricClouds/Clouds/clouds.cfg`: only OBJECTs with a
  `layer2D` node show in map view; Kerbin base 2.2 km `_Color` 512 = 2.0, cumulonimbus 10 km; textures 16384 x 8192
  DXT5). EVE source to read the maths: GitHub LGhassen/EnvironmentalVisualEnhancements branch
  `raymarched-volumetrics` (`Atmosphere/CloudsPQS.cs` Update, `Clouds2D.cs` SetRotations, `Assets/Shaders/
  SphereCloud.shader`, `cubeMap.cginc` GetEquirectangularUV: `u = .5 + atan2(x, z) / 2pi`, `v = acos(y) / pi`, so
  texture v = 0 is the layer's north; map view uses `scaledCelestialTransform.worldToLocalMatrix` as World2Planet).
  Rotation: `mainPeriod = -speed / (2 pi r)` (r = radius for LinearSurface, radius + altitude for Linear), angle
  `frac(ut * period) * 360 + offset`, `killBodyRotation` adds the body's angle; public
  `CloudsPQS.GetMainRotationAtUT(ut, bodyAngle, out QuaternionD, out Matrix4x4)` does it all. Members checked with
  tools/managed-inspect on a scratch copy of `EnvironmentalVisualEnhancements/Plugins/Atmosphere.dll`. EVE loads a
  body's layers only near the camera (CelestialBodyCloudsHandler): `c.ksphmi_bodies.clouds()` lists only loaded ones.
  Check live: `clouds()` (v1 text), `details()` (`Kerbin%23clouds%3A...` entries), KSP.log `clouds: N EVE map-view
  layers loaded`, `body look of Kerbin#clouds:... captured`; Pi journal `clouds: N EVE layers from the game`, `body
  detail look of Kerbin#clouds:...`. Frames: `KSPHMI_SHOTS=D ksphmi_render_tests map_view_draws_the_games_cloud`
  (synthetic layer; `map_clouds_off_*` / `map_clouds_on_*`). Never commit a captured cloud texture.
- **Banded globe (2026-12-04, plugin 0.19.27.0)**: horizontal bands with hard seams in the surface and clouds were the
  plugin's strip readback (D3D `ReadPixels` rect y from the top: strips stored in reverse order), visible only on maps
  read in several strips (2048 x 1024). Check a captured PNG for seams before touching the renderer: row-to-row
  differences that jump at multiples of 8 rows (strip heights 8-256) = readback bug. Offline replay of a live frame:
  dump `ksphmi_bodies.clouds()`, `details()` + `detail_part()` PNGs, `relief()`, `ksphmi_flight.map_view()` into the
  scratchpad, then `KSPHMI_SHOTS=D KSPHMI_LIVE_SIZE=2520x1680 KSPHMI_LIVE_MAP=.. KSPHMI_LIVE_RELIEF=.. KSPHMI_LIVE_LOOK=..
  KSPHMI_LIVE_NORMAL=.. KSPHMI_LIVE_CLOUDS=clouds.txt KSPHMI_LIVE_CLOUD_PNGS=base.png,top.png ksphmi_render_tests
  map_view_live_dump_shot` (prints the view's cached and redrawn ms). A banded capture can be repaired for the replay
  only by reordering its strips (DP over strip heights minimising seams), never in the HMI.

- **Game icons for ksp1 (2026-12-04, plugin 0.19.23.0, docs/hmi.rst "The game's own icons")**. Plugin `GameArt` finds
  the textures through live objects (`MapView.UINodePrefab` -> `MapNode.iconSprites` = `OrbitIcons` sheet; index per
  type from the game's `MapNode.GetIconIndex`, KSP 1.12 table in `GameArtFormat.KspIconIndex`; FinePrint
  `ContractDefs.sprites._sprites`; `NavBall.*Vector` / `progradeWaypoint` (target) / `NavBallBurnVector.vectorProgr` /
  `NavBallCursor`), blits + strip read-back, PNG atlases in PluginData/GameArt. Check what the game serves:
  `c.ksphmi_bodies.game_art()` (description), `.game_art_part(name, hash, 0)`; KSP.log `game art X captured`, `no
  texture found for navball.X` (then look at that transform's components). Pi: journal `game art: ... from the game|
  the disk cache`, cache `~/.cache/ksphmi/gameart` (game-derived: never copy it into the repo; scratchpad only). Only
  `Display::game_icons()` decides (ksp1 + art); every drawing site falls back to its glyph when `draw()` returns
  false. NavBall markers are coloured sprites (drawn untinted), map icons white (tinted). The synthetic atlas is
  `tools/gameart/synthetic_atlas.py` -> `tests/data/game_art_v1.txt` (`--check`, `--png DIR`); demo frames with it:
  `KSPHMI_GAME_ART=hmi-cpp/tests/data/game_art_v1.txt ksphmi --demo --skin ksp1 ...`.
- **Map sites (0.19.23.0)**: launch sites, runway, KSC and contract waypoints are all `FinePrint.WaypointManager`
  waypoints in KSP (`SiteNode.SetupWaypoint` ids `launchsite` / `runway` / `ksc`): the report's `site` lines.
  Drawn only while their body is >= 2.5u across and `shown`. Read the IL of a switch with the rebuilt
  `tools/managed-inspect/il` (`IL_ALL=1` prints `switch 0:IL_x 1:IL_y` and branch targets): that is how
  `GetIconIndex`'s enum-to-index table was read. Installing pip packages (UnityPy) is denied here: locate asset names
  with `grep -a -o` over `KSP_x64_Data/sharedassets*.assets` (`OrbitIcons_*`, `navBall_vectors`, `NavBallVector*`).

## Cockpit audio (2026-11-21, phase 1, docs/hmi.rst "Audio")

- Logic in `src/audio.cpp` (core, no SDL: AudioDirector, synthesis, Mixer, WAV, SampleRing); the device in
  `src/audioout.cpp` (SDL2 core audio, no SDL2_mixer, so no new Pi sysroot package). The radar ping uses the
  painters' own `waiting_sweep_angle(skin, now)` / `waiting_lamp_lit(now)`: change a scan rate there, never
  inline in a skin, or the ping drifts from the dot.
- Log lines: `audio: device "NAME" (driver D), 48000 Hz, 2 ch, 512 samples`, `audio: no output device ...:
  silent`, `audio: off ...`, `audio: muted (Ctrl+M)`, `audio dump: PATH`. Ctrl+M is consumed by the HMI; plain M
  stays the map key.
- Hear what the Pi played without being there: `./ci hmi_audio_dump` (SIGUSR2, waits for the file to stop
  growing, copies `$XDG_RUNTIME_DIR/ksphmi-audio.wav` into `build/audio-dumps/`). Whole sessions: `[audio]
  dump_dir` in `~/dev/run/ksphmi/config.local.toml`.
- Tests: `ksphmi_audio_tests` sets `SDL_AUDIODRIVER=dummy`, which runs the callback on its own thread with no
  sound card (it produced ~4% more samples than wall time under WSL: never time things by dump length).
  `SDL_AUDIODRIVER=no-such-driver` checks the silent path. Locally under WSL run the HMI binaries through
  `./ci test_hmi` (or with its `hmi_env` LD_LIBRARY_PATH): the unpacked SDL debs need libpulse from
  `build/hmi-cpp-deps`.
- Sound genre (user, 2026-11-21): Apollo spacecraft / Mission Control for every skin, never video-game blips
  (no pure sine/square cue; Quindar tones 2525/2475 Hz live inside loop static). All synthesized at startup in
  `src/audio.cpp` (noise, RBJ biquads, voice-loop channel, cabin reverb, a 16 s seamless ambient loop whose
  periodic parts are whole cycles per loop); `LinkLost` plays only on the edge into Connecting, never when
  flight is left for KSC/VAB with the link up.
- Listen without the HMI: `./ci hmi_audio_previews` writes each cue, `ambient-loop` and a 30 s
  `telemetry-link-scene` to `build/audio-previews/` and prints peak/RMS (fails at -1 dBFS or clipping; also the
  `audio_preview` ctest). Measure tones with Goertzel (`tone_share` in tests/test_audio.cpp): a Goertzel bin is
  1/window Hz wide, so a falling carrier (the ping, 1180 Hz) shows almost nothing 10 Hz off.
- Signalling a local test instance: `pkill -USR2 -f build/hmi-cpp/ksphmi` also matches the Bash tool's own
  shell (its command line contains the pattern) and kills it; use `pkill -USR2 -x ksphmi`.

## VESSEL 3D model (2026-12-04, plugin 0.19.13.0 / 0.19.15.0, docs/hmi.rst "VESSEL 3D model")

- Real meshes exported by the plugin (`VesselModelExport`, 4 ms per frame), drawn by `Display::draw_model` with a CPU
  z-buffer (below) or, as the painter's fallback, ONE
  textured `SDL_RenderGeometry` call: CPU projection/light/cull/painter sort in `src/vesselmodel.cpp` (core, no SDL,
  `ModelVertex` has SDL_Vertex's layout, static_assert in display.cpp), all textures in one atlas so the sort is
  never broken by texture switches. SDL >= 2.0.18 suffices (PC deps 2.30, Pi sysroot 2.32): no raw GL path needed.
- Gate: `[display] vessel_3d = auto` (GPU renderer only), `on` (software too: render tests and `--screenshot` need
  `--vessel-3d on`, offscreen frames are software), `off`. The 3D switch (Ctrl+7 outside MAP VIEW, numpad Enter through
  the numpad remote = plugin 0.19.17.0 `view=N`, the scene's 3D button; `--vessel-view` / `[display] vessel_view` the
  first state, nothing persisted) picks 3D or wire for FUEL / HEAT / STATE only: in REAL / WIRE main.cpp ignores it
  (INFO log) and `Display::vessel_view_lamp` returns nullopt (lamp dark), the corner `3D`/`WIRE` tag shows only in data
  modes. KeypadEnter is unbound in KSP 1 (install `settings.cfg`); numpad "." is KSP's NAVBALL_TOGGLE. The model is drawn only when its revision equals the wireframe's (part order for the
  tints). Modes (user 2026-12-04, `VESSEL_MODES` = 5): REAL (default, always 3D, untinted, no legend; the wireframe
  with a one-line note without a model), WIRE (wireframe only, neutral lines), FUEL, HEAT, STATE (3D or wire
  per the 3D switch). Ctrl+"." (HMI keyboard only) jumps to REAL and back; numpad "." is KSP's NAVBALL_TOGGLE, so the remote dropped it
  (0.19.17.0, `real=` stays 0). Check `settings.cfg` before giving any game-PC key a new job.
- docs/hmi.rst: subsections under a `^^^` level-3 section use `^` too; a `~~~` title there made Sphinx fail with
  "Inconsistent title style" (fixed 2026-12-04). Bare `:ref:` to those labels also failed: give the link text.
- Unity front faces are clockwise on screen: with y-down pixels keep `cross > 0`; a negative-determinant instance
  turns its winding. Fixtures: `vessel_model_v1.txt` (plugin tests write it, `KSPHMI_WRITE_FIXTURES=1`) and
  `vessel_model_kerbal_x_v1.txt` (`python3 tools/vessel_model_fixture.py`, synthetic solids from the Kerbal X wire).
- Disk cache `$KSPHMI_MODEL_CACHE` / `$XDG_CACHE_HOME/ksphmi/models` / `~/.cache/ksphmi/models`, files checked
  against their FNV key on read. Measured (WSL x86): projection 0.7 ms (Kerbal X, 20k tris), 1.5-1.8 ms (60k budget);
  VESSEL scene 0.6 ms draw on WSLg OpenGL, 4.8 ms in software. Pi numbers still to measure with `--bench`.
- C++17 gotcha met here: `map[m->key] = make_shared<T>(std::move(*m));` evaluates (and moves) the right side first,
  so the key was empty and the bundle "did not parse". Copy the key into a local first.
- Render tests: `ksphmi_render_tests` needs `LD_LIBRARY_PATH=<deps lib>:<deps lib>/pulseaudio` and `KSPHMI_FONT`
  when run by hand under WSL (or use `./ci test_hmi`); a worktree can symlink `build/hmi-cpp-deps` (and
  `build/venv`) to the main checkout's (ignored paths). Symlink those two only, never `build` itself: `./ci build_hmi`
  would then build into the main checkout's `build/hmi-cpp`.
- Live vessel offline (2026-12-04, 0.19.15.0): dump read-only over kRPC from WSL (`krpc.connect(address=<default
  gateway>)`, `conn.ksphmi_flight.vessel_wire()`, `vessel_wire_state()`, `vessel_model()` and each key's
  `vessel_model_mesh(k)` / `vessel_model_texture(k)`) into the scratchpad as `vessel_wire.txt`,
  `vessel_wire_state.txt`, `vessel_model.txt` (manifest + every text) and run `KSPHMI_DEMO_VESSEL=DIR ksphmi --demo
  --flight-scene vessel --vessel-3d on ...` (`--screenshot`, or `--bench N --windowed` for WSLg GL numbers). Never
  commit game-derived data. Before/after binaries: `git worktree add --detach <scratch>/before HEAD` and build there.
- Artifacts 2026-12-04 (0.19.19.0, docs/hmi.rst "Artifacts found on a live vessel"): a flat WHITE patch = a depth
  mask (`ModuleDepthMask`, shader `DepthMask`: no `_MainTex`/`_Color`, draws nothing in game) exported as a mesh; a
  manifest material `-/ffffff` on a chute or engine part is the clue, `.mu` files list the mask transform
  (`*_MASK`, `*_DEPTHMASK`) and the cfg names it. Skipped since 0.19.19.0 (needs a re-export). "Transparent" bands /
  interior over hull = painter's sort: sort by the nearest corner (not the centre); splitting big triangles fixed it
  but zigzagged coplanar ribs/pipes, so it was dropped. WIRE missing an engine bell = edge ranking by angle only
  (bolts won); now angle x length. Offline tools: `--vessel-spin DEG` holds the angle; isolate parts by filtering
  the manifest's `i=` lines; rebuild a dumped vessel's wire from its model meshes with VesselWireFormat in a scratch
  dotnet project to try ranking changes without the game.
- Black patches = decimation, not the HMI: vertex clustering kept the cell's first UV, so decimated triangles spanned
  KSP's texture atlases (black gaps). Check a dumped mesh's `u=` against its `p=`: a tank side whose vertices all share
  one u is broken. Fixed in the plugin (UV squares in the cluster key, 0.19.15.0) and needs a new export in the game;
  the HMI separately cuts triangles across whole-number UVs (atlas cells cannot tile).
- Pi frame count in flight: frames are drawn only on new samples (`rate_hz` = 10) unless something animates; the
  VESSEL drawing now sets `Display::vessel_spinning()` so main.cpp draws every tick, and the 3D model renders into a
  cached target texture at `VESSEL_MODEL_HZ` (15). A perf line of ~600 frames/min means "drawn only on samples", not
  necessarily a slow draw: compare draw + present with 33 ms. The perf line adds `vessel 3D N renders, project X ms,
  submit Y ms`.
- **Depth buffer (2026-12-04, `[display] vessel_depth`, `--vessel-depth zbuffer|painter`)**: black triangles across an
  interstage/fairing cone, green/dark fragments around engine mounts = the painter's sort, which can never order a
  shell around another part (live "Orion": the ICPS decoupler cone around the DHSS stage). Default now a CPU z-buffer:
  `rasterize_model` (core; visibility pass = depth + triangle id, then shading each pixel once; two-sided lighting,
  back faces +0.5 px depth) run by `ModelRenderer` on its own thread; the UI thread uploads only `ModelRaster::dirty`
  into a streaming texture. Painter's stays the fallback. No GPU depth: SDL_Renderer has none and a raw GL path would
  miss Metal (Mac/iOS) and WebGL. Cost: `KSPHMI_DEMO_VESSEL=<dump> ksphmi_tests vessel_model_projection_cost` prints
  `VESSEL_MODEL_ZBUFFER_MS` (Orion 53k tris: 7.5 ms raster on the PC; Pi ~3x slower). Perf gotchas met: std::floor/ceil
  are libm calls on x86-64 without SSE4.1 (use `ifloor`/`iceil`), a branchy pixel test mispredicts (select instead),
  span rows from the edge crossings with 0.01 px slack (1 px slack doubled the tests). Render tests set
  `set_vessel_render_thread(false)` (Screen helper) so a draw() finishes its render; don't leave `KSPHMI_DEMO_VESSEL`
  exported when running `./ci test_hmi` (the wire fixture test then reads the dump and fails).
- Isolating parts offline: a scratch script that keeps only some `i=PART,...` manifest lines (and fixes `instances=`)
  plus kRPC `space_center.active_vessel.parts.all` names/modules (same order as the wire's parts, clamps skipped) told
  which part was which. Decimation check (plugin < 0.19.31.0): the largest `tris=` of the dump's meshes is the
  per-mesh cap (Orion: ~518). From 0.19.31.0 read the `vessel model budgets` lines in KSP.log instead.
- Mesh budget offline (0.19.31.0): the plugin exports only decimated meshes, but the ORIGINALS are in the install's
  `.mu` files. Map part names (`space_center.active_vessel.parts`, or the wire's order) to cfg PART blocks
  (`model =` / `mesh =`, names with `.` are `_` in cfg) by one walk over GameData (~50 s on /mnt/d), read the
  `.mu` with a Python mu reader (Taniwha's io_object_mu `mu.py`: it swaps y/z and reverses winding for Blender,
  undo both) and match each dumped mesh to the part's .mu mesh with the nearest bounds (clustered dumps shrink
  bounds by up to ~12 %). A scratch dotnet tool linking VesselModelFormat.cs + VesselModelSimplify.cs then rebuilds
  the bundle through any pipeline (old cap + `Cluster`, new `Allocate` + `Decimate`, or none) for `KSPHMI_DEMO_VESSEL`
  renders. Scratchpad only: never commit .mu-derived meshes. The white dotted ring on the Orion's core tank is in
  the undecimated original too (not decimation).
- Simplifier gotchas: weld keys must fold -0 into 0 (a lathe's seam column at sin(2 pi) is -2e-16); pick each
  vertex's cheapest VALID collapse (try a few neighbours), or skinny strips stall the passes; a test mesh with
  inconsistent winding locks its vertices (directed edge used twice) and falls back to clustering.
- Plugin export: decimation/encoding run on a pool thread (`ModelJob`, copies only); Unity's thread does mesh array
  copies and GPU read-backs. The finish line names the slowest step of each kind; a single read-back or array copy is
  the floor of the busiest frame.

## Adding a flight scene (CONTRACTS, VESSEL, MAP VIEW, DOCKING; 2026-12-03/04)

A new scene (CONTRACTS, VESSEL, MAP VIEW, CAMERAS) in the Ctrl+"+"/"-" / numpad `*` `/` cycle touches, in order: `FlightScene` + `FLIGHT_SCENES` and
`Ctl::Tab*` (cockpitinput.hpp/.cpp: name, parse, legend, press), `ribbon_layout` (tabs are computed from
`FLIGHT_SCENES`), a `paint_X_scene(art, live)` + layout + hit file, `Display::X_scene/X_shown/X_hit`, the Classic
draw branch, `GameSkin` (art key + paint branch), `ApolloSkin` (`Screen` enum, `key_for`, both build/draw branches
and every `screen == ORBIT` header test), the click branch in main.cpp, `--flight-scene` usage text and the
`[display] flight_scene` comment. The enum order is the cycle order; the `Ctl::Tab*` order must match it
(`ctl_at(Ctl::TabInstruments, i)`). Also a new scene's kRPC reads go into the web service allowlist. Existing tests pin the cycle (`step_scene` checks in test_core, the tab list in
the cockpit layout render test): update them.
- Data polled only while the scene shows goes through a `Source::set_X(bool)` virtual: `KrpcSource` (atomic +
  wake) AND `ReduxSource` (store + forward to `krpc_`, also when the fallback is created). `tools/verify.py`
  `check_hmi_source_forwarding` fails if Redux does not forward it (the MechJeb "no data" bug of 2026-12-02).
- Plugin data = a text report with a shared fixture in `hmi-cpp/tests/data/` (plain-C# formatter tested in
  `tools/plugin-shipreport-tests`, HMI parser test, demo text, kspsim). Generate the fixture from the C# test's
  output once the design is right, then all copies must match it byte for byte.
- A poller that keeps the last report through errors must also clear `problem()` when the same text comes back
  (the first ContractsPoller kept the old error forever).
- Overlays over every flight scene (contract popups, 2026-12-04): each skin's draw() ends with
  `d_.contract_popup(c, painter, s, now)` using its own painter (GameSkin::draw, ApolloSkin::draw, the Classic
  branch of Display::draw_screen); a new skin must too. Anything drawn after the art cache must keep
  `Display::animate()` off (it redraws the NavBall globe over the layer) and force full frames in main.cpp
  (`popup_busy()`), including the one frame after it vanishes. Popup events come from a watcher whose first report
  is a baseline: reset it on reconnect and on leaving flight, never on a vessel/SOI change (follow() re-enters).
- Transitions for a popup: `--demo` scripts them in time (contracts.hpp `DEMO_PARAM_AT` / `DEMO_DONE_AT`;
  `--seconds 3` / `9` screenshots); kspsim `KrpcServer.finish_contract(id, state)` changes the served report.
- A painter's lamp legend is tiny in apollo/steampunk (`r.h * .5`, steampunk letters beside a bulb): for a
  badge, fill `p.lamp_color(lit)` yourself and letter it with `p.text(..., p.lit_ink())`.
- Render captures: `KSPHMI_SHOTS=DIR build/hmi-cpp/ksphmi_render_tests <filter>` or
  `ksphmi --demo --skin S --flight-scene X --size 1260x840 --screenshot F` with
  `LD_LIBRARY_PATH=build/hmi-cpp-deps/root/usr/lib/x86_64-linux-gnu{,/pulseaudio}` in WSL.
- Render tests with `on_text` only see live-pass text: GameSkin/Apollo bake frame titles into cached art, so
  assert on rows drawn every frame. EVA is `Snapshot::vessel_type == "eva"` (`eva()`), not `nav->eva`.
- INSTRUMENTS value floor (owner 2026-12-05, R-006): text that carries a value uses `VALUE_FLOOR` (2.2u, canvas.hpp);
  captions may stay smaller. Skin `orbit_label` hooks must keep units >= VALUE_FLOOR (Steampunk draws those plain:
  its uppercase, letter-spaced `label()` is wider than `Display::pin_value` measured, so labels ran into pins).
  To find what is still small, add a temporary, uncommitted `getenv("P2_PROBE")` print of `size_units < 2.19` in
  `Canvas::text`, run each skin's `--demo --flight-scene instruments`, then `git checkout src/canvas.cpp`.
  Resource words LOW / CRIT come from `resource_tag()` (cautions.hpp); bars put them in their empty end.
- A build dir outside the source tree (e.g. ../p2-builds/X): run ctest and render tests with
  `KSPHMI_APP_DIR=<worktree>/hmi-cpp`, and `ksphmi` from `hmi-cpp/` (assets are relative); otherwise core fails on
  the demo vessel fixture (18 parts, not 64) and render on `assets/bodies/*.bmp: Parameter 'src' is invalid`.
- Flight cautions (2026-12-05): one order for every skin's single caution window lives in `include/cautions.hpp`
  (`caution_flags`, `top_caution`, `other_cautions`, `caution_text`, `periapsis_level`, `resource_level`); never
  re-derive a priority in a skin. Fit tests: Steampunk/Apollo `label()` draws one glyph per `c.text`, so `on_text`
  sees single characters (gather them by x, spaces are skipped); FlightDeck/GameSkin/Classic report the whole
  string, and GameSkin ellipsizes ("PE SURFAC...") when the fitted text is still too wide, so assert the exact
  string, not only the rect. To test cached lamp art, call `FlightDeck(display).draw(canvas, true, snap, 0)` on the
  test canvas with `on_text` set. Mutation-check fit tests (widen the room): 1.8u legends fit without shrinking at
  most sizes, so a passing test may be measuring nothing.
- Text fit in a skin's own typeface (2026-12-05): a test `Screen` canvas measures in the DEFAULT face, but Apollo
  (`flight_deck_font()`, condensed), Steampunk (`steam_font(false)`) and KSP1/KSP2 (`game_skin_font(redux)`) draw
  inside a `TypefaceScope`; "INSTRUMENTS 1/9" at 3.2u is 13u in Apollo's face and 19u in the default one. Wrap the
  test's own `paint_...()` call and `text_width()` in the same `TypefaceScope` (see
  `instruments_scene_indicator_steps_scenes_and_covers_no_text`), or a fit check fails (or passes) for the wrong face.
- Stale telemetry (2026-12-05): `Display::stale_tags` puts a 3.2u `STALE_TAG_UNITS` tag on each panel. INSTRUMENTS'
  left-column panels come from the skins' live pass via `Display::left_panel(rect)` (titled panels only; untitled
  metric grids are not tagged); a tag steps left of DESCENT's countdown chip (`descent_chip_`). Steampunk's centred
  plaques leave no room in narrow frames: the tag tries top right, then bottom right, then below the plaque, skipping
  spots that cover live text (`Canvas::text_log`, filled only on stale frames). NavBall markers draw in the dim colour,
  never the game's icons. `KSPHMI_SHOTS=DIR ksphmi_render_tests stale_data` writes `SKIN_stale_<scene>.png` for
  every flight scene plus `SKIN_stale_descent.png`, to review tag placement.
- A drawing placed on a light painted panel (Apollo) needs its own dark well (`p.well()` in the art pass), and
  the style's text colour must be light on it.
- Scene text size is not set per call: `readable_units()` in cockpit.hpp scales every CockpitPainter text()/
  measure() (floor 1.95u). Three implementations must apply it: base CockpitPainter, GameCockpitPainter
  (gameskin.cpp, `Paint::text`) and InstrumentCockpitPainter (apollo.cpp, plus its lamp legends). Check the
  result with screenshots at 1260x840 of cockpit, mechjeb, orbit, contracts in ksp1 and apollo.
- MechJeb scene (2026-12-03): MODULES menu on the left, the module page flows its groups (`Flow::add` builds a
  group where it would go, measures it, then moves it or drops it if it lands on another sheet) with PAGE n/m.
  New groups go into `page_groups`, the ARM / ENGAGE group first. Any rect a group sets (arm_text, status,
  notice, flight) must be restored when the group lands on another sheet; Flow does this for those four.

## CAMERAS scene (2026-12-04, plugin 0.19.26.0, docs/hmi.rst "CAMERAS scene")

- Files: `camerafeed.hpp/.cpp` (core: format v1 parsers, RGB565/zlib decode, `CameraSelection` by id, `TcpCameraFeed`
  thread, `DemoCameraFeed`, `synthetic_camera_frame`), `camerascene.hpp/.cpp` (layout, hits, painter), plugin
  `CameraFormat.cs` (plain) + `CameraStream.cs` (`CameraServer` TCP 50004 + `CameraStreamer`), kspsim `cameras.py`.
  Four copies of the format: plugin, HMI, kspsim, fixture `tests/data/camera_stream_v1.txt`
  (`KSPHMI_WRITE_FIXTURES=1` on the plugin tests rewrites it).
- Its own TCP channel, not kRPC and not the telemetry thread: `main.cpp` owns the feed, `set_active(scene shown)` every
  tick; the feed connects only then (host = `Source::game_address()`: KrpcSource `target()`, Redux forwards to its kRPC
  fallback). The Display gets `set_cameras(feed->latest())`; one streaming ARGB8888 texture (`camera_image`), uploaded
  only when the `shared_ptr` frame changes, freed by `release_unused`. Frames drawn per new picture + 4 Hz, not every tick.
- Keys: on CAMERAS Ctrl+6 / Ctrl+7 and numpad 6 / 7 (the remote's `map=` / `focus=` counts) step the camera; no numpad
  key was free (install `settings.cfg`: + - . are KSP's; * / 0-9 Enter are the remote's), so no plugin key change.
- kRPC `DockingCamera` (GameData/kRPC/KRPC.DockingCamera.dll) only wraps the DockingCamKURS / OLDD mod
  (`OLDD_camera_.API`, strings in the DLL): `Available` is false without it. RPM's camera recipe read with
  `build/managed-inspect` (`JSI.FlyingCamera.*`: camera names GalaxyCamera, Camera ScaledSpace, Camera VE Underlay /
  Overlay, Camera 01 (skipped on D3D from KSP 1.9), Camera 00, FXCamera; culling mask & ~(1<<16|1<<20)).
- Which part is "a camera" on a save: grep the vessel's block in `saves/<game>/persistent.sfs` for `MODULE name`
  (the user's "Elios light" has only a claw: ModuleGrappleNode). Game-side cost: KSP.log `cameras perf:` line.
  The HMI SIZE row reads `640x360 OF 960x540` while the plugin's fallback is on (`cameras: falling back to 640 px
  wide (game frame +X ms per render ...)` in KSP.log: since 0.19.32.0 only above 35 ms per render). `pipeline up to
  D frames, full P times` in the perf line: P large means the GPU read-back or the encoder is the limit.
- Offline checks: `ksphmi --demo --flight-scene cameras [--demo-cameras 0]`; end to end against kspsim on spare ports
  (other agents' kspsim may hold 50000/50004): `python -m kspsim --headless --no-board --address 127.0.0.1 --rpc-port
  50120 --stream-port 50121 --camera-port 50124` and a `--config` TOML with `[krpc]` those ports, `discovery = false`
  and `[cameras] port = 50124`. A `timeout`-wrapped kspsim keeps its ports until it exits: pick new ports per run.
- Live lessons (0.19.28.0): two HMIs (Pi + Mac) on a one-client server kick each other out every 3 s (KSP.log
  `cameras: client` alternating): serve several. `Camera.CopyFrom` copies custom view / projection matrices (scatterer,
  Deferred): reset them or the copy's background follows the flight camera. `Camera.allCameras` lists only enabled
  cameras (Camera 00 is off in IVA): find by name among `Resources.FindObjectsOfTypeAll<Camera>()` in a valid scene.
  A new RenderTexture is not cleared: clear it, or uncovered pixels show GPU leftovers. Colour mix-ups: the perf line's
  mean colour and the setup line's target format; the fixture's colour bar pins the RGB565 path end to end.
  Live Pi screenshot (read only): `ssh ksphmi 'pkill -USR1 -x ksphmi; sleep 1; cat $XDG_RUNTIME_DIR/ksphmi-shot.png'`.
- Scatterer / EVE / TUFX hook only the game's own cameras (scatterer IL: `SkySphereLocalRenderer.OnWillRenderObject`
  compares `Camera.current` with its near camera; strings `Camera 00`, `Camera ScaledSpace`, `TRReflectionCamera`):
  copies get no sky. 0.19.30.0 draws a fallback sky (GL quads) and logs `cameras: layers alone` (coverage per layer,
  components / command buffers on the game's cameras); read it before trying to hook scatterer. Inspect a mod DLL
  with `build/managed-inspect` (copy it to the scratchpad first) and `strings -e l` for its camera names.
- Measured offline (two real KSP screenshots scaled): RGB565 640x360 = 450 KB, zlib-1 83-157 KB (CPython deflate
  2.5-4.7 ms, inflate 1.1-1.6 ms); 480x270 48-94 KB. The plugin's game-frame cost is not measured yet.
## DOCKING scene (2026-12-04, docs/hmi.rst "DOCKING scene")

- DPAI's concept (NavyFish's mod, not installed: never copy its code or art) between ORBIT and VESSEL. Core
  `docking.hpp/.cpp` (`Docking` sample, `solve_docking`, `docking_scale`, `docking_speed_limit`, `demo_docking`),
  scene `dockingscene.hpp/.cpp`, kRPC reads `DockingStreams` in telemetry.cpp (no plugin change; read only).
- Frame: everything in the own port's `DockingPort.ReferenceFrame` (x right, y out, z out of the bottom); screen up is
  -z. Roll needs the target port's z axis: `TransformDirection((0,0,1), target frame, own frame)` (unambiguous, unlike
  `DockingPort.Rotation`'s convention). Velocity = `Part_Velocity(target part, own frame)`.
- Port choice = synchronous calls (titles and frames cached); keep it off the per-sample path: it runs when the 2 Hz key
  streams change, or every 5 s while automatic. Log line `docking: own ..., target ...` on each change (`./ci test_hmi
  --sim` greps it against `kspsim --docking`).
- kspsim: `tools/kspsim/docking.py` mirrors `demo_docking` (same numbers; keep both in step). Without `--docking` it
  answers `Parts.Controlling` (a non-port part), `Parts.DockingPorts` = [] and `Vessel.ReferenceFrame`, so the scene
  shows NO TARGET instead of a kRPC error. A new kRPC read also goes into `READ_ONLY_METHODS` (web service).
- Signs of pitch / yaw / roll not yet checked against a live approach (game was closed): compare with KSP's view
  (or DPAI's) on the first real docking and fix `solve_docking` + its test together.
- Captures: `KSPHMI_SHOTS=DIR build/hmi-cpp/ksphmi_render_tests docking` (contract popups cover --demo screenshots
  for the first ~15 s; the render tests have none).

## DESCENT ground map (2026-12-04, docs/hmi.rst "DESCENT view")

- Terrain comes from `KSPHMIFlight.TerrainTile(body, level, x, y)` (plugin `TerrainTiles`, format v1, fixture
  `terrain_tile_v1.txt`; four copies: TerrainFormat.cs, terrain.cpp, tools/kspsim/terrain.py, fixture). Never commit
  game-derived tiles or images; fixtures and `--demo-descent` (demo_terrain_tile) are synthetic.
- Stock/modded terrain is procedural: the faithful source is the live PQS (`GetSurfaceHeight` + every PQS mod's
  `OnVertexBuild` on the static `PQS.vbData` the height pass leaves, read by reflection). Read the game's managed
  members with tools/managed-inspect (`members Assembly-CSharp.dll PQS`, `il ... PQS.Mod_OnVertexBuild`).
- Parallax Continued replaces every stock body's scaled material with one whose colour map is `_ColorMap`, not
  `_MainTex`: that is why Kerbin had no body look (only OPM bodies on Kopernicus had one) until 0.19.12.0, and again
  until 0.19.22.0 (`_MainTex` was tried first, found a 4x4 placeholder and the search stopped).
- Check what the live game says at a point without touching it (read-only kRPC from WSL, address = default gateway):
  `body.biome_at(lat, lon)`, `body.surface_height` (clamped to sea level) vs `body.bedrock_height` (below 0 = water).
  Kerbin 1.33N 60.57E: bedrock -79 m, biome Grasslands: KSP's biome map is coarse; the plugin's water flag was right.
- The map texture is built once per window / terrain revision / look / colour mode at half the map size
  (`descent_map_key_`); labels are lettered with `c_.text` in the skin's face (not the `orbit_label` hook, whose
  sizes differ per skin) so their dark backings measure exactly; Apollo/Steampunk text is not seen by `on_text` when
  it goes through the hook. Capture: `--demo-descent --skin S --flight-scene orbit --size 1260x840 --seconds 3`.
- `TerrainPoller` tests need a temp cache dir; on the Pi the cache is `~/.cache/ksphmi/terrain` (or
  `$KSPHMI_TERRAIN_CACHE`). Measure the tile cost in the game from KSP.log (`terrain tile ... us per cell`).
- `--screenshot` always draws off-screen with SDL's software renderer. To capture what the GPU renderer (Metal on
  macOS) really drew, run the full-screen HMI with `XDG_RUNTIME_DIR=DIR` and `kill -USR1 <pid>`: the next frame goes
  to `DIR/ksphmi-shot.png` (log line `live screenshot:`). Compare it with a `--screenshot --size WxH` render to tell
  renderer differences from drawing differences (2026-12-04: the Tracking sweep was translucent in both on the Mac).
- clang (macOS, iOS) rejects int -> double narrowing in braced initializers (`Point2{rect.x, y}`,
  `-Wc++11-narrowing`); GCC (PC, Pi, cross builds) only warns, so a PC-built commit can break the Mac build.
  Write `double(rect.x)`. From the Mac, reach the Pi as `ssh ksphmi` (its alias sets the Pi's user), never the
  bare `kspKontrollerPi.local`, which logs in with the Mac's user and is refused.
- DESCENT title-row chips (BURN m:ss / IMPACT m:ss, `Display::descent_title_chips`): every skin passes its panel
  title's extent to `DescentTitleScope` (4th argument; Classic uses the rect `c_.text` returns for "DESCENT"); the
  chips start .8u right of it, shrink to the room left (down to 1.4u), then drop IMPACT, never overflow. Measure a
  title the way its painter draws it (`bezel_title_extent`, `Paint::group_title`). Steampunk's plate is centred:
  test `brass`, not `steam_art` (set only while the art is built, so the live pass took the left-label branch).
  Test: `descent_chips_never_cover_the_panel_title` (5 skins x 5 sizes, panel and scene). Art passes draw on their
  own Canvas, so `on_text` in render tests sees live text only (Classic's title), not cached art titles.
- Countdowns (owner, 2026-12-05): the DESCENT chips and plot (`fmt::mmss`), the ORBIT scene's data column and every
  NEXT EVENTS list (KSP1/KSP2 panel, ORBIT and MAP VIEW data columns: `fmt::countdown`, "T-59:59", "T-1:00:00",
  "--" when past) read as clocks; hours never wrap into days. Lengths of time (PERIOD, BURN TIME, "burn 8s"),
  contracts and the MechJeb launch "T-12 S" keep their format.
- Countdown rule extended "everywhere" (batch 4 condition 1, 2026-12-05, P2 merge): ORBIT and MAP VIEW pin labels
  ("T-9:39"), Steampunk NEXT EVENTS ("T- 9:39"), Apollo's NEXT EVENTS and TIME TO NODE seven-segment windows ("9:39",
  not "0:09:39"; the "T-" legend is cached art; D:HH:MM past 999 h stays), the KSP1/KSP2 TIME TO NODE window, Classic
  APOAPSIS/PERIAPSIS tile notes ("T-12:17") and NavBall lines ("T-9:39", "START IN 9:35"). Steampunk's NavBall
  readouts labelled "H:M:S" (0:09:39) were not changed (the unit is engraved art). Test
  `countdowns_read_as_clocks_in_every_skin` rejects any "T-/T /START IN" + "9m"/"1h"/"0s" text and any 0:mm:ss
  seven-segment value in INSTRUMENTS, ORBIT and MAP VIEW; seven-segment values are seen through `Canvas::on_segments`
  (seg::draw), which `on_text` never sees. Steampunk's ORBIT scene letters per character, so on_text cannot find
  whole countdowns there (only the negative check applies).
- Reapplying a script of `assert count == 1` replacements after a partial revert duplicates the inserts the revert
  skipped: guard insert-only edits (`if new not in s`) or revert with `git diff > patch; git apply -R`.

## HMI in the browser (2026-12-04, docs/hmi.rst "HMI in the browser")

- WebAssembly build of hmi-cpp (Emscripten, SDL2/SDL2_ttf ports) served by the Pi's `ksphmi-web.service`
  (`hmi-cpp/web/ksphmi_web.py`, stdlib only, HTTPS 8443, self-signed cert in `~/dev/run/ksphmi/web`), which bridges
  WebSockets to kRPC TCP 50000/50001 and UDP 50002. Read-only unless the page unlocks with `[web] pin` from
  `~/dev/run/ksphmi/config.local.toml`; refused calls are logged in `journalctl _SYSTEMD_USER_UNIT=ksphmi-web.service`.
- emsdk lives in `build/emsdk` (in a worktree: symlink it from the main checkout's build/). `./ci build_hmi_web`,
  `./ci test_hmi_web` (service tests + kspsim -> service -> ksphmi.js in Node -> `build/hmi-web-test/web-e2e.png`),
  `./ci deploy_hmi_web [--install]` (interactive only, deploy lock).
- `?game=sim` (2026-12-04): ksphmi_web.py bridges `/ws/sim/tcp|udp/PORT` to kspsim on the Pi (`--sim-address`,
  `--sim-ports 50010,50011,50012`, `--no-sim`), control without the PIN there only; `kspsim-web.service` comes from
  `./ci deploy_sim_web --install` (docs/simulator.rst "On the Pi"). app.js changes need `./ci deploy_hmi_web` too.
- A new kRPC procedure the HMI calls must be added to the service's read-only allowlist (`READ_ONLY_METHODS` in
  ksphmi_web.py) when it only reads, or the browser HMI shows it missing; `test_web_service.py` lists both kinds.
- All socket calls go through `net.hpp` (`connect_to`, `send_to`, `recv_from`, `pending_error`, ...): a raw
  `connect()`/`sendto()` elsewhere compiles but bypasses `src/webnet.cpp` in the browser.
- Gotchas found: exceptions need `-fwasm-exceptions` (else `Aborted` at the first throw); `target_link_options`
  dedups repeated `--preload-file`: use `"SHELL:--preload-file A@B"`; with PROXY_TO_PTHREAD the pthread's JS `ENV` is
  its own copy, so the page's settings paths are imported with `setenv` (`web::import_environment`); in Node,
  `require('ksphmi.js')` ignores a global `Module` (the script declares its own `var Module`): evaluate it with
  `vm.runInThisContext` (`web/node_run.js`) and Node reads the HMI's arguments from that Module only then.
- The RFC 6455 GUID is `258EAFA5-E914-47DA-95CA-C5AB0DC85B11`: a mistyped one (2026-12-04) passed our own Python
  tests but Chrome ("Incorrect 'Sec-WebSocket-Accept' header value") and Node ("The operation was aborted") refused
  every upgrade. `test_websocket_accept_matches_rfc6455` checks the RFC's own example.
- Real Chrome from WSL: headless `--screenshot` shows nothing useful (no console). Drive Windows Chrome over CDP with
  the Windows Python (`--remote-debugging-port` listens on Windows' 127.0.0.1 only, not reachable from WSL):
  console lines, exceptions, `Module.ksphmiFrames` and a `Page.captureScreenshot` (see the hmi.rst section).
- Frames: software renderer, 6-24 ms per 1280x800-2560x1600 frame in wasm on the PC; no browser on the PC to test
  the page itself (no Chromium/Firefox installed): check the page on the LAN after a deploy.
- Pi screen GAME / SIMULATOR (user, 2026-12-04; docs/hmi.rst "Pi screen source"): `ksphmi.service` sets
  `KSPHMI_SOURCE_FILE=%h/dev/run/ksphmi/source.toml`; `SwitchSource` (src/sourceswitch.cpp) reads it every 0.5 s and
  switches live between the usual source and kspsim at 127.0.0.1:50010/50011 (context 50012, no discovery), then
  writes `source.applied` next to it. kspsim's page (:8090, `--pi-source-file`) writes the file. Diagnose with
  `cat ~/dev/run/ksphmi/source.{toml,applied}` and `journalctl --user -u ksphmi | grep "Pi screen source"`. On SIM
  every skin shows an amber SIMULATOR badge and the waiting screen's server line starts with SIMULATOR. A switch stops
  the old target after starting the new one (its queued commands die with it), so commands never cross over.
  Deploy both sides: `./ci deploy_hmi` (unit + binary) and `./ci deploy_sim_web` (unit + page). `--address` runs and
  `KSPHMI_LOCAL_CONFIG=/dev/null` (tests) never create the switch.
- Art per source (2026-12-04: after a SIM visit the simulator's noise Kerbin stayed on the game's LINK SEARCH screen,
  because Display kept looks "while a sample lacks them" across the switch). `HeldLooks` (bodylooks.hpp) drops looks,
  details, reliefs and game art when `Snapshot::source_label` changes (journal `body looks and game art dropped: the
  source is now ...`); the sim target caches in `~/.cache/ksphmi/{looks,terrain,gameart,models}-sim`
  (`KrpcSource::Options::cache_scope`, `scoped_cache_dir`). Reliefs are read from disk "at once" by name, so a shared
  dir WOULD leak across sources. Offline repro of a switch: kspsim headless on 50010/50011/50012 + `ksphmi --config F`
  (`[krpc]` a closed port, `discovery = false`) with `KSPHMI_SOURCE_FILE=T` and `XDG_CACHE_HOME=scratch`; write
  `source = "sim"`, then `"game"` from a background `sleep 20`, `--screenshot X --seconds 32` lands on the waiting
  screen. Start kspsim with `exec` in its subshell or `kill $!` leaves python running on the ports.

## Steampunk legends and the Mac's glyph widths (visual QA 2026-12-06)

- Steampunk letters each glyph as its own `c.text()`, so `on_text` reports single letters ("S 13 px" in a census
  failure is the first letter of STOWED). Fits are width-based: the Mac's FreeType gives slightly wider Cinzel than
  the Pi's, so a legend fitted at the edge on the Pi drops below the census floor on the Mac. Fix such cases with
  room (bulb shrinks, column layouts, legend across the cell), never with a Mac-only branch.
- `CockpitPainter::bulb_lamps()` (Steampunk): one legend size and one bulb per lamp group, chute lamps in one column,
  narrow SYSTEMS cells put the legend across the cell (`switch_lamp`). Indicator rects can move per painter; control
  rects (`face`) are hit areas and stay in the shared layout.
- Steampunk DESCENT chips live in the ORBIT well's top band (`DescentTitleScope` with an empty keepout); the
  plot starts 5u below the well's top, so the band is free.
- Waiting screens with a planet need a look cache: copying `~/.cache/ksphmi/looks` into a temp
  `XDG_CACHE_HOME/ksphmi/looks` is enough for local renders (never commit the renders: game art).
- The session scratchpad can be shared with other agents of the same hub: keep scripts in your own subfolder.
- Regression tests for these: `hmi-cpp/tests/test_skins_qa.cpp` (ctest `skins_qa`).

## Shared-file QA fixes: chrome, badge, orbit pins (visual QA 2026-12-06, leftovers)

- The touch overlays (status bar, control strip, MAIN SCREEN sheet) take `chrome_style(skin)` (`touchstatus.hpp`):
  face + colours per skin; `main.cpp` passes the touch Display's skin and puts it in the overlay's repaint key.
  `skin_typeface(skin)` is the one place that maps a skin to its font file (Display's SIMULATOR badge uses it too).
- The touch overlay's repaint key is `touch_overlay_key(skin, status)`: the bar's text alone (`TouchStatus::key()`)
  has no skin, and the skin changes inside `draw()` (`Display::resolve_skin`). `main.cpp` calls `resolve_skin(snap)`
  before keying the overlay; without both, the header and strip stayed in bit16/bit8 (or any old skin) after a
  numpad key or context switch (user, 2026-12-06; test `touch_overlay_repaints_on_a_skin_change`).
- `apollo.cpp`'s `brass` is thread_local and set only while ApolloSkin draws: code called from outside (e.g.
  `ApolloSkin::badge_slot` from Display) must test the member `steampunk_`, or it takes Apollo's branch.
- `Canvas::on_text` is NOT copied into art canvases (`same_screen_as` copies `on_box` / `on_layout_text` only): a
  legend engraved in cached art (Apollo waiting annunciator) is seen in tests through `on_box` (Key title).
- Text rect heights are not the size in units: Barlow Condensed reports about 0.76 x units (1.51u -> 1.15u high).
  Check sizes against measured heights, and compare a portrait change with the landscape layout test
  (`main_portrait_instruments_and_glance...`: portrait never smaller than landscape) before growing landscape text.
- ORBIT pins (`Display::orbit_pin`) lengthen their stem (up to +2.4u) when every side is covered (vessel icon at
  Pe); time-tick labels are placed after `place_orbit_tags()`, across the trajectory, skipped when they would cover
  a HARD reservation (`overlap(box) >= 2 x area`; the planet is SOFT).
- A light veil (alpha 36) keeps a dimmed key's legend at 4.5:1 on KSP1's grey keys; the cockpit's 150 gave 3:1.
  Tests: `hmi-cpp/tests/test_skins_qa.cpp` (contrast measured as brightest / median luminance in the key).

## Contract popups, scene text sizes and out-of-tree ctest (2026-12-05, P2 R-013/R-017/R-031/R-032)

- `ctest` with a build dir outside `hmi-cpp/` (e.g. `~/wk/devKSP/p2-builds/X`) cannot find `assets/` ("font not
  found"): export `KSPHMI_APP_DIR=<worktree>/hmi-cpp` for the run. Running a test binary directly from `hmi-cpp/`
  works without it. The full suite takes ~2 min when the Mac is idle, but ~90 min under heavy parallel
  load, when `tcp_camera_feed_reports_a_refused_channel` (core) failed once on timing; it passes alone.
- Scene painters (`CockpitPainter::text`/`measure`) apply `readable_units`: anything under 2.8u is drawn 1.4x larger
  (max 2.8u). Budget rows for the drawn size, and measure with `p.measure` (never `c.text_width`) when wrapping.
- Contract popups dock over `flight_layout(c, popup_flight_deck()).vessel` and are HELD while
  `contract_popups_held(s)` (throttle > 0 or node < 60 s). `--demo` flies at throttle 0.42, so the CLI demo at
  `--seconds 3/9` shows NO popup; capture popups with the render test `contract_popups_show` (throttle set to 0),
  which saves `<skin>_contract_popup[_2520].png` and `<skin>_contract_popup_requirement_2520.png`.
- Apollo flight = `FlightDeck` (flightdeck.cpp); Steampunk flight = `ApolloSkin` with `brass` (apollo.cpp). Both
  lower-left panels are NEXT EVENTS from `flight_events()` (Apollo: seven-segment `888:88:88` windows cached in art).
- MechJeb: `mj_module_flying` (engaged, MANEUVER PLANNER excluded) drives the page-bar chip, the 0.8u row bar and
  the 1.6u ring. DOCKING lamps order: ALIGNED, ON AXIS, ROLL OK, DOCKED, gap 2u, TOO FAST.

## Pin labels in ORBIT and MAP VIEW (2026-12-05, review R-023/R-024/R-034)

- One placer for both: `include/labelplace.hpp` (`LabelPlacer`, `cluster_points`). Reserve every pin/icon (and
  ORBIT's planet disc square) first, then `place()` each label: first free of right, left, above, below, tested on a
  0.25u grid (no side-flipping on sub-pixel motion), never hidden (falls back inside the bounds).
- ORBIT queues pin values (`Display::pin_value` -> `orbit_tags_`) and draws them in `place_orbit_tags()` after all
  pins: plates first (one opaque batch in `Display::orbit_well`), then text. Each skin's orbit scope must set and
  restore `orbit_well` (classic PANEL, Apollo CRT #000803 inset / #070A09 scene, Steampunk palette.WELL, ksp1/ksp2
  `Paint::well`). Text drawn through a skin's `orbit_label` hook is sized with `Canvas::Measure` (text() returns its
  rect and draws nothing), because hooks change size, case and letter spacing.
- Planned Ap/Pe pins are hollow (`orbit_pin(..., hollow=true)`): drawn as convex box + tip triangle pieces.
- MAP VIEW: `Frame::tag` queues marker labels; `place_tags` folds 3+ labelled markers within 4u into a cluster pin
  ("KERBIN \u00b7N", `MapFrameInfo::clusters`, listed under CLUSTERS in the data column) and plates the rest in the
  view colour #020306. Markers faded behind a body keep a shadowed caption without a plate: a plate there broke
  `map_view_lights_the_games_normal_map` (it measures terrain contrast below the vessel).
- ctest from the build dir fails demo/render tests with `./assets/... Parameter 'src' is invalid` (assets resolve
  from the cwd): run `ksphmi_tests`, `ksphmi_render_tests` and `tests/test_screenshots.py` from `hmi-cpp/`.
- Draw every icon (vessel, Sun mark) before `place_orbit_tags()`: an icon drawn later lands on a label. The placer
  tries two farther rings before its fallback, which minimises weighted overlap (planet disc `SOFT`, the rest `HARD`).
  Integrated with larger text (R-006) the old first-inside fallback put plates on the disc and under the vessel.
- Visual QA 2026-12-06: `place()` now tries the four corners after the four sides on every ring and its fallback
  weighs all 24 positions. `segment_hits` / `polyline_hits` keep a label off a drawn line (descent impact time,
  ground-map labels: test the polyline, not per-segment bounding boxes, which block every spot near a diagonal);
  `segment_outside` breaks a leader drawn after pins. Map pins under the active vessel rise on a stalk
  (`Frame::above`; lifted pins join it so a later pin such as DN rises over them, else the texts-overlap test fails).
- Where things are drawn: the ORBIT inset/scene pins, apsis tags, time ticks, EVA IMPACT/ATM pins, vessel icon and
  the descent title chips (`descent_title_chips`) live in `display.cpp` (`orbit_pin`, `inertial_orbit`), not in
  `orbitview.cpp` (orbit maths only) or `orbitscene.cpp` (scene layout and data column).
- A render test for "line through a label": collect the label rect with `Canvas::on_text`, keep the ones inside
  the plot (`last_orbit_rect` / `orbit_scene_layout(...).view`), count line-coloured pixels in it with
  `Screen::pixel`. Lettered skins (Steampunk) report spaced capitals to `on_text`: skip them for text matching.

## Rules for hmi-cpp and the Pi (moved from CLAUDE.md, 2026-12-05)

Design and code invariants every HMI change keeps (they were in CLAUDE.md; only HMI work needs them):

- HMI facility screens need KSPSerialIO UDP 50002 context as well as kRPC: stock kRPC active_vessel is null
  outside flight and does not distinguish the Space Center building dialogs. Use facility spawn/despawn events.
- HMI reconnects discover the PC by broadcasting the same context request on UDP 50002 after the saved address
  fails. Disable discovery in isolated client tests so an open real game cannot redirect their connections.
- Pi kiosk boot is `hmi-cpp/systemd/setup-kiosk.sh`: `./ci deploy_hmi` reruns it over `ssh -t` (the user types the
  sudo password) when its sha256 differs from `/etc/ksphmi-kiosk.applied`; it never reboots. It hides boot text
  and firmware splash, masks tty1 getty, keeps the journal on disk; lingering starts the HMI without login.
  **Never `console=ttynull`**: it hung the Pi 4 at boot (black, no ping, no journal). Keep `console=tty1` + `quiet`.
- On Windows, `hmi_ssh` prefers native Windows OpenSSH: Git Bash/MSYS SSH can abort long remote builds
  with `poll: No error`. Keep stdin available for piped tar transfers; do not blindly retry deployments.
- Raspberry Pi HMI: reach it only as `ssh ksphmi` (alias in `~/.ssh/config`; never put its address or user in
  the repo). Anything needing `sudo` there is run by the user. `hmi-cpp/` is LF (`.gitattributes`), not CRLF.
- Pi services (user, 2026-12-04): besides `ksphmi.service`, user units `ksphmi-web.service` (the WebAssembly HMI,
  HTTPS 8443, self-signed cert in `~/dev/run/ksphmi/web`, READ-ONLY toward the game unless a `[web] pin` in
  config.local.toml unlocks a session; the filter is server-side) and `kspsim-web.service` (the simulator: control
  page 8090, kRPC 50010/50011, UDP 50012; `?game=sim` points the browser HMI at it). Ports 8080 (LG TV app) and
  50380 (mailbox) are taken. Deploy with `./ci deploy_hmi_web` / `./ci deploy_sim_web` (interactive only, same
  pi-deploy lock + INFO). Cockpit audio stays OFF on the Pi (config.local.toml). The Pi has no keyboard: scenes are driven from
  the touch screen (two displays); the game PC's numpad remote exists but is off by default (`HmiNumpadRemote`;
  check KSP's settings.cfg before giving any numpad key a job: "." is NAVBALL_TOGGLE).
- The HMI is always full screen at the display's native pixel size on every platform (user, 2026-11-15): no size settings, `ALLOW_HIGHDPI` on macOS, and a window/display size change rebuilds Canvas and Display. `--size` is for off-screen frames only; `--windowed` only for the virtual-desktop test harnesses. Boot ready file: Linux only.
- HMI keyboard = remote KSP keyboard with KSP's default bindings (user, 2026-11-15; docs/hmi.rst). T/R in the VAB go through KSPHMI.Press into EditorNavigation; Ctrl+1/2 pick the skin (1-0 are action groups), Esc quits (Q is roll). Since 2026-12-05 the HMI's Ctrl
  shortcuts are off by default (`[input] hmi_shortcuts = false`, always off with two displays) and the plugin's
  numpad scene remote is off unless `HmiNumpadRemote` is 1 in config.xml (0.19.37.0); KSP's flight keys typed
  into the HMI window still go to the game. Held axes and throttle go through KSPHMIFlight into the plugin, never kRPC Control axes/throttle: those cannot yield to the board's joystick and kRPC's throttle stays latched. The frame loop only queues commands: kRPC calls stay on the telemetry thread.
- HMI `Canvas::polygon` fills convex shapes only: split concave icons and ring sectors into triangles/quads.
- NavBall speed uses `orbit_speed_reference_frame` / `surface_speed_reference_frame` /
  `target_speed_reference_frame`: `orbital_reference_frame` co-moves with the vessel and reads zero speed.
  Attitude uses the surface-frame quaternion; vessel axes are right, forward, down, surface axes up, north, east.
- Every skin's NavBall (Apollo too, user 2026-11-16) uses the same markings: bold compass bearings only on the 0 and
  +/-45 degree pitch bands, placed halfway between two meridian columns (never on a column: it crowds its line,
  ticks and pitch numbers), and regular pitch labels every 10 degrees beside each column. Lift horizon bearings 5 degrees into the blue hemisphere so their backgrounds
  do not cover the brown ground. The fixed yellow boresight includes a center dot. Marker
  edge margins must account for the complete glyph size, so larger symbols cannot spill outside the globe.
- NavBall volume lighting is a cached low-resolution alpha map, scaled once per size. Shade the globe and
  graduations before drawing navigation markers; avoid per-pixel work inside the Pi's frame loop (software
  renderer: opaque batches with `SDL_BLENDMODE_NONE`, static art cached per size).
- ORBIT must clip its contents to the panel interior and restore the caller's clip on every exit path (exceptions too):
  hyperbolic curves and distant vessel markers can extend arbitrarily far beyond the diagram scale.
- NavBall degree labels must not be hidden by screen-space rectangle collision tests: rolling changes rounded
  rectangles and causes flicker. Use continuous foreshortening and limb fading; pitch ladders have 10-degree
  major ticks and 5-degree minor ticks, with stroke widths scaled to display height.
- The +/-45 degree NavBall parallels use thin, long horizontal segments interrupted where the compass bearings sit,
  halfway between columns; keep these bands in addition to the local five-degree pitch ladder ticks.
- HMI geometry uses the plain `Point2` coordinate type in `vec.hpp` instead of returning
  `std::pair<double, double>`: GCC on ARM emits historical C++14/C++17 ABI notes for the latter.
  Rebuild all HMI targets after coordinate type changes; do not disable `-Wpsabi` globally.
- HMI numeric casts must validate before conversion: all integer configuration fields require finite, integral
  values within int range; clock UT must be below 2^63. `double(LLONG_MAX)` rounds to 2^63, so use an
  exclusive power-of-two bound and test the adjacent representable double with float-cast-overflow enabled.
- The flight right column comes only from `flight_layout()` (all skins and render tests): Classic/Steampunk use
  a 34u ORBIT | VESSEL row; Apollo Flight Deck uses the approved half-screen profile with a 33u row (user,
  2026-11-16), NavBall below. A shorter NavBall must close up the apollo readout rows and move or
  shrink the classic globe (speed box above, HDG caption 1.4u above SAS MODE); never hard-code panel rects.
- Keep the ten flight metric tiles in the upper-left block below 40% of screen height. Resources are vessel
  totals in KSP units (0 capacity = absent, 0 amount = empty, missing data = unknown); staging is read-only.
  Rebuild resource/stage collections after stage or parts changes, including docking and decoupling.
- kRPC server exceptions (InvalidOperationException, ArgumentException) reach Python as plain `RuntimeError`,
  not `krpc.error.RPCError`. On the launch pad `surface_speed_reference_frame` is singular and stage `delta_v`
  is unavailable: optional HMI streams catch `Exception`, drop only the failing marker or value and retry
  later, never rebuild every sample and never end the vessel session.
- ORBIT's live vessel marker must use Cartesian position in the body's non-rotating reference frame, with
  fixed view axes per vessel/body. Never anchor the camera or live marker to periapsis/true anomaly:
  near-circular RCS impulses can flip apsis direction without moving the vessel's position.
- Only `KSPSerialIO.Hmi.dll` (kRPC service KSPHMI, the Pi's VAB report) may reference kRPC; it targets .NET 4.7.1
  because kRPC 0.7 is a .NET 4 assembly, and builds against the install's Managed + GameData/kRPC (read-only). The
  report format v1 has four copies that must agree (plugin, hmi-cpp, kspsim, shared fixture): see the skills.
- Facility screens (VAB, Tracking Station, Astronaut Complex) follow an approved roadmap and order:
  `docs/hmi.rst` "Facility screens roadmap". All extend the one kRPC service `KSPHMI`; never a second service DLL.
- Pi screen going black for seconds while `ksphmi` keeps its PID and frame rate: watch
  `/sys/class/drm/card1-HDMI-A-1/status` (flapping connected/disconnected = HDMI cable or connector). A "no
  signal" monitor with `Cannot find any crtc or sizes` in dmesg means no monitor was detected at boot. The splash
  must only use the DRM framebuffer (`vc4drmfb`): the firmware's `simplefb` is fb0 for ~2 s and then replaced.
- Keep approved mockup content separate from visual identity: extend the real Apollo/Classic drawing helpers,
  and verify actual renderer captures. Windows environment variables such as KSPHMI_SHOTS must be set inside
  WSL when the ci wrapper does not forward them.
- When integrating platform HMI launcher changes, preserve native Windows/MSYS2 and WSLg monitor handling
  while keeping macOS native full-screen and Retina rendering; do not resolve launcher conflicts by replacing
  one platform's runtime path with another. Build the kRPC service on the Windows KSP host before deployment.
- Steampunk is the third HMI instrument skin (Ctrl+3 / --skin steampunk), sharing Apollo geometry with
  independent cached art. Palette changes are scoped per draw so switching skins cannot recolour Apollo.
  Use actual renderer screenshots to review it; the approved image is a visual reference, not runtime evidence.
- A rendered skin proposal includes materials, assets, typography and composition: a palette-only variant
  does not implement an approved render. Steampunk bundles its generated source/runtime artwork and licensed
  typefaces under hmi-cpp/assets; keep them in deployment packages and review actual renderer captures.
- Apollo Flight Deck uses proposal A materials/layout plus proposal B's NavBall bezel, with the shared full
  markings in every skin. Preserve that profile and the quaternion/inertial physics separately from its generated material assets. NavBall
  glyph caches must include font face, and cached redraw must restore the last frame's face; otherwise a
  Classic-to-Apollo switch changes cached animation pixels even when fresh full frames look correct.
- The broad `hmi-cpp/** text eol=lf` Git attribute needs explicit binary overrides for PNG/BMP/TTF assets.
  Verify committed asset bytes against their originals before pushing new art/fonts; text normalization can
  silently corrupt them even when a local renderer still reads the untouched working-copy files.
- KSP1 Stock (ksp1 / Ctrl+4) and KSP2 Redux (ksp2 / Ctrl+5) are independent of telemetry source.
  Preserve native resource names and empty/unknown/absent semantics in every skin; key static resource art
  by names/page, not amounts. Keep flight controls out of facility/editor screens. Match approved materials,
  fonts and instrument housings with actual renderer captures across the full scene matrix.
- Review theme changes across waiting/no-vessel, every facility, all editor modes and flight/stale states.
  Shared frame artwork does not automatically restyle local illustrations/cards. Changing lamp legends must
  not be baked into static art; material changes must preserve red/green warning and reachability semantics.
- Software SDL surfaces are CPU-read for fbdev and PNG output: flush the renderer before those reads,
  rather than relying on incidental texture uploads to execute queued commands. Review warmed-up CLI
  screenshots as well as direct renderer tests; keep generated concepts separate from runtime evidence.
- Steampunk's reference revision uses cached convex-glass dial art with live calibrated needles, exact
  digital readouts and glass resource tubes. Fixed scales must indicate saturation without clamping data;
  missing or escaping-orbit measurements must never acquire a fabricated needle.
- All themes select ORBIT artwork by the snapshot's body name from assets/bodies (17 original-system bodies).
  Classic and Steampunk show colour; Apollo remains green CRT throughout, including atmosphere, curves,
  dashes, markers and annotations. Cache identity includes body and colour mode; bound memory to the latest
  body per mode. Unknown custom worlds may provide a safely named BMP, otherwise use neutral shading,
  never Kerbin geography. Restore hooks/palette/clip; convert luminance only when loading a material.
- 8-BIT skin (`bit8`, retro pixel variant, 2026-12-06; Ctrl+Shift+2 / `--skin bit8`; `retro_pixel.hpp`). Lessons:
  - The pixel pipeline is in the canvas: `Canvas::set_pixels(4)` makes `w`, `h` and `u` logical (W/4 x H/4) and
    draws into a texture; `present_pixels()` copies it by exactly 4 with nearest-neighbour and leaves the real
    screen selected, so the next frame starts with `set_target(nullptr)`. `real_w()` / `real_h()` are the screen.
    Every point from the real screen (taps, test helpers) is divided by `Canvas::pixels()` before a hit test; hit
    boxes are the logical rects times the pixel size. A new pixel variant (`bit16`) adds a `PixelStyle` and its
    scale in `pixel_scale_of`; `Display::draw` falls back to `terminal` when the logical texture cannot be made.
  - `Canvas::Retro::flat` snaps every colour to the palette and drops alpha below one half; nothing may blend.
    Textures are refused unless made by `retro_pixel.cpp` (globe, NavBall disc, camera feed with a Bayer dither).
  - Lettering is a bitmap `Font` behind `Canvas::font` (5x7 at 1x / 2x / 3x, 3x5 tiny), so the shared fitters work;
    a size asked in units maps to a face (tiny under 7 px, 2x from 17 px, 3x from 27 px). Rows that must share a
    size pick one face for the row first (mixed faces in one row were the most common defect in review).
    `bit8_faces_cover_every_character_the_scenes_draw` lists code points without a glyph: add them to `pixfont.cpp`.
  - Skin-specific drawing goes in `retro_bit8.cpp` through hooks with do-nothing defaults: `CockpitPainter::
    sas_mode`, `choice`, `group_key`, `guard_cover`, `vessel_3d` (added for bit8) and main's `module_row`, `badge`,
    `meter`, `ChromeStyle::painter` (`pixel_chrome`). The overlay's chrome is painted by the shared entry points;
    `main.cpp` only selects the overlay's logical canvas before and presents it after.
  - Test helpers: `Screen::pixel()` reads the logical canvas, `real_pixel()` the screen. Portrait-vs-landscape text
    size tests allow one face step (5x7 to tiny, 0.7) for a pixel skin and nothing more (`portrait_floor`).
  - The pixel size is per screen (`pixel_scale_of(skin, w, h)`: landscape needs 360 logical pixels of height,
    portrait 270 of width; 4, else 3, else 2). Never test `Canvas::pixels()` to mean "pixel skin" in drawing code:
    the cached art is drawn on a plain canvas (pixels() == 1) with the same guard, so the two passes would lay out
    differently. Use `c.retro && c.retro->flat`, or the skin name where only the canvas size is known.
  - Texts reach `on_text` hooks as written (the faces fold to capitals themselves): do not upper-case before
    drawing, or tests that look a legend up fail. Legends that do not fit: `pixel::short_legend`, never "..".
  - `Rect::inflate(d, d)` grows the rect by d in total (d / 2 a side): a 1 px rule around `r` is
    `fill(r.inflate(4, 4))` then `fill(r.inflate(2, 2))`.
  - Comparing a skin's renders between two builds: `--screenshot` frames are not repeatable where demo values or
    the terminal flicker move (six shots gave six files), so compare static screens (VAB, Space Center, CONTRACTS),
    the touch screen (repeats within a few shots), and the waiting screens with `KSPHMI_SHOTS` from the render
    tests of two builds with the same `KSPHMI_HIDE_ADDRESSES` (only the build id line differs).
  - Merging main into a branch with no commits: `git stash -u`, `git merge main` (fast-forward), `git stash pop`,
    then resolve and `git stash drop` once the build and tests pass. Unmeasured on the Pi: bit8's frame time.
- 16-BIT skin (`bit16`, third retro skin, 2026-12-06; Ctrl+Shift+3 / `--skin bit16`; `retro_bit16.hpp`,
  `retro_bit16.cpp`, `retro_bit16_screens.cpp`, `retro_bit16_mat.hpp`, `pixfont_tall.cpp`). Lessons:
  - It reuses bit8's pipeline through three narrow switches in `retro_pixel.cpp` (`pixel_style`, `pixel_guard`,
    `pixel_chrome`) and `RetroSkin::draw`; everything else is its own files. Canvas hooks added for it, all off by
    default: `Canvas::Retro::tall` (tall 6x10 face with lower case from 10 px), `shadow` (drop shadow of every
    text), `emboss` (light edge of dark text; a lit key sets it for its own legend only: a white edge on every
    dark text made lit legends unreadable) and `line_shadow` (set only around `Display::orbit`).
  - No 5x7 at 2x in a skin with a lower-case face: between two lines of the tall face it reads as shouting
    capitals (CONTRACTS showed it). Sizes from 10 to 20 px all take the tall face at 1x.
  - Shared compositions size captions for about one unit a character. A 7 px cell at u = 4 is 1.75 units: captions
    of two units or less step down a face (`bit16::caption_face`), else `layout_audit` reports overlaps on the
    landscape sizes.
  - An `orbit_label` hook is also called under `Canvas::Measure` at the origin with a left anchor: a clip test
    there must look only at the right end, or every tag measures as empty and its two lines overlap.
  - A value tile shares one face across its row, so compute that face with the same room the tile draws with and
    let it drop the decimals before it drops a face (1920x1080 tiles are 55 logical pixels wide).
  - Dithered materials are `Bmp` pictures blitted through a transient texture; pictures that cost per-pixel
    maths (globe, dial face, title limb) are cached as pixels. Unmeasured on the Pi: bit16's frame time.
  - `layout_audit` "waiting sim" can fail once when the network line changes from "looking up" to the address
    between two frames of the test (a race in the test, seen once in three runs): run it again.
- Terminal skin (retro, 2026-12-06; `RetroSkin`, Ctrl+Shift+1 / `--skin terminal`). Lessons from building it:
  - The one-hue and no-fill rules live in the canvas (`Canvas::retro`, set by `Display::draw_scene` while a retro
    skin is shown): colours are mapped to the ramp, fills become outlines, text is drawn in capitals (hooks still
    get the text as written, so tests look texts up unchanged) and textures are refused outside a
    `Canvas::RetroTextures` scope. New shared drawing code needs nothing for this skin; a new textured draw needs
    its pixels converted (`retro_quantise`, `retro_dither`) and that scope, or it will not appear.
  - `Canvas::clear` is not guarded (tests fill the canvas with a marker colour through it).
  - Anything a skin sets on `Display`'s canvas or NavBall for itself must survive until `Display::animate()`
    (NavBall-only frames): the guard, its halo flag, `Navball::wire` and the typeface. Resetting the halo at the end
    of `RetroSkin::draw` made the composed frame differ from a full redraw.
  - Time-driven decoration (glyph flicker, blink) makes "two draws give the same picture" tests fail when each draw
    reads `monotonic()`: such tests pass one time to every draw. The ORBIT globe turns with the game clock, not
    the frame time.
  - Glyph flicker candidates are the cached art's text runs (`Canvas::text_runs`), less every run on a Key box's
    face (collected through `on_box`, a legend lettered by `painter.text` has no Key owner), runs with figures and
    the guarded actions' words. It is drawn right after the panel blit, under the live pass.
  - The code rain keeps out of where the previous frame lettered live text (the frame's `text_log`), so its glyphs
    are not cut by the texts' background covers. Unmeasured on the Pi: the full-screen overlay blend and the rain
    (at most 700 glyph blits of about 0.9 k px) on the software renderer.
  - A monospaced face is wider: fitted texts shrink more than in the condensed faces (the portrait-vs-landscape
    size tests allow 0.85 instead of 0.9 for this skin).
