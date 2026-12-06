---
name: kspsim-testing
description: Testing the Arduino panel and the Raspberry Pi HMI without KSP using tools/kspsim (./ci sim), and extending the simulator. Use before asking the user for a game session, when a board or HMI change needs checking, or when changing tools/kspsim.
---

## When

Prefer the simulator to a KSP session for everything it can show: the board link (handshake, VesselData,
ControlPackets, LEDs, buttons), every HMI screen and state, reconnection. Ask for the game only for what it
cannot show (real mods, real flight dynamics, plugin behaviour inside KSP). It cannot run while KSP runs: both
want COM5 and port 50000 (it checks).

## Run and drive it

- `./ci sim` (window) / `--headless --seconds N` / `--no-board` / `--no-krpc` / `--port COM5` /
  `--no-board-throttle`. `./ci test_sim` (part of `./ci verify` as `check_sim`).
- The Pi needs no change: it already points at this PC's port 50000.
- To read what it is serving, connect a second krpc client to `127.0.0.1:50000` (`krpc.connect(name="diag")`):
  this is how "the vertical speed keeps growing" was shown to be orbital motion (Ap/Pe constant = no thrust).
- Values are physics unless **Manual mode** is ticked (then frozen and sent as typed, inf/nan allowed for edge
  cases, never inf on the serial wire). "Set the current vessel" moves the same vessel onto a typed orbit.

## Facts learned (2026-11-14)

- The simulator logs to `build/kspsim.log` (rotated 3 x 2 MB) as well as the console: read it instead of asking
  the user what the window shows. A status line (board state, detail, counters, DebugPacket, kRPC clients) is
  written on every state change and every 30 s; a failed handshake logs the bytes received per attempt, and
  "port completely silent" means the USB bridge delivers nothing (see kspcontroller-workflow, bridge stall).

- The user expects the values to be controllable from the test app ("para eso es"): every value reported must be
  settable from the window. `Simulator.reported()` is the single source for both links; add new values to
  `physics.REPORTED_FIELDS` and `Vessel.report()` and the manual panel picks them up.
- The board's throttle axis read a steady ~19 % with nothing wired to A0: the engine kept burning. The plugin
  ignores it (`ThrottleEnable=0`); the firmware now has `THROTTLEPIN -1`. The window can also ignore the board's
  throttle. Do not mirror a board value into a window control and then re-apply it (the slider kept 18 %).
- On the pad Ap ≈ 0 m and Pe ≈ -598 km is correct (KSP shows the same); the HMI must not show `-0 m`.
- The krpc 0.7 client calls `KRPC.GetServices` at connect and uses its pre-generated stubs: the stand-in only has
  to declare the SpaceCenter classes and the VesselSituation enum, and answer the procedures the HMI calls (names
  and return types: `krpc/services/spacecenter.py` in the venv). An unknown call returns an error naming it.
- `KrpcTest` drives the stand-in with the stock krpc 0.7 Python client over the procedures the C++ HMI
  reads (`hmi-cpp/src/telemetry.cpp`) and the UDP 50002 context for every view in `hmi-cpp/src/scenes.cpp`.
  The C++ client itself runs against kspsim only in `./ci test_hmi --sim` (Linux/WSL): when the HMI starts
  calling a new procedure, add it to the stand-in and to `KrpcTest`.
- Test GUI code without seeing it: build `App(sim, board, None)`, schedule `root.after(...)` actions and
  `root.destroy`, collect `report_callback_exception`, print the StringVars.
- Heredocs with quotes break in the Bash tool: write edit scripts with Write and run them with the venv python.

- Attitude (2026-11-14): the vessel has a 3D attitude (`Vessel.forward/top`, inertial, north = -z because the
  planar orbit's normal r x v is south as in `TransformDirection`). It follows the launch guidance until
  *steered* (SAS on or stick > 5 % since the scenario loaded), then SAS slews (`Vessel.sas_target`, modes
  `Simulator.sas_mode` 1-10) or the stick rotates it, and the engine thrusts along the nose (in-plane part).
  `physics.attitude_axes/attitude_angles` match `attitude_rotation` exactly (checked numerically: q maps the
  vessel's (0,1,0) to forward). Drive it in tests with `Simulator.step_vessel(dt)` (sets the SAS direction
  and logs "SAS on, mode X" / "SAS X: on target"); a headless check:
  `sim.set_game(sas=True); sim.sas_mode = 4` then read `build/kspsim.log`.
- `sed -i` in Git Bash rewrites a CRLF file as LF even when nothing matches: edit with the Python helper.

## Agents

- Parallel agents on kspsim get a worktree. The Agent tool's `isolation: worktree` refused once (it reused a
  stale locked worktree based on an old commit, path case `c:` vs `C:`): create one by hand,
  `git worktree add -b NAME .claude/worktrees/NAME main`, and give the agent absolute paths there; merge with
  `tools/merge_agent.py NAME`.
- A log-monitor agent waits for KSP with a background shell loop and streams KSP.log with the Monitor tool;
  it must not be started for a session whose prerequisites are missing (see the raspberry-pi-hmi skill).
- Maneuver nodes: window tab "Maneuver node", `./ci sim --node DV,SECONDS`, or `Simulator.set_node(prograde,
  seconds, normal, radial)` (fixed UT, counts down; None deletes); `node_preview()` gives the window's Ap/Pe line. `Node.orbit` is served as a separate
  object (id uid*10000+6000, outside the uid*10 slots, all taken); `physics.propagate` is universal-variable
  Kepler, so hyperbolic post-burn orbits work. For an HMI frame against the sim from WSL, run kspsim with
  the Windows venv on PYTHONPATH (see raspberry-pi-hmi) and `ksphmi --address 127.0.0.1 --screenshot`.

- KSPHMI service (2026-11-15): `Simulator.ship` / `set_ship` / `--ship` / the window's *VAB ship* box pick a sample
  from `ships.py` (`kerbal_x`, `pending`, `heavy`, `""` = no service, as without KSPSerialIO.Hmi.dll); each change
  is a new revision. The stand-in serves it only in `vab`/`sph` (else kRPC's "not available in game scene").
  A third-party service has no generated Python stubs: `services_message` must declare its procedures with
  `return_type` (UINT32, STRING) or the krpc client cannot decode the results. `--scene` starts in any scene.
- In a Linux VM (2026-11-15) `test_krpc_client_end_to_end` failed at "closed ports refuse connections" before any
  change (sandbox socket behaviour); every other test passed. Do not chase it there; run it on Windows (./ci test_sim).

- Editor mode/group selectors and --editor-mode drive the same cached ship report as the real plugin.
  In vab/sph the board link sends neutral VesselData; SAS/RCS change screens, never simulated flight flags
  or axes. Entering a scene/reconnecting reseeds the input bits. The shared editor fixture tests all fields.

- kspsim started inside WSL (NAT networking) is unreachable from the Pi/Mac: the Pi times out on the PC's address
  while the window says "no client yet" (2026-12-04). `./ci sim` warns; for the Pi run `.\ci.cmd sim` with Windows Python
  (KSP closed) or the simulator service on the Pi. Check with `netstat.exe -ano | grep :50000` (Windows listener).
- Check simulator provenance before diagnosing the board. Root ci.cmd sim runs main, not a feature
  worktree. For a branch-only test give the complete PowerShell launcher path. A VAB log saying no
  telemetry sent means the old simulator idles the board, so button silence alone is not a hardware fault.

- The krpc 0.7 Python client builds stubs for KSPHMIFlight from kspsim's services message: call the plugin
  procedures as `conn.ksphmi_flight.mech_jeb_report()` (CamelCase to snake_case); `Client._invoke` here takes no
  parameter names. kspsim's simulated MechJeb is `Simulator.mechjeb` (tools/kspsim/mechjeb.py, starts at the fixture).
- `KSPHMIFlight.VesselWire` / `VesselWireState` (2026-12-04) serve the stock Kerbal X fixture
  (hmi-cpp/tests/data/vessel_wire_kerbal_x_*v1.txt, the HMI's --demo vessel) byte for byte; `VesselShape` /
  `VesselState` keep the old side-view fixture for HMIs before the wireframe.
- `KSPHMIFlight.MapView` / `MapCamera` (2026-12-04) serve the MAP VIEW fixture (hmi-cpp/tests/data/map_view_v1.txt)
  byte for byte and its camera line (`map_camera_report()`); the fixture's UT stays fixed, the HMI propagates from
  the time it first received it (call as `conn.ksphmi_flight.map_view()`).
- End-to-end HMI check without the game: start `KrpcServer(sim, "127.0.0.1", 0, 0, context_port=0)` in a Python
  script, write a temp config (`[krpc]` address/ports, `discovery = false`) and run `build/hmi-cpp/ksphmi --config
  F --flight-scene mechjeb --screenshot X.png --seconds 4`; the HMI log lines prove the procedures were called.
- KSP 2 Redux orbit report (KSP2ORB1 v1): `tools/kspsim/redux.py` encodes/decodes the body with the C# "R" number
  rules (.NET writes an exponent from 1E+15, Python repr only from 1e+16) and `--redux-orbit` answers only KSP2ORB1
  on UDP 50003 (no KSP2HMI snapshot, so the HMI keeps using kRPC). The C++ ReduxSource can be driven end to end on
  loopback with `KSPHMI_REDUX_PORT` (tests/test_redux.cpp fake plugin). On macOS `tools/verify.py` runs the sim tests
  with system python3, which has no krpc: "sim: tests" FAILs there; run `build/venv/bin/python -m unittest
  kspsim.test_kspsim` from tools/ instead.
- Pixel A/B of two HMI builds (2026-11-19): `./ci sim --headless --no-board --address 127.0.0.1 --warp 0 --scene S --skin K` freezes physics (dt = 0), so off-screen `ksphmi --config F --size WxH --screenshot` frames of flight, editor and facility scenes are byte-identical run to run (config: `[krpc]` 127.0.0.1, `discovery = false`). The waiting screen's link-search dot animates: ~390 px differ even for one binary against itself, so compare a same-binary pair before calling it a regression.
- Linux socket shutdown (2026-11-21): close() does not wake a thread blocked in accept() or recvfrom(); the port stays LISTENING/bound, so "closed" kept accepting clients and an immediate restart hit EADDRINUSE on the UDP context port. `KrpcServer.stop()` shuts listeners down (`SHUT_RDWR`) before close and joins the context thread; Windows/macOS passed without it. Any new kspsim server socket needs the same.
- VESSEL 3D model (2026-12-04): `KSPHMIFlight.VesselModel` / `VesselModelMesh(key)` / `VesselModelTexture(key)` serve
  the synthetic Kerbal X bundle (`tools/kspsim/vesselmodel.py`, kspsim's copy of the format; `""` for an unknown key).
  End to end: `python -m kspsim --no-board --headless --rpc-port P --stream-port P+1` then `KSPHMI_MODEL_CACHE=DIR
  ksphmi --config F --flight-scene vessel --vessel-3d on --screenshot X --seconds 6` twice: the log says `vessel 3D
  model: ... 442525 bytes fetched` the first time and `0 bytes` (disk cache) the second.
- 2026-12-04: the HMI's `Resources_get_Names` (a87412f) crashed kspsim's RPC thread (KeyError on args[1]), so every
  HMI session against the simulator ended after ~3 s ("connection closed by the server"); kspsim now answers it.
  A repeating "kRPC session ended" against kspsim: read the Traceback in kspsim's log first.
- Browser HMI (2026-12-04): `./ci test_hmi_web` drives kspsim (KrpcServer on ephemeral ports) through
  `hmi-cpp/web/ksphmi_web.py --no-tls` with the wasm HMI in Node; the service maps the HMI's fixed context port 50002
  to `--context-port`. Set `KSPSIM_PYTHON` to a python with krpc (a worktree has no build/venv of its own).
- KSPHMIBodies (2026-12-04, docs/simulator.rst "Body looks from the HMI's own art"): bodies.py unwraps
  hmi-cpp/assets/bodies/*.bmp (our art; never game textures) into 512 x 256 looks, 1024 x 512 detail PNGs, normals and
  a relief, ~10 s of Python on a background thread at the first call, cached in ~/.cache/kspsim/bodies-<crc>.json
  (`KSPSIM_BODIES_CACHE=` (empty) disables the cache). Tests: `Bodies().wait(120)` before asserting. Look at the maps:
  write `_STORE.details["Kerbin"][2]` to a PNG in the scratchpad. A CPU-heavy thread in the test process slows the
  kRPC tests (seen once: `unknown client identifier`), so keep such work cached or out of the RPC path.
- Standard library only (2026-12-04): kspsim's kRPC codec is `tools/kspsim/krpcproto.py` (KRPC.proto, proto3), not
  krpc's `KRPC_pb2`; any python3 >= 3.9 runs it (the Pi has no krpc/protobuf). krpc stays a test dependency
  (`KrpcProtoTest` compares bytes with `KRPC_pb2`; `WebControlTest` runs kspsim with `python -S` to prove it).
- Coverage audit: run the native `ksphmi` against each scenario and read `KrpcServer.stats` ("Service.Procedure" ->
  calls, errors, last error; the control page's "What kspsim served"). An error row is a gap. Native ksphmi from WSL
  needs `LD_LIBRARY_PATH=build/hmi-cpp-deps/root/usr/lib/x86_64-linux-gnu(:.../pulseaudio)` and its context port is
  fixed at 50002 (start the server with `context_port=50002` or facility screens never appear).
- Facility command `launch` (2026-12-05): `Simulator.editor_dialog` (busy dialog), the `empty` sample ship
  (refused empty_craft) and `confirm` mirror the plugin's `HmiSceneCommand.LaunchCheck`; a launch loads `pad` and
  switches to flight. Plugin and kspsim share `tools/plugin-shipreport-tests/launch_command_v1.txt` (hmi-cpp's
  facility_command_v1.txt stays untouched by plugin-only work); add a reply there first, then both sides.
- Scenarios (`tools/kspsim/scenarios.py`, `--scenario`, window box, web page): `scenarios.apply(sim, name)` resets the
  world then sets it up; new ones via `scenarios.register(...)` (`docking`, `cameras` reserved in `HOOKS` for their
  agents). World state lives on `Simulator` (vessel_type, crew, target_body, descent_report (text or callable),
  map_fixture, remote, paused, rails_warp, fleet, career); `sim.after(s, label, fn)` schedules events (contracts).
- KSPHMIBodies is synthetic (`bodies.py`): Look hashes are FNV-1a of the RGB, detail hashes FNV-1a of the PNG (the
  HMI checks them). Descent tiles must carry the report's `terrain=` signature or the HMI drops them
  (`scenarios.descent_text` writes 51a51a51, `terrain.SIGNATURE`).
- Web control page: `--web-port P` (`webcontrol.py`, `/api/state`, `POST /api/action` same-origin JSON). On the Pi:
  `./ci deploy_sim_web [--install]` -> `kspsim-web.service` (8090, kRPC 50010/50011, context 50012), browser HMI via
  `https://<pi>:8443/?game=sim` (ksphmi_web.py `/ws/sim/`, no PIN for the simulator). Test the deploy locally with a
  fake home: `script -qec "HOME=DIR HMI_HOST=local ./ci deploy_sim_web" /dev/null` (the target needs a tty).
- Skin buttons of the control page (2026-12-06): all eight skins and `config` go through the `skin` action (context
  field `skin=<name>`), never the numpad remote's skin key, and the one sent is lit. A remote skin key (`remote`,
  key `skin`, value 1-5: API only) holds on the HMI until the context value CHANGES, so re-sending the same context
  skin after it does nothing: send another value first (or `""`) when a test mixes both paths.
- Pi screen switch (2026-12-04): `--pi-source-file F` gives the control page a "Pi screen: GAME / SIMULATOR" pair of
  buttons (`pi_screen` action writes `source = "game"|"sim"` atomically into F; `/api/state` `pi_screen` reads back
  F and ksphmi's `source.applied`). kspsim-web.service passes `~/dev/run/ksphmi/source.toml`. Tested by
  `PiScreenSwitchTest` (HTTP, writes source.applied as ksphmi would); the HMI side by test_core's `switch_source_*`.
