# Source lists of the two HMI libraries, shared by hmi-cpp/CMakeLists.txt (Pi, Linux, macOS, Windows) and
# hmi-ios/CMakeLists.txt (iPhone app). Paths are relative to hmi-cpp/: prefix them with the caller's path to it.
# Adding a source here adds it to every platform; keep the iOS-only glue in hmi-ios/.

# Pure logic: formatting, attitude and orbit geometry, config, scenes, discovery, kRPC client, telemetry sources.
set(KSPHMI_CORE_SOURCES
  src/audio.cpp
  src/bodylooks.cpp
  src/bootstate.cpp
  src/cockpitinput.cpp
  src/descent.cpp
  src/docking.cpp
  src/config.cpp
  src/contracts.cpp
  src/discovery.cpp
  src/endpoint.cpp
  src/events.cpp
  src/fleet.cpp
  src/gameart.cpp
  src/fmt.cpp
  src/intro.cpp
  src/editorpage.cpp
  src/gauges.cpp
  src/keyboard.cpp
  src/krpc.cpp
  src/log.cpp
  src/mapview.cpp
  src/mapview_fixture.cpp
  src/mechjeb.cpp
  src/mechjebinput.cpp
  src/navmath.cpp
  src/net.cpp
  src/buildinfo.cpp
  src/netinfo.cpp
  src/orbitview.cpp
  src/pb.cpp
  src/redux_source.cpp
  src/scenes.cpp
  src/shipreport.cpp
  src/telemetry.cpp
  src/terrain.cpp
  src/vec.cpp
  src/vesselmodel.cpp
  src/vesselview.cpp
  src/vesselwire.cpp
  src/vesselwire_fixture.cpp
  src/webnet.cpp)

# Drawing: SDL2 renderer (GPU when available, software for /dev/fb0 and off-screen frames) and SDL2_ttf text.
set(KSPHMI_UI_SOURCES
  src/apollo.cpp
  src/audioout.cpp
  src/canvas.cpp
  src/gputextures.cpp
  src/cockpit.cpp
  src/contractpopup.cpp
  src/contractscene.cpp
  src/descentview.cpp
  src/dockingscene.cpp
  src/display.cpp
  src/fbdev.cpp
  src/flightdeck.cpp
  src/gameicons.cpp
  src/gameskin.cpp
  src/mapscene.cpp
  src/mechjebpage.cpp
  src/navball.cpp
  src/orbitart.cpp
  src/orbitscene.cpp
  src/glyphs.cpp
  src/tracking.cpp
  src/vesselscene.cpp
  src/png.cpp
  src/segments.cpp
  src/steampunk.cpp
  src/steamdials.cpp
  src/splash.cpp
  src/webout.cpp)
