#include "webout.hpp"

#if defined(__EMSCRIPTEN__)

#include <emscripten.h>
#include <emscripten/threading.h>

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

namespace ksphmi::web {

namespace {

struct Input {
    int type, a, b, c;
};
std::mutex mutex;
std::vector<Input> queued;

}  // namespace

void import_environment() {
    char* text = reinterpret_cast<char*>(MAIN_THREAD_EM_ASM_INT({
        var t = Module.ksphmiEnvText || '';
        var p = Module._malloc(t.length + 1);
        var heap = new Uint8Array(wasmMemory.buffer);
        for (var i = 0; i < t.length; ++i) heap[p + i] = t.charCodeAt(i) & 0x7f;
        heap[p + t.length] = 0;
        return p;
    }));
    if (!text) return;
    for (char* line = text; *line;) {
        char* end = line;
        while (*end && *end != '\n') ++end;
        const bool last = !*end;
        *end = 0;
        if (char* eq = std::strchr(line, '=')) {
            *eq = 0;
            setenv(line, eq + 1, 1);
        }
        if (last) break;
        line = end + 1;
    }
    std::free(text);
}

bool page() {
    return MAIN_THREAD_EM_ASM_INT({ return typeof Module.ksphmiBlit === 'function' ? 1 : 0; }) != 0;
}

void blit(SDL_Surface* s) {
    if (!s) return;
    MAIN_THREAD_EM_ASM({ if (Module.ksphmiBlit) Module.ksphmiBlit($0, $1, $2, $3); }, s->pixels, s->w, s->h, s->pitch);
}

void pump_input() {
    std::vector<Input> todo;
    {
        std::lock_guard<std::mutex> lock(mutex);
        todo.swap(queued);
    }
    for (const Input& in : todo) {
        SDL_Event ev{};
        switch (in.type) {
            case 1:  // pointer moved: x, y (canvas pixels), buttons held
                ev.type = SDL_MOUSEMOTION;
                ev.motion.x = in.a, ev.motion.y = in.b;
                ev.motion.state = static_cast<Uint32>(in.c);
                break;
            case 2:  // button down / up: SDL button, x, y
            case 3:
                ev.type = in.type == 2 ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
                ev.button.button = static_cast<Uint8>(in.a);
                ev.button.state = in.type == 2 ? SDL_PRESSED : SDL_RELEASED;
                ev.button.clicks = 1;
                ev.button.x = in.b, ev.button.y = in.c;
                break;
            case 4:  // wheel: +1 away from the user (zoom in)
                ev.type = SDL_MOUSEWHEEL;
                ev.wheel.y = in.a;
                ev.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
                break;
            case 5:  // key down / up: SDL keycode, scancode, modifiers
            case 6:
                ev.type = in.type == 5 ? SDL_KEYDOWN : SDL_KEYUP;
                ev.key.state = in.type == 5 ? SDL_PRESSED : SDL_RELEASED;
                ev.key.keysym.sym = in.a;
                ev.key.keysym.scancode = static_cast<SDL_Scancode>(in.b);
                ev.key.keysym.mod = static_cast<Uint16>(in.c);
                break;
            case 7:  // the page lost the focus: no key-up events follow
                ev.type = SDL_WINDOWEVENT;
                ev.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
                break;
            default:
                continue;
        }
        SDL_PushEvent(&ev);
    }
}

}  // namespace ksphmi::web

/// Called by web/app.js on the browser's main thread (see pump_input for the types).
extern "C" EMSCRIPTEN_KEEPALIVE void ksphmi_web_input(int type, int a, int b, int c) {
    std::lock_guard<std::mutex> lock(ksphmi::web::mutex);
    if (ksphmi::web::queued.size() < 1024) ksphmi::web::queued.push_back({type, a, b, c});
}

#else

namespace ksphmi::web {
void import_environment() {}
bool page() { return false; }
void blit(SDL_Surface*) {}
void pump_input() {}
}  // namespace ksphmi::web

#endif
