# Dual-display UX review, 2026-12-05 (touch + main, both portrait)

Reviews: main at b20f1e0 ("Merge agent/dual-p3"), the two-display setup described in `docs/hmi.rst` "Two displays".
Status: **proposal, not approved.** Nothing in here is decided until the owner approves it.

**Setup reviewed** (user decisions 2026-12-05). One `ksphmi` drives two portrait monitors:

- **TOUCH**: 15.6in, 1080x1920 canvas (HDMI-A-1). This is the only input device on the Pi while playing. In flight
  it shows COCKPIT or MECHJEB (portrait layouts, 1080x1760) plus the 160 px control strip
  (`<` / scene name + picker / `>` for the main screen, then COCKPIT / MECHJEB tabs).
- **MAIN**: 16in BOE 3:2, 1680x2520 canvas (HDMI-A-2), no touch. It has 8 flight scenes: INSTRUMENTS, CAMERAS,
  ORBIT, DOCKING, VESSEL, CONTRACTS, MAP VIEW, GLANCE (`scenes_except(touch)`, log `scenes 8`). It also shows the
  facility, editor and waiting screens.
- Already decided by the user, and not re-opened here:
  - The flight strip shows only in flight.
  - At the Space Center the touch screen shows facility buttons (VAB, SPH, LAUNCHPAD, RUNWAY, TRACKING STATION,
    MISSION CONTROL, ASTRONAUT COMPLEX, R&D, ADMINISTRATION) and the big screen keeps the facility screen.
  - In the VAB / SPH the touch screen shows the editor page controls and SPACE CENTER.

**Work in progress elsewhere (checked 15:25 on 2026-12-05).** No commits yet on either branch.

- **portrait-a** (agent/portrait-a, uncommitted diff): adds `Canvas::main_portrait` and `MAIN_PORTRAIT_WIDTH_U = 106`.
  It gives INSTRUMENTS and GLANCE a portrait layout on the main screen. The other six main scenes stay letterboxed.
- **ksc-touch** (agent/ksc-touch, nothing in the tree yet). Its scope from the brief: the touch screen's
  out-of-flight controls, the KSC facility buttons, and the editor page controls + SPACE CENTER.

"Covered by" below names the branch whose stated scope removes the problem. "partly" means only part of it.

## Method and evidence

- **Renders**: `build/hmi-cpp/ksphmi --dual --no-audio --screenshot X.png`, built in this worktree, with an
  empty `XDG_CACHE_HOME` and no game art. Script:
  `/tmp/claude-1000/-home-alanlrde-dev/a0fbe88a-67b1-4e49-9ab5-757937052c10/scratchpad/rev/shot.sh`;
  frames are in `.../scratchpad/rev/out/` (scratch, not committed). States rendered:
  - `--demo` with `--flight-scene` cockpit, mechjeb, cameras, orbit, docking, vessel, contracts, map and glance
    (ksp1 skin, plus apollo for INSTRUMENTS and MECHJEB maneuver).
  - `--demo-cameras 0`, `--demo-eva`, `--demo-descent`, `--demo-tracking`.
  - No server (LINK SEARCH).
  - kspsim (`python3 -m kspsim --no-board --headless`) with these scenes: space_center, vab, sph,
    mission_control, astronaut_complex, administration and closed.
  - kspsim scenarios pad, descent and contracts. The contracts scenario captured the popup on both screens.
  - The Pi source switch on SIMULATOR (`KSPHMI_SOURCE_FILE`, kspsim on 50010-50012).
- **Real Pi frames**: `build/hmi-logs/smoke-20261205-151306/ksphmi-shot{,-touch}.png` (flight, Elios light,
  splashed down) and `scratchpad/cam-ref/ksc-touch.png` (Space Center).
- **Code read**: `main.cpp` (`set_scene`, `show_scene`, `pointer_down`, `strip_action`, portrait switch),
  `dualscreen.cpp`, `controlstrip.cpp`, `display.cpp` (`draw_skin`, `bare_flight`, `stale_tags`, `source_badge`),
  `contractpopup.cpp`, `cautions.hpp`, `cockpitinput.cpp`, `splash.cpp`.
- **Not verified**: real fingers on the mounted panel, and Pi frame time. KSP 2 Redux was checked from
  `docs/hmi.rst` only.

## Findings

Priority: **P1** must be fixed before the dual setup is released. **P2** should follow soon. **P3** is polish or
documentation.

### D-001 Main-screen scene controls have no touch equivalent

**Status: implemented** (agent/dual-p1, 2026-12-05): MAIN SCREEN sheet from the strip's scene name (CONTROLS / SCENES / CLOSE), shared hit handlers in `main.cpp`, MAP arrow pad instead of the drag pad (no pinch on the sheet), closes after 10 s idle. `touchsheet.hpp`; docs/hmi.rst "Touch sheet and status bar".


- **Scene / state**: in flight; main screen on MAP VIEW, ORBIT, VESSEL, CAMERAS, CONTRACTS, or INSTRUMENTS (its
  VESSEL panel).
- **Screen**: MAIN.
- **Problem**: every control that `pointer_down` routes on these scenes is drawn on a screen that cannot be
  touched:
  - MAP CAMERA: FOLLOW GAME / FREE / FOCUS / RESET VIEW / ZOOM IN / ZOOM OUT, and the drag that turns the camera.
  - ORBIT DATA: SIDE VIEW / SYSTEM.
  - VESSEL VIEW: 3D / REAL / WIRE / FUEL / HEAT / STATE. The INSTRUMENTS VESSEL panel has the same mode buttons.
  - VESSEL CAMERAS: PREV / NEXT and the camera list, and "a touch on the picture is NEXT".
  - CONTRACTS: NEXT PAGE.

  The only other paths are keyboard keys (Ctrl+0/6/7/8/9) and the PC numpad. The Pi has no keyboard
  (memory note: "no keyboard on the Pi").
- **Why it matters**: with only the touch screen, the MAP VIEW free camera, the second and third CAMERAS feeds, the
  DESCENT/ORBIT system zoom and the VESSEL FUEL/HEAT/STATE views cannot be reached. These are whole features.
  CONTRACTS still pages by itself every 12 s, so that part is minor.
- **Proposed fix**: a **MAIN SCREEN sheet** on the touch screen.
  - Opening it: tapping the scene name in the strip opens the sheet (today that opens the picker).
  - Layout: the picker's list of 8 rows stays at the bottom, just above the strip. Above the list goes a block of
    controls for the scene the main screen is showing, every button at least 90 px.
  - MAP VIEW: FOLLOW/FREE, FOCUS, RESET, ZOOM -/+, and a drag pad of about 600x500 px that sends `map_control.drag`.
    A two-finger pinch on the pad zooms.
  - ORBIT: SIDE VIEW, SYSTEM.
  - VESSEL and INSTRUMENTS: the five modes plus 3D.
  - CAMERAS: PREV, NEXT, and one row per camera (n/N name).
  - CONTRACTS: NEXT PAGE.
  - DOCKING and GLANCE: no block.
  - The sheet closes on a tap outside it, or after 15 s untouched. MAP drag input keeps `map_input_at` fresh.

  The sheet costs no permanent space on the cockpit. The fix reuses the existing `MapHit` / `OrbitHit` /
  `VesselHit` / `CamerasHit` / `ContractsHit` actions: the same code paths, with a new caller.
- **Priority**: P1.
- **Covered by**: none.

### D-002 The touch screen has no caution or link-state lamp

**Status: implemented** (agent/dual-p1, 2026-12-05): 60 px touch status bar: link lamp (LIVE / STALE n s / SIMULATOR), the header's caution in long words, vessel and situation. `touchstatus.hpp`.


- **Scene / state**: every flight state, on the touch screen.
- **Screen**: TOUCH.
- **Problem**: `bare_flight()` removes the whole skin header on the touch screen. The header was the only place for
  the single flight caution (NO LINK > NO DATA > PE SURF > PE ATMO > LOW PWR > LOW FUEL > ESCAPE, owner rule
  2026-12-05) and for LIVE / STALE.
  - The simulator ascent render shows the problem: the main screen reads a red **PE SURFACE** while the touch
    screen shows nothing.
  - The touch screen does keep the per-panel STALE tags.
  - A total link loss leaves flight, so the touch screen switches to LINK SEARCH. That case is covered.
- **Why it matters**: while pressing STAGE, chutes, throttle or warp, the pilot's eyes are on the touch screen.
  The approved rule is that the caution is always visible, and the dual setup breaks that rule for the input
  screen. LOW PWR or PE SURF during a warp press is exactly when the pilot needs it.
- **Proposed fix**: a **touch status bar**, about 5u (60 px) at the top of the portrait canvas. The cockpit and
  MechJeb layouts shrink by 60 px; their stretch rows absorb it. Contents, left to right:
  - the link lamp: LIVE (green), STALE n s (amber), or SIMULATOR (amber badge, moved here from the panel title);
  - the top caution in the skin's lamp colours, with "+N";
  - the vessel name and situation.

  The bar is not a header: it has no ribbon and no scene name. D-008 adds a small amount of telemetry to the same
  bar.
- **Priority**: P1.
- **Covered by**: none.

### D-003 The contract popup on the touch screen covers cockpit controls and swallows taps

**Status: implemented** (agent/dual-p1, 2026-12-05): the touch screen never queues or draws contract popups; the main screen keeps them, and the status bar repeats the current one as a line whose tap dismisses it.


- **Scene / state**: in flight, after a contract completes, fails or a requirement is met, with the throttle at 0
  and no node within 60 s. Captured with kspsim `--scenario contracts`.
- **Screen**: TOUCH (also MAIN).
- **Problem**:
  - Every Display queues the popup, so it shows on both screens.
  - On the portrait touch canvas, `contract_popup_rect` takes `flight_layout(c).vessel`. That is a landscape
    rectangle, and here it lands over ATTITUDE CONTROL's right column: the REACTION WHEELS switch and SAS N- /
    ANTI / NODE (render `popup-touch.png`).
  - `pointer_down` checks `popup_hit` first. A press meant for SAS NODE therefore dismisses the popup and sends
    no command.
  - The popup is held only while the throttle is open, so it appears exactly during coasts, when SAS modes are
    being set.
- **Why it matters**: a control press is silently lost on the only input device, and a control is hidden for up
  to 10 s.
- **Proposed fix**:
  - Do not draw contract popups on the touch screen's flight canvases. The main screen keeps them: they expire by
    themselves, and its popup already docks over the least critical panel (R-013).
  - On the touch screen, show at most a one-line notice in the D-002 status bar ("CONTRACT COMPLETED · Rescue
    Jebdorf..."). Tapping the notice dismisses both copies.
  - Never let a popup take a press meant for a control.
- **Priority**: P1.
- **Covered by**: none.

### D-004 The flight strip is shown outside flight

- **Scene / state**: LINK SEARCH, NOT IN FLIGHT, every facility, the VAB / SPH, and the Tracking Station.
- **Screen**: TOUCH.
- **Problem**: the strip (`< INSTRUMENTS v >`, COCKPIT, MECHJEB) is painted in every state (Pi frame
  `ksc-touch.png`, renders `sim-*`, `nolink`).
  - At the KSC, a press on `>` changes the main screen's flight scene variable with no visible effect.
  - COCKPIT / MECHJEB look lit or pressable when they do nothing.
- **Why it matters**: dead controls on the only input device teach the pilot that the strip is unreliable.
- **Proposed fix**: as already decided by the user: the strip only in flight, and the per-building touch content
  of D-005 / D-006.
- **Priority**: P1.
- **Covered by**: ksc-touch.

### D-005 Non-flight screens on the touch screen are a tiny unreadable copy of the main screen

- **Scene / state**: LINK SEARCH / waiting, NOT IN FLIGHT, and every facility screen.
- **Screen**: TOUCH.
- **Problem**: outside flight the touch screen draws the main screen's landscape scene letterboxed at 1080x608.
  That is 32 % of the panel, with 1u = 6 px, so the 2.2u data floor is a cap of about 1 mm (Pi `ksc-touch.png`,
  render `nolink-touch.png`). It repeats exactly what the main screen already shows at 2.7 times the size.
- **Why it matters**: the screen the pilot looks at says nothing readable, and it duplicates the main screen.
- **Proposed fix**:
  - KSC: the decided facility buttons, a 3x3 grid of at least 300x250 px each, with the current building lit.
  - Each other facility and the Tracking Station: that grid plus a large SPACE CENTER button.
  - Waiting / LINK SEARCH: one large status block (SEARCHING / LINK LOST / NOT IN FLIGHT), the game PC address,
    and the source (GAME or SIMULATOR, see D-019). Nothing else.

  The main screen keeps the full facility / link screen.
- **Priority**: P1.
- **Covered by**: ksc-touch (facility parts). The waiting / LINK SEARCH content is in scope only if ksc-touch
  treats it as an out-of-flight screen. Please confirm.

### D-006 Editor screens: page control and an SPH without a ship report

- **Scene / state**: VAB (BUILD / ACTIONS / CREW & CARGO), and the SPH.
- **Screen**: TOUCH and MAIN.
- **Problem**:
  - **VAB**: the main screen draws BUILD / ACTIONS / CREW & CARGO as a tab row that looks pressable, but it is
    not routed at all (no hit test). Today the pages follow KSP's editor mode or the board's SAS / RCS.
  - **SPH**: kspsim's SPH shows the generic facility checklist ("Balance, Flight controls, Runway readiness"), with
    no ship report. SPH ship reports are roadmap phase 3. Page controls on the touch screen would have nothing
    to page there.
- **Why it matters**: the touch screen must not offer page buttons that do nothing in the SPH. The touch and main
  screens must use the same three page names.
- **Proposed fix**:
  - VAB touch: three page buttons with the main screen's labels and lit state, `<` / `>` (the SAS / RCS
    equivalent), and SPACE CENTER.
  - SPH touch: SPACE CENTER, plus LAUNCH TO RUNWAY if the plugin supports it. No page buttons until the SPH
    report exists.
  - Main: draw the page row as an indicator, not as buttons (see D-007).
- **Priority**: P2.
- **Covered by**: ksc-touch (touch side). The SPH rule and the main indicator are not covered.

### D-007 The main screen still draws controls and key hints that cannot be used

**Status: done** (agent/main-indicators, 2026-12-05): on the main screen of two displays (`Canvas::main_of_two`) no
scene indicator and no ribbon (user, 2026-12-05: no passive scene title either, the touch strip names the scene); the
NavBall rows, VESSEL modes and every scene's buttons are status lamps (active one lit, the others dim, no button
bevel), no key caps or MAP VIEW hints, and their clicks do not act. KSP's VAB page row is an indicator too. One screen
is unchanged. docs/hmi.rst "Two displays".

- **Scene / state**: every main flight scene, and the VAB.
- **Screen**: MAIN.
- **Problem**: these elements look interactive on a screen with no touch and no keyboard (Pi and demo renders):
  - INSTRUMENTS: the `INSTRUMENTS 1/8` arrows, and the NavBall's SAS / RCS / ORBIT / SURFACE / TARGET and SAS-mode
    buttons. They are R-010 controls that duplicate COCKPIT's ATTITUDE CONTROL.
  - The scene ribbon on every other scene, with "< CTRL -" / "CTRL + >".
  - Key caps: Ctrl+0, Ctrl+6, Ctrl+7, Ctrl+8, Ctrl+9.
  - The VESSEL / MAP / CAMERAS / ORBIT buttons covered by D-001.
  - The VAB page tabs (D-006).
  - The touch portrait layouts already dropped their key caps. The main screen did not.
- **Why it matters**:
  - Controls that look pressable but cannot be used add clutter.
  - The ribbon costs about 4u of height and repeats the strip's scene name.
  - The SAS row on the NavBall reads as "press here" when the real control is on the other screen.
- **Proposed fix**: on a main screen of two displays (`!touch_panel && scene_mask != all`):
  - draw no ribbon, no arrows and no key caps;
  - draw one passive scene title, "ORBIT 3/8", in the indicator's place;
  - turn the INSTRUMENTS SAS / speed-mode buttons into lamps (state only, the same height);
  - turn the scene buttons of D-001 into state lamps that show the current mode, for example "FREE · FOCUS Mun";
  - draw the VAB page row as a lit indicator.
- **Priority**: P2.
- **Covered by**: portrait-a, partly. The INSTRUMENTS / GLANCE portrait layouts may drop these there. The other
  six scenes and the VAB are not covered.

### D-008 The pilot's minimum telemetry is missing on the touch screen

- **Scene / state**: in flight, touch on COCKPIT or MECHJEB: ascent, maneuver planned, descent, warp.
- **Screen**: TOUCH.
- **Problem**:
  - COCKPIT shows SPEED, the throttle bar + %, the warp factor, and the next stage number with its parts.
  - It shows no altitude, vertical speed, Ap / Pe, stage ΔV, or time to the next event or node.
  - MECHJEB shows only what its page shows (ASCENT: Ap / Pe / altitude / vertical; NODE: time to node).
  - Pressing `>>` warp toward a node, CUT at the right Ap, or DEPLOY chutes at the right altitude all mean
    looking at the other screen. That is about 25-30 cm away on a portrait mount, so the eyes have to travel
    for every press.
- **Why it matters**: the controls that need timing (warp, throttle, chutes, stage) are on the touch screen, but
  the numbers they depend on are not.
- **Proposed fix**: put a compact readout row in the D-002 status bar, or as a second line under it (about 4u,
  CRITICAL tier values).
  - Content: ALT (radar below 5 km), V/S, AP, PE, STAGE ΔV, and NEXT EVENT T-.
  - The content follows the state:
    - prelaunch: AP, PE and STAGE ΔV are replaced by TWR and ΔV;
    - descent: ALT becomes RADAR, then IMPACT T- and BURN T-;
    - EVA: ALT, V/S and EVA PROP only.
  - It reuses GLANCE's data (`paint_glance_scene` inputs), not a new data path.
- **Priority**: P2.
- **Covered by**: none.

### D-009 EVA: the touch COCKPIT shows a whole vessel panel

- **Scene / state**: a kerbal on EVA (`--demo-eva`).
- **Screen**: TOUCH.
- **Problem**: the main screen follows the EVA rule: what a kerbal cannot have is not drawn (no staging, no SAS
  row, KERBAL card). The touch screen still draws:
  - STAGING & ABORT (an empty NEXT box);
  - RECOVERY with "PARACHUTES: NO DATA";
  - SYSTEMS with every switch empty;
  - ACTION GROUPS 1-10;
  - THROTTLE / FULL / CUT;
  - TIME WARP with an empty factor box.
- **Why it matters**: the touch panel is full of controls that do nothing for a kerbal, which goes against the
  owner's EVA rule.
- **Proposed fix**: an EVA portrait variant of COCKPIT.
  - Keep: ATTITUDE CONTROL (only the modes that apply), LIGHTS (the helmet lamp, `Command` lights),
    TIME WARP / QUICK SAVE / LOAD, and the KERBAL card (name, trait, level, EVA propellant).
  - Hide: STAGING, RECOVERY, SYSTEMS other than lights, ACTION GROUPS, and THROTTLE.
  - Add EVA actions (board, jetpack, plant flag) only if the plugin or kRPC can send them. Otherwise no
    placeholders.
- **Priority**: P2.
- **Covered by**: none.

### D-010 The main screen is letterboxed in six of its eight scenes, and on facility screens

- **Scene / state**: CAMERAS, ORBIT (DESCENT too), DOCKING, VESSEL, CONTRACTS, MAP VIEW; facility, editor and
  waiting screens.
- **Screen**: MAIN.
- **Problem**: the landscape layout is fitted at 1680x1120. That leaves 1400 px of black on the 2520 px panel:
  56 % unused (Pi `ksphmi-shot.png`, every render). The text is drawn at u = 11.2 px instead of about 15.8 px.
- **Why it matters**: the main screen is the pilot's reading screen. It is now smaller in use than the old
  landscape monitor, and the portrait height suits the stacked panels (ORBIT plot over DATA, DESCENT profile over
  map over data, the CONTRACTS column, the camera picture over its list).
- **Proposed fix**: portrait layouts for every main scene. Suggested order: ORBIT / DESCENT and MAP VIEW (the view
  on top and square, data below), then CAMERAS (the 16:9 picture full width at the top, list and facts below),
  DOCKING (the well on top, APPROACH / ERRORS / lamps below), VESSEL (the drawing tall on top, data below) and
  CONTRACTS (one column, more cards a page). Facility / VAB / tracking portrait layouts come last, as the user
  asked: "the big screen keeps the facility screen".
- **Priority**: P2.
- **Covered by**: portrait-a for INSTRUMENTS and GLANCE only. Nothing covers the rest.

### D-011 Main-screen scene follows the flight phase (opt-in)

- **Scene / state**: descent (impact path), a target docking port within 200 m, prelaunch, a node under 60 s.
- **Screen**: MAIN.
- **Problem**: the main screen shows whatever was last picked. Picking means opening the picker on the touch
  screen at exactly the busy moments (final approach, suicide burn).
- **Why it matters**: these moments need ORBIT/DESCENT or DOCKING on the main screen, and they are when the
  pilot's hands are busiest.
- **Proposed fix**: an AUTO row at the top of the picker (on/off, persisted in `config.local.toml`). When on:
  - the DESCENT view opening switches the main screen to ORBIT;
  - a targeted docking port within 200 m switches it to DOCKING;
  - leaving the phase returns the main screen to the previous scene.

  A manual pick always wins until the phase ends. The strip's scene name shows "AUTO" while it applies.
- **Priority**: P2.
- **Covered by**: none.

### D-012 KSP 2 Redux: touch controls that cannot work

- **Scene / state**: KSP 2 source.
- **Screen**: TOUCH.
- **Problem**:
  - Redux applies HMI commands only with the plugin's opt-in `HmiCommands`, so cockpit presses can be dropped
    silently.
  - QUICKLOAD is not available ("F9 logged as not available"), but LOAD is still drawn.
  - KSP 2 has no MechJeb, yet the MECHJEB tab is drawn.
  - CAMERAS, DOCKING and CONTRACTS answer "NO ... IN KSP 2", but the picker still lists them.
- **Why it matters**: on the only input device, a press that does nothing is a lie.
- **Proposed fix**:
  - With the KSP 2 source: dim the MECHJEB tab (or replace it with GLANCE on the touch screen), mark CAMERAS /
    DOCKING / CONTRACTS as unavailable in the picker and skip them with `<` / `>`, and draw LOAD unlit with
    "N/A IN KSP 2".
  - If the Redux reply can say whether commands are enabled, show "COMMANDS OFF" in the D-002 bar.
- **Priority**: P2.
- **Covered by**: none.

### D-013 The boot splash is not made for two portrait screens

- **Scene / state**: boot (`ksphmi-splash.service`), before the first frame.
- **Screen**: both.
- **Problem**: `splash.cpp` / `fbdev.cpp` draw on `/dev/fb0` at the framebuffer's own size, with no rotation
  (read from code; not seen on the Pi). With both panels mounted portrait, the boot screen is turned 90 degrees,
  and it is shown on at most one connector.
- **Why it matters**: the first thing the user sees looks broken, and the main screen stays black until
  `ksphmi` starts.
- **Proposed fix**:
  - Give the splash `[display.touch] rotation` (or a `--splash-rotation`) and draw a portrait splash.
  - If KMS mirrors fb0 to both connectors, draw it centred for both.
  - Check on the Pi which connectors show fb0.
- **Priority**: P2.
- **Covered by**: none.

### D-014 The cockpit's MAP button is ambiguous with the MAP VIEW scene

- **Scene / state**: in flight, COCKPIT on the touch screen.
- **Screen**: TOUCH.
- **Problem**: COCKPIT's VIEW group has **MAP**, which sends `ToggleMap` (KSP's own map, key M). The strip picker
  has **MAP VIEW**, the HMI's map on the main screen.
- **Why it matters**: a pilot who wants the map on the main screen presses MAP and changes the game view instead.
- **Proposed fix**: label the button "KSP MAP" (or "GAME MAP").
- **Priority**: P3.
- **Covered by**: portrait-a? It does not touch the cockpit, so in practice none.

### D-015 CAMERAS with no cameras still shows live controls and placeholders

- **Scene / state**: CAMERAS, `--demo-cameras 0` ("NO CAMERAS ON THIS VESSEL").
- **Screen**: MAIN (and the D-001 sheet).
- **Problem**: PREV / NEXT are drawn as active, the list reads "NONE", and PART / KIND / FIELD / ... read `--`.
  This goes against the data-honesty rule (no placeholders that look like values).
- **Why it matters**: the screen is noisy, and in D-001's sheet the controls would do nothing.
- **Proposed fix**: with no cameras, dim PREV / NEXT and collapse the facts panel to LINK only. The touch sheet
  shows no camera block, only "NO CAMERAS ON THIS VESSEL".
- **Priority**: P3.
- **Covered by**: none.

### D-016 Contracts paging and the finished-contract badges

- **Scene / state**: CONTRACTS on the main screen.
- **Screen**: MAIN.
- **Problem**: NEXT PAGE cannot be pressed. The automatic 12 s paging covers reading, but the pilot cannot hold or
  advance a page.
- **Why it matters**: low impact; the pages still turn.
- **Proposed fix**: NEXT PAGE in the D-001 sheet. On the portrait layout (D-010), one column holds more cards, so
  fewer pages are needed.
- **Priority**: P3.
- **Covered by**: none.

### D-017 `docs/hmi.rst` lists DESCENT and EVA as main-screen scenes

- **Scene / state**: documentation.
- **Screen**: n/a.
- **Problem**: "Two displays" says the main screen has "INSTRUMENTS, CAMERAS, ORBIT, DOCKING, VESSEL, CONTRACTS,
  MAP VIEW, GLANCE, DESCENT, EVA". DESCENT is a state of ORBIT and EVA is a state of every scene; the main screen
  has 8 scenes (log `scenes 8`, `INSTRUMENTS 1/8`).
- **Why it matters**: the doc is the reference for the per-scene table below and for the agents.
- **Proposed fix**: list the 8 scenes, and note that DESCENT (in ORBIT) and EVA (in every scene) are states.
- **Priority**: P3.
- **Covered by**: none.

### D-018 The touch screen's MECHJEB has no link from its pages to the main screen's scenes

- **Scene / state**: MECHJEB pages: MANEUVER PLANNER / NODE / RENDEZVOUS / DOCKING / LANDING.
- **Screen**: TOUCH.
- **Problem**:
  - Planning a node is easier with MAP VIEW or ORBIT on the main screen.
  - The DOCKING autopilot is easier to watch with DOCKING on the main screen.
  - LANDING guidance is easier with ORBIT/DESCENT on the main screen.
  - Today the pilot opens the picker separately each time.
- **Why it matters**: extra presses at busy moments. This is small, and D-011 partly answers it.
- **Proposed fix**: each of those MechJeb pages gets a small "SHOW ON MAIN: ORBIT / DOCKING" key in its page bar
  (the existing `MjControl::Tab` → `show_scene` path).
- **Priority**: P3.
- **Covered by**: none.

### D-019 The GAME / SIMULATOR source can only be switched from the web page

- **Scene / state**: waiting, and any state (Pi source switch).
- **Screen**: TOUCH.
- **Problem**: the switch is only on kspsim's control page `:8090`. With touch as the only input, a user at the Pi
  cannot change the source.
- **Why it matters**: low; it is a test feature, but the touch screen is now the Pi's input.
- **Proposed fix**: on the touch screen's waiting screen (D-005), add GAME / SIMULATOR buttons that write
  `source.toml` through the same `SwitchSource` file. A two-step press: the SIMULATOR badge is a safety label.
- **Priority**: P3.
- **Covered by**: none.

### D-020 The SIMULATOR badge overlaps panel titles on both screens

- **Scene / state**: Pi source = SIMULATOR (render `simsrc`).
- **Screen**: both.
- **Problem**: `source_badge` is drawn at the top centre of every canvas. On the touch screen it sits on the
  ATTITUDE CONTROL frame edge. On the main screen it sits over the header, beside the vessel name.
- **Why it matters**: the badge stays readable, but it covers frame text. Low impact.
- **Proposed fix**: on the touch screen, move it into the D-002 status bar's link slot. Keep it on the main screen.
- **Priority**: P3.
- **Covered by**: none.

### Checked and fine (no finding)

- **Target set / no target**: COCKPIT greys TARGET speed reference and TGT without a target. DOCKING says NO TARGET.
- **Stale data on the touch screen**: per-panel STALE tags are drawn in the portrait cockpit / MechJeb.
- **Picker**: it lists only the main screen's own 8 scenes, and a press outside it only closes it (no stray
  command).
- **Strip size**: buttons are at least 90 px (strip 160 px, buttons 128 px).
- **MECHJEB status**: the page bar carries the autopilot state ("AUTOPILOT ENGAGED · ASCENT").

## Counts

| Priority | Findings |
|---|---|
| P1 | 5: D-001, D-002, D-003, D-004, D-005 |
| P2 | 8: D-006, D-007, D-008, D-009, D-010, D-011, D-012, D-013 |
| P3 | 7: D-014 to D-020 |

Covered (fully or in part) by ksc-touch: D-004, D-005, D-006. By portrait-a: D-007, D-010 (partly). Everything else
is not covered.

## Proposed per-scene table

"Sheet" is the D-001 MAIN SCREEN sheet, opened from the strip's scene name. "Bar" is the D-002/D-008 touch status
bar.

| Scene / state | MAIN content | TOUCH content | Touch-strip / sheet controls |
|---|---|---|---|
| Boot (splash) | portrait splash (D-013) | portrait splash | none |
| LINK SEARCH / waiting / KSP closed | full LINK SEARCH screen (portrait later) | big status: SEARCHING / LINK LOST, game PC, source; GAME / SIM (D-019) | no flight strip |
| NOT IN FLIGHT (main menu, loading) | waiting screen | same big status block | no flight strip |
| Space Center | facility screen (S-029 strip + data) | 3x3 facility buttons (decided) | no flight strip |
| Mission Control, Astronaut Complex, R&D, Administration | that facility screen | facility grid with the current building lit + SPACE CENTER | no flight strip |
| Tracking Station | KERBOL SYSTEM + FLEET | facility grid + SPACE CENTER (optional: FLEET page) | no flight strip |
| VAB (BUILD / ACTIONS / CREW & CARGO) | ship report page; page row as an indicator (D-006/D-007) | three page buttons + `<` `>` + SPACE CENTER | no flight strip |
| SPH | facility card until an SPH report exists | SPACE CENTER (+ runway launch if supported); no page buttons | no flight strip |
| Flight: prelaunch / landed | INSTRUMENTS or GLANCE (AUTO may pick GLANCE) | COCKPIT; bar: TWR, stage ΔV, caution | strip; sheet per main scene |
| Flight: ascent / flying | INSTRUMENTS (portrait-a) | COCKPIT or MECHJEB ASCENT; bar: ALT, V/S, AP, PE, ΔV | strip; sheet |
| Flight: orbiting / coast | INSTRUMENTS, ORBIT or MAP VIEW | COCKPIT or MECHJEB; bar with NEXT EVENT T-; contract notice in the bar (D-003) | sheet: ORBIT SIDE / SYSTEM, MAP camera + drag pad |
| Flight: maneuver planned | ORBIT or MAP VIEW (node plotted) | MECHJEB NODE / MANEUVER, or COCKPIT; bar: NODE T-, ΔV | sheet; MechJeb "SHOW ON MAIN" (D-018) |
| Flight: target set, docking range | DOCKING (AUTO, D-011) | COCKPIT (RCS, TGT) or MECHJEB DOCKING | strip; no sheet block for DOCKING |
| Flight: no target | DOCKING says NO TARGET; TGT greyed on the touch screen | COCKPIT | strip |
| Flight: descent / landing | ORBIT with DESCENT (AUTO) | COCKPIT (chutes, throttle) or MECHJEB LANDING; bar: RADAR, V/S, IMPACT T-, BURN T- | sheet: ORBIT SYSTEM |
| Flight: EVA | INSTRUMENTS EVA variant (KERBAL card) | COCKPIT EVA variant (D-009); bar: ALT, V/S, EVA PROP | strip; MECHJEB tab dimmed |
| Flight: CAMERAS on main | the picture + list (portrait: picture on top) | unchanged | sheet: PREV, NEXT, camera rows |
| Flight: CAMERAS, none on the vessel | NO CAMERAS ON THIS VESSEL; PREV / NEXT dimmed | unchanged | sheet: notice only |
| Flight: VESSEL on main | drawing + data; mode buttons as lamps | unchanged | sheet: REAL / WIRE / FUEL / HEAT / STATE, 3D |
| Flight: CONTRACTS on main | cards, auto paging; NEXT PAGE as an indicator | contract notices in the bar only | sheet: NEXT PAGE |
| Flight: MAP VIEW on main | map; MAP CAMERA column as state lamps | unchanged | sheet: FOLLOW / FREE, FOCUS, RESET, ZOOM -/+, drag pad |
| Flight: GLANCE on main | GLANCE (portrait-a) | unchanged | strip only |
| Stale data (no sample for 3 s) | STALE tags, caution NO DATA | STALE tags + amber STALE lamp in the bar | unchanged |
| Simulator source | SIMULATOR badge | SIMULATOR in the bar's link slot | unchanged |
| KSP 2 Redux | same scenes; CAMERAS / DOCKING / CONTRACTS say "NO ... IN KSP 2" | COCKPIT; MECHJEB dimmed; LOAD unlit (D-012) | picker skips KSP 2-less scenes |
| Single display (one monitor) | unchanged: every scene, landscape, header + ribbon + key caps | n/a | n/a |
