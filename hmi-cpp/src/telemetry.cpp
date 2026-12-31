#include "telemetry.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>

#include "cockpitinput.hpp"
#include "fmt.hpp"
#include "log.hpp"
#include "navmath.hpp"
#include "pb.hpp"
#include "scenes.hpp"

namespace ksphmi {

using krpc::Call;
using krpc::Client;
using krpc::RpcError;
using krpc::sc;

static const char* LOG = "ksphmi.telemetry";

// ================================================================================================ Source
Source::Source(const char* name) : name_(name), latest_(std::make_shared<Snapshot>()) {}

Source::~Source() { stop(); }

void Source::start() { thread_ = std::thread([this] { run_guarded(); }); }

void Source::request_stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
}

void Source::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    on_stop();
    if (thread_.joinable()) thread_.join();
}

std::shared_ptr<const Snapshot> Source::latest() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_;
}

void Source::publish(Snapshot snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (snap.state != State::Connecting) linked_ = true;
    snap.link_lost = snap.state == State::Connecting && linked_;
    snap.ship_change = ship_changes_.update(snap.ship, snap.received);  // the change readout (docs/hmi.rst)
    auto p = std::make_shared<const Snapshot>(std::move(snap));
    latest_ = std::move(p);
}

bool Source::wait(double seconds) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::duration<double>(std::max(0.0, seconds)), [this] { return stop_.load() || wake_; });
    wake_ = false;
    return stop_;
}

void Source::wake() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wake_ = true;
    }
    cv_.notify_all();
}

void Source::command(const Command& c) { log::info(LOG, "key " + command_name(c) + " ignored: no game link (" + name_ + ")"); }


void Source::run_guarded() {
    try {
        run();
    } catch (const std::exception& e) {  // the display must keep running and show the problem, never die silently
        log::error(LOG, std::string("telemetry thread crashed: ") + e.what());
        Snapshot s;
        s.detail = "telemetry thread crashed, see the log";
        publish(std::move(s));
    }
}

std::string short_error(const std::exception& e) {
    std::string text = e.what();
    size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "error";
    text = text.substr(a);
    text = text.substr(0, text.find('\n'));
    while (!text.empty() && (text.back() == ' ' || text.back() == '\r')) text.pop_back();
    return text.substr(0, 160);
}

// ================================================================================================ kRPC helpers
namespace {

uint64_t object(Client& c, const Call& call) {
    krpc::Value v = c.invoke(call);
    return v.null ? 0 : pb::dec_object(v.data);
}
double get_double(Client& c, const Call& call) { return pb::dec_double(c.invoke(call).data); }
bool get_bool(Client& c, const Call& call) { return pb::dec_bool(c.invoke(call).data); }
std::string get_string(Client& c, const Call& call) { return pb::dec_string(c.invoke(call).data); }

std::string obj(uint64_t id) { return pb::enc_object(id); }

Vec3 vec3(const std::string& data) {
    auto t = pb::dec_tuple(data);
    if (t.size() != 3) throw pb::DecodeError("expected a 3-tuple");
    return {t[0], t[1], t[2]};
}

uint64_t stream_object(Client& c, uint64_t id) {
    krpc::Value v = c.stream(id);
    return v.null ? 0 : pb::dec_object(v.data);
}

const char* const SITUATIONS[] = {"pre_launch", "orbiting", "sub_orbital", "escaping",
                                  "flying",     "landed",   "splashed",    "docked"};
const char* const SPEED_MODES[] = {"orbit", "surface", "target"};
const char* const VESSEL_TYPES[] = {"base",  "debris",       "lander",  "plane", "probe", "relay",
                                    "rover", "ship",         "station", "space_object", "unknown", "eva",
                                    "flag",  "deployed_science_controller", "deployed_science_part",
                                    "dropped_part", "deployed_ground_part"};
const char* const SAS_MODES[] = {"stability_assist", "maneuver", "prograde",    "retrograde", "normal",
                                 "anti_normal",      "radial",   "anti_radial", "target",     "anti_target"};

template <size_t N>
std::string enum_name(const char* const (&names)[N], int value) {
    return value >= 0 && static_cast<size_t>(value) < N ? names[value] : std::to_string(value);
}

/// Streams owned by one panel; removed together (Python's clear()).
class Group {
public:
    explicit Group(Client& c) : c_(c) {}
    ~Group() { clear(); }
    Group(const Group&) = delete;
    Group& operator=(const Group&) = delete;
    void add(const std::string& name, const Call& call, double rate) { ids_[name] = c_.add_stream(call, rate); }
    void clear() {
        for (auto& kv : ids_) c_.remove_stream(kv.second);
        ids_.clear();
    }
    void remove(const std::string& name) {
        auto it = ids_.find(name);
        if (it == ids_.end()) return;
        c_.remove_stream(it->second);
        ids_.erase(it);
    }
    bool has(const std::string& name) const { return ids_.count(name) != 0; }
    uint64_t id(const std::string& name) const { return ids_.at(name); }
    const std::map<std::string, uint64_t>& all() const { return ids_; }

private:
    Client& c_;
    std::map<std::string, uint64_t> ids_;
};

/// Runs an optional step; a server error (RpcError: InvalidOperationException, ArgumentException...) or an
/// undecodable value calls `failed` instead. A broken link (ConnectionError) still ends the session.
template <typename Step, typename Failed>
void optional_step(Step step, Failed failed) {
    try {
        step();
    } catch (const krpc::ConnectionError&) {
        throw;
    } catch (const std::exception&) {
        failed();
    }
}

// ------------------------------------------------------------------------------------------- navigation
/// Optional navball streams, owned separately so a missing target never interrupts orbital telemetry.
class NavigationStreams {
public:
    /// `eva`: a kerbal on EVA. It has no SAS, RCS, throttle, engines or maneuver nodes, so none of them is read,
    /// and its attitude is re-based on its face (kerbal_attitude).
    NavigationStreams(Client& c, uint64_t vessel, double rate, bool eva = false)
        : c_(c), vessel_(vessel), rate_(rate), eva_(eva), common_(c), extra_(c), plugin_(c) {
        frame_ = object(c, sc("Vessel_get_SurfaceReferenceFrame", {obj(vessel)}));
        uint64_t f = object(c, sc("Vessel_Flight", {obj(vessel), obj(frame_)}));
        uint64_t control = object(c, sc("Vessel_get_Control", {obj(vessel)}));
        for (const char* name : {"Rotation", "Pitch", "Heading", "Roll", "GForce"})
            common_.add(name, sc(std::string("Flight_get_") + name, {obj(f)}), rate);
        common_.add("SpeedMode", sc("Control_get_SpeedMode", {obj(control)}), rate);
        for (const char* name : {"TargetDockingPort", "TargetVessel", "TargetBody"})
            common_.add(name, sc(std::string("get_") + name), rate);
        if (eva) return;
        for (const char* name : {"SAS", "SASMode", "RCS", "Throttle", "Nodes"})
            common_.add(name, sc(std::string("Control_get_") + name, {obj(control)}), rate);
        for (const char* name : {"Mass", "AvailableThrust", "SpecificImpulse"})
            common_.add(name, sc(std::string("Vessel_get_") + name, {obj(vessel)}), rate);
        // The throttle KSP applies, from KSPSerialIO.Hmi (0.19.7.3): kRPC's Control.Throttle reads kRPC's own pilot
        // state and stays 0 while the player flies at full throttle. An older plugin keeps the kRPC value.
        optional_step([&] { plugin_.add("Throttle", Call{"KSPHMIFlight", "Throttle", {}}, rate); }, [] {});
    }

    void invalidate() { key_valid_ = false; }

    std::optional<Navigation> sample() {
        auto f = [&](const char* n) { return static_cast<double>(pb::dec_float(c_.stream(common_.id(n)).data)); };
        auto b = [&](const char* n) { return pb::dec_bool(c_.stream(common_.id(n)).data); };
        auto rot = pb::dec_tuple(c_.stream(common_.id("Rotation")).data);
        if (rot.size() != 4) throw pb::DecodeError("expected a quaternion");
        Navigation n;
        n.rotation = {rot[0], rot[1], rot[2], rot[3]};
        n.pitch = f("Pitch"), n.heading = f("Heading"), n.roll = f("Roll");
        double g_force = f("GForce");
        int speed_mode = pb::dec_sint32(c_.stream(common_.id("SpeedMode")).data);
        n.eva = eva_;
        int sas_mode = 0;
        double throttle = 0, mass = 0, thrust = 0, isp = 0;
        std::vector<std::string> nodes;
        if (!eva_) {
            n.sas = b("SAS");
            sas_mode = pb::dec_sint32(c_.stream(common_.id("SASMode")).data);
            n.rcs = b("RCS");
            throttle = f("Throttle");
            if (plugin_.has("Throttle"))  // a value that does not decode drops the plugin stream: kRPC's from then on
                optional_step([&] { throttle = pb::dec_float(c_.stream(plugin_.id("Throttle")).data); }, [&] { plugin_.clear(); });
            nodes = pb::dec_items(c_.stream(common_.id("Nodes")).data);
            mass = f("Mass"), thrust = f("AvailableThrust"), isp = f("SpecificImpulse");
            if (std::isfinite(mass) && mass > 0) n.mass = mass;
            if (std::isfinite(thrust) && thrust >= 0) n.thrust = thrust;
        }
        uint64_t dock = stream_object(c_, common_.id("TargetDockingPort"));
        uint64_t target_vessel = stream_object(c_, common_.id("TargetVessel"));
        uint64_t body = stream_object(c_, common_.id("TargetBody"));
        for (double v : {n.rotation.x, n.rotation.y, n.rotation.z, n.rotation.w, n.pitch, n.heading, n.roll})
            if (!std::isfinite(v)) return std::nullopt;
        if (eva_) {  // the kerbal's face is its nose: KSP's NavBall reads a standing kerbal level, not pitch +90
            n.rotation = kerbal_attitude(n.rotation);
            const Euler e = euler(n.rotation);
            n.pitch = e.pitch, n.heading = e.heading, n.roll = e.roll;
        }

        std::string mode = enum_name(SPEED_MODES, speed_mode);
        uint64_t target = dock ? dock : target_vessel ? target_vessel : body;
        const char* target_class = dock ? "DockingPort" : target_vessel ? "Vessel" : "CelestialBody";
        uint64_t node = nodes.empty() ? 0 : pb::dec_object(nodes.front());
        auto key = std::make_tuple(mode, target, node);
        double now = monotonic();
        if (!key_valid_ || key != key_ || (retry_frame_at_ > 0 && now >= retry_frame_at_)) {
            extra_.clear();
            key_ = key;
            key_valid_ = true;
            retry_frame_at_ = 0;
            // Each optional marker group is independent. kRPC answers InvalidOperationException, e.g. "surface
            // speed reference frame is singular" on the launch pad: the attitude must still be shown.
            optional_step(
                [&] {
                    // The speed frames follow the body/surface/target velocity. The orbital_reference_frame
                    // co-moves with the vessel and reads zero speed.
                    std::string m = mode;
                    m[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(m[0])));
                    uint64_t frame = object(c_, sc("Vessel_get_" + m + "SpeedReferenceFrame", {obj(vessel_)}));
                    if (!frame) throw RpcError("no speed reference frame");
                    uint64_t flight = object(c_, sc("Vessel_Flight", {obj(vessel_), obj(frame)}));
                    extra_.add("speed", sc("Flight_get_Speed", {obj(flight)}), rate_);
                    const std::pair<const char*, std::vector<double>> dirs[] = {
                        {"prograde", {0, 1, 0}}, {"normal", {0, 0, 1}}, {"radial", {-1, 0, 0}}};
                    for (const auto& [name, v] : dirs)
                        extra_.add(name, sc("TransformDirection", {pb::enc_tuple(v), obj(frame), obj(frame_)}), rate_);
                },
                [&] { drop({"speed", "prograde", "normal", "radial"}); });  // no target or zero relative velocity
            if (target)
                optional_step(
                    [&] {
                        extra_.add("target", sc(std::string(target_class) + "_Position", {obj(target), obj(frame_)}),
                                   rate_);
                    },
                    [&] { drop({"target"}); });
            if (node)
                optional_step(
                    [&] {
                        extra_.add("maneuver", sc("Node_BurnVector", {obj(node), obj(frame_)}), rate_);
                        extra_.add("node_remaining", sc("Node_get_RemainingDeltaV", {obj(node)}), rate_);
                        extra_.add("node_dv", sc("Node_get_DeltaV", {obj(node)}), rate_);
                        extra_.add("node_time", sc("Node_get_TimeTo", {obj(node)}), rate_);
                    },
                    [&] { drop({"maneuver", "node_remaining", "node_dv", "node_time"}); });
        }
        std::vector<std::string> failed;
        for (const auto& [name, id] : extra_.all()) {
            try {
                std::string data = c_.stream(id).data;
                if (name == "speed") n.speed = pb::dec_double(data);
                else if (name == "prograde") n.prograde = vec3(data);
                else if (name == "normal") n.normal = vec3(data);
                else if (name == "radial") n.radial = vec3(data);
                else if (name == "target") n.target = vec3(data);
                else if (name == "maneuver") n.maneuver = vec3(data);
                else if (name == "node_remaining") n.node_remaining = pb::dec_double(data);
                else if (name == "node_dv") n.node_dv = pb::dec_double(data);
                else if (name == "node_time") n.node_time = pb::dec_double(data);
            } catch (const krpc::ConnectionError&) {
                throw;
            } catch (const std::exception&) {
                failed.push_back(name);  // target/node removed or frame became singular between updates
            }
        }
        if (!failed.empty()) drop(failed);
        n.speed_mode = mode;
        n.sas_mode = enum_name(SAS_MODES, sas_mode);
        n.throttle = std::isfinite(throttle) ? std::max(0.0, std::min(1.0, throttle)) : 0;
        n.g_force = std::isfinite(g_force) ? g_force : 0;
        n.burn_seconds = burn_time(n.node_remaining.value_or(0), mass, thrust, isp);
        return n;
    }

private:
    /// Remove failing optional streams and rebuild them shortly, without a rebuild every sample.
    void drop(const std::vector<std::string>& names) {
        for (const auto& name : names) extra_.remove(name);
        retry_frame_at_ = monotonic() + .5;
    }

    Client& c_;
    uint64_t vessel_, frame_ = 0;
    double rate_;
    bool eva_;
    Group common_, extra_, plugin_;
    std::tuple<std::string, uint64_t, uint64_t> key_;
    bool key_valid_ = false;
    double retry_frame_at_ = 0;
};

// ------------------------------------------------------------------------------------------- cockpit panel
/// The cockpit panel's switches, action groups, parachutes, next stage and time warp. Created only while that
/// scene is shown (KrpcSource::set_cockpit), dropped when it is hidden.
///
/// Everything the panel reads every sample is a stream, including the part lists (which switches are fitted,
/// the parachutes, all parts) and the current stage, so a sample costs no synchronous call. The work that needs
/// calls (adding the streams, re-creating the parachute streams, reading Part.Stage / Part.Title to find what
/// the next stage fires) is queued and run a few calls at a time, within STEP_BUDGET seconds per sample: from a
/// laptop on Wi-Fi a kRPC call takes about 50 ms, and a blocking scan of 90 parts delayed the first sample
/// and every queued click by seconds (2026-11-16).
class CockpitStreams {
public:
    static constexpr double POLL = 1.0, STEP_BUDGET = 0.04, LIST_RATE = 1.0;
    static constexpr size_t MAX_CHUTES = 16;

    CockpitStreams(Client& c, uint64_t vessel, double rate) : c_(c), rate_(rate), controls_(c), lists_(c), chutes_(c) {
        control_ = object(c, sc("Vessel_get_Control", {obj(vessel)}));
        parts_ = object(c, sc("Vessel_get_Parts", {obj(vessel)}));
        if (!control_ || !parts_) throw RpcError("no vessel control or parts");
        static const char* const props[] = {"ReactionWheels", "Gear",     "Lights",    "Brakes", "SolarPanels",
                                            "Antennas",       "Radiators", "CargoBays", "Intakes", "Abort", "StageLock"};
        for (const char* p : props)
            later([this, p] { controls_.add(p, sc(std::string("Control_get_") + p, {obj(control_)}), rate_); });
        for (int n = 1; n <= 10; ++n)  // kRPC group 0 is custom group 10
            later([this, n] {
                controls_.add("group" + std::to_string(n),
                              sc("Control_GetActionGroup", {obj(control_), pb::enc_uint32(uint32_t(n % 10))}), rate_);
            });
        later([this] { controls_.add("warp", sc("get_WarpRate"), rate_); });
        later([this] { lists_.add("current", sc("Control_get_CurrentStage", {obj(control_)}), LIST_RATE); });
        for (const char* l : {"ReactionWheels", "Legs", "Wheels", "Lights", "SolarPanels", "Antennas", "Radiators",
                              "CargoBays", "Intakes", "Parachutes", "All"})
            later([this, l] { lists_.add(l, sc(std::string("Parts_get_") + l, {obj(parts_)}), LIST_RATE); });
    }

    Cockpit sample(double now) {
        const double start = monotonic();
        while (!work_.empty() && monotonic() - start < STEP_BUDGET) {
            auto step = std::move(work_.front());
            work_.pop_front();
            optional_step(step, [] {});  // a failing step only leaves its value unknown
        }
        if (now >= next_poll_) poll(), next_poll_ = now + POLL;
        Cockpit k = slow_;
        auto flag = [&](const std::string& name) -> std::optional<bool> {
            std::optional<bool> v;
            if (controls_.has(name))
                optional_step([&] { v = pb::dec_bool(c_.stream(controls_.id(name)).data); }, [&] { controls_.remove(name); });
            return v;
        };
        static const char* const switch_props[COCKPIT_SWITCHES] = {"ReactionWheels", "Gear",      "Lights",
                                                                   "Brakes",         "SolarPanels", "Antennas",
                                                                   "Radiators",      "CargoBays", "Intakes"};
        for (int i = 0; i < COCKPIT_SWITCHES; ++i) k.switches[size_t(i)].on = flag(switch_props[i]);
        k.abort = flag("Abort"), k.stage_lock = flag("StageLock");
        for (int n = 1; n <= 10; ++n) k.groups[size_t(n - 1)] = flag("group" + std::to_string(n));
        if (controls_.has("warp"))
            optional_step([&] {
                const double w = pb::dec_float(c_.stream(controls_.id("warp")).data);
                if (std::isfinite(w) && w > 0) k.warp_rate = w;
            }, [&] { controls_.remove("warp"); });
        unsigned states = 0;
        int worst = -1;
        for (const uint64_t chute : std::vector<uint64_t>(chute_ids_)) {  // a copy: a failure clears the list
            const std::string key = std::to_string(chute);
            if (!chutes_.has(key + ".state")) continue;  // its streams are still queued
            optional_step([&] {
                const int state = pb::dec_sint32(c_.stream(chutes_.id(key + ".state")).data);
                if (state >= 0 && state < CHUTE_STATES) states |= 1u << state;
                if ((state == CHUTE_STOWED || state == CHUTE_ARMED) && chutes_.has(key + ".safe")) {
                    const int safe = pb::dec_sint32(c_.stream(chutes_.id(key + ".safe")).data);
                    if (safe >= 0 && safe <= 2) worst = std::max(worst, safe);  // 3 = none (not a stock chute)
                }
            }, [&] { chute_ids_.clear(), chutes_.clear(); });  // re-created by the next poll
        }
        k.chute_states = states;
        if (worst >= 0) k.chute_safety = worst;
        return k;
    }

private:
    void later(std::function<void()> step) { work_.push_back(std::move(step)); }

    /// A part list stream's object ids; nothing while its stream is missing or failing.
    std::optional<std::vector<uint64_t>> list(const std::string& name) {
        if (!lists_.has(name)) return std::nullopt;
        std::optional<std::vector<uint64_t>> ids;
        optional_step([&] {
            std::vector<uint64_t> out;
            for (const auto& item : pb::dec_items(c_.stream(lists_.id(name)).data)) out.push_back(pb::dec_object(item));
            ids = std::move(out);
        }, [&] { lists_.remove(name); });
        return ids;
    }

    /// Read the part list streams (no calls) and queue what changed: parachute streams, a next-stage scan.
    void poll() {
        auto fitted = [&](CockpitSwitch s, std::initializer_list<const char*> lists) {
            size_t total = 0;
            for (const char* l : lists) {
                const auto ids = list(l);
                if (!ids) return;  // unknown: keep the last value
                total += ids->size();
            }
            slow_.at(s).fitted = total > 0;
        };
        fitted(CockpitSwitch::ReactionWheels, {"ReactionWheels"});
        fitted(CockpitSwitch::Gear, {"Legs", "Wheels"});
        fitted(CockpitSwitch::Lights, {"Lights"});
        fitted(CockpitSwitch::SolarPanels, {"SolarPanels"});
        fitted(CockpitSwitch::Antennas, {"Antennas"});
        fitted(CockpitSwitch::Radiators, {"Radiators"});
        fitted(CockpitSwitch::CargoBays, {"CargoBays"});
        fitted(CockpitSwitch::Intakes, {"Intakes"});
        if (auto chutes = list("Parachutes")) {
            if (chutes->size() > MAX_CHUTES) chutes->resize(MAX_CHUTES);
            slow_.chutes = int(chutes->size());
            if (*chutes != chute_ids_) {
                chutes_.clear();
                chute_ids_ = *chutes;
                for (const uint64_t id : chute_ids_)
                    later([this, id] {
                        if (std::find(chute_ids_.begin(), chute_ids_.end(), id) == chute_ids_.end()) return;  // gone
                        const std::string key = std::to_string(id);
                        chutes_.add(key + ".state", sc("Parachute_get_State", {obj(id)}), rate_);
                        chutes_.add(key + ".safe", sc("Parachute_get_SafeState", {obj(id)}), rate_);
                    });
            }
        }
        // The next stage: parts whose activation stage is the current stage - 1, scanned again in small steps when
        // the current stage or the part set changes (staging, docking, decoupling). A newer scan drops the older.
        const auto all = list("All");
        std::optional<int> current;
        if (lists_.has("current"))
            optional_step([&] { current = pb::dec_sint32(c_.stream(lists_.id("current")).data); },
                          [&] { lists_.remove("current"); });
        if (!all || !current) return;
        if (*current == scan_stage_ && *all == scan_parts_) return;
        scan_stage_ = *current, scan_parts_ = *all;
        slow_.next_known = false, slow_.next_stage.clear();  // "--" while the new scan runs
        const int generation = ++scan_generation_;
        auto found = std::make_shared<std::vector<std::pair<std::string, int>>>();
        for (const uint64_t part : scan_parts_)
            later([this, part, generation, found] {
                if (generation != scan_generation_) return;
                if (pb::dec_sint32(c_.invoke(sc("Part_get_Stage", {obj(part)})).data) != scan_stage_ - 1) return;
                const std::string title = get_string(c_, sc("Part_get_Title", {obj(part)}));
                auto it = std::find_if(found->begin(), found->end(), [&](const auto& p) { return p.first == title; });
                if (it == found->end()) found->emplace_back(title, 1);
                else ++it->second;
            });
        later([this, generation, found] {
            if (generation != scan_generation_) return;
            slow_.next_stage = *found;
            slow_.next_known = true;
        });
    }

    Client& c_;
    uint64_t control_ = 0, parts_ = 0;
    double rate_;
    Group controls_, lists_, chutes_;
    std::deque<std::function<void()>> work_;
    std::vector<uint64_t> chute_ids_, scan_parts_;
    int scan_stage_ = -1000, scan_generation_ = 0;
    Cockpit slow_;
    double next_poll_ = -1e9;
};

// ------------------------------------------------------------------------------------------- docking
/// The DOCKING scene's kRPC reads (docking.hpp), created only while that scene is shown (KrpcSource::set_docking).
///
/// Which ports: the target and the vessel's "control from here" part are streams (2 Hz). When one of them changes,
/// and every RESELECT seconds while the choice is automatic (no controlling port, or a target vessel rather than a
/// port), the ports are chosen again with a few synchronous calls: the own port is the controlling part's port, else
/// the first free port facing the target; the target is the targeted port, else the target vessel's nearest free
/// port, else its centre of mass. The geometry is then streamed at GEOMETRY_RATE in the own port's ReferenceFrame:
/// the target port's position, direction, its bottom axis (TransformDirection) and its part's velocity, or the target
/// vessel's position and velocity. At most MAX_PORTS ports are looked at per vessel. Read only.
class DockingStreams {
public:
    static constexpr double KEY_RATE = 2, GEOMETRY_RATE = 15, RESELECT = 5;
    static constexpr size_t MAX_PORTS = 8;

    DockingStreams(Client& c, uint64_t vessel) : c_(c), keys_(c), geometry_(c) {
        parts_ = object(c, sc("Vessel_get_Parts", {obj(vessel)}));
        vessel_frame_ = object(c, sc("Vessel_get_ReferenceFrame", {obj(vessel)}));
        if (!parts_ || !vessel_frame_) throw RpcError("no vessel parts or reference frame");
        keys_.add("port", sc("get_TargetDockingPort"), KEY_RATE);
        keys_.add("vessel", sc("get_TargetVessel"), KEY_RATE);
        keys_.add("body", sc("get_TargetBody"), KEY_RATE);
        keys_.add("control", sc("Parts_get_Controlling", {obj(parts_)}), KEY_RATE);
        keys_.add("ports", sc("Parts_get_DockingPorts", {obj(parts_)}), KEY_RATE);
    }

    Docking sample(double now) {
        Key key;
        key.port = stream_object(c_, keys_.id("port"));
        key.vessel = stream_object(c_, keys_.id("vessel"));
        key.body = stream_object(c_, keys_.id("body"));
        key.control = stream_object(c_, keys_.id("control"));
        for (const auto& item : pb::dec_items(c_.stream(keys_.id("ports")).data)) {
            key.ports.push_back(pb::dec_object(item));
            if (key.ports.size() == MAX_PORTS) break;
        }
        if (!chosen_ || !(key == key_) || (automatic_ && now >= reselect_at_)) {
            key_ = key;
            choose();
            reselect_at_ = now + RESELECT;
        }
        Docking d = base_;
        if (geometry_.has("own_state")) d.own_state = state(geometry_.id("own_state"));
        if (geometry_.has("target_state")) d.target_state = state(geometry_.id("target_state"));
        if (geometry_.has("docked")) {
            const uint64_t part = stream_object(c_, geometry_.id("docked"));
            if (part != docked_part_) {
                docked_part_ = part;
                docked_title_ = part ? get_string(c_, sc("Part_get_Title", {obj(part)})) : "";
            }
            d.docked_to = docked_title_;
        }
        if (geometry_.has("pos") && geometry_.has("vel")) {
            try {
                d.position = vec3(c_.stream(geometry_.id("pos")).data);
                d.velocity = vec3(c_.stream(geometry_.id("vel")).data);
                if (geometry_.has("dir")) d.facing = vec3(c_.stream(geometry_.id("dir")).data);
                if (geometry_.has("bottom")) d.bottom = vec3(c_.stream(geometry_.id("bottom")).data);
                d.geometry = d.position.finite() && d.velocity.finite();
            } catch (const krpc::ConnectionError&) {
                throw;
            } catch (const std::exception&) {  // the target left physics range or was destroyed: choose again soon
                d.geometry = false, d.facing.reset(), d.bottom.reset();
                reselect_at_ = std::min(reselect_at_, now + 1);
                automatic_ = true;
            }
        }
        return d;
    }

private:
    struct Key {
        uint64_t port = 0, vessel = 0, body = 0, control = 0;
        std::vector<uint64_t> ports;
        bool operator==(const Key& o) const {
            return port == o.port && vessel == o.vessel && body == o.body && control == o.control && ports == o.ports;
        }
    };

    std::string state(uint64_t id) {
        static const char* const names[] = {"ready", "docked", "docking", "undocking", "shielded", "moving"};
        return enum_name(names, pb::dec_sint32(c_.stream(id).data));
    }
    std::string port_state(uint64_t port) {
        static const char* const names[] = {"ready", "docked", "docking", "undocking", "shielded", "moving"};
        return enum_name(names, pb::dec_sint32(c_.invoke(sc("DockingPort_get_State", {obj(port)})).data));
    }
    uint64_t port_frame(uint64_t port) {
        auto it = frames_.find(port);
        if (it != frames_.end()) return it->second;
        const uint64_t f = object(c_, sc("DockingPort_get_ReferenceFrame", {obj(port)}));
        return frames_[port] = f;
    }
    std::string title(uint64_t part) {
        auto it = titles_.find(part);
        if (it != titles_.end()) return it->second;
        return titles_[part] = get_string(c_, sc("Part_get_Title", {obj(part)}));
    }
    std::string port_title(uint64_t port) { return title(object(c_, sc("DockingPort_get_Part", {obj(port)}))); }
    /// The target (port or vessel) position in `frame`.
    Vec3 target_position(uint64_t target, bool port, uint64_t frame) {
        return vec3(c_.invoke(sc(port ? "DockingPort_Position" : "Vessel_Position", {obj(target), obj(frame)})).data);
    }

    /// Choose both ports and rebuild the geometry streams (synchronous calls; see the class comment).
    void choose() {
        geometry_.clear();
        chosen_ = true;
        automatic_ = false;
        base_ = Docking{};
        base_.own_ports = int(key_.ports.size());
        // The target first: the own port that faces it depends on where it is.
        uint64_t target = 0;
        bool target_port = false;
        if (key_.port) {
            target = key_.port, target_port = true;
            base_.target = Docking::Target::Port;
        } else if (key_.vessel) {
            base_.target = Docking::Target::Vessel;
            base_.target_name = get_string(c_, sc("Vessel_get_Name", {obj(key_.vessel)}));
            base_.target_vessel = base_.target_name;
            target = key_.vessel;
            automatic_ = true;  // its nearest free port changes as we move
        } else if (key_.body) {
            base_.target = Docking::Target::Body;
            base_.target_name = get_string(c_, sc("CelestialBody_get_Name", {obj(key_.body)}));
        }
        // The own port: "control from here", else the first free port facing the target, else the first port.
        uint64_t own = 0;
        if (key_.control) {
            if (key_.control != control_part_)
                control_part_ = key_.control, control_port_ = object(c_, sc("Part_get_DockingPort", {obj(key_.control)}));
            own = control_port_;
            base_.own_controlling = own != 0;
        }
        if (!own && !key_.ports.empty()) {
            if (key_.ports.size() > 1) automatic_ = true;
            double best = -2;
            for (const uint64_t p : key_.ports) {
                if (port_state(p) != "ready") continue;
                double facing = -1;
                if (target) {
                    const Vec3 at = target_position(target, target_port, port_frame(p));
                    const double len = std::sqrt(dot(at, at));
                    facing = len > 1e-6 ? at.y / len : -1;
                }
                if (facing > best) best = facing, own = p;
            }
            if (!own) own = key_.ports.front();
        }
        const uint64_t frame = own ? port_frame(own) : vessel_frame_;
        if (own) {
            base_.own_name = port_title(own);
            geometry_.add("own_state", sc("DockingPort_get_State", {obj(own)}), KEY_RATE);
            geometry_.add("docked", sc("DockingPort_get_DockedPart", {obj(own)}), KEY_RATE);
        }
        // A target vessel: its nearest free port, else its centre of mass.
        if (base_.target == Docking::Target::Vessel) {
            const uint64_t parts = object(c_, sc("Vessel_get_Parts", {obj(key_.vessel)}));
            const auto ports = parts ? pb::dec_items(c_.invoke(sc("Parts_get_DockingPorts", {obj(parts)})).data)
                                     : std::vector<std::string>{};
            double nearest = 1e300;
            for (size_t i = 0; i < ports.size() && i < MAX_PORTS; ++i) {
                const uint64_t p = pb::dec_object(ports[i]);
                if (port_state(p) != "ready") continue;
                const Vec3 at = target_position(p, true, frame);
                const double d2 = dot(at, at);
                if (d2 < nearest) nearest = d2, target = p, target_port = true;
            }
            if (target_port) base_.target = Docking::Target::VesselPort;
        }
        if (target_port) {
            const uint64_t part = object(c_, sc("DockingPort_get_Part", {obj(target)}));
            base_.target_name = title(part);
            if (base_.target_vessel.empty()) {
                const uint64_t vessel = object(c_, sc("Part_get_Vessel", {obj(part)}));
                if (vessel) base_.target_vessel = get_string(c_, sc("Vessel_get_Name", {obj(vessel)}));
            }
            geometry_.add("target_state", sc("DockingPort_get_State", {obj(target)}), KEY_RATE);
            geometry_.add("pos", sc("DockingPort_Position", {obj(target), obj(frame)}), GEOMETRY_RATE);
            geometry_.add("vel", sc("Part_Velocity", {obj(part), obj(frame)}), GEOMETRY_RATE);
            geometry_.add("dir", sc("DockingPort_Direction", {obj(target), obj(frame)}), GEOMETRY_RATE);
            geometry_.add("bottom", sc("TransformDirection", {pb::enc_tuple({0, 0, 1}), obj(port_frame(target)), obj(frame)}),
                          GEOMETRY_RATE);
        } else if (base_.target == Docking::Target::Vessel) {
            geometry_.add("pos", sc("Vessel_Position", {obj(target), obj(frame)}), GEOMETRY_RATE);
            geometry_.add("vel", sc("Vessel_Velocity", {obj(target), obj(frame)}), GEOMETRY_RATE);
        }
        static const char* const kinds[] = {"none", "body", "port", "nearest free port", "centre of mass"};
        const std::string line =
            "docking: own " + (own ? base_.own_name + (base_.own_controlling ? " (control from here)" : " (facing the target)")
                                   : std::string("vessel centre (no port)")) +
            ", target " + kinds[int(base_.target)] +
            (base_.target_name.empty() ? "" : " " + base_.target_name) +
            (base_.target_vessel.empty() || base_.target_vessel == base_.target_name ? "" : " on " + base_.target_vessel);
        if (line != logged_) log::info(LOG, line), logged_ = line;
    }

    Client& c_;
    uint64_t parts_ = 0, vessel_frame_ = 0;
    Group keys_, geometry_;
    Key key_;
    bool chosen_ = false, automatic_ = false;
    double reselect_at_ = 0;
    Docking base_;
    uint64_t control_part_ = 0, control_port_ = 0, docked_part_ = 0;
    std::string docked_title_, logged_;
    std::map<uint64_t, uint64_t> frames_;
    std::map<uint64_t, std::string> titles_;
};

// ------------------------------------------------------------------------------------------- maneuver orbit
/// The orbit after the first maneuver node (Node.orbit) as state vectors at the node's UT, read with
/// Orbit.position_at / velocity_at in the body's non-rotating frame, the frame of the current orbit. Only the node
/// identity, UT and delta-v components are streamed (2 Hz); the post-burn state is fetched again only when they
/// change, or every few seconds (KSP re-plans the patch from the current orbit, e.g. during the burn).
/// Optional: any server error means no dashed orbit, retried after a second; the session never ends because of it.
class ManeuverStreams {
public:
    ManeuverStreams(Client& c, uint64_t vessel, uint64_t body, uint64_t frame)
        : c_(c), body_(body), frame_(frame), common_(c), node_(c) {
        uint64_t control = object(c, sc("Vessel_get_Control", {obj(vessel)}));
        common_.add("nodes", sc("Control_get_Nodes", {obj(control)}), 2);
        optional_step([&] { soi_ = get_double(c, sc("CelestialBody_get_SphereOfInfluence", {obj(body)})); },
                      [&] { soi_ = 0; });  // unknown: draw without the sphere of influence limit
    }

    /// Forget the node after a failure; streams are re-created after `retry` seconds.
    void invalidate(double retry = 1.0) {
        node_.clear();
        node_id_ = 0;
        key_valid_ = false;
        result_.reset();
        retry_at_ = monotonic() + retry;
    }

    std::optional<ManeuverOrbit> sample(double mu) {
        double now = monotonic();
        if (now < retry_at_) return std::nullopt;
        auto nodes = pb::dec_items(c_.stream(common_.id("nodes")).data);
        uint64_t node = nodes.empty() ? 0 : pb::dec_object(nodes.front());
        if (node != node_id_) {
            node_.clear();
            node_id_ = node;
            key_valid_ = false;
            result_.reset();
            if (node)
                for (const char* name : {"UT", "Prograde", "Normal", "Radial"})
                    node_.add(name, sc(std::string("Node_get_") + name, {obj(node)}), 2);
        }
        if (!node) return std::nullopt;
        std::array<double, 4> key{};
        int i = 0;
        for (const char* name : {"UT", "Prograde", "Normal", "Radial"})
            key[i++] = pb::dec_double(c_.stream(node_.id(name)).data);
        if (!key_valid_ || key != key_ || now >= refresh_at_) {
            std::optional<ManeuverOrbit> fresh = compute(node, key[0], mu);  // throws: caller invalidates
            // Bit-identical values keep the display's dashed-line cache.
            if (!(fresh && result_ && fresh->position == result_->position && fresh->velocity == result_->velocity &&
                  fresh->ut == result_->ut))
                result_ = fresh;
            key_ = key;
            key_valid_ = true;
            refresh_at_ = now + 2.0;
        }
        return result_;
    }

private:
    std::optional<ManeuverOrbit> compute(uint64_t node, double ut, double mu) {
        uint64_t orbit = object(c_, sc("Node_get_Orbit", {obj(node)}));
        if (!orbit) return std::nullopt;
        // A node placed after a sphere of influence change belongs to another body's frame: not drawn.
        if (object(c_, sc("Orbit_get_Body", {obj(orbit)})) != body_) return std::nullopt;
        std::vector<std::string> args{obj(orbit), pb::enc_double(ut), obj(frame_)};
        Vec3 position = vec3(c_.invoke(sc("Orbit_PositionAt", args)).data);
        Vec3 velocity = vec3(c_.invoke(sc("Orbit_VelocityAt", args)).data);
        if (!position.finite() || !velocity.finite()) return std::nullopt;
        ManeuverOrbit m{position, velocity, ut, soi_};
        if (!checked_) {  // once per vessel session: does the state agree with kRPC's own elements?
            checked_ = true;
            optional_step(
                [&] {
                    double periapsis = get_double(c_, sc("Orbit_get_Periapsis", {obj(orbit)}));
                    auto conic = OrbitState{position, velocity, mu, {}}.conic();
                    if (conic && std::fabs(conic->periapsis() - periapsis) > .01 * periapsis + 1000)
                        log::warning(LOG, fmt::str("maneuver orbit: periapsis %.0f m from state vectors, %.0f m from "
                                                   "kRPC (frame mismatch?)", conic->periapsis(), periapsis));
                    else
                        log::info(LOG, fmt::str("maneuver orbit: periapsis %.0f m agrees with kRPC", periapsis));
                },
                [] {});
        }
        return m;
    }

    Client& c_;
    uint64_t body_, frame_;
    double soi_ = 0;
    Group common_, node_;
    uint64_t node_id_ = 0;
    std::array<double, 4> key_{};
    bool key_valid_ = false, checked_ = false;
    double refresh_at_ = 0, retry_at_ = 0;
    std::optional<ManeuverOrbit> result_;
};

// ------------------------------------------------------------------------------------------- target and encounters
/// The target's orbit, the closest approach to it and moon sphere of influence entries, for ORBIT (KSP's map view).
/// Only the target identities and the node list are streamed (2 Hz); everything else is read about once a second
/// (at once when the target or the node changes), all in the body's non-rotating frame of the current orbit.
/// Each part is optional on its own: a server error drops only that value until the next refresh, logged once.
class TargetStreams {
public:
    struct Result {
        std::optional<TargetOrbit> target;
        std::optional<ClosestApproach> approach;
        std::vector<Encounter> encounters;
        std::vector<SystemBody> satellites;
        std::optional<Vec3> sun;
    };

    /// `eva`: a kerbal cannot plan maneuvers, so there is no node list to read.
    TargetStreams(Client& c, uint64_t vessel, uint64_t orbit, uint64_t body, uint64_t frame, bool eva = false)
        : c_(c), orbit_(orbit), body_(body), frame_(frame), streams_(c) {
        uint64_t control = object(c, sc("Vessel_get_Control", {obj(vessel)}));
        if (!eva) streams_.add("nodes", sc("Control_get_Nodes", {obj(control)}), 2);
        streams_.add("vessel", sc("get_TargetVessel"), 2);
        streams_.add("body", sc("get_TargetBody"), 2);
    }

    const Result& sample(double ut) {
        auto nodes = streams_.has("nodes") ? pb::dec_items(c_.stream(streams_.id("nodes")).data) : std::vector<std::string>{};
        uint64_t node = nodes.empty() ? 0 : pb::dec_object(nodes.front());
        auto key = std::make_tuple(stream_object(c_, streams_.id("vessel")), stream_object(c_, streams_.id("body")), node);
        double now = monotonic();
        if (key == key_ && now < refresh_at_) return result_;
        key_ = key;
        refresh_at_ = now + 1.0;
        result_ = Result{};
        const uint64_t vessel = std::get<0>(key), body = std::get<1>(key), n = std::get<2>(key);
        uint64_t target = 0;  // the target's orbit object
        part("target orbit", [&] { target = read_target(vessel, body, ut); });
        uint64_t path = orbit_;  // KSP plans approaches on the post-maneuver orbit
        if (n) part("maneuver path", [&] {
            uint64_t o = object(c_, sc("Node_get_Orbit", {obj(n)}));
            path = o && object(c_, sc("Orbit_get_Body", {obj(o)})) == body_ ? o : 0;
        });
        if (target && path) part("closest approach", [&] { read_approach(path, target, n != 0); });
        part("encounter", [&] { read_encounter(orbit_, false, ut); });
        if (n && path && path != orbit_) part("planned encounter", [&] { read_encounter(path, true, ut); });
        part("satellites", [&] { read_satellites(ut); });
        part("sun direction", [&] { read_sun(); });
        return result_;
    }

private:
    struct BodyInfo {
        std::string name;
        double radius = 0, mu = 0, soi = 0;
        uint64_t orbit = 0, parent = 0;
    };

    template <typename Step>
    void part(const char* what, Step step) {
        try {
            step();
            failed_.erase(what);
        } catch (const krpc::ConnectionError&) {
            throw;
        } catch (const std::exception& e) {
            if (failed_.insert(what).second) log::warning(LOG, std::string(what) + " unavailable: " + short_error(e));
        }
    }

    const BodyInfo& body_info(uint64_t id) {
        auto it = bodies_.find(id);
        if (it != bodies_.end()) return it->second;
        BodyInfo b;
        b.name = fmt::body(get_string(c_, sc("CelestialBody_get_Name", {obj(id)})));
        b.radius = get_double(c_, sc("CelestialBody_get_EquatorialRadius", {obj(id)}));
        b.mu = get_double(c_, sc("CelestialBody_get_GravitationalParameter", {obj(id)}));
        b.soi = get_double(c_, sc("CelestialBody_get_SphereOfInfluence", {obj(id)}));
        b.orbit = object(c_, sc("CelestialBody_get_Orbit", {obj(id)}));  // null for the Sun
        b.parent = b.orbit ? object(c_, sc("Orbit_get_Body", {obj(b.orbit)})) : 0;
        return bodies_.emplace(id, std::move(b)).first->second;
    }

    std::pair<Vec3, Vec3> state_at(uint64_t orbit, double ut) {
        std::vector<std::string> args{obj(orbit), pb::enc_double(ut), obj(frame_)};
        return {vec3(c_.invoke(sc("Orbit_PositionAt", args)).data), vec3(c_.invoke(sc("Orbit_VelocityAt", args)).data)};
    }

    /// Only a target that orbits the same body shares the frame: a vessel around another planet is not drawn.
    uint64_t read_target(uint64_t vessel, uint64_t body, double ut) {
        TargetOrbit t;
        uint64_t orbit = 0;
        if (vessel) {
            if (vessel != name_id_) target_name_ = get_string(c_, sc("Vessel_get_Name", {obj(vessel)})), name_id_ = vessel;
            t.name = target_name_;
            orbit = object(c_, sc("Vessel_get_Orbit", {obj(vessel)}));
            if (!orbit || object(c_, sc("Orbit_get_Body", {obj(orbit)})) != body_) return 0;
        } else if (body && body != body_) {
            const BodyInfo& b = body_info(body);
            if (b.parent != body_) return 0;
            t.name = b.name, t.body = true, t.radius = b.radius, orbit = b.orbit;
        } else {
            return 0;
        }
        auto [position, velocity] = state_at(orbit, ut);
        if (!position.finite() || !velocity.finite()) return 0;
        t.position = position, t.velocity = velocity;
        result_.target = t;
        return orbit;
    }

    void read_approach(uint64_t path, uint64_t target, bool planned) {
        ClosestApproach a;
        a.planned = planned;
        try {  // this install's kRPC: Orbit.NextClosestApproach returns a ClosestApproach object
            uint64_t ca = object(c_, sc("Orbit_NextClosestApproach", {obj(path), obj(target)}));
            if (!ca) return;
            a.ut = get_double(c_, sc("ClosestApproach_get_UT", {obj(ca)}));
            a.vessel = vec3(c_.invoke(sc("ClosestApproach_Position", {obj(ca), obj(frame_)})).data);
            a.target = vec3(c_.invoke(sc("ClosestApproach_TargetPosition", {obj(ca), obj(frame_)})).data);
        } catch (const RpcError&) {  // older kRPC builds: the time only, then both orbits at that time
            a.ut = get_double(c_, sc("Orbit_TimeOfClosestApproach", {obj(path), obj(target)}));
            a.vessel = state_at(path, a.ut).first;
            a.target = state_at(target, a.ut).first;
        }
        if (std::isfinite(a.ut) && a.vessel.finite() && a.target.finite()) result_.approach = a;
    }

    /// The current body's moons (planets when it is the Sun) where they are now, for ORBIT's context.
    void read_satellites(double ut) {
        if (!satellites_known_) {
            satellites_.clear();
            for (const auto& item : pb::dec_items(c_.invoke(sc("CelestialBody_get_Satellites", {obj(body_)})).data))
                satellites_.push_back(pb::dec_object(item));
            satellites_known_ = true;
        }
        for (uint64_t id : satellites_) {
            const BodyInfo& b = body_info(id);
            if (!b.orbit) continue;
            auto [position, velocity] = state_at(b.orbit, ut);
            if (position.finite() && velocity.finite())
                result_.satellites.push_back(SystemBody{b.name, b.radius, b.soi, position, velocity});
        }
    }

    /// Unit vector from the body to the Sun (the root of the body tree); nothing around the Sun itself.
    void read_sun() {
        if (!sun_known_) {
            uint64_t id = body_;
            for (int i = 0; i < 8 && body_info(id).parent; ++i) id = body_info(id).parent;
            sun_ = id == body_ ? 0 : id;
            sun_known_ = true;
        }
        if (!sun_) return;
        const Vec3 p = vec3(c_.invoke(sc("CelestialBody_Position", {obj(sun_), obj(frame_)})).data);
        result_.sun = unit(p);
    }

    /// A moon's sphere of influence ahead on `orbit`: the patch inside it, around the moon's position at the entry.
    void read_encounter(uint64_t orbit, bool planned, double ut) {
        double after = get_double(c_, sc("Orbit_get_TimeToSOIChange", {obj(orbit)}));
        if (!std::isfinite(after) || after < 0) return;
        uint64_t next = object(c_, sc("Orbit_get_NextOrbit", {obj(orbit)}));
        if (!next) return;
        uint64_t moon = object(c_, sc("Orbit_get_Body", {obj(next)}));
        if (!moon || moon == body_) return;
        const BodyInfo& b = body_info(moon);
        if (b.parent != body_ || !b.orbit) return;  // escaping into the parent's sphere: not an encounter
        Encounter e;
        e.body = b.name, e.radius = b.radius, e.mu = b.mu, e.soi = b.soi;
        e.ut = ut + after, e.planned = planned;
        // Both states come from orbits around the current body, so the frame semantics of future positions agree.
        auto [vessel, vessel_velocity] = state_at(orbit, e.ut);
        auto [center, moon_velocity] = state_at(b.orbit, e.ut);
        e.center = center, e.position = vessel - center, e.velocity = vessel_velocity - moon_velocity;
        if (e.center.finite() && e.position.finite() && e.velocity.finite() && e.mu > 0) result_.encounters.push_back(e);
    }

    Client& c_;
    uint64_t orbit_, body_, frame_;
    Group streams_;
    std::tuple<uint64_t, uint64_t, uint64_t> key_{~0ull, ~0ull, ~0ull};
    double refresh_at_ = 0;
    Result result_;
    std::map<uint64_t, BodyInfo> bodies_;
    std::set<std::string> failed_;
    uint64_t name_id_ = 0;
    std::string target_name_;
    std::vector<uint64_t> satellites_;
    bool satellites_known_ = false, sun_known_ = false;
    uint64_t sun_ = 0;
};

// ------------------------------------------------------------------------------------------- systems
/// Resources and staging at 2 Hz, independent of attitude streams; rebuilt on stage / parts changes.
class SystemsStreams {
public:
    /// `eva`: a kerbal on EVA has no stages; its resources are whatever it carries (the jetpack's EVA Propellant),
    /// by their own names, instead of the six KSP 1 slots it never has.
    SystemsStreams(Client& c, uint64_t vessel, bool eva = false)
        : c_(c), vessel_(vessel), eva_(eva), common_(c), resources_(c), stages_(c) {
        if (eva) return;
        uint64_t control = object(c, sc("Vessel_get_Control", {obj(vessel)}));
        common_.add("current", sc("Control_get_CurrentStage", {obj(control)}), 2);
        common_.add("stages", sc("Vessel_get_Stages", {obj(vessel)}), 2);
        uint64_t parts = object(c, sc("Vessel_get_Parts", {obj(vessel)}));
        common_.add("parts", sc("Parts_get_All", {obj(parts)}), 2);
    }

    Systems sample() {
        if (eva_) return sample_eva();
        auto current = read<int>(common_, "current", [](const std::string& d) { return pb::dec_sint32(d); });
        auto objects = read<std::vector<uint64_t>>(common_, "stages", ids);
        auto parts = read<std::vector<uint64_t>>(common_, "parts", ids);
        auto key = std::make_tuple(current, objects.value_or(std::vector<uint64_t>{}),
                                   parts.value_or(std::vector<uint64_t>{}));
        if (!key_valid_ || key != key_) {
            resources_.clear();
            stages_.clear();
            stage_numbers_.clear();
            pending_.clear();
            delta_v_retry_at_ = 0;
            key_ = key;
            key_valid_ = true;
            try {
                // Resource collections can retain a parts set: re-resolve them after staging, docking or
                // any other vessel topology change.
                uint64_t res = object(c_, sc("Vessel_get_Resources", {obj(vessel_)}));
                // The six fixed slots, then every other resource the vessel holds (LqdMethane, mod propellants).
                extra_names_.clear();
                optional_step([&] {
                    for (const auto& item : pb::dec_items(c_.invoke(sc("Resources_get_Names", {obj(res)})).data)) {
                        const std::string name = pb::dec_string(item);
                        bool fixed = false;
                        for (const char* f : RESOURCE_NAMES) fixed = fixed || name == f;
                        if (!fixed) extra_names_.push_back(name);
                    }
                    std::sort(extra_names_.begin(), extra_names_.end());
                }, [&] { extra_names_.clear(); });
                std::vector<std::string> all(RESOURCE_NAMES.begin(), RESOURCE_NAMES.end());
                all.insert(all.end(), extra_names_.begin(), extra_names_.end());
                for (const std::string& name : all) {
                    resources_.add(name + ".amount", sc("Resources_Amount", {obj(res), pb::enc_string(name)}), 2);
                    resources_.add(name + ".capacity", sc("Resources_Max", {obj(res), pb::enc_string(name)}), 2);
                }
                std::vector<std::pair<int, uint64_t>> selected;
                for (uint64_t stage : objects.value_or(std::vector<uint64_t>{}))
                    selected.emplace_back(pb::dec_sint32(c_.invoke(sc("Stage_get_Number", {obj(stage)})).data), stage);
                std::stable_sort(selected.begin(), selected.end(),
                                 [](const auto& a, const auto& b) { return a.first > b.first; });
                int count = 0;
                for (const auto& entry : selected) {
                    const int number = entry.first;
                    const uint64_t stage = entry.second;
                    if (current && number > *current) continue;
                    if (count++ == 4) break;
                    stages_.add(std::to_string(number) + ".parts", sc("Stage_get_Parts", {obj(stage)}), 2);
                    pending_[std::to_string(number) + ".delta_v"] = sc("Stage_get_DeltaV", {obj(stage)});
                    // Burn performance for the detail half, which shows the first of these stages that has delta-v.
                    for (const auto& [key, name] : DETAIL_STREAMS)
                            pending_[std::to_string(number) + "." + key] = sc(std::string("Stage_get_") + name, {obj(stage)});
                    stage_numbers_.push_back(number);
                }
            } catch (const krpc::ConnectionError&) {
                throw;
            } catch (const std::exception&) {  // docking or staging invalidated an object during setup
                key_valid_ = false;
            }
        }
        if (key_valid_ && !pending_.empty() && monotonic() >= delta_v_retry_at_) {
            for (auto it = pending_.begin(); it != pending_.end();) {
                bool added = false;
                // KSP can reject AddStream until it has computed this stage's delta-v.
                optional_step([&] {
                    stages_.add(it->first, it->second, 2);
                    added = true;
                }, [] {});
                if (added) it = pending_.erase(it);
                else ++it;
            }
            delta_v_retry_at_ = monotonic() + .5;  // retry only absent streams; keep working collections intact
        }
        Systems s;
        s.current_stage = current;
        auto fl = [](const std::string& d) { return static_cast<double>(pb::dec_float(d)); };
        for (const char* name : RESOURCE_NAMES)
            s.resources.push_back({name, read<double>(resources_, std::string(name) + ".amount", fl),
                                   read<double>(resources_, std::string(name) + ".capacity", fl)});
        for (const std::string& name : extra_names_)
            s.resources.push_back({name, read<double>(resources_, name + ".amount", fl),
                                   read<double>(resources_, name + ".capacity", fl)});
        for (int number : stage_numbers_) {
            auto p = read<std::vector<uint64_t>>(stages_, std::to_string(number) + ".parts", ids);
            auto dv = read<double>(stages_, std::to_string(number) + ".delta_v", fl);
            // Unknown delta-v is normal (KSP has not computed it, e.g. on the pad): show it as unknown without
            // rebuilding every stream each sample. Missing parts means the stage object went stale: rebuild.
            if (!p) key_valid_ = false;
            Stage st;
            st.number = number;
            if (p) st.parts = static_cast<int>(p->size());
            st.delta_v = dv;
            auto detail = [&](const char* key) { return read<double>(stages_, std::to_string(number) + "." + key, fl); };
            st.twr = detail("twr"), st.burn_time = detail("burn_time"), st.thrust = detail("thrust");
            st.isp = detail("isp"), st.start_mass = detail("start_mass"), st.end_mass = detail("end_mass");
            s.stages.push_back(st);
        }
        return s;
    }

private:
    /// The kerbal's own resources. Their names are read again every few seconds: picking up or dropping a jetpack
    /// changes them without changing the vessel's parts.
    Systems sample_eva() {
        const double now = monotonic();
        if (now >= names_at_) {
            names_at_ = now + 5;
            std::vector<std::string> names;
            optional_step([&] {
                const uint64_t res = object(c_, sc("Vessel_get_Resources", {obj(vessel_)}));
                for (const auto& item : pb::dec_items(c_.invoke(sc("Resources_get_Names", {obj(res)})).data))
                    names.push_back(pb::dec_string(item));
                std::sort(names.begin(), names.end());
                if (names == names_) return;
                resources_.clear();
                for (const auto& name : names) {
                    resources_.add(name + ".amount", sc("Resources_Amount", {obj(res), pb::enc_string(name)}), 2);
                    resources_.add(name + ".capacity", sc("Resources_Max", {obj(res), pb::enc_string(name)}), 2);
                }
                names_ = names;
            }, [&] { resources_.clear(), names_.clear(); });
        }
        Systems s;
        s.native_resources = true;
        auto fl = [](const std::string& d) { return static_cast<double>(pb::dec_float(d)); };
        for (const auto& name : names_)
            s.resources.push_back({name, read<double>(resources_, name + ".amount", fl),
                                   read<double>(resources_, name + ".capacity", fl)});
        return s;
    }

    static std::vector<uint64_t> ids(const std::string& d) {
        std::vector<uint64_t> out;
        for (const auto& item : pb::dec_items(d)) out.push_back(pb::dec_object(item));
        return out;
    }

    /// Value of a stream, nothing when it is missing or the server reports an error.
    template <typename T, typename F>
    std::optional<T> read(const Group& g, const std::string& name, F decode) {
        if (!g.has(name)) return std::nullopt;
        try {
            return decode(c_.stream(g.id(name)).data);
        } catch (const krpc::ConnectionError&) {
            throw;
        } catch (const std::exception&) {  // server error (e.g. no delta-v for a stage) or undecodable value
            return std::nullopt;
        }
    }

    Client& c_;
    uint64_t vessel_;
    bool eva_;
    std::vector<std::string> names_;  ///< EVA: the resources streamed, by name
    std::vector<std::string> extra_names_;  ///< vessel: resources beyond RESOURCE_NAMES, sorted
    double names_at_ = 0;             ///< EVA: when to read the names again
    Group common_, resources_, stages_;
    std::vector<int> stage_numbers_;
    std::map<std::string, Call> pending_;  ///< stage streams KSP has not accepted yet, by stream key
    double delta_v_retry_at_ = 0;
    static constexpr std::pair<const char*, const char*> DETAIL_STREAMS[] = {
        {"twr", "TWR"}, {"burn_time", "BurnTime"}, {"thrust", "Thrust"},
        {"isp", "SpecificImpulse"}, {"start_mass", "StartMass"}, {"end_mass", "EndMass"}};
    std::tuple<std::optional<int>, std::vector<uint64_t>, std::vector<uint64_t>> key_;
    bool key_valid_ = false;
};

}  // namespace

namespace {

constexpr int WARP_RAILS = 0, WARP_PHYSICS = 1;  // kRPC SpaceCenter.WarpMode (None = 2)
constexpr int PHYSICS_WARP_MAX = 3;
constexpr int CAMERA_AUTOMATIC = 0, CAMERA_MAP = 6;  // kRPC SpaceCenter.CameraMode

int get_int(Client& c, const Call& call) { return pb::dec_sint32(c.invoke(call).data); }

/// Flip one boolean Control property ("SAS", "RCS", "Gear", "Lights"); "SAS on" / "SAS off".
/// With `set` 0 / 1 (a panel click that knows the state its lamp shows) that state is written in one call.
std::string toggle(Client& c, uint64_t control, const std::string& property, int set = -1) {
    const bool on = set >= 0 ? set == 0 : get_bool(c, sc("Control_get_" + property, {obj(control)}));
    c.invoke(sc("Control_set_" + property, {obj(control), pb::enc_bool(!on)}));
    return property + (on ? " off" : " on");
}

/// KSP's , . / keys: physics warp while it is the active mode or rails warp is not allowed here (atmosphere, low
/// altitude), rails warp otherwise. Rails 0 / physics 0 is 1x. kRPC's RailsWarpFactor setter also cuts the
/// throttle, so physics warp is never stopped through it.
std::string warp(Client& c, Command::Kind kind) {
    const int mode = get_int(c, sc("get_WarpMode"));
    const int rails = get_int(c, sc("get_RailsWarpFactor"));
    const int physics = get_int(c, sc("get_PhysicsWarpFactor"));
    auto set = [&](bool on_rails, int factor) {
        c.invoke(sc(on_rails ? "set_RailsWarpFactor" : "set_PhysicsWarpFactor", {pb::enc_sint32(factor)}));
        return fmt::str("time warp %s %d", on_rails ? "rails" : "physics", factor);
    };
    if (kind == Command::WarpStop) {
        if (mode == WARP_PHYSICS) return set(false, 0);
        if (mode == WARP_RAILS && rails > 0) return set(true, 0);
        return "time warp already 1x";
    }
    if (kind == Command::WarpDown) {
        if (mode == WARP_PHYSICS && physics > 0) return set(false, physics - 1);
        if (mode == WARP_RAILS && rails > 0) return set(true, rails - 1);
        return "time warp already 1x";
    }
    if (mode == WARP_PHYSICS && physics > 0) return set(false, std::min(PHYSICS_WARP_MAX, physics + 1));
    if (get_int(c, sc("get_MaximumRailsWarpFactor")) > 0) return set(true, rails + 1);  // kRPC clamps to the maximum
    return set(false, std::min(PHYSICS_WARP_MAX, physics + 1));
}

}  // namespace

std::string send_command(Client& c, const Command& cmd, uint64_t vessel, const std::string& scene, uint64_t control_id) {
    const std::string name = command_name(cmd);
    if (!vessel) {
        const bool board_button = cmd.kind == Command::ToggleSas || cmd.kind == Command::ToggleRcs;
        if (scene == "vab" && board_button) {
            const bool sas = cmd.kind == Command::ToggleSas;
            c.invoke(Call{"KSPHMI", "Press", {pb::enc_string(sas ? "SAS" : "RCS")}});
            return std::string(sas ? "SAS" : "RCS") + " pressed in the VAB (" + (sas ? "next" : "previous") +
                   " editor screen)";
        }
        return name + " ignored in scene '" + scene + "'";
    }
    auto control = [&] { return control_id ? control_id : object(c, sc("Vessel_get_Control", {obj(vessel)})); };
    switch (cmd.kind) {
        case Command::ToggleSas: return toggle(c, control(), "SAS", cmd.set);
        case Command::ToggleRcs: return toggle(c, control(), "RCS", cmd.set);
        case Command::ToggleGear: return toggle(c, control(), "Gear", cmd.set);
        case Command::ToggleLights: return toggle(c, control(), "Lights", cmd.set);
        case Command::SetBrakes:
            c.invoke(sc("Control_set_Brakes", {obj(control()), pb::enc_bool(cmd.value != 0)}));
            return name;
        case Command::Abort:
            c.invoke(sc("Control_set_Abort", {obj(control()), pb::enc_bool(true)}));
            return name;
        case Command::Stage:
            c.invoke(sc("Control_ActivateNextStage", {obj(control())}));
            return name;
        case Command::ActionGroup:
            if (cmd.set >= 0) {
                c.invoke(sc("Control_SetActionGroup",
                            {obj(control()), pb::enc_uint32(uint32_t(cmd.value)), pb::enc_bool(cmd.set != 0)}));
                return name + (cmd.set ? " on" : " off");
            }
            c.invoke(sc("Control_ToggleActionGroup", {obj(control()), pb::enc_uint32(uint32_t(cmd.value))}));
            return name;
        case Command::SasMode:
            c.invoke(sc("Control_set_SASMode", {obj(control()), pb::enc_sint32(cmd.value)}));
            return name;
        case Command::ThrottleFull:
        case Command::ThrottleCut:
            c.invoke(Call{"KSPHMIFlight", "SetThrottle", {pb::enc_float(cmd.kind == Command::ThrottleFull ? 1.f : 0.f)}});
            return name;
        case Command::SetThrottle:  // a one-shot change like the full / cut keys, so the PC's Shift / Ctrl keep working
            c.invoke(Call{"KSPHMIFlight", "SetThrottle",
                          {pb::enc_float(float(std::max(0, std::min(100, cmd.value)) / 100.0))}});
            return name;
        case Command::WarpUp:
        case Command::WarpDown:
        case Command::WarpStop: return warp(c, cmd.kind);
        case Command::Quicksave:
            c.invoke(sc("Quicksave"));
            return name;
        case Command::Quickload:
            c.invoke(sc("Quickload"));
            return name;
        case Command::ToggleControl:
            if (cmd.value < 0 || cmd.value >= CONTROL_PROPERTY_COUNT) return name + " unknown";
            return toggle(c, control(), CONTROL_PROPERTIES[cmd.value], cmd.set);
        case Command::SpeedMode:
            c.invoke(sc("Control_set_SpeedMode", {obj(control()), pb::enc_sint32(cmd.value)}));
            return name;
        case Command::DeployChutes:  // KSP's own "deploy all parachutes"; kRPC cannot set it back to false
            c.invoke(sc("Control_set_Parachutes", {obj(control()), pb::enc_bool(true)}));
            return name;
        case Command::CutChutes: {
            const uint64_t parts = object(c, sc("Vessel_get_Parts", {obj(vessel)}));
            int n = 0;
            for (const auto& item : pb::dec_items(c.invoke(sc("Parts_get_Parachutes", {obj(parts)})).data)) {
                const uint64_t chute = pb::dec_object(item);
                const int state = get_int(c, sc("Parachute_get_State", {obj(chute)}));
                if (state != CHUTE_SEMI_DEPLOYED && state != CHUTE_DEPLOYED) continue;  // only open ones can be cut
                c.invoke(sc("Parachute_Cut", {obj(chute)}));
                ++n;
            }
            return fmt::str("%d parachute%s cut", n, n == 1 ? "" : "s");
        }
        case Command::MechJebSet:
        case Command::MechJebAction: return name + ": " + send_mechjeb(c, cmd);
        case Command::ScansatAction: return name + ": " + send_scansat(c, cmd);
        case Command::GoFacility: return name + " ignored (UDP 50002, not kRPC)";
        case Command::ToggleMap: {  // kRPC: Map enters the map view, any other mode only leaves it
            const uint64_t camera = object(c, sc("get_Camera"));
            const bool map = get_int(c, sc("Camera_get_Mode", {obj(camera)})) == CAMERA_MAP;
            c.invoke(sc("Camera_set_Mode", {obj(camera), pb::enc_sint32(map ? CAMERA_AUTOMATIC : CAMERA_MAP)}));
            return map ? "flight view" : "map view";
        }
    }
    return name + " unknown";
}

void send_held(Client& c, const Held& h, double throttle_dt, bool axes) {
    if (axes)
        c.invoke(Call{"KSPHMIFlight", "SetAxes", {pb::enc_float(h.pitch), pb::enc_float(h.yaw), pb::enc_float(h.roll),
                                                   pb::enc_float(h.x), pb::enc_float(h.y), pb::enc_float(h.z)}});
    if (h.throttle && throttle_dt > 0)
        c.invoke(Call{"KSPHMIFlight", "NudgeThrottle", {pb::enc_float(float(h.throttle * KEY_THROTTLE_RATE * throttle_dt))}});
}

// ================================================================================================ VesselViewPoller
void VesselViewPoller::reset() {
    shape_.reset();
    view_.reset();
    next_ = -1e9;
}

void VesselViewPoller::fail(const std::string& why, double now) {
    if (why != problem_) log::warning(LOG, "vessel view unavailable: " + why);
    problem_ = why;
    shape_.reset();
    view_.reset();
    next_ = now + retry_seconds_;
}

std::shared_ptr<const VesselView> VesselViewPoller::poll(Client& c, double now) {
    if (now < next_) return view_;
    next_ = now + period_;
    try {
        const std::string state = get_string(c, Call{"KSPHMIFlight", "VesselState", {}});
        VesselView view = shape_ ? *shape_ : VesselView{};
        if (!shape_ || !apply_vessel_state(view, state)) {
            ++shape_fetches;
            auto shape = parse_vessel_shape(get_string(c, Call{"KSPHMIFlight", "VesselShape", {}}));
            if (!shape) {
                fail("the vessel shape does not parse (KSPHMIFlight.VesselShape, format v1)", now);
                return view_;
            }
            if (!shape_ || shape_->revision != shape->revision)
                log::info(LOG, fmt::str("vessel view: %zu parts (shape revision %u)", shape->parts.size(), shape->revision));
            shape_ = *shape;
            view = *shape;
            // A state for another revision: the vessel changed between the two calls; ask again next tick.
            if (!apply_vessel_state(view, state)) next_ = now;
        }
        if (!problem_.empty()) log::info(LOG, "vessel view available again");
        problem_.clear();
        view_ = std::make_shared<const VesselView>(std::move(view));
    } catch (const RpcError& e) {  // no KSPHMIFlight service (older KSPSerialIO.Hmi.dll), scene changing
        fail(short_error(e), now);
    } catch (const pb::DecodeError& e) {
        fail(short_error(e), now);
    }
    return view_;
}

// ================================================================================================ VesselWirePoller
void VesselWirePoller::reset() {
    geometry_.reset();
    wire_.reset();
    next_ = -1e9;
}

void VesselWirePoller::fail(const std::string& why, double now) {
    if (why != problem_) log::warning(LOG, "vessel wireframe unavailable (side view instead): " + why);
    problem_ = why;
    geometry_.reset();
    wire_.reset();
    next_ = now + retry_seconds_;
}

std::shared_ptr<const VesselWire> VesselWirePoller::poll(Client& c, double now) {
    if (now < next_) return wire_;
    next_ = now + period_;
    try {
        const std::string state = get_string(c, Call{"KSPHMIFlight", "VesselWireState", {}});
        VesselWire wire = geometry_ ? *geometry_ : VesselWire{};
        if (!geometry_ || !apply_vessel_wire_state(wire, state)) {
            ++geometry_fetches;
            const std::string text = get_string(c, Call{"KSPHMIFlight", "VesselWire", {}});
            auto geometry = parse_vessel_wire(text);
            if (!geometry) {
                fail("the vessel wireframe does not parse (KSPHMIFlight.VesselWire, format v1)", now);
                return wire_;
            }
            if (!geometry_ || geometry_->revision != geometry->revision)
                log::info(LOG, fmt::str("vessel wireframe: %zu parts, %zu edges, %zu engines, %zu chars (revision %u)",
                                        geometry->parts.size(), geometry->edges.size(), geometry->engines.size(),
                                        text.size(), geometry->revision));
            geometry_ = *geometry;
            wire = std::move(*geometry);
            // A state for another revision: the vessel changed between the two calls; ask again next tick.
            if (!apply_vessel_wire_state(wire, state)) next_ = now;
        }
        if (!problem_.empty()) log::info(LOG, "vessel wireframe available again");
        problem_.clear();
        wire_ = std::make_shared<const VesselWire>(std::move(wire));
    } catch (const RpcError& e) {  // no such procedure (older KSPSerialIO.Hmi.dll), scene changing
        fail(short_error(e), now);
    } catch (const pb::DecodeError& e) {
        fail(short_error(e), now);
    }
    return wire_;
}

// ================================================================================================ VesselModelPoller
void VesselModelPoller::reset() {
    manifest_.reset();
    model_.reset();
    next_ = -1e9;
}

void VesselModelPoller::fail(const std::string& why, double now, double retry) {
    if (why != problem_) log::warning(LOG, "vessel 3D model unavailable (wireframe instead): " + why);
    problem_ = why;
    manifest_.reset();
    next_ = now + retry;
}

std::shared_ptr<const VesselModel> VesselModelPoller::poll(Client& c, double now, uint32_t wire_revision) {
    if (model_ && model_->revision() == wire_revision) return model_;
    if (now < next_) return nullptr;
    try {
        if (!manifest_ || manifest_->revision != wire_revision) {
            ++manifest_fetches;
            const std::string text = get_string(c, Call{"KSPHMIFlight", "VesselModel", {}});
            auto m = parse_model_manifest(text);
            if (!m) {
                fail("the vessel model manifest does not parse (KSPHMIFlight.VesselModel, format v1)", now, 5);
                return nullptr;
            }
            if (m->revision != wire_revision) {  // the plugin is still reading this revision's meshes
                next_ = now + 1.0;
                return nullptr;
            }
            manifest_ = std::move(*m);
            started_ = now, fetched_bytes = 0;
        }
        if (stored_bytes_ > 96u * 1024 * 1024) meshes_.clear(), textures_.clear(), stored_bytes_ = 0;  // memory bound
        const double until = monotonic() + budget_;
        size_t missing = 0;
        for (const std::string& key : manifest_->keys()) {
            bool texture = false;
            for (const auto& inst : manifest_->instances)
                for (const auto& mat : inst.materials) texture |= mat.texture == key;
            if (texture ? textures_.count(key) > 0 : meshes_.count(key) > 0) continue;
            if (monotonic() > until) {
                ++missing;
                continue;
            }
            std::optional<std::string> text = disk_.get(key, texture);
            const bool from_disk = text.has_value();
            if (from_disk) ++disk_hits;
            else {
                ++key_fetches;
                text = get_string(c, Call{"KSPHMIFlight", texture ? "VesselModelTexture" : "VesselModelMesh", {pb::enc_string(key)}});
                fetched_bytes += text->size();
                if (text->empty()) {  // the plugin no longer holds it (store trimmed): ask for the manifest again
                    fail("the game no longer has model " + key + "; asking again", now, 2);
                    return nullptr;
                }
            }
            if (texture) {
                auto t = parse_model_texture(*text);
                if (!t || t->key != key) {
                    fail("vessel model texture " + key + " does not parse", now, 5);
                    return nullptr;
                }
                stored_bytes_ += t->argb.size() * 4;
                textures_[key] = std::make_shared<const ModelTexture>(std::move(*t));
            } else {
                auto m = parse_model_mesh(*text);
                if (!m || m->key != key) {
                    fail("vessel model mesh " + key + " does not parse", now, 5);
                    return nullptr;
                }
                stored_bytes_ += m->pos.size() * 32 + m->triangles() * 12;
                meshes_[key] = std::make_shared<const ModelMesh>(std::move(*m));
            }
            if (!from_disk) disk_.put(key, texture, *text);  // never rewrite the SD card with what it just gave
        }
        if (missing) {
            next_ = now;  // the rest next poll
            return nullptr;
        }
        auto model = std::make_shared<VesselModel>();
        model->manifest = *manifest_;
        for (const std::string& key : manifest_->keys()) {
            if (const auto m = meshes_.find(key); m != meshes_.end()) model->meshes[key] = m->second;
            if (const auto t = textures_.find(key); t != textures_.end()) model->textures[key] = t->second;
        }
        if (!problem_.empty()) log::info(LOG, "vessel 3D model available again");
        problem_.clear();
        log::info(LOG, fmt::str("vessel 3D model: %zu instances, %zu meshes, %zu textures, %lld triangles, %zu bytes "
                                "fetched in %.0f ms (revision %u)",
                                model->manifest.instances.size(), model->meshes.size(), model->textures.size(),
                                model->manifest.triangles, fetched_bytes, (monotonic() - started_) * 1000, wire_revision));
        model_ = model;
        return model_;
    } catch (const RpcError& e) {  // no such procedure (KSPSerialIO.Hmi.dll older than 0.19.13.0), scene changing
        fail(short_error(e), now, 30);
    } catch (const pb::DecodeError& e) {
        fail(short_error(e), now, 30);
    }
    return nullptr;
}

// ================================================================================================ MechJebPoller
std::string send_mechjeb(Client& c, const Command& cmd) {
    if (cmd.kind == Command::MechJebSet)
        return get_string(c, Call{"KSPHMIFlight", "MechJebSet", {pb::enc_string(cmd.key), pb::enc_string(cmd.text)}});
    return get_string(c, Call{"KSPHMIFlight", "MechJebAction", {pb::enc_string(cmd.key)}});
}

void MechJebPoller::reset() {
    report_.reset();
    revision_.reset();
    next_ = -1e9;
    problem_.clear();
}

void MechJebPoller::fail(const std::string& why, double now, bool retry) {
    if (why != problem_) log::info(LOG, "mechjeb: no data (" + why + ")");
    problem_ = why;
    report_.reset();
    revision_.reset();
    next_ = now + (retry ? retry_seconds_ : period_);
}

std::shared_ptr<const MechJebReport> MechJebPoller::poll(Client& c, double now) {
    if (now < next_) return report_;
    next_ = now + period_;
    try {
        const uint32_t revision = pb::dec_uint32(c.invoke(Call{"KSPHMIFlight", "MechJebRevision", {}}).data);
        if (report_ && revision_ && *revision_ == revision) return report_;
        ++fetches;
        const std::string text = get_string(c, Call{"KSPHMIFlight", "MechJebReport", {}});
        std::string error;
        auto parsed = parse_mechjeb_report(text, &error);
        if (!parsed) {
            fail("report rejected: " + error, now, true);
            return nullptr;
        }
        if (!report_ || report_->status != parsed->status || !problem_.empty()) {
            static const char* const states[] = {"ok", "missing", "nocore", "error"};
            log::info(LOG, fmt::str("mechjeb: report revision %u, %s%s%s", parsed->rev,
                                    states[static_cast<int>(parsed->status)], parsed->version.empty() ? "" : ", MechJeb ",
                                    parsed->version.c_str()));
        }
        problem_.clear();
        revision_ = revision;
        report_ = std::make_shared<const MechJebReport>(std::move(*parsed));
    } catch (const RpcError& e) {  // no such procedure (KSPSerialIO.Hmi.dll without MechJeb support), scene changing
        fail(short_error(e), now, true);
    } catch (const pb::DecodeError& e) {
        fail(std::string("bad reply: ") + e.what(), now, true);
    }
    return report_;
}

// ================================================================================================ ScansatPoller
std::string send_scansat(Client& c, const Command& cmd) {
    return get_string(c, Call{"KSPHMIFlight", "ScansatAction", {pb::enc_string(cmd.key)}});
}

void ScansatPoller::reset() {
    report_.reset();
    revision_.reset();
    next_ = -1e9;
    problem_.clear();
    main_ = Slot{};
    zoom_ = Slot{};
    site_.reset();
    site_at_ = -1e9;
}

void ScansatPoller::fail(const std::string& why, double now) {
    if (why != problem_) log::info(LOG, "scansat: no data (" + why + ")");
    problem_ = why;
    report_.reset();
    revision_.reset();
    next_ = now + retry_seconds_;
}

void ScansatPoller::poll_report(Client& c, double now, bool shown) {
    if (now < next_) return;
    next_ = now + (shown ? period_ : idle_period_);
    try {
        const uint32_t revision = pb::dec_uint32(c.invoke(Call{"KSPHMIFlight", "ScansatRevision", {}}).data);
        if (report_ && revision_ && *revision_ == revision) return;
        ++fetches;
        const std::string text = get_string(c, Call{"KSPHMIFlight", "ScansatReport", {}});
        std::string error;
        auto parsed = parse_scansat_report(text, &error);
        if (!parsed) return fail("report rejected: " + error, now);
        if (!report_ || report_->status != parsed->status || report_->body != parsed->body || !problem_.empty()) {
            static const char* const states[] = {"ok", "missing", "nobody", "error"};
            log::info(LOG, fmt::str("scansat: %s%s%s%s%s", states[static_cast<int>(parsed->status)],
                                    parsed->version.empty() ? "" : ", SCANsat ", parsed->version.c_str(),
                                    parsed->body.empty() ? "" : ", ", parsed->body.c_str()));
        }
        problem_.clear();
        revision_ = revision;
        report_ = std::make_shared<const ScansatReport>(std::move(*parsed));
    } catch (const RpcError& e) {  // no such procedure (KSPSerialIO.Hmi.dll without SCANsat support), scene changing
        fail(short_error(e), now);
    } catch (const pb::DecodeError& e) {
        fail(std::string("bad reply: ") + e.what(), now);
    }
}

void ScansatPoller::poll_slot(Client& c, double now, double deadline, const std::optional<ScansatMapRequest>& request,
                              Slot& slot) {
    if (!request) {
        slot = Slot{};
        return;
    }
    const std::string text = request->text();
    const bool fresh = slot.map && slot.map->request == text && now - slot.got_at < refresh_;
    if (fresh && slot.asked.empty()) return;
    if (slot.asked != text) {  // a new request (or a refresh of the one held): ask at once
        slot.asked = text;
        slot.ready.reset();
        slot.bytes.clear();
        slot.next = now;
        slot.progress = 0;
    }
    try {
        if (!slot.ready) {
            if (now < slot.next) return;
            ++map_calls;
            const auto reply = parse_scansat_map_reply(get_string(c, Call{"KSPHMIFlight", "ScansatMap", {pb::enc_string(text)}}));
            if (!reply) throw pb::DecodeError("KSPHMIFlight.ScansatMap is not format v1");
            if (reply->kind == ScansatMapReply::Kind::Pending) {
                slot.progress = reply->progress;
                slot.next = now + 0.5;
                return;
            }
            if (reply->kind == ScansatMapReply::Kind::None) {
                if (reply->reason != slot.problem) log::info(LOG, "scansat: no map (" + reply->reason + ")");
                slot.problem = reply->reason;
                slot.progress = -1;  // the map held (if any) stays; the same request is asked again after a while
                slot.next = now + retry_seconds_;
                return;
            }
            if (slot.map && slot.map->request == text && slot.map->hash == reply->hash) {  // SCANsat drew the same
                slot.problem.clear();
                slot.asked.clear();
                slot.progress = -1;
                slot.got_at = now;
                return;
            }
            slot.ready = reply;
            slot.bytes.clear();
        }
        while (slot.bytes.size() < slot.ready->bytes) {
            ++parts;
            const auto part = parse_game_art_part(get_string(
                c, Call{"KSPHMIFlight", "ScansatMapPart",
                        {pb::enc_string(slot.ready->hash), pb::enc_sint32(int32_t(slot.bytes.size()))}}));
            if (!part || part->hash != slot.ready->hash || part->offset != slot.bytes.size() ||
                part->total != slot.ready->bytes) {  // the plugin dropped it (served 20 s, then replaced): ask again
                slot.ready.reset();
                slot.bytes.clear();
                slot.next = now + 0.5;
                return;
            }
            slot.bytes.insert(slot.bytes.end(), part->bytes.begin(), part->bytes.end());
            slot.progress = 1;
            if (monotonic() >= deadline) break;
        }
        if (slot.bytes.size() < slot.ready->bytes) return;
        std::string why;
        auto map = make_scansat_map(*slot.ready, text, slot.bytes, &why);
        if (!map) {
            if (why != slot.problem) log::warning(LOG, "scansat: map rejected: " + why);
            slot.problem = why;
            slot.ready.reset();
            slot.bytes.clear();
            slot.progress = -1;
            slot.next = now + retry_seconds_;
            return;
        } else {
            if (!slot.problem.empty() || !slot.map)
                log::info(LOG, fmt::str("scansat: map %dx%d (%zu bytes) for %s", map->width, map->height,
                                        slot.bytes.size(), text.c_str()));
            slot.problem.clear();
            slot.map = std::move(map);
            slot.got_at = now;
        }
        slot.asked.clear();
        slot.ready.reset();
        slot.bytes.clear();
        slot.progress = -1;
    } catch (const RpcError& e) {
        slot.problem = short_error(e);
        slot.ready.reset();  // kept asked: the same request again after a while
        slot.bytes.clear();
        slot.progress = -1;
        slot.next = now + retry_seconds_;
    } catch (const pb::DecodeError& e) {
        slot.problem = std::string("bad reply: ") + e.what();
        slot.ready.reset();  // kept asked: the same request again after a while
        slot.bytes.clear();
        slot.progress = -1;
        slot.next = now + retry_seconds_;
    }
}

void ScansatPoller::poll(Client& c, double now, const ScansatWants& wants, Snapshot& s) {
    poll_report(c, now, wants.shown);
    s.scansat = report_;
    s.scansat_problem = problem_;
    const bool usable = report_ && report_->ok() && wants.shown && png_supported();
    if (!usable) {  // nothing to draw: drop the maps (a body change must not show the old body's)
        main_ = Slot{}, zoom_ = Slot{};
        site_.reset();
        return;
    }
    const double deadline = monotonic() + budget_;
    poll_slot(c, now, deadline, wants.map, main_);
    poll_slot(c, now, deadline, wants.zoom, zoom_);
    s.scansat_map = main_.map;
    s.scansat_zoom = zoom_.map;
    s.scansat_map_progress = main_.progress;
    s.scansat_zoom_progress = zoom_.progress;
    s.scansat_map_problem = !main_.problem.empty() ? main_.problem : zoom_.problem;
    if (!wants.site) {
        site_.reset();
    } else if (!site_ || wants.site_lat != site_lat_ || wants.site_lon != site_lon_ || now - site_at_ >= 2) {
        try {
            ++site_calls;
            site_at_ = now;
            site_lat_ = wants.site_lat, site_lon_ = wants.site_lon;
            site_ = parse_scansat_site(get_string(c, Call{"KSPHMIFlight", "ScansatSite",
                                                          {pb::enc_double(wants.site_lat), pb::enc_double(wants.site_lon)}}));
        } catch (const RpcError&) {
            site_.reset();
        } catch (const pb::DecodeError&) {
            site_.reset();
        }
    }
    s.scansat_site = site_;
}

// ================================================================================================ ShipReportPoller
void ShipReportPoller::reset() {
    report_.reset();
    revision_.reset();
    retry_at_ = -1e9;
    problem_.clear();
}

void ShipReportPoller::fail(const std::string& why, bool log_warning) {
    if (why != problem_) {
        if (log_warning) log::warning(LOG, "ship report: " + why);
        else log::info(LOG, "ship report unavailable (static VAB cards): " + why);
    }
    problem_ = why;
    report_.reset();
}

std::shared_ptr<const ContractsReport> ContractsPoller::poll(Client& c, double now, bool fast) {
    if (now < next_ && !(problem_.empty() && fast && now >= last_call_ + fast_period_)) return report_;
    next_ = now + period_;
    last_call_ = now;
    std::string why;
    try {
        ++fetches;
        std::string text = get_string(c, Call{"KSPHMIFlight", "Contracts", {}});
        if (text == text_ && report_) why.clear();  // unchanged: the report held
        else if (auto parsed = parse_contracts(text, &why)) {
            report_ = std::make_shared<const ContractsReport>(std::move(*parsed));
            text_ = std::move(text);
            watcher_.feed(report_);
            why.clear();
        } else {
            why = "report does not parse: " + why;
        }
        if (why.empty()) {
            if (!problem_.empty()) log::info(LOG, "contracts: KSPHMIFlight.Contracts answers again");
            problem_.clear();
            return report_;
        }
    } catch (const RpcError& e) {  // KSPSerialIO.Hmi older than 0.19.9.0, or the scene is changing
        why = short_error(e);
    } catch (const pb::DecodeError& e) {
        why = short_error(e);
    }
    if (why != problem_) log::info(LOG, "contracts unavailable: " + why);
    problem_ = why;
    next_ = now + retry_seconds_;
    return report_;
}

void ContractsPoller::reset() {
    watcher_.reset();
    last_call_ = -1e9;
    report_.reset();
    text_.clear();
    next_ = -1e9;
    problem_.clear();
}

void MapPoller::poll(Client& c, double now, Snapshot& s) {
    std::string why;
    if (now >= next_) {
        next_ = now + period_;
        try {
            ++fetches;
            std::string text = get_string(c, Call{"KSPHMIFlight", "MapView", {}});
            if (text == text_ && report_) {
                // unchanged: keep its arrival time
            } else if (auto parsed = parse_map_report(text, &why)) {
                report_ = std::make_shared<const MapReport>(std::move(*parsed));
                text_ = std::move(text);
                at_ = now;
                why.clear();
            } else {
                why = "report does not parse: " + why;
            }
        } catch (const RpcError& e) {  // KSPSerialIO.Hmi older than 0.19.14.0, or the scene is changing
            why = short_error(e);
        } catch (const pb::DecodeError& e) {
            why = short_error(e);
        }
        if (why.empty() && !problem_.empty()) log::info(LOG, "map view: KSPHMIFlight.MapView answers again");
        if (!why.empty()) {
            if (why != problem_) log::info(LOG, "map view unavailable: " + why);
            next_ = now + retry_seconds_;
        }
        problem_ = why;
    }
    if (report_ && problem_.empty()) {
        try {
            ++camera_fetches;
            double ut = 0;
            if (auto cam = parse_map_camera(get_string(c, Call{"KSPHMIFlight", "MapCamera", {}}), &ut)) camera_ = *cam;
            else camera_.reset();
            camera_at_ = now;
        } catch (const RpcError&) {
            camera_.reset();
        }
    }
    s.map = report_;
    s.map_at = at_;
    s.map_camera = camera_;
    s.map_camera_at = camera_at_;
    s.map_problem = problem_;
}

void MapPoller::reset() {
    report_.reset();
    text_.clear();
    camera_.reset();
    next_ = -1e9;
    problem_.clear();
}

DescentPoller::Result DescentPoller::poll(Client& c, double now, bool wanted) {
    if (!wanted) {
        last_ = {};
        next_ = -1e9;
        return {};
    }
    if (now < retry_) return {};
    if (now < next_) return last_;
    next_ = now + .5;
    auto failed = [&](const std::exception& e) {
        if (short_error(e) != problem_) log::info(LOG, "descent path unavailable (sea-level conic): " + short_error(e));
        problem_ = short_error(e);
        retry_ = now + 30;
        last_ = {};
    };
    try {
        ++calls;
        const std::string text = get_string(c, Call{"KSPHMIFlight", "Descent", {}});
        last_.known = true;
        last_.at = now;
        auto report = parse_descent(text);
        last_.report = report ? std::make_shared<const DescentReport>(std::move(*report)) : nullptr;
        if (!problem_.empty()) log::info(LOG, "descent: KSPHMIFlight.Descent answers again");
        problem_.clear();
    } catch (const RpcError& e) {  // KSPSerialIO.Hmi older than 0.19.8.5: the conic to sea level stands in
        failed(e);
    } catch (const pb::DecodeError& e) {
        failed(e);
    }
    return last_;
}

std::shared_ptr<const TerrainSet> TerrainPoller::poll(Client& c, double now, const std::string& body,
                                                     const std::shared_ptr<const DescentReport>& report, double radius) {
    if (set_ && set_->body != body) reset();
    if (!report || !report->terrain || report->profile.size() < 2) return set_;
    if (!set_ || set_->sig != *report->terrain) {
        auto fresh = std::make_shared<TerrainSet>();
        fresh->body = body, fresh->sig = *report->terrain;
        set_ = fresh;
        none_.clear();
    }
    if (now < retry_ || now < next_) return set_;
    next_ = now + .5;
    const GeoWindow w = descent_window(report->profile, report->mj_lat, report->mj_lon, 3.2, radius);
    const int fine = terrain_level(w), coarse = std::max(0, fine - 2);
    std::vector<TileId> wanted = tiles_covering(w, coarse);
    for (const TileId& id : tiles_covering(w, fine)) wanted.push_back(id);
    std::shared_ptr<TerrainSet> next;
    auto add = [&](const TileId& id, TerrainTile tile) {
        if (!next) next = std::make_shared<TerrainSet>(*set_);
        next->tiles[id] = std::make_shared<const TerrainTile>(std::move(tile));
        ++next->revision;
    };
    int reads = 0, asks = 0;
    auto failed = [&](const std::exception& e) {
        if (problem_ != "rpc") log::info(LOG, "terrain tiles unavailable (plain ground map): " + short_error(e));
        problem_ = "rpc";
        retry_ = now + 30;
    };
    try {
        for (const TileId& id : wanted) {
            if (set_->tiles.count(id) || none_.count(id)) continue;
            const std::string file = dir_.empty() ? "" : terrain_cache_file(dir_, body, set_->sig, id);
            if (!file.empty()) {
                if (reads >= 8) continue;  // the rest of the disk reads wait for the next poll
                if (auto text = terrain_load(file)) {
                    ++reads, ++disk_reads;
                    auto tile = parse_terrain_tile(*text);
                    if (tile && tile->sig == set_->sig && tile->level == id.level && tile->x == id.x && tile->y == id.y) {
                        add(id, std::move(*tile));
                        continue;
                    }
                }
            }
            if (asks >= 2) continue;
            ++asks, ++fetches;
            const std::string text = get_string(c, Call{"KSPHMIFlight", "TerrainTile", {pb::enc_string(body),
                pb::enc_sint32(id.level), pb::enc_sint32(id.x), pb::enc_sint32(id.y)}});
            if (auto tile = parse_terrain_tile(text)) {
                if (!file.empty() && !terrain_save(file, text) && problem_ != "cache")
                    log::warning(LOG, "terrain: cannot write the tile cache in " + dir_), problem_ = "cache";
                add(id, std::move(*tile));
            } else if (terrain_tile_pending(text)) {
                ++pending;
            } else {
                none_.insert(id);
            }
        }
        if (problem_ == "rpc") log::info(LOG, "terrain: KSPHMIFlight.TerrainTile answers again"), problem_.clear();
    } catch (const RpcError& e) {  // KSPSerialIO.Hmi older than 0.19.12.0: the plain map stays
        failed(e);
    } catch (const pb::DecodeError& e) {
        failed(e);
    }
    if (next) {
        if (next->tiles.size() > 160) {  // keep memory bounded: drop what the window no longer needs
            for (auto it = next->tiles.begin(); it != next->tiles.end();)
                it = std::find(wanted.begin(), wanted.end(), it->first) == wanted.end() ? next->tiles.erase(it) : std::next(it);
        }
        set_ = next;
    }
    return set_;
}

std::shared_ptr<const CloudReport> CloudPoller::poll(Client& c, double now, bool wanted) {
    if (!wanted || now < next_) return report_;
    next_ = now + 10;
    try {
        ++calls;
        auto r = parse_cloud_report(get_string(c, Call{"KSPHMIBodies", "Clouds", {}}));
        if (!r) throw pb::DecodeError("KSPHMIBodies.Clouds is not format v1");
        if (!report_ || report_->layers.size() != r->layers.size())
            log::info(LOG, fmt::str("clouds: %zu EVE layers from the game", r->layers.size()));
        report_ = std::make_shared<const CloudReport>(std::move(*r));
        problem_.clear();
    } catch (const RpcError& e) {  // KSPSerialIO.Hmi before 0.19.24.0: no clouds
        if (short_error(e) != problem_) log::info(LOG, "clouds unavailable: " + short_error(e));
        problem_ = short_error(e);
        next_ = now + 60;
        report_.reset();
    } catch (const pb::DecodeError& e) {
        if (e.what() != problem_) log::warning(LOG, std::string("clouds: ") + e.what());
        problem_ = e.what();
        next_ = now + 60;
        report_.reset();
    }
    return report_;
}

std::shared_ptr<const BodyDetails> BodyDetailPoller::poll(Client& c, double now, const std::vector<std::string>& asked) {
    // The two bodies asked for last, each with its normal look (plugin 0.19.22.0's "BODY#normal") and up to three cloud
    // layers ("BODY#clouds:LAYER", 0.19.24.0) when asked for too.
    std::vector<std::string> wanted;
    for (const std::string& name : asked)
        if (name.find('#') == std::string::npos && wanted.size() < 2) wanted.push_back(name);
    for (size_t i = 0, n = wanted.size(); i < n; ++i) {
        if (std::find(asked.begin(), asked.end(), wanted[i] + NORMAL_LOOK) != asked.end()) wanted.push_back(wanted[i] + NORMAL_LOOK);
        const std::string clouds = wanted[i] + CLOUD_LOOK;
        int layers = 0;
        for (const std::string& name : asked)
            if (name.compare(0, clouds.size(), clouds) == 0 && layers < 3) wanted.push_back(name), ++layers;
    }
    if (details_) {  // drop the looks no longer drawn large
        bool stale = false;
        for (const auto& [name, d] : *details_) stale = stale || std::find(wanted.begin(), wanted.end(), name) == wanted.end();
        if (stale) {
            auto kept = std::make_shared<BodyDetails>();
            for (const auto& [name, d] : *details_)
                if (std::find(wanted.begin(), wanted.end(), name) != wanted.end()) (*kept)[name] = d;
            details_ = kept;  // empty rather than null: the display then lets go of them too
        }
    }
    if (wanted.empty() || !png_supported() || now < retry_) return details_;
    try {
        if (now >= next_list_) {
            next_list_ = now + 5;
            ++lists;
            auto list = parse_body_detail_list(get_string(c, Call{"KSPHMIBodies", "Details", {}}));
            if (!list) throw pb::DecodeError("KSPHMIBodies.Details is not format v2");
            listed_ = std::move(*list);
            if (!problem_.empty()) log::info(LOG, "body detail looks: KSPHMIBodies answers again");
            problem_.clear();
        }
        for (const std::string& name : wanted) {
            const auto info = listed_.find(name);
            if (info == listed_.end()) continue;
            const std::string& hash = info->second.hash;
            if (details_) {
                const auto held = details_->find(name);
                if (held != details_->end() && held->second->hash == hash) continue;
            }
            if (bad_.count(name + "#" + hash)) continue;
            const std::string file = dir_.empty() ? "" : body_detail_file(dir_, name, hash);
            auto finish = [&](const std::vector<uint8_t>& png, const char* from) {
                const bool cloud = name.find(CLOUD_LOOK) != std::string::npos;
                auto detail = fnv1a_hex(png) != hash ? std::nullopt : cloud ? make_cloud_detail(png, hash) : make_body_detail(png, hash);
                if (!detail) {
                    bad_.insert(name + "#" + hash);
                    log::warning(LOG, "body detail look of " + name + " (" + from + ") is not a valid PNG " + hash);
                    return;
                }
                ++decoded;
                log::info(LOG, fmt::str("body detail look of %s: %dx%d%s from %s", name.c_str(), detail->width, detail->height,
                                        detail->gloss.empty() ? "" : " with oceans", from));
                publish(name, std::move(*detail), wanted);
            };
            if (!file.empty()) {
                std::ifstream in(file, std::ios::binary);
                if (in) {
                    std::vector<uint8_t> png((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                    ++disk_reads;
                    if (fnv1a_hex(png) == hash) {
                        finish(png, "the disk cache");
                        return details_;  // one decode per poll
                    }
                }
            }
            if (!download_ || download_->name != name || download_->hash != hash)
                download_ = Download{name, hash, info->second.bytes, {}};
            ++parts;
            const auto part = parse_body_detail_part(get_string(
                c, Call{"KSPHMIBodies", "DetailPart",
                        {pb::enc_string(name), pb::enc_string(hash), pb::enc_sint32(int32_t(download_->bytes.size()))}}));
            if (!part || part->hash != hash || part->offset != download_->bytes.size() || part->total != download_->total) {
                download_.reset();  // restyled meanwhile: list again
                next_list_ = now;
                return details_;
            }
            download_->bytes.insert(download_->bytes.end(), part->bytes.begin(), part->bytes.end());
            if (download_->bytes.size() < download_->total) return details_;
            const std::vector<uint8_t> png = std::move(download_->bytes);
            download_.reset();
            if (!file.empty() && fnv1a_hex(png) == hash) {
                std::error_code ec;
                std::filesystem::create_directories(dir_, ec);
                // Older looks of this body go: the cache holds the latest per body.
                const std::string stem = body_detail_file(dir_, name, "");
                for (const auto& entry : std::filesystem::directory_iterator(dir_, ec)) {
                    const std::string path = entry.path().string();
                    if (path.size() == stem.size() + 12 && path.compare(0, stem.size(), stem) == 0)
                        std::filesystem::remove(entry.path(), ec);
                }
                const std::string tmp = file + ".part";
                {
                    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                    out.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
                }
                std::filesystem::rename(tmp, file, ec);
                if (ec && problem_ != "cache") log::warning(LOG, "body detail looks: cannot write " + file), problem_ = "cache";
            }
            finish(png, "the game");
            return details_;
        }
    } catch (const RpcError& e) {  // no Details (KSPSerialIO.Hmi before 0.19.20.0), or a scene without the service
        if (short_error(e) != problem_) log::info(LOG, "body detail looks unavailable (small looks only): " + short_error(e));
        problem_ = short_error(e);
        retry_ = now + 30;
        download_.reset();
    } catch (const pb::DecodeError& e) {
        if (e.what() != problem_) log::warning(LOG, std::string("body detail looks: ") + e.what());
        problem_ = e.what();
        retry_ = now + 30;
        download_.reset();
    }
    return details_;
}

bool GameArtPoller::load(const std::string& description, std::map<std::string, std::vector<uint8_t>>* pngs) {
    // Every atlas of `description` from the downloads or the disk cache; false when one is missing.
    const auto list = parse_game_art(description);
    if (!list) return false;
    bool all = true;
    for (const auto& [name, info] : list->atlases) {
        const auto got = downloaded_.find(name);
        if (got != downloaded_.end() && fnv1a_hex(got->second) == info.hash) {
            (*pngs)[name] = got->second;
            continue;
        }
        std::ifstream in(dir_.empty() ? "" : game_art_file(dir_, name, info.hash), std::ios::binary);
        std::vector<uint8_t> bytes;
        if (in) bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        ++disk_reads;
        if (!bytes.empty() && fnv1a_hex(bytes) == info.hash) (*pngs)[name] = std::move(bytes);
        else all = false;
    }
    return all;
}

std::shared_ptr<const GameArt> GameArtPoller::poll(Client& c, double now) {
    if (!cache_read_) {  // the art of the last session first: no game call needed to draw the game's icons
        cache_read_ = true;
        std::ifstream in(dir_.empty() ? "" : dir_ + "/gameart.txt", std::ios::binary);
        if (in) {
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::map<std::string, std::vector<uint8_t>> pngs;
            load(text, &pngs);
            std::string why;
            if (auto art = make_game_art(text, pngs, &why)) {
                art_ = art, description_ = text;
                log::info(LOG, fmt::str("game art: %zu icons in %zu atlases from the disk cache", art->sprites.size(), art->atlases.size()));
            }
        }
    }
    if (now < next_ || !png_supported()) return art_;
    try {
        ++lists;
        const std::string text = get_string(c, Call{"KSPHMIBodies", "GameArt", {}});
        const auto list = parse_game_art(text);
        if (!list) throw pb::DecodeError("KSPHMIBodies.GameArt is not format v1");
        if (!problem_.empty()) log::info(LOG, "game art: KSPHMIBodies answers again");
        problem_.clear();
        if (text == description_ || list->atlases.empty()) {  // nothing new (or nothing captured yet: keep the cache)
            next_ = now + 30;
            downloaded_.clear();
            return art_;
        }
        std::map<std::string, std::vector<uint8_t>> pngs;
        if (!load(text, &pngs)) {  // one part of the first missing atlas per poll
            for (const auto& [name, info] : list->atlases) {
                if (pngs.count(name)) continue;
                auto& bytes = downloaded_[name];
                if (bytes.size() >= info.bytes) bytes.clear();
                ++parts;
                const auto part = parse_game_art_part(get_string(
                    c, Call{"KSPHMIBodies", "GameArtPart",
                            {pb::enc_string(name), pb::enc_string(info.hash), pb::enc_sint32(int32_t(bytes.size()))}}));
                if (!part || part->hash != info.hash || part->offset != bytes.size() || part->total != info.bytes) {
                    downloaded_.erase(name);  // recaptured meanwhile: ask GameArt again
                    next_ = now + 1;
                    return art_;
                }
                bytes.insert(bytes.end(), part->bytes.begin(), part->bytes.end());
                if (bytes.size() == info.bytes && fnv1a_hex(bytes) == info.hash && !dir_.empty()) {
                    std::error_code ec;
                    std::filesystem::create_directories(dir_, ec);
                    const std::string file = game_art_file(dir_, name, info.hash);
                    {
                        std::ofstream out(file + ".part", std::ios::binary | std::ios::trunc);
                        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
                    }
                    std::filesystem::rename(file + ".part", file, ec);
                    if (ec && problem_ != "cache") log::warning(LOG, "game art: cannot write " + file), problem_ = "cache";
                }
                next_ = now;  // the next part (or atlas) at the next poll
                return art_;
            }
        }
        std::string why;
        auto art = make_game_art(text, pngs, &why);
        if (!art) throw pb::DecodeError("game art: " + why);
        art_ = art, description_ = text;
        downloaded_.clear();
        if (!dir_.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(dir_, ec);
            std::ofstream out(dir_ + "/gameart.txt", std::ios::binary | std::ios::trunc);
            out << text;
        }
        size_t coloured = 0;
        for (const auto& [key, s] : art->sprites) coloured += s.coloured;
        log::info(LOG, fmt::str("game art: %zu icons (%zu coloured) in %zu atlases from the game", art->sprites.size(), coloured,
                                art->atlases.size()));
        next_ = now + 30;
    } catch (const RpcError& e) {  // no GameArt (KSPSerialIO.Hmi before 0.19.23.0): the drawn icons stay
        if (short_error(e) != problem_) log::info(LOG, "game art unavailable (drawn icons): " + short_error(e));
        problem_ = short_error(e);
        next_ = now + 60;
    } catch (const pb::DecodeError& e) {
        if (e.what() != problem_) log::warning(LOG, std::string("game art: ") + e.what());
        problem_ = e.what();
        next_ = now + 60;
    }
    return art_;
}

std::shared_ptr<const BodyReliefs> BodyReliefPoller::poll(Client& c, double now, const std::vector<std::string>& asked,
                                                         const std::shared_ptr<const MapReport>& map) {
    std::vector<std::string> wanted;  // bodies only (no "#normal" looks), the last three asked for
    for (const std::string& name : asked)
        if (name.find('#') == std::string::npos && wanted.size() < 3) wanted.push_back(name);
    auto radius_of = [&](const std::string& name) {
        if (map)
            for (const MapBody& b : map->bodies)
                if (b.name == name) return b.radius;
        return 0.0;
    };
    auto keep = [&](const std::string& name, std::optional<BodyRelief> relief) {
        auto next = std::make_shared<BodyReliefs>();
        if (reliefs_)
            for (const auto& [n, r] : *reliefs_)
                if (std::find(wanted.begin(), wanted.end(), n) != wanted.end()) (*next)[n] = r;
        if (relief) (*next)[name] = std::make_shared<const BodyRelief>(std::move(*relief));
        else next->erase(name);
        reliefs_ = next;
    };
    if (reliefs_) {  // drop the ones no longer drawn large
        bool stale = false;
        for (const auto& [n, r] : *reliefs_) stale = stale || std::find(wanted.begin(), wanted.end(), n) == wanted.end();
        if (stale) keep("", std::nullopt);
    }
    for (const std::string& name : wanted) {
        const double radius = radius_of(name);
        if (!(radius > 0) || none_.count(name)) continue;
        std::string file;  // <dir>/<name>-relief.txt
        if (!dir_.empty()) file = body_detail_file(dir_, name, "relief"), file.replace(file.size() - 4, 4, ".txt");
        const bool held = reliefs_ && reliefs_->count(name);
        if (!held && !file.empty()) {  // the disk first: relief on screen at once, checked with the game below
            std::ifstream in(file, std::ios::binary);
            std::stringstream text;
            if (in) text << in.rdbuf();
            if (auto r = parse_body_relief(text.str(), radius)) {
                ++disk_reads;
                keep(name, std::move(r));
                return reliefs_;
            }
        }
        if (confirmed_.count(name) || now < retry_ || now < next_[name]) continue;
        try {
            ++asks;
            const std::string text = get_string(c, Call{"KSPHMIBodies", "Relief", {pb::enc_string(name)}});
            if (text == "v1 pending") {
                next_[name] = now + 2;
                return reliefs_;
            }
            if (text == "v1 none") {
                none_.insert(name);
                keep(name, std::nullopt);
                return reliefs_;
            }
            auto r = parse_body_relief(text, radius);
            if (!r) throw pb::DecodeError("KSPHMIBodies.Relief is not format v1");
            confirmed_.insert(name);
            const bool same = held && reliefs_->at(name)->sig == r->sig;
            if (!same) {
                log::info(LOG, fmt::str("body relief of %s: %dx%d, highest %.0f m, from the game", name.c_str(), r->width,
                                        r->height, r->highest));
                if (!file.empty()) {
                    std::error_code ec;
                    std::filesystem::create_directories(dir_, ec);
                    {
                        std::ofstream out(file + ".part", std::ios::binary | std::ios::trunc);
                        out << text;
                    }
                    std::filesystem::rename(file + ".part", file, ec);
                }
                keep(name, std::move(r));
            }
            return reliefs_;
        } catch (const RpcError& e) {  // KSPSerialIO.Hmi before 0.19.21.0
            if (short_error(e) != problem_) log::info(LOG, "body reliefs unavailable (smooth spheres): " + short_error(e));
            problem_ = short_error(e);
            retry_ = now + 30;
        } catch (const pb::DecodeError& e) {
            if (e.what() != problem_) log::warning(LOG, std::string("body reliefs: ") + e.what());
            problem_ = e.what();
            none_.insert(name);
        }
    }
    return reliefs_;
}

void BodyDetailPoller::publish(const std::string& name, BodyDetail detail, const std::vector<std::string>& keep) {
    auto next = std::make_shared<BodyDetails>();
    if (details_)
        for (const auto& [n, d] : *details_)
            if (std::find(keep.begin(), keep.end(), n) != keep.end()) (*next)[n] = d;
    (*next)[name] = std::make_shared<const BodyDetail>(std::move(detail));
    details_ = next;
}

void TerrainPoller::reset() {
    set_.reset();
    none_.clear();
    next_ = retry_ = -1e9;
}

std::shared_ptr<const BodyLooks> BodyLookPoller::poll(Client& c, double now, const std::string& first) {
    // Bodies still to fetch: their hash in the list differs from the look held.
    auto missing = [&] {
        std::vector<std::string> out;
        for (const auto& [name, hash] : wanted_) {
            const auto held = looks_ ? looks_->find(name) : BodyLooks::const_iterator{};
            if (!looks_ || held == looks_->end() || held->second->hash != hash) out.push_back(name);
        }
        std::stable_partition(out.begin(), out.end(), [&](const std::string& n) { return n == first; });
        return out;
    };
    try {
        if (now >= next_) {
            next_ = now + 2;
            const uint32_t revision = pb::dec_uint32(c.invoke(Call{"KSPHMIBodies", "Revision", {}}).data);
            if (!revision_ || *revision_ != revision) {
                auto list = parse_body_look_list(get_string(c, Call{"KSPHMIBodies", "List", {}}));
                if (!list) throw pb::DecodeError("KSPHMIBodies.List is not format v1");
                wanted_ = std::move(*list);
                revision_ = revision;
            }
            if (!problem_.empty()) log::info(LOG, "body looks: KSPHMIBodies answers again");
            problem_.clear();
        }
        const std::vector<std::string> todo = missing();
        if (todo.empty()) return looks_;
        auto next = std::make_shared<BodyLooks>(looks_ ? *looks_ : BodyLooks{});
        for (size_t i = 0; i < todo.size() && i < 3; ++i) {
            ++fetches;
            auto look = parse_body_look(get_string(c, Call{"KSPHMIBodies", "Look", {pb::enc_string(todo[i])}}));
            if (look) {
                wanted_[todo[i]] = look->hash;  // restyled since List(): take it as it is, never fetch in a loop
                (*next)[todo[i]] = std::make_shared<const BodyLook>(std::move(*look));
            }
            else wanted_.erase(todo[i]);  // gone or malformed: not asked again until the list changes
        }
        if (todo.size() <= 3) log::info(LOG, fmt::str("body looks: %zu bodies from the game", next->size()));
        looks_ = next;
    } catch (const RpcError& e) {  // no KSPHMIBodies (older KSPSerialIO.Hmi.dll), or a scene without it
        if (short_error(e) != problem_) log::info(LOG, "body looks unavailable (stock art): " + short_error(e));
        problem_ = short_error(e);
        next_ = now + 30;
    } catch (const pb::DecodeError& e) {
        if (e.what() != problem_) log::warning(LOG, std::string("body looks: ") + e.what());
        problem_ = e.what();
        next_ = now + 30;
    }
    return looks_;
}

const FleetPoller::Body& FleetPoller::body(Client& c, uint64_t id) {
    auto it = bodies_.find(id);
    if (it != bodies_.end()) return it->second;
    Body b;
    b.name = fmt::body(get_string(c, sc("CelestialBody_get_Name", {obj(id)})));
    if (get_bool(c, sc("CelestialBody_get_HasAtmosphere", {obj(id)})))
        b.atmosphere = get_double(c, sc("CelestialBody_get_AtmosphereDepth", {obj(id)}));
    if (uint64_t orbit = object(c, sc("CelestialBody_get_Orbit", {obj(id)})))  // null for the star
        b.parent = object(c, sc("Orbit_get_Body", {obj(orbit)}));
    return bodies_.emplace(id, b).first->second;
}

std::shared_ptr<const Fleet> FleetPoller::read(Client& c) {
    auto fleet = std::make_shared<Fleet>();
    fleet->ut = get_double(c, sc("get_UT"));
    // Career only (sandbox raises): each is simply left out.
    auto optional = [&](auto read) {
        try {
            read();
        } catch (const RpcError&) {
        } catch (const pb::DecodeError&) {
        }
    };
    optional([&] { fleet->funds = get_double(c, sc("get_Funds")); });
    optional([&] { fleet->science = pb::dec_float(c.invoke(sc("get_Science")).data); });
    optional([&] { fleet->reputation = pb::dec_float(c.invoke(sc("get_Reputation")).data); });
    optional([&] {
        uint64_t contracts = object(c, sc("get_ContractManager"));
        if (!contracts) return;
        const auto active = pb::dec_items(c.invoke(sc("ContractManager_get_ActiveContracts", {obj(contracts)})).data);
        fleet->contracts = static_cast<int>(active.size());
        // Mission Control lists them (style review S-029); a title the game refuses leaves the list out.
        optional([&] {
            std::vector<std::string> titles;
            for (const auto& item : active)
                titles.push_back(get_string(c, sc("Contract_get_Title", {obj(pb::dec_object(item))})));
            fleet->contract_titles = std::move(titles);
            // The VAB / SPH touch panel (user, 2026-12-05): deadline, rewards and the next requirement, each left
            // out when the game refuses it.
            for (size_t i = 0; i < active.size(); ++i) {
                const uint64_t id = pb::dec_object(active[i]);
                FleetContract k;
                k.title = fleet->contract_titles[i];
                auto positive = [&](const char* proc, std::optional<double>& out) {
                    optional([&] {
                        const double v = get_double(c, sc(proc, {obj(id)}));
                        if (std::isfinite(v) && v > 0) out = v;
                    });
                };
                positive("Contract_get_DateDeadline", k.deadline);
                positive("Contract_get_FundsCompletion", k.funds);
                positive("Contract_get_ReputationCompletion", k.reputation);
                positive("Contract_get_ScienceCompletion", k.science);
                optional([&] {
                    for (const auto& p : pb::dec_items(c.invoke(sc("Contract_get_Parameters", {obj(id)})).data)) {
                        const uint64_t pid = pb::dec_object(p);
                        if (get_bool(c, sc("ContractParameter_get_Completed", {obj(pid)})) ||
                            get_bool(c, sc("ContractParameter_get_Optional", {obj(pid)})))
                            continue;
                        k.requirement = get_string(c, sc("ContractParameter_get_Title", {obj(pid)}));
                        break;
                    }
                });
                fleet->contract_list.push_back(std::move(k));
            }
        });
    });
    uint64_t star = 0;
    for (const auto& item : pb::dec_items(c.invoke(sc("get_Vessels")).data)) {
        const uint64_t id = pb::dec_object(item);
        try {
            FleetVessel v;
            v.name = get_string(c, sc("Vessel_get_Name", {obj(id)}));
            v.type = enum_name(VESSEL_TYPES, get_int(c, sc("Vessel_get_Type", {obj(id)})));
            v.situation = enum_name(SITUATIONS, get_int(c, sc("Vessel_get_Situation", {obj(id)})));
            v.crew = get_int(c, sc("Vessel_get_CrewCount", {obj(id)}));
            const uint64_t orbit = object(c, sc("Vessel_get_Orbit", {obj(id)}));
            const uint64_t at = object(c, sc("Orbit_get_Body", {obj(orbit)}));
            v.apoapsis = get_double(c, sc("Orbit_get_ApoapsisAltitude", {obj(orbit)}));
            v.periapsis = get_double(c, sc("Orbit_get_PeriapsisAltitude", {obj(orbit)}));
            const Body& b = body(c, at);
            v.body = b.name, v.atmosphere = b.atmosphere;
            // The star is the body without a parent; the depth limit ends a malformed (cyclic) chain.
            uint64_t up = at;
            for (int depth = 0; up && !star && depth < 32; ++depth) {
                const uint64_t parent = body(c, up).parent;
                if (!parent) star = up;
                up = parent;
            }
            fleet->vessels.push_back(std::move(v));
        } catch (const RpcError&) {  // destroyed or recovered while we read it
        }
    }
    if (star) {
        const uint64_t frame = object(c, sc("CelestialBody_get_NonRotatingReferenceFrame", {obj(star)}));
        std::vector<FleetBody> planets, moons;
        for (const auto& item : pb::dec_items(c.invoke(sc("CelestialBody_get_Satellites", {obj(star)})).data)) {
            const uint64_t id = pb::dec_object(item);
            // y is the star's north: the ecliptic is the x/z plane.
            const auto p = pb::dec_tuple(c.invoke(sc("CelestialBody_Position", {obj(id), obj(frame)})).data);
            if (p.size() != 3) continue;
            FleetBody planet{body(c, id).name, "", std::hypot(p[0], p[2]), std::atan2(p[2], p[0])};
            planets.push_back(planet);
            for (const auto& moon : pb::dec_items(c.invoke(sc("CelestialBody_get_Satellites", {obj(id)})).data))
                moons.push_back(FleetBody{body(c, pb::dec_object(moon)).name, planet.name, 0, 0});
        }
        std::sort(planets.begin(), planets.end(), [](const FleetBody& a, const FleetBody& b) { return a.distance < b.distance; });
        fleet->bodies = planets;
        fleet->bodies.insert(fleet->bodies.end(), moons.begin(), moons.end());
    }
    return fleet;
}

std::shared_ptr<const Fleet> FleetPoller::poll(Client& c, double now) {
    if (now < next_) return fleet_;
    next_ = now + period_;
    const double start = monotonic();
    try {
        fleet_ = read(c);
        ++reads;
        if (!problem_.empty() || reads == 1)
            log::info(LOG, fmt::str("tracking station: %zu vessels, %zu bodies read in %.0f ms", fleet_->vessels.size(),
                                    fleet_->bodies.size(), (monotonic() - start) * 1000));
        problem_.clear();
    } catch (const RpcError& e) {
        if (short_error(e) != problem_) log::warning(LOG, "tracking station fleet unavailable: " + short_error(e));
        problem_ = short_error(e);
    } catch (const pb::DecodeError& e) {
        if (e.what() != problem_) log::warning(LOG, std::string("tracking station fleet: bad value: ") + e.what());
        problem_ = e.what();
    }
    return fleet_;
}

void FleetPoller::reset() {
    fleet_.reset(), bodies_.clear(), problem_.clear();
    next_ = -1e9, reads = 0;
}

std::shared_ptr<const ShipReport> ShipReportPoller::poll(Client& c, double now) {
    if (now < retry_at_) return report_;
    uint32_t revision;
    try {
        revision = pb::dec_uint32(c.invoke(Call{"KSPHMI", "Revision", {}}).data);
    } catch (const RpcError& e) {  // no such service (DLL or kRPC missing), or not in the editor
        fail(short_error(e), false);
        revision_.reset();
        retry_at_ = now + retry_seconds_;
        return nullptr;
    } catch (const pb::DecodeError& e) {
        fail(std::string("bad revision: ") + e.what(), true);
        revision_.reset();
        retry_at_ = now + retry_seconds_;
        return nullptr;
    }
    if (revision_ && *revision_ == revision) return report_;
    revision_ = revision;
    std::string text;
    try {
        ++fetches;
        text = get_string(c, Call{"KSPHMI", "ShipReport", {}});
    } catch (const RpcError& e) {
        fail(short_error(e), false);
        revision_.reset();
        retry_at_ = now + retry_seconds_;
        return nullptr;
    } catch (const pb::DecodeError& e) {
        fail(std::string("bad report value: ") + e.what(), true);
        return nullptr;
    }
    if (text.empty()) {  // the editor has not reported a ship yet
        fail("no ship reported yet", false);
        return nullptr;
    }
    std::string error;
    auto parsed = parse_ship_report(text, &error);
    if (!parsed) {  // kept until the revision changes: the same text would fail again
        fail(fmt::str("revision %u rejected: ", revision) + error, true);
        return nullptr;
    }
    // one line per newly fetched revision (the revision only moves when the report changes)
    log::info(LOG, fmt::str("ship report: revision %u, %s, %s, %d stages%s", revision, parsed->name.c_str(),
                            parsed->situation.c_str(), static_cast<int>(parsed->stages.size()),
                            parsed->delta_v_pending ? " (delta-v pending)" : ""));
    log::info(LOG, "editor report: mode " + parsed->editor_mode);
    problem_.clear();
    // KSP recomputes delta-v after every edit: the report says dv=pending for about a second, and the stage list
    // blanked each time (user, 2026-11-16). Keep the previous stages of the same ship until the new ones arrive.
    if (parsed->delta_v_pending && !parsed->empty_craft() && report_ && !report_->delta_v_pending &&
        !report_->stages.empty() && report_->name == parsed->name) {
        parsed->stages = report_->stages;
        parsed->has_kerbin_asl = report_->has_kerbin_asl;
        parsed->delta_v_pending = false;
    }
    report_ = std::make_shared<const ShipReport>(std::move(*parsed));
    return report_;
}

// ================================================================================================ KrpcSource
KrpcSource::KrpcSource(Options options)
    : Source("KrpcSource"), options_(std::move(options)), configured_(options_.address),
      details_(scoped_cache_dir(body_look_cache_dir(), options_.cache_scope)),
      reliefs_(scoped_cache_dir(body_look_cache_dir(), options_.cache_scope)),
      game_art_(scoped_cache_dir(game_art_cache_dir(), options_.cache_scope)),
      terrain_(scoped_cache_dir(terrain_cache_dir(), options_.cache_scope)),
      vessel_model_(scoped_cache_dir(ModelDiskCache::default_dir(), options_.cache_scope)) {
    period_ = 1.0 / std::max(options_.rate_hz, 0.5);
    if (!options_.label.empty()) {  // labelled from the first frame, before any connection attempt
        Snapshot first;
        first.source_label = options_.label;
        first.server = options_.label + "  \xC2\xB7  " + fmt::str("kRPC %s:%d", options_.address.c_str(), options_.rpc_port);
        first.detail = "connecting to kRPC at " + options_.address + ":" + std::to_string(options_.rpc_port);
        Source::publish(std::move(first));
    }
}

KrpcSource::~KrpcSource() { stop(); }

std::string KrpcSource::address() const {
    std::lock_guard<std::mutex> lock(address_mutex_);
    return options_.address;
}

std::string KrpcSource::target() const {
    std::lock_guard<std::mutex> lock(address_mutex_);
    return target_.empty() ? options_.address : target_;
}

std::string KrpcSource::choose_target() {
    const std::string host = address();
    std::string chosen;
    if (!options_.prefer_mac.empty() && !is_ipv4_literal(host)) {
        if (!endpoint_ || endpoint_->host() != host) endpoint_.emplace(host, options_.prefer_mac);
        const std::string before = endpoint_->current();
        const EndpointChoice choice = endpoint_->resolve(endpoint_ok_);
        chosen = choice.address;  // "" (does not resolve): connect reports it with the name
        if (!chosen.empty() && chosen != before)
            log::info(LOG, "kRPC endpoint " + host + " is " + chosen + endpoint_note(choice, before));
    }
    std::lock_guard<std::mutex> lock(address_mutex_);
    target_ = chosen;
    return chosen.empty() ? host : chosen;
}

void KrpcSource::note_context_skin(const Context& ctx) {
    // One lost datagram must not read as "skin field gone": the display takes every change of the field as a new
    // request (SkinChoice), which would drop a keyboard choice. Three unanswered requests in a row do clear it.
    if (ctx.answered) context_misses_ = 0;
    else if (++context_misses_ < 3) return;
    if (ctx.skin != context_skin_)
        log::info(LOG, "context skin: " + (ctx.skin.empty() ? std::string("none (the [display] setting)") : ctx.skin));
    context_skin_ = ctx.skin;
}

void KrpcSource::publish(Snapshot snap) {
    snap.server = fmt::str("kRPC %s:%d", address().c_str(), options_.rpc_port);
    if (!options_.label.empty()) snap.server = options_.label + "  \xC2\xB7  " + snap.server;
    snap.source_label = options_.label;
    // The context channel (UDP 50002) also carries the simulator's skin choice: ask about once a second in every
    // state, flight included. Bounded (0.15 s) and on this thread, never on the frame loop.
    double now = monotonic();
    if (now - context_at_ >= 1.0) {
        context_at_ = now;
        Context ctx = read_context_reply(target(), options_.context_port);
        note_context_skin(ctx);
        if (snap.state == State::NoVessel && snap.scene.empty()) snap.scene = ctx.scene;
    }
    snap.skin = context_skin_;
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        snap.facility_reply = facility_reply_;
    }
    if (snap.state != State::Connecting) snap.game = "ksp1";  // kRPC answered: KSP 1 (skin auto picks ksp1)
    Source::publish(std::move(snap));
}

void KrpcSource::command(const Command& c) {
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        if (commands_.size() >= 16) return;  // hammered keys must not build a backlog
        commands_.push_back(c);
        commands_.back().queued = monotonic();
    }
    input_cv_.notify_all();
    wake();
}

void KrpcSource::send_one(Client& conn, const Command& cmd, uint64_t vessel, const std::string& scene, uint64_t control) {
    if (cmd.kind == Command::GoFacility) return go_one(cmd);
    if (cmd.kind == Command::ScansatAction) {
        if (vessel) send_scansat_one(conn, cmd);
        else log::info(LOG, "key " + command_name(cmd) + " ignored in scene '" + scene + "'");
        return;
    }
    if (cmd.kind == Command::MechJebSet || cmd.kind == Command::MechJebAction) {
        if (vessel) send_mechjeb_one(conn, cmd);
        else log::info(LOG, "key " + command_name(cmd) + " ignored in scene '" + scene + "'");
        return;
    }
    const double start = monotonic();
    try {
        const std::string what = send_command(conn, cmd, vessel, scene, control);
        const double done = monotonic();
        log::info(LOG, fmt::str("key: %s (queued %.0f ms, kRPC %.0f ms)", what.c_str(),
                                cmd.queued > 0 ? (start - cmd.queued) * 1000 : 0.0, (done - start) * 1000));
    } catch (const RpcError& e) {  // old KSPSerialIO.Hmi.dll, scene changed, vessel gone, staging locked
        log::warning(LOG, "key " + command_name(cmd) + " not applied: " + short_error(e));
    } catch (const pb::DecodeError& e) {
        log::warning(LOG, "key " + command_name(cmd) + " not applied: " + short_error(e));
    }
}

void KrpcSource::go_one(const Command& cmd) {
    // Nonces start at a random value each run: the plugin answers a repeated nonce with its last reply and does
    // nothing, so a restarted HMI must not reuse the previous run's numbers.
    if (go_nonce_ == 0) go_nonce_ = std::random_device{}() | 1u;
    const uint32_t nonce = ++go_nonce_;
    const double start = monotonic();
    const auto r = send_go(target(), options_.context_port, nonce, cmd.key, cmd.value != 0);
    FacilityReply reply;
    reply.target = cmd.key;
    reply.status = r ? r->status : "no_reply";
    reply.reason = r ? r->reason : "";
    log::info(LOG, fmt::str("facility: %s -> %s%s%s (queued %.0f ms, UDP %.0f ms)", command_name(cmd).c_str(),
                            reply.status.c_str(), reply.reason.empty() ? "" : " ", reply.reason.c_str(),
                            cmd.queued > 0 ? (start - cmd.queued) * 1000 : 0.0, (monotonic() - start) * 1000));
    std::lock_guard<std::mutex> lock(input_mutex_);
    reply.seq = facility_reply_ ? facility_reply_->seq + 1 : 1;
    facility_reply_ = reply;
    context_at_ = 0;  // ask for the scene again at the next publish: it may have changed
}

void KrpcSource::send_mechjeb_one(Client& conn, const Command& cmd) {
    // The plugin answers every MechJeb command; the reply goes into the next snapshot, so the scene shows a refusal
    // at once instead of waiting for its confirmation timeout.
    const double start = monotonic();
    std::string reply;
    try {
        reply = send_mechjeb(conn, cmd);
        log::info(LOG, fmt::str("mechjeb: %s -> %s (queued %.0f ms, kRPC %.0f ms)", command_name(cmd).c_str(),
                                reply.c_str(), cmd.queued > 0 ? (start - cmd.queued) * 1000 : 0.0,
                                (monotonic() - start) * 1000));
    } catch (const RpcError& e) {  // no such procedure (older KSPSerialIO.Hmi.dll), scene changing
        reply = short_error(e);
        log::warning(LOG, "mechjeb: " + command_name(cmd) + " not applied: " + reply);
    } catch (const pb::DecodeError& e) {
        reply = short_error(e);
        log::warning(LOG, "mechjeb: " + command_name(cmd) + " not applied: " + reply);
    }
    std::lock_guard<std::mutex> lock(input_mutex_);
    MechJebReply r;
    r.seq = mechjeb_reply_ ? mechjeb_reply_->seq + 1 : 1;
    r.target = cmd.key;
    r.reply = reply;
    mechjeb_reply_ = r;
}

void KrpcSource::send_scansat_one(Client& conn, const Command& cmd) {
    const double start = monotonic();
    std::string reply;
    try {
        reply = send_scansat(conn, cmd);
        log::info(LOG, fmt::str("scansat: %s -> %s (queued %.0f ms, kRPC %.0f ms)", command_name(cmd).c_str(),
                                reply.c_str(), cmd.queued > 0 ? (start - cmd.queued) * 1000 : 0.0,
                                (monotonic() - start) * 1000));
    } catch (const RpcError& e) {  // no such procedure (older KSPSerialIO.Hmi.dll), scene changing
        reply = short_error(e);
        log::warning(LOG, "scansat: " + command_name(cmd) + " not applied: " + reply);
    } catch (const pb::DecodeError& e) {
        reply = short_error(e);
        log::warning(LOG, "scansat: " + command_name(cmd) + " not applied: " + reply);
    }
    std::lock_guard<std::mutex> lock(input_mutex_);
    ScansatReply r;
    r.seq = scansat_reply_ ? scansat_reply_->seq + 1 : 1;
    r.command = cmd.key;
    r.reply = reply;
    scansat_reply_ = r;
}

void KrpcSource::command_loop(Client& conn, uint64_t vessel, uint64_t control, const std::atomic<bool>& stop) {
    try {
        while (true) {
            std::vector<Command> todo;
            {
                std::unique_lock<std::mutex> lock(input_mutex_);
                input_cv_.wait(lock, [&] { return stop.load() || !commands_.empty(); });
                if (stop) return;  // whatever is still queued goes to the next session's sender or loop
                todo.swap(commands_);
            }
            for (const Command& cmd : todo) send_one(conn, cmd, vessel, "flight", control);
            wake();  // sample the result now rather than at the end of the telemetry period
        }
    } catch (const std::exception& e) {  // the link broke: the telemetry thread ends the session as well
        log::warning(LOG, std::string("command sender stopped: ") + short_error(e));
    }
}

void KrpcSource::hold(const Held& h) {
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        if (h == held_) return;
        held_ = h;
    }
    wake();
}

void KrpcSource::set_cockpit(bool shown) {
    if (cockpit_.exchange(shown) != shown) wake();
}

void KrpcSource::set_mechjeb(bool shown) {
    if (mechjeb_.exchange(shown) != shown) wake();
}

void KrpcSource::set_map(bool shown) {
    if (map_.exchange(shown) != shown) wake();
}

void KrpcSource::set_docking(bool shown) {
    if (docking_.exchange(shown) != shown) wake();
}

void KrpcSource::set_scansat(const ScansatWants& wants) {
    bool changed;
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        changed = scansat_ != wants;
        scansat_ = wants;
    }
    if (changed) wake();
}

void KrpcSource::set_contracts(bool shown) {
    if (contracts_.exchange(shown) != shown) wake();
}

void KrpcSource::send_inputs(Client& conn, uint64_t vessel, const std::string& scene) {
    std::vector<Command> todo;
    Held held;
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        if (!sender_active_) todo.swap(commands_);  // in flight the command thread sends them at once
        held = held_;
    }
    for (const Command& cmd : todo) send_one(conn, cmd, vessel, scene, 0);
    if (!vessel) {  // held keys act in flight only; the plugin's 0.5 s timeout releases what was sent before
        sent_ = Held{};
        nudged_at_ = -1;
        return;
    }
    const bool axes = held.axes() || sent_.axes();  // while held, then once more with zeros
    if (!axes && !held.throttle) {
        nudged_at_ = -1;
        return;
    }
    const double now = monotonic();
    const double dt = !held.throttle ? 0 : nudged_at_ < 0 ? period_ : std::min(0.25, now - nudged_at_);
    try {
        send_held(conn, held, dt, axes);
        if (!held_problem_.empty()) log::info(LOG, "held keys applied again");
        held_problem_.clear();
    } catch (const RpcError& e) {  // no KSPHMIFlight service: KSPSerialIO.Hmi.dll older than 0.19.6.0
        const std::string why = short_error(e);
        if (why != held_problem_) log::warning(LOG, "held keys not applied: " + why);
        held_problem_ = why;
    }
    sent_ = held;
    nudged_at_ = held.throttle ? now : -1;
}

void KrpcSource::on_stop() {
    std::lock_guard<std::mutex> lock(client_mutex_);
    if (active_) active_->close();
}

std::unique_ptr<Client> KrpcSource::connect() {
    Client::Options o;
    o.address = target();
    o.rpc_port = options_.rpc_port;
    o.stream_port = options_.stream_port;
    o.name = options_.client_name;
    o.tcp_timeout = options_.tcp_timeout;
    o.handshake_timeout = options_.connect_timeout;
    return std::make_unique<Client>(o);
}

std::string KrpcSource::discover_server() { return discover(options_.context_port); }

void KrpcSource::run() {
    while (!stopping()) {
        std::string where = fmt::str("%s:%d", address().c_str(), options_.rpc_port);
        Snapshot connecting;
        connecting.detail = "connecting to kRPC at " + where;
        publish(connecting);
        std::unique_ptr<Client> conn;
        try {
            choose_target();
            conn = connect();
            endpoint_ok_ = true;
        } catch (const std::exception& e) {  // refused (KSP closed), timeout, handshake rejected by the server
            endpoint_ok_ = false;
            log::warning(LOG, "kRPC at " + where + ": " + short_error(e));
            Snapshot s;
            s.detail = "kRPC at " + where + ": " + short_error(e);
            publish(s);
            // A discovered number that stops answering gives way to the configured name, resolved again on the
            // next attempt: the Mac kept a discovered 192.168.0.152 for hours after the LAN moved (2026-11-18).
            if (address() != configured_) {
                log::info(LOG, "kRPC: " + address() + " stopped answering; resolving " + configured_ + " again");
                {
                    std::lock_guard<std::mutex> lock(address_mutex_);
                    options_.address = configured_;
                }
                wait(options_.retry_seconds);
                continue;
            }
            // DHCP may have reassigned the PC. The game already answers scene requests on UDP 50002,
            // including broadcast requests from a new Pi address.
            std::string found = options_.discovery ? discover_server() : "";
            if (!found.empty() && found != address()) {
                log::info(LOG, "discovered KSP at " + found + " (previously " + address() + ")");
                std::lock_guard<std::mutex> lock(address_mutex_);
                options_.address = found;
                continue;
            }
            wait(options_.retry_seconds);
            continue;
        }
        log::info(LOG, "connected to kRPC at " + where);
        {
            std::lock_guard<std::mutex> lock(client_mutex_);
            active_ = conn.get();
        }
        if (stopping()) conn->close();
        try {
            session(*conn);
        } catch (const std::exception& e) {  // connection lost mid-session: start over
            log::warning(LOG, "kRPC session ended: " + short_error(e));
            Snapshot s;
            s.detail = "lost kRPC at " + where + ": " + short_error(e);
            publish(s);
        }
        {
            std::lock_guard<std::mutex> lock(client_mutex_);
            active_ = nullptr;
        }
        conn->close();
        conn.reset();
        wait(options_.retry_seconds);
    }
}

void KrpcSource::session(Client& conn) {
    ship_.reset();
    contracts_poller_.reset();  // a new connection: the first contracts report is no popup
    std::string lost;  // the last "vessel lost" reason, logged once
    while (!stopping()) {
        uint64_t vessel = 0;
        std::string why = "no active vessel";
        try {
            vessel = object(conn, sc("get_ActiveVessel"));
        } catch (const RpcError& e) {  // not in the flight scene (some scenes raise)
            vessel = 0;
            why = short_error(e);
        }
        if (vessel) {
            try {
                follow(conn, vessel);
                lost.clear();
                continue;
            } catch (const RpcError& e) {
                // The vessel was destroyed or the scene changed while we read it. After flight -> VAB, kRPC kept
                // returning the old vessel for minutes ("the game is between states"): retrying at once looped
                // ~13 times a second and never showed the VAB (user, 2026-11-16). Treat it as no vessel this round.
                why = short_error(e);
                if (why != lost) log::info(LOG, "vessel lost: " + why);
                lost = why;
                vessel = 0;
            }
        }
        if (!vessel) {  // kRPC 0.7 at the Space Center / Tracking Station returns null instead of raising
            contracts_poller_.reset();  // out of flight: back in flight, the first contracts report is no popup
            Snapshot s;
            s.state = State::NoVessel;
            Context ctx = read_context_reply(target(), options_.context_port);
            s.scene = ctx.scene;
            note_context_skin(ctx);
            context_at_ = monotonic();
            // The VAB shows the editor ship report when KSPSerialIO.Hmi.dll serves it; polled about twice a second.
            send_inputs(conn, 0, s.scene);
            const bool vab = s.scene == "vab";
            if (vab) s.ship = ship_.poll(conn, monotonic());
            else ship_.reset();
            // The Tracking Station lists the whole fleet (FleetPoller, every 5 s); every other facility screen shows its
            // SPACE PROGRAM strip from the same report (style review S-029; nothing shown when the call fails).
            if (s.scene == "tracking_station") {
                s.fleet = fleet_.poll(conn, monotonic());
                s.body_looks = looks_.poll(conn, monotonic());
            } else if (find_view(s.scene)) {  // the VAB too: its touch panel lists the active contracts
                s.fleet = fleet_.poll(conn, monotonic());
            } else {
                fleet_.reset();
            }
            s.detail = why;
            s.received = monotonic();
            publish(s);
            wait(vab ? 0.5 : 1.0);
        }
    }
}

void KrpcSource::follow(Client& c, uint64_t vessel) {
    // Stream one vessel around one body; returns when either changes so the caller re-opens the streams.
    uint64_t orbit = object(c, sc("Vessel_get_Orbit", {obj(vessel)}));
    uint64_t body = object(c, sc("Orbit_get_Body", {obj(orbit)}));
    uint64_t body_frame = object(c, sc("CelestialBody_get_ReferenceFrame", {obj(body)}));
    uint64_t flight = object(c, sc("Vessel_Flight", {obj(vessel), obj(body_frame)}));  // surface-relative speeds
    std::string name = get_string(c, sc("Vessel_get_Name", {obj(vessel)}));
    double radius = get_double(c, sc("CelestialBody_get_EquatorialRadius", {obj(body)}));
    double atmosphere = get_bool(c, sc("CelestialBody_get_HasAtmosphere", {obj(body)}))
                            ? get_double(c, sc("CelestialBody_get_AtmosphereDepth", {obj(body)}))
                            : 0.0;
    std::string body_name = fmt::body(get_string(c, sc("CelestialBody_get_Name", {obj(body)})));
    uint64_t inertial = object(c, sc("CelestialBody_get_NonRotatingReferenceFrame", {obj(body)}));
    double mu = get_double(c, sc("CelestialBody_get_GravitationalParameter", {obj(body)}));
    std::optional<Axes> axes;

    const double rate = 1.0 / period_;
    Group streams(c);
    streams.add("ut", sc("get_UT"), rate);
    bool has_warp = false;  // NEXT EVENTS shows warp above 1x; optional, never a reason to drop the session
    optional_step([&] { streams.add("warp", sc("get_WarpRate"), rate), has_warp = true; }, [] {});
    streams.add("name", sc("Vessel_get_Name", {obj(vessel)}), rate);  // streamed: a rename shows at once
    std::string vessel_type;  // the ORBIT icon; fixed for the session (switching vessels starts a new one)
    optional_step([&] { vessel_type = enum_name(VESSEL_TYPES, pb::dec_sint32(c.invoke(sc("Vessel_get_Type", {obj(vessel)})).data)); },
                  [] {});
    streams.add("situation", sc("Vessel_get_Situation", {obj(vessel)}), rate);
    streams.add("body", sc("Orbit_get_Body", {obj(orbit)}), rate);
    for (const char* f : {"MeanAltitude", "Speed", "VerticalSpeed"})
        streams.add(f, sc(std::string("Flight_get_") + f, {obj(flight)}), rate);
    for (const char* f : {"Speed", "ApoapsisAltitude", "PeriapsisAltitude", "TimeToApoapsis", "TimeToPeriapsis",
                          "Inclination", "Eccentricity", "Period", "SemiMajorAxis", "TrueAnomaly"})
        streams.add(std::string("orbit.") + f, sc(std::string("Orbit_get_") + f, {obj(orbit)}), rate);
    streams.add("position", sc("Vessel_Position", {obj(vessel), obj(inertial)}), rate);
    streams.add("velocity", sc("Vessel_Velocity", {obj(vessel), obj(inertial)}), rate);

    // Optional panels: any failure (RPC error, or a procedure missing in another kRPC version) disables that panel
    // only and never interrupts the orbital telemetry.
    std::unique_ptr<NavigationStreams> nav;
    // The numpad remote (KSPSerialIO.Hmi 0.19.8.3 RemoteKeys, 0.19.8.2 SceneSteps), on its own: a navigation sample that fails (the launch
    // pad's singular frames) must not drop presses. An older plugin has no SceneSteps, and nothing changes.
    Group remote(c);
    optional_step([&] { remote.add("RemoteKeys", Call{"KSPHMIFlight", "RemoteKeys", {}}, rate); },
                  [&] { optional_step([&] { remote.add("SceneSteps", Call{"KSPHMIFlight", "SceneSteps", {}}, rate); }, [] {}); });
    std::unique_ptr<SystemsStreams> systems;
    std::unique_ptr<ManeuverStreams> maneuver;
    std::unique_ptr<TargetStreams> targets;
    const bool eva = vessel_type == "eva";
    std::optional<Kerbal> kerbal;  // the kerbal card: read once, it does not change during the walk
    if (eva)
        optional_step(
            [&] {
                const auto crew = pb::dec_items(c.invoke(sc("Vessel_get_Crew", {obj(vessel)})).data);
                if (crew.empty()) return;
                const uint64_t member = pb::dec_object(crew.front());
                Kerbal k;
                optional_step([&] { k.trait = get_string(c, sc("CrewMember_get_Trait", {obj(member)})); }, [] {});
                optional_step([&] {
                    k.level = experience_level(pb::dec_float(c.invoke(sc("CrewMember_get_Experience", {obj(member)})).data));
                }, [] {});
                kerbal = k;
            },
            [] {});
    try {
        nav = std::make_unique<NavigationStreams>(c, vessel, rate, eva);
    } catch (const RpcError& e) {
        log::warning(LOG, "navball unavailable: " + short_error(e));
    }
    if (!eva) try {  // a kerbal on EVA cannot plan maneuvers
        maneuver = std::make_unique<ManeuverStreams>(c, vessel, body, inertial);
    } catch (const RpcError& e) {
        log::warning(LOG, "maneuver orbit unavailable: " + short_error(e));
    }
    try {
        targets = std::make_unique<TargetStreams>(c, vessel, orbit, body, inertial, eva);
    } catch (const RpcError& e) {
        log::warning(LOG, "target orbit unavailable: " + short_error(e));
    }
    try {
        systems = std::make_unique<SystemsStreams>(c, vessel, eva);
    } catch (const RpcError& e) {
        log::warning(LOG, "resources/staging unavailable: " + short_error(e));
    }
    std::unique_ptr<CockpitStreams> cockpit;  // only while the cockpit panel scene is shown
    double cockpit_retry = 0;
    std::unique_ptr<DockingStreams> docking;  // only while the DOCKING scene is shown
    double docking_retry = 0;
    std::string docking_problem;
    // Commands in flight go through their own thread on this connection (see command_loop), with the vessel's
    // Control object looked up once.
    const uint64_t control = object(c, sc("Vessel_get_Control", {obj(vessel)}));
    std::atomic<bool> stop_sender{false};
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        sender_active_ = true;
    }
    std::thread sender([this, &c, vessel, control, &stop_sender] { command_loop(c, vessel, control, stop_sender); });
    struct StopSender {
        KrpcSource& self;
        std::atomic<bool>& stop;
        std::thread& thread;
        ~StopSender() {
            {
                std::lock_guard<std::mutex> lock(self.input_mutex_);
                stop = true;
                self.sender_active_ = false;
            }
            self.input_cv_.notify_all();
            thread.join();
        }
    } stop_guard{*this, stop_sender, sender};
    log::info(LOG, "following " + name + " around " + body_name);
    vessel_view_.reset();
    vessel_wire_.reset();
    vessel_model_.reset();
    mechjeb_poller_.reset();  // the contracts poller is not: a vessel or SOI change must not hide a popup
    scansat_poller_.reset();
    auto d = [&](const std::string& key) { return pb::dec_double(c.stream(streams.id(key)).data); };
    while (!stopping()) {
        // Also a liveness probe: throws when the socket is gone (0 = left flight).
        if (object(c, sc("get_ActiveVessel")) != vessel) return;
        send_inputs(c, vessel, "flight");
        if (stream_object(c, streams.id("body")) != body) return;  // sphere of influence change: new frames
        Snapshot s;
        s.state = State::Flight;
        s.ut = d("ut");
        if (has_warp) optional_step([&] {
            const double w = pb::dec_float(c.stream(streams.id("warp")).data);
            if (std::isfinite(w) && w > 0) s.warp_rate = w;
        }, [] {});
        s.vessel = pb::dec_string(c.stream(streams.id("name")).data);
        s.vessel_type = vessel_type;
        s.kerbal = kerbal;
        s.situation = enum_name(SITUATIONS, pb::dec_sint32(c.stream(streams.id("situation")).data));
        s.altitude = d("MeanAltitude");
        s.surface_speed = d("Speed");
        s.vertical_speed = d("VerticalSpeed");
        s.orbital_speed = d("orbit.Speed");
        s.apoapsis = d("orbit.ApoapsisAltitude");
        s.periapsis = d("orbit.PeriapsisAltitude");
        s.time_to_apoapsis = d("orbit.TimeToApoapsis");
        s.time_to_periapsis = d("orbit.TimeToPeriapsis");
        s.inclination = degrees_of(d("orbit.Inclination"));
        s.eccentricity = d("orbit.Eccentricity");
        s.period = d("orbit.Period");
        s.semi_major_axis = d("orbit.SemiMajorAxis");
        s.true_anomaly = d("orbit.TrueAnomaly");
        Vec3 position = vec3(c.stream(streams.id("position")).data);
        Vec3 velocity = vec3(c.stream(streams.id("velocity")).data);
        if (!axes) axes = view_axes(position, velocity);
        s.body = body_name;
        s.body_radius = radius;
        s.atmosphere_depth = atmosphere;
        if (nav) optional_step([&] { s.nav = nav->sample(); }, [&] { nav->invalidate(); });  // transient change
        if (remote.has("RemoteKeys"))  // a value that does not decode drops the remote, never the sample
            optional_step([&] { s.remote_keys = parse_remote_keys(pb::dec_string(c.stream(remote.id("RemoteKeys")).data)); },
                          [&] { remote.clear(); });
        else if (remote.has("SceneSteps"))  // KSPSerialIO.Hmi 0.19.8.2: the scene keys only
            optional_step([&] { RemoteKeys k;
                k.steps = pb::dec_sint32(c.stream(remote.id("SceneSteps")).data);
                s.remote_keys = k; },
                          [&] { remote.clear(); });
        // Optional resources/staging sample: a failure blanks that panel, never the session.
        if (systems)
            optional_step([&] { s.systems = systems->sample(); }, [&] { s.systems.reset(); });
        s.orbit_state = OrbitState{position, velocity, mu, *axes};
        // Optional dashed post-burn orbit: a failure only hides it (retried after 1 s).
        if (maneuver) optional_step([&] { s.maneuver_orbit = maneuver->sample(mu); }, [&] { maneuver->invalidate(); });
        // Optional target orbit, closest approach and encounters (about 1 Hz): each failure drops only its value.
        if (targets)
            optional_step(
                [&] {
                    const auto& t = targets->sample(s.ut);
                    s.target_orbit = t.target, s.approach = t.approach, s.encounters = t.encounters;
                    s.satellites = t.satellites, s.sun_direction = t.sun;
                },
                [] {});
        // A kerbal has no side view to draw (the VESSEL panel shows its kerbal card): no KSPHMIFlight calls for it.
        // The wireframe first; an older plugin without it gets the side view (one cheap retry every 5 s).
        if (!eva) {
            s.vessel_wire = vessel_wire_.poll(c, monotonic());
            if (s.vessel_wire) s.vessel_model = vessel_model_.poll(c, monotonic(), s.vessel_wire->revision);
            if (!s.vessel_wire) s.vessel_view = vessel_view_.poll(c, monotonic());
        }
        {  // the ground path, only while the vessel may come down
            const auto d = descent_.poll(c, monotonic(), !s.on_ground() && s.periapsis < 25000);
            s.descent = d.report, s.descent_known = d.known, s.descent_at = d.at;
            s.terrain = terrain_.poll(c, monotonic(), body_name, d.report, s.body_radius);
        }
        s.body_looks = looks_.poll(c, monotonic(), body_name);  // the body we orbit first  // its own errors only clear the VESSEL panel
        s.body_details = details_.poll(c, monotonic(), wanted_body_details(monotonic()));  // MAP VIEW's large spheres
        if (cockpit_.load()) {
            const double now = monotonic();
            if (!cockpit && now >= cockpit_retry) {
                try {
                    cockpit = std::make_unique<CockpitStreams>(c, vessel, rate);
                } catch (const RpcError& e) {
                    log::warning(LOG, "cockpit panel data unavailable: " + short_error(e));
                    cockpit_retry = now + 5;
                }
            }
            if (cockpit)  // a failure blanks the panel's states for a moment, never the session
                optional_step([&] { s.cockpit = cockpit->sample(now); }, [&] { cockpit.reset(), cockpit_retry = now + 2; });
        } else {
            cockpit.reset();
        }
        if (docking_.load()) {  // ports chosen on a change, the geometry streamed in the own port's frame; read only
            const double now = monotonic();
            if (!docking && now >= docking_retry) {
                try {
                    docking = std::make_unique<DockingStreams>(c, vessel);
                    docking_problem.clear();
                } catch (const RpcError& e) {
                    docking_problem = short_error(e);
                    log::warning(LOG, "docking data unavailable: " + docking_problem);
                    docking_retry = now + 5;
                }
            }
            if (docking) {
                try {
                    s.docking = docking->sample(now);
                } catch (const krpc::ConnectionError&) {
                    throw;
                } catch (const std::exception& e) {  // a port vanished between calls: start over in a moment
                    docking_problem = short_error(e);
                    log::warning(LOG, "docking data: " + docking_problem);
                    docking.reset(), docking_retry = now + 2;
                }
            }
            s.docking_problem = docking_problem;
        } else {
            docking.reset();
        }
        if (mechjeb_.load()) {  // one Revision call every 0.5 s, the report only when it changed
            s.mechjeb = mechjeb_poller_.poll(c, monotonic());
            s.mechjeb_problem = mechjeb_poller_.problem();
            std::lock_guard<std::mutex> lock(input_mutex_);
            s.mechjeb_reply = mechjeb_reply_;
        } else {
            mechjeb_poller_.reset();
        }
        {  // every flight scene (the tab shows only with SCANsat); maps and a site only while SCANSAT is shown. Read only.
            ScansatWants wants;
            {
                std::lock_guard<std::mutex> lock(input_mutex_);
                wants = scansat_;
                s.scansat_reply = scansat_reply_;
            }
            scansat_poller_.poll(c, monotonic(), wants, s);
        }
        // Every flight scene (the popups); every second while CONTRACTS is shown, else every two. Read only.
        if (map_.load()) map_poller_.poll(c, monotonic(), s);  // twice a second, the camera every sample; read only
        else map_poller_.reset();
        s.body_reliefs = reliefs_.poll(c, monotonic(), wanted_body_details(monotonic()), s.map);  // MAP VIEW's relief
        s.body_clouds = clouds_.poll(c, monotonic(), !wanted_body_details(monotonic()).empty());  // MAP VIEW's clouds
        s.game_art = game_art_.poll(c, monotonic());  // the KSP1 skin's icons: cached on disk, one call every 30 s
        s.contracts = contracts_poller_.poll(c, monotonic(), contracts_.load());
        s.contracts_problem = contracts_poller_.problem();
        s.contract_events = contracts_poller_.events();
        s.received = monotonic();
        publish(std::move(s));
        wait(period_);
    }
}

// ================================================================================================ demo
KeplerState kepler_state(double a, double e, double mu, double mean_anomaly) {
    double m = std::fmod(mean_anomaly, 2 * PI);
    if (m < 0) m += 2 * PI;
    double ecc = e < 0.8 ? m : PI;
    for (int i = 0; i < 50; ++i) {  // Newton on Kepler's equation E - e sin E = M
        double step = (ecc - e * std::sin(ecc) - m) / (1 - e * std::cos(ecc));
        ecc -= step;
        if (std::fabs(step) < 1e-12) break;
    }
    double nu = 2 * std::atan2(std::sqrt(1 + e) * std::sin(ecc / 2), std::sqrt(1 - e) * std::cos(ecc / 2));
    double r = a * (1 - e * std::cos(ecc));
    double speed = std::sqrt(mu * (2 / r - 1 / a));
    double p = a * (1 - e * e);
    double radial = std::sqrt(mu / p) * e * std::sin(nu);
    nu = std::fmod(nu, 2 * PI);
    if (nu < 0) nu += 2 * PI;
    return {r, nu, speed, radial};
}

DemoSource::DemoSource(double speed, double rate_hz, double periapsis, double apoapsis)
    : Source("DemoSource"), speed_(speed), period_s_(1.0 / std::max(rate_hz, 0.5)) {
    double rp = KERBIN_RADIUS + periapsis, ra = KERBIN_RADIUS + apoapsis;
    a_ = (rp + ra) / 2;
    e_ = (ra - rp) / (ra + rp);
}

DemoSource::~DemoSource() { stop(); }

static double pymod(double a, double b) {
    double r = std::fmod(a, b);
    return r < 0 ? r + b : r;
}

ManeuverOrbit demo_maneuver(double a, double e, double mu, double anomaly, double prograde) {
    // A node fixed in inertial space (the demo orbit never changes): post-burn state at that true anomaly.
    double p = a * (1 - e * e), r = p / (1 + e * std::cos(anomaly)), k = std::sqrt(mu / p);
    double radial = k * e * std::sin(anomaly), tangent = k * (1 + e * std::cos(anomaly));
    Vec3 out{std::cos(anomaly), 0, std::sin(anomaly)}, along{-std::sin(anomaly), 0, std::cos(anomaly)};
    Vec3 velocity = out * radial + along * tangent;
    double speed = std::sqrt(dot(velocity, velocity));
    ManeuverOrbit m;
    m.position = out * r;
    m.velocity = velocity * ((speed + prograde) / speed);
    m.soi = KERBIN_SOI;
    return m;
}

Snapshot DemoSource::sample(double ut) const {
    double a = a_, e = e_, mu = KERBIN_MU;
    double n = std::sqrt(mu / (a * a * a));
    double m = pymod(n * ut, 2 * PI);
    KeplerState k = kepler_state(a, e, mu, m);
    double tangent = std::sqrt(std::max(0.0, k.speed * k.speed - k.radial_speed * k.radial_speed));
    Vec3 position{k.radius * std::cos(k.true_anomaly), 0, k.radius * std::sin(k.true_anomaly)};
    Vec3 velocity{k.radial_speed * std::cos(k.true_anomaly) - tangent * std::sin(k.true_anomaly), 0,
                  k.radial_speed * std::sin(k.true_anomaly) + tangent * std::cos(k.true_anomaly)};
    Snapshot s;
    s.state = State::Flight;
    s.vessel = "Demo Orbiter";
    s.situation = "orbiting";
    s.body = "Kerbin";
    s.body_radius = KERBIN_RADIUS;
    s.atmosphere_depth = KERBIN_ATMOSPHERE;
    s.ut = ut;
    s.altitude = k.radius - KERBIN_RADIUS;
    s.apoapsis = a * (1 + e) - KERBIN_RADIUS;
    s.periapsis = a * (1 - e) - KERBIN_RADIUS;
    s.time_to_apoapsis = pymod(PI - m, 2 * PI) / n;
    s.time_to_periapsis = pymod(2 * PI - m, 2 * PI) / n;
    s.inclination = 2.5;
    s.eccentricity = e;
    s.period = 2 * PI / n;
    s.semi_major_axis = a;
    s.true_anomaly = k.true_anomaly;
    s.orbital_speed = k.speed;
    s.surface_speed = std::max(k.speed - KERBIN_ROTATION_SPEED, 0.0);
    s.vertical_speed = k.radial_speed;
    Navigation nav;
    nav.rotation = attitude(14, 90, -25);
    nav.pitch = 14, nav.heading = 90, nav.roll = -25;
    nav.speed_mode = "orbit";
    nav.speed = k.speed;
    nav.prograde = unit({k.radial_speed, 0, k.speed});
    nav.normal = Vec3{0, -1, 0};
    nav.radial = Vec3{1, 0, 0};
    nav.target = unit({.1, .4, .9});
    nav.maneuver = unit({.12, .1, 1});
    nav.sas = true;
    nav.sas_mode = "prograde";
    nav.rcs = true;
    nav.throttle = .42;
    nav.g_force = .3;
    nav.node_dv = 320;
    nav.node_remaining = 114.4;
    nav.node_time = 579;
    nav.burn_seconds = 8;
    s.nav = nav;
    Systems sys;
    sys.current_stage = 2;
    sys.resources = {{"ElectricCharge", 148, 200}, {"LiquidFuel", 820, 1440}, {"Oxidizer", 1002, 1760},
                     {"MonoPropellant", 24, 30}};
    sys.stages = {{2, 7, 1430}, {1, 4, 820}, {0, 2, 0}};
    sys.stages[0].twr = 1.42, sys.stages[0].burn_time = 112, sys.stages[0].thrust = 215000;
    sys.stages[0].isp = 285, sys.stages[0].start_mass = 18400, sys.stages[0].end_mass = 11200;
    s.systems = sys;
    Cockpit panel;  // the demo vessel: a probe with solar panels, an antenna, lights and three parachutes, no gear
    auto set = [&](CockpitSwitch w, bool on, bool fitted) { panel.at(w) = SwitchState{on, fitted}; };
    set(CockpitSwitch::ReactionWheels, true, true);
    set(CockpitSwitch::Gear, false, false);
    set(CockpitSwitch::Lights, true, true);
    set(CockpitSwitch::Brakes, false, true);
    set(CockpitSwitch::SolarPanels, true, true);
    set(CockpitSwitch::Antennas, true, true);
    set(CockpitSwitch::Radiators, false, false);
    set(CockpitSwitch::CargoBays, false, false);
    set(CockpitSwitch::Intakes, false, false);
    for (int n = 0; n < 10; ++n) panel.groups[size_t(n)] = n < 2;
    panel.abort = false, panel.stage_lock = false;
    panel.chutes = 3, panel.chute_states = 1u << CHUTE_STOWED, panel.chute_safety = 2;  // unsafe at orbital speed
    panel.next_stage = {{"LV-909 \"Terrier\" Liquid Fuel Engine", 1}, {"TD-12 Decoupler", 1}};
    panel.next_known = true;
    panel.warp_rate = 1;
    s.cockpit = panel;
    s.mechjeb = demo_mechjeb_report();  // the shared fixture's values (--demo --flight-scene mechjeb)
    s.map = demo_map_report();  // the shared fixture's game (--flight-scene map), as if just received
    s.map_at = monotonic();
    s.contracts = demo_contracts_report(s.ut);  // the shared fixture, moved to this UT (--flight-scene contracts)
    s.docking = demo_docking(ut / std::max(1.0, speed_));  // a synthetic approach in real seconds (--flight-scene docking)
    s.scansat = std::make_shared<const ScansatReport>(demo_scansat_report());  // the shared fixture (--flight-scene scansat)
    s.orbit_state = OrbitState{position, velocity, mu, Axes{{1, 0, 0}, {0, 0, 1}}};
    s.maneuver_orbit = demo_maneuver(a, e, mu);
    // ORBIT's context: Kerbin's moons on circular orbits (Minmus tilted 6 degrees), the Sun off to one side.
    auto moon = [&](const char* name, double radius, double soi, double r, double tilt, double phase) {
        const double w = std::sqrt(mu / (r * r * r)), angle = phase + w * ut;
        const Vec3 out{std::cos(angle), std::sin(tilt) * std::sin(angle), std::cos(tilt) * std::sin(angle)};
        const Vec3 along{-std::sin(angle), std::sin(tilt) * std::cos(angle), std::cos(tilt) * std::cos(angle)};
        return SystemBody{name, radius, soi, out * r, along * (w * r)};
    };
    s.satellites = {moon("Mun", 200000, 2429559, 12000000, 0, 2.2), moon("Minmus", 60000, 2247428, 47000000, .105, 4.1)};
    s.sun_direction = unit(Vec3{1, 0, .4});
    s.vessel_type = "ship";
    s.received = monotonic();
    s.vessel_view = std::make_shared<const VesselView>(demo_vessel_view(ut));
    s.vessel_wire = demo_vessel_wire();  // the shared fixture, spinning (--flight-scene vessel)
    s.vessel_model = demo_vessel_model();  // its synthetic 3D model (null without tests/data: the wireframe)
    return s;
}

Snapshot demo_eva(double ut) {
    // Alan Kerman standing on Duna's equator (1.6 km up), turning slowly as he walks. A landed object's "orbit" is
    // the ballistic arc of its surface speed: apoapsis where it stands, periapsis deep inside the planet.
    constexpr double MU = 3.0136321e11, R = 320000, ROTATION = 30.69, ALTITUDE = 1630;
    const double r = R + ALTITUDE, v = ROTATION + 1.2, a = 1 / (2 / r - v * v / MU), e = r / a - 1;
    Snapshot s;
    s.state = State::Flight;
    s.vessel = "Alan Kerman";
    s.vessel_type = "eva";
    s.kerbal = Kerbal{"Pilot", 4};
    s.situation = "landed";
    s.body = "Duna";
    s.body_radius = R;
    s.atmosphere_depth = 50000;
    s.ut = ut;
    s.altitude = ALTITUDE;
    s.apoapsis = ALTITUDE;
    s.periapsis = a * (1 - e) - R;
    s.semi_major_axis = a;
    s.eccentricity = e;
    s.period = 2 * PI * std::sqrt(a * a * a / MU);
    s.time_to_apoapsis = 0;
    s.time_to_periapsis = s.period / 2;
    s.inclination = 0.4;
    s.true_anomaly = PI;
    s.orbital_speed = v;
    s.surface_speed = 1.2;
    s.vertical_speed = 0;
    const double heading = std::fmod(125 + 3 * ut, 360);
    Navigation nav;
    nav.eva = true;
    nav.pitch = 2, nav.heading = heading, nav.roll = 1;
    nav.rotation = attitude(nav.pitch, nav.heading, nav.roll);
    nav.speed_mode = "surface";
    nav.speed = s.surface_speed;
    nav.prograde = globe(0, heading);  // walking the way he looks
    nav.radial = Vec3{1, 0, 0};
    nav.normal = globe(0, heading - 90);
    nav.g_force = .3;
    s.nav = nav;
    Systems sys;
    sys.native_resources = true;
    sys.resources = {{"EVA Propellant", 3.2, 5.0}};
    s.systems = sys;
    s.orbit_state = OrbitState{{r, 0, 0}, {0, 0, v}, MU, Axes{{1, 0, 0}, {0, 0, 1}}};
    const double ike = 3200000, w = std::sqrt(MU / (ike * ike * ike)), angle = 1.9 + w * ut;
    s.satellites = {SystemBody{"Ike", 130000, 1049598.5, Vec3{std::cos(angle), 0, std::sin(angle)} * ike,
                               Vec3{-std::sin(angle), 0, std::cos(angle)} * (w * ike)}};
    s.sun_direction = unit(Vec3{-1, 0, .3});
    s.received = monotonic();
    return s;
}

Snapshot demo_descent(double ut) {
    // A lander falling towards the Mun's equator over rolling hills, the path as KSPHMIFlight.Descent reports it.
    const double R = 200000, mu = 6.5138398e10;
    Snapshot s = DemoSource().sample(0);  // the panels' demo contents
    const Vec3 p0{R + 14000, 0, 0}, v0{-40, 0, 430};
    const auto conic = OrbitState{p0, v0, mu, Axes{{1, 0, 0}, {0, 0, 1}}}.conic();
    const double nu0 = anomaly_of(*conic, p0);
    const double whole = seconds_between(*conic, mu, nu0, *inbound_anomaly(*conic, R)).value_or(60);
    const double e = conic->eccentricity, p = conic->p, k = std::sqrt(mu / p);
    auto state = [&](double t, Vec3& pos, Vec3& vel) {
        const double nu = anomaly_after(*conic, mu, nu0, t).value_or(nu0);
        pos = *conic->position(nu);
        vel = (conic->peri_direction * -std::sin(nu) + conic->transverse * (e + std::cos(nu))) * k;
        return nu;
    };
    auto angle = [](const Vec3& a, const Vec3& b) {
        return std::acos(std::max(-1.0, std::min(1.0, dot(a, b) / std::sqrt(dot(a, a) * dot(b, b)))));
    };
    auto ground = [&](const Vec3& pos) { return demo_terrain_height(2.1, 30 + angle(p0, pos) * 180 / PI); };
    const double now = std::fmod(std::max(0.0, ut), .8 * whole);
    Vec3 pos, vel;
    const double nu = state(now, pos, vel);
    const double r = std::sqrt(dot(pos, pos));
    double hit = now;  // the first time the path meets the hills
    for (Vec3 q, w; hit < now + whole; hit += .1) {
        state(hit, q, w);
        if (std::sqrt(dot(q, q)) - R <= ground(q)) break;
    }
    DescentReport report;
    report.in = hit - now;
    for (int i = 0; i <= 48; ++i) {
        Vec3 q, w;
        state(now + report.in * i / 48, q, w);
        const double lon = 30 + angle(p0, q) * 180 / PI;
        report.profile.push_back({report.in * i / 48, angle(pos, q) * R, std::sqrt(dot(q, q)) - R, ground(q), 2.1, lon});
    }
    Vec3 q, w;
    state(hit, q, w);
    report.lat = 2.1, report.lon = report.profile.back().lon, report.ground = ground(q);
    report.biome = "Midland Craters";
    report.speed = std::sqrt(dot(w, w));
    report.down = -dot(w, q) / std::sqrt(dot(q, q));
    report.radar = r - R - ground(pos);
    report.elevation = ground(pos);
    report.g = mu / ((R + report.ground) * (R + report.ground));
    report.mass = 4200, report.thrust = 60000;
    report.range = report.profile.back().range;
    {  // the ground's slope at the site, from the synthetic terrain 20 m around it
        const double d = 20.0 / R * 180 / PI;
        const double gx = (demo_terrain_height(report.lat, report.lon + d) - demo_terrain_height(report.lat, report.lon - d)) / 40;
        const double gy = (demo_terrain_height(report.lat + d, report.lon) - demo_terrain_height(report.lat - d, report.lon)) / 40;
        report.slope = std::atan(std::hypot(gx, gy)) * 180 / PI;
    }
    report.terrain = 0xdec0de01u;
    report.sites = {{"waypoint", 2.32, 41.6, "Site Alpha-7"}, {"waypoint", 1.7, 47.9, "Crater Survey"}};

    s.vessel = "Mun Lander";
    s.situation = "sub_orbital";
    s.vessel_type = "lander";
    s.body = "Mun";
    s.body_radius = R;
    s.atmosphere_depth = 0;
    s.ut = ut;
    s.altitude = r - R;
    s.orbital_speed = s.surface_speed = std::sqrt(dot(vel, vel));
    s.vertical_speed = dot(vel, pos) / r;
    s.eccentricity = e;
    s.semi_major_axis = p / (1 - e * e);
    s.periapsis = conic->periapsis() - R;
    s.apoapsis = s.semi_major_axis * (1 + e) - R;
    s.period = 2 * PI * std::sqrt(std::pow(s.semi_major_axis, 3) / mu);
    s.true_anomaly = nu;
    s.inclination = 0;
    s.time_to_periapsis = seconds_between(*conic, mu, nu, 0).value_or(0);
    s.time_to_apoapsis = seconds_between(*conic, mu, nu, PI).value_or(0);
    s.orbit_state = OrbitState{pos, vel, mu, Axes{{1, 0, 0}, {0, 0, 1}}};
    s.maneuver_orbit.reset();
    s.target_orbit.reset();
    s.approach.reset();
    s.encounters.clear();
    s.satellites.clear();
    if (s.nav) {
        s.nav->mass = report.mass, s.nav->thrust = report.thrust;
        s.nav->speed = s.surface_speed, s.nav->speed_mode = "surface";
        s.nav->node_dv.reset(), s.nav->node_remaining.reset(), s.nav->node_time.reset(), s.nav->burn_seconds.reset();
    }
    s.received = s.descent_at = monotonic();
    {  // the synthetic ground under the map, rebuilt only when the map's window moves (never game data)
        static std::mutex mutex;
        static std::optional<GeoWindow> held_window;
        static std::shared_ptr<const TerrainSet> held;
        const GeoWindow w = descent_window(report.profile, std::nullopt, std::nullopt, 1.8, R);
        std::lock_guard<std::mutex> lock(mutex);
        if (!held || !held_window || !(*held_window == w)) held = demo_terrain("Mun", w), held_window = w;
        s.terrain = held;
    }
    s.descent = std::make_shared<const DescentReport>(std::move(report));
    s.descent_known = true;
    return s;
}

Snapshot demo_tracking(double ut) {
    Snapshot s;
    s.state = State::NoVessel;
    s.scene = "tracking_station";
    s.received = monotonic();
    auto f = std::make_shared<Fleet>();
    f->ut = 11308490 + ut;
    f->funds = 2087800.79, f->science = 178.99, f->reputation = 450.15, f->contracts = 3;
    f->contract_titles = {"Explore the Mun", "Rescue Bill Kerman from orbit of Kerbin",
                          "Test RT-10 \"Hammer\" Solid Fuel Booster at the Launch Pad"};
    f->contract_list = {
        {f->contract_titles[0], std::nullopt, 48000, 14, 6, "Fly by the Mun"},
        {f->contract_titles[1], f->ut + 9 * 21600 + 3 * 3600, 52300, 9, std::nullopt, "Rendezvous with Bill Kerman"},
        {f->contract_titles[2], f->ut + 2 * 21600, 9100, 3, 2.5, "Activate through the staging sequence"}};
    // The stock planets (semi-major axes), spread round Kerbol; they creep along with `ut` like the real ones.
    const std::pair<const char*, double> planets[] = {{"Moho", 5263138304}, {"Eve", 9832684544}, {"Kerbin", 13599840256},
                                                      {"Duna", 20726155264}, {"Dres", 40839348203}, {"Jool", 68773560320},
                                                      {"Eeloo", 90118820000}};
    for (size_t i = 0; i < std::size(planets); ++i) {
        const double a = planets[i].second, n = std::sqrt(1.1723328e18 / (a * a * a));
        f->bodies.push_back(FleetBody{planets[i].first, "", a, 0.9 + 2.4 * double(i) + n * ut * 50000});
    }
    for (auto [moon, planet] : {std::pair{"Gilly", "Eve"}, {"Mun", "Kerbin"}, {"Minmus", "Kerbin"}, {"Ike", "Duna"},
                                {"Laythe", "Jool"}, {"Vall", "Jool"}, {"Tylo", "Jool"}, {"Bop", "Jool"}, {"Pol", "Jool"}})
        f->bodies.push_back(FleetBody{moon, planet, 0, 0});
    auto add = [&](const char* name, const char* type, const char* situation, const char* body, double ap, double pe,
                   int crew) {
        const double atmosphere = std::string(body) == "Kerbin" ? 70000 : std::string(body) == "Duna" ? 50000 : 0;
        f->vessels.push_back(FleetVessel{name, type, situation, body, ap, pe, atmosphere, crew});
    };
    add("Kerbin Beacon 1/6", "relay", "orbiting", "Kerbin", 28880399, 28796049, 0);
    add("Kerbin Beacon 2/6", "relay", "orbiting", "Kerbin", 28874108, 28861101, 0);
    add("Kerbin Beacon 3/6", "relay", "orbiting", "Kerbin", 28874107, 28857775, 0);
    add("Refuel orbital station", "station", "orbiting", "Kerbin", 450216, 450117, 3);
    add("Crew Vehicle 51", "ship", "orbiting", "Kerbin", 508685, 505719, 2);
    add("Station Debris", "debris", "sub_orbital", "Kerbin", 320029, -298109, 0);
    add("KSC Rover", "rover", "landed", "Kerbin", 70, -598000, 0);
    add("The Mun Aurora 1/6", "relay", "orbiting", "Mun", 2004452, 1998389, 0);
    add("The Mun Aurora 2/6", "relay", "orbiting", "Mun", 2004407, 2001899, 0);
    add("Mun Lander", "lander", "landed", "Mun", 3200, -190000, 1);
    add("Minmus Explorer", "probe", "orbiting", "Minmus", 19079, 17544, 0);
    add("Elios 1", "ship", "orbiting", "Duna", 246777, 244895, 4);
    add("Duna Base", "base", "landed", "Duna", 1200, -310000, 0);
    add("Solar Observer", "probe", "orbiting", "Kerbol", 15102000000, 13900000000, 0);
    s.fleet = f;
    return s;
}

Snapshot demo_facility(const std::string& scene, const std::string& editor_mode) {
    Snapshot s = demo_tracking(0);
    s.scene = scene;
    if (scene == "vab" || scene == "sph") {
        auto r = std::make_shared<ShipReport>();
        r->revision = 1;
        r->facility = scene;
        r->name = scene == "sph" ? "Aeris 3A" : "Kerbal X";
        r->situation = "kerbin_asl";
        r->mass = scene == "sph" ? 11.2 : 18.4, r->dry = scene == "sph" ? 7.9 : 6.1;
        r->cost = scene == "sph" ? 16200 : 23400, r->funds = 41200;
        r->parts = scene == "sph" ? 27 : 42, r->crew = 1, r->seats = 3, r->engines = scene == "sph" ? 1 : 5;
        r->has_editor = true;
        r->editor_mode = editor_mode;
        // The pre-launch checklist and limits (plugin 0.19.40.0+, docs/hmi.rst "Pre-launch checklist"): a warning
        // and a failure, as kspsim's "checked" sample, within the limits of an upgraded building and pad.
        r->has_checks = true;
        r->checks = {{"control", CheckLevel::Ok, ""},           {"crew", CheckLevel::Ok, ""},
                     {"power", CheckLevel::Warn, "no_generator"}, {"chute", CheckLevel::Ok, ""},
                     {"antenna", CheckLevel::Ok, ""},           {"staging", CheckLevel::Bad, "decoupler_facing"},
                     {"fuel", CheckLevel::Ok, ""}};
        r->has_limits = true;
        r->height = scene == "sph" ? 4.1 : 11.2, r->width = scene == "sph" ? 9.6 : 3.8;
        r->limits = {{"parts", double(*r->parts), 255}, {"mass", *r->mass, 140}, {"height", *r->height, 70},
                     {"width", *r->width, 43},
                     {"cost", *r->cost, 41200}};
        // What each stage fires (visual QA 2026-12-06 AP-14 / SP-21 / CL-18: the FIRES column was always empty in
        // the demo): the launch stage's engines and clamps, the upper stage's decoupler and engine, then the chute.
        StageReport st;
        st.stage = 1, st.delta_v = 1890, st.delta_v_vac = 2010, st.twr = 1.41, st.burn = 71;
        st.events = {{"engines", scene == "sph" ? 1 : 4}, {"clamps", scene == "sph" ? 0 : 2}};
        r->stages.push_back(st);
        st.stage = 0, st.delta_v = 1210, st.delta_v_vac = 1340, st.twr = .62, st.burn = 52;
        st.events = {{"decouplers", 1}, {"engines", 1}, {"chutes", 1}};
        r->stages.push_back(st);
        s.ship = r;
    }
    return s;
}

Snapshot demo_waiting(const std::string& kind) {
    Snapshot s;
    s.server = "192.168.1.20:50000";
    if (kind == "noflight") {
        s.state = State::NoVessel;
        s.game = "ksp1";
        s.detail = "No active vessel (main menu)";
        return s;
    }
    s.state = State::Connecting;
    s.link_lost = kind == "lost";  // what Source::publish sets after a linked sample (DemoSource::run sends one first)
    if (kind == "sim") {
        s.source_label = "SIMULATOR";
        s.server = "127.0.0.1:50010";
        s.detail = "kRPC 127.0.0.1:50010: connection refused";
    } else {
        s.detail = s.link_lost ? "kRPC 192.168.1.20:50000: connection reset by peer"
                               : "kRPC 192.168.1.20:50000: connection refused";
    }
    return s;
}

void demo_scansat(Snapshot& s, const ScansatWants& wants) {
    if (!s.scansat) s.scansat = std::make_shared<const ScansatReport>(demo_scansat_report());
    if (!wants.shown) return;
    // A few maps kept, so a scene that alternates between two requests (main map and zoom) never redraws them.
    static std::mutex mutex;
    static std::vector<std::shared_ptr<const ScansatMap>> kept;
    auto get = [&](const std::optional<ScansatMapRequest>& q) -> std::shared_ptr<const ScansatMap> {
        if (!q) return nullptr;
        const std::string text = q->text();
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& m : kept)
            if (m->request == text) return m;
        auto m = demo_scansat_map(*q);
        kept.push_back(m);
        if (kept.size() > 4) kept.erase(kept.begin());
        return m;
    };
    s.scansat_map = get(wants.map);
    s.scansat_zoom = get(wants.zoom);
    if (wants.site) s.scansat_site = demo_scansat_site(wants.site_lat, wants.site_lon);
}

void DemoSource::set_scansat(const ScansatWants& wants) {
    std::lock_guard<std::mutex> lock(demo_mutex_);
    demo_scansat_ = wants;
}

void DemoSource::command(const Command& c) {
    if (c.kind == Command::ScansatAction) {  // the plugin's answers with HmiScansatTarget on
        std::lock_guard<std::mutex> lock(demo_mutex_);
        ScansatReply r;
        r.command = c.key;
        r.reply = "invalid";
        double lat = 0, lon = 0;
        char extra = 0;
        if (c.key == scansat_clear_command()) {
            demo_target_.reset(), demo_target_cleared_ = true, r.reply = "ok";
        } else if (std::sscanf(c.key.c_str(), "target.set %lf %lf %c", &lat, &lon, &extra) == 2 && std::abs(lat) <= 90 &&
                   std::abs(lon) <= 360) {
            demo_target_ = std::make_pair(lat, lon), demo_target_cleared_ = false, r.reply = "ok";
        }
        r.seq = demo_scansat_reply_ ? demo_scansat_reply_->seq + 1 : 1;
        demo_scansat_reply_ = r;
        log::info(LOG, "demo scansat: " + command_name(c) + " -> " + r.reply);
        return;
    }
    if (c.kind != Command::GoFacility && !(c.kind == Command::ToggleSas || c.kind == Command::ToggleRcs)) {
        return Source::command(c);
    }
    std::lock_guard<std::mutex> lock(demo_mutex_);
    if (facility.empty()) return Source::command(c);
    if (c.kind != Command::GoFacility) {  // the VAB's page step (KSPHMI.Press), as EditorPages.Step
        if (facility != "vab") return;
        const int page = demo_editor_ == "actions" ? 1 : demo_editor_ == "crew" || demo_editor_ == "cargo" ? 2 : 0;
        const int next = (page + (c.kind == Command::ToggleSas ? 1 : 2)) % 3;
        demo_editor_ = next == 0 ? "construction" : next == 1 ? "actions" : "crew";
        return;
    }
    // The decision table of KSPSerialIO's HmiSceneCommand.Plan, enough for the demo.
    static const std::set<std::string> dialogs{"mission_control", "astronaut_complex", "research", "administration"};
    FacilityReply r;
    r.target = c.key;
    r.status = "ok";
    if (c.key == "launch") {  // the editor's Launch button: the demo answers, it cannot fly
        if (facility != "vab" && facility != "sph") r.status = "refused", r.reason = "not_in_editor";
        else if (!c.value) r.status = "refused", r.reason = "confirm_required";
    } else if (c.key == facility) {
        r.reason = "here";
    } else if (facility == "space_center") {
        if (c.key != "launchpad" && c.key != "runway") facility = c.key, demo_unsaved_ = true;
    } else if (c.key != "space_center") {
        r.status = "refused", r.reason = dialogs.count(facility) ? "facility_open" : "scene";
    } else if ((facility == "vab" || facility == "sph") && demo_unsaved_ && !c.value) {
        r.status = "unsaved";
    } else {
        facility = "space_center";
    }
    r.seq = demo_reply_ ? demo_reply_->seq + 1 : 1;
    demo_reply_ = r;
    log::info(LOG, "demo facility: " + command_name(c) + " -> " + r.status + (r.reason.empty() ? "" : " " + r.reason));
}

void DemoSource::run() {
    double start = monotonic();
    // LINK LOST needs a link that existed (Source::publish): one answered sample first, then the waiting ones.
    if (waiting == "lost") publish(demo_waiting("noflight"));
    ContractWatcher contracts;
    while (!stopping()) {
        {
            std::unique_lock<std::mutex> lock(demo_mutex_);
            if (!waiting.empty()) {
                lock.unlock();
                publish(demo_waiting(waiting));
                wait(period_s_);
                continue;
            }
            if (!facility.empty()) {
                Snapshot s = demo_facility(facility, demo_editor_);
                s.facility_reply = demo_reply_;
                lock.unlock();
                publish(std::move(s));
                wait(period_s_);
                continue;
            }
        }
        if (tracking) {
            publish(demo_tracking(monotonic() - start));
            wait(period_s_);
            continue;
        }
        if (descent) {
            publish(demo_descent(monotonic() - start));
            wait(period_s_);
            continue;
        }
        if (eva) {
            publish(demo_eva(monotonic() - start));
            wait(period_s_);
            continue;
        }
        const double elapsed = monotonic() - start;
        Snapshot s = sample(elapsed * speed_);
        // A popup a few seconds in: a requirement met, then the contract completed (contracts.hpp DEMO_*_AT).
        s.contracts = demo_contracts_report(s.ut, elapsed);
        s.map = demo_map_report();  // the shared fixture, moving on from its UT (--flight-scene map)
        s.map_at = start;
        contracts.feed(s.contracts);
        s.contract_events = contracts.recent();
        {  // SCANSAT: the target the scene set or cleared, then its maps and site
            ScansatWants wants;
            ScansatReport report = s.scansat ? *s.scansat : demo_scansat_report();
            {
                std::lock_guard<std::mutex> lock(demo_mutex_);
                wants = demo_scansat_;
                s.scansat_reply = demo_scansat_reply_;
                if (demo_target_ || demo_target_cleared_) {
                    auto& w = report.waypoints;
                    w.erase(std::remove_if(w.begin(), w.end(), [](const ScansatWaypoint& p) { return p.target; }), w.end());
                    if (demo_target_) w.insert(w.begin(), ScansatWaypoint{"HMI target", demo_target_->first, demo_target_->second, true});
                }
            }
            s.scansat = std::make_shared<const ScansatReport>(std::move(report));
            demo_scansat(s, wants);
        }
        publish(std::move(s));
        wait(period_s_);
    }
}

}  // namespace ksphmi
