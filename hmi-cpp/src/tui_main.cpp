// ksptui: the KSPKontroller flight display in a terminal (docs/tui.rst). Links only ksphmi_core (no SDL): the same
// sources as ksphmi (kRPC, KSP 2 Redux, the Pi's GAME / SIMULATOR switch, the demo), drawn with characters.
// Commands (phase 2) go through the Controller (tui_control.hpp) and the source's command queue, only with
// [tui] commands = true; STAGE and ABORT stay locked until armed (hold F12, or type the word in capitals).
//
//   ksptui [--demo | --demo-waiting search|lost|noflight|sim | --demo-scene vab|sph|tracking] [--address HOST]
//          [--config FILE] [--tier t0..t3] [--theme stock|phosphor|amber] [--scene N] [--no-motion]
//          [--hide-addresses] [--log FILE] [--seconds N] [--dump WxH] [--exec "CMD; CMD"]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include "buildinfo.hpp"
#include "camerafeed.hpp"
#include "config.hpp"
#include "fmt.hpp"
#include "log.hpp"
#include "net.hpp"
#include "netinfo.hpp"
#include "sourceswitch.hpp"
#include "telemetry.hpp"
#include "tui_control.hpp"
#include "tui_gfx.hpp"
#include "tui_input.hpp"
#include "tui_pixels.hpp"
#include "tui_scenes.hpp"
#include "tui_term.hpp"

using namespace ksphmi;
using namespace ksphmi::tui;

namespace {
constexpr const char* LOG = "ksptui";

struct Args {
    bool demo = false, no_motion = false, hide = false, help = false;
    std::string waiting, demo_scene, address, sim_host, pictures, config, tier, theme, scene, log, dump, exec;
    double seconds = 0;
};

void usage(FILE* out) {
    std::fputs(
        "usage: ksptui [options]   (the KSPKontroller flight display in a terminal)\n"
        "  --demo              simulated orbit, no game needed\n"
        "  --demo-waiting W    a waiting screen: search (LINK SEARCH), lost (LINK LOST), noflight, sim\n"
        "  --demo-scene F      a demo facility screen: vab, sph or tracking\n"
        "  --address HOST      kRPC server address (overrides the settings, disables discovery)\n"
        "  --sim-host HOST     the simulator kspsim-web.service runs on HOST (the Pi: kRPC 50010/50011), not the game\n"
        "  --config FILE       settings file instead of config.toml + config.local.toml\n"
        "  --tier T            t0 (VT100), t1 (16 colours), t2 (256 colours), t3 (truecolor); default: detected\n"
        "  --pictures MODE     CAMERAS frames: auto, kitty, sixel, half, cells or off (default [tui] pictures)\n"
        "  --theme NAME        stock, phosphor or amber (default [tui] theme); Ctrl+T cycles\n"
        "  --scene S           first scene: 1-9, 11 or a name (default instruments)\n"
        "  --no-motion         steady master caution and spinner\n"
        "  --hide-addresses    no IP address or host name on screen (screenshots)\n"
        "  --log FILE          log file (default: ksptui.log in the temporary directory)\n"
        "  --seconds N         quit after N seconds\n"
        "  --dump WxH          no terminal: print one frame's text and attributes and quit\n"
        "  --exec \"C; C\"       run command lines (as typed after ':') before the frame; with --dump it waits\n"
        "                      for the sent commands to leave and logs them\n"
        "keys: F1-F9, F11 scenes (Esc then 1-9 where F-keys do not arrive), F10 / Esc 0 / Ctrl+C quit, Ctrl+T theme,\n"
        "      Ctrl+L redraw, ':' command line (:help), F12 held 1 s arms STAGE / ABORT; mouse: the F-key bar,\n"
        "      [ buttons ], ( ) choices, the throttle bar (drag), the wheel zooms ORBIT and MAP.\n"
        "commands reach the game only with [tui] commands = true (docs/tui.rst \"Commands\")\n",
        out);
}

void parse(int argc, char** argv, Args& a) {
    for (int i = 1; i < argc; ++i) {
        const std::string k = argv[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= argc) throw std::runtime_error(k + " needs a value");
            out = argv[++i];
        };
        std::string v;
        if (k == "--demo") a.demo = true;
        else if (k == "--demo-waiting") a.demo = true, value(a.waiting);
        else if (k == "--demo-scene") a.demo = true, value(a.demo_scene);
        else if (k == "--exec") value(a.exec);
        else if (k == "--address") value(a.address);
        else if (k == "--sim-host") value(a.sim_host);
        else if (k == "--config") value(a.config);
        else if (k == "--tier") value(a.tier);
        else if (k == "--theme") value(a.theme);
        else if (k == "--pictures") value(a.pictures);
        else if (k == "--scene") value(a.scene);
        else if (k == "--no-motion") a.no_motion = true;
        else if (k == "--hide-addresses") a.hide = true;
        else if (k == "--log") value(a.log);
        else if (k == "--dump") value(a.dump);
        else if (k == "--seconds") value(v), a.seconds = std::stod(v);
        else if (k == "--help" || k == "-h") a.help = true;
        else throw std::runtime_error("unknown option " + k);
    }
}

std::string default_log() {
    std::string dir = getenv_string("TMPDIR");
    if (dir.empty()) dir = getenv_string("TEMP");
    if (dir.empty()) dir = "/tmp";
    if (dir.back() != '/' && dir.back() != '\\') dir += '/';
    return dir + "ksptui.log";
}

double now_s() { return monotonic(); }

/// The pixel picture's bytes after a frame's cells (phase 3, docs/tui.rst "Pictures"): a new camera frame, a moved
/// area or repainted cells send the image again (kitty replaces image `id` in place; sixel draws over the blank
/// cells); a picture that went away is deleted (kitty) or painted over by a full redraw next frame (sixel).
std::string picture_output(const std::optional<PicturePlace>& place, std::optional<PicturePlace>& shown, bool& dirty,
                           Pictures mode, const GraphicsCaps& caps, Encoder& enc, int id) {
    std::string out;
    const bool kitty = mode == Pictures::Kitty;
    auto same_area = [](const PicturePlace& a, const PicturePlace& b) {
        return a.x == b.x && a.y == b.y && a.cols == b.cols && a.rows == b.rows;
    };
    if (!place) {
        if (shown) {
            if (kitty) out += kitty_delete(id);
            else enc.invalidate();
            shown.reset();
        }
        dirty = false;
        return out;
    }
    if (!place->frame) return out;
    const bool moved = !shown || !same_area(*shown, *place);
    if (shown && moved && !kitty) enc.invalidate();  // the old sixel pixels outside the new area
    if (!moved && !dirty && shown->frame == place->frame) return out;
    const CameraFrame& f = *place->frame;
    const auto [pw, ph] = picture_pixels(place->cols, place->rows, caps, f.w, f.h, 640, !kitty);
    const std::vector<uint8_t> rgb = scale_rgb(f.pixels, f.w, f.h, pw, ph);
    out += "\x1b" "7\x1b[" + std::to_string(place->y + 1) + ";" + std::to_string(place->x + 1) + "H";
    out += kitty ? kitty_image(rgb, pw, ph, place->cols, place->rows, id) : sixel_image(rgb, pw, ph);
    out += "\x1b" "8";
    shown = place;
    dirty = false;
    return out;
}

int run(int argc, char** argv) {
    Args args;
    try {
        parse(argc, argv, args);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ksptui: %s\n", e.what());
        usage(stderr);
        return 2;
    }
    if (args.help) {
        usage(stdout);
        return 0;
    }
    Config cfg = load_config(args.config);
    if (!args.address.empty()) cfg.krpc.address = args.address;
    View view;
    view.theme = find_theme(args.theme.empty() ? cfg.tui.theme : args.theme);
    if (!view.theme) throw std::runtime_error("--theme must be stock, phosphor or amber");
    if (!args.scene.empty()) {
        const auto sc = parse_scene(args.scene);
        if (!sc) throw std::runtime_error("--scene must be 1-9, 11 or a scene name");
        view.scene = *sc;
    }
    const auto wanted_pictures = parse_pictures(args.pictures.empty() ? cfg.tui.pictures : args.pictures);
    if (!wanted_pictures) throw std::runtime_error("--pictures must be auto, kitty, sixel, half, cells or off");
    std::optional<Tier> forced;
    if (!args.tier.empty()) {
        forced = parse_tier(args.tier);
        if (!forced) throw std::runtime_error("--tier must be t0, t1, t2 or t3");
    }
    view.hide_addresses = args.hide;
    view.day_hours = cfg.format.day_hours;
    view.atmosphere_dv = cfg.vab.atmosphere_dv, view.twr = cfg.vab.twr;
    if (!cfg.krpc.address.empty() && cfg.krpc.address != "localhost") view.hidden.push_back(cfg.krpc.address);
    view.hidden.push_back(net::host_name());  // NetInfo's line names this machine

    // The screen is the terminal: log lines go to a file (stderr is redirected for the whole run).
    const std::string log_path = args.log.empty() ? default_log() : args.log;
    const bool dump = !args.dump.empty();
    if (!dump && !std::freopen(log_path.c_str(), "a", stderr))
        std::fprintf(stdout, "ksptui: cannot write the log %s, logging to stderr\n", log_path.c_str());

    std::unique_ptr<Source> source;
    if (args.demo || cfg.source == "demo") {
        auto demo = std::make_unique<DemoSource>(cfg.demo.speed, cfg.krpc.rate_hz);
        demo->waiting = args.waiting;
        if (args.demo_scene == "tracking") demo->tracking = true;
        else if (args.demo_scene == "vab" || args.demo_scene == "sph") demo->facility = args.demo_scene;
        else if (!args.demo_scene.empty()) throw std::runtime_error("--demo-scene must be vab, sph or tracking");
        source = std::move(demo);
    } else if (!args.sim_host.empty()) {
        if (!args.address.empty()) throw std::runtime_error("--sim-host and --address exclude each other");
        cfg.krpc.address = args.sim_host;  // the waiting screen's network line and hidden names
        source = make_simulator_source(cfg, args.sim_host);
    } else {
        source = make_game_source(cfg, !args.address.empty());
    }
    add_hidden_name(cfg.krpc.address);
    log::info(LOG, fmt::str("ksptui %s build %s, source %s, settings %s, commands %s", KSPHMI_VERSION, build_id(),
                            source->name(), cfg.loaded.empty() ? "defaults" : cfg.loaded.front().c_str(),
                            cfg.tui.commands ? "on ([tui] commands)" : "off"));
    source->start();
    NetInfo net(cfg.krpc.address);

    // Commands, the guard and the interactive scenes' state; the CAMERAS list (connected only while it shows).
    Controller controller(cfg.tui.commands);
    view.ui = &controller.ui();
    std::unique_ptr<CameraFeed> cameras;
    if (args.demo || cfg.source == "demo") {
        cameras = std::make_unique<DemoCameraFeed>(3, cfg.cameras.width, cfg.cameras.height);
    } else {
        CameraFeedOptions co;
        co.port = cfg.cameras.port, co.fps = cfg.cameras.fps, co.width = cfg.cameras.width, co.height = cfg.cameras.height;
        Source* link = source.get();
        cameras = std::make_unique<TcpCameraFeed>([link] { return link->game_address(); }, co);
    }
    // What the source polls only while a scene shows (as ksphmi): the cockpit switches, MechJeb, the map, docking.
    auto scene_polls = [&](int scene) {
        source->set_cockpit(scene == COCKPIT);
        source->set_mechjeb(scene == MECHJEB);
        source->set_contracts(scene == CONTRACTS);
        source->set_map(scene == MAP);
        source->set_docking(scene == DOCKING);
        cameras->set_active(scene == CAMERAS);
    };
    auto set_scene = [&](int scene, double now) {
        if (!valid_scene(scene) || scene == view.scene) return;
        view.scene = scene;
        controller.scene_changed(now);
        scene_polls(scene);
        log::info(LOG, std::string("scene ") + scene_name(scene));
    };
    scene_polls(view.scene);
    // Every frame: the controller's state, then the commands it queued go to the game (logged by the controller).
    auto flush = [&](const Snapshot* snap, double now) {
        controller.update(snap, view.scene, now);
        if (auto sc = controller.take_scene()) set_scene(*sc, now);
        for (const Command& c : controller.take()) source->command(c);
        Ui& u = controller.ui();
        if (u.camera_step) cameras->step(u.camera_step), u.camera_step = 0;
        if (u.camera_pick >= 0) cameras->pick(u.camera_pick), u.camera_pick = -1;
        u.cameras = cameras->latest();
    };

    if (dump) {  // one frame without a terminal: ./ci test_tui and the docs use it
        int w = 120, h = 40;
        const size_t x = args.dump.find_first_of("xX");
        if (x == std::string::npos) throw std::runtime_error("--dump must look like 120x40");
        w = std::stoi(args.dump.substr(0, x)), h = std::stoi(args.dump.substr(x + 1));
        view.tier = forced.value_or(Tier::T3);
        view.pictures = resolve_pictures(*wanted_pictures, view.tier, GraphicsCaps{});
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        auto snap = source->latest();
        if (!args.exec.empty()) {
            // Wait (up to 5 s) for a flight sample with the scene's data, then run the lines like typed commands.
            auto ready = [&] {
                return snap && snap->state == State::Flight && (view.scene != MECHJEB || snap->mechjeb) &&
                       (view.scene != COCKPIT || snap->cockpit);
            };
            for (int i = 0; i < 50 && !ready(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                snap = source->latest();
            }
            flush(snap.get(), now_s());
            const Message m = controller.execute(args.exec, snap.get(), now_s(), "cmd");
            std::fprintf(stderr, "ksptui --exec: %s\n", m.text.c_str());
            flush(snap.get(), now_s());
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));  // the source's thread sends them
            snap = source->latest();
        }
        view.now = now_s();
        view.display_line = net.line();
        flush(snap.get(), view.now);
        const Buffer b = render(snap.get(), w, h, view);
        std::fputs(b.text_dump().c_str(), stdout);
        source->stop();
        return 0;
    }

    Caps caps = guess_caps(getenv_string, darwin_major());
    if (forced) caps.tier = *forced, caps.why = "--tier " + args.tier;
    Terminal term;
    std::string error;
    if (!term.open(&error, caps.linux_console && caps.tier == Tier::T1)) {
        source->stop();
        std::fprintf(stdout, "ksptui: %s (run it in a terminal; --dump WxH prints a frame without one)\n", error.c_str());
        return 1;
    }
    // Graphics (phase 3): the kitty graphics query and the cell size go before DA1, so its answer still ends the wait.
    GraphicsCaps gcaps;
    {
        const std::string tterm = getenv_string("TERM");
        gcaps.multiplexer = !getenv_string("TMUX").empty() || tterm.rfind("screen", 0) == 0 || tterm.rfind("tmux", 0) == 0;
        gcaps.apple_terminal = getenv_string("TERM_PROGRAM") == "Apple_Terminal";
    }
    std::string graphics_query;
    if (caps.tier >= Tier::T2 && !gcaps.apple_terminal && !gcaps.multiplexer &&
        (*wanted_pictures == Pictures::Auto || *wanted_pictures == Pictures::Kitty || *wanted_pictures == Pictures::Sixel))
        graphics_query = kitty_query() + "\x1b[16t";
    InputDecoder input;
    input.feed(term.probe(graphics_query.empty() ? 200 : 300, graphics_query));
    std::vector<InputEvent> pending;
    for (const InputEvent& e : input.take(true)) {
        if (e.kind == InputEvent::Reply) apply_reply(caps, e.text), apply_graphics_reply(gcaps, e.text);
        else pending.push_back(e);
    }
    view.tier = caps.tier;
    view.pictures = resolve_pictures(*wanted_pictures, caps.tier, gcaps);
    if (caps.kitty_keys) term.enable_key_releases();  // F12 can be held to arm STAGE / ABORT
    controller.ui().kitty_keys = caps.kitty_keys;
    log::info(LOG, fmt::str("tier %s (%s, %s), synchronized output %s, DA1 %s, key releases %s", tier_name(caps.tier),
                            tier_label(caps.tier), caps.why.c_str(), caps.sync ? "yes" : "no",
                            caps.answered ? "answered" : "no answer", caps.kitty_keys ? "yes" : "no"));
    log::info(LOG, fmt::str("pictures %s (kitty graphics %s, sixel %s, cell %dx%d px%s)", pictures_name(view.pictures),
                            gcaps.kitty ? "yes" : "no", gcaps.sixel ? "yes" : "no", gcaps.cell_w, gcaps.cell_h,
                            gcaps.multiplexer ? ", tmux/screen" : gcaps.apple_terminal ? ", Terminal.app" : ""));
    Encoder enc(caps.tier, caps.sync);

    const double start = now_s();
    double fps = cfg.tui.fps, next_frame = start, next_sample = start, last_bytes = start, slow_since = 0;
    std::string title, last_caution;
    TermSize size = term.size();
    bool quit = false;
    std::vector<Hit> hits;          // the last frame's click targets
    std::optional<Hit> dragging;    // the throttle bar under a held button
    double last_drag_sent = 0;
    int last_drag_pct = -1;
    // The pixel picture last sent (kitty / sixel): where, which frame, and whether the cells were repainted since.
    std::optional<PicturePlace> shown;
    bool picture_dirty = false;
    constexpr int KITTY_ID = 1;
    if (!args.exec.empty()) controller.execute(args.exec, source->latest().get(), now_s(), "cmd");
    while (!quit && !Terminal::quit_requested()) {
        const double now = now_s();
        if (args.seconds > 0 && now - start >= args.seconds) break;
        const int wait_ms = int(std::max(0.0, std::min(next_frame - now, 0.25)) * 1000);
        const std::string bytes = term.read(wait_ms);
        if (!bytes.empty()) input.feed(bytes), last_bytes = now_s();
        for (const InputEvent& e : input.take(input.pending() && now_s() - last_bytes > 0.05)) pending.push_back(e);
        const auto live = source->latest();
        for (const InputEvent& e : pending) {
            const double tk = now_s();
            if (e.kind != InputEvent::Mouse && e.kind != InputEvent::Reply) {
                int scene = view.scene;
                if (controller.key(e, scene, live.get(), tk)) {
                    set_scene(scene, tk);
                    if (auto sc = controller.take_scene()) set_scene(*sc, tk);
                    continue;
                }
                if (e.release) continue;
            }
            switch (e.kind) {
                case InputEvent::FKey:
                    if (e.n == 10) quit = true;
                    else set_scene(e.n, tk);
                    break;
                case InputEvent::EscDigit:
                    if (e.ch == U'0') quit = true;
                    else set_scene(int(e.ch - U'0'), tk);
                    break;
                case InputEvent::Ctrl:
                    if (e.ch == U'c') quit = true;
                    if (e.ch == U'l') enc.invalidate(), picture_dirty = true;
                    if (e.ch == U't') {
                        const auto& list = themes();
                        size_t i = 0;
                        while (i < list.size() && &list[i] != view.theme) ++i;
                        view.theme = &list[(i + 1) % list.size()];
                        log::info(LOG, std::string("theme ") + view.theme->name);
                    }
                    break;
                case InputEvent::Mouse: {
                    if (e.press && e.button == 0 && e.y == size.h - 1 && fkey_at(size.w, e.x) == 10) {
                        quit = true;
                        break;
                    }
                    if (e.press && (e.button == 64 || e.button == 65)) {  // the wheel zooms ORBIT and MAP
                        if (view.scene == ORBIT || view.scene == MAP)
                            controller.execute(e.button == 64 ? "zoom in" : "zoom out", live.get(), tk, "wheel");
                        break;
                    }
                    if (!e.press) {
                        dragging.reset();
                        break;
                    }
                    if (e.button != 0) break;
                    auto pct = [&](const Hit& h) {
                        return std::clamp(int(std::lround(100.0 * (e.x - h.x) / std::max(1, h.w - 1))), 0, 100);
                    };
                    if (e.motion) {  // a drag on the throttle bar: at most 10 commands a second
                        if (dragging && pct(*dragging) != last_drag_pct && tk - last_drag_sent >= 0.1) {
                            last_drag_pct = pct(*dragging), last_drag_sent = tk;
                            controller.execute(dragging->action + " " + std::to_string(last_drag_pct), live.get(), tk,
                                               "drag");
                        }
                        break;
                    }
                    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
                        if (e.y != it->y || e.x < it->x || e.x >= it->x + it->w) continue;
                        if (it->drag) {
                            dragging = *it, last_drag_pct = pct(*it), last_drag_sent = tk;
                            controller.execute(it->action + " " + std::to_string(last_drag_pct), live.get(), tk, "click");
                        } else {
                            controller.execute(it->action, live.get(), tk, "click");
                        }
                        if (auto sc = controller.take_scene()) set_scene(*sc, tk);
                        break;
                    }
                    break;
                }
                case InputEvent::Reply: {
                    const bool sync = caps.sync;
                    apply_reply(caps, e.text);
                    if (caps.sync != sync) enc = Encoder(caps.tier, caps.sync);
                    break;
                }
                default: break;
            }
        }
        pending.clear();
        flush(live.get(), now_s());
        if (now_s() < next_frame) continue;

        const double t = now_s();
        const TermSize s = term.size();
        if (term.take_resized() || s.w != size.w || s.h != size.h) {
            size = s;
            enc.invalidate();
            picture_dirty = true;
            log::info(LOG, fmt::str("terminal %dx%d", size.w, size.h));
        }
        const auto snap = source->latest();
        if (snap && snap->state == State::Flight && t >= next_sample) {
            if (const auto ec = [&]() -> std::optional<double> {
                    if (!snap->systems) return std::nullopt;
                    for (const Resource& r : snap->systems->resources)
                        if (r.name == "ElectricCharge" && r.amount) return *r.amount;
                    return std::nullopt;
                }()) {
                view.ec_history.push_back(*ec);
                if (view.ec_history.size() > 60) view.ec_history.erase(view.ec_history.begin());
            }
            next_sample = t + 1;
        }
        view.now = t;
        view.caution_on = args.no_motion || std::fmod(t - start, 1.0) < 0.5;
        view.spinner = args.no_motion ? 0 : int((t - start) * 8);
        view.display_line = net.line();
        flush(snap.get(), t);
        hits.clear();
        view.hits = &hits;
        std::optional<PicturePlace> place;
        view.picture = &place;
        std::string out = enc.frame(render(snap.get(), size.w, size.h, view));
        view.hits = nullptr;
        view.picture = nullptr;
        out += picture_output(place, shown, picture_dirty, view.pictures, gcaps, enc, KITTY_ID);
        // Master caution: the bell and the desktop notification are opt-in ([tui] bell / notify).
        const std::string caution = snap ? master_caution(*snap, t).legend : "";
        if (!caution.empty() && caution != last_caution) {
            log::info(LOG, "master caution: " + caution);
            if (cfg.tui.bell) out += "\x07";
            if (cfg.tui.notify)
                out += "\x1b]9;KSP master caution: " + caution + "\x07\x1b]777;notify;KSP master caution;" + caution + "\x07";
        }
        last_caution = caution;
        const std::string want = window_title(snap.get(), view);
        if (want != title) out += "\x1b]0;" + want + "\x07", title = want;
        if (!term.write(out)) break;
        // Back-pressure: when writing takes most of a frame (a slow SSH link), halve the rate; recover after 5 s.
        const double spent = now_s() - t, budget = 1.0 / fps;
        if (spent > budget * 0.8 && fps > 2) {
            fps = std::max(2.0, fps / 2);
            slow_since = now_s();
            log::warning(LOG, fmt::str("output backs up (%.0f ms a frame): %.0f fps", spent * 1000, fps));
        } else if (fps < cfg.tui.fps && slow_since > 0 && now_s() - slow_since > 5) {
            fps = std::min(double(cfg.tui.fps), fps * 2);
            slow_since = fps < cfg.tui.fps ? now_s() : 0;
        }
        next_frame = std::max(next_frame + 1.0 / fps, now_s());
    }
    term.write(std::string(shown && view.pictures == Pictures::Kitty ? kitty_delete(KITTY_ID) : "") + "\x1b]0;\x07");
    term.close();
    cameras->set_active(false);
    source->stop();
    log::info(LOG, "ksptui: quit");
    std::fprintf(stdout, "ksptui: log in %s\n", log_path.c_str());
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        std::fprintf(stdout, "ksptui: %s\n", e.what());
        return 1;
    }
}
