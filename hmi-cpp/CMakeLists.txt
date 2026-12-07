# KSP HMI flight data display for the Raspberry Pi 4 (Debian bookworm), Linux PCs (WSL included) and Windows
# (MSYS2 UCRT64 gcc: ./ci build_hmi builds it natively into build/hmi-cpp-win).
#
#   cmake -S hmi-cpp -B build/hmi-cpp -DCMAKE_BUILD_TYPE=Release && cmake --build build/hmi-cpp -j4
#   ctest --test-dir build/hmi-cpp --output-on-failure
#
# Dependencies (apt): build-essential cmake pkg-config libsdl2-dev libsdl2-ttf-dev fonts-freefont-ttf.
# Dependencies (MSYS2 pacman): mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,SDL2,SDL2_ttf}.
# The kRPC wire protocol is encoded by hand (src/pb.cpp, include/pb.hpp): no libprotobuf / protoc needed.
#
# Layout: src/ holds only .cpp files, include/ only .hpp headers (./ci verify checks it); tests/ keeps the
# test programs and their helper headers.
cmake_minimum_required(VERSION 3.16)
project(ksphmi VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra -Wno-unused-parameter)
# No fused multiply-add contraction: GCC contracts a * b + c into one FMA by default on aarch64 (the Pi) but not on
# x86-64, so the same geometry rounded differently there and a value on a comparison boundary (ORBIT's view fit)
# changed the Pi's layout. One rounding everywhere keeps the render and layout tests platform independent.
add_compile_options(-ffp-contract=off)

if(EMSCRIPTEN)
  # The HMI in a web browser (./ci build_hmi_web, docs/hmi.rst "HMI in the browser"): wasm32 with Emscripten's own
  # SDL2 / SDL2_ttf / zlib ports and pthreads; sockets go through hmi-cpp/web/ksphmi_web.py (src/webnet.cpp).
  # C++ exceptions are part of the control flow (kRPC errors, config): native wasm exception handling.
  add_compile_options(-pthread -fwasm-exceptions -sUSE_SDL=2 -sUSE_SDL_TTF=2 -sUSE_ZLIB=1)
  add_link_options(-pthread -fwasm-exceptions -sUSE_SDL=2 -sUSE_SDL_TTF=2 -sUSE_ZLIB=1)
  add_library(ksphmi_web_sdl INTERFACE)
  add_library(PkgConfig::SDL2 ALIAS ksphmi_web_sdl)
  add_library(PkgConfig::SDL2TTF ALIAS ksphmi_web_sdl)
  add_library(Threads::Threads INTERFACE IMPORTED)
else()
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(SDL2TTF REQUIRED IMPORTED_TARGET SDL2_ttf)
endif()

if(WIN32)
  # Winsock and windows.h without the min/max macros and GDI names (ERROR, ...) that clash with our code.
  add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX NOGDI _WIN32_WINNT=0x0601)
  # sdl2.pc links SDL2main and -mwindows (a GUI program without a console, entered through WinMain): ksphmi
  # and the tests keep their own main() (SDL_MAIN_HANDLED) and stay console programs that log to stdout.
  foreach(target PkgConfig::SDL2 PkgConfig::SDL2TTF)
    foreach(property INTERFACE_LINK_OPTIONS INTERFACE_LINK_LIBRARIES)
      get_target_property(values ${target} ${property})
      if(values)
        list(FILTER values EXCLUDE REGEX "^-mwindows$|SDL2main")
        set_target_properties(${target} PROPERTIES ${property} "${values}")
      endif()
    endforeach()
  endforeach()
endif()

include(cmake/sources.cmake)  # KSPHMI_CORE_SOURCES, KSPHMI_UI_SOURCES (also used by hmi-ios/)

add_library(ksphmi_core STATIC ${KSPHMI_CORE_SOURCES})
target_include_directories(ksphmi_core PUBLIC include)
target_compile_definitions(ksphmi_core PUBLIC KSPHMI_VERSION="${PROJECT_VERSION}")
# -DKSPHMI_HIDE_ADDRESSES=ON: the waiting, LINK SEARCH and boot screens show no IP address or host name, so
# screenshots, streams and photos of the display can be shared (logs keep them).
option(KSPHMI_HIDE_ADDRESSES "Never draw IP addresses or host names on screen" OFF)
if(KSPHMI_HIDE_ADDRESSES)
  target_compile_definitions(ksphmi_core PUBLIC KSPHMI_HIDE_ADDRESSES=1)
endif()
# The git build shown on the waiting / LINK SEARCH screens and logged at start (generated/buildinfo_generated.hpp).
add_custom_target(ksphmi_buildinfo
  COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/generated/buildinfo_generated.hpp
          -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/buildinfo.cmake
  BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/generated/buildinfo_generated.hpp)
add_dependencies(ksphmi_core ksphmi_buildinfo)
target_include_directories(ksphmi_core PUBLIC ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(ksphmi_core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(ksphmi_core PUBLIC ws2_32 iphlpapi)
endif()
# zlib inflates the game's detail body looks (PNG, KSPHMIBodies.DetailPart); without it the HMI keeps the small looks.
if(EMSCRIPTEN)
  target_compile_definitions(ksphmi_core PUBLIC KSPHMI_HAVE_ZLIB=1)
else()
pkg_check_modules(ZLIB QUIET IMPORTED_TARGET zlib)
endif()
if(EMSCRIPTEN)
elseif(ZLIB_FOUND)
  target_link_libraries(ksphmi_core PUBLIC PkgConfig::ZLIB)
  target_compile_definitions(ksphmi_core PUBLIC KSPHMI_HAVE_ZLIB=1)
else()
  message(STATUS "zlib not found: detail body looks (PNG) disabled")
endif()

add_library(ksphmi_ui STATIC ${KSPHMI_UI_SOURCES})
target_link_libraries(ksphmi_ui PUBLIC ksphmi_core PkgConfig::SDL2 PkgConfig::SDL2TTF)
if(WIN32)
  target_compile_definitions(ksphmi_ui PUBLIC SDL_MAIN_HANDLED)
endif()

add_executable(ksphmi src/main.cpp)
target_link_libraries(ksphmi PRIVATE ksphmi_ui)

if(EMSCRIPTEN)
  # ksphmi.js + ksphmi.wasm + ksphmi.data (config.toml, the fonts and the BMP assets under /app). main() runs in a
  # pthread (PROXY_TO_PTHREAD) so the frame loop and the blocking kRPC client stay as they are; the browser thread
  # only blits frames, forwards input and runs the WebSockets (web/shell.html, src/webout.cpp, src/webnet.cpp).
  set(KSPHMI_WEB_ASSETS "${CMAKE_CURRENT_BINARY_DIR}/web-assets")
  file(GLOB_RECURSE web_assets RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
       "${CMAKE_CURRENT_SOURCE_DIR}/assets/*.bmp" "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/*.ttf")
  file(REMOVE_RECURSE "${KSPHMI_WEB_ASSETS}")
  foreach(f config.toml ${web_assets})
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/${f}" "${KSPHMI_WEB_ASSETS}/${f}" COPYONLY)
  endforeach()
  set_target_properties(ksphmi PROPERTIES SUFFIX ".js" LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/ksphmi_pre.js")
  target_link_options(ksphmi PRIVATE
    -sPROXY_TO_PTHREAD=1 -sPTHREAD_POOL_SIZE=8 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=268435456
    -sMAXIMUM_MEMORY=2147483648 -sSTACK_SIZE=4194304 -sDEFAULT_PTHREAD_STACK_SIZE=2097152 -sEXIT_RUNTIME=1
    -sENVIRONMENT=web,worker,node -sFORCE_FILESYSTEM=1 -lidbfs.js
    "-sEXPORTED_FUNCTIONS=_main,_malloc,_free"
    "-sEXPORTED_RUNTIME_METHODS=FS,ENV,addRunDependency,removeRunDependency"
    "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/web/ksphmi_pre.js"
    "SHELL:--preload-file ${KSPHMI_WEB_ASSETS}@/app")
  # The Pi's default font (fonts-freefont-ttf, GPL with the font exception) at its Linux path, when the build has it.
  set(KSPHMI_WEB_FONT "" CACHE FILEPATH "FreeSansBold.ttf for the web bundle (empty: RobotoCondensed instead)")
  if(KSPHMI_WEB_FONT AND EXISTS "${KSPHMI_WEB_FONT}")
    target_link_options(ksphmi PRIVATE "SHELL:--preload-file ${KSPHMI_WEB_FONT}@/usr/share/fonts/truetype/freefont/FreeSansBold.ttf")
  endif()
endif()

if(EMSCRIPTEN)
  return()  # the test programs run natively (./ci test_hmi); the web build makes only ksphmi
endif()

# ksptui, the terminal HMI (docs/tui.rst): only ksphmi_core, no SDL; its own VT layer, no curses.
add_library(ksptui_lib STATIC src/tui_cells.cpp src/tui_control.cpp src/tui_gfx.cpp src/tui_input.cpp src/tui_map.cpp
            src/tui_orbit.cpp src/tui_panels.cpp src/tui_pixels.cpp src/tui_scenes.cpp src/tui_term.cpp)
target_link_libraries(ksptui_lib PUBLIC ksphmi_core)
add_executable(ksptui src/tui_main.cpp)
target_link_libraries(ksptui PRIVATE ksptui_lib)

enable_testing()
# Where the test programs read config.toml and tests/data: this source tree, or "." for binaries that run from a
# copy of hmi-cpp in their working directory (./ci build_hmi_pi: the Pi runs them in ~/.local/share/ksphmi.next).
set(KSPHMI_TEST_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE STRING "config.toml and tests/data for the tests")
add_executable(ksphmi_tests tests/test_core.cpp)
target_link_libraries(ksphmi_tests PRIVATE ksphmi_core)
add_test(NAME core COMMAND ksphmi_tests)

add_executable(ksphmi_redux_tests tests/test_redux.cpp)
target_link_libraries(ksphmi_redux_tests PRIVATE ksphmi_core)
target_compile_definitions(ksphmi_redux_tests PRIVATE KSPHMI_SOURCE_DIR="${KSPHMI_TEST_SOURCE_DIR}")
add_test(NAME redux COMMAND ksphmi_redux_tests)

# Boot intro hand-over against a fake mpv IPC socket (AF_UNIX: Linux only, a single skip test elsewhere).
add_executable(ksphmi_intro_tests tests/test_intro.cpp)
target_link_libraries(ksphmi_intro_tests PRIVATE ksphmi_core)
add_test(NAME intro COMMAND ksphmi_intro_tests)

# Cockpit audio: director, mixer, WAV dumps, [audio] settings and the SDL device (SDL_AUDIODRIVER=dummy).
add_executable(ksphmi_audio_tests tests/test_audio.cpp)
target_link_libraries(ksphmi_audio_tests PRIVATE ksphmi_ui)
target_compile_definitions(ksphmi_audio_tests PRIVATE KSPHMI_SOURCE_DIR="${KSPHMI_TEST_SOURCE_DIR}")
add_test(NAME audio COMMAND ksphmi_audio_tests)
# Offline previews of every cue, the ambient loop and a 30 s scene (./ci hmi_audio_previews); the test fails when a
# file reaches -1 dBFS or clips.
add_executable(ksphmi_audio_preview tests/audio_preview.cpp)
target_link_libraries(ksphmi_audio_preview PRIVATE ksphmi_core)
add_test(NAME audio_preview COMMAND ksphmi_audio_preview ${CMAKE_CURRENT_BINARY_DIR})

# Label placement geometry (labelplace.hpp): corner candidates, segments through labels, broken leader lines.
add_executable(ksphmi_label_tests tests/test_labels.cpp)
target_link_libraries(ksphmi_label_tests PRIVATE ksphmi_ui)
add_test(NAME labels COMMAND ksphmi_label_tests)

add_executable(ksphmi_render_tests tests/test_render.cpp)
target_link_libraries(ksphmi_render_tests PRIVATE ksphmi_ui)
add_test(NAME render COMMAND ksphmi_render_tests)
# The dual-screen visual QA of 2026-12-06: shared waiting / touch status / canvas regressions.
add_executable(ksphmi_visual_qa_tests tests/test_visual_qa.cpp)
target_link_libraries(ksphmi_visual_qa_tests PRIVATE ksphmi_ui)
add_test(NAME visual_qa COMMAND ksphmi_visual_qa_tests)
# Apollo / Steampunk visual QA regressions (docs/design-reviews/visual-qa-dual-20261206.md)
add_executable(ksphmi_skins_qa_tests tests/test_skins_qa.cpp)
target_link_libraries(ksphmi_skins_qa_tests PRIVATE ksphmi_ui)
add_test(NAME skins_qa COMMAND ksphmi_skins_qa_tests)
# Visual-QA regressions of the scene files (docs/design-reviews/visual-qa-dual-20261206.md).
add_executable(ksphmi_qa_scene_tests tests/test_qa_scenes.cpp)
target_link_libraries(ksphmi_qa_scene_tests PRIVATE ksphmi_ui)
add_test(NAME qa_scenes COMMAND ksphmi_qa_scene_tests)
target_compile_definitions(ksphmi_tests PRIVATE KSPHMI_SOURCE_DIR="${KSPHMI_TEST_SOURCE_DIR}")
target_compile_definitions(ksphmi_render_tests PRIVATE KSPHMI_SOURCE_DIR="${KSPHMI_TEST_SOURCE_DIR}")
target_compile_options(ksphmi_tests PRIVATE -Wno-missing-field-initializers)

# ksptui: golden text + attribute frames of every phase 1 scene at each tier and both sizes (tests/data/tui/).
add_executable(ksptui_tests tests/test_tui.cpp)
target_link_libraries(ksptui_tests PRIVATE ksptui_lib)
target_compile_definitions(ksptui_tests PRIVATE KSPHMI_SOURCE_DIR="${KSPHMI_TEST_SOURCE_DIR}")
add_test(NAME tui COMMAND ksptui_tests)

# setup-kiosk.sh edits the Pi's boot files with python3 (present on Raspberry Pi OS): test that part when we can.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME kiosk COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_setup_kiosk.py)
  add_test(NAME screenshots COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_screenshots.py $<TARGET_FILE:ksphmi>)
  set_tests_properties(screenshots PROPERTIES TIMEOUT 90)
  # The browser HMI's web service (web/ksphmi_web.py): read-only filter, PIN, bridges (./ci test_hmi_web adds the
  # wasm end-to-end run).
  add_test(NAME web_service COMMAND ${Python3_EXECUTABLE} -B -W ignore ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_web_service.py)
  set_tests_properties(web_service PROPERTIES TIMEOUT 60)
endif()
