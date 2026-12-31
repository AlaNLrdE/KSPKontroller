---
name: kspcontroller-workflow
description: Step by step workflow for changing the KSPSerialIO plugin or the Arduino firmware, deploying to the shared wk-rea KSP install, flashing the UNO R4 and diagnosing a frozen board from KSP.log. Use before any deploy, flash, game test or board hang investigation in the KSPKontroller repo.
---

## Change, build, check

1. Edit (CRLF-safe Python script), bump `AssemblyInfo.cs` and the top `CHANGELOG.md` entry together.
2. `./ci build_all` (plugin + sketch + HMI compile). `./ci verify` must show no new FAIL.
3. Commit locally. Push only when the user says so.

## HMI switches in config.xml (2026-12-05)

`KSPSerialIO/config.xml` ships both HMI-facing switches off; an install's `PluginData/KSPSerialIO/config.xml`
missing a key reads it as 0 (docs/plugin.rst):
- `HmiSceneCommands` (0.19.34.0 / 0.19.36.0): 1 lets the HMI's touch screen send facility commands on UDP 50002
  (`KSPHMI/1 GO <nonce> <target>[ confirm]`: space_center, vab, sph, launchpad, runway, tracking_station, ...,
  and `launch` in the VAB / SPH). 0 = the HMI stays read-only toward the KSC.
- `HmiNumpadRemote` (0.19.37.0): 1 makes the game PC's numpad step the HMI's scenes in flight; 0 = the plugin never
  reads those keys (`numpad remote off` once in KSP.log, every `KSPHMIFlight.RemoteKeys` count 0) except
  Ctrl + numpad 1-8, the HMI's skin keys (0.19.39.0, always on; `HmiNumpadRemote.SkinFor`). A Ctrl chord on the game
  PC is no KSP key of its own (KSP ignores modifiers), but Left Ctrl is KSP's default THROTTLE_DOWN, so a held Left
  Ctrl lowers the throttle: tell the user to use Right Ctrl.
Turning either on is a change in the user's install: KSP closed, the user's OK, `ksp-gamedata` lock.

## Mailbox session: pause + notifier (rules 7a/7b, 2026-12-05)

Every identity reports alive every 10 s and always has exactly one notifier (agent-bus-handbook rules 7a/7b).
1. Session start: `python3 tools/agent_daemon.py --workspace ~/dev --config ~/dev/run/agent-mailbox/pc-hub.json
   pause --minutes 120`, then arm the notifier under a Claude Code Monitor (background, persistent):
   `python3 tools/agent_mailbox.py --config ~/dev/run/agent-mailbox/pc-hub.json notify`. It reports alive and
   prints one line per new message, `new mail for pc-hub: #N KIND from X: <first 100 chars>`; read it with
   `pending`/`collect`. Exit status 3 with a `stopped` line means another session holds the identity: stop, report.
2. Session end: stop the notifier (TaskStop the Monitor), then `agent_daemon.py ... resume`. Never stop or kill the
   daemon service itself; paused, it keeps no watcher and sends no alive report.

## Deploy and flash (KSP closed, other session informed)

1. `tasklist | grep -ci KSP_x64` is 0 (`tasklist.exe` from WSL). Take the `ksp-gamedata` lock and check the arbiter
   ledger (`C:/Users/alanl/wk/wk-rea/ksp-arbiter/ledger.md`): nobody else may be deploying into wk-rea. A local
   session without the mailbox asks the user (the ksp-workbench work is pc-hub's since 2026-12-05).
2. `KSPDIR="C:/Users/alanl/wk/wk-rea/Kerbal Space Program" ./ci deploy` then `./ci verify` (installed DLL == build, other mods intact).
3. Release the lock, INFO to all (hub) or tell the user. Flash: `./ci build_sketch && ./ci upload_sketch COM5`, then `./ci verify --board --port COM5`.
4. If the upload says "No device found": the board is frozen. Double-tap RESET (orange LED pulses), or unplug USB 10 s.
5. From WSL (2026-11-21): `ci` and `tools/verify.py` detect WSL (`is_wsl`, override `KSP_WSL=0/1`), search the
   Windows installs under `/mnt/<drive>`, accept `KSPDIR="C:/..."` (converted by `wsl_path`) and check the game with
   `tasklist.exe`: `pgrep` cannot see the Windows `KSP_x64.exe`, so a pgrep-only check passes with the game open.
   Keep that in any new running-game check, and make it **fail closed**: if tasklist.exe cannot run under WSL
   (interop off, /mnt/c not mounted, not on PATH, timeout) the state is unknown, so `ci` dies and verify.py
   reports "running" (pc-claude review, 2026-11-21); never fall back to pgrep alone. `./ci verify` from WSL now finds the real install, so its install
   and `log:` checks run there too; a DLL built in WSL differs byte-wise from the one built on Windows (embedded
   paths), so `installed == built` fails until the install comes from the same checkout. The board's COM port is
   not visible in WSL without usbipd-win: flash and board tests stay on Windows (`.\ci.cmd`).
6. Native Linux PC (Kubuntu 26.04, 2026-12-06; docs/building.rst "Linux PC host"): the game runs under Steam Proton
   (`KSP_x64.exe` under wine) or native (`KSP.x86_64`). `pgrep -f` sees both: `KSP_PROCESS` in tools/verify.py and
   `pgrep_ksp` in `ci` share one pattern; the `.exe` names must follow `/` or `\` and end the word, so commands that
   only mention `KSP_x64.exe` (grep, taskkill, tasklist filters) do not match. pgrep missing or exit > 1 fails closed
   (ci dies, verify.py says running); tests: `KspProcessPatternTest` (test_verify.py), `KspRunningTest`
   (test_ci_deploy.py). Board: `/dev/ttyACM0`, user in group `dialout` (else "Permission denied"). Plugin 0.19.42.0
   (`SerialPortList`): an empty SERIALCOMM registry key (Proton) falls back to `GetPortNames()`, native Linux adds
   `/dev/ttyACM*`/`ttyUSB*`, and the psapi perf call logs `perf memory: no Windows API` once on native Linux/macOS.
   `ksp_list` also reads the Proton prefix's Player.log (`compatdata/220200/pfx`, `Z:/` stripped) and
   `~/.local/share/Steam` / Flatpak Steam. Not yet tested with the board or the game on Linux.

## Before the user opens KSP (the test must be able to work)

The user's time in the game is the expensive part. When they say they will open KSP, first check, then answer:
1. `./ci verify` with KSP closed: 0 FAIL, and read every WARN that concerns the test (`kRPC:`, `hmi:`, install).
2. Say plainly what this session can and cannot test. Missing mod, firewall rule or Pi setup: stop them and fix
   it (or hand them the admin / sudo command) before they launch. On 2026-11-14 a whole session was wasted
   because kRPC was not installed and that was said only after the game was open.
3. Remind them: the board and the HMI get data only **in flight** (not main menu / space center), and the
   simulator (`./ci sim`) cannot run at the same time (COM5 and port 50000).
4. Only then start a log monitor agent (waits for KSP_x64, streams KSP.log, `save_log` at exit).

## Flashing while other sessions exist

Other sessions may be using the board. Take the `board-flash` lock (hub) and, before and after `./ci upload_sketch`,
tell any local peer session ("flashing COM5 now" / "flash done"). The firmware changes need the user's explicit OK
for each flash (CLAUDE.md rule 1); a request like "disable it in the Arduino" is that OK.

## Reading a game session

- `./ci save_log LABEL` first (KSP overwrites the log). Then `./ci verify --log build/perf/LABEL/KSP.log`.
- `perf` lines: `write_avg_ms` ~0.6 is healthy; ~19.7 together with `rx_bytes=0` means the board stopped talking.
- `KSPSerialIO[BOARD]` lines are the board's own diagnostics once per second (uptime, loops, packet counters,
  `reset=` cause, `matrix=` frame). The last line before a silence shows the board state; a uptime drop is a reboot.
- `tools/matrix_preview.py --log LOG` draws the LED matrix as it was.

## Facts learned (with where)

- Reading MechJeb's IL (2026-12-05, mj-rdv): `tools/managed-inspect` (README there). The copy in the main checkout's
  `build/managed-inspect/il` can predate `IL_ALL=1`; rebuild it into the scratchpad
  (`dotnet build -c Release -o $SCRATCH/ilbin tools/managed-inspect/il`) and run it on a scratch copy of
  MechJeb2.dll. `IL_ALL=1` shows the float constants and `ldloc` order needed to copy a button's exact arguments.

- `~/dev` is a `repo` workspace (2026-11-22, mailbox #1109): a `repo init -g` with a bad group list
  (`default/ksp2,...`, slash instead of comma) followed by `repo sync` rewrote every checkout. The git stores in
  `~/dev/.repo/projects` + `project-objects` (branches, unpushed commits, `.claude/worktrees`) survived, but the
  ignored `build/` (venv, builds, perf, worktree-archive, mailbox configs/history) was lost and each checkout was
  left detached at the manifest revision. Recover: `git checkout main`, `python3 -m venv build/venv` +
  `pip install -r tools/requirements.txt -r docs/requirements.txt`, recreate the mailbox configs. Always pass groups
  comma-separated and including `default`; check `git -C ~/dev/.repo/manifests config --get manifest.groups`.

- A serial write blocked the main thread ~20 ms five times a second; moved to a background writer thread (0.19.3.4).
- The UNO R4 only transmits while the host asserts DTR, and only answers at 115200 baud (0.19.3.1).
- The board froze three times with USB still enumerated and Windows seeing COM5; once the staging was *not* the
  trigger (silence 10 s before it). The 2 s hardware watchdog does not fire if `loop()` keeps running with a wedged
  USB stack, hence the link reset and the plugin reconnect supervisor. The link reset must stay above the longest scene
  load: 12 s reset the board in the middle of a flight scene load (the plugin sends nothing while loading); it is 30 s now.
- Verified in a real flight (session_reconnect1): unplugging the USB for 8 s mid-flight, the supervisor logged
  `lost: send failures`, searched 5 times and reconnected on COM5 without reloading the scene, then 9.5 minutes of flight with no loss.
- A floating analog input (no potentiometer) read ~18.7 % and, with `ThrottleEnable=2`, overrode a cut throttle (and MechJeb's).
- The stage button must call only `StageManager.ActivateNextStage()`; toggling the Stage action group confused
  MechJeb's ascent autopilot.
- `Serial.availableForWrite()` always reads 0 on this core: do not trust it.
- On the UNO R4 **WiFi** (`unor4wifi` defines `-DNO_USB`) `Serial` is `_UART1_` at 115200 to the **ESP32-S3 USB
  bridge**, which owns COM5; the RA4M1 native USB is not used (pin 21 is the USB mux). So "wedged USB" means the
  bridge: `NVIC_SystemReset()`/watchdog reset only the RA4M1 and do not recover it (stage_dead: board rebooted 30 s
  into a silence, link still dead 5 min). Only unplugging USB (power-cycles the ESP32-S3) recovers it.
- 2026-11-14 19:50: a variant that unplugging did NOT fix: the sketch ran (matrix X, RX/TX LEDs blinking,
  screens appeared while kspsim sent) but the PC received 0 bytes (kspsim log "port completely silent",
  `verify --board` no handshake). `./ci upload_sketch` alone failed ("No device found on COM5"); double-tap
  RESET (orange LED pulsing) then `./ci upload_sketch` succeeded and all `verify --board` checks passed.
  Escalation: unplug 10 s -> double-tap RESET + upload_sketch -> ESP32-S3 bridge firmware update.
- Bad frames board -> PC (kspsim "bad frame" lines, ~1 in 180): each was exactly ONE byte short, the checksum,
  always where a ControlPacket and a DebugPacket were written in the same loop(). renesas_uno 1.6.0
  `UART::write()` returns while the last byte is still shifting out. Fix c81d663: `delayMicroseconds(100)`
  after each frame (not `Serial.flush()`, which spins without a timeout); 0 bad frames afterwards. The plugin
  does not count PC-side bad frames, so check them with kspsim (`build/kspsim.log`).
  The signature on the host: `write_avg_ms` ~19.7 with `rx_bytes=0` and COM5 still present.
- Until 0.19.3.16 `CheckLink` measured silence from the last queued packet, so it never fired while flying
  (board-dead-1923: `link_state=up` with `rx_age_ms` 400000+). `./ci verify` check `log: link loss detected`.
- SAS (pin 2) and RCS (pin 9) are push buttons: each press sets the bit to the opposite of the reported AGSAS /
  AGRCS. A switch-level read (old RCS code) only held RCS on while pressed (fixed 2026-11-14).
- Disabled inputs use `-1` pin defines with `#if PIN >= 0` around every use (STAGEPIN, THROTTLEPIN), and the
  docs pin table says so; `check_pins` only parses non-negative pins.
- The plugin applies SAS/RCS/lights/... bits only when they differ from the previous packet (`VControlsOld`), and the
  firmware's SAS/RCS button sends `!AGSAS`/`!AGRCS`. So after a toggle in the game (T/R) the next board press repeats the
  same bit and is ignored. `tools/kspsim` models this (test `test_board_buttons_toggle_like_the_plugin`).
- The CG1 switch (pin 10, pull-up) is sent as the raw level: open or unwired means action group 1 ON.
- `sed -i` in Git Bash rewrites a CRLF file with LF endings: use the Edit tool or a Python helper instead.
- `BoardLink._session(ser, name)` accepts any object with `read`/`write`/`reset_input_buffer`: link behaviour can be
  unit tested with a fake board (see `FakeBoard` in `tools/kspsim/test_kspsim.py`).

- When the firmware idle timeout expires, reset partial receive state before parsing new bytes. Clearing
  Connected alone leaves rx_len active and consumes a reconnect handshake as telemetry. Keep unread serial
  bytes intact. `python3 tools/verify.py --firmware-only` tests the actual receive/dispatch/handshake code
  with fake peripherals, including a handshake already queued when expiry is first observed.

- Matrix data pages can receive infinity/NaN (escape apoapsis) or finite values beyond int range. Check
  isfinite before numeric drawing and saturate finite magnitudes before casting, not afterwards. Missing
  data shows three dashes without unit dots. `--firmware-only` runs the real matrix renderer with fake
  peripherals under UBSan, including float-cast-overflow checks across all five data fields.

- Reject unsupported receive IDs explicitly before accepting any payload. Leaving address/structSize from
  the prior packet lets a checksum-valid unknown ID of the same length overwrite that destination. Clear
  the receive state, count it in dbgRxBadSize, and do not renew valid-packet counters or link timestamps.
  Native receiver tests cover all three destinations plus the next handshake.

- Serial availability before skipping garbage does not guarantee that header, size and ID bytes remain.
  Preserve explicit header/length/ID/payload/checksum states and read only one available byte per transition.
  Keep overlapping BE BE EF headers, and reset header state on timeout too. Native tests split handshakes
  at every byte boundary after garbage, send all packet types byte by byte, and reject empty-buffer reads.

- everConnected belongs to valid packet acceptance, never matrix drawing. A packet at 100 ms can time out
  before the 2500 ms splash ends; if rendering owns this flag, the 30 s link reset is never armed. Native
  tests receive all three packet types without drawing, check the reset deadline, and ensure no-valid-packet
  and invalid-packet-only boots keep waiting without link resets. Hardware reset calls are counted stubs.

- Plugin packet length checks must guard publication and decoding, not just Buttons.Capture: require
  exactly 25 control bytes and 4 handshake bytes before copying to NewPacketBuffer. An ID-only control
  packet otherwise reuses handshake magic and can assert Abort. `--plugin-only` tests the actual built
  assembly via reflection, with log queue main-thread identity unset so no Unity UI/native calls execute.

- HandshakeDisable=1 trusts only the exact configured DefaultPort: bypass enumeration and guard TryConnect
  before constructing any other candidate. Missing/busy ports must retry that port without fallback; empty
  configuration must open nothing. Connection tests load the real plugin with separate test-only serial
  and KSP configuration assemblies (the real settings initializer calls Unity). Assert test bindings first
  and close real plugin workers after each scenario; never deploy the stand-in DLLs.

- An abrupt host close can leave any receive state incomplete while the port reopens before IDLETIMER.
  Use a separate 250 ms inter-byte deadline, checked before consuming queued bytes, without renewing link
  liveness. Native regressions truncate telemetry at every byte boundary; the hardware test also deliberately
  truncates header/payload/checksum and requires the first reconnect probe to succeed. A passing native test
  does not prove the ESP32-S3 bridge or the 60-frame abrupt-close stress case is fixed: repeat hardware runs.
  When extending the hardware suite, update `verify.check_board` too and propagate a nonzero test-process
  exit code: otherwise its older passing cases can hide a failure of the new case.

- CAMERAS copies and mods (0.19.33.0): a copy camera inherits every *shared material* a mod fills from the game's
  camera. Scatterer's scaled-mode atmosphere (`SkyNode.scaledDepthBufferScatteringMaterial`: `_CameraToWorld`,
  `currentVP`, `_scaledAtmosphereScreenBounds`) drew a seam that followed the flight camera; `CameraSeamFix` re-aims
  it per copy render and restores it. EVE's raymarched clouds, scatterer's ocean / local scattering / screen copy
  add per-camera components through `OnWillRenderObject` and are fine. In the `layers alone` line, Camera 00's
  coverage high above a planet is the vessel itself, not terrain. Mod IL without decompilers: `tools/managed-inspect`
  (`dotnet build il -o <scratch>`, `IL_ALL=1 dotnet <scratch>/il.dll <dll> Type.Method`).

## Parallel agents changing the plugin (2026-12-04)

- The harness refused `isolation: worktree` here (".git entry belongs to the folder" check under the repo tool):
  create `git worktree add .claude/worktrees/NAME -b agent/NAME main` yourself and brief the agent with absolute
  paths and the main checkout's `build/hmi-cpp-deps` / `build/venv` (read-only). Remove a stopped agent's empty
  worktree with `git worktree remove` + `git branch -d`.
- Give each parallel plugin change its own version up front (0.19.10, .11, .12, ...): merges then conflict only on
  `AssemblyInfo.cs` (take the highest) and `CHANGELOG.md` (keep every entry, newest first). Expect the same
  "one line lists every procedure" conflicts in `tools/kspsim/krpcserver.py` (service declaration loop, imports)
  and the summary line of `tools/plugin-shipreport-tests/Program.cs`: union them. `git rerere` records each
  resolution.
- After each merge run, from the main checkout: plugin build, plugin tests, kspsim tests (venv), `./ci test_hmi`,
  `verify.py --docs-only`; then `deploy_hmi` (Pi-only, no OK needed). `merge_agent.py`'s full verify FAILs on
  `ship report: installed` until the new plugin is installed with KSP closed: expected, not a merge problem.
- Mailbox waits from a tool shell: prefer `notify` under a Monitor (above); a one-off `agent_mailbox.py ... watch
  --once` runs as a background task and is re-armed; never
  `pkill -f "agent_mailbox.py ... watch"` in the same command line (the pattern matches the shell itself: exit 144).
  A headless peer answers "needs user" for anything visual; ask the user to open that agent's interactive session.
- Merging an agent branch that conflicts in many files (two new scenes in the same lists): abort and ask the agent
  to `git merge main` in its worktree and resolve; it knows both sides. Tests appended at the same spot of
  test_core/test_render: take ours and append the branch's added block (git diff merge-base..branch).
- Never edit `ci` while a `./ci` run (deploy_hmi, test_hmi) is still going: bash reads the script as it runs, so the
  running copy hit `syntax error near unexpected token` after its work was done (2026-12-04) and skipped its INFO.
- An HMI feature that needs a newer plugin must say so on screen when the procedure is missing (2026-12-04: STAGE /
  STATE silently drew the FUEL side view on plugin 0.19.9 and the user thought it was broken).
- kRPC from WSL: the game PC is the default gateway (`ip route | awk '/default/{print $3}'`); kRPC 0.7's Python
  `Module` objects expose `field_list` / `event_list` (each `.name` / `.value`), not `fields`.

## Never call Debug.Log from a worker thread

KSP's in-game debug console creates TextMeshPro UI objects per log line; off the main thread this crashes UnityPlayer
(Access Violation in Mesh.Internal_Create, seen in 10 crash reports). All plugin logging uses `KSPLogQueue.Log`
(direct on the main thread, queued and drained from `Update` otherwise); `./ci verify` check `no direct Debug.Log` enforces it.
In a fresh worktree copy `build/refasm` from the main checkout before `./ci build_KSPSerialIO`: `mkdir -p build`
first (`cp -r .../build/refasm build/` with no `build/` yet copies refasm's contents *as* `build/`), and copy
`build/refasm-net471` too for KSPSerialIO.Hmi.

For a direct Windows Sphinx invocation, set `PLANTUML_JAR` to a forward-slash path (as `./ci sphinx` does).
The default backslash path is shell-quoted by `docs/conf.py` and Java can receive literal single quotes.

## KSPSerialIO.Hmi.dll and kRPC (2026-11-15)

- kRPC 0.7.0's DLLs are built for the .NET 4 runtime (mscorlib 4.0, checked with `dnfile`): anything referencing
  `KRPC.Core.dll` cannot target .NET 3.5. KSPSerialIO.Hmi targets v4.7.1 (`build/refasm-net471`) and compiles
  against the install's `KSP_x64_Data/Managed` (the repo's `Includes/` are pre-1.7: no `VesselDeltaV`).
- `./ci build_KSPSerialIO` skips KSPSerialIO.Hmi with only a WARNING when no KSP install is found, so a branch
  built on a machine without KSP can merge with a compile error there (2026-12-13: 0.19.40.0 `EditorChecks.cs`
  used `SCCFlowGraphUCFinder` without `using RUI.Algorithms;`). Build with `KSPDIR` set before merging any
  KSPSerialIO.Hmi change. Find a KSP type's namespace with `strings -a .../Assembly-CSharp.dll | grep -n Type`
  (the namespace string sits just before the type names) and confirm by compiling.
- kRPC 0.7.0 has `GameScene.Editor` (= EditorVAB | EditorSPH); service attributes are in `KRPC.Core.dll`
  (`KRPC.Service.Attributes`). kRPC declares no `KSPAssembly`, so no `KSPAssemblyDependency` on it. Its own
  validation can be run outside KSP: load the DLL and call `KRPC.Service.Scanner.Scanner.GetServices(errors)` by
  reflection under mono (it accepted KSPHMI: Editor scene, Revision/ShipReport). Leave the service `Id` unset.
- KSP 1.12 delta-v app (seen live 2026-11-15, read from Assembly-CSharp metadata): the app's body and situation
  are `DeltaVGlobals.fetch.deltaVAppValues.body/.situation` (enum SeaLevel, Altitude, Vaccum). The app shows
  `DeltaVStageInfo.GetSituationDeltaV(opt)` = deltaVatASL / deltaVActual / deltaVinVac (same for TWR*):
  `deltaVActual` is the *altitude* value and does not follow Vacuum (Duna vac read 2328 for 2452). Fuel flow is
  pressure-independent, so dv at a pressure = dv_vac * flow-weighted Isp(p) / Isp(vac) (`ShipMath.AtPressure`).
- Editor facts: loading a craft from the other building's tab calls `EditorLogic.SwitchEditor` and moves the
  player to that building (`EditorDriver.editorFacility` changes, kRPC logs a scene switch, no KSP scene change).
  After New the crew manifest (`ShipConstruction.ShipManifest`) still holds the previous ship's crew. The staging
  list is `StageManager.Instance.Stages` (`StageGroup.inverseStageIndex`, `.Icons[i].Part`).
- Stock editor buttons (2026-12-05, launch target 0.19.36.0): `EditorLogic.launchBtn` / `exitBtn` have no
  `AddListener` in Assembly-CSharp: their onClick is wired in the scene (launch -> `launchVessel()`, which runs the
  stock `PreFlightCheck` and its dialogs). Invoke `btn.onClick.Invoke()` after checking `interactable` and the lock
  `EditorLogic.UpdateUI` gates it with (`ControlTypes.EDITOR_LAUNCH` / `EDITOR_EXIT`): onClick.Invoke ignores
  interactable. With no parts the FSM's root-part mode locks EDITOR_LAUNCH (lock `EditorLogic_rootPartMode`).
  REA (mcp__rea) had no decompiler provider configured for .NET PEs (search/decompile: provider_unavailable); use
  tools/managed-inspect. Rebuild it into the scratchpad from the current source (`build/managed-inspect` in the
  main checkout can be stale: IL_ALL=1 then prints nothing extra); `IL_ALL=1` prints ldc.i8 (ControlTypes masks).
- To inspect KSP's API without decompilers: a tiny .NET 8 console using `System.Reflection.Metadata` (in the
  shared framework, no NuGet) lists a type's fields/methods and an IL dump (ldfld/call targets) of one method.
  Read the install's DLLs read-only; never write into the install.
- Windows Python opens text as cp1252 by default: pass `encoding='utf-8'` in edit scripts (a non-cp1252
  character makes `open(p,'w').write()` fail after truncating the file; restore it with `git checkout`).
- Linux VM without root: `apt-get -o Dir::State::Lists=... -o Dir::Cache=... update/download` + `dpkg -x` gives
  SDL2 dev files and `mono-mcs`; `pip install --user cmake`. The repo is LF in git (`text=auto`): a Linux checkout
  is LF, so new files must be LF there (CRLF exists only in the Windows working tree). The VM has no git identity:
  pass `GIT_AUTHOR_*`/`GIT_COMMITTER_*` from `git log -1` instead of changing config.
- `tools/verify.py` content checks must be newline-agnostic: the main checkout is CRLF (core.autocrlf), some
  worktrees/CI checkouts are LF. `read()` uses universal newlines (it once used `newline=""`, so `^VERSION = 1$`
  with re.M failed only in the main checkout). Read repo text through `read()`; `tools/test_verify.py` checks both.

- Since 0.19.5.0 COM5 is owned in the editor too. Do not probe or flash there: close KSP, or confirm a scene
  without the serial owner plus a logged closed port and explicit user/peer OK. Editor testing needs no new
  firmware: SAS/RCS use existing receive-time edges and the plugin routes them on Unity, with neutral telemetry.

## Tool and environment gotchas (moved from CLAUDE.md, 2026-12-05)

Kept here so CLAUDE.md holds only rules. Windows / Git Bash / WSL / macOS details, board and plugin
lessons and agent-branch housekeeping:

- Waiting for KSP to close: a background shell loop `while tasklist | grep -qi KSP_x64; do sleep 3; done`
  (the harness notifies when it ends). Never an agent polling.
- If the harness refuses `isolation: worktree` (it compares `c:` and `C:` paths), create the worktree yourself
  (`git worktree add .claude/worktrees/NAME -b agent/NAME main`) and tell the agent to work only there with absolute
  paths. A worktree created in another machine or VM points to its `/sessions/...` gitdir: `git worktree repair`.
- Before deploying from a long-lived branch, merge `main` into it: an old branch ships old Pi scripts (an old
  `setup-kiosk.sh` re-adds `console=ttynull`). While an agent still edits a branch, deploy its committed state from a
  temporary `git worktree add --detach` copy, never from the folder the agent is changing.
- `installed == built` compares bytes, and a DLL built in a worktree differs from the same commit built in the main
  checkout (paths are embedded): after merging, reinstall from `main` with KSP closed before trusting that check.
- On the Mac the shell is zsh: a command kept in a variable (`M="python3 tools/agent_mailbox.py ..."; $M lock ...`)
  is not word-split and fails with exit 127, and the sequence went on to push without the lock (2026-11-17).
  Write each lock/push command in full and check the lock result before the guarded action.
- In Claude Code's Bash tool on Windows, `set -e` did not stop a push sequence: after a rejected push it
  still printed the success line (2026-11-19). Guard every publish step with `if ! cmd; then ...; exit 1; fi`,
  release the lock on each exit, and compare `git rev-parse main` with `origin/main` after a fresh fetch.
- Repo text files are CRLF. Edit multi-line text with a small Python script that keeps CRLF (see the `edit()` helper
  pattern in `tools/` docs/skill) and `assert s.count(old) == 1`; anchors with `\n` silently fail otherwise.
- PowerShell pipelines may replace non-ASCII characters with `?` in Python source sent over stdin. For
  non-ASCII edits use a UTF-8 script file or a literal patch; read/write text with explicit UTF-8 and preserve
  the target file line endings. Assert anchors before writing so an encoding mismatch cannot truncate a file.
- Heredocs containing quotes break in the Bash tool: write scripts with the Write tool, run them with
  `build/venv/Scripts/python.exe` (system `python` is not installed). `Write` needs a prior Read on existing files.
- `./ci upload_sketch` uploads the last compiled build: run `./ci build_sketch` first.
- `ci` must also run on macOS `/bin/bash` 3.2: expand possibly empty arrays as `${a[@]+"${a[@]}"}` (set -u), and
  guard Windows-only tools (`tasklist`, `netsh`, `cygpath`) in `ci` and `tools/verify.py`. POSIX test servers set
  `SO_REUSEADDR` (Windows keeps `SO_EXCLUSIVEADDRUSE`) or restarting on the same port fails in TIME_WAIT.
- Core 1.6.0 WDT metadata says `renesas` instead of `renesas_uno`: `compile_sketch` copies the installed
  library into `build/wdt-compat/` and fixes metadata only for normal/debug builds. Do not edit Arduino15
  or suppress compiler diagnostics; corrected upstream metadata bypasses the workaround.
- Helpers captured with command substitution must keep stdout machine-readable: `ensure_refassemblies`
  returns only the absolute reference-assembly path; download/status messages go to stderr, even on a cold cache.
- `./ci deploy_all` includes the Pi: preflight SSH/packages/linger, build plugin/sketch, then `deploy_hmi`
  (cross build, tests on the Pi, install, restart, smoke test), then plugin install and board flash/test. Pi failure stops
  before plugin install or flash; `NO_TEST=1` skips only the board test, never the Pi build/tests.
- A failed abrupt-close/reopen hardware test is a real reconnection failure even if the later idle-timeout
  test passes: silence alone does not prove the board is alive. Rerun against the installed firmware with KSP
  closed before changing it; intermittent failures may disappear on repeated tests and must not be called fixed.
- A board frozen with the orange LED not pulsing: double-tap RESET (orange pulses), or unplug USB for 10 s, then
  `./ci upload_sketch`. A plain RESET often does not recover it.
- A PC with Ethernet and Wi-Fi on one LAN announces <hostname>.local with both IPs (the Pi HMI flips): elevated
  `tools/windows/mdns-prefer-ethernet.ps1 -Install` blocks mDNS/LLMNR on Wi-Fi only while Ethernet shares the LAN.
- The DLL is UTF-16 inside: grep the installed DLL with `s.encode('utf-16-le')`, not plain `grep`.
- Commands for the user run in **PowerShell**: `$env:KSPDIR = "C:/Users/alanl/wk/wk-rea/Kerbal Space Program"`
  then `.\ci.cmd <target>`. Never bash `VAR=x ./ci`, never placeholders like `KSPDIR=...`.
- Agent branches live in `.claude/worktrees/<name>`: the user builds, deploys (`deploy`, `deploy_hmi`) and tests a
  branch from that folder. `./ci deploy_all` from the main checkout deploys `main`, not the branch.
- Cowork/VM shell (`device_bash`): the main checkout shows ~76 modified files that are only CRLF noise; never
  `git add -A`/`commit -a` there, commit explicit paths from a worktree. Git needs deletion permission once per
  session (`device_request_delete_permission`). No mono/cmake by default, no `ssh ksphmi`, no KSP: Windows builds,
  Pi deploys and game sessions are always the user's.
- `./ci verify` `log:` checks read the last saved KSP.log: after a deploy they stay FAIL (old plugin version, old
  link windows) until a new game session; judge only `installed == built` and `ship report: installed` then.
  A session without flight has no board traffic, so passing board `log:` checks then prove nothing.
- Game sessions: kRPC restarts its server on every scene change, so the Pi logs "kRPC session ended" and reconnects
  ~15 s later; each kRPC client closes two connections (RPC and stream). Read the live ship report with the
  venv's `krpc` client (`conn.ksphmi.ship_report()`, `127.0.0.1`) instead of asking the user for numbers.
  Loading a VAB craft from the SPH's load dialog really moves the player to the VAB (KSP behaviour).
  ModuleManager's cache replays the previous run's patch log (old timestamps, old DLL versions): trust the
  `KSPSerialIO v...` lines near the top of KSP.log.
- Control packets use a latest-value buffer, but STAGE/SAS/RCS presses are events: capture their edges and
  receipt times on the serial reader before replacing that buffer. Decode/apply game controls only on Unity's
  thread; a latch in the main-thread decoder cannot recover packets already overwritten by the reader.
- Editor mode navigation must use stock SelectPanel callbacks and wait for onEditorScreenChange; do not
  publish a speculative mode or invoke UI on the reader thread. Queue successive presses while the panel is
  switching, bound them by receipt age, and clear all transport controls/buttons when entering another scene.
- Before removing worktrees, preserve useful ignored evidence (build/perf, renderer captures and simulator
  smoke records) under build/worktree-archive and verify the copies. Clean git status does not include these
  files. Check patch equivalence as well as ancestry before deleting a branch containing cherry-picked commits;
  retain a local bundle if redundant commit hashes would otherwise be discarded.
- verify checks that repository SKILL.md files match between .claude/skills and .agents/skills, including
  documentation-only CI. Resolve mirrored skill conflicts once in the canonical file and copy the result.

## Lessons of the 2026-12-31 review

- A destroyed Unity object equals `null` but is not a null reference: to notice "the vessel changed" (or was destroyed) use
  `ReferenceEquals`, never `==`, or the event hooks of the old vessel stay attached.
- A protobuf filter must read tags the way the real parser does: reject tags above 32 bits and field 0, mask positions to
  uint32 and refuse repeated fields that must be unique. Otherwise the filter approves one message and the game runs another.
- An append-only journal is written unbuffered (`open(..., "ab", buffering=0)`): after a failed write (disk full), a buffered
  file still holds the bytes and writes them later, in the middle of another record.
- A merge or a release names a commit, not a branch: pass the consented sha to `tools/merge_agent.py`.
- Sanitizer run of the HMI: configure in `build/hmi-asan` (inside the repo's `build/`, or the tests do not find the fonts) with
  `-fsanitize=address,undefined`, then `ctest -j3` there. `render` alone takes several minutes.
