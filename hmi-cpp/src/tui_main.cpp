// ksptui: the KSPKontroller flight display in a terminal (docs/tui.rst). Links only ksphmi_core (no SDL): the same
// sources as ksphmi (kRPC, KSP 2 Redux, the Pi's GAME / SIMULATOR switch, the demo), drawn with characters.
// Phase 1 is read-only: it never sends a command to the game.
//
//   ksptui [--demo | --demo-waiting search|lost|noflight|sim] [--address HOST] [--config FILE] [--tier t0..t3]
//          [--theme stock|phosphor|amber] [--scene N] [--no-motion] [--hide-addresses] [--log FILE] [--seconds N]
//          [--dump WxH]
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

#include "buildinfo.hpp"
#include "config.hpp"
#include "fmt.hpp"
#include "log.hpp"
#include "net.hpp"
#include "netinfo.hpp"
#include "sourceswitch.hpp"
#include "telemetry.hpp"
#include "tui_gfx.hpp"
#include "tui_input.hpp"
#include "tui_scenes.hpp"
#include "tui_term.hpp"

using namespace ksphmi;
using namespace ksphmi::tui;

namespace {
constexpr const char* LOG = "ksptui";

struct Args {
    bool demo = false, no_motion = false, hide = false, help = false;
    std::string waiting, address, config, tier, theme, scene, log, dump;
    double seconds = 0;
};

void usage(FILE* out) {
    std::fputs(
        "usage: ksptui [options]   (the KSPKontroller flight display in a terminal, read-only)\n"
        "  --demo              simulated orbit, no game needed\n"
        "  --demo-waiting W    a waiting screen: search (LINK SEARCH), lost (LINK LOST), noflight, sim\n"
        "  --address HOST      kRPC server address (overrides the settings, disables discovery)\n"
        "  --config FILE       settings file instead of config.toml + config.local.toml\n"
        "  --tier T            t0 (VT100), t1 (16 colours), t2 (256 colours), t3 (truecolor); default: detected\n"
        "  --theme NAME        stock, phosphor or amber (default [tui] theme); Ctrl+T cycles\n"
        "  --scene S           first scene: 1-9 or a name (default instruments)\n"
        "  --no-motion         steady master caution and spinner\n"
        "  --hide-addresses    no IP address or host name on screen (screenshots)\n"
        "  --log FILE          log file (default: ksptui.log in the temporary directory)\n"
        "  --seconds N         quit after N seconds\n"
        "  --dump WxH          no terminal: print one frame's text and attributes and quit\n"
        "keys: F1-F9 scenes (Esc then 1-9 where F-keys do not arrive), F10 / Esc 0 / Ctrl+C quit, Ctrl+T theme,\n"
        "      Ctrl+L redraw; mouse clicks on the F-key bar\n",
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
        else if (k == "--address") value(a.address);
        else if (k == "--config") value(a.config);
        else if (k == "--tier") value(a.tier);
        else if (k == "--theme") value(a.theme);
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
        if (!sc) throw std::runtime_error("--scene must be 1-9 or a scene name");
        view.scene = *sc;
    }
    std::optional<Tier> forced;
    if (!args.tier.empty()) {
        forced = parse_tier(args.tier);
        if (!forced) throw std::runtime_error("--tier must be t0, t1, t2 or t3");
    }
    view.hide_addresses = args.hide;
    view.day_hours = cfg.format.day_hours;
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
        source = std::move(demo);
    } else {
        source = make_game_source(cfg, !args.address.empty());
    }
    add_hidden_name(cfg.krpc.address);
    log::info(LOG, fmt::str("ksptui %s build %s, source %s, settings %s (read-only)", KSPHMI_VERSION, build_id(),
                            source->name(), cfg.loaded.empty() ? "defaults" : cfg.loaded.front().c_str()));
    source->start();
    NetInfo net(cfg.krpc.address);

    if (dump) {  // one frame without a terminal: ./ci test_tui and the docs use it
        int w = 120, h = 40;
        const size_t x = args.dump.find_first_of("xX");
        if (x == std::string::npos) throw std::runtime_error("--dump must look like 120x40");
        w = std::stoi(args.dump.substr(0, x)), h = std::stoi(args.dump.substr(x + 1));
        view.tier = forced.value_or(Tier::T3);
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        view.now = now_s();
        view.display_line = net.line();
        const auto snap = source->latest();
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
    InputDecoder input;
    input.feed(term.probe(200));
    std::vector<InputEvent> pending;
    for (const InputEvent& e : input.take(true)) {
        if (e.kind == InputEvent::Reply) apply_reply(caps, e.text);
        else pending.push_back(e);
    }
    view.tier = caps.tier;
    log::info(LOG, fmt::str("tier %s (%s, %s), synchronized output %s, DA1 %s", tier_name(caps.tier),
                            tier_label(caps.tier), caps.why.c_str(), caps.sync ? "yes" : "no",
                            caps.answered ? "answered" : "no answer"));
    Encoder enc(caps.tier, caps.sync);

    const double start = now_s();
    double fps = cfg.tui.fps, next_frame = start, next_sample = start, last_bytes = start, slow_since = 0;
    std::string title, last_caution;
    TermSize size = term.size();
    bool quit = false;
    while (!quit && !Terminal::quit_requested()) {
        const double now = now_s();
        if (args.seconds > 0 && now - start >= args.seconds) break;
        const int wait_ms = int(std::max(0.0, std::min(next_frame - now, 0.25)) * 1000);
        const std::string bytes = term.read(wait_ms);
        if (!bytes.empty()) input.feed(bytes), last_bytes = now_s();
        for (const InputEvent& e : input.take(input.pending() && now_s() - last_bytes > 0.05)) pending.push_back(e);
        for (const InputEvent& e : pending) {
            switch (e.kind) {
                case InputEvent::FKey:
                    if (e.n >= 1 && e.n <= SCENE_COUNT) view.scene = e.n;
                    if (e.n == 10) quit = true;
                    break;
                case InputEvent::EscDigit:
                    if (e.ch == U'0') quit = true;
                    else view.scene = int(e.ch - U'0');
                    break;
                case InputEvent::Ctrl:
                    if (e.ch == U'c') quit = true;
                    if (e.ch == U'l') enc.invalidate();
                    if (e.ch == U't') {
                        const auto& list = themes();
                        size_t i = 0;
                        while (i < list.size() && &list[i] != view.theme) ++i;
                        view.theme = &list[(i + 1) % list.size()];
                        log::info(LOG, std::string("theme ") + view.theme->name);
                    }
                    break;
                case InputEvent::Mouse:
                    if (e.press && e.button == 0 && e.y == size.h - 1) {
                        const int key = fkey_at(size.w, e.x);
                        if (key == 10) quit = true;
                        else if (key) view.scene = key;
                    }
                    break;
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
        if (now_s() < next_frame) continue;

        const double t = now_s();
        const TermSize s = term.size();
        if (term.take_resized() || s.w != size.w || s.h != size.h) {
            size = s;
            enc.invalidate();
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
        std::string out = enc.frame(render(snap.get(), size.w, size.h, view));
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
    term.write("\x1b]0;\x07");
    term.close();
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
