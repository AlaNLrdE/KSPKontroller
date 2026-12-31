#include "mechjebinput.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "fmt.hpp"

namespace ksphmi {

namespace {

constexpr const char* DEG = "\xC2\xB0";

MjField number(const char* key, const char* label, const char* unit, double scale, double step, int decimals,
               double min, double max, bool integer = false) {
    return MjField{key, label, false, unit, scale, step, decimals, min, max, integer};
}
MjField flag(const char* key, const char* label) { return MjField{key, label, true}; }

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

const std::vector<MjField>& mj_fields() {
    static const std::vector<MjField> fields = {
        // TARGET ORBIT
        number("ascent.altitude", "ALTITUDE", "km", .001, 1, 1, 0, 99999),
        number("ascent.inclination", "INCLINATION", DEG, 1, 1, 1, -180, 180),
        number("ascent.path", "ASCENT PATH", "", 1, 1, 0, 0, 2, true),
        // ASCENT PATH: Classic (GravityTurn shares the turn start altitude and speed)
        flag("ascent.classic.auto", "AUTO PATH"),
        number("ascent.classic.turn_start_altitude", "TURN START ALT", "km", .001, .5, 2, 0, 9999),
        number("ascent.classic.turn_start_velocity", "TURN START SPEED", "m/s", 1, 5, 0, 0, 9999),
        number("ascent.classic.turn_end_altitude", "TURN END ALT", "km", .001, 1, 1, 0, 9999),
        number("ascent.classic.turn_end_angle", "FINAL PATH ANGLE", DEG, 1, 1, 1, 0, 90),
        number("ascent.classic.turn_shape_exponent", "TURN SHAPE", "%", 100, 5, 0, 0, 100),
        // ASCENT PATH: PVG
        number("ascent.pvg.desired_apoapsis", "TARGET APOAPSIS", "km", .001, 1, 1, 0, 99999),
        number("ascent.pvg.desired_attach_alt", "ATTACH ALTITUDE", "km", .001, 1, 1, 0, 99999),
        number("ascent.pvg.desired_fpa", "FLIGHT PATH ANGLE", DEG, 1, .1, 1, -90, 90),
        number("ascent.pvg.pitch_start_velocity", "PITCH START SPEED", "m/s", 1, 5, 0, 0, 9999),
        number("ascent.pvg.pitch_rate", "PITCH RATE", "\xC2\xB0/s", 1, .05, 2, 0, 9.99),
        // GUIDANCE
        flag("ascent.force_roll", "FORCE ROLL"),
        number("ascent.vertical_roll", "CLIMB ROLL", DEG, 1, 5, 0, -360, 360),
        number("ascent.turn_roll", "TURN ROLL", DEG, 1, 5, 0, -360, 360),
        flag("ascent.limit_aoa", "LIMIT AoA"),
        number("ascent.max_aoa", "MAX AoA", DEG, 1, 1, 1, 0, 90),
        flag("ascent.limit_qa", "LIMIT Q\xC2\xB7" "AoA"),
        number("ascent.max_qa", "MAX Q\xC2\xB7" "AoA", "Pa\xC2\xB7\xC2\xB0", 1, 100, 0, 0, 999999),
        flag("ascent.corrective_steering", "CORRECTIVE"),
        number("ascent.corrective_steering_gain", "STEERING GAIN", "", 1, .05, 2, 0, 9.99),
        // THRUST
        flag("thrust.limit_q", "LIMIT Q"),
        number("thrust.max_q", "MAX Q", "Pa", 1, 1000, 0, 0, 9999999),
        flag("thrust.limit_overheat", "PREVENT OVERHEATS"),
        flag("thrust.limit_acceleration", "LIMIT ACCEL"),
        number("thrust.max_acceleration", "MAX ACCELERATION", "m/s\xC2\xB2", 1, 1, 1, 0, 9999),
        flag("thrust.limit_throttle", "LIMIT THROTTLE"),
        number("thrust.max_throttle", "MAX THROTTLE", "%", 100, 5, 0, 0, 100),
        flag("thrust.limit_min_throttle", "MIN THROTTLE"),
        number("thrust.min_throttle", "MIN THROTTLE", "%", 100, 5, 0, 0, 100),
        flag("thrust.smooth_throttle", "SMOOTH THROTTLE"),
        // STAGING & FINISH
        flag("ascent.autostage", "AUTOSTAGE"),
        number("ascent.last_stage", "LAST STAGE", "", 1, 1, 0, 0, 99, true),
        flag("ascent.autodeploy_solar_panels", "DEPLOY SOLAR"),
        flag("ascent.autodeploy_antennas", "DEPLOY ANTENNAS"),
        flag("ascent.skip_circularization", "SKIP CIRCULARIZATION"),
        // NODE EXECUTOR
        flag("node.autowarp", "AUTOWARP"),
        flag("node.rcs_only", "RCS ONLY"),
        flag("node.kill_roll", "KILL ROLL"),
        number("node.lead_time", "LEAD TIME", "s", 1, 1, 0, 0, 999),
        number("node.count", "NODES", "", 1, 1, 0, 0, 99, true),
        number("node.next_in", "TIME TO NODE", "s", 1, 1, 0, -9999999, 99999999),
        number("node.next_dv", "NODE DELTA-V", "m/s", 1, 1, 1, 0, 99999),
        // MANEUVER PLANNER
        number("maneuver.operation", "OPERATION", "", 1, 1, 0, 0, 7, true),
        number("maneuver.time_ref", "WHEN", "", 1, 1, 0, 0, 13, true),
        number("maneuver.lead_time", "AFTER", "s", 1, 10, 0, 0, 9999999),
        number("maneuver.time_altitude", "AT ALTITUDE", "km", .001, 1, 1, 0, 99999),
        number("maneuver.apoapsis", "NEW APOAPSIS", "km", .001, 1, 1, -9999, 999999),
        number("maneuver.periapsis", "NEW PERIAPSIS", "km", .001, 1, 1, -9999, 999999),
        number("maneuver.inclination", "NEW INCLINATION", DEG, 1, 1, 1, -180, 180),
        // LANDING GUIDANCE
        number("landing.target_lat", "TARGET LATITUDE", DEG, 1, .1, 3, -90, 90),
        number("landing.target_lon", "TARGET LONGITUDE", DEG, 1, .1, 3, -180, 180),
        number("landing.touchdown_speed", "TOUCHDOWN SPEED", "m/s", 1, .5, 1, 0, 99.9),
        flag("landing.deploy_gears", "DEPLOY GEAR"),
        number("landing.limit_gears_stage", "GEAR STAGE", "", 1, 1, 0, 0, 99, true),
        flag("landing.deploy_chutes", "DEPLOY CHUTES"),
        number("landing.limit_chutes_stage", "CHUTE STAGE", "", 1, 1, 0, 0, 99, true),
        flag("landing.rcs_adjustment", "RCS ADJUSTMENT"),
        // RENDEZVOUS, DOCKING and their target
        number("rendezvous.desired_distance", "FINAL DISTANCE", "m", 1, 10, 0, 0, 99999),
        number("rendezvous.max_phasing_orbits", "MAX PHASING ORBITS", "", 1, 1, 0, 0, 99),
        number("rendezvous.max_closing_speed", "MAX CLOSING SPEED", "m/s", 1, 10, 0, 0, 9999),
        // Both rendezvous windows' Auto-warp is the node executor's flag (plugin: core.Node.Autowarp).
        flag("rendezvous.autowarp", "AUTO-WARP"),
        // The Rendezvous Planner: "Establish new orbit at N km" and its readouts (MechJeb's window's lines).
        number("rendezvous.phasing_altitude", "NEW ORBIT AT", "km", .001, 10, 0, 0, 99999),
        number("docking.speed_limit", "SPEED LIMIT", "m/s", 1, .1, 1, 0, 99.9),
        flag("docking.force_roll", "FORCE ROLL"),
        number("docking.roll", "DOCKING ROLL", DEG, 1, 5, 0, -360, 360),
        flag("docking.override_safe_distance", "SAFE DISTANCE"),
        number("docking.safe_distance", "SAFE DISTANCE", "m", 1, 1, 1, 0, 9999),
        flag("docking.override_target_size", "TARGET SIZE"),
        number("docking.target_size", "TARGET SIZE", "m", 1, 1, 1, 0, 9999),
        number("target.distance", "DISTANCE", "km", .001, 1, 1, 0, 9999999),
        number("target.speed", "RELATIVE SPEED", "m/s", 1, 1, 1, 0, 99999),
        // TRANSLATRON
        number("translatron.speed", "TARGET SPEED", "m/s", 1, 1, 1, -9999, 9999),
        number("translatron.active_speed", "ACTIVE SPEED", "m/s", 1, 1, 1, -9999, 9999),
        flag("translatron.kill_h", "KILL HORIZONTAL SPEED"),
        // SPACEPLANE
        number("spaceplane.runway", "RUNWAY", "", 1, 1, 0, 0, 99, true),
        number("spaceplane.glideslope", "GLIDESLOPE", DEG, 1, .5, 1, 0, 30),
        number("spaceplane.approach_speed", "APPROACH SPEED", "m/s", 1, 5, 0, 0, 999),
        number("spaceplane.touchdown_speed", "TOUCHDOWN SPEED", "m/s", 1, 5, 0, 0, 999),
        number("spaceplane.max_bank", "MAX BANK", DEG, 1, 5, 0, 0, 90),
        flag("spaceplane.brake_on_landing", "BRAKE ON TOUCHDOWN"),
        flag("airplane.heading_hold", "HEADING"),
        number("airplane.heading", "HEADING", DEG, 1, 1, 0, 0, 360),
        flag("airplane.altitude_hold", "ALTITUDE"),
        number("airplane.altitude", "ALTITUDE", "km", .001, .1, 2, 0, 999),
        flag("airplane.vspeed_hold", "VERT SPEED"),
        number("airplane.vspeed", "VERTICAL SPEED", "m/s", 1, 1, 1, -999, 999),
        flag("airplane.speed_hold", "SPEED"),
        number("airplane.speed", "SPEED", "m/s", 1, 5, 0, 0, 9999),
        flag("airplane.roll_hold", "ROLL"),
        number("airplane.roll", "ROLL", DEG, 1, 5, 0, -90, 90),
        // SMART A.S.S.
        number("smartass.target", "ATTITUDE", "", 1, 1, 0, 0, 22, true),
        flag("smartass.force_roll", "FORCE ROLL"),
        number("smartass.roll", "ROLL", DEG, 1, 5, 0, -180, 180),
        number("smartass.surface_heading", "HEADING", DEG, 1, 1, 1, 0, 360),
        number("smartass.surface_pitch", "PITCH", DEG, 1, 1, 1, -90, 90),
        number("smartass.surface_roll", "SURFACE ROLL", DEG, 1, 5, 1, -180, 180),
        flag("smartass.auto_disable", "AUTO DISABLE"),
    };
    return fields;
}

const MjField* mj_field(const std::string& key) {
    for (const MjField& f : mj_fields())
        if (key == f.key) return &f;
    return nullptr;
}

std::string mj_format(const MjField& f, double si) {
    std::string s = fmt::str("%.*f", f.decimals, si * f.scale);
    if (s.find_first_not_of("-0.") == std::string::npos && s[0] == '-') s.erase(0, 1);  // never "-0.0"
    return s;
}

std::string mj_pattern(const MjField& f) {
    const double top = std::max(std::fabs(f.min), std::fabs(f.max));
    int digits = 1;
    for (double v = 10; v <= top + 1e-9; v *= 10) ++digits;
    std::string p = (f.min < 0 ? "8" : "") + std::string(size_t(digits), '8');
    if (f.decimals > 0) p += "." + std::string(size_t(f.decimals), '8');
    return p;
}

std::optional<double> mj_si(const MjField& f, double display) {
    if (f.flag || !std::isfinite(display)) return std::nullopt;
    if (f.integer && display != std::round(display)) return std::nullopt;
    if (display < f.min - 1e-9 || display > f.max + 1e-9) return std::nullopt;
    return display / f.scale;
}

std::string mj_wire(double si) {
    std::string s = fmt::str("%.10g", si);
    return s == "-0" ? "0" : s;
}

double mj_step(const MjField& f, double si, int direction, bool coarse) {
    const double grid = std::pow(10.0, f.decimals);
    double d = si * f.scale + direction * f.step * (coarse ? 10 : 1);
    d = std::clamp(d, f.min, f.max);
    d = std::round(d * grid) / grid;
    return d / f.scale;
}

const MjModule MJ_MODULES[MJ_MODULE_COUNT] = {
    {"ASCENT GUIDANCE", "LAUNCH INTO A TARGET ORBIT", true, "AUTOPILOT ENGAGED"},
    {"MANEUVER PLANNER", "PLAN MANEUVER NODES", true, "NODES PLANNED"},
    {"NODE EXECUTOR", "EXECUTE THE NEXT NODE", true, "EXECUTING"},
    {"LANDING GUIDANCE", "LAND ON A TARGET", true, "AUTOPILOT ENGAGED"},
    {"RENDEZVOUS", "MEET A TARGET VESSEL", true, "AUTOPILOT ENGAGED"},
    {"DOCKING", "DOCKING AUTOPILOT", true, "AUTOPILOT ENGAGED"},
    {"TRANSLATRON", "HOLD A VERTICAL SPEED", true, "THROTTLE CONTROL"},
    {"SPACEPLANE", "AIRCRAFT AUTOPILOT", true, "AUTOPILOT ENGAGED"},
    {"SMART A.S.S.", "ATTITUDE HOLD", true, "ATTITUDE HOLD"},
};

std::optional<bool> mj_module_engaged(int i, const MechJebReport& r) {
    auto positive = [&](const char* key) -> std::optional<bool> {
        if (const auto v = r.number(key)) return *v > 0;
        return std::nullopt;
    };
    switch (i) {
        case 0: return r.flag("ascent.enabled");
        case 1: return positive("node.count");
        case 2: return r.flag("node.enabled");
        case 3: return r.flag("landing.enabled");
        case 4: return r.flag("rendezvous.enabled");
        case 5: return r.flag("docking.enabled");
        case 6: return positive("translatron.mode");
        case 7: {
            const auto a = r.flag("spaceplane.enabled"), b = r.flag("airplane.enabled");
            if (!a && !b) return std::nullopt;
            return a.value_or(false) || b.value_or(false);
        }
        case 8: return positive("smartass.target");
        default: return std::nullopt;
    }
}

std::vector<std::pair<std::string, std::string>> mj_module_lines(int i, const MechJebReport& r) {
    const std::string none = "--";
    auto num = [&](const char* key, const char* f, double scale = 1) {
        const auto v = r.number(key);
        return v ? fmt::str(f, *v * scale) : none;
    };
    auto txt = [&](const char* key) {
        const std::string t = upper(r.text(key).value_or(""));
        return t.empty() ? none : t;
    };
    auto onoff = [&](const char* key) {
        const auto v = r.flag(key);
        return !v ? none : *v ? std::string("ENGAGED") : std::string("OFF");
    };
    auto choice = [&](const std::vector<MjChoice>& c, const char* key) {
        const auto v = r.number(key);
        if (!v) return none;
        const std::string l = mj_choice_legend(c, int(*v));
        return l.empty() ? fmt::str("%.0f", *v) : l;
    };
    auto timer = [&](const char* key) {
        const auto v = r.number(key);
        return v ? fmt::duration(*v) : none;
    };
    switch (i) {
        case 0: {
            static const char* const paths[3] = {"CLASSIC", "GRAVITY TURN", "PVG"};
            const auto p = r.number("ascent.path");
            return {{"TARGET ORBIT", num("ascent.altitude", "%.1f km", .001)},
                    {"INCLINATION", num("ascent.inclination", "%.1f\xC2\xB0")},
                    {"PATH", p && *p >= 0 && *p <= 2 ? paths[int(*p)] : none},
                    {"STATUS", txt("ascent.status")}};
        }
        case 1:
            return {{"OPERATION", choice(mj_operations(), "maneuver.operation")},
                    {"WHEN", choice(mj_time_refs(), "maneuver.time_ref")},
                    {"NODES", num("node.count", "%.0f")},
                    {"NEXT NODE", r.has("node.next_in") ? timer("node.next_in") + "  " + num("node.next_dv", "%.1f m/s") : none}};
        case 2: {
            static const char* const states[4] = {"WARP / ALIGN", "LEAD", "BURN", "IDLE"};
            const auto st = r.number("node.state");
            return {{"EXECUTOR", onoff("node.enabled")},
                    {"STATE", st && *st >= 0 && *st <= 3 ? states[int(*st)] : none},
                    {"NEXT NODE IN", timer("node.next_in")},
                    {"DELTA-V / BURN", num("node.next_dv", "%.1f m/s") + "  " + txt("node.burn_time")}};
        }
        case 3:
            return {{"AUTOPILOT", onoff("landing.enabled")},
                    {"TARGET", r.flag("landing.target_set").value_or(false)
                                   ? num("landing.target_lat", "%.3f\xC2\xB0") + "  " + num("landing.target_lon", "%.3f\xC2\xB0")
                                   : std::string("NONE")},
                    {"TOUCHDOWN", num("landing.touchdown_speed", "%.1f m/s")},
                    {"STATUS", txt("landing.status")}};
        case 4:
        case 5: {
            const bool rdv = i == 4;
            std::vector<std::pair<std::string, std::string>> l = {
                {"AUTOPILOT", onoff(rdv ? "rendezvous.enabled" : "docking.enabled")},
                {"TARGET", r.has("target.name") ? txt("target.name") : std::string("NONE")},
                {"DISTANCE", r.has("target.distance") ? fmt::distance(*r.number("target.distance")) : none}};
            if (rdv) l.push_back({"REL SPEED", num("target.speed", "%.1f m/s")});
            else l.push_back({"SPEED LIMIT", num("docking.speed_limit", "%.1f m/s")});
            return l;
        }
        case 6: {
            static const char* const modes[5] = {"OFF", "KEEP ORBITAL", "KEEP SURFACE", "KEEP VERTICAL", "DIRECT"};
            const auto m = r.number("translatron.mode");
            return {{"MODE", m && *m >= 0 && *m <= 4 ? modes[int(*m)] : none},
                    {"TARGET SPEED", num("translatron.speed", "%.1f m/s")},
                    {"ACTIVE SPEED", num("translatron.active_speed", "%.1f m/s")},
                    {"KILL HORIZONTAL", r.flag("translatron.kill_h") ? (*r.flag("translatron.kill_h") ? "ON" : "OFF") : none}};
        }
        case 7: {
            std::string holds;
            for (const auto& [key, name] : std::vector<std::pair<const char*, const char*>>{
                     {"airplane.heading_hold", "HDG"}, {"airplane.altitude_hold", "ALT"}, {"airplane.vspeed_hold", "VS"},
                     {"airplane.speed_hold", "SPD"}, {"airplane.roll_hold", "ROLL"}})
                if (r.flag(key).value_or(false)) holds += (holds.empty() ? "" : " ") + std::string(name);
            return {{"AUTOLAND", onoff("spaceplane.enabled")},
                    {"RUNWAY", txt("spaceplane.runway_name")},
                    {"HOLDS", onoff("airplane.enabled") + (holds.empty() ? "" : "  " + holds)},
                    {"STATUS", txt("spaceplane.status")}};
        }
        case 8: {
            const auto t = r.number("smartass.target");
            return {{"ATTITUDE", t ? (*t == 0 ? std::string("OFF") : choice(mj_smartass_targets(), "smartass.target")) : none},
                    {"FORCE ROLL", r.flag("smartass.force_roll") ? (*r.flag("smartass.force_roll") ? num("smartass.roll", "%.0f\xC2\xB0") : "OFF") : none},
                    {"SURFACE HDG / PITCH", num("smartass.surface_heading", "%.0f\xC2\xB0") + " / " + num("smartass.surface_pitch", "%.0f\xC2\xB0")}};
        }
        default: return {};
    }
}

const char* mj_page_name(MjPage p) {
    static const char* const names[MJ_PAGE_COUNT] = {"menu",       "ascent",  "maneuver",    "node",       "landing",
                                                     "rendezvous", "docking", "translatron", "spaceplane", "smartass"};
    const int i = int(p);
    return i >= 0 && i < MJ_PAGE_COUNT ? names[i] : "menu";
}

std::optional<MjPage> mj_page_named(const std::string& name) {
    for (int i = 0; i < MJ_PAGE_COUNT; ++i)
        if (name == mj_page_name(MjPage(i))) return MjPage(i);
    return std::nullopt;
}

const std::vector<MjActionInfo>& mj_actions() {
    static const std::vector<MjActionInfo> actions = {
        // Ascent Guidance (MjAction order)
        {"ascent.engage", "ENGAGE AUTOPILOT", true, "ascent.enabled", 1},
        {"ascent.disengage", "DISENGAGE", false, "ascent.enabled", 0},
        {"ascent.launch_rendezvous", "LAUNCH TO RENDEZVOUS", true, "ascent.enabled", 1, false},
        {"ascent.launch_target_plane", "LAUNCH TO TARGET PLANE", true, "ascent.enabled", 1, false},
        {"ascent.abort_timed_launch", "ABORT TIMED LAUNCH", false, "", 0},
        // Node executor and planner
        {"node.execute_one", "EXECUTE NEXT NODE", true, "node.enabled", 1},
        {"node.execute_all", "EXECUTE ALL NODES", true, "node.enabled", 1},
        {"node.abort", "ABORT", false, "node.enabled", 0},
        {"maneuver.create", "CREATE NODE", false, "", 0},
        {"maneuver.replace", "REPLACE LAST NODE", false, "", 0},
        {"maneuver.remove_all", "REMOVE ALL NODES", false, "node.count", 0},
        // Landing
        {"landing.land_target", "LAND AT TARGET", true, "landing.enabled", 1},
        {"landing.land_somewhere", "LAND SOMEWHERE", true, "landing.enabled", 1},
        {"landing.stop", "STOP", false, "landing.enabled", 0},
        {"landing.target_ksc", "TARGET KSC", false, "landing.target_set", 1},
        // Rendezvous, docking
        {"rendezvous.engage", "ENGAGE AUTOPILOT", true, "rendezvous.enabled", 1},
        {"rendezvous.disengage", "DISENGAGE", false, "rendezvous.enabled", 0},
        {"docking.engage", "ENGAGE AUTOPILOT", true, "docking.enabled", 1},
        {"docking.disengage", "DISENGAGE", false, "docking.enabled", 0},
        // The Rendezvous Planner's buttons: each replaces every node with its own (no ARM, like CREATE NODE)
        {"rendezvous.align_planes", "ALIGN PLANES", false, "", 0},
        {"rendezvous.establish_orbit", "ESTABLISH NEW ORBIT AT", false, "", 0},
        {"rendezvous.hohmann", "INTERCEPT WITH HOHMANN TRANSFER", false, "", 0},
        {"rendezvous.match_velocities", "MATCH VELOCITIES AT CLOSEST APPROACH", false, "", 0},
        {"rendezvous.get_closer", "GET CLOSER", false, "", 0},
        {"rendezvous.remove_nodes", "REMOVE ALL NODES", false, "node.count", 0},
        // Translatron: a mode other than OFF takes the throttle
        {"translatron.off", "OFF", false, "translatron.mode", 0},
        {"translatron.keep_orbital", "KEEP ORBITAL", true, "translatron.mode", 1},
        {"translatron.keep_surface", "KEEP SURFACE", true, "translatron.mode", 2},
        {"translatron.keep_vertical", "KEEP VERTICAL", true, "translatron.mode", 3},
        {"translatron.direct", "DIRECT", true, "translatron.mode", 4},
        {"translatron.exec", "EXEC", false, "", 0},
        {"translatron.panic", "PANIC", true, "", 0},
        // Spaceplane
        {"spaceplane.autoland", "AUTOLAND", true, "spaceplane.enabled", 1},
        {"spaceplane.off", "AUTOLAND OFF", false, "spaceplane.enabled", 0},
        {"airplane.engage", "ENGAGE HOLDS", true, "airplane.enabled", 1},
        {"airplane.disengage", "DISENGAGE HOLDS", false, "airplane.enabled", 0},
        // The touch screen's red DISENGAGE: every autopilot the HMI can engage
        {"all.disengage", "DISENGAGE", false, "", 0},
    };
    return actions;
}

int mj_action_index(const std::string& name) {
    const auto& a = mj_actions();
    for (size_t i = 0; i < a.size(); ++i)
        if (name == a[i].name) return int(i);
    return -1;
}

const std::vector<MjChoice>& mj_operations() {
    static const std::vector<MjChoice> c = {
        {0, "CIRCULARIZE"},      {1, "NEW APOAPSIS"},     {2, "NEW PERIAPSIS"},      {3, "NEW AP + PE"},
        {4, "NEW INCLINATION"},  {5, "MATCH PLANES"},     {6, "TRANSFER TO TARGET"}, {7, "MATCH VELOCITY"},
    };
    return c;
}

const std::vector<MjChoice>& mj_time_refs() {
    static const std::vector<MjChoice> c = {
        {2, "AT APOAPSIS"},     {3, "AT PERIAPSIS"},    {1, "AFTER A TIME"},    {4, "AT AN ALTITUDE"},
        {5, "EQ ASC NODE"},     {6, "EQ DESC NODE"},    {11, "EQ NEAREST AN/DN"}, {10, "EQ HIGHEST AN/DN"},
        {7, "REL ASC NODE"},    {8, "REL DESC NODE"},   {13, "REL NEAREST AN/DN"}, {12, "REL HIGHEST AN/DN"},
        {9, "CLOSEST APPROACH"}, {0, "COMPUTED"},
    };
    return c;
}

const std::vector<MjChoice>& mj_smartass_targets() {
    static const std::vector<MjChoice> c = {
        {0, "OFF"},          {1, "KILL ROT"},      {2, "NODE"},          {4, "PROGRADE"},
        {5, "RETROGRADE"},   {6, "NORMAL +"},      {7, "NORMAL -"},      {8, "RADIAL +"},
        {9, "RADIAL -"},     {3, "SURFACE"},       {18, "SRF PROGRADE"}, {19, "SRF RETROGRADE"},
        {20, "HORIZONTAL +"}, {21, "HORIZONTAL -"}, {22, "UP"},           {12, "TARGET +"},
        {13, "TARGET -"},    {10, "REL VEL +"},    {11, "REL VEL -"},    {14, "PARALLEL +"},
        {15, "PARALLEL -"},
    };
    return c;
}

const char* mj_choice_legend(const std::vector<MjChoice>& choices, int value) {
    for (const MjChoice& c : choices)
        if (c.value == value) return c.legend;
    return "";
}

const char* const MJ_PATHS[3] = {"CLASSIC", "GRAVITY TURN", "PVG"};

const char* mj_action_name(MjAction a) { return mj_actions()[size_t(a)].name; }
const char* mj_action_legend(MjAction a) { return mj_actions()[size_t(a)].legend; }
bool mj_action_needs_arm(MjAction a) { return mj_actions()[size_t(a)].arm; }

const char* mj_pad_legend(int key) {
    static const char* const digits[10] = {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"};
    if (key >= 0 && key < 10) return digits[key];
    switch (key) {
        case PAD_POINT: return ".";
        case PAD_MINUS: return "-";
        case PAD_DELETE: return "DEL";
        case PAD_CANCEL: return "CANCEL";
        case PAD_SET: return "SET";
        default: return "?";
    }
}

std::string MjControl::id() const {
    switch (kind) {
        case Minus:
        case Plus:
        case Value:
        case Flag: return key;
        case Path: return "path:" + std::to_string(index);
        case Choice: return "choice:" + key + ":" + std::to_string(index);
        case Action: return "action:" + std::to_string(index);
        case Arm: return "arm";
        case Module: return "module:" + std::to_string(index);
        case Tab: return "tab:" + std::to_string(index);
        case Back: return "back";
        case Pad: return "pad:" + std::to_string(index);
        case Sheet: return "sheet";
    }
    return "?";
}

std::string mechjeb_status(MjPage page, const MechJebReport& r) {
    const std::string dot = "  \xC2\xB7  ";
    auto on_off = [&](const char* key, const char* status_key) {
        const std::optional<bool> on = r.flag(key);
        std::string text = upper(r.text(status_key).value_or(""));
        std::string head = !on ? "--" : *on ? "ENGAGED" : "OFF";
        return text.empty() ? head : head + dot + text;
    };
    switch (page) {
        case MjPage::Maneuver: {
            const std::string error = upper(r.text("maneuver.error").value_or(""));
            if (!error.empty()) return error;
            const std::optional<double> n = r.number("node.count");
            if (!n) return "--";
            return *n == 0 ? "NO NODES" : fmt::str("%.0f NODE%s PLANNED", *n, *n == 1 ? "" : "S");
        }
        case MjPage::Node: {
            static const char* const states[4] = {"WARPING AND ALIGNING", "LEAD", "BURNING", "IDLE"};
            const std::optional<bool> on = r.flag("node.enabled");
            const std::optional<double> st = r.number("node.state");
            std::string text = !on ? "--" : *on ? "EXECUTING" : "OFF";
            if (st && *st >= 0 && *st <= 3 && on.value_or(false)) text += dot + states[int(*st)];
            return text;
        }
        case MjPage::Landing: {
            std::string text = on_off("landing.enabled", "landing.status");
            if (const auto t = r.flag("landing.target_set")) text += dot + (*t ? "TARGET SET" : "NO TARGET");
            return text;
        }
        case MjPage::Rendezvous:
        case MjPage::Docking: {
            const bool rdv = page == MjPage::Rendezvous;
            std::string text = on_off(rdv ? "rendezvous.enabled" : "docking.enabled", rdv ? "rendezvous.status" : "docking.status");
            if (!r.has("target.name")) text += dot + "NO TARGET";
            return text;
        }
        case MjPage::Translatron: {
            static const char* const modes[5] = {"OFF", "KEEP ORBITAL SPEED", "KEEP SURFACE SPEED", "KEEP VERTICAL SPEED",
                                                 "DIRECT THROTTLE"};
            const std::optional<double> m = r.number("translatron.mode");
            std::string text = m && *m >= 0 && *m <= 4 ? modes[int(*m)] : "--";
            if (m && *m > 0)
                if (const auto v = r.number("translatron.active_speed")) text += dot + fmt::str("%.1f m/s", *v);
            return text;
        }
        case MjPage::Spaceplane: {
            std::string text = "AUTOLAND " + on_off("spaceplane.enabled", "spaceplane.status");
            if (const auto a = r.flag("airplane.enabled")) text += dot + (*a ? "HOLDS ENGAGED" : "HOLDS OFF");
            return text;
        }
        case MjPage::SmartAss: {
            const std::optional<double> t = r.number("smartass.target");
            if (!t) return "--";
            const std::string name = mj_choice_legend(mj_smartass_targets(), int(*t));
            return *t == 0 ? "OFF" : "HOLDING " + (name.empty() ? fmt::str("MODE %.0f", *t) : name);
        }
        default: return "";
    }
}

std::string mj_rendezvous_message(const MechJebReport& r) {
    // MechJeb's own lines (MechJebModuleRendezvousGuidance: #MechJeb_RZplan_label1 / label2)
    if (!r.has("target.name")) return "SELECT A TARGET TO RENDEZVOUS WITH.";
    if (!r.flag("rendezvous.same_soi").value_or(true)) return "RENDEZVOUS TARGET MUST BE IN THE SAME SPHERE OF INFLUENCE.";
    return upper(r.text("rendezvous.planner_error").value_or(""));
}

bool mj_any_engaged(const MechJebReport& r) {
    for (int i = 0; i < MJ_MODULE_COUNT; ++i)
        if (i != 1 && mj_module_engaged(i, r).value_or(false)) return true;
    return false;
}

std::optional<std::string> mj_module_unavailable(int i, const MechJebReport& r, const Snapshot& s) {
    switch (i) {
        case 2:  // NODE EXECUTOR: nothing to execute
            if (r.number("node.count").value_or(1) == 0 && !r.flag("node.enabled").value_or(false)) return "NO NODE PLANNED";
            break;
        case 3:  // LANDING: only from flight (not on the ground)
            if (s.state == State::Flight && s.on_ground() && !r.flag("landing.enabled").value_or(false)) return "ON THE GROUND";
            break;
        case 4:
        case 5:
            if (!r.has("target.name") && !r.flag(i == 4 ? "rendezvous.enabled" : "docking.enabled").value_or(false))
                return "NEEDS A TARGET";
            break;
        default: break;
    }
    return std::nullopt;
}

// ============================================================================================ keypad
void Keypad::open(const MjField& f, const std::optional<double>& si) {
    key_ = f.key;
    text_ = si ? mj_format(f, *si) : "";
    error_.clear();
    open_ = true;
    fresh_ = true;
}

void Keypad::type(char c) {
    if (!open_) return;
    error_.clear();
    if (c == '-') {  // the sign toggles, whatever was typed so far
        if (!text_.empty() && text_[0] == '-') text_.erase(0, 1);
        else if (text_.size() < MAX_CHARS) text_.insert(0, 1, '-');
        fresh_ = false;
        return;
    }
    if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '.')) return;
    if (fresh_) {  // the first digit replaces the shown value
        text_.clear();
        fresh_ = false;
    }
    if (c == '.' && text_.find('.') != std::string::npos) return;
    if (text_.size() >= MAX_CHARS) return;
    if (c == '.' && (text_.empty() || text_ == "-")) text_ += '0';
    text_ += c;
}

void Keypad::backspace() {
    if (!open_) return;
    error_.clear();
    if (fresh_) text_.clear();
    else if (!text_.empty()) text_.pop_back();
    fresh_ = false;
}

std::optional<double> Keypad::accept() {
    const MjField* f = mj_field(key_);
    if (!open_ || !f) return std::nullopt;
    if (text_.empty() || text_ == "-") return error_ = "TYPE A VALUE", std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(text_.c_str(), &end);
    if (end == text_.c_str() || *end != '\0' || !std::isfinite(v)) return error_ = "NOT A NUMBER", std::nullopt;
    if (f->integer && v != std::round(v)) return error_ = "WHOLE NUMBERS ONLY", std::nullopt;
    const std::optional<double> si = mj_si(*f, v);
    if (!si) {
        const MjField range = *f;
        return error_ = fmt::str("RANGE %s TO %s", mj_format(range, range.min / range.scale).c_str(),
                                 mj_format(range, range.max / range.scale).c_str()),
               std::nullopt;
    }
    return si;
}

// ============================================================================================ input
void MechJebInput::send_set(const std::string& id, const MjField& f, double si, double now, MechJebPress& out) {
    Command cmd{Command::MechJebSet};
    cmd.key = f.key;
    cmd.text = mj_wire(si);
    out.commands.push_back(cmd);
    pending_[id] = Pending{now, f.key, f.key, si};
    rejected_.erase(id);
}

void MechJebInput::send_action(int a, double now, MechJebPress& out) {
    const MjActionInfo& info = mj_actions()[size_t(a)];
    Command cmd{Command::MechJebAction};
    cmd.key = info.name;
    out.commands.push_back(cmd);
    const std::string id = MjControl{MjControl::Action, a}.id();
    // "" = nothing in the report says it happened (ABORT TIMED LAUNCH, CREATE NODE...): a "sent" flash only
    pending_[id] = Pending{now, cmd.key, info.confirm, info.expect};
    rejected_.erase(id);
}

void MechJebInput::reject(const std::string& id, const std::string& why, double now) {
    rejected_[id] = now + REJECT_FLASH;
    if (!why.empty()) notice_ = why, notice_until_ = now + NOTICE_TIME;
}

MechJebPress MechJebInput::press(const MjControl& c, const Snapshot& s, double now, bool coarse) {
    MechJebPress r;
    const MechJebReport* mj = s.mechjeb && s.mechjeb->ok() ? s.mechjeb.get() : nullptr;
    switch (c.kind) {
        case MjControl::Tab: r.scene = static_cast<FlightScene>(c.index); return r;
        case MjControl::Back:  // the touch screen's "MODULES": the module list (landscape has no Back)
            keypad_.close(), armed_until_ = -1;
            home_ = true;
            return r;
        case MjControl::Module:
            if (c.index >= 0 && c.index < MJ_MODULE_COUNT && MJ_MODULES[c.index].live) {
                if (page_ != MjPage(c.index + 1)) keypad_.close(), armed_until_ = -1;  // ARM belongs to one module
                page_ = MjPage(c.index + 1), sheet_ = 0;
                home_ = false, opened_ = true;
            } else {
                reject(c.id(), "", now);
            }
            return r;
        case MjControl::Sheet:
            if (!keypad_.is_open()) ++sheet_;
            return r;
        case MjControl::Pad: {
            if (!keypad_.is_open()) return r;
            if (c.index >= 0 && c.index < 10) keypad_.type(char('0' + c.index));
            else if (c.index == PAD_POINT) keypad_.type('.');
            else if (c.index == PAD_MINUS) keypad_.type('-');
            else if (c.index == PAD_DELETE) keypad_.backspace();
            else if (c.index == PAD_CANCEL) keypad_.close();
            else if (c.index == PAD_SET) {
                const MjField* f = mj_field(keypad_.key());
                if (const std::optional<double> si = keypad_.accept(); si && f) {
                    keypad_.close();
                    send_set(f->key, *f, *si, now, r);
                }
            }
            return r;
        }
        default: break;
    }
    if (keypad_.is_open() || page_ == MjPage::Menu) return r;  // the keypad is modal
    if (!mj) return r;  // no MechJeb data: the controls are veiled and do nothing
    const MjField* f = mj_field(c.key);
    switch (c.kind) {
        case MjControl::Minus:
        case MjControl::Plus: {
            const std::optional<double> v = mj->number(c.key);
            if (!f || f->flag || !v) return reject(c.id(), "", now), r;  // unknown: nothing to step from
            send_set(c.id(), *f, mj_step(*f, *v, c.kind == MjControl::Plus ? 1 : -1, coarse), now, r);
            break;
        }
        case MjControl::Value:
            if (!f || f->flag || !mj->has(c.key)) return reject(c.id(), "", now), r;
            keypad_.open(*f, mj->number(c.key));
            break;
        case MjControl::Flag: {
            const std::optional<bool> on = mj->flag(c.key);
            if (!f || !f->flag || !on) return reject(c.id(), "", now), r;
            send_set(c.id(), *f, *on ? 0 : 1, now, r);
            break;
        }
        case MjControl::Path:
            if (c.index < 0 || c.index > 2 || !mj->has("ascent.path")) return reject(c.id(), "", now), r;
            send_set(c.id(), *mj_field("ascent.path"), c.index, now, r);
            break;
        case MjControl::Choice:
            if (!f || f->flag || !mj->has(c.key) || !mj_si(*f, c.index)) return reject(c.id(), "", now), r;
            send_set(c.id(), *f, *mj_si(*f, c.index), now, r);
            break;
        case MjControl::Arm:
            armed_until_ = armed(now) ? -1 : now + ARM_WINDOW;
            rejected_.erase("arm");
            break;
        case MjControl::Action: {
            if (c.index < 0 || c.index >= int(mj_actions().size())) return r;
            // DISENGAGE (all autopilots) only while one is engaged: it is drawn only then
            if (std::string(mj_actions()[size_t(c.index)].name) == "all.disengage" && !mj_any_engaged(*mj)) return r;
            if (mj_actions()[size_t(c.index)].arm) {
                if (!armed(now)) return rejected_["arm"] = now + REJECT_FLASH, r;  // the ARM lamp flashes: arm first
                armed_until_ = -1;  // one engage per arming
            }
            send_action(c.index, now, r);
            break;
        }
        default: break;
    }
    return r;
}

bool MechJebInput::key(const KeyEvent& e, const Snapshot& s, double now, MechJebPress& out) {
    if (!keypad_.is_open() || e.ctrl || e.alt) return false;
    switch (e.key) {
        case Key::Digit:
            if (e.digit < 0 || e.digit > 9) return false;
            out = press(MjControl{MjControl::Pad, e.digit}, s, now);
            return true;
        case Key::Period: out = press(MjControl{MjControl::Pad, PAD_POINT}, s, now); return true;
        case Key::Minus: out = press(MjControl{MjControl::Pad, PAD_MINUS}, s, now); return true;
        case Key::Backspace: out = press(MjControl{MjControl::Pad, PAD_DELETE}, s, now); return true;
        case Key::Enter: out = press(MjControl{MjControl::Pad, PAD_SET}, s, now); return true;
        case Key::Escape: out = press(MjControl{MjControl::Pad, PAD_CANCEL}, s, now); return true;
        default: return false;
    }
}

void MechJebInput::update(const Snapshot& s, double now) {
    // The plugin's reply to the last MechJebSet / MechJebAction: a refusal ends that change at once.
    if (s.mechjeb_reply && s.mechjeb_reply->seq != reply_seen_) {
        reply_seen_ = s.mechjeb_reply->seq;
        const MechJebReply& reply = *s.mechjeb_reply;
        if (reply.reply != "ok") {
            for (auto it = pending_.begin(); it != pending_.end();) {
                if (it->second.target == reply.target) {
                    rejected_[it->first] = now + REJECT_FLASH;
                    it = pending_.erase(it);
                } else {
                    ++it;
                }
            }
            std::string name = reply.target;
            if (const MjField* f = mj_field(reply.target)) name = f->label;
            if (const int a = mj_action_index(reply.target); a >= 0) name = mj_actions()[size_t(a)].legend;
            notice_ = name + ": " + upper(reply.reply);
            notice_until_ = now + NOTICE_TIME;
        }
    }
    const MechJebReport* mj = s.mechjeb && s.mechjeb->ok() ? s.mechjeb.get() : nullptr;
    for (auto it = pending_.begin(); it != pending_.end();) {
        const Pending& p = it->second;
        bool done = false;
        if (p.key.empty()) {
            done = now - p.since >= SENT_FLASH;
        } else {
            if (mj)
                if (const std::optional<double> v = mj->number(p.key))
                    done = std::fabs(*v - p.expect) <= std::max(1e-9, std::fabs(p.expect) * 1e-6);
            if (!done && now - p.since > CONFIRM_TIMEOUT) {
                rejected_[it->first] = now + REJECT_FLASH;
                done = true;
            }
        }
        it = done ? pending_.erase(it) : std::next(it);
    }
    for (auto it = rejected_.begin(); it != rejected_.end();) it = now >= it->second ? rejected_.erase(it) : std::next(it);
    if (armed_until_ >= 0 && now >= armed_until_) armed_until_ = -1;
}

void MechJebInput::reset() {
    if (opened_) home_ = false;  // back in the scene: the last module, not the list
    keypad_.close();
    armed_until_ = -1;
    pending_.clear();
    rejected_.clear();
    notice_.clear();
    notice_until_ = -1;
}

MechJebInput::Feedback MechJebInput::feedback(const std::string& id, double now) const {
    auto r = rejected_.find(id);
    if (r != rejected_.end() && now < r->second) return Feedback::Rejected;
    auto p = pending_.find(id);
    if (p != pending_.end() && (!p->second.key.empty() || now - p->second.since < SENT_FLASH)) return Feedback::Sent;
    return Feedback::None;
}

bool MechJebInput::busy(double now) const {
    return armed(now) || !pending_.empty() || !rejected_.empty() || now < notice_until_;
}

}  // namespace ksphmi
