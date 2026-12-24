#include "sourceswitch.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

#include "config.hpp"
#include "log.hpp"
#include "redux_source.hpp"

#if defined(_WIN32)
#include <process.h>
#define KSPHMI_GETPID _getpid
#else
#include <unistd.h>
#define KSPHMI_GETPID getpid
#endif

namespace ksphmi {

static const char* LOG = "ksphmi.source";

const char* screen_target_name(ScreenTarget t) { return t == ScreenTarget::Sim ? "sim" : "game"; }

std::optional<ScreenTarget> parse_screen_target(const std::string& text, std::string* why) {
    TomlValues values;
    try {
        values = parse_toml(text);
    } catch (const std::exception& e) {
        if (why) *why = std::string("does not parse: ") + e.what();
        return std::nullopt;
    }
    auto it = values.find("source");
    if (it == values.end()) {
        if (why) *why = "no source = \"game\" | \"sim\" line";
        return std::nullopt;
    }
    if (it->second == "game") return ScreenTarget::Game;
    if (it->second == "sim") return ScreenTarget::Sim;
    if (why) *why = "source = \"" + it->second + "\" is neither \"game\" nor \"sim\"";
    return std::nullopt;
}

std::string screen_source_file() {
    if (const char* file = std::getenv("KSPHMI_SOURCE_FILE")) return file;  // "" disables the switch
    const char* local = std::getenv("KSPHMI_LOCAL_CONFIG");
    if (!local || !*local) return "";
    const std::string path = local;
    const size_t slash = path.find_last_of("/\\");
    // Only a real private state folder (the Pi's ~/dev/run/ksphmi/config.local.toml), never /dev/null of the tests.
    if (path.size() < 17 || path.compare(path.size() - 17, 17, "config.local.toml") != 0) return "";
    return (slash == std::string::npos ? std::string(".") : path.substr(0, slash)) + "/source.toml";
}

std::string screen_applied_file(const std::string& control_file) {
    const size_t slash = control_file.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : control_file.substr(0, slash + 1)) + "source.applied";
}

KrpcSource::Options simulator_options(const KrpcSource::Options& game) {
    KrpcSource::Options o = game;
    o.address = "127.0.0.1";
    o.rpc_port = 50010;
    o.stream_port = 50011;
    o.context_port = 50012;
    o.discovery = false;
    o.prefer_mac.clear();
    o.tcp_timeout = 2;  // loopback: a closed port is refused at once anyway
    o.label = "SIMULATOR";
    o.cache_scope = "sim";  // the simulator's art never lands in (nor is read from) the game's disk caches
    return o;
}

SwitchSource::SwitchSource(Factory factory, std::string control_file, std::string applied_file, double poll_seconds)
    : Source("Switch"), factory_(std::move(factory)), control_file_(std::move(control_file)),
      applied_file_(std::move(applied_file)), poll_(poll_seconds) {}

SwitchSource::~SwitchSource() {
    stop();
    std::shared_ptr<Source> last;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        last.swap(inner_);
    }
    if (last) last->stop();
}

std::shared_ptr<const Snapshot> SwitchSource::latest() const {
    std::shared_ptr<Source> inner;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inner = inner_;
    }
    return inner ? inner->latest() : Source::latest();
}

void SwitchSource::command(const Command& c) {
    std::shared_ptr<Source> inner;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inner = inner_;
    }
    if (inner) inner->command(c);  // the current target only: a switch drops whatever the old one still queued
    else Source::command(c);
}

void SwitchSource::hold(const Held& h) {
    std::shared_ptr<Source> inner;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        held_ = h;
        inner = inner_;
    }
    if (inner) inner->hold(h);
}

#define KSPHMI_FORWARD_FLAG(method, field)                \
    void SwitchSource::method(bool shown) {               \
        std::shared_ptr<Source> inner;                    \
        {                                                 \
            std::lock_guard<std::mutex> lock(mutex_);     \
            field = shown;                                \
            inner = inner_;                               \
        }                                                 \
        if (inner) inner->method(shown);                  \
    }
KSPHMI_FORWARD_FLAG(set_cockpit, cockpit_)
KSPHMI_FORWARD_FLAG(set_mechjeb, mechjeb_)
KSPHMI_FORWARD_FLAG(set_contracts, contracts_)
KSPHMI_FORWARD_FLAG(set_map, map_)
KSPHMI_FORWARD_FLAG(set_docking, docking_)
#undef KSPHMI_FORWARD_FLAG

void SwitchSource::set_scansat(const ScansatWants& wants) {
    std::shared_ptr<Source> inner;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        scansat_ = wants;
        inner = inner_;
    }
    if (inner) inner->set_scansat(wants);
}

std::string SwitchSource::game_address() {
    std::shared_ptr<Source> inner;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inner = inner_;
    }
    return inner ? inner->game_address() : "";
}

ScreenTarget SwitchSource::target() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return target_;
}

int SwitchSource::switches() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return switches_;
}

ScreenTarget SwitchSource::wanted() {
    const ScreenTarget current = target();
    std::ifstream in(control_file_, std::ios::binary);
    if (!in) {  // never chosen (or deleted): the game, the default
        if (!problem_.empty()) log::info(LOG, "Pi screen source file " + control_file_ + " is gone: game");
        problem_.clear();
        return ScreenTarget::Game;
    }
    std::stringstream text;
    text << in.rdbuf();
    std::string why;
    const auto t = parse_screen_target(text.str(), &why);
    if (!t) {
        if (why != problem_) log::warning(LOG, control_file_ + ": " + why + "; keeping " + screen_target_name(current));
        problem_ = why;
        return current;
    }
    problem_.clear();
    return *t;
}

void SwitchSource::switch_to(ScreenTarget t, const char* why) {
    std::unique_ptr<Source> made = factory_(t);
    std::shared_ptr<Source> fresh(std::move(made));
    std::shared_ptr<Source> old;
    ScreenTarget before;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        before = target_;
        // The flags first, so the new target opens the right extra streams from its first session.
        fresh->set_cockpit(cockpit_);
        fresh->set_mechjeb(mechjeb_);
        fresh->set_contracts(contracts_);
        fresh->set_map(map_);
        fresh->set_docking(docking_);
        fresh->set_scansat(scansat_);
        fresh->hold(Held{});  // held keys never carry over to another target
        fresh->start();
        old.swap(inner_);
        inner_ = fresh;
        target_ = t;
        if (old) ++switches_;
    }
    if (old)
        log::info(LOG, std::string("Pi screen source: ") + screen_target_name(before) + " -> " + screen_target_name(t) +
                           " (" + why + ")");
    else
        log::info(LOG, std::string("Pi screen source: ") + screen_target_name(t) + " (" + why + ", control file " +
                           control_file_ + ")");
    write_applied();
    if (old) old->stop();  // its queued commands go with it
}

void SwitchSource::write_applied() const {
    if (applied_file_.empty()) return;
    const std::string tmp = applied_file_ + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "# written by ksphmi when it applies source.toml (docs/hmi.rst \"Pi screen source\")\n"
            << "source = \"" << screen_target_name(target()) << "\"\n"
            << "applied = " << static_cast<long long>(std::time(nullptr)) << "\n"
            << "pid = " << static_cast<long long>(KSPHMI_GETPID()) << "\n";
        if (!out) return;
    }
    std::remove(applied_file_.c_str());  // Windows rename does not replace
    std::rename(tmp.c_str(), applied_file_.c_str());
}

void SwitchSource::run() {
    switch_to(wanted(), "start");
    while (!wait(poll_)) {
        const ScreenTarget t = wanted();
        if (t != target()) switch_to(t, "control file");
    }
}

std::unique_ptr<Source> make_game_source(const Config& cfg, bool explicit_address) {
    KrpcSource::Options o;
    o.address = cfg.krpc.address;
    o.rpc_port = cfg.krpc.rpc_port;
    o.stream_port = cfg.krpc.stream_port;
    o.rate_hz = cfg.krpc.rate_hz;
    o.retry_seconds = cfg.krpc.retry_seconds;
    o.discovery = cfg.krpc.discovery && !explicit_address;
    o.prefer_mac = cfg.krpc.prefer_mac;
    // KSP 2 Redux (docs/hmi.rst "KSP 2 Redux source"): config source, or KSPHMI_SOURCE for older Pi drop-ins.
    const char* env = std::getenv("KSPHMI_SOURCE");
    const std::string mode = env && *env ? env : cfg.source;
    auto game = [o, mode]() -> std::unique_ptr<Source> {
        if (mode == "redux" || mode == "auto") return std::make_unique<ReduxSource>(o, mode == "auto");
        return std::make_unique<KrpcSource>(o);
    };
    // The Pi screen: GAME or SIMULATOR, chosen live on kspsim's control page. An explicit address (tests,
    // screenshots) or no control file (desktops) keeps the plain game source.
    const std::string control = explicit_address ? "" : screen_source_file();
    if (control.empty()) return game();
    const KrpcSource::Options sim = simulator_options(o);
    return std::make_unique<SwitchSource>(
        [game, sim](ScreenTarget t) -> std::unique_ptr<Source> {
            if (t == ScreenTarget::Sim) return std::make_unique<KrpcSource>(sim);
            return game();
        },
        control, screen_applied_file(control));
}

std::unique_ptr<Source> make_simulator_source(const Config& cfg, const std::string& host) {
    KrpcSource::Options game;
    game.rate_hz = cfg.krpc.rate_hz;
    game.retry_seconds = cfg.krpc.retry_seconds;
    const double lan_timeout = game.tcp_timeout;  // over the LAN, not loopback
    KrpcSource::Options o = simulator_options(game);
    o.address = host;
    o.tcp_timeout = lan_timeout;
    return std::make_unique<KrpcSource>(o);
}

}  // namespace ksphmi
