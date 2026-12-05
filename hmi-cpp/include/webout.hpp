// The HMI's screen and input in a web browser (Emscripten build, docs/hmi.rst "HMI in the browser").
//
// main() runs in a pthread and draws with SDL's software renderer on an ARGB8888 surface, as for the framebuffer;
// present() hands each frame to the page's canvas (web/app.js, Module.ksphmiBlit) on the browser's main thread.
// The page forwards pointer, wheel and key events with ksphmi_web_input(); pump_input() turns them into SDL events
// on the HMI thread before its SDL_PollEvent loop. Elsewhere these functions do nothing.
#pragma once

#include <SDL.h>

namespace ksphmi::web {

/// Copies the environment the page prepared (web/ksphmi_pre.js, Module.ksphmiEnvText) into this process: a
/// pthread's JS side has its own copy of Emscripten's ENV, so main() (PROXY_TO_PTHREAD) would not see it.
void import_environment();
/// True in a browser page that shows the HMI (the page defined Module.ksphmiBlit); false in Node tests and natively.
bool page();
/// Copies the frame to the page's canvas (waits for the browser thread: the surface is reused by the next frame).
void blit(SDL_Surface* surface);
/// Queued page input -> SDL events (SDL_PushEvent).
void pump_input();

}  // namespace ksphmi::web
