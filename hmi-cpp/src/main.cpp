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
#include "cockpit.hpp"
#include "controlstrip.hpp"
#include "facilitytouch.hpp"
#include "retro_pixel.hpp"
#include "retroskin.hpp"
#include "display.hpp"
#include "dualscreen.hpp"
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
#include "scansatcontrol.hpp"
#include "intro.hpp"
#include "splash.hpp"
#include "telemetry.hpp"
#include "touchinput.hpp"
#include "touchsheet.hpp"
#include "touchstatus.hpp"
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
    bool dual = false, dual_rotated = false;  ///< --dual / --dual-rotated: two screens as desktop windows or off-screen
    std::string vessel_mode, vessel_3d, vessel_view, vessel_depth;
    std::string touch_sheet;  ///< --touch-sheet: the MAIN SCREEN sheet open at start (D-001, for screenshots)
    std::optional<double> vessel_spin;
    bool orbit_side = false, orbit_system = false;
    std::string map_camera;  ///< --map-camera
    std::string map_report;  ///< --map-report
    std::string demo_waiting;  ///< --demo-waiting: a waiting screen (demo_waiting: search, lost, noflight, sim)
    std::string demo_scene, demo_editor;  ///< --demo-scene: a facility of the game (demo_facility), its editor page
    int demo_cameras = 3;    ///< --demo-cameras: synthetic cameras of the demo vessel (0: none)
    double seconds = 1.5;
    int fps = 0, bench = 0;
};

void usage(FILE* out) {
    std::fprintf(out,
                 "usage: ksphmi [--config FILE] [--demo | --demo-eva | --demo-tracking | --demo-descent] [--address HOST] [--windowed | --desktop] [--size WxH]\n"
                 "              [--skin auto|classic|apollo|steampunk|ksp1|ksp2|terminal|bit8|bit16] [--monitor auto|N]\n"
                 "              [--screenshot FILE] [--seconds S] [--fps N] [--bench N [--bench-anim]] [--offscreen]\n"
                 "              [--layer-cache auto|on|off] [--no-audio] [--dual | --dual-rotated]\n"
                 "       ksphmi --splash [--screenshot FILE --size WxH [--splash-state STAGE]]\n\n"
                 "KSP flight data display (kRPC client), for the Raspberry Pi.\n\n"
                 "  --config FILE      settings file instead of config.toml + config.local.toml\n"
                 "  --demo             simulated orbit, no game needed\n"
                 "  --demo-eva         simulated kerbal on EVA (walking on Duna), no game needed\n"
                 "  --demo-tracking    simulated Tracking Station (a career fleet), no game needed\n"
                 "  --demo-descent     simulated Mun landing (the DESCENT view), no game needed\n"
                 "  --demo-scene S     a simulated facility: space_center, vab, sph, tracking_station, mission_control,\n"
                 "                     astronaut_complex, research or administration (the touch screen's keys move it)\n"
                 "  --demo-editor M    with --demo-scene vab|sph: the editor page, construction, actions or crew\n"
                 "  --demo-waiting W   a waiting screen, no game needed: search (LINK SEARCH), lost (LINK LOST),\n"
                 "                     noflight (NOT IN FLIGHT) or sim (the SIMULATOR's LINK SEARCH)\n"
                 "  --demo-cameras N   with a demo: N synthetic cameras on the CAMERAS scene (default 3, 0 = none)\n"
                 "  --address HOST     kRPC server address (overrides the settings, disables discovery)\n"
                 "  --skin NAME        auto (the game's look), classic, apollo, steampunk, ksp1, ksp2, terminal, bit8 or bit16\n"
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
                 "  --touch-sheet T    two screens: start with the touch screen's MAIN SCREEN sheet open on its\n"
                 "                     controls or scenes tab (screenshots of the sheet)\n"
                 "  --vessel-heat      start the VESSEL drawing on HEAT (= --vessel-mode heat)\n"
                 "  --vessel-mode M    first VESSEL mode: real (default), wire, fuel, heat or state (Ctrl+0 steps\n"
                 "                     through them, Ctrl+\".\" jumps to real and back)\n"
                 "  --vessel-3d M      the VESSEL 3D view: auto (GPU renderer only), on or off (overrides [display] vessel_3d)\n"
                 "  --vessel-view V    first VESSEL view of FUEL / HEAT / STATE: 3d or wire (Ctrl+7 or numpad Enter switch outside\n"
                 "                     MAP VIEW; overrides [display] vessel_view)\n"
                 "  --vessel-depth D   the VESSEL 3D view's hidden surfaces: zbuffer (CPU depth buffer) or painter (the old\n"
                 "                     painter's sort; overrides [display] vessel_depth)\n"
                 "  --vessel-spin DEG  hold the VESSEL drawing's spin at DEG degrees (offline renders of a dumped vessel)\n"
                 "  --flight-scene S   first flight scene: instruments, cameras, cockpit, mechjeb, orbit, docking, vessel, contracts, map, scansat or glance (Ctrl+\"+\" / Ctrl+\"-\" switch)\n"
                 "  --orbit-side       start ORBIT in the side view (Ctrl+8 switches)\n"
                 "  --map-camera C     MAP VIEW camera: follow (the game's, default) or free[,YAW,PITCH[,KM[,FOCUS]]]\n"
                 "                     (degrees; FOCUS vessel, body or target), e.g. free,-40,25,30000,body\n"
                 "  --map-report FILE  --demo's MAP VIEW from a saved KSPHMIFlight.MapView text instead of the fixture\n"
                 "  --orbit-system     start ORBIT zoomed out to the moons or planets (Ctrl+9 switches)\n"
                 "  --mechjeb-page P   first MechJeb page: menu, ascent, maneuver, node, landing, rendezvous,\n"
                 "                     docking, translatron, spaceplane or smartass\n"
                 "  --no-audio         no cockpit sounds (overrides [audio] enabled; Ctrl+M mutes while running)\n"
                 "  --offscreen        draw in memory only (never touches the screen; for --bench)\n"
                 "  --dual             two screens (docs/hmi.rst \"Two displays\"): the touch screen and the main screen as two\n"
                 "                     portrait desktop windows, or with --screenshot FILE two portrait PNGs FILE-touch.png and\n"
                 "                     FILE-main.png (= [display] dual = \"on\"; the Pi picks it by itself with both monitors)\n"
                 "  --dual-rotated     --dual with windows shaped like the panels, the pictures turned as [display.touch] /\n"
                 "                     [display.main] rotation say (what the Pi's monitors scan out)\n"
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
        else if (k == "--demo-scene") a.demo = true, value(a.demo_scene);
        else if (k == "--demo-editor") value(a.demo_editor);
        else if (k == "--demo-waiting") a.demo = true, value(a.demo_waiting);
        else if (k == "--windowed") a.windowed = true;
        else if (k == "--desktop") a.desktop = a.windowed = true;  // never the kiosk outputs or the boot hand-over
        else if (k == "--monitor") value(a.monitor);
        else if (k == "--offscreen") a.offscreen = true;
        else if (k == "--vessel-heat") a.vessel_mode = "heat";
        else if (k == "--vessel-mode") value(a.vessel_mode);
        else if (k == "--touch-sheet") value(a.touch_sheet);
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
        else if (k == "--dual") a.dual = true;
        else if (k == "--dual-rotated") a.dual = a.dual_rotated = true;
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

/// One window of a two-display setup (dualscreen.hpp): which SDL display, and on a desktop a plain window instead
/// of full screen.
struct WindowSpec {
    int display = 0;              ///< SDL display index
    std::string title = "KSP HMI";
    bool window = false;          ///< a plain desktop window of w x h at (x, y) instead of full screen
    int x = 0, y = 0, w = 0, h = 0;
    /// Full screen on the Pi console: the connector's native (preferred, first in sysfs) mode. KMSDRM's desktop mode
    /// is whatever the console left on the CRTC (fbcon drove the 2520x1680 BOE at 1920x1080 with two monitors), so a
    /// different native mode is set explicitly. 0 x 0: the desktop mode.
    int mode_w = 0, mode_h = 0;
};

/// Where frames go: an SDL window (GPU renderer when available; kmsdrm on the Pi console), the Linux
/// framebuffer, or memory only. The last two use SDL's software renderer on an ARGB8888 surface.
/// Output "auto" (the Pi service) tries the GPU through SDL first and falls back to the framebuffer when SDL
/// cannot open the display or only offers a software renderer: measured on the Pi 4 at 2520x1680, the V3D GPU
/// draws a frame in 4.5 ms against 37 ms in software (present 6 ms against 9 ms).
class Output {
public:
    Output(const Config& cfg, const Args& args, int want_w, int want_h, const WindowSpec* spec = nullptr) : spec_(spec) {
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
    /// The SDL window id (0 without a window): which screen a mouse or window event belongs to.
    Uint32 window_id() const { return window_ ? SDL_GetWindowID(window_) : 0; }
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
        const int monitor = spec_ ? spec_->display : monitor_index(cfg.display.monitor, displays);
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
        if (spec_) {  // two displays: each window full screen on its own display, or a plain desktop window
            fullscreen = !spec_->window;
            if (spec_->window) want_w = spec_->w, want_h = spec_->h;
        }
        Uint32 flags = SDL_WINDOW_ALLOW_HIGHDPI;
        bool mode_switch = false;
        if (fullscreen) {
            SDL_DisplayMode mode;
            if (SDL_GetDesktopDisplayMode(monitor, &mode) == 0) want_w = mode.w, want_h = mode.h;
            SDL_DisplayMode native{};
            if (spec_ && spec_->mode_w > 0 && spec_->mode_h > 0 && (spec_->mode_w != want_w || spec_->mode_h != want_h))
                mode_switch = native_mode(monitor, spec_->mode_w, spec_->mode_h, native);
            if (mode_switch) {
                log::info(LOG, fmt::str("display %d: desktop mode %dx%d, native %dx%d@%d: setting the native mode", monitor,
                                        want_w, want_h, native.w, native.h, native.refresh_rate));
                flags |= SDL_WINDOW_FULLSCREEN;  // a real mode change; KMSDRM picks the mode closest to the window size
                want_w = native.w, want_h = native.h;
            } else {
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            }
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
        log::info(LOG, fmt::str("display %d of %d (monitor %s)%s", monitor, displays,
                                spec_ ? spec_->title.c_str() : cfg.display.monitor.c_str(),
                                fullscreen ? ", full screen" : desktop_fill ? ", full-screen desktop" : ", window"));
        int x = anchor ? bounds.x : SDL_WINDOWPOS_CENTERED_DISPLAY(monitor);
        int y = anchor ? bounds.y : SDL_WINDOWPOS_CENTERED_DISPLAY(monitor);
        if (spec_ && spec_->window) x = spec_->x, y = spec_->y;
        window_ = SDL_CreateWindow(spec_ ? spec_->title.c_str() : "KSP HMI", x, y, want_w, want_h, flags);
        if (!window_) return why = std::string("SDL window: ") + SDL_GetError(), false;
        if (mode_switch) {
            SDL_DisplayMode native{};
            if (native_mode(monitor, want_w, want_h, native) && SDL_SetWindowDisplayMode(window_, &native) != 0)
                log::warning(LOG, std::string("native display mode: ") + SDL_GetError());
        }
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
        window_output_size(renderer_, &w_, &h_);
        dw_ = w_, dh_ = h_;
        measure();
        if (fullscreen) SDL_ShowCursor(SDL_DISABLE), hide_cursor_ = true;
        kind_ = std::string("SDL ") + SDL_GetCurrentVideoDriver() + " / " + info.name;
        return true;
    }

    /// The display's mode of exactly w x h (the highest refresh rate SDL lists first); false when it has none.
    static bool native_mode(int display, int w, int h, SDL_DisplayMode& out) {
        for (int i = 0, n = SDL_GetNumDisplayModes(display); i < n; ++i) {
            SDL_DisplayMode m{};
            if (SDL_GetDisplayMode(display, i, &m) == 0 && m.w == w && m.h == h) return out = m, true;
        }
        return false;
    }

    /// Drawable size and safe area (safearea.hpp) -> canvas size, and the renderer viewport at the insets' offset.
    /// Zero insets (every platform but iOS) never touch the viewport. SDL resets the viewport to the whole
    /// drawable on every SIZE_CHANGED, so a non-zero inset is applied again on each call. True when changed.
    bool measure() {
        int dw = 0, dh = 0;
        // The window's pixels, never the selected render target's (a dual screen's scene texture stays selected
        // between frames: measuring it fed the scene's size back in as the panel's and turned it twice).
        if (!window_output_size(renderer_, &dw, &dh) || dw <= 0 || dh <= 0) return false;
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

    const WindowSpec* spec_ = nullptr;  ///< two displays: this window's display (outlives the Output)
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

/// One screen the HMI draws: the only one (as always), or the touch / main screen of two displays (docs/hmi.rst
/// "Two displays"). A dual screen draws its scene into a texture (the render scale) that is turned onto the panel.
struct Screen {
    enum class Role { Single, Touch, Main };
    Role role = Role::Single;
    std::string name = "screen";
    WindowSpec spec;                 ///< the window's display (dual on a real screen or desktop)
    std::unique_ptr<Output> out;
    int rotation = 0;                ///< degrees clockwise, 0 / 90 / 270 (dual only)
    double scale = 1;                ///< the scene's render scale (dual only)
    int idle_fps = 0;                ///< full frames per second while untouched (0: every tick)
    std::string shot;                ///< --screenshot: this screen's file
    ScreenLayout layout;             ///< dual: scene, strip and picker on the (portrait) canvas
    SDL_Texture* scene_tex = nullptr;    ///< dual: the scene's render target
    SDL_Texture* overlay_tex = nullptr;  ///< touch: the control strip and picker over the whole canvas
    std::unique_ptr<Canvas> canvas;      ///< the scene's canvas (the Display's)
    std::unique_ptr<Canvas> overlay;     ///< touch: the strip's canvas
    std::unique_ptr<Display> display;
    ControlStrip strip;
    bool overlay_dirty = true;
    std::vector<FlightScene> scenes;  ///< what this screen shows (all of them on a single screen)
    FlightScene scene = FlightScene::Instruments;
    bool portrait = false;            ///< touch: the scene fills the canvas above the strip (a portrait layout)
    bool strip_on = true;             ///< touch: the control strip (in flight only; outside flight the touch panel)
    std::shared_ptr<const Snapshot> last;  ///< the snapshot of its last full frame
    double full_at = -1e9, input_at = -1e9;
    uint64_t flicker_stamp = 0;      ///< the retro skin's glyph flicker shown by the last full frame
    double draw_ms = 0, present_ms = 0, present_cpu_ms = 0, full_ms = 0, anim_ms = 0;
    int frames = 0, full_frames = 0, anim_frames = 0;

    bool dual() const { return role != Role::Single; }
    void drop_view() {
        display.reset();
        overlay.reset();
        canvas.reset();
        if (scene_tex) gpu::destroy(scene_tex), scene_tex = nullptr;
        if (overlay_tex) gpu::destroy(overlay_tex), overlay_tex = nullptr;
    }
    ~Screen() { drop_view(); }

    /// A point on the canvas the scene was laid out on -> the scene's own pixels, or nullopt outside the scene.
    std::optional<std::pair<int, int>> to_scene(double cx, double cy) const {
        // A pixel skin lays the scene out on its logical canvas: a screen point is divided by the pixel size.
        const int px = canvas ? canvas->pixels() : 1;
        if (!dual()) return std::pair<int, int>{int(cx) / px, int(cy) / px};
        const Box& r = layout.scene;
        if (!r.contains(int(cx), int(cy))) return std::nullopt;
        return std::pair<int, int>{int((cx - r.x) * layout.scene_px_w / std::max(1, r.w)) / px,
                                   int((cy - r.y) * layout.scene_px_h / std::max(1, r.h)) / px};
    }

    /// Dual: the scene (and the strip) turned and scaled onto the panel, ready for present().
    void compose() {
        SDL_Renderer* r = out->renderer();
        canvas->flush();
        if (overlay) overlay->flush();
        SDL_SetRenderTarget(r, nullptr);
        SDL_RenderSetClipRect(r, nullptr);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        auto copy = [&](SDL_Texture* t, const Box& where) {
            const RotatedRect d = panel_dest(where, out->w(), out->h(), rotation);
            const SDL_FRect dst{float(d.x), float(d.y), float(d.w), float(d.h)};
            SDL_RenderCopyExF(r, t, nullptr, &dst, rotation, nullptr, SDL_FLIP_NONE);
        };
        copy(scene_tex, layout.scene);
        if (overlay_tex) copy(overlay_tex, Box{0, 0, layout.w, layout.h});
    }

    /// Dual, after compose(): the portrait canvas as the viewer sees it (scene and strip, not turned) saved as PNG.
    /// The live USR1 shot: the panel's back buffer would be the turned picture.
    bool save_canvas(const std::string& path) {
        SDL_Renderer* r = out->renderer();
        SDL_Texture* t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, layout.w, layout.h);
        SDL_Surface* img = SDL_CreateRGBSurfaceWithFormat(0, layout.w, layout.h, 32, SDL_PIXELFORMAT_ARGB8888);
        bool ok = t && img && SDL_SetRenderTarget(r, t) == 0;
        if (ok) {
            SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
            SDL_RenderClear(r);
            const SDL_Rect scene{layout.scene.x, layout.scene.y, layout.scene.w, layout.scene.h};
            SDL_RenderCopy(r, scene_tex, nullptr, &scene);
            if (overlay_tex) SDL_RenderCopy(r, overlay_tex, nullptr, nullptr);
            ok = SDL_RenderReadPixels(r, nullptr, SDL_PIXELFORMAT_ARGB8888, img->pixels, img->pitch) == 0;
            SDL_SetRenderTarget(r, nullptr);
            ok = ok && save_png(img, path);
        }
        if (img) SDL_FreeSurface(img);
        if (t) SDL_DestroyTexture(t);
        return ok;
    }
};

/// "shot.png" -> "shot-touch.png".
std::string screen_file(const std::string& path, const std::string& name) {
    const size_t dot = path.rfind('.');
    const size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return path + "-" + name;
    return path.substr(0, dot) + "-" + name + path.substr(dot);
}

/// The two screens of a dual setup, filled in from [display.touch] / [display.main] (outputs not opened yet).
std::vector<std::unique_ptr<Screen>> dual_screens(const Config& cfg) {
    const DualSettings& d = cfg.display.dual;
    std::vector<std::unique_ptr<Screen>> out;
    const std::vector<FlightScene> touch_scenes = parse_scene_list(d.touch.scenes);
    std::vector<FlightScene> main_scenes = parse_scene_list(d.main.scenes);
    if (main_scenes.empty()) main_scenes = scenes_except(touch_scenes);
    const FlightScene want = parse_flight_scene(cfg.display.flight_scene).value_or(FlightScene::Instruments);
    for (int i = 0; i < 2; ++i) {
        auto s = std::make_unique<Screen>();
        const ScreenSettings& set = i == 0 ? d.touch : d.main;
        s->role = i == 0 ? Screen::Role::Touch : Screen::Role::Main;
        s->name = i == 0 ? "touch" : "main";
        s->spec.title = i == 0 ? "KSP HMI touch" : "KSP HMI main";
        s->rotation = set.rotation, s->scale = set.scale, s->idle_fps = set.idle_fps;
        s->scenes = i == 0 ? touch_scenes : main_scenes;
        // The first flight scene (--flight-scene) on the screen that lists it; the touch screen otherwise COCKPIT.
        s->scene = first_scene(s->scenes, i == 0 && !has_scene(s->scenes, want) ? FlightScene::Cockpit : want);
        out.push_back(std::move(s));
    }
    return out;
}

/// The screens to draw: two (docs/hmi.rst "Two displays") or the one screen as always. [display] dual = auto takes
/// two only on the Pi console (SDL KMSDRM) with both connectors connected; --dual / dual = on also on a desktop
/// (two windows) and off-screen (two portrait frames). Anything failing on the way falls back to one screen.
std::vector<std::unique_ptr<Screen>> open_screens(const Config& cfg, const Args& args, int want_w, int want_h) {
    const DualSettings& d = cfg.display.dual;
    const std::string mode = args.dual ? "on" : d.mode;
    const bool offscreen = args.offscreen || !args.screenshot.empty();
    const char* env = std::getenv("KSPHMI_OUTPUT");
    const std::string output = env && *env ? env : cfg.display.output;
    auto single = [&] {
        std::vector<std::unique_ptr<Screen>> one;
        one.push_back(std::make_unique<Screen>());
        one.back()->out = std::make_unique<Output>(cfg, args, want_w, want_h);
        return one;
    };
    if (mode == "off" || args.bench || (mode == "auto" && (offscreen || args.windowed || output == "fbdev")))
        return single();
#if defined(__EMSCRIPTEN__)
    return single();
#endif
    auto screens = dual_screens(cfg);
    const auto touch_panel = parse_size(d.touch.size).value_or(std::pair<int, int>{1920, 1080});
    const auto main_panel = parse_size(d.main.size).value_or(std::pair<int, int>{2520, 1680});
    if (offscreen) {  // two portrait frames (rotation 0: the PNGs show what the viewer sees)
        for (auto& s : screens) {
            const auto panel = s->role == Screen::Role::Touch ? touch_panel : main_panel;
            const auto [w, h] = rotated_size(panel.first, panel.second, s->rotation);
            s->rotation = 0;
            if (!args.screenshot.empty()) s->shot = screen_file(args.screenshot, s->name);
            s->out = std::make_unique<Output>(cfg, args, w, h);
        }
        return screens;
    }
    if (args.windowed || mode == "on") {
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
            log::warning(LOG, std::string("two screens: no SDL video (") + SDL_GetError() + "), one screen");
            return single();
        }
        const std::string driver = SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "";
        const bool console = driver == "KMSDRM" && !args.windowed;
        if (!console) {
            // A desktop: two plain windows side by side on the chosen monitor, scaled to fit it.
            const int monitor = monitor_index(cfg.display.monitor, SDL_GetNumVideoDisplays());
            SDL_Rect area{0, 0, 1920, 1080};
            SDL_GetDisplayUsableBounds(monitor, &area);
            std::pair<int, int> size[2];
            for (int i = 0; i < 2; ++i) {
                Screen& s = *screens[size_t(i)];
                const auto panel = i == 0 ? touch_panel : main_panel;
                size[i] = args.dual_rotated ? panel : rotated_size(panel.first, panel.second, s.rotation);
                if (!args.dual_rotated) s.rotation = 0;
            }
            const double zoom = std::min({1.0, area.h * .85 / std::max(size[0].second, size[1].second),
                                          area.w * .95 / std::max(1, size[0].first + size[1].first + 40)});
            int x = area.x + 20;
            for (int i = 0; i < 2; ++i) {
                Screen& s = *screens[size_t(i)];
                s.spec.window = true, s.spec.display = monitor;
                s.spec.w = std::max(64, int(size[i].first * zoom)), s.spec.h = std::max(64, int(size[i].second * zoom));
                s.spec.x = x, s.spec.y = area.y + 40;
                x += s.spec.w + 20;
            }
        }
        if (console) {
            // The Pi: each screen on the SDL display of its connector (KMSDRM numbers connected connectors in id order).
            const auto connected = connected_in_sdl_order(read_drm_connectors());
            std::vector<std::pair<int, int>> sizes;
            for (int i = 0, n = SDL_GetNumVideoDisplays(); i < n; ++i) {
                SDL_DisplayMode m{};
                SDL_GetDesktopDisplayMode(i, &m);
                sizes.push_back({m.w, m.h});
            }
            bool ok = sizes.size() >= 2;
            for (auto& s : screens) {
                const std::string& want = s->role == Screen::Role::Touch ? d.touch.connector : d.main.connector;
                std::string why;
                s->spec.display = pick_display(want, connected, sizes, &why);
                for (const DrmConnector& c : connected)
                    if (c.name == want && !c.modes.empty()) s->spec.mode_w = c.modes.front().first, s->spec.mode_h = c.modes.front().second;
                log::info(LOG, fmt::str("display %s: connector %s -> SDL display %d (%s)", s->name.c_str(), want.c_str(),
                                        s->spec.display, why.c_str()));
                ok = ok && s->spec.display >= 0;
            }
            ok = ok && screens[0]->spec.display != screens[1]->spec.display;
            if (!ok) {
                SDL_QuitSubSystem(SDL_INIT_VIDEO);
                log::info(LOG, fmt::str("two screens: %zu SDL display(s), connectors not both found; one screen",
                                        sizes.size()));
                return single();
            }
        }
        try {
            for (auto& s : screens) {
                s->out = std::make_unique<Output>(cfg, args, 0, 0, &s->spec);
                if (!s->out->video()) throw std::runtime_error("no SDL window");
            }
        } catch (const std::exception& e) {
            log::warning(LOG, std::string("two screens failed (") + e.what() + "), one screen");
            screens.clear();
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            return single();
        }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);  // the outputs hold their own references
        return screens;
    }
    // auto on a Linux console: both connectors connected?
#if defined(__linux__)
    const auto connected = connected_in_sdl_order(read_drm_connectors());
    auto present = [&](const std::string& want) {
        if (!want.empty() && std::isdigit(static_cast<unsigned char>(want[0]))) return connected.size() >= 2;
        return std::any_of(connected.begin(), connected.end(), [&](const DrmConnector& c) { return c.name == want; });
    };
    const char* x11 = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const bool console = !(x11 && *x11) && !(wayland && *wayland);  // a desktop session keeps one window unless --dual
    if (console && connected.size() >= 2 && present(d.touch.connector) && present(d.main.connector)) {
        Args forced = args;
        forced.dual = true;
        return open_screens(cfg, forced, want_w, want_h);
    }
#endif
    return single();
}

/// SDL key event -> Key. Letters and digits by key code (the character on the user's layout, as KSP's own key
/// bindings read them); , . / also by physical position, since some layouts need Shift for them.
KeyEvent key_event(const SDL_KeyboardEvent& k) {
    KeyEvent e;
    e.ctrl = (k.keysym.mod & KMOD_CTRL) != 0;
    e.alt = (k.keysym.mod & KMOD_ALT) != 0;
    e.shift = (k.keysym.mod & KMOD_SHIFT) != 0;
    const SDL_Keycode s = k.keysym.sym;
    const SDL_Scancode sc = k.keysym.scancode;
    if (s >= SDLK_0 && s <= SDLK_9) return e.key = Key::Digit, e.digit = int(s - SDLK_0), e;
    if (s >= SDLK_KP_1 && s <= SDLK_KP_9) return e.key = Key::Digit, e.digit = int(s - SDLK_KP_1) + 1, e.keypad = true, e;
    if (s == SDLK_KP_0) return e.key = Key::Digit, e.digit = 0, e.keypad = true, e;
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
        demo->facility = args.demo_scene;
        demo->waiting = args.demo_waiting;
        if (!args.demo_editor.empty()) {
            Command step{Command::ToggleSas};  // construction -> actions -> crew, as the VAB's pages step
            for (int i = 0; i < (args.demo_editor == "actions" ? 1 : args.demo_editor == "crew" ? 2 : 0); ++i)
                demo->command(step);
        }
        return demo;
    }
    return make_game_source(cfg, !args.address.empty());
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
        // One screen as always, or two (docs/hmi.rst "Two displays"): the touch screen (COCKPIT, MECHJEB and the
        // control strip) and the main screen (every other scene). `primary` is the one the keyboard and the numpad
        // remote step: the only screen, or the main one.
        std::vector<std::unique_ptr<Screen>> screens = open_screens(cfg, args, want_w, want_h);
        const bool dual = screens.size() == 2;
        Screen& primary = *screens.back();
        Screen* touch_screen = dual ? screens.front().get() : nullptr;
        Output& out = *primary.out;  // events, cursor, bench and the boot hand-over go through the primary output
        if (!args.size.empty() && out.video() && !args.windowed)
            log::warning(LOG, "--size ignored: a real screen uses its native resolution");
        std::string key_skin;  // Ctrl+1 through Ctrl+5 on the keyboard, for a display built later (build_view keeps each display's own)
        // Cockpit audio (docs/hmi.rst "Audio"): never for screenshots, benchmarks or off-screen frames. The director
        // turns each frame into cues; the frame loop only queues them, the SDL audio callback mixes.
        AudioConfig audio_cfg = cfg.audio;
        if (args.no_audio || args.bench || !args.screenshot.empty() || args.offscreen) audio_cfg.enabled = false;
#if defined(__EMSCRIPTEN__)
        audio_cfg.enabled = false;  // the browser build has no cockpit sounds (SDL audio from a pthread)
#endif
        AudioOut audio(audio_cfg);
        AudioDirector director;
        // The HMI keyboard as a remote KSP keyboard (keyboard.hpp). Its Ctrl shortcuts only with [input]
        // hmi_shortcuts = true and one display: the touch screen runs the scenes (user, 2026-12-05).
        Keyboard keyboard(cfg.input.hmi_shortcuts && !dual);
        log::info(LOG, std::string("keyboard: HMI Ctrl shortcuts ") +
                           (keyboard.hmi_shortcuts() ? "on" : dual ? "off (two displays)" : "off ([input] hmi_shortcuts)"));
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
        // The flight scene (Ctrl+"+" / Ctrl+"-", or a tab click): kept across screen rebuilds, like the skin. Two
        // screens: --flight-scene / [display] flight_scene picks the screen that lists it.
        const std::string scene_name = args.flight_scene.empty() ? cfg.display.flight_scene : args.flight_scene;
        if (!dual) {
            primary.scene = parse_flight_scene(scene_name).value_or(FlightScene::Instruments);
            for (int i = 0; i < FLIGHT_SCENES; ++i) primary.scenes.push_back(static_cast<FlightScene>(i));
        } else if (const auto want = parse_flight_scene(scene_name)) {
            for (auto& s : screens)
                if (has_scene(s->scenes, *want)) s->scene = *want;
        }
        SceneRemote scene_remote, side_remote, system_remote, vessel_remote, skin_remote;  // the numpad remote's counts
        SceneRemote map_remote, focus_remote;  // numpad 6 / 7: MAP VIEW's FOLLOW GAME / FREE and focus
        SceneRemote real_remote;               // numpad ".": the VESSEL drawing's REAL mode and back
        SceneRemote view_remote;               // numpad Enter: the VESSEL 3D switch (Ctrl+7 outside MAP VIEW)
        MapControl map_control;  // the MAP VIEW camera (kept across screen rebuilds, like the skin)
        if (!args.map_camera.empty() && !map_control.configure(args.map_camera))
            log::warning(LOG, "unknown --map-camera '" + args.map_camera + "', following the game");
        // SCANSAT's map type, zoom focus and track, shared by both screens and the touch sheet (as MAP VIEW's camera);
        // `scansat_on`: SCANsat's report says it is installed (the scene's tab, the Ctrl+"+" / "-" cycle).
        ScansatControl scansat_control;
        bool scansat_on = false;
        Screen* map_dragging = nullptr;  // the screen where a drag that started on MAP VIEW turns its camera
        int map_drag_x = 0, map_drag_y = 0, touch_fingers = 0;
        // Touch screens (touchinput.hpp): the primary finger acts as the left button. Each panel is logged once, at
        // start or when it first appears (SDL's evdev backend adds hot-plugged panels through udev by itself).
        TouchPointer touch;
        Screen* touch_target = nullptr;  // the screen the primary finger went down on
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
        FacilityInput facility_input;  // the touch screen outside flight: KSC / editor keys (facilitytouch.hpp)
        MechJebInput mechjeb_input;  // the MechJeb scene: page (kept while the HMI runs), ARM, keypad, sent/rejected
        if (const auto page = mj_page_named(args.mechjeb_page)) mechjeb_input.set_page(*page);
        else if (!args.mechjeb_page.empty())
            log::warning(LOG, "unknown MechJeb page '" + args.mechjeb_page + "', using the menu");
        std::shared_ptr<const Snapshot> shown;  // the snapshot on screen: what a click acts on
        auto build_view = [&](Screen& s) {
            std::optional<ContractPopups> popups;  // the popup queue carries over to the new Display
            if (s.display) popups = s.display->popups();
            // So does the skin choice (the key and the context value it was weighed against, SkinChoice): a context
            // change that released the key stays released. The first build has only the key.
            const SkinChoice kept_skin = s.display ? s.display->skin_choice() : SkinChoice{key_skin, ""};
            s.drop_view();
            Output& o = *s.out;
            if (!s.dual()) {
                s.canvas = std::make_unique<Canvas>(o.renderer(), o.w(), o.h(), o.accelerated());
            } else {
                s.layout = screen_layout(o.w(), o.h(), s.rotation, s.scale, s.role == Screen::Role::Touch && s.strip_on,
                                         s.portrait);
                s.scene_tex = gpu::create(o.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                                          s.layout.scene_px_w, s.layout.scene_px_h);
                if (!s.scene_tex) throw std::runtime_error(std::string("screen texture: ") + SDL_GetError());
                SDL_SetTextureBlendMode(s.scene_tex, SDL_BLENDMODE_NONE);
                SDL_SetTextureScaleMode(s.scene_tex, s.scale < 1 ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
                s.canvas = std::make_unique<Canvas>(o.renderer(), s.layout.scene_px_w, s.layout.scene_px_h, o.accelerated());
                s.canvas->set_screen(s.scene_tex);
                if (s.role == Screen::Role::Touch && s.strip_on) {
                    s.overlay_tex = gpu::create(o.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET,
                                                s.layout.w, s.layout.h);
                    if (!s.overlay_tex) throw std::runtime_error(std::string("strip texture: ") + SDL_GetError());
                    SDL_SetTextureBlendMode(s.overlay_tex, SDL_BLENDMODE_BLEND);
                    s.overlay = std::make_unique<Canvas>(o.renderer(), s.layout.w, s.layout.h, o.accelerated());
                    s.overlay->set_screen(s.overlay_tex);
                    s.strip.layout(s.layout.strip, s.layout.picker, primary.scenes);
                    s.overlay_dirty = true;
                }
                s.canvas->set_target(nullptr);
                // Its own scenes only on the ribbon and INSTRUMENTS' counter; the touch screen without header / ribbon.
                s.canvas->scene_mask = 0;
                for (FlightScene f : s.scenes) s.canvas->scene_mask |= 1u << static_cast<int>(f);
                s.canvas->touch_panel = s.role == Screen::Role::Touch;
                s.canvas->main_of_two = s.role == Screen::Role::Main;  // the touch screen picks its scene
                s.canvas->shortcut_hints = cfg.input.hmi_shortcuts && !dual;
                // COCKPIT / MECHJEB's portrait layouts and unit on the touch screen, INSTRUMENTS / GLANCE's on the main one
                if (s.portrait) s.role == Screen::Role::Touch ? set_touch_portrait(*s.canvas) : set_main_portrait(*s.canvas);
            }
            s.display = std::make_unique<Display>(cfg, *s.canvas);
            Display& d = *s.display;
            if (popups) d.set_popups(*popups);
            d.restore_skin_choice(kept_skin);
            if (!args.screenshot.empty()) d.set_glyph_flicker(false);  // a saved frame never holds a swapped glyph
            d.set_vessel_mode(vessel_mode);
            d.hold_vessel_spin(args.vessel_spin);
            {
                const std::string mode3d = args.vessel_3d.empty() ? cfg.display.vessel_3d : args.vessel_3d;
                const bool allowed = mode3d == "on" || (mode3d != "off" && o.accelerated());
                d.set_vessel_3d_allowed(allowed);
                d.set_vessel_view_3d(vessel_view_3d);
                const std::string depth = args.vessel_depth.empty() ? cfg.display.vessel_depth : args.vessel_depth;
                d.set_vessel_depth_buffer(depth != "painter");
                log::info(LOG, fmt::str("VESSEL 3D view: %s (%s, %s), shown first: %s", allowed ? "available" : "off",
                                        mode3d.c_str(), depth != "painter" ? "z-buffer" : "painter's sort",
                                        vessel_view_3d ? "3D" : "wireframe"));
            }
            d.orbit_side = orbit_side, d.orbit_system = orbit_system;
            d.set_flight_scene(s.scene);
            d.set_cockpit_input(&cockpit_input);
            d.set_mechjeb_input(&mechjeb_input);
            d.set_facility_input(&facility_input);
            d.set_map_control(&map_control);
            d.set_scansat_control(&scansat_control);
            log::info(LOG, fmt::str("screen %dx%d (%s)", o.w(), o.h(), o.kind().c_str()));
            if (s.dual()) {
                log::info(LOG, fmt::str("display %s: %dx%d rot %d scale %.2f", s.name.c_str(), s.layout.w, s.layout.h,
                                        s.rotation, s.scale));
                log::info(LOG, fmt::str("display %s: scene %dx%d at %d,%d drawn at %dx%d%s, scenes %d, idle %d fps",
                                        s.name.c_str(), s.layout.scene.w, s.layout.scene.h, s.layout.scene.x,
                                        s.layout.scene.y, s.layout.scene_px_w, s.layout.scene_px_h,
                                        s.overlay ? ", control strip" : "", int(s.scenes.size()), s.idle_fps));
            }
            const std::string mode = args.layer_cache.empty() ? cfg.display.layer_cache : args.layer_cache;
            const bool want = mode == "on" || (mode != "off" && o.accelerated());
            const bool on = d.set_layer_cache(want);
            log::info(LOG, fmt::str("layer cache: %s (%s%s)", on ? "on" : "off", mode.c_str(),
                                    want && !on ? ", no render targets" : ""));
            s.last = nullptr;
        };
        for (auto& s : screens) build_view(*s);
        auto for_displays = [&](auto&& f) {
            for (auto& s : screens) f(*s->display);
        };
        if (out.video()) scan_touch();
        const int fps = std::max(1, args.fps ? args.fps : cfg.display.fps);
        const double frame = 1.0 / fps;
        const double deadline = monotonic() + args.seconds;
        std::shared_ptr<const Snapshot> last;  // the primary screen's: bench and the numpad remote
        double perf_since = monotonic();
        double ready_at = -1;  // when the ready file was written; one full repaint follows a second later
        bool repainted = false;
        DemoSource bench_source;
        const auto bench_snap = std::make_shared<const Snapshot>(bench_source.sample(0));
        // --bench-anim turns the attitude 1.5 degrees per frame around a tilted axis; the sample never changes.
        auto bench_attitude = [](int i) { return attitude(10 + 20 * std::sin(i * .05), i * 1.5, 15 * std::cos(i * .03)); };
        Display* display = primary.display.get();  // re-read after every rebuild (bench only uses it)
        if (args.bench) {  // warm-up frame: fonts, label atlas and lighting are built once, outside the timing
            if (args.bench_anim) display->navball().hold = bench_attitude(0);
            display->draw(*bench_snap, monotonic());
            if (args.bench_anim) last = primary.last = bench_snap;
            out.present();
        }
        auto send = [&](const std::vector<Command>& commands) {
            if (source)
                for (const Command& c : commands) source->command(c);
        };
        auto redraw_all = [&] {
            for (auto& s : screens) s->last = nullptr;
            last = nullptr;
        };
        // A new flight scene on one screen: whatever the panel held, armed or opened is released first (on two
        // screens only when the touch screen changes: the main screen's scene never takes the cockpit's controls).
        auto set_scene = [&](Screen& s, FlightScene next) {
            if (next == s.scene) return;
            if (!s.dual() || s.role == Screen::Role::Touch) {
                send(cockpit_input.reset());
                mechjeb_input.reset();
            }
            s.scene = next;
            s.display->set_flight_scene(next);
            log::info(LOG, std::string("flight scene: ") + flight_scene_name(next) + (s.dual() ? " (" + s.name + ")" : ""));
            s.last = nullptr;  // redraw now
            if (touch_screen) touch_screen->overlay_dirty = true;  // the strip names the main screen's scene
            if (&s == &primary) last = nullptr;
        };
        // A scene asked for by a tab, a MechJeb or cockpit button: the screen that lists it shows it.
        auto show_scene = [&](FlightScene next) {
            for (auto& s : screens)
                if (has_scene(s->scenes, next)) return set_scene(*s, next);
            log::info(LOG, std::string("flight scene ") + flight_scene_name(next) + ": on no screen");
        };
        // Ctrl+"+" / Ctrl+"-", numpad * and /, the strip's arrows: the primary screen's scene steps through its list.
        // SCANSAT is passed over while SCANsat is not installed (its tab is hidden then).
        auto step_primary = [&](int steps) {
            auto step = [&](FlightScene f, int n) { return dual ? step_in(primary.scenes, f, n) : step_scene(f, n); };
            const int dir = steps < 0 ? -1 : 1;
            FlightScene next = primary.scene;
            for (int i = 0; i != steps; i += dir) {
                next = step(next, dir);
                if (next == FlightScene::Scansat && !scansat_on) next = step(next, dir);
            }
            set_scene(primary, next);
        };
        // Apply what a key asked for: game commands to the source (its own thread sends them), skin, quit.
        auto apply_keys = [&](const KeyResult& r) {
#if !defined(__EMSCRIPTEN__)
            if (r.quit) quit_signal = 1;  // a web page has nothing to quit to: Esc only closes what is open
#endif
            send(r.commands);
            if (r.toggle_mute) log::info(LOG, audio.toggle_mute() ? "audio: muted (Ctrl+M)" : "audio: unmuted (Ctrl+M)");
            if (r.flight_scene) step_primary(r.flight_scene);
            const FlightScene scene = primary.scene;
            auto toggle_orbit = [&](bool& flag, bool side) {
                flag = !flag;
                for_displays([&](Display& d) { (side ? d.orbit_side : d.orbit_system) = flag; });
                log::info(LOG, std::string("ORBIT ") + (side ? "side view" : "system zoom") + (flag ? " on" : " off"));
                redraw_all();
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
                redraw_all();
            } else if (r.map_follow || map_focus) {
                if (r.map_follow) map_control.toggle_mode();
                for (int i = 0; i < map_focus; ++i) map_control.next_focus();
                log::info(LOG, std::string("MAP VIEW camera: ") +
                                   (map_control.mode() == MapControl::Mode::Follow ? "follow game" : "free"));
                map_input_at = monotonic();
                redraw_all();
            }
            if (r.vessel_mode || r.vessel_pick || r.vessel_real) {
                vessel_mode = r.vessel_pick ? static_cast<VesselMode>(std::clamp(*r.vessel_pick, 0, VESSEL_MODES - 1))
                                            : step_vessel_mode(vessel_mode, r.vessel_mode);
                for (int i = 0; i < r.vessel_real; ++i) {  // each press: REAL, or back to the mode before it
                    if (vessel_mode != VesselMode::Real) vessel_before_real = vessel_mode, vessel_mode = VesselMode::Real;
                    else vessel_mode = vessel_before_real;
                }
                for_displays([&](Display& d) { d.set_vessel_mode(vessel_mode); });
                log::info(LOG, std::string("VESSEL mode: ") + vessel_mode_name(vessel_mode));
                redraw_all();
            }
            if (vessel_view && vessel_mode_plain(vessel_mode)) {
                // REAL is always the 3D model and WIRE always lines: the switch (its lamp dark) waits for a data mode.
                log::info(LOG, std::string("VESSEL view: 3D switch ignored in ") + vessel_mode_name(vessel_mode) +
                                   " (it applies to FUEL / HEAT / STATE)");
            } else if (vessel_view) {
                vessel_view_3d = !vessel_view_3d;
                for_displays([&](Display& d) { d.set_vessel_view_3d(vessel_view_3d); });
                log::info(LOG, std::string("VESSEL view: ") + (vessel_view_3d ? "3D" : "wireframe"));
                redraw_all();
            }
            if (!r.skin.empty()) {
                key_skin = r.skin;
                for_displays([&](Display& d) { d.choose_skin(key_skin); });
                redraw_all();  // redraw now in the chosen skin
            }
        };
        // The main-screen scenes' own controls: a click on the scene and the touch sheet's buttons (D-001) both end
        // here, so a button on either screen does exactly the same.
        auto orbit_action = [&](const OrbitHit& oh) {
            if (oh.kind == OrbitHit::Tab) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(oh.index)));
                show_scene(static_cast<FlightScene>(oh.index));
            } else {
                KeyResult r;
                (oh.kind == OrbitHit::Side ? r.orbit_side : r.orbit_system) = true;
                apply_keys(r);
            }
        };
        auto vessel_action = [&](const VesselHit& vh, const Display& display) {
            if (vh.kind == VesselHit::Tab) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(vh.index)));
                show_scene(static_cast<FlightScene>(vh.index));
            } else if (vh.kind == VesselHit::View) {
                KeyResult r;
                r.vessel_view = true;  // the 3D switch (Ctrl+7)
                apply_keys(r);
            } else if (vh.index != static_cast<int>(display.vessel_mode())) {
                KeyResult r;
                r.vessel_pick = vh.index;  // a mode button: that mode (Ctrl+0 steps)
                apply_keys(r);
            }
        };
        auto map_action = [&](const MapHit& mh, Screen& s, int x, int y, double tick) {
            switch (mh.kind) {
                case MapHit::Tab:
                    log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(mh.index)));
                    show_scene(static_cast<FlightScene>(mh.index));
                    break;
                case MapHit::View: map_dragging = &s, map_drag_x = x, map_drag_y = y; break;
                case MapHit::Follow: map_control.set_mode(MapControl::Mode::Follow); break;
                case MapHit::Free: map_control.set_mode(MapControl::Mode::Free); break;
                case MapHit::Focus: map_control.next_focus(); break;
                case MapHit::Reset: map_control.reset(); break;
                case MapHit::ZoomIn: map_control.zoom(1.5); break;
                case MapHit::ZoomOut: map_control.zoom(1 / 1.5); break;
            }
            if (mh.kind != MapHit::View && mh.kind != MapHit::Tab)
                log::info(LOG, std::string("click: map ") + (map_control.mode() == MapControl::Mode::Follow ? "follow game" : "free"));
            map_input_at = tick;
        };
        auto cameras_action = [&](const CamerasHit& cm) {
            if (cm.kind == CamerasHit::Tab) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(cm.index)));
                show_scene(static_cast<FlightScene>(cm.index));
            } else if (cameras) {
                if (cm.kind == CamerasHit::Pick) cameras->pick(cm.index);
                else cameras->step(cm.kind == CamerasHit::Prev ? -1 : 1);
                log::info(LOG, std::string("click: camera ") + (cm.kind == CamerasHit::Pick ? fmt::str("%d", cm.index + 1)
                                                                  : cm.kind == CamerasHit::Prev ? "previous" : "next"));
            }
        };
        auto contracts_action = [&](const ContractsHit& ch, Display& display) {
            if (ch.kind == ContractsHit::Tab) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(ch.index)));
                show_scene(static_cast<FlightScene>(ch.index));
            } else if (ch.kind == ContractsHit::PrevPage) {
                display.prev_contracts_page();
            } else {
                display.next_contracts_page();
            }
        };
        auto scansat_action = [&](const ScansatHit& h) {
            if (h.kind == ScansatHit::Tab) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(h.index)));
                show_scene(static_cast<FlightScene>(h.index));
                return;
            }
            const ScansatReport* report = shown && shown->scansat && shown->scansat->ok() ? shown->scansat.get() : nullptr;
            const std::string command = scansat_control.apply(h, report, shown ? shown->body_radius : 0);
            if (!command.empty()) {
                Command cmd{Command::ScansatAction};
                cmd.key = command;
                log::info(LOG, "click: SCANsat " + command);
                send({cmd});
            }
        };
        // A press at scene pixel (x, y) of screen `s`: the left mouse button, a touch screen's primary finger, or a
        // right click (which only steps a MechJeb - / + by ten; user, 2026-11-17: Shift would also ramp the
        // throttle). A click on the cockpit panel acts like the control's KSP key: same Command, same queue.
        auto pointer_down = [&](Screen& s, int x, int y, bool right, double tick) {
            Display* display = s.display.get();
            auto& last = s.last;
            s.input_at = tick;
            // The touch screen outside flight: its own keys only (no popup or other overlay is drawn over them).
            if (s.last && touch_panel_shown(*s.canvas, *s.last)) {
                if (right) return;
                const TouchPanelLayout l = touch_panel_layout(*s.canvas, touch_panel_kind(*s.last));
                if (const auto k = touch_panel_hit(l, *s.last, x, y)) {
                    log::info(LOG, std::string("click: touch ") + touch_key_legend(*k));
                    send(facility_input.press(*k, *s.last, tick));
                }
                last = nullptr;
                return;
            }
            // A contract popup takes a click on itself only, to dismiss it (contractpopup.hpp): on every screen.
            if (display->popup_hit(x, y)) {
                log::info(LOG, "click: contract popup dismissed");
                for_displays([&](Display& d) { d.dismiss_popup(tick); });
                redraw_all();
                return;
            }
            // A ribbon tab, with its taller click area (R-011): the same scene change as the tab itself.
            if (const auto tab = right ? std::nullopt : display->ribbon_tab_hit(x, y)) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(*tab));
                show_scene(*tab);
                last = nullptr;
                return;
            }
            std::optional<MjControl> mj = display->mechjeb_hit(x, y);
            if (mj && right && mj->kind != MjControl::Minus && mj->kind != MjControl::Plus) mj.reset();
            if (mj && shown) {
                const MechJebPress press = mechjeb_input.press(*mj, *shown, tick, right);
                log::info(LOG, "click: mechjeb " + mj->id());
                send(press.commands);
                if (press.scene) show_scene(*press.scene);
                last = nullptr;
            }
            if (const auto step = right ? std::nullopt : display->scene_step_hit(x, y)) {
                const FlightScene next = s.dual() ? step_in(s.scenes, s.scene, *step) : step_scene(s.scene, *step);
                log::info(LOG, std::string("click: scene indicator ") + flight_scene_name(next));
                set_scene(s, next);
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
                orbit_action(*oh);
                last = nullptr;
            }
            if (const auto vh = right ? std::nullopt : display->vessel_hit(x, y)) {
                vessel_action(*vh, *display);
                last = nullptr;
            }
            if (const auto mh = right ? std::nullopt : display->map_hit(x, y)) {
                map_action(*mh, s, x, y, tick);
                last = nullptr;
            }
            if (const auto cm = right ? std::nullopt : display->cameras_hit(x, y)) {
                cameras_action(*cm);
                last = nullptr;
            }
            if (const auto dh = right ? std::nullopt : display->docking_hit(x, y)) {
                log::info(LOG, std::string("click: tab ") + flight_scene_name(static_cast<FlightScene>(dh->index)));
                show_scene(static_cast<FlightScene>(dh->index));
                last = nullptr;
            }
            if (const auto ch = right ? std::nullopt : display->contracts_hit(x, y)) {
                contracts_action(*ch, *display);
                last = nullptr;
            }
            if (const auto sh = right ? std::nullopt : display->scansat_hit(x, y)) {
                scansat_action(*sh);
                last = nullptr;
            }
            const std::optional<Ctl> hit = right ? std::nullopt : display->cockpit_hit(x, y);
            if (hit && shown) {
                const CockpitPress press = cockpit_input.press(*hit, *shown, tick);
                log::info(LOG, std::string("click: ") + ctl_legend(*hit));
                send(press.commands);
                if (press.scene) show_scene(*press.scene);
                last = nullptr;  // show the pressed state now
            }
        };
        // ---- D-001 / D-002 / D-003 (dual-display review 2026-12-05): the touch screen's MAIN SCREEN sheet and its
        // status bar, both painted on the strip's overlay (touchsheet.hpp, touchstatus.hpp).
        TouchSheet sheet;
        TouchStatus status_shown;          // what the touch status bar shows (its tap acts on this)
        std::string touch_overlay_drawn;   // the bar's and the sheet's content when the overlay was last painted
        if (touch_screen && !args.touch_sheet.empty()) {
            sheet.open(primary.scene, 1e12);  // never idle: the screenshot shows it
            if (args.touch_sheet == "scenes") sheet.set_tab(TouchSheet::Tab::Scenes);
        }
        auto sheet_area = [](const Screen& s) {
            const int top = s.layout.status.y + s.layout.status.h;
            return Box{0, top, s.layout.w, std::max(0, (s.layout.strip.h > 0 ? s.layout.strip.y : s.layout.h) - top)};
        };
        auto sheet_view = [&] {
            SheetView v;
            v.main_scene = primary.scene, v.scenes = primary.scenes;
            v.vessel_mode = vessel_mode, v.vessel_3d = vessel_view_3d;
            v.vessel_3d_usable = primary.display->vessel_3d_allowed() && !vessel_mode_plain(vessel_mode);
            v.orbit_side = orbit_side, v.orbit_system = orbit_system;
            v.map_free = map_control.mode() == MapControl::Mode::Free;
            v.map_focus = map_control.focus() == MapControl::Focus::Vessel ? "VESSEL"
                          : map_control.focus() == MapControl::Focus::Body ? "BODY" : "TARGET";
            v.scansat_type = int(scansat_control.type), v.scansat_projection = int(scansat_control.projection);
            v.scansat_colour = scansat_control.colour, v.scansat_resource = scansat_control.resource;
            v.scansat_track = scansat_control.track, v.scansat_sites = scansat_control.sites;
            v.scansat_waypoints = scansat_control.waypoints;
            v.scansat_vessel = scansat_control.focus == ScansatControl::Focus::Vessel;
            if (shown && shown->scansat && shown->scansat->ok()) {
                const ScansatReport& r = *shown->scansat;
                for (const ScansatResource& res : r.resources)
                    if (res.name == ScansatControl::resource_name(&r))
                        v.scansat_resource_label = res.display.empty() ? res.name : res.display;
                const auto centre = scansat_control.centre(&r, shown->body_radius);
                v.scansat_target = centre && centre->target;
            }
            for (char& ch : v.scansat_resource_label) ch = char(std::toupper(static_cast<unsigned char>(ch)));
            if (const CameraFeedState* feed = primary.display->cameras()) {
                for (const CameraInfo& c : feed->list.cameras) v.cameras.push_back(c.name.empty() ? c.part : c.name);
                v.camera = feed->selected;
            }
            return v;
        };
        // A press on the open sheet: the same handlers as a click on the main screen's scene.
        auto sheet_press = [&](Screen& s, double cx, double cy, double tick) {
            sheet.layout(sheet_area(s), sheet_view());
            const SheetAction a = sheet.hit(int(cx), int(cy));
            sheet.touched(tick);
            s.input_at = tick;
            Display& main = *primary.display;
            switch (a.kind) {
                case SheetAction::None: return;
                case SheetAction::Close: sheet.close(), log::info(LOG, "click: sheet closed"); break;
                case SheetAction::Controls: sheet.set_tab(TouchSheet::Tab::Controls); break;
                case SheetAction::Scenes: sheet.set_tab(TouchSheet::Tab::Scenes); break;
                case SheetAction::Pick:
                    log::info(LOG, std::string("click: sheet pick ") + flight_scene_name(a.scene));
                    set_scene(primary, a.scene);
                    sheet.close();
                    break;
                case SheetAction::Orbit: log::info(LOG, "click: sheet orbit"), orbit_action(a.orbit); break;
                case SheetAction::Vessel:
                    log::info(LOG, "click: sheet vessel");
                    if (a.vessel.kind != VesselHit::View || a.want_3d != vessel_view_3d) vessel_action(a.vessel, main);
                    break;
                case SheetAction::Map: log::info(LOG, "click: sheet map"), map_action(a.map, primary, 0, 0, tick); break;
                case SheetAction::MapTurn: {
                    // The arrow pad: a twelfth of a drag across the view (15 degrees), as pointer_drag turns it.
                    const double h = map_scene_layout(main.canvas()).viewport.h;
                    map_control.drag(a.dx * h / 12, a.dy * h / 12, h);
                    map_input_at = tick;
                    log::info(LOG, fmt::str("click: sheet map turn %+d %+d", a.dx, a.dy));
                    break;
                }
                case SheetAction::Camera: log::info(LOG, "click: sheet camera"), cameras_action(a.camera); break;
                case SheetAction::Contracts: log::info(LOG, "click: sheet contracts"), contracts_action(a.contracts, main); break;
                case SheetAction::Scansat: log::info(LOG, "click: sheet scansat"), scansat_action(a.scansat); break;
            }
            s.overlay_dirty = true;
            redraw_all();
        };
        // A tap on the status bar: only its contract notice acts (it dismisses the main screen's popup).
        auto status_press = [&](Screen& s, double cx, double cy, double tick) {
            s.input_at = tick;
            if (touch_status_tap(s.layout.status, status_shown, int(cx), int(cy)) != StatusTap::DismissNotice) return;
            log::info(LOG, "click: status bar contract notice dismissed");
            for_displays([&](Display& d) { d.dismiss_popup(tick); });
            redraw_all();
        };
        // The touch screen's control strip (dualscreen.hpp): the main screen's scene and the touch screen's own.
        auto strip_action = [&](Screen& s, const ControlStrip::Action& a, double tick) {
            s.input_at = tick;
            using A = ControlStrip::Action;
            switch (a.kind) {
                case A::None: return;
                case A::Prev: case A::Next:
                    log::info(LOG, std::string("click: strip ") + (a.kind == A::Prev ? "previous" : "next") + " scene");
                    step_primary(a.kind == A::Prev ? -1 : 1);
                    break;
                case A::OpenPicker:  // D-001: the scene name opens the MAIN SCREEN sheet (its SCENES tab is the picker)
                    if (sheet.is_open()) sheet.close();
                    else sheet.open(primary.scene, tick);
                    log::info(LOG, std::string("click: strip sheet ") + (sheet.is_open() ? "open" : "closed"));
                    break;
                case A::ClosePicker:
                    s.strip.set_picker_open(a.kind == A::OpenPicker);
                    log::info(LOG, std::string("click: strip picker ") + (a.kind == A::OpenPicker ? "open" : "closed"));
                    break;
                case A::Pick:
                    s.strip.set_picker_open(false);
                    log::info(LOG, std::string("click: strip pick ") + flight_scene_name(a.scene));
                    set_scene(primary, a.scene);
                    break;
                case A::Touch:
                    log::info(LOG, std::string("click: strip tab ") + flight_scene_name(a.scene));
                    sheet.close();
                    if (has_scene(s.scenes, a.scene)) set_scene(s, a.scene);
                    else show_scene(a.scene);
                    break;
            }
            s.overlay_dirty = true;
            s.last = nullptr;
        };
        // A press at canvas point (cx, cy) of screen `s` (after the rotation): the strip, else the scene.
        auto press_at = [&](Screen& s, double cx, double cy, bool right, double tick) {
            if (s.overlay && !right) {
                // D-001: the open sheet takes every press off the strip (outside it a press only closes it).
                if (sheet.is_open() && !s.strip.strip().contains(int(cx), int(cy))) return sheet_press(s, cx, cy, tick);
                if (const auto a = s.strip.hit(int(cx), int(cy))) return strip_action(s, *a, tick);
                // D-002: the status bar is never the scene's.
                if (s.layout.status.contains(int(cx), int(cy))) return status_press(s, cx, cy, tick);
            }
            if (const auto p = s.to_scene(cx, cy)) pointer_down(s, p->first, p->second, right, tick);
        };
        // The left button or the primary finger moved to scene (x, y): a drag that started on MAP VIEW turns its
        // camera (not while a second finger pinches).
        auto pointer_drag = [&](Screen& s, double cx, double cy, double tick) {
            if (map_dragging != &s || !s.display->map_shown() || touch_fingers >= 2) return;
            const auto p = s.dual() ? s.to_scene(std::clamp(cx, double(s.layout.scene.x), double(s.layout.scene.x + s.layout.scene.w - 1)),
                                                 std::clamp(cy, double(s.layout.scene.y), double(s.layout.scene.y + s.layout.scene.h - 1)))
                                    : s.to_scene(cx, cy);
            if (!p) return;
            map_control.drag(p->first - map_drag_x, p->second - map_drag_y, map_scene_layout(s.display->canvas()).viewport.h);
            map_drag_x = p->first, map_drag_y = p->second;
            map_input_at = tick;
        };
        auto pointer_up = [&](double tick) {
            map_dragging = nullptr;
            const auto released = cockpit_input.release(tick);
            if (!released.empty()) send(released), redraw_all();
        };
        // Which screen a window event belongs to (the primary one when unknown).
        auto screen_of = [&](Uint32 window) -> Screen& {
            for (auto& s : screens)
                if (window && s->out->window_id() == window) return *s;
            return primary;
        };
        // Window pixels of a mouse event on screen `s` -> its canvas (after the rotation).
        auto mouse_canvas = [&](Screen& s, int wx, int wy) {
            const auto [px, py] = s.out->to_canvas(wx, wy);
            return s.dual() ? panel_to_canvas(px, py, s.out->w(), s.out->h(), s.rotation) : Point2{double(px), double(py)};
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
                std::set<Screen*> resized;
                bool reset = false;
                while (SDL_PollEvent(&ev)) {
                    // Keys (keyboard.hpp): KSP's default flight keys go to the game, the Ctrl shortcuts (only when
                    // enabled) drive the HMI, Esc quits. Auto-repeat is not a new press.
                    if (ev.type == SDL_QUIT)
                        quit_signal = 1;
                    else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                        // The MechJeb keypad, while open, takes digits, '.', '-', Backspace, Enter and Escape
                        // (which then only closes it); every other key stays a KSP key.
                        MechJebPress typed;
                        bool mechjeb_shown = false;
                        for (auto& s : screens) mechjeb_shown = mechjeb_shown || s->display->mechjeb_shown();
                        if (mechjeb_shown && shown && mechjeb_input.key(key_event(ev.key), *shown, tick, typed)) {
                            send(typed.commands);
                            redraw_all();
                        } else {
                            apply_keys(keyboard.down(key_event(ev.key), tick));
                        }
                    }
                    else if (ev.type == SDL_KEYUP)
                        apply_keys(keyboard.up(key_event(ev.key), tick));
                    else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                        apply_keys(keyboard.release_all());  // no key-up events follow: never leave keys held
                        send(cockpit_input.release(tick));
                        touch.reset(), map_dragging = nullptr;
                    } else if (ev.type == SDL_MOUSEMOTION) {
                        if (touch.ignore_mouse(ev.motion.which == SDL_TOUCH_MOUSEID)) continue;
                        Screen& s = screen_of(ev.motion.windowID);
                        s.out->cursor_moved(tick);
                        const Point2 c = mouse_canvas(s, ev.motion.x, ev.motion.y);
                        pointer_drag(s, c.first, c.second, tick);
                    } else if (ev.type == SDL_MOUSEWHEEL) {
                        Screen& s = screen_of(ev.wheel.windowID);
                        if (s.display->map_shown() && ev.wheel.y) {
                            map_control.zoom(std::pow(1.15, ev.wheel.y));
                            map_input_at = tick;
                        }
                    } else if (ev.type == SDL_MULTIGESTURE) {
                        bool map_shown = false;
                        for (auto& s : screens) map_shown = map_shown || s->display->map_shown();
                        if (map_shown && ev.mgesture.numFingers >= 2 && ev.mgesture.dDist != 0) {
                            map_control.zoom(std::exp(ev.mgesture.dDist * 4.0));  // pinch: spread to zoom in
                            map_input_at = tick;
                        }
                    } else if (ev.type == SDL_MOUSEBUTTONDOWN &&
                               (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT)) {
                        if (touch.ignore_mouse(ev.button.which == SDL_TOUCH_MOUSEID)) continue;  // the finger did it
                        Screen& s = screen_of(ev.button.windowID);
                        s.out->cursor_moved(tick);
                        const Point2 c = mouse_canvas(s, ev.button.x, ev.button.y);
                        press_at(s, c.first, c.second, ev.button.button == SDL_BUTTON_RIGHT, tick);
                    } else if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) {
                        if (touch.ignore_mouse(ev.button.which == SDL_TOUCH_MOUSEID)) continue;
                        pointer_up(tick);
                    } else if (ev.type == SDL_FINGERDOWN || ev.type == SDL_FINGERMOTION || ev.type == SDL_FINGERUP) {
                        // A touch screen (touchinput.hpp): the primary finger is the left button. Under KMSDRM SDL
                        // synthesizes no mouse events from touch, so the fingers are read here on every platform.
                        // Two screens: the panel's fingers belong to the touch screen, in its unrotated (landscape)
                        // coordinates, turned here like its picture.
                        touch_fingers = SDL_GetNumTouchFingers(ev.tfinger.touchId);
                        if (!touch_known.count(ev.tfinger.touchId)) scan_touch();  // a panel plugged after start
                        const auto phase = ev.type == SDL_FINGERDOWN ? TouchPointer::Phase::Down
                                           : ev.type == SDL_FINGERUP ? TouchPointer::Phase::Up
                                                                     : TouchPointer::Phase::Motion;
                        const PointerAct act = touch.finger(phase, ev.tfinger.touchId, ev.tfinger.fingerId,
                                                            touch_kind(ev.tfinger.touchId));
                        if (act == PointerAct::None) continue;
                        // The Pi's evdev fingers carry no window: they are the touch screen's. Desktop windows (--dual)
                        // name theirs.
                        Screen* fs = act == PointerAct::Down || !touch_target ? nullptr : touch_target;
                        if (!fs) {
                            fs = touch_screen ? touch_screen : &primary;
#if SDL_VERSION_ATLEAST(2, 0, 12)
                            if (dual && touch_screen->spec.window && ev.tfinger.windowID) fs = &screen_of(ev.tfinger.windowID);
#endif
                        }
                        touch_target = fs;
                        Point2 c;
                        if (fs->dual() && !fs->spec.window) {  // the whole panel, turned like its picture
                            const auto [x, y] = ksphmi::finger_to_canvas(ev.tfinger.x, ev.tfinger.y, fs->out->w(),
                                                                         fs->out->h(), fs->rotation);
                            c = {double(x), double(y)};
                        } else if (fs->dual()) {
                            const auto [x, y] = fs->out->finger_to_canvas(ev.tfinger.x, ev.tfinger.y);
                            c = panel_to_canvas(x, y, fs->out->w(), fs->out->h(), fs->rotation);
                        } else {
                            const auto [x, y] = fs->out->finger_to_canvas(ev.tfinger.x, ev.tfinger.y);
                            c = {double(x), double(y)};
                        }
                        if (act == PointerAct::Down) press_at(*fs, c.first, c.second, false, tick);
                        else if (act == PointerAct::Move) pointer_drag(*fs, c.first, c.second, tick);
                        else pointer_drag(*fs, c.first, c.second, tick), pointer_up(tick), touch_target = nullptr;
                    }
                    else if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                        resized.insert(&screen_of(ev.window.windowID));
                    else if (ev.type == SDL_RENDER_TARGETS_RESET || ev.type == SDL_RENDER_DEVICE_RESET)
                        reset = true;  // cached textures are gone: rebuild them even at the same size
                    else if (ev.type == SDL_APP_WILLENTERBACKGROUND || ev.type == SDL_APP_DIDENTERBACKGROUND) {
                        if (!background) {
                            log::info(LOG, "app entering background: drawing paused");
                            apply_keys(keyboard.release_all());  // no key-up or touch-up events follow
                            send(cockpit_input.release(tick));
                            touch.reset(), map_dragging = nullptr;
                        }
                        background = true;
                    } else if (ev.type == SDL_APP_DIDENTERFOREGROUND && background) {
                        log::info(LOG, "app back in foreground: drawing resumed");
                        background = false;
                        resized.insert(&primary);  // a rotation while away left no size event behind
                        redraw_all();  // full redraw: the screen was not ours while away
                    }
                }
                apply_keys(keyboard.tick(tick));
                if (out.video() && tick - touch_scanned_at > 2.0) scan_touch();  // hot-plugged panels
                if (source) source->hold(keyboard.held(tick));
                if (background) {  // keep pumping events, but slowly, and never touch the renderer
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                for (auto& s : screens) {
                    s->out->cursor_tick(tick);
                    const bool asked = resized.count(s.get()) || reset || s->out->safe_area_moved();
                    const bool changed = asked && s->out->refresh_size();
                    if (changed || reset) {
                        build_view(*s);  // full redraw at the new size
                        if (s.get() == &primary) last = nullptr;
                    }
                }
                display = primary.display.get();
            }
            std::shared_ptr<const Snapshot> snap;
            if (!args.bench) snap = source->latest();
            else if (args.bench_anim) snap = bench_snap, display->navball().hold = bench_attitude(i + 1);
            else snap = std::make_shared<const Snapshot>(bench_source.sample(i + 1));
            // KSP's numpad remote (NumpadRemoteKeys): * and / step the flight scene as Ctrl+"+" / Ctrl+"-" do here,
            // numpad 8 / 9 toggle like Ctrl+8 / Ctrl+9 (an even number of presses cancels out), numpad 0 steps the
            // VESSEL mode once per press like Ctrl+0, numpad Enter flips the VESSEL 3D switch like Ctrl+7. With two
            // screens they act on the main screen.
            if (snap->remote_keys) {
                const RemoteKeys& k = *snap->remote_keys;
                const FlightScene scene = primary.scene;
                if (const int steps = scene_remote.step(k.steps, tick)) {
                    log::info(LOG, fmt::str("numpad remote: scene %+d (KSP count %d)", steps, k.steps));
                    step_primary(steps);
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
                // The skin keys (the last one pressed wins): numpad 1-5 with the remote on, Ctrl + numpad 1-8 always
                // (plugin 0.19.39.0; 6-8 the retro skins), in the same order as Ctrl + numpad here.
                if (skin_remote.step(k.skins, tick) && k.skin && *k.skin >= 1 && *k.skin <= int(std::size(KEYPAD_SKINS))) {
                    const auto& skins = KEYPAD_SKINS;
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
            auto on_any = [&](FlightScene f) {
                for (auto& s : screens)
                    if (s->scene == f) return true;
                return false;
            };
            bool panel = false, mechjeb = false, map = false, camera_scene = false;
            for (auto& s : screens) {
                panel = panel || s->display->cockpit_scene(*snap);
                mechjeb = mechjeb || s->display->mechjeb_scene(*snap);
                map = map || s->display->map_scene(*snap);
                camera_scene = camera_scene || s->display->cameras_scene(*snap);
            }
            if (source) source->set_cockpit(on_any(FlightScene::Cockpit));
            if (panel) cockpit_input.update(*snap, tick);
            else if (cockpit_input.busy(tick)) send(cockpit_input.reset());
            // MechJeb is polled only while its scene is on screen; leaving it disarms and closes the keypad.
            if (source) source->set_mechjeb(on_any(FlightScene::MechJeb));
            if (source) source->set_contracts(on_any(FlightScene::Contracts));
            if (source) source->set_map(on_any(FlightScene::Map));
            if (source) source->set_docking(on_any(FlightScene::Docking));
            // SCANSAT: its tab only while SCANsat is installed (the report is read in every flight scene); its maps
            // and the site readout only while the scene shows.
            scansat_on = scansat_available(*snap);
            for (auto& s : screens) {
                const uint32_t bit = 1u << static_cast<int>(FlightScene::Scansat);
                const bool listed = !s->dual() || has_scene(s->scenes, FlightScene::Scansat);
                const uint32_t mask = scansat_on && listed ? s->canvas->scene_mask | bit : s->canvas->scene_mask & ~bit;
                if (mask != s->canvas->scene_mask) {
                    s->canvas->scene_mask = mask;
                    s->last = nullptr;  // the ribbon's tabs change: a full frame
                    if (s->overlay) s->overlay_dirty = true;
                }
            }
            if (source) {
                const bool scansat_scene = on_any(FlightScene::Scansat);
                source->set_scansat(scansat_control.wants(snap->scansat.get(), scansat_scene && snap->state == State::Flight));
            }
            // MAP VIEW moves between samples (the HMI propagates every orbit): a full frame every tick, like VESSEL
            // 3D. Its large spheres are cached textures, so a frame costs a few ms; drawing only when 50 ms had passed
            // skipped every other 33 ms tick and held it at 20 fps (2026-12-04, Pi: 1200 frames a minute).
            if (!map) map_dragging = nullptr;
            // CAMERAS: the feed streams only while the scene shows; a full frame for each new picture and four times a
            // second for the frame age (the picture is one streaming texture, updated only when it changes).
            bool camera_due = false;
            if (cameras) {
                cameras->set_active(camera_scene);
                const auto feed = cameras->latest();
                for_displays([&](Display& d) { d.set_cameras(feed); });
                if (camera_scene) {
                    camera_due = feed != camera_state_drawn || tick - camera_drawn_at >= .25;
                    if (camera_due) camera_state_drawn = feed, camera_drawn_at = tick;
                }
            }
            if (mechjeb) mechjeb_input.update(*snap, tick);
            else if (mechjeb_input.busy(tick) || mechjeb_input.keypad().is_open()) mechjeb_input.reset();
            facility_input.update(*snap, tick);
            // Redraw on new data; animated or ageing screens (waiting, stale counter) and the spinning VESSEL drawing
            // (its 3D model and wireframe are cached textures redrawn at 15 Hz) every tick. Between samples only the
            // NavBall turns: a NavBall-only frame over the cached layer when there is one. A screen with an idle
            // rate ([display.touch] idle_fps) draws at most that often while nothing on it is pressed or busy.
            const bool shot = shot_signal != 0;
            shot_signal = 0;
            double drawn_at = tick;  // the time the painters used, so the radar ping matches the scan dot
            for (auto& sp : screens) {
                Screen& s = *sp;
                // The touch screen's COCKPIT / MECHJEB and the main screen's portrait scenes fill their canvas in
                // flight; outside flight the touch screen shows its own portrait panel (facilitytouch.hpp) and no
                // control strip (the strip's scene picker exists only in flight); anything else keeps the letterboxed
                // landscape layout: rebuilt on each change.
                if (s.dual()) {
                    const bool touch = s.role == Screen::Role::Touch;
                    const bool flight = snap->state == State::Flight;
                    const bool portrait = touch ? (!flight || has_portrait_layout(s.scene))
                                                : flight ? has_main_portrait_layout(s.scene) : has_main_portrait_screen(*snap);
                    const bool strip = touch && flight;
                    if (portrait != s.portrait || (touch && strip != s.strip_on)) {
                        s.portrait = portrait;
                        if (touch) {
                            s.strip_on = strip;
                            if (!flight) s.strip.set_picker_open(false);
                        }
                        log::info(LOG, std::string("display ") + s.name + ": " +
                                           (touch && !flight ? "touch panel" : portrait ? "portrait layout" : "landscape layout"));
                        build_view(s);
                        s.overlay_dirty = true;
                    }
                }
                if (s.overlay) {  // D-001 / D-002: repaint the overlay when the bar's or the sheet's content changes
                    if (sheet.is_open() && (snap->state != State::Flight || sheet.expired(tick))) {
                        sheet.close();
                        log::info(LOG, "touch sheet closed (idle or out of flight)");
                    }
                    // The skin this frame will draw in (draw() resolves it too, idempotently): keyed before the
                    // draw, so a numpad key or a context reply repaints the chrome in the same frame as the scene.
                    s.display->resolve_skin(*snap);
                    const bool bar = s.layout.status.h > 0;
                    if (bar) status_shown = touch_status(*snap, tick, s.display->skin(), primary.display->popups().shown());
                    std::string key = touch_overlay_key(s.display->skin(), bar ? &status_shown : nullptr);
                    if (sheet.is_open()) key += "#" + std::to_string(int(sheet.tab())) + sheet_view().key();
                    if (key != touch_overlay_drawn) touch_overlay_drawn = key, s.overlay_dirty = true;
                }
                Display& d = *s.display;
                const bool busy = (touch_panel_shown(*s.canvas, *snap) && facility_input.busy(tick)) ||
                                  (d.cockpit_scene(*snap) && cockpit_input.busy(tick)) ||
                                  (d.mechjeb_scene(*snap) && mechjeb_input.busy(tick)) || d.popup_busy() ||
                                  d.map_scene(*snap) || (camera_due && d.cameras_scene(*snap)) || d.vessel_spinning();
                // The retro skin's glyph flicker: a full frame when a swap starts or ends, never every tick for it.
                const uint64_t flicker = d.flicker_stamp(tick);
                bool full = shot || s.overlay_dirty || snap != s.last || snap->state != State::Flight || stale(*snap, tick) || busy ||
                            flicker != s.flicker_stamp;
                bool anim = !full && snap->state == State::Flight && d.navball().animating();
                if (s.idle_fps > 0 && !shot && !s.overlay_dirty && !busy && tick - s.input_at > 1.0 &&
                    tick - s.full_at < 1.0 / s.idle_fps)
                    full = anim = false;
                if (!(full || anim)) continue;
                double t0 = monotonic();
                drawn_at = t0;
                if (s.dual()) s.canvas->set_target(nullptr);
                if (!(anim && d.animate())) d.draw(*snap, t0), anim = false, s.flicker_stamp = flicker;
                if (s.overlay && s.overlay_dirty) {
                    s.overlay->set_target(nullptr);
                    // K1-06 / K2-42 / AP-22 / SP-28: the chrome in the skin's face and colours
                    const ChromeStyle chrome = chrome_style(s.display->skin());
                    s.overlay->retro = retro_guard(s.display->skin());  // a one-hue skin's chrome: guarded as its screens
                    // A pixel skin: the chrome (ChromeStyle::painter) is painted on the overlay's logical canvas and
                    // presented by whole pixels; the boxes hit are the same real ones.
                    const auto variant = retro_variant(s.display->skin());
                    const bool pixels = variant && is_pixel_variant(*variant) && s.display->canvas().pixels() > 1 &&
                                        s.overlay->set_pixels(s.display->canvas().pixels());
                    if (!pixels) s.overlay->set_pixels(1);
                    s.overlay->set_target(nullptr);
                    if (sheet.is_open()) sheet.layout(sheet_area(s), sheet_view());  // D-001
                    paint_control_strip(*s.overlay, s.strip, StripView{primary.scene, s.scene}, chrome);
                    paint_touch_status(*s.overlay, s.layout.status, status_shown, chrome);  // D-002
                    if (sheet.is_open()) paint_touch_sheet(*s.overlay, sheet, chrome);
                    if (pixels) s.overlay->present_pixels();
                    s.overlay_dirty = false;
                }
                if (s.dual()) s.compose();
                double t1 = monotonic(), c1 = thread_cpu();
                if (shot) {  // before present: the back buffer is undefined after a page flip
                    // Dual: the main screen keeps ksphmi-shot.png (what the diagnostics read), the touch screen
                    // ksphmi-shot-touch.png, both as un-turned portrait canvases.
                    const bool touch_shot = s.role == Screen::Role::Touch;
                    const std::string path = touch_shot ? screen_file(live_shot_path(), s.name) : live_shot_path();
                    if (s.dual() ? s.save_canvas(path) : s.out->screenshot(path)) log::info(LOG, "live screenshot: " + path);
                    else log::warning(LOG, "live screenshot failed: " + std::string(SDL_GetError()));
                }
                s.out->present();
                double t2 = monotonic(), c2 = thread_cpu();
                s.draw_ms += (t1 - t0) * 1000, s.present_ms += (t2 - t1) * 1000, s.present_cpu_ms += (c2 - c1) * 1000, ++s.frames;
                if (anim) s.anim_ms += (t1 - t0) * 1000, ++s.anim_frames;
                else s.full_ms += (t1 - t0) * 1000, ++s.full_frames, s.full_at = t0;
                s.last = snap;
                shown = snap;
                if (&s == &primary) last = snap;
                if (announce && ready_at < 0) {
                    ready_at = t2;
                    if (write_ready_file()) log::info(LOG, "first frame presented: " + ready_file_path());
                    else log::warning(LOG, "cannot write " + ready_file_path() + ": the boot splash may linger");
                } else if (announce && !repainted && t2 - ready_at > 1.0) {
                    // On the framebuffer the splash may have written one last frame after ours: rewrite every row.
                    s.out->repaint_all();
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
            if (args.bench && primary.frames >= args.bench) {
                const Screen& s = primary;
                const auto model = display->take_vessel_model_stats();
                std::printf("HMI_RENDER_MS=%.1f HMI_PRESENT_MS=%.1f HMI_PRESENT_CPU_MS=%.1f frames=%d full=%d "
                            "navball_only=%d layer_cache=%s size=%dx%d output=%s model_renders=%d model_project_ms=%.2f "
                            "model_render_ms=%.2f textures=%d texture_mb=%.1f texture_peak_mb=%.1f\n",
                            s.draw_ms / s.frames, s.present_ms / s.frames, s.present_cpu_ms / s.frames, s.frames, s.full_frames,
                            s.anim_frames, display->layer_cache() ? "on" : "off", out.w(), out.h(), out.kind().c_str(),
                            model.renders, model.renders ? model.project_ms / model.renders : 0.0,
                            model.renders ? model.render_ms / model.renders : 0.0, gpu::stats().textures,
                            gpu::stats().bytes / 1048576.0, gpu::stats().peak_bytes / 1048576.0);
                break;
            }
            if (!args.screenshot.empty() && tick >= deadline) {
                for (auto& s : screens) {
                    const std::string path = s->shot.empty() ? args.screenshot : s->shot;
                    if (!s->out->screenshot(path)) code = 1;
                    else log::info(LOG, "saved " + path);
                }
                break;
            }
            if (!args.bench && tick - perf_since >= 60) {
                for (auto& sp : screens) {
                    Screen& s = *sp;
                    if (!s.frames) continue;
                    const auto model = s.display->take_vessel_model_stats();
                    const gpu::Stats texture = gpu::stats();
                    log::info(LOG, fmt::str("perf%s: %d frames in %.0f s, draw %.1f ms, present %.1f ms (cpu %.1f ms) per "
                                            "frame; full %d at %.1f ms, navball-only %d at %.1f ms%s; textures %d, "
                                            "MB %.1f (peak %.1f, target sizes %d, failed %ld)",
                                            s.dual() ? (" (" + s.name + ")").c_str() : "",
                                            s.frames, tick - perf_since, s.draw_ms / s.frames, s.present_ms / s.frames,
                                            s.present_cpu_ms / s.frames, s.full_frames, s.full_frames ? s.full_ms / s.full_frames : 0.0,
                                            s.anim_frames, s.anim_frames ? s.anim_ms / s.anim_frames : 0.0,
                                            model.renders ? fmt::str("; vessel 3D %d renders, project %.1f ms, submit %.1f ms",
                                                                     model.renders, model.project_ms / model.renders,
                                                                     model.render_ms / model.renders).c_str() : "",
                                            texture.textures, texture.bytes / 1048576.0, texture.peak_bytes / 1048576.0,
                                            texture.target_sizes, texture.failed));
                    s.draw_ms = s.present_ms = s.present_cpu_ms = s.full_ms = s.anim_ms = 0;
                    s.frames = s.full_frames = s.anim_frames = 0;
                }
                perf_since = tick;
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
