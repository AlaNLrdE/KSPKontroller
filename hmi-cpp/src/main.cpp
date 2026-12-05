// Entry point: ksphmi [--demo] [--windowed] [--address HOST] [--screenshot FILE] [--bench N] ...
// Settings: config.toml + config.local.toml + KSPHMI_* environment (config.hpp); see --help.
#include <algorithm>
#include <cctype>
#include <SDL.h>
#if defined(_WIN32)
#include <windows.h>
#endif

#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <time.h>

#include "buildinfo.hpp"
#include "audio.hpp"
#include "gputextures.hpp"
#include "audioout.hpp"
#include "bootstate.hpp"
#include "camerafeed.hpp"
#include "canvas.hpp"
#include "config.hpp"
#include "display.hpp"
#include "fbdev.hpp"
#include "fmt.hpp"
#include "cockpitinput.hpp"
#include "mechjebinput.hpp"
#include "keyboard.hpp"
#include "redux_source.hpp"
#include "sourceswitch.hpp"
#include "log.hpp"
#include "mapview.hpp"
#include "png.hpp"
#include "safearea.hpp"
#include "intro.hpp"
#include "splash.hpp"
#include "telemetry.hpp"
#include "touchinput.hpp"
#include "webout.hpp"

using namespace ksphmi;

namespace {

const char* LOG = "ksphmi";
volatile std::sig_atomic_t quit_signal = 0;
void on_signal(int) { quit_signal = 1; }
/// SIGUSR1: save the next frame exactly as the screen's renderer drew it (GPU included) to live_shot_path().
volatile std::sig_atomic_t shot_signal = 0;
void on_shot_signal(int) { shot_signal = 1; }
/// SIGUSR2: write the last 60 s of the audio device's samples to live_audio_path() (from the frame loop).
volatile std::sig_atomic_t audio_dump_signal = 0;
void on_audio_dump_signal(int) { audio_dump_signal = 1; }

std::string live_shot_path() {
    const char* dir = std::getenv("XDG_RUNTIME_DIR");
    return std::string(dir && *dir ? dir : "/tmp") + "/ksphmi-shot.png";
}

std::string live_audio_path() {
    const char* dir = std::getenv("XDG_RUNTIME_DIR");
    return std::string(dir && *dir ? dir : "/tmp") + "/ksphmi-audio.wav";
}

struct Args {
    std::string config, address, size, screenshot, skin, layer_cache, splash_state, monitor, flight_scene, mechjeb_page;
    bool demo = false, demo_eva = false, demo_tracking = false, demo_descent = false, windowed = false, desktop = false, offscreen = false, splash = false, bench_anim = false;
    bool no_audio = false;
    std::string vessel_mode, vessel_3d, vessel_view, vessel_depth;
    std::optional<double> vessel_spin;
    bool orbit_side = false, orbit_system = false;
    std::string map_camera;  ///< --map-camera
    std::string map_report;  ///< --map-report
    int demo_cameras = 3;    ///< --demo-cameras: synthetic cameras of the demo vessel (0: none)
    double seconds = 1.5;
    int fps = 0, bench = 0;
};

void usage(FILE* out) {
    std::fprintf(out,
                 "usage: ksphmi [--config FILE] [--demo | --demo-eva | --demo-tracking | --demo-descent] [--address HOST] [--windowed | --desktop] [--size WxH]\n"
                 "              [--skin auto|classic|apollo|steampunk|ksp1|ksp2] [--monitor auto|N]\n"
                 "              [--screenshot FILE] [--seconds S] [--fps N] [--bench N [--bench-anim]] [--offscreen]\n"
                 "              [--layer-cache auto|on|off] [--no-audio]\n"
                 "       ksphmi --splash [--screenshot FILE --size WxH [--splash-state STAGE]]\n\n"
                 "KSP flight data display (kRPC client), for the Raspberry Pi.\n\n"
                 "  --config FILE      settings file instead of config.toml + config.local.toml\n"
                 "  --demo             simulated orbit, no game needed\n"
                 "  --demo-eva         simulated kerbal on EVA (walking on Duna), no game needed\n"
                 "  --demo-tracking    simulated Tracking Station (a career fleet), no game needed\n"
                 "  --demo-descent     simulated Mun landing (the DESCENT view), no game needed\n"
                 "  --demo-cameras N   with a demo: N synthetic cameras on the CAMERAS scene (default 3, 0 = none)\n"
                 "  --address HOST     kRPC server address (overrides the settings, disables discovery)\n"
                 "  --skin NAME        auto (the game's look), classic, apollo, steampunk, ksp1 or ksp2\n"
                 "  --windowed         window instead of full screen (development on a PC)\n"
                 "  --desktop          on the PC that runs the game (./ci hmi): fills the chosen secondary monitor\n"
                 "                     (full-screen desktop), else a window; KSPHMI_WSLG=1: always a window\n"
                 "  --monitor M        auto (the last display when there are several) or a display index\n"
                 "                     (overrides [display] monitor)\n"
                 "  --size WxH         window or screen size, for example 1920x1080\n"
                 "  --screenshot FILE  draw for --seconds, save the frame as PNG and exit (off-screen)\n"
                 "  --seconds S        how long --screenshot waits for data (default 1.5)\n"
                 "  --fps N            frames per second (default: [display] fps)\n"
                 "  --bench N          draw N demo frames, print HMI_RENDER_MS / HMI_PRESENT_MS and exit\n"
                 "  --bench-anim       with --bench: one sample, only the NavBall attitude changes (NavBall-only\n"
                 "                     frames over the cached layer; full frames when the layer cache is off)\n"
                 "  --layer-cache M    auto (GPU renderer only), on or off (overrides [display] layer_cache)\n"
                 "  --vessel-heat      start the VESSEL drawing on HEAT (= --vessel-mode heat)\n"
                 "  --vessel-mode M    first VESSEL mode: real (default), wire, fuel, heat or state (Ctrl+0 steps\n"
                 "                     through them, Ctrl+\".\" jumps to real and back)\n"
                 "  --vessel-3d M      the VESSEL 3D view: auto (GPU renderer only), on or off (overrides [display] vessel_3d)\n"
                 "  --vessel-view V    first VESSEL view of FUEL / HEAT / STATE: 3d or wire (Ctrl+7 or numpad Enter switch outside\n"
                 "                     MAP VIEW; overrides [display] vessel_view)\n"
                 "  --vessel-depth D   the VESSEL 3D view's hidden surfaces: zbuffer (CPU depth buffer) or painter (the old\n"
                 "                     painter's sort; overrides [display] vessel_depth)\n"
                 "  --vessel-spin DEG  hold the VESSEL drawing's spin at DEG degrees (offline renders of a dumped vessel)\n"
                 "  --flight-scene S   first flight scene: instruments, cameras, cockpit, mechjeb, orbit, docking, vessel, contracts, map or glance (Ctrl+\"+\" / Ctrl+\"-\" switch)\n"
                 "  --orbit-side       start ORBIT in the side view (Ctrl+8 switches)\n"
                 "  --map-camera C     MAP VIEW camera: follow (the game's, default) or free[,YAW,PITCH[,KM[,FOCUS]]]\n"
                 "                     (degrees; FOCUS vessel, body or target), e.g. free,-40,25,30000,body\n"
                 "  --map-report FILE  --demo's MAP VIEW from a saved KSPHMIFlight.MapView text instead of the fixture\n"
                 "  --orbit-system     start ORBIT zoomed out to the moons or planets (Ctrl+9 switches)\n"
                 "  --mechjeb-page P   first MechJeb page: menu, ascent, maneuver, node, landing, rendezvous,\n"
                 "                     docking, translatron, spaceplane or smartass\n"
                 "  --no-audio         no cockpit sounds (overrides [audio] enabled; Ctrl+M mutes while running)\n"
                 "  --offscreen        draw in memory only (never touches the screen; for --bench)\n"
                 "  --splash           animate the boot loading screen on $KSPHMI_FBDEV (default /dev/fb0) until\n"
                 "                     the HMI writes $XDG_RUNTIME_DIR/ksphmi.ready; reads no settings\n"
                 "                     (ksphmi-splash.service, early boot)\n"
                 "  --splash-state S   with --splash --screenshot: system, network, offline, hmi, ready or failed\n");
}

bool parse(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; ++i) {
        std::string k = argv[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= argc) throw std::runtime_error(k + " needs a value");
            out = argv[++i];
        };
        std::string v;
        if (k == "-h" || k == "--help") {
            usage(stdout);
            std::exit(0);
        } else if (k == "--config") value(a.config);
        else if (k == "--address") value(a.address);
        else if (k == "--skin") value(a.skin);
        else if (k == "--flight-scene") value(a.flight_scene);
        else if (k == "--mechjeb-page") value(a.mechjeb_page);
        else if (k == "--size") value(a.size);
        else if (k == "--screenshot") value(a.screenshot);
        else if (k == "--seconds") value(v), a.seconds = std::stod(v);
        else if (k == "--fps") value(v), a.fps = std::stoi(v);
        else if (k == "--bench") value(v), a.bench = std::stoi(v);
        else if (k == "--demo") a.demo = true;
        else if (k == "--demo-eva") a.demo = a.demo_eva = true;
        else if (k == "--demo-tracking") a.demo = a.demo_tracking = true;
        else if (k == "--demo-descent") a.demo = a.demo_descent = true;
        else if (k == "--windowed") a.windowed = true;
        else if (k == "--desktop") a.desktop = a.windowed = true;  // never the kiosk outputs or the boot hand-over
        else if (k == "--monitor") value(a.monitor);
        else if (k == "--offscreen") a.offscreen = true;
        else if (k == "--vessel-heat") a.vessel_mode = "heat";
        else if (k == "--vessel-mode") value(a.vessel_mode);
        else if (k == "--vessel-3d") value(a.vessel_3d);
        else if (k == "--vessel-view") value(a.vessel_view);
        else if (k == "--vessel-depth") value(a.vessel_depth);
        else if (k == "--vessel-spin") value(v), a.vessel_spin = std::stod(v);
        else if (k == "--orbit-side") a.orbit_side = true;
        else if (k == "--map-camera") value(a.map_camera);
        else if (k == "--map-report") value(a.map_report);
        else if (k == "--demo-cameras") value(v), a.demo_cameras = std::stoi(v);
        else if (k == "--orbit-system") a.orbit_system = true;
        else if (k == "--no-audio") a.no_audio = true;
        else if (k == "--bench-anim") a.bench_anim = true;
        else if (k == "--layer-cache") value(a.layer_cache);
        else if (k == "--splash") a.splash = true;
        else if (k == "--splash-state") value(a.splash_state);
        else throw std::runtime_error("unknown option " + k);
    }
    return true;
}

/// CPU time of this thread, in seconds: tells waiting (vsync / page flip) from work inside present.
double thread_cpu() {
#if defined(_WIN32)
    FILETIME created, exited, kernel, user;  // 100 ns units
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
    auto ticks = [](const FILETIME& f) { return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return static_cast<double>(ticks(kernel) + ticks(user)) * 1e-7;
#else
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
#endif
}

/// Where frames go: an SDL window (GPU renderer when available; kmsdrm on the Pi console), the Linux
/// framebuffer, or memory only. The last two use SDL's software renderer on an ARGB8888 surface.
/// Output "auto" (the Pi service) tries the GPU through SDL first and falls back to the framebuffer when SDL
/// cannot open the display or only offers a software renderer: measured on the Pi 4 at 2520x1680, the V3D GPU
/// draws a frame in 4.5 ms against 37 ms in software (present 6 ms against 9 ms).
class Output {
public:
    Output(const Config& cfg, const Args& args, int want_w, int want_h) {
        const char* env = std::getenv("KSPHMI_OUTPUT");
        std::string output = env && *env ? env : cfg.display.output;
        bool offscreen = args.offscreen || !args.screenshot.empty();
#if !defined(__linux__)
        // The framebuffer is the Pi's (Linux /dev/fb0): elsewhere "fbdev" and "auto" draw through SDL.
        if (!offscreen && output == "fbdev" && !args.windowed) {
            log::warning(LOG, "fbdev output needs Linux, using SDL");
            output = "sdl";
        }
#endif
        if (!offscreen && output == "auto" && !args.windowed) {
            std::string why;
            if (open_sdl(cfg, args, want_w, want_h, true, why)) return;
            close_sdl();
#if defined(__linux__)
            log::warning(LOG, "GPU output unavailable (" + why + "), using the framebuffer");
            output = "fbdev";
#else
            log::warning(LOG, "GPU output unavailable (" + why + "), using SDL's software renderer");
            output = "sdl";
#endif
        }
#if defined(__EMSCRIPTEN__)
        // A web page (docs/hmi.rst "HMI in the browser"): software frames copied to the page's canvas, page input
        // as SDL events. Node tests have no page: they draw off-screen.
        if (!offscreen && web::page()) {
            if (SDL_InitSubSystem(SDL_INIT_EVENTS) != 0) throw std::runtime_error(std::string("SDL events: ") + SDL_GetError());
            if (want_w <= 0 || want_h <= 0) want_w = 1280, want_h = 800;
            surface_ = SDL_CreateRGBSurfaceWithFormat(0, want_w, want_h, 32, SDL_PIXELFORMAT_ARGB8888);
            if (!surface_) throw std::runtime_error(std::string("SDL surface: ") + SDL_GetError());
            renderer_ = SDL_CreateSoftwareRenderer(surface_);
            if (!renderer_) throw std::runtime_error(std::string("software renderer: ") + SDL_GetError());
            w_ = want_w, h_ = want_h, web_ = true;
            kind_ = "web canvas";
            return;
        }
        offscreen = true;
#endif
        if (offscreen || (output == "fbdev" && !args.windowed)) {
            if (!offscreen) {
                fb_ = std::make_unique<Framebuffer>(cfg.display.fbdev);
                want_w = fb_->width(), want_h = fb_->height();
                kind_ = "fbdev " + cfg.display.fbdev + " " + std::to_string(fb_->bits_per_pixel()) + " bpp";
            } else {
                if (want_w <= 0 || want_h <= 0) want_w = 1280, want_h = 800;
                kind_ = "off-screen";
            }
            surface_ = SDL_CreateRGBSurfaceWithFormat(0, want_w, want_h, 32, SDL_PIXELFORMAT_ARGB8888);
            if (!surface_) throw std::runtime_error(std::string("SDL surface: ") + SDL_GetError());
            renderer_ = SDL_CreateSoftwareRenderer(surface_);
            if (!renderer_) throw std::runtime_error(std::string("software renderer: ") + SDL_GetError());
            w_ = want_w, h_ = want_h;
            return;
        }
        std::string why;
        if (!open_sdl(cfg, args, want_w, want_h, false, why)) throw std::runtime_error(why);
    }

    ~Output() {
        close_sdl();
        if (surface_) SDL_FreeSurface(surface_);
    }

    void repaint_all() {
        if (fb_) fb_->repaint_all();
    }

    void present() {
        if (window_) {
            if (inset_.any()) fill_margins();
            SDL_RenderPresent(renderer_);
        }
        else {
            // The CPU surface must include every queued software-renderer command before scanout.
            if (SDL_RenderFlush(renderer_) != 0)
                throw std::runtime_error(std::string("software renderer flush: ") + SDL_GetError());
            if (fb_) fb_->write(surface_);
            if (web_) web::blit(surface_);
        }
    }

    bool screenshot(const std::string& path) {
        if (surface_) return SDL_RenderFlush(renderer_) == 0 && save_png(surface_, path);
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w_, h_, 32, SDL_PIXELFORMAT_ARGB8888);
        bool ok = s && SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch) == 0 &&
                  save_png(s, path);
        if (s) SDL_FreeSurface(s);
        return ok;
    }

    /// Re-reads the renderer's pixel size and the safe area after a window or display change; true when the
    /// canvas size or position differs. The canvas (w(), h()) is the drawable minus the safe-area insets.
    bool refresh_size() {
        if (!window_) return false;
        return measure();
    }

    /// True when the platform's safe area moved since the last refresh_size() (iOS: a rotation between the two
    /// landscape orientations keeps the window size, so no SIZE_CHANGED arrives). Always false elsewhere.
    bool safe_area_moved() const { return window_ && safe_insets() != asked_; }

    /// Window coordinates of a mouse event -> canvas pixels (HiDPI: the renderer has more pixels than points;
    /// the canvas starts at the safe area's top-left corner).
    std::pair<int, int> to_canvas(int x, int y) const {
        if (!window_) return {x, y};
        int ww = 0, wh = 0;
        SDL_GetWindowSize(window_, &ww, &wh);
        if (ww <= 0 || wh <= 0) return {x, y};
        return {int(std::lround(double(x) * dw_ / ww)) - inset_.left,
                int(std::lround(double(y) * dh_ / wh)) - inset_.top};
    }
    /// A finger's normalized position (0..1 over the window, SDL_TouchFingerEvent) -> canvas pixels.
    std::pair<int, int> finger_to_canvas(float nx, float ny) const {
        int ww = w_, wh = h_;
        if (window_) SDL_GetWindowSize(window_, &ww, &wh);
        const auto [x, y] = finger_to_window(nx, ny, ww, wh);
        return to_canvas(x, y);
    }
    /// A full-screen HMI hides the cursor; moving the mouse shows it until CURSOR_IDLE seconds pass without motion.
    static constexpr double CURSOR_IDLE = 3.0;
    void cursor_moved(double now) {
        cursor_at_ = now;
        if (hide_cursor_ && !cursor_shown_) SDL_ShowCursor(SDL_ENABLE), cursor_shown_ = true;
    }
    void cursor_tick(double now) {
        if (hide_cursor_ && cursor_shown_ && now - cursor_at_ > CURSOR_IDLE) SDL_ShowCursor(SDL_DISABLE), cursor_shown_ = false;
    }

    SDL_Renderer* renderer() const { return renderer_; }
    bool video() const { return video_; }
    /// A web page's canvas: no SDL video, but page input arrives as SDL events.
    bool web() const { return web_; }
    bool accelerated() const { return accelerated_; }
    int w() const { return w_; }
    int h() const { return h_; }
    const std::string& kind() const { return kind_; }

private:
    /// SDL window + renderer. need_gpu: fail (instead of using SDL's software renderer) when no accelerated one exists.
    bool open_sdl(const Config& cfg, const Args& args, int want_w, int want_h, bool need_gpu, std::string& why) {
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) return why = std::string("SDL video: ") + SDL_GetError(), false;
        video_ = true;
        const int displays = SDL_GetNumVideoDisplays();
        const int monitor = monitor_index(cfg.display.monitor, displays);
        // --desktop shares the PC with the game, on the chosen monitor. A secondary monitor gets the whole of it
        // (full-screen desktop: no mode change, the game keeps its own screen); the primary one a plain window.
        // Under WSLg (./ci hmi sets KSPHMI_WSLG=1) a secondary monitor gets a plain window instead: WSLg
        // (2026-11-15, secondary monitor at 175% scale) showed nothing for full-screen, borderless or maximized
        // X11 windows; only a plain decorated window was visible. Its display bounds are physical pixels while
        // Windows places the window in logical units, so centering misses: anchor that window at the display
        // origin (exact) and let ./ci hmi pass that monitor's logical work area as --size.
        const char* wslg_env = std::getenv("KSPHMI_WSLG");
        const bool wslg = wslg_env && *wslg_env && std::string(wslg_env) != "0";
        SDL_Rect bounds{};
        const bool anchor = args.desktop && monitor != 0 && wslg && SDL_GetDisplayBounds(monitor, &bounds) == 0;
        const bool desktop_fill = args.desktop && monitor != 0 && !wslg;  // --desktop also sets windowed
        bool fullscreen = !args.desktop && cfg.display.fullscreen && !args.windowed;
        Uint32 flags = SDL_WINDOW_ALLOW_HIGHDPI;
        if (fullscreen) {
            flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            SDL_DisplayMode mode;
            if (SDL_GetDesktopDisplayMode(monitor, &mode) == 0) want_w = mode.w, want_h = mode.h;
        }
        if (desktop_fill) {
            flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            if (want_w <= 0 || want_h <= 0) want_w = 1280, want_h = 800;  // the window size before it fills
        }
        if (want_w <= 0 || want_h <= 0) {
            SDL_DisplayMode mode;
            if (fullscreen && SDL_GetDesktopDisplayMode(monitor, &mode) == 0) want_w = mode.w, want_h = mode.h;
            else want_w = 1280, want_h = 800;
        }
        log::info(LOG, fmt::str("display %d of %d (monitor %s)%s", monitor, displays, cfg.display.monitor.c_str(),
                                fullscreen ? ", full screen" : desktop_fill ? ", full-screen desktop" : ", window"));
        const int x = anchor ? bounds.x : SDL_WINDOWPOS_CENTERED_DISPLAY(monitor);
        const int y = anchor ? bounds.y : SDL_WINDOWPOS_CENTERED_DISPLAY(monitor);
        window_ = SDL_CreateWindow("KSP HMI", x, y, want_w, want_h, flags);
        if (!window_) return why = std::string("SDL window: ") + SDL_GetError(), false;
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
        if (!renderer_) {
            if (need_gpu) return why = std::string("no GPU renderer: ") + SDL_GetError(), false;
            log::warning(LOG, std::string("no GPU renderer (") + SDL_GetError() + "), using software");
            renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        }
        if (!renderer_) return why = std::string("SDL renderer: ") + SDL_GetError(), false;
        SDL_RendererInfo info;
        SDL_GetRendererInfo(renderer_, &info);
        accelerated_ = (info.flags & SDL_RENDERER_ACCELERATED) != 0;
        if (need_gpu && !accelerated_) return why = std::string("only a software renderer (") + info.name + ")", false;
        SDL_GetRendererOutputSize(renderer_, &w_, &h_);
        dw_ = w_, dh_ = h_;
        measure();
        if (fullscreen) SDL_ShowCursor(SDL_DISABLE), hide_cursor_ = true;
        kind_ = std::string("SDL ") + SDL_GetCurrentVideoDriver() + " / " + info.name;
        return true;
    }

    /// Drawable size and safe area (safearea.hpp) -> canvas size, and the renderer viewport at the insets' offset.
    /// Zero insets (every platform but iOS) never touch the viewport. SDL resets the viewport to the whole
    /// drawable on every SIZE_CHANGED, so a non-zero inset is applied again on each call. True when changed.
    bool measure() {
        int dw = 0, dh = 0;
        if (SDL_GetRendererOutputSize(renderer_, &dw, &dh) != 0 || dw <= 0 || dh <= 0) return false;
        asked_ = safe_insets();
        SafeInsets s = asked_;
        s.left = std::max(0, s.left), s.top = std::max(0, s.top);
        s.right = std::max(0, s.right), s.bottom = std::max(0, s.bottom);
        if (2 * (s.left + s.right) >= dw || 2 * (s.top + s.bottom) >= dh) {  // nonsense: keep the whole screen
            if (s.any()) log::warning(LOG, fmt::str("safe area insets %d %d %d %d ignored for a %dx%d drawable",
                                                    s.left, s.top, s.right, s.bottom, dw, dh));
            s = SafeInsets{};
        }
        const int w = dw - s.left - s.right, h = dh - s.top - s.bottom;
        const bool was_inset = inset_.any();
        const bool changed = w != w_ || h != h_ || s != inset_;
        if (s != inset_)
            log::info(LOG, fmt::str("safe area insets left %d top %d right %d bottom %d (drawable %dx%d)", s.left,
                                    s.top, s.right, s.bottom, dw, dh));
        dw_ = dw, dh_ = dh, w_ = w, h_ = h, inset_ = s;
        if (s.any()) {
            const SDL_Rect viewport{s.left, s.top, w, h};
            SDL_RenderSetViewport(renderer_, &viewport);
        } else if (was_inset) {
            SDL_RenderSetViewport(renderer_, nullptr);
        }
        return changed;
    }

    /// Black margins outside the safe area, drawn just before each present (the back buffer is undefined after
    /// a page flip). Leaves the viewport, clip, colour and blend mode as the Canvas set them.
    void fill_margins() {
        SDL_Rect viewport, clip;
        SDL_RenderGetViewport(renderer_, &viewport);
        const bool clipped = SDL_RenderIsClipEnabled(renderer_) == SDL_TRUE;
        SDL_RenderGetClipRect(renderer_, &clip);
        Uint8 r = 0, g = 0, b = 0, a = 0;
        SDL_GetRenderDrawColor(renderer_, &r, &g, &b, &a);
        SDL_BlendMode blend = SDL_BLENDMODE_NONE;
        SDL_GetRenderDrawBlendMode(renderer_, &blend);
        SDL_RenderSetViewport(renderer_, nullptr);
        SDL_RenderSetClipRect(renderer_, nullptr);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
        const SafeInsets& s = inset_;
        const SDL_Rect margins[] = {{0, 0, dw_, s.top}, {0, dh_ - s.bottom, dw_, s.bottom},
                                    {0, s.top, s.left, h_}, {dw_ - s.right, s.top, s.right, h_}};
        for (const SDL_Rect& m : margins)
            if (m.w > 0 && m.h > 0) SDL_RenderFillRect(renderer_, &m);
        SDL_RenderSetViewport(renderer_, &viewport);
        SDL_RenderSetClipRect(renderer_, clipped ? &clip : nullptr);
        SDL_SetRenderDrawColor(renderer_, r, g, b, a);
        SDL_SetRenderDrawBlendMode(renderer_, blend);
    }

    void close_sdl() {
        if (renderer_) gpu::forget(renderer_), SDL_DestroyRenderer(renderer_), renderer_ = nullptr;
        if (window_) SDL_DestroyWindow(window_), window_ = nullptr;
        if (video_) SDL_QuitSubSystem(SDL_INIT_VIDEO), video_ = false;
        accelerated_ = false;
    }

    std::unique_ptr<Framebuffer> fb_;
    SDL_Surface* surface_ = nullptr;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    bool video_ = false, accelerated_ = false, web_ = false;
    bool hide_cursor_ = false, cursor_shown_ = false;
    double cursor_at_ = -1e9;
    int w_ = 0, h_ = 0;    // the canvas: the drawable minus the safe-area insets
    int dw_ = 0, dh_ = 0;  // the whole drawable (window output size), SDL windows only
    SafeInsets inset_;     // applied insets (drawable pixels), zero except on iOS
    SafeInsets asked_;     // what the platform last reported, before sanity checks
    std::string kind_;
};

/// SDL key event -> Key. Letters and digits by key code (the character on the user's layout, as KSP's own key
/// bindings read them); , . / also by physical position, since some layouts need Shift for them.
KeyEvent key_event(const SDL_KeyboardEvent& k) {
    KeyEvent e;
    e.ctrl = (k.keysym.mod & KMOD_CTRL) != 0;
    e.alt = (k.keysym.mod & KMOD_ALT) != 0;
    const SDL_Keycode s = k.keysym.sym;
    const SDL_Scancode sc = k.keysym.scancode;
    if (s >= SDLK_0 && s <= SDLK_9) return e.key = Key::Digit, e.digit = int(s - SDLK_0), e;
    if (s >= SDLK_KP_1 && s <= SDLK_KP_9) return e.key = Key::Digit, e.digit = int(s - SDLK_KP_1) + 1, e;
    if (s == SDLK_KP_0) return e.key = Key::Digit, e.digit = 0, e;
    if (s == SDLK_COMMA || sc == SDL_SCANCODE_COMMA) return e.key = Key::Comma, e;
    if (s == SDLK_PERIOD || sc == SDL_SCANCODE_PERIOD) return e.key = Key::Period, e;
    if (s == SDLK_SLASH || sc == SDL_SCANCODE_SLASH) return e.key = Key::Slash, e;
    static const std::pair<SDL_Keycode, Key> keys[] = {
        {SDLK_ESCAPE, Key::Escape}, {SDLK_t, Key::T}, {SDLK_r, Key::R}, {SDLK_f, Key::F}, {SDLK_z, Key::Z},
        {SDLK_x, Key::X}, {SDLK_g, Key::G}, {SDLK_u, Key::U}, {SDLK_b, Key::B}, {SDLK_m, Key::M}, {SDLK_SPACE, Key::Space},
        {SDLK_BACKSPACE, Key::Backspace}, {SDLK_F5, Key::F5}, {SDLK_F9, Key::F9}, {SDLK_w, Key::W},
        {SDLK_s, Key::S}, {SDLK_a, Key::A}, {SDLK_d, Key::D}, {SDLK_q, Key::Q}, {SDLK_e, Key::E}, {SDLK_h, Key::H},
        {SDLK_n, Key::N}, {SDLK_i, Key::I}, {SDLK_k, Key::K}, {SDLK_j, Key::J}, {SDLK_l, Key::L},
        {SDLK_LSHIFT, Key::LeftShift}, {SDLK_LCTRL, Key::LeftCtrl},
        // Ctrl+"+" / Ctrl+"-": the "+" key of a Spanish layout, "=" (Shift: "+") of a US one, the keypad
        {SDLK_PLUS, Key::Plus}, {SDLK_EQUALS, Key::Plus}, {SDLK_KP_PLUS, Key::Plus}, {SDLK_MINUS, Key::Minus},
        {SDLK_KP_MINUS, Key::Minus}, {SDLK_RETURN, Key::Enter}, {SDLK_KP_ENTER, Key::Enter},
        {SDLK_KP_PERIOD, Key::Period}};
    for (const auto& [code, key] : keys)
        if (s == code) return e.key = key, e;
    return e;
}

std::unique_ptr<Source> make_source(const Config& cfg, const Args& args) {
    if (args.demo || cfg.source == "demo") {
        if (!args.map_report.empty()) {
            std::ifstream in(args.map_report, std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            std::string why = in ? "" : "cannot read it";
            if (why.empty() && !set_demo_map_text(text.str(), &why)) why = why.empty() ? "does not parse" : why;
            if (!why.empty()) log::warning(LOG, "--map-report " + args.map_report + ": " + why + ", using the fixture");
        }
        auto demo = std::make_unique<DemoSource>(cfg.demo.speed, cfg.krpc.rate_hz);
        demo->eva = args.demo_eva;
        demo->tracking = args.demo_tracking;
        demo->descent = args.demo_descent;
        return demo;
    }
    KrpcSource::Options o;
    o.address = cfg.krpc.address;
    o.rpc_port = cfg.krpc.rpc_port;
    o.stream_port = cfg.krpc.stream_port;
    o.rate_hz = cfg.krpc.rate_hz;
    o.retry_seconds = cfg.krpc.retry_seconds;
    o.discovery = cfg.krpc.discovery && args.address.empty();
    o.prefer_mac = cfg.krpc.prefer_mac;
    // KSP 2 Redux (docs/hmi.rst "KSP 2 Redux source"): config source, or KSPHMI_SOURCE for older Pi drop-ins.
    const char* env = std::getenv("KSPHMI_SOURCE");
    const std::string mode = env && *env ? env : cfg.source;
    auto game = [o, mode]() -> std::unique_ptr<Source> {
        if (mode == "redux" || mode == "auto") return std::make_unique<ReduxSource>(o, mode == "auto");
        return std::make_unique<KrpcSource>(o);
    };
    // The Pi screen: GAME or SIMULATOR, chosen live on kspsim's control page (sourceswitch.hpp). An explicit
    // --address (tests, screenshots) or no control file (desktops) keeps the plain game source.
    const std::string control = args.address.empty() ? screen_source_file() : "";
    if (control.empty()) return game();
    const KrpcSource::Options sim = simulator_options(o);
    return std::make_unique<SwitchSource>(
        [game, sim](ScreenTarget t) -> std::unique_ptr<Source> {
            if (t == ScreenTarget::Sim) return std::make_unique<KrpcSource>(sim);
            return game();
        },
        control, screen_applied_file(control));
}

/// --splash: before any settings, network or SDL video; --screenshot saves the same picture off-screen instead.
int splash(const Args& args) {
#if !defined(__linux__)
    if (args.screenshot.empty())
        throw std::runtime_error("--splash animates the Pi's framebuffer (Linux /dev/fb0), not available here; "
                                 "--splash --screenshot FILE still saves its picture");
#endif
    if (SDL_Init(0) != 0) throw std::runtime_error(std::string("SDL_Init: ") + SDL_GetError());
    int code = 0;
    if (args.screenshot.empty()) {
        const char* dev = std::getenv("KSPHMI_FBDEV");
        code = run_splash(dev && *dev ? dev : "/dev/fb0");
    } else {
        int w = 1280, h = 800;
        size_t x = args.size.find_first_of("xX");
        if (x != std::string::npos) w = std::stoi(args.size.substr(0, x)), h = std::stoi(args.size.substr(x + 1));
        SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        SDL_Renderer* r = s ? SDL_CreateSoftwareRenderer(s) : nullptr;
        if (!r) throw std::runtime_error(std::string("software renderer: ") + SDL_GetError());
        SDL_DestroyRenderer(r);  // only proves the surface works; SplashPainter owns its renderer
        {
            const BootView view = boot_view(boot_demo_inputs(args.splash_state.empty() ? "system" : args.splash_state,
                                                             w, h));
            SplashPainter painter(s);
            painter.draw(view, SplashAnim{view.progress, view.done ? 0.9 : 0.0, 1.0});
        }
        code = save_png(s, args.screenshot) ? 0 : 1;
        SDL_FreeSurface(s);
    }
    TTF_Quit();
    SDL_Quit();
    return code;
}

int run(int argc, char** argv) {
    Args args;
    try {
        parse(argc, argv, args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ksphmi: %s\n", e.what());
        usage(stderr);
        return 2;
    }
    if (args.splash) return splash(args);
    Config cfg = load_config(args.config);
    if (!args.skin.empty()) cfg.display.skin = args.skin;
    if (!args.monitor.empty()) {
        if (!valid_monitor(args.monitor)) throw std::runtime_error("--monitor must be auto or a display index");
        cfg.display.monitor = args.monitor;
    }
    if (!args.address.empty()) cfg.krpc.address = args.address;  // one place: the source and the waiting screen
    int want_w = 0, want_h = 0;
    if (!args.size.empty()) {
        size_t x = args.size.find_first_of("xX");
        if (x == std::string::npos) throw std::runtime_error("--size must look like 1920x1080");
        want_w = std::stoi(args.size.substr(0, x)), want_h = std::stoi(args.size.substr(x + 1));
    }
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
#ifdef SIGUSR1
    std::signal(SIGUSR1, on_shot_signal);
#endif
#ifdef SIGUSR2
    std::signal(SIGUSR2, on_audio_dump_signal);
#endif
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    // Touch screens are read as fingers (touchinput.hpp): SDL must not also turn them into mouse clicks.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    if (SDL_Init(0) != 0) throw std::runtime_error(std::string("SDL_Init: ") + SDL_GetError());

    // Boot hand-over: the splash (ksphmi-splash.service) draws until this file exists; it is written after the
    // first presented frame. Only the real screen announces itself, never a window, a screenshot or a benchmark,
    // and only on Linux: the boot splash is a Linux framebuffer service (the Pi), absent on macOS or a PC.
#if defined(__linux__)
    const bool announce = !args.bench && args.screenshot.empty() && !args.offscreen && !args.windowed;
#else
    const bool announce = false;
#endif
    if (announce) remove_ready_file();
    // The boot intro video (ksphmi-splash.service, mpv on DRM) holds DRM master on its last frame: wait for its end
    // and make mpv quit before SDL video opens the display. Bounded; any failure is logged and the HMI goes on.
    if (announce && !args.desktop) finish_boot_intro();
    std::unique_ptr<Source> source;
    if (!args.bench) source = make_source(cfg, args);
    log::info(LOG, fmt::str("ksphmi %s build %s (C++), source %s, settings %s", KSPHMI_VERSION, build_id(),
                            source ? source->name() : "bench",
                            cfg.loaded.empty() ? "defaults" : cfg.loaded.front().c_str()));
    if (source) source->start();
    // The CAMERAS scene's feed (camerafeed.hpp): synthetic with a demo, else the plugin's camera channel on the game
    // PC (the kRPC link's address), connected only while the scene shows.
    std::unique_ptr<CameraFeed> cameras;
    if (source && (args.demo || cfg.source == "demo")) {
        cameras = std::make_unique<DemoCameraFeed>(args.demo_cameras, cfg.cameras.width, cfg.cameras.height);
    } else if (source) {
        CameraFeedOptions co;
        co.port = cfg.cameras.port, co.fps = cfg.cameras.fps, co.width = cfg.cameras.width, co.height = cfg.cameras.height;
        Source* link = source.get();
        cameras = std::make_unique<TcpCameraFeed>([link] { return link->game_address(); }, co);
    }
    int code = 0;
    {
        Output out(cfg, args, want_w, want_h);
        if (!args.size.empty() && out.video() && !args.windowed)
            log::warning(LOG, "--size ignored: a real screen uses its native resolution");
        // Canvas and Display are sized for the screen: rebuilt when the window or display changes size.
        std::unique_ptr<Canvas> canvas;
        std::unique_ptr<Display> display;
        std::string key_skin;  // Ctrl+1 through Ctrl+5 on the keyboard; survives a rebuild for a new screen size
        // Cockpit audio (docs/hmi.rst "Audio"): never for screenshots, benchmarks or off-screen frames. The director
        // turns each frame into cues; the frame loop only queues them, the SDL audio callback mixes.
        AudioConfig audio_cfg = cfg.audio;
        if (args.no_audio || args.bench || !args.screenshot.empty() || args.offscreen) audio_cfg.enabled = false;
#if defined(__EMSCRIPTEN__)
        audio_cfg.enabled = false;  // the browser build has no cockpit sounds (SDL audio from a pthread)
#endif
        AudioOut audio(audio_cfg);
        AudioDirector director;
        Keyboard keyboard;     // the HMI keyboard as a remote KSP keyboard (keyboard.hpp)
        // Ctrl+0 / numpad 0 step the VESSEL drawing's modes: REAL, WIRE, FUEL, HEAT, STATE (kept across rebuilds).
        VesselMode vessel_mode = VesselMode::Real;
        VesselMode vessel_before_real = VesselMode::Wire;  // where Ctrl+"." / numpad "." return from REAL
        if (!args.vessel_mode.empty()) {
            if (const auto m = parse_vessel_mode(args.vessel_mode)) vessel_mode = *m;
            else if (args.vessel_mode == "stage" || args.vessel_mode == "STAGE")  // the STAGE colours went 2026-12-04
                log::warning(LOG, "VESSEL mode 'stage' no longer exists (REAL, WIRE, FUEL, HEAT, STATE), using real");
            else log::warning(LOG, "unknown VESSEL mode '" + args.vessel_mode + "', using real");
        }
        bool orbit_side = args.orbit_side, orbit_system = args.orbit_system;  // Ctrl+8 / Ctrl+9: ORBIT views
        // Ctrl+7 / numpad Enter: FUEL / HEAT / STATE as the 3D model or the wireframe (kept across rebuilds).
        bool vessel_view_3d = (args.vessel_view.empty() ? cfg.display.vessel_view : args.vessel_view) != "wire";
        // The flight scene (Ctrl+"+" / Ctrl+"-", or a tab click): kept across screen rebuilds, like the skin.
        const std::string scene_name = args.flight_scene.empty() ? cfg.display.flight_scene : args.flight_scene;
        FlightScene scene = parse_flight_scene(scene_name).value_or(FlightScene::Instruments);
        SceneRemote scene_remote, side_remote, system_remote, vessel_remote, skin_remote;  // the numpad remote's counts
        SceneRemote map_remote, focus_remote;  // numpad 6 / 7: MAP VIEW's FOLLOW GAME / FREE and focus
        SceneRemote real_remote;               // numpad ".": the VESSEL drawing's REAL mode and back
        SceneRemote view_remote;               // numpad Enter: the VESSEL 3D switch (Ctrl+7 outside MAP VIEW)
        MapControl map_control;  // the MAP VIEW camera (kept across screen rebuilds, like the skin)
        if (!args.map_camera.empty() && !map_control.configure(args.map_camera))
            log::warning(LOG, "unknown --map-camera '" + args.map_camera + "', following the game");
        bool map_dragging = false;  // a drag that started on the MAP VIEW turns its camera
        int map_drag_x = 0, map_drag_y = 0, touch_fingers = 0;
        // Touch screens (touchinput.hpp): the primary finger acts as the left button. Each panel is logged once, at
        // start or when it first appears (SDL's evdev backend adds hot-plugged panels through udev by itself).
        TouchPointer touch;
        std::set<SDL_TouchID> touch_known;
        double touch_scanned_at = -1e9;
        auto touch_kind = [](SDL_TouchID id) {
            switch (SDL_GetTouchDeviceType(id)) {
                case SDL_TOUCH_DEVICE_DIRECT: return TouchKind::Direct;
                case SDL_TOUCH_DEVICE_INDIRECT_ABSOLUTE: return TouchKind::IndirectAbsolute;
                case SDL_TOUCH_DEVICE_INDIRECT_RELATIVE: return TouchKind::IndirectRelative;
                default: return TouchKind::Invalid;
            }
        };
        auto scan_touch = [&] {
            touch_scanned_at = monotonic();
            for (int i = 0, n = SDL_GetNumTouchDevices(); i < n; ++i) {
                const SDL_TouchID id = SDL_GetTouchDevice(i);
                if (!id || !touch_known.insert(id).second) continue;
#if SDL_VERSION_ATLEAST(2, 0, 22)
                const char* name = SDL_GetTouchName(i);
#else
                const char* name = nullptr;
#endif
                const TouchKind kind = touch_kind(id);
                if (kind == TouchKind::Direct) touch.note_screen();
                log::info(LOG, fmt::str("touch device: %s (id %lld)%s", name && *name ? name : "unnamed",
                                        static_cast<long long>(id), kind == TouchKind::Direct ? "" : ", not a screen"));
            }
        };
        double map_input_at = -1e9;  // last camera input
        std::shared_ptr<const CameraFeedState> camera_state_drawn;  // the CAMERAS feed state of the last full frame
        double camera_drawn_at = -1e9;
        if (!parse_flight_scene(scene_name)) log::warning(LOG, "unknown flight scene '" + scene_name + "', using instruments");
        CockpitInput cockpit_input;  // clicks on the cockpit panel: armed STAGE, open guards, sent/rejected lamps
        MechJebInput mechjeb_input;  // the MechJeb scene: page (kept while the HMI runs), ARM, keypad, sent/rejected
        if (const auto page = mj_page_named(args.mechjeb_page)) mechjeb_input.set_page(*page);
        else if (!args.mechjeb_page.empty())
            log::warning(LOG, "unknown MechJeb page '" + args.mechjeb_page + "', using the menu");
        std::shared_ptr<const Snapshot> shown;  // the snapshot on screen: what a click acts on
        auto build_view = [&] {
            display.reset();
            canvas.reset();
            canvas = std::make_unique<Canvas>(out.renderer(), out.w(), out.h(), out.accelerated());
            display = std::make_unique<Display>(cfg, *canvas);
            display->choose_skin(key_skin);
            display->set_vessel_mode(vessel_mode);
            display->hold_vessel_spin(args.vessel_spin);
            {
                const std::string mode3d = args.vessel_3d.empty() ? cfg.display.vessel_3d : args.vessel_3d;
                const bool allowed = mode3d == "on" || (mode3d != "off" && out.accelerated());
                display->set_vessel_3d_allowed(allowed);
                display->set_vessel_view_3d(vessel_view_3d);
                const std::string depth = args.vessel_depth.empty() ? cfg.display.vessel_depth : args.vessel_depth;
                display->set_vessel_depth_buffer(depth != "painter");
                log::info(LOG, fmt::str("VESSEL 3D view: %s (%s, %s), shown first: %s", allowed ? "available" : "off",
                                        mode3d.c_str(), depth != "painter" ? "z-buffer" : "painter's sort",
                                        vessel_view_3d ? "3D" : "wireframe"));
            }
            display->orbit_side = orbit_side, display->orbit_system = orbit_system;
            display->set_flight_scene(scene);
            display->set_cockpit_input(&cockpit_input);
            display->set_mechjeb_input(&mechjeb_input);
            display->set_map_control(&map_control);
            log::info(LOG, fmt::str("screen %dx%d (%s)", out.w(), out.h(), out.kind().c_str()));
            const std::string mode = args.layer_cache.empty() ? cfg.display.layer_cache : args.layer_cache;
            const bool want = mode == "on" || (mode != "off" && out.accelerated());
            const bool on = display->set_layer_cache(want);
            log::info(LOG, fmt::str("layer cache: %s (%s%s)", on ? "on" : "off", mode.c_str(),
                                    want && !on ? ", no render targets" : ""));
        };
        build_view();
        if (out.video()) scan_touch();
        const int fps = std::max(1, args.fps ? args.fps : cfg.display.fps);
        const double frame = 1.0 / fps;
        const double deadline = monotonic() + args.seconds;
        std::shared_ptr<const Snapshot> last;
        double draw_ms = 0, present_ms = 0, present_cpu_ms = 0, perf_since = monotonic();
        double ready_at = -1;  // when the ready file was written; one full repaint follows a second later
        bool repainted = false;
        double full_ms = 0, anim_ms = 0;  // draw time split: full (cached layer) frames, NavBall-only frames
        int frames = 0, full_frames = 0, anim_frames = 0;
        DemoSource bench_source;
        const auto bench_snap = std::make_shared<const Snapshot>(bench_source.sample(0));
        // --bench-anim turns the attitude 1.5 degrees per frame around a tilted axis; the sample never changes.
        auto bench_attitude = [](int i) { return attitude(10 + 20 * std::sin(i * .05), i * 1.5, 15 * std::cos(i * .03)); };
        if (args.bench) {  // warm-up frame: fonts, label atlas and lighting are built once, outside the timing
            if (args.bench_anim) display->navball().hold = bench_attitude(0);
            display->draw(*bench_snap, monotonic());
            if (args.bench_anim) last = bench_snap;
            out.present();
        }
        auto send = [&](const std::vector<Command>& commands) {
            if (source)
                for (const Command& c : commands) source->command(c);
        };
        // A new flight scene: whatever the panel held, armed or opened is released first.
        auto set_scene = [&](FlightScene next) {
            if (next == scene) return;
            send(cockpit_input.reset());
            mechjeb_input.reset();
            scene = next;
            display->set_flight_scene(scene);
            log::info(LOG, std::string("flight scene: ") + flight_scene_name(scene));
            last = nullptr;  // redraw now
        };
        // Apply what a key asked for: game commands to the source (its own thread sends them), skin, quit.
        auto apply_keys = [&](const KeyResult& r) {
#if !defined(__EMSCRIPTEN__)
            if (r.quit) quit_signal = 1;  // a web page has nothing to quit to: Esc only closes what is open
#endif
            send(r.commands);
            if (r.toggle_mute) log::info(LOG, audio.toggle_mute() ? "audio: muted (Ctrl+M)" : "audio: unmuted (Ctrl+M)");
            if (r.flight_scene) set_scene(step_scene(scene, r.flight_scene));
            auto toggle_orbit = [&](bool& flag, bool side) {
                flag = !flag;
                (side ? display->orbit_side : display->orbit_system) = flag;
                log::info(LOG, std::string("ORBIT ") + (side ? "side view" : "system zoom") + (flag ? " on" : " off"));
                last = nullptr;  // redraw now
            };
            if (r.orbit_side) toggle_orbit(orbit_side, true);
            if (r.orbit_system) toggle_orbit(orbit_system, false);
            // Ctrl+7 is MAP VIEW's focus on that scene, the next camera on CAMERAS (Ctrl+6 the previous one) and the
            // VESSEL 3D / wire switch everywhere else.
            const bool on_cameras = scene == FlightScene::Cameras;
            const bool vessel_view = r.vessel_view && scene != FlightScene::Map && !on_cameras;
            const int map_focus = scene == FlightScene::Map ? r.map_focus : 0;
            if (on_cameras && (r.map_follow || r.map_focus)) {
                const int n = r.map_focus - (r.map_follow ? 1 : 0) - r.camera_back;
                if (cameras && n) cameras->step(n);
                log::info(LOG, fmt::str("CAMERAS: camera %+d", n));
                last = nullptr;  // redraw now
            } else if (r.map_follow || map_focus) {
                if (r.map_follow) map_control.toggle_mode();
                for (int i = 0; i < map_focus; ++i) map_control.next_focus();
                log::info(LOG, std::string("MAP VIEW camera: ") +
                                   (map_control.mode() == MapControl::Mode::Follow ? "follow game" : "free"));
                map_input_at = monotonic();
                last = nullptr;  // redraw now
            }
            if (r.vessel_mode || r.vessel_pick || r.vessel_real) {
                vessel_mode = r.vessel_pick ? static_cast<VesselMode>(std::clamp(*r.vessel_pick, 0, VESSEL_MODES - 1))
                                            : step_vessel_mode(vessel_mode, r.vessel_mode);
                for (int i = 0; i < r.vessel_real; ++i) {  // each press: REAL, or back to the mode before it
                    if (vessel_mode != VesselMode::Real) vessel_before_real = vessel_mode, vessel_mode = VesselMode::Real;
                    else vessel_mode = vessel_before_real;
                }
                display->set_vessel_mode(vessel_mode);
                log::info(LOG, std::string("VESSEL mode: ") + vessel_mode_name(vessel_mode));
                last = nullptr;  // redraw now
            }
            if (vessel_view && vessel_mode_plain(vessel_mode)) {
                // REAL is always the 3D model and WIRE always lines: the switch (its lamp dark) waits for a data mode.
                log::info(LOG, std::string("VESSEL view: 3D switch ignored in ") + vessel_mode_name(vessel_mode) +
                                   " (it applies to FUEL / HEAT / STATE)");
            } else if (vessel_view) {
                vessel_view_3d = !vessel_view_3d;
                display->set_vessel_view_3d(vessel_view_3d);
                log::info(LOG, std::string("VESSEL view: ") + (vessel_view_3d ? "3D" : "wireframe"));
                last = nullptr;  // redraw now
            }
            if (!r.skin.empty()) {
                key_skin = r.skin;
                display->choose_skin(key_skin);
                last = nullptr;  // redraw now in the chosen skin
            }
        };
        // A press at canvas (x, y): the left mouse button, a touch screen's primary finger, or a right click (which
        // only steps a MechJeb - / + by ten; user, 2026-11-17: Shift would also ramp the throttle). A click on the
        // cockpit panel acts like the control's KSP key: same Command, same queue.
        auto pointer_down = [&](int x, int y, bool right, double tick) {
            // A contract popup takes a click on itself only, to dismiss it (contractpopup.hpp).
            if (display->popup_hit(x, y)) {
                log::info(LOG, "click: contract popup dismissed");
                display->dismiss_popup(tick);
                last = nullptr;
                return;
            }
            // A ribbon tab, with its taller click area (R-011): the same scene change as the tab itself.
            if (const auto tab = right ? std::nullopt : display->ribbon_tab_hit(x, y)) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(*tab));
                set_scene(*tab);
                last = nullptr;
                return;
            }
            std::optional<MjControl> mj = display->mechjeb_hit(x, y);
            if (mj && right && mj->kind != MjControl::Minus && mj->kind != MjControl::Plus) mj.reset();
            if (mj && shown) {
                const MechJebPress press = mechjeb_input.press(*mj, *shown, tick, right);
                log::info(LOG, "click: mechjeb " + mj->id());
                send(press.commands);
                if (press.scene) set_scene(*press.scene);
                last = nullptr;
            }
            if (const auto step = right ? std::nullopt : display->scene_step_hit(x, y)) {
                const FlightScene next = step_scene(scene, *step);
                log::info(LOG, std::string("click: scene indicator ") + flight_scene_name(next));
                set_scene(next);
                last = nullptr;
                return;
            }
            // INSTRUMENTS' button rows act like COCKPIT's controls (R-010): same Command, same queue.
            if (const auto ib = right ? std::nullopt : display->instruments_hit(x, y)) {
                if (shown) {
                    const CockpitPress press = cockpit_input.press(*ib, *shown, tick);
                    log::info(LOG, std::string("click: instruments ") + ctl_legend(*ib));
                    send(press.commands);
                }
                last = nullptr;
                return;
            }
            if (const auto oh = right ? std::nullopt : display->orbit_hit(x, y)) {
                if (oh->kind == OrbitHit::Tab) {
                    log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(oh->index)));
                    set_scene(static_cast<FlightScene>(oh->index));
                } else {
                    KeyResult r;
                    (oh->kind == OrbitHit::Side ? r.orbit_side : r.orbit_system) = true;
                    apply_keys(r);
                }
                last = nullptr;
            }
            if (const auto vh = right ? std::nullopt : display->vessel_hit(x, y)) {
                if (vh->kind == VesselHit::Tab) {
                    log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(vh->index)));
                    set_scene(static_cast<FlightScene>(vh->index));
                } else if (vh->kind == VesselHit::View) {
                    KeyResult r;
                    r.vessel_view = true;  // the 3D switch (Ctrl+7)
                    apply_keys(r);
                } else if (vh->index != static_cast<int>(display->vessel_mode())) {
                    KeyResult r;
                    r.vessel_pick = vh->index;  // a mode button: that mode (Ctrl+0 steps)
                    apply_keys(r);
                }
                last = nullptr;
            }
            if (const auto mh = right ? std::nullopt : display->map_hit(x, y)) {
                switch (mh->kind) {
                    case MapHit::Tab:
                        log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(mh->index)));
                        set_scene(static_cast<FlightScene>(mh->index));
                        break;
                    case MapHit::View: map_dragging = true, map_drag_x = x, map_drag_y = y; break;
                    case MapHit::Follow: map_control.set_mode(MapControl::Mode::Follow); break;
                    case MapHit::Free: map_control.set_mode(MapControl::Mode::Free); break;
                    case MapHit::Focus: map_control.next_focus(); break;
                    case MapHit::Reset: map_control.reset(); break;
                    case MapHit::ZoomIn: map_control.zoom(1.5); break;
                    case MapHit::ZoomOut: map_control.zoom(1 / 1.5); break;
                }
                if (mh->kind != MapHit::View && mh->kind != MapHit::Tab)
                    log::info(LOG, std::string("click: map ") + (map_control.mode() == MapControl::Mode::Follow ? "follow game" : "free"));
                map_input_at = tick;
                last = nullptr;
            }
            if (const auto cm = right ? std::nullopt : display->cameras_hit(x, y)) {
                if (cm->kind == CamerasHit::Tab) {
                    log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(cm->index)));
                    set_scene(static_cast<FlightScene>(cm->index));
                } else if (cameras) {
                    if (cm->kind == CamerasHit::Pick) cameras->pick(cm->index);
                    else cameras->step(cm->kind == CamerasHit::Prev ? -1 : 1);
                    log::info(LOG, std::string("click: camera ") + (cm->kind == CamerasHit::Pick ? fmt::str("%d", cm->index + 1)
                                                                      : cm->kind == CamerasHit::Prev ? "previous" : "next"));
                }
                last = nullptr;
            }
            if (const auto dh = right ? std::nullopt : display->docking_hit(x, y)) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(dh->index)));
                set_scene(static_cast<FlightScene>(dh->index));
                last = nullptr;
            }
            if (const auto ch = right ? std::nullopt : display->contracts_hit(x, y)) {
                if (ch->kind == ContractsHit::Tab) {
                    log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(ch->index)));
                    set_scene(static_cast<FlightScene>(ch->index));
                } else {
                    display->next_contracts_page();
                }
                last = nullptr;
            }
            const std::optional<Ctl> hit = right ? std::nullopt : display->cockpit_hit(x, y);
            if (hit && shown) {
                const CockpitPress press = cockpit_input.press(*hit, *shown, tick);
                log::info(LOG, std::string("click: ") + ctl_legend(*hit));
                send(press.commands);
                if (press.scene) set_scene(*press.scene);
                last = nullptr;  // show the pressed state now
            }
        };
        // The left button or the primary finger moved to canvas (x, y): a drag that started on MAP VIEW turns its
        // camera (not while a second finger pinches).
        auto pointer_drag = [&](int x, int y, double tick) {
            if (map_dragging && display->map_shown() && touch_fingers < 2) {
                map_control.drag(x - map_drag_x, y - map_drag_y, map_scene_layout(display->canvas()).viewport.h);
                map_drag_x = x, map_drag_y = y;
                map_input_at = tick;
            }
        };
        auto pointer_up = [&](double tick) {
            map_dragging = false;
            const auto released = cockpit_input.release(tick);
            if (!released.empty()) send(released), last = nullptr;
        };
        // iOS ends an app that renders in the background: between SDL_APP_WILLENTERBACKGROUND and
        // SDL_APP_DIDENTERFOREGROUND nothing is drawn or presented. The event pump keeps running and the
        // telemetry source keeps its own thread and reconnect logic. Other platforms never send these events.
        bool background = false;
        for (int i = 0; !quit_signal; ++i) {
            double tick = monotonic();
            if (out.video() || out.web()) {
                if (out.web()) web::pump_input();
                SDL_Event ev;
                bool resized = false, reset = false;
                while (SDL_PollEvent(&ev)) {
                    // Keys (keyboard.hpp): KSP's default flight keys go to the game, Ctrl+1 through Ctrl+5 pick the
                    // skin, Esc quits. Auto-repeat is not a new press.
                    if (ev.type == SDL_QUIT)
                        quit_signal = 1;
                    else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                        // The MechJeb keypad, while open, takes digits, '.', '-', Backspace, Enter and Escape
                        // (which then only closes it); every other key stays a KSP key.
                        MechJebPress typed;
                        if (display->mechjeb_shown() && shown &&
                            mechjeb_input.key(key_event(ev.key), *shown, tick, typed)) {
                            send(typed.commands);
                            last = nullptr;
                        } else {
                            apply_keys(keyboard.down(key_event(ev.key), tick));
                        }
                    }
                    else if (ev.type == SDL_KEYUP)
                        apply_keys(keyboard.up(key_event(ev.key), tick));
                    else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                        apply_keys(keyboard.release_all());  // no key-up events follow: never leave keys held
                        send(cockpit_input.release(tick));
                        touch.reset(), map_dragging = false;
                    } else if (ev.type == SDL_MOUSEMOTION) {
                        if (touch.ignore_mouse(ev.motion.which == SDL_TOUCH_MOUSEID)) continue;
                        out.cursor_moved(tick);
                        const auto [x, y] = out.to_canvas(ev.motion.x, ev.motion.y);
                        pointer_drag(x, y, tick);
                    } else if (ev.type == SDL_MOUSEWHEEL) {
                        if (display->map_shown() && ev.wheel.y) {
                            map_control.zoom(std::pow(1.15, ev.wheel.y));
                            map_input_at = tick;
                        }
                    } else if (ev.type == SDL_MULTIGESTURE) {
                        if (display->map_shown() && ev.mgesture.numFingers >= 2 && ev.mgesture.dDist != 0) {
                            map_control.zoom(std::exp(ev.mgesture.dDist * 4.0));  // pinch: spread to zoom in
                            map_input_at = tick;
                        }
                    } else if (ev.type == SDL_MOUSEBUTTONDOWN &&
                               (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT)) {
                        if (touch.ignore_mouse(ev.button.which == SDL_TOUCH_MOUSEID)) continue;  // the finger did it
                        out.cursor_moved(tick);
                        const auto [x, y] = out.to_canvas(ev.button.x, ev.button.y);
                        pointer_down(x, y, ev.button.button == SDL_BUTTON_RIGHT, tick);
                    } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                        if (touch.ignore_mouse(ev.button.which == SDL_TOUCH_MOUSEID)) continue;
                        pointer_up(tick);
                    } else if (ev.type == SDL_FINGERDOWN || ev.type == SDL_FINGERMOTION || ev.type == SDL_FINGERUP) {
                        // A touch screen (touchinput.hpp): the primary finger is the left button. Under KMSDRM SDL
                        // synthesizes no mouse events from touch, so the fingers are read here on every platform.
                        touch_fingers = SDL_GetNumTouchFingers(ev.tfinger.touchId);
                        if (!touch_known.count(ev.tfinger.touchId)) scan_touch();  // a panel plugged after start
                        const auto phase = ev.type == SDL_FINGERDOWN ? TouchPointer::Phase::Down
                                           : ev.type == SDL_FINGERUP ? TouchPointer::Phase::Up
                                                                     : TouchPointer::Phase::Motion;
                        const PointerAct act = touch.finger(phase, ev.tfinger.touchId, ev.tfinger.fingerId,
                                                            touch_kind(ev.tfinger.touchId));
                        if (act == PointerAct::None) continue;
                        const auto [x, y] = out.finger_to_canvas(ev.tfinger.x, ev.tfinger.y);
                        if (act == PointerAct::Down) pointer_down(x, y, false, tick);
                        else if (act == PointerAct::Move) pointer_drag(x, y, tick);
                        else pointer_drag(x, y, tick), pointer_up(tick);
                    }
                    else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                        resized = true;
                    else if (ev.type == SDL_RENDER_TARGETS_RESET || ev.type == SDL_RENDER_DEVICE_RESET)
                        reset = true;  // cached textures are gone: rebuild them even at the same size
                    else if (ev.type == SDL_APP_WILLENTERBACKGROUND || ev.type == SDL_APP_DIDENTERBACKGROUND) {
                        if (!background) {
                            log::info(LOG, "app entering background: drawing paused");
                            apply_keys(keyboard.release_all());  // no key-up or touch-up events follow
                            send(cockpit_input.release(tick));
                            touch.reset(), map_dragging = false;
                        }
                        background = true;
                    } else if (ev.type == SDL_APP_DIDENTERFOREGROUND && background) {
                        log::info(LOG, "app back in foreground: drawing resumed");
                        background = false;
                        resized = true;  // a rotation while away left no size event behind
                        last = nullptr;  // full redraw: the screen was not ours while away
                    }
                }
                apply_keys(keyboard.tick(tick));
                if (out.video() && tick - touch_scanned_at > 2.0) scan_touch();  // hot-plugged panels
                if (source) source->hold(keyboard.held(tick));
                if (background) {  // keep pumping events, but slowly, and never touch the renderer
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                out.cursor_tick(tick);
                const bool changed = (resized || reset || out.safe_area_moved()) && out.refresh_size();
                if (changed || reset) {
                    build_view();
                    last = nullptr;  // full redraw at the new size
                }
            }
            std::shared_ptr<const Snapshot> snap;
            if (!args.bench) snap = source->latest();
            else if (args.bench_anim) snap = bench_snap, display->navball().hold = bench_attitude(i + 1);
            else snap = std::make_shared<const Snapshot>(bench_source.sample(i + 1));
            // KSP's numpad * and / step the flight scene (SceneRemote), as Ctrl+"+" / Ctrl+"-" do here.
            // KSP's numpad remote (NumpadRemoteKeys): * and / step the flight scene as Ctrl+"+" / Ctrl+"-" do here,
            // numpad 8 / 9 toggle like Ctrl+8 / Ctrl+9 (an even number of presses cancels out), numpad 0 steps the
            // VESSEL mode once per press like Ctrl+0, numpad Enter flips the VESSEL 3D switch like Ctrl+7.
            if (snap->remote_keys) {
                const RemoteKeys& k = *snap->remote_keys;
                if (const int steps = scene_remote.step(k.steps, tick)) {
                    log::info(LOG, fmt::str("numpad remote: scene %+d (KSP count %d)", steps, k.steps));
                    set_scene(step_scene(scene, steps));
                }
                KeyResult toggles;
                auto toggle = [&](SceneRemote& r, std::optional<int> count, bool& flag, const char* what) {
                    if (const int n = r.step(count, tick)) {
                        log::info(LOG, fmt::str("numpad remote: %s x%d", what, n));
                        flag = n % 2 != 0;
                    }
                };
                toggle(side_remote, k.side, toggles.orbit_side, "ORBIT side view");
                toggle(system_remote, k.system, toggles.orbit_system, "ORBIT system zoom");
                if (const int n = vessel_remote.step(k.vessel, tick)) {  // numpad 0: one mode per press, like Ctrl+0
                    log::info(LOG, fmt::str("numpad remote: VESSEL mode x%d", n));
                    toggles.vessel_mode = n;
                }
                if (const int n = real_remote.step(k.real, tick)) {  // numpad ".": REAL and back, like Ctrl+"."
                    log::info(LOG, fmt::str("numpad remote: VESSEL REAL x%d", n));
                    toggles.vessel_real = n;
                }
                // Numpad 1-5: the skin, like Ctrl+1..5 here (the last one pressed wins).
                if (skin_remote.step(k.skins, tick) && k.skin && *k.skin >= 1 && *k.skin <= 5) {
                    static const char* const skins[] = {"classic", "apollo", "steampunk", "ksp1", "ksp2"};
                    toggles.skin = skins[*k.skin - 1];
                    log::info(LOG, std::string("numpad remote: skin ") + toggles.skin);
                }
                // Numpad 6 / 7: MAP VIEW's FOLLOW GAME / FREE (an even number of presses cancels out) and focus.
                // On CAMERAS numpad 6 / 7 step the camera back / on (one per press), like Ctrl+6 / Ctrl+7 there.
                if (const int n = map_remote.step(k.map, tick)) {
                    log::info(LOG, fmt::str("numpad remote: %s x%d", scene == FlightScene::Cameras ? "previous camera" : "MAP VIEW follow / free", n));
                    if (scene == FlightScene::Cameras) toggles.map_follow = true, toggles.camera_back = n - 1;
                    else toggles.map_follow = n % 2 != 0;
                }
                if (const int n = focus_remote.step(k.focus, tick)) {
                    log::info(LOG, fmt::str("numpad remote: %s x%d", scene == FlightScene::Cameras ? "next camera" : "MAP VIEW focus", n));
                    toggles.map_focus = n;
                }
                // Numpad Enter: the VESSEL 3D switch like Ctrl+7 (an even number of presses cancels out); not on MAP
                // VIEW, where Ctrl+7 is the focus (apply_keys drops it there).
                if (const int n = view_remote.step(k.view, tick)) {
                    log::info(LOG, fmt::str("numpad remote: VESSEL 3D switch x%d%s", n,
                                            scene == FlightScene::Map ? " (ignored on MAP VIEW)" : ""));
                    toggles.vessel_view = n % 2 != 0;
                }
                if (toggles.orbit_side || toggles.orbit_system || toggles.vessel_mode || toggles.vessel_real || !toggles.skin.empty() ||
                    toggles.map_follow || toggles.map_focus || toggles.vessel_view)
                    apply_keys(toggles);
            }
            // The cockpit panel's own kRPC streams exist only while it is on screen. Clicks are compared with the
            // newest sample (confirmed or rejected); leaving the panel releases what it held.
            const bool panel = display->cockpit_scene(*snap);
            if (source) source->set_cockpit(scene == FlightScene::Cockpit);
            if (panel) cockpit_input.update(*snap, tick);
            else if (cockpit_input.busy(tick)) send(cockpit_input.reset());
            // MechJeb is polled only while its scene is on screen; leaving it disarms and closes the keypad.
            const bool mechjeb = display->mechjeb_scene(*snap);
            if (source) source->set_mechjeb(scene == FlightScene::MechJeb);
            if (source) source->set_contracts(scene == FlightScene::Contracts);
            if (source) source->set_map(scene == FlightScene::Map);
            if (source) source->set_docking(scene == FlightScene::Docking);
            // MAP VIEW moves between samples (the HMI propagates every orbit): a full frame every tick, like VESSEL
            // 3D. Its large spheres are cached textures, so a frame costs a few ms; drawing only when 50 ms had passed
            // skipped every other 33 ms tick and held it at 20 fps (2026-12-04, Pi: 1200 frames a minute).
            const bool map = display->map_scene(*snap);
            if (!map) map_dragging = false;
            const bool map_due = map;
            // CAMERAS: the feed streams only while the scene shows; a full frame for each new picture and four times a
            // second for the frame age (the picture is one streaming texture, updated only when it changes).
            const bool camera_scene = display->cameras_scene(*snap);
            bool camera_due = false;
            if (cameras) {
                cameras->set_active(camera_scene);
                const auto feed = cameras->latest();
                display->set_cameras(feed);
                if (camera_scene) {
                    camera_due = feed != camera_state_drawn || tick - camera_drawn_at >= .25;
                    if (camera_due) camera_state_drawn = feed, camera_drawn_at = tick;
                }
            }
            if (mechjeb) mechjeb_input.update(*snap, tick);
            else if (mechjeb_input.busy(tick) || mechjeb_input.keypad().is_open()) mechjeb_input.reset();
            // Redraw on new data; animated or ageing screens (waiting, stale counter) and the spinning VESSEL drawing
            // (its 3D model and wireframe are cached textures redrawn at 15 Hz) every tick. Between samples only the
            // NavBall turns: a NavBall-only frame over the cached layer when there is one.
            const bool shot = shot_signal != 0;
            bool full = shot || snap != last || snap->state != State::Flight || stale(*snap, tick) ||
                        (panel && cockpit_input.busy(tick)) || (mechjeb && mechjeb_input.busy(tick)) ||
                        display->popup_busy() || map_due || camera_due || display->vessel_spinning();
            bool anim = !full && snap->state == State::Flight && display->navball().animating();
            double drawn_at = tick;  // the time the painters used, so the radar ping matches the scan dot
            if (full || anim) {
                double t0 = monotonic();
                drawn_at = t0;
                if (!(anim && display->animate())) display->draw(*snap, t0), anim = false;
                double t1 = monotonic(), c1 = thread_cpu();
                if (shot) {  // before present: the back buffer is undefined after a page flip
                    shot_signal = 0;
                    if (out.screenshot(live_shot_path())) log::info(LOG, "live screenshot: " + live_shot_path());
                    else log::warning(LOG, "live screenshot failed: " + std::string(SDL_GetError()));
                }
                out.present();
                double t2 = monotonic(), c2 = thread_cpu();
                draw_ms += (t1 - t0) * 1000, present_ms += (t2 - t1) * 1000, present_cpu_ms += (c2 - c1) * 1000, ++frames;
                if (anim) anim_ms += (t1 - t0) * 1000, ++anim_frames;
                else full_ms += (t1 - t0) * 1000, ++full_frames;
                last = snap;
                shown = snap;
                if (announce && ready_at < 0) {
                    ready_at = t2;
                    if (write_ready_file()) log::info(LOG, "first frame presented: " + ready_file_path());
                    else log::warning(LOG, "cannot write " + ready_file_path() + ": the boot splash may linger");
                } else if (announce && !repainted && t2 - ready_at > 1.0) {
                    // On the framebuffer the splash may have written one last frame after ours: rewrite every row.
                    out.repaint_all();
                    repainted = true;
                }
            }
            if (audio.active()) {
                audio.play(director.update({snap->state, display->skin(), shows_waiting_screen(*snap), drawn_at}));
                if (audio_dump_signal) {
                    audio_dump_signal = 0;
                    const std::string path = live_audio_path();
                    if (audio.dump(path)) log::info(LOG, "audio dump: " + path);
                    else log::warning(LOG, "audio dump failed: cannot write " + path);
                }
            } else if (audio_dump_signal) {
                audio_dump_signal = 0;
                log::warning(LOG, "audio dump: no audio device open, nothing to dump");
            }
            if (args.bench && frames >= args.bench) {
                const auto model = display->take_vessel_model_stats();
                std::printf("HMI_RENDER_MS=%.1f HMI_PRESENT_MS=%.1f HMI_PRESENT_CPU_MS=%.1f frames=%d full=%d "
                            "navball_only=%d layer_cache=%s size=%dx%d output=%s model_renders=%d model_project_ms=%.2f "
                            "model_render_ms=%.2f textures=%d texture_mb=%.1f texture_peak_mb=%.1f\n",
                            draw_ms / frames, present_ms / frames, present_cpu_ms / frames, frames, full_frames,
                            anim_frames, display->layer_cache() ? "on" : "off", out.w(), out.h(), out.kind().c_str(),
                            model.renders, model.renders ? model.project_ms / model.renders : 0.0,
                            model.renders ? model.render_ms / model.renders : 0.0, gpu::stats().textures,
                            gpu::stats().bytes / 1048576.0, gpu::stats().peak_bytes / 1048576.0);
                break;
            }
            if (!args.screenshot.empty() && tick >= deadline) {
                code = out.screenshot(args.screenshot) ? 0 : 1;
                if (!code) log::info(LOG, "saved " + args.screenshot);
                break;
            }
            if (!args.bench && tick - perf_since >= 60 && frames) {
                const auto model = display->take_vessel_model_stats();
                const gpu::Stats texture = gpu::stats();
                log::info(LOG, fmt::str("perf: %d frames in %.0f s, draw %.1f ms, present %.1f ms (cpu %.1f ms) per "
                                        "frame; full %d at %.1f ms, navball-only %d at %.1f ms%s; textures %d, "
                                        "MB %.1f (peak %.1f, target sizes %d, failed %ld)",
                                        frames, tick - perf_since, draw_ms / frames, present_ms / frames,
                                        present_cpu_ms / frames, full_frames, full_frames ? full_ms / full_frames : 0.0,
                                        anim_frames, anim_frames ? anim_ms / anim_frames : 0.0,
                                        model.renders ? fmt::str("; vessel 3D %d renders, project %.1f ms, submit %.1f ms",
                                                                 model.renders, model.project_ms / model.renders,
                                                                 model.render_ms / model.renders).c_str() : "",
                                        texture.textures, texture.bytes / 1048576.0, texture.peak_bytes / 1048576.0,
                                        texture.target_sizes, texture.failed));
                draw_ms = present_ms = present_cpu_ms = full_ms = anim_ms = 0;
                frames = full_frames = anim_frames = 0, perf_since = tick;
            }
            if (!args.bench) {
                double left = tick + frame - monotonic();
                if (left > 0) std::this_thread::sleep_for(std::chrono::duration<double>(left));
            }
        }
    }
    if (source) source->stop();
    if (announce) remove_ready_file();  // a splash started by hand after this can draw again
    TTF_Quit();
    SDL_Quit();
    return code;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    SDL_SetMainReady();  // SDL_MAIN_HANDLED (CMake): this main() is the entry point, console logging included
#endif
    try {
        web::import_environment();  // the browser build's settings paths (a no-op elsewhere)
        return run(argc, argv);
    } catch (const std::exception& e) {
        log::error(LOG, e.what());
        return 1;
    }
}
