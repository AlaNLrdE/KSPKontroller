# KSPKontroller

**Build a physical flight deck for Kerbal Space Program.**

A hardware control panel, a Raspberry Pi that drives two portrait flight displays (one of them a touch
screen), and a simulator that lets you explore all of it before connecting hardware or launching the game.
Built with Arduino, C# and C++17. MIT licensed and ready to adapt to your own cockpit.

![The Pi's two portrait screens in flight: the touch screen with the cockpit panel and its control strip, and the main screen with INSTRUMENTS](docs/images/readme-dual-apollo.png)

*Apollo skin, both screens of one `ksphmi` process: on the left the 15.6in touch screen (COCKPIT, the status
bar on top and the control strip that picks the other screen's scene), on the right the 16in main screen
(INSTRUMENTS). Every screenshot on this page is rendered by the real applications from built-in demo or
simulator data, without the game and without any game art (see [screenshot sources](docs/images/README.md)).*

## What you can build

- **A flight deck with two portrait screens.** One Raspberry Pi 4 and one HMI process drive a 15.6in
  1080x1920 touch screen and a 16in 1680x2520 main screen. The touch screen is the operator panel; the main
  screen shows the data. With a single monitor the same program shows every scene on one landscape screen.
- **A touch screen that flies.** COCKPIT keys (SAS modes, staging with ARM, recovery, action groups,
  throttle, time warp), MechJeb's autopilots (a module list in flight-phase order, ascent, maneuver planner,
  node executor, rendezvous autopilot and planner, docking, landing and more), a MAIN SCREEN sheet with the
  main screen's own controls, and at the Space Center a facility panel that opens the KSC buildings and, in
  the VAB/SPH, launches the craft with a two-press **LAUNCH!**. Every key shows what the game confirmed, not
  what was pressed.
- **Ten flight scenes.** INSTRUMENTS, GLANCE (big-number summary), CAMERAS (the vessel's cameras),
  COCKPIT, MECHJEB, ORBIT (with a descent map of the real terrain), DOCKING (port alignment), VESSEL (the
  real 3D vessel, a wireframe, fuel/heat/state colours), CONTRACTS (with completion pop-ups) and MAP VIEW
  (planets with their real colours, relief and clouds, patched conics, maneuver nodes; it can follow the
  game's map camera). Plus EVA and DESCENT views, Space Center, building and editor screens, and the VAB
  ship report with delta-v per destination.
- **Your preferred instrument style.** Five skins share one telemetry model: Apollo (segment readouts,
  illuminated indicators), Classic (dark, analog gauges), Steampunk, KSP1 Stock (with the game's own map
  and NavBall icons, read from your install at runtime) and KSP2 Redux.
- **A physical panel.** SAS and RCS buttons, game-confirmed status LEDs and a 12x8 matrix showing fuel,
  staging, attitude and flight data on an Arduino UNO R4 WiFi.
- **The display in any browser.** The same C++ HMI compiled to WebAssembly, served by the Pi over HTTPS
  (read-only unless unlocked with a PIN). An iPhone build exists too.
- **A simulator that stands in for the game.** kspsim speaks the real kRPC protocol, serves the HMI's own
  services and the board's serial protocol with synthetic data, and runs on a PC or on the Pi with a web
  control page (scenarios, warp, controls, and which source the Pi's screens follow).
- **A project you can extend.** Source code, documented communication contracts, PlantUML diagrams,
  automated checks (including a layout audit of every screen in every skin) and hardware-free development
  paths are included.

The displays and the physical panel work independently. Start with one monitor, add the touch screen, build
a few buttons, or work entirely in the simulator while planning your hardware.

## The two screens

| Screen | Panel (Pi connector) | Canvas | Shows |
| --- | --- | --- | --- |
| Touch screen | 15.6in 1920x1080 multitouch, mounted portrait (`HDMI-A-1`) | 1080x1920 | In flight: COCKPIT or MECHJEB, a status bar (link, top caution, vessel) and the control strip (`<` / `>` and the scene name open the MAIN SCREEN sheet). At the Space Center, in buildings and in the VAB/SPH: the facility panel. |
| Main screen | 16in 2520x1680, mounted portrait (`HDMI-A-2`) | 1680x2520 | Every other flight scene in portrait layouts, the facility and editor screens and the waiting screens. Nothing there is touched: modes are drawn as status lamps, not buttons, and there is no scene ribbon. |

The Pi picks two screens by itself when both connectors are connected (`[display] dual = "auto"`);
rotation, scale and the scene split are settings. Details: [Raspberry Pi HMI](docs/hmi.rst).

![Touch screen with the MAIN SCREEN sheet open beside the main screen's MAP VIEW](docs/images/readme-dual-map-ksp1.png)

*KSP1 Stock skin: the MAIN SCREEN sheet on the touch screen works the main screen's MAP VIEW (follow the
game's camera or a free camera, focus, zoom and an arrow pad). The demo draws planets from the HMI's bundled
illustrations; with the game they come from your install.*

![Three touch screen pages: the MechJeb module list, the rendezvous planner and the Space Center facility panel](docs/images/readme-touch-ksp1.png)

*Touch screen pages (KSP1 Stock): MechJeb's module list with the running autopilot marked, the
RENDEZVOUS planner (its scene area, without status bar and strip) and the KERBAL SPACE CENTER panel.*

![The VAB on both screens: the editor touch panel with LAUNCH! and the ship report on the main screen](docs/images/readme-dual-vab-ksp2.png)

*KSP2 Redux skin in the VAB: the touch panel (craft, contracts, editor pages, LAUNCH!, back to the Space
Center) and the main screen's ship report (delta-v per stage, destinations with their margin, vehicle).*

Facility commands and LAUNCH! change the game, so the plugin ignores them until you enable
`HmiSceneCommands` in its `config.xml`. Keyboard shortcuts on the HMI and the plugin's numpad remote are off
by default as well (`[input] hmi_shortcuts`, `HmiNumpadRemote`): the touch screen is the control surface.

## One landscape screen

![Classic skin, INSTRUMENTS on one landscape screen](docs/images/readme-instruments-classic.png)

![Steampunk skin, INSTRUMENTS on one landscape screen](docs/images/readme-instruments-steampunk.png)

*Classic and Steampunk skins, INSTRUMENTS at 1680x1120 on a single display: telemetry tiles, NavBall,
resources, next events, staging, the orbit and the vessel. On one screen every scene is reachable from the
ribbon, and the cockpit panel and MechJeb pages work with a mouse or touch.*

## Try it without a Pi or KSP

**Render the screens.** Build the HMI and run its demo, which needs neither the game nor a network:

```bash
git clone https://github.com/AlaNLrdE/KSPKontroller.git
cd KSPKontroller
./ci build_hmi                     # Linux/WSL, macOS or Windows (MSYS2)
./ci hmi --demo --windowed         # one landscape window
./ci hmi --demo --dual             # the Pi's two portrait screens as two windows
```

`ksphmi --help` lists the demo states (`--demo-scene space_center|vab|...`, `--demo-waiting`,
`--demo-eva`, `--demo-descent`, `--flight-scene X`, `--skin S`) and `--screenshot FILE` for off-screen
renders; `--dual --screenshot F.png` writes `F-touch.png` and `F-main.png`.

**Fly the simulator.** kspsim plays the game's side (kRPC, the HMI's services, the scene context and,
optionally, the Arduino):

```bash
./ci sim --no-board --scenario mun_transfer --web-port 8090
./ci hmi --address 127.0.0.1
```

Open <http://localhost:8090/> for the control page:

![The kspsim web control page with scenarios, simulation state and flight controls](docs/images/readme-kspsim-web.png)

*kspsim's web control page: scenarios (pad, ascent, orbit, Mun transfer, descent, EVA, contracts, the Space
Center, the VAB, the Tracking Station), warp, game scene, throttle, staging and SAS, the maneuver node, and
the **Pi screen: GAME / SIMULATOR** switch used when kspsim runs on the Pi.*

**Docker desktop.** With Git, Bash and a running Docker engine, `./ci hmi_desktop` builds the HMI and the
Tk test app in a Debian container and shows both at
<http://localhost:6080/vnc.html?autoconnect=true&resize=scale>. Default container architecture is
`linux/arm64`; on an Intel/AMD host use `HMI_PLATFORM=linux/amd64 ./ci hmi_desktop`. Stop it with
`docker stop ksphmi-desktop`. See [testing](docs/testing.rst) and [simulator](docs/simulator.rst).

## How it fits together

| Component | Runs on | What it does |
| --- | --- | --- |
| [Panel firmware](arduino-sketch/KSPIODemo9/) | Arduino UNO R4 WiFi | Samples buttons, sends controls, drives LEDs and the matrix. |
| [KSPSerialIO mod](KSPSerialIO/) | KSP / Unity-Mono, C# .NET 3.5 | Serial telemetry and panel input, the UDP scene context with facility commands, and `KSPSerialIO.Hmi.dll`: the kRPC services the HMI reads (ship report, MAP VIEW, vessel model, cameras, contracts, terrain, planet looks, MechJeb). |
| [Flight display](hmi-cpp/) | Raspberry Pi 4, C++17 / SDL2 | Reads kRPC, renders one or two screens, sends the touch screen's commands. Also runs on a PC, in a browser (WebAssembly) and on iOS. |
| [Simulator](tools/kspsim/) | PC, Docker or the Pi, Python | Simulates the vessel and serves the same serial, kRPC and context interfaces, with a Tk window or a web control page. |

The panel uses **USB serial at 115200 baud**. The HMI gets vessel data from the separate **kRPC mod**
over TCP and scene context from KSPSerialIO over UDP; it does not need the Arduino to show flight data.
[Explore the architecture](docs/architecture.rst) and the [communication contracts](docs/communication.rst)
before extending those interfaces.

## Bring it to your hardware

The documented game setup uses **KSP 1.12.5** with **kRPC 0.7.0** (MechJeb 2 is optional), an **Arduino
UNO R4 WiFi**, and a **Raspberry Pi 4 running Raspberry Pi OS Lite Bookworm (64-bit)** on the LAN with one
monitor or the two portrait panels above. The Pi boots straight into the HMI (systemd user service, KMS/DRM,
no desktop). HMI builds for the Pi are cross-compiled on a PC (`./ci deploy_hmi`), which ends with a smoke
test of the running service.

| Your next step | Guide |
| --- | --- |
| Wire the panel and understand enabled controls | [Pin map](docs/overview.rst) and [firmware reference](docs/firmware.rst) |
| Build and install the game mod, enable facility commands | [Build/deployment](docs/building.rst) and [plugin configuration](docs/plugin.rst) |
| Set up the Pi, the two screens, kRPC and kiosk boot | [Raspberry Pi HMI](docs/hmi.rst) |
| Add a control, instrument or telemetry value | [Arduino](docs/development/arduino.rst), [mod](docs/development/plugin.rst) and [HMI](docs/development/raspberry-pi.rst) development guides |

The current panel enables SAS, RCS and the matrix screen button. Stage, custom-group input and analog
throttle are disabled until configured and wired. Simulation covers logic and communication; USB behavior,
physical display output and target performance still need the real hardware.

## Develop and contribute

Build an instrument, adapt the panel or the screens to your layout, add simulator scenarios, improve the
docs, or help validate another host platform. [Open an issue](https://github.com/AlaNLrdE/KSPKontroller/issues)
with your hardware/OS, steps to reproduce, relevant logs and screenshots, or propose a focused change.

Useful commands from the repository root (`./ci help` lists them all):

```bash
./ci build_sketch        # Compile firmware; does not flash
./ci build_KSPSerialIO   # Compile the KSP mod and KSPSerialIO.Hmi.dll
./ci build_hmi           # Compile the HMI for this PC
./ci test_hmi            # HMI unit, render and layout-audit tests (ctest)
./ci test_hmi_web        # Browser build, web service and kspsim -> wasm HMI end to end
./ci test_sim            # Simulator and protocol tests
./ci deploy_hmi          # Cross-build for the Pi, install, run its tests there, smoke test
./ci verify              # Repository consistency and available integration evidence
```

Start with the [testing guide](docs/testing.rst) to choose the right validation level. Changes to a serial
packet must update the mod, firmware and simulator together. Read `CLAUDE.md` for the repository rules before
deploying to a shared game install or flashing a board.

## Documentation

Browse the [Sphinx site](https://alanlrde.github.io/KSPKontroller/) or the [documentation sources](docs/index.rst).
Architecture, lifecycles, packet layouts, units, recovery and detailed project guides live there.
UML sources are [PlantUML files](docs/diagrams/); the generated site also embeds the Doxygen API reference.

To build locally, install Python 3, Java, Graphviz and Doxygen, then run:

```bash
python3 tools/verify.py --docs-only
./ci diagrams
./ci sphinx
```

Open `build/sphinx/index.html`. See [documentation maintenance](docs/documentation.rst) for dependencies
and [screenshot sources](docs/images/README.md) for how every image here was rendered.

## Credits and license

- Original KSPSerialIO by [zitronen](http://forum.kerbalspaceprogram.com/index.php?/topic/60281-hardware-plugin-arduino-based-physical-display-serial-port-io-tutorial-22-april/).
- Fork and macOS port by [hugopeeters](https://github.com/hugopeeters/KSPSerialIO).
- This fork and hardware adaptation by Alan Ocegueda.

[MIT License](LICENSE). Kerbal Space Program is required for live game operation and is not included.
