// ksptui commands and interactive state (tui_control.hpp).
#include "tui_control.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <set>

#include "fmt.hpp"
#include "log.hpp"
#include "tui_cells.hpp"
#include "tui_scenes.hpp"

namespace ksphmi::tui {

namespace {
constexpr const char* LOG = "ksptui";

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::optional<double> number(const std::string& s) {
    if (s.empty()) return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(v)) return std::nullopt;
    return v;
}

/// SAS mode words to SAS_MODES_HMI indices.
std::optional<int> sas_mode(const std::string& w) {
    static const std::pair<const char*, int> names[] = {
        {"stability", 0}, {"stab", 0},      {"hold", 0},       {"prograde", 1},    {"pro", 1},
        {"retrograde", 2}, {"retro", 2},    {"normal", 3},     {"norm", 3},        {"antinormal", 4},
        {"anti-normal", 4}, {"anti_normal", 4}, {"radial", 5}, {"radialout", 5},   {"antiradial", 6},
        {"radialin", 6},  {"anti-radial", 6}, {"anti_radial", 6}, {"target", 7},   {"tgt", 7},
        {"antitarget", 8}, {"anti-target", 8}, {"anti_target", 8}, {"maneuver", 9}, {"node", 9}};
    for (const auto& [n, i] : names)
        if (w == n) return i;
    return std::nullopt;
}

/// Switch words to cockpit controls.
std::optional<Ctl> switch_word(const std::string& w) {
    static const std::pair<const char*, Ctl> names[] = {
        {"rcs", Ctl::Rcs},         {"gear", Ctl::Gear},           {"lights", Ctl::Lights},
        {"panels", Ctl::Solar},    {"solar", Ctl::Solar},         {"antennas", Ctl::Antennas},
        {"radiators", Ctl::Radiators}, {"bays", Ctl::CargoBays},  {"cargo", Ctl::CargoBays},
        {"wheels", Ctl::Wheels},   {"intakes", Ctl::Intakes}};
    for (const auto& [n, c] : names)
        if (w == n) return c;
    return std::nullopt;
}

const char* const VERBS[] = {"abort", "ag",    "antennas", "bays",    "body",     "brakes",  "camera", "chutes", "clear",
                             "contract", "focus", "follow", "gear",   "help",     "intakes", "lights", "mj",
                             "panels", "radiators", "rcs",  "sas",    "scene",    "stage",   "throttle", "view",
                             "warp",  "wheels", "zoom"};

const std::vector<std::pair<std::string, std::vector<std::string>>>& first_args() {
    static const std::vector<std::pair<std::string, std::vector<std::string>>> a = {
        {"sas", {"on", "off", "stability", "prograde", "retrograde", "normal", "antinormal", "radial", "antiradial",
                 "target", "antitarget", "maneuver"}},
        {"rcs", {"on", "off"}},           {"gear", {"on", "off"}},     {"lights", {"on", "off"}},
        {"brakes", {"on", "off"}},        {"panels", {"on", "off"}},   {"antennas", {"on", "off"}},
        {"radiators", {"on", "off"}},     {"bays", {"on", "off"}},     {"wheels", {"on", "off"}},
        {"intakes", {"on", "off"}},       {"throttle", {"full", "cut", "0", "50", "100"}},
        {"warp", {"0", "1", "2", "3", "4", "5", "6", "7", "up", "down", "stop"}},
        {"ag", {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}},
        {"view", {"inertial", "side", "system"}}, {"zoom", {"in", "out", "reset"}},
        {"focus", {"vessel", "body", "target"}},
        {"scene", {"glance", "instruments", "orbit", "map", "cockpit", "mechjeb", "docking", "contracts", "cameras",
                   "vessel"}},
        {"mj", {"page", "arm", "flag", "step", "edit", "set", "choice", "path", "do"}},
        {"camera", {"next", "prev"}},
    };
    return a;
}
}  // namespace

// ================================================================================================= guard
void Guard::hold_start(double now) {
    if (since_ < 0) since_ = now;
}

void Guard::hold_end() { since_ = -1; }

bool Guard::tick(double now) {
    if (since_ < 0 || now - since_ < HOLD) return false;
    arm(now);
    return true;
}

std::optional<double> Guard::holding(double now) const {
    if (since_ < 0) return std::nullopt;
    return std::min(1.0, (now - since_) / HOLD);
}

bool Guard::consume(double now) {
    if (!armed(now)) return false;
    disarm();
    return true;
}

// ================================================================================================= gate
std::string gate_refusal(const Snapshot* s, bool shortcuts, double now) {
    if (!shortcuts) return "commands are off ([tui] commands = false)";
    if (!s || s->state == State::Connecting) return "no game link";
    if (s->state != State::Flight) return "not in flight";
    if (stale(*s, now)) return "no fresh telemetry (older than 3 s)";
    if (s->eva()) return "a kerbal on EVA has no SAS, staging or throttle";
    return "";
}

// ================================================================================================= command line
ParsedCommand parse_command(const std::string& line) {
    ParsedCommand p;
    std::string cur;
    std::vector<std::string> words;
    for (char c : line) {
        if (c == ' ' || c == '\t') {
            if (!cur.empty()) words.push_back(cur), cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) words.push_back(cur);
    if (words.empty()) return p;
    p.raw_verb = words.front();
    p.verb = lower(words.front());
    if (!p.verb.empty() && p.verb[0] == ':') p.verb.erase(0, 1), p.raw_verb.erase(0, 1);
    for (size_t i = 1; i < words.size(); ++i) p.args.push_back(i == 1 && p.verb != "mj" ? lower(words[i]) : words[i]);
    if (p.verb == "mj")
        for (size_t i = 0; i < p.args.size() && i < 1; ++i) p.args[i] = lower(p.args[i]);
    return p;
}

std::vector<std::string> complete_command(const std::string& line) {
    std::set<std::string> out;
    const size_t sp = line.find(' ');
    if (sp == std::string::npos) {
        const std::string w = lower(line);
        for (const char* v : VERBS)
            if (std::string(v).compare(0, w.size(), w) == 0) out.insert(v);
    } else {
        const std::string verb = lower(line.substr(0, sp));
        std::string rest = line.substr(sp + 1);
        while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
        if (rest.find(' ') == std::string::npos)
            for (const auto& [v, args] : first_args())
                if (v == verb)
                    for (const std::string& a : args)
                        if (a.compare(0, rest.size(), lower(rest)) == 0) out.insert(verb + " " + a);
    }
    return {out.begin(), out.end()};
}

const std::vector<std::string>& command_help() {
    static const std::vector<std::string> h = {
        "sas [on|off|MODE]   modes: stability prograde retrograde normal antinormal radial antiradial target antitarget maneuver",
        "rcs gear lights brakes panels antennas radiators bays wheels intakes [on|off]",
        "throttle N|full|cut|+N|-N   warp 0-7|up|down|stop   ag 1-10   chutes",
        "stage / abort: LOCKED until armed (hold F12 1 s, or type STAGE / ABORT in capitals), 5 s",
        "view inertial|side|system   zoom in|out|reset   focus vessel|body|target   follow   body NAME",
        "scene NAME   contract N   camera next|prev|N   mj page|arm|flag|step|edit|set|choice|path|do ...   clear   help",
    };
    return h;
}

void CommandLine::insert(char32_t c) {
    std::u32string u = utf8_decode(text_);
    u.insert(u.begin() + std::min<ptrdiff_t>(cursor_, ptrdiff_t(u.size())), c);
    text_.clear();
    for (char32_t x : u) utf8_append(text_, x);
    ++cursor_;
    cands_.clear();
}

void CommandLine::backspace() {
    std::u32string u = utf8_decode(text_);
    if (cursor_ <= 0 || u.empty()) return;
    u.erase(u.begin() + (cursor_ - 1));
    --cursor_;
    text_.clear();
    for (char32_t x : u) utf8_append(text_, x);
    cands_.clear();
}

void CommandLine::right() { cursor_ = std::min(cursor_ + 1, int(utf8_decode(text_).size())); }

void CommandLine::set(const std::string& text) {
    text_ = text;
    cursor_ = int(utf8_decode(text_).size());
}

void CommandLine::up() {
    if (history_.empty()) return;
    hist_ = hist_ < 0 ? int(history_.size()) - 1 : std::max(0, hist_ - 1);
    set(history_[size_t(hist_)]);
}

void CommandLine::down() {
    if (hist_ < 0) return;
    if (++hist_ >= int(history_.size())) {
        hist_ = -1;
        set("");
    } else {
        set(history_[size_t(hist_)]);
    }
}

void CommandLine::tab() {
    if (cands_.empty()) {
        cands_ = complete_command(text_);
        cand_ = 0;
        if (cands_.empty()) return;
    } else {
        cand_ = (cand_ + 1) % cands_.size();
    }
    set(cands_[cand_] + (cands_.size() == 1 ? " " : ""));
    if (cands_.size() == 1) cands_.clear();
}

std::string CommandLine::accept() {
    const std::string line = text_;
    if (!line.empty() && (history_.empty() || history_.back() != line)) history_.push_back(line);
    if (history_.size() > 50) history_.erase(history_.begin());
    close();
    return line;
}

int warp_index(double rate) {
    if (!std::isfinite(rate) || rate <= 1.5) return 0;
    int best = 0;
    for (int i = 0; i < 8; ++i)
        if (std::fabs(std::log(rate / WARP_RATES[i])) < std::fabs(std::log(rate / WARP_RATES[best]))) best = i;
    return rate < 5 ? 0 : best;  // physics warp (2x-4x) is not a rails index
}

// ================================================================================================= MECHJEB rows
const std::vector<MjChoice>* mj_row_choices(const std::string& key) {
    if (key == "maneuver.operation") return &mj_operations();
    if (key == "maneuver.time_ref") return &mj_time_refs();
    if (key == "smartass.target") return &mj_smartass_targets();
    return nullptr;
}

std::vector<MjRow> mj_rows(MjPage page, const MechJebReport* r) {
    std::vector<std::string> fields, actions;
    switch (page) {
        case MjPage::Menu:
        case MjPage::Ascent: fields = {"ascent.", "thrust."}, actions = {"ascent."}; break;
        case MjPage::Maneuver: fields = {"maneuver.", "node.count"}, actions = {"maneuver."}; break;
        case MjPage::Node: fields = {"node."}, actions = {"node."}; break;
        case MjPage::Landing: fields = {"landing."}, actions = {"landing."}; break;
        case MjPage::Rendezvous: fields = {"rendezvous.", "target."}, actions = {"rendezvous."}; break;
        case MjPage::Docking: fields = {"docking.", "target."}, actions = {"docking."}; break;
        case MjPage::Translatron: fields = {"translatron."}, actions = {"translatron."}; break;
        case MjPage::Spaceplane: fields = {"spaceplane.", "airplane."}, actions = {"spaceplane.", "airplane."}; break;
        case MjPage::SmartAss: fields = {"smartass."}, actions = {}; break;
    }
    auto starts = [](const std::string& s, const std::vector<std::string>& prefixes) {
        for (const std::string& p : prefixes)
            if (s.compare(0, p.size(), p) == 0) return true;
        return false;
    };
    static const std::set<std::string> readouts = {"node.count",      "node.next_in", "node.next_dv",
                                                   "target.distance", "target.speed", "translatron.active_speed"};
    const int path = r ? int(r->number("ascent.path").value_or(-1)) : -1;
    std::vector<MjRow> rows;
    bool arm = false;
    for (size_t i = 0; i < mj_actions().size(); ++i)
        if (starts(mj_actions()[i].name, actions) && mj_actions()[i].arm) arm = true;
    if (arm) rows.push_back({MjRow::Arm, "", 0, "ARM"});
    for (const MjField& f : mj_fields()) {
        const std::string key = f.key;
        if (!starts(key, fields) || !r || !r->has(key)) continue;
        if (key.compare(0, 15, "ascent.classic.") == 0 && path != 0 && path != 1) continue;
        if (key.compare(0, 11, "ascent.pvg.") == 0 && path != 2) continue;
        MjRow row;
        row.key = key, row.label = f.label;
        if (key == "ascent.path") row.kind = MjRow::Path;
        else if (mj_row_choices(key)) row.kind = MjRow::Choice;
        else if (readouts.count(key)) row.kind = MjRow::Readout;
        else row.kind = f.flag ? MjRow::Flag : MjRow::Number;
        rows.push_back(row);
    }
    for (size_t i = 0; i < mj_actions().size(); ++i)
        if (starts(mj_actions()[i].name, actions))
            rows.push_back({MjRow::Action, mj_actions()[i].name, int(i), mj_actions()[i].legend});
    return rows;
}

std::optional<MapPose> map_fit_pose(const MapReport& r, double t, const MapBody* body, bool target, double yaw,
                                    double pitch, double zoom) {
    const MapVessel* v = nullptr;
    for (const MapVessel& mv : r.vessels)
        if (target ? mv.target : mv.active) v = &mv;
    if (!v) v = r.active();
    if (!body && v) body = r.body(v->body);
    if (!body && !r.bodies.empty()) body = &r.bodies.front();
    if (!body) return std::nullopt;
    // What must fit: the body, and the vessel's orbit when it goes round that body (its apoapsis, inside the SOI).
    double fit = body->radius * 1.08;
    Vec3 n = body->north, e1;
    if (v && v->body == body->name && v->orbit && v->orbit->usable()) {
        const MapOrbit& o = *v->orbit;
        double reach = o.apoapsis().value_or(o.periapsis() * 3);
        if (body->soi > 0) reach = std::min(reach, body->soi);
        fit = std::max(fit, reach * 1.04);
        n = unit(cross(o.p, o.q)).value_or(body->north);
        e1 = unit(v->pos).value_or(o.p);
    }
    e1 = unit(e1 - n * dot(e1, n)).value_or(unit(cross(n, Vec3{0, 0, 1})).value_or(Vec3{1, 0, 0}));
    const Vec3 e2 = cross(n, e1);
    // Above the orbit's plane (55 degrees at the default pitch) so the orbit reads as an ellipse round the body.
    const double elev = std::clamp(pitch + 0.35, -1.45, 1.45), az = yaw + 1.0;
    const Vec3 dir = n * std::sin(elev) + (e1 * std::cos(az) + e2 * std::sin(az)) * std::cos(elev);
    MapPose p;
    p.fov = 60;
    p.pivot = r.body_position(body->name, t);
    const double half = 0.92 * (p.fov / 2) * PI / 180;  // the fitted sphere fills 92 % of the half height
    p.eye = p.pivot + dir * (fit / std::sin(half) / std::max(0.05, zoom));
    p.forward = dir * -1.0;
    p.up = unit(n - dir * dot(n, dir)).value_or(Vec3{0, 0, 1});
    return p;
}

std::vector<std::pair<std::string, int>> map_body_tree(const MapReport& r) {
    std::vector<std::pair<std::string, int>> out;
    std::function<void(const std::string&, int)> walk = [&](const std::string& parent, int depth) {
        for (const MapBody& b : r.bodies)
            if (b.parent == parent && b.name != parent) {
                out.push_back({b.name, depth});
                if (depth < 8) walk(b.name, depth + 1);
            }
    };
    walk("", 0);
    return out;
}

// ================================================================================================= controller
Controller::Controller(bool shortcuts) { ui_.shortcuts = shortcuts; }

void Controller::say(const Message& m, double now) {
    ui_.status = m;
    ui_.status_until = now + 5;
}

std::vector<Command> Controller::take() {
    std::vector<Command> out;
    out.swap(out_);
    return out;
}

std::optional<int> Controller::take_scene() {
    auto s = scene_;
    scene_.reset();
    return s;
}

bool Controller::send(const std::vector<Command>& cmds, const Snapshot* s, double now, const std::string& origin,
                      Message* why) {
    const std::string refusal = gate_refusal(s, ui_.shortcuts, now);
    if (!refusal.empty()) {
        std::string names;
        for (const Command& c : cmds) names += (names.empty() ? "" : ", ") + command_name(c);
        log::info(LOG, "refused: " + names + " (" + origin + "): " + refusal);
        if (why) *why = {"refused: " + refusal, Message::Warn};
        return false;
    }
    for (const Command& c : cmds) {
        log::info(LOG, "send: " + command_name(c) + " (" + origin + ")");
        out_.push_back(c);
    }
    return true;
}

Message Controller::cockpit(Ctl c, const Snapshot* s, double now, const std::string& origin, const std::string& done) {
    Message m;
    const std::string refusal = gate_refusal(s, ui_.shortcuts, now);
    if (!refusal.empty()) {
        log::info(LOG, std::string("refused: ") + ctl_legend(c) + " (" + origin + "): " + refusal);
        return {"refused: " + refusal, Message::Warn};
    }
    const CockpitPress p = ui_.cockpit.press(c, *s, now);
    if (p.commands.empty()) return {done.empty() ? "nothing to send" : done, Message::Info};
    send(p.commands, s, now, origin, &m);
    return {done, Message::Ok};
}

Message Controller::guarded(bool abort, const Snapshot* s, double now, const std::string& origin) {
    const char* word = abort ? "ABORT" : "STAGE";
    const std::string refusal = gate_refusal(s, ui_.shortcuts, now);
    if (!refusal.empty()) {
        log::info(LOG, std::string("refused: ") + word + " (" + origin + "): " + refusal);
        return {"refused: " + refusal, Message::Warn};
    }
    if (!ui_.guard.consume(now)) {
        log::info(LOG, std::string("refused: ") + word + " (" + origin + "): LOCKED");
        return {std::string("refused: ") + word + " is LOCKED (" +
                    (ui_.kitty_keys ? "hold F12 1 s" : std::string("type ") + word + " to arm") + ")",
                Message::Warn};
    }
    std::vector<Command> cmds;
    if (abort) {  // the cockpit's guarded control: the first press opens the cover, the second acts. F12 / typing the
                  // word already confirmed it, so the first press is dated before the guard's double-tap time.
        ui_.cockpit.press(Ctl::Abort, *s, now - 2 * CockpitInput::GUARD_SETTLE);
        cmds = ui_.cockpit.press(Ctl::Abort, *s, now).commands;
    } else {
        ui_.cockpit.press(Ctl::Arm, *s, now);
        cmds = ui_.cockpit.press(Ctl::Stage, *s, now).commands;
    }
    Message m;
    if (!send(cmds, s, now, origin, &m)) return m;
    return {std::string("ok  ") + word + " sent", Message::Ok};
}

Message Controller::mechjeb(const MjControl& c, const Snapshot* s, double now, const std::string& origin, bool sends) {
    if (!s || s->state != State::Flight) return {"not in flight", Message::Warn};
    if (sends) {
        const std::string refusal = gate_refusal(s, ui_.shortcuts, now);
        if (!refusal.empty()) {
            log::info(LOG, "refused: MechJeb " + c.id() + " (" + origin + "): " + refusal);
            return {"refused: " + refusal, Message::Warn};
        }
        if (!s->mechjeb || !s->mechjeb->ok()) return {"no MechJeb data" + (s->mechjeb_problem.empty() ? std::string() :
                                                       ": " + s->mechjeb_problem), Message::Warn};
    }
    const MechJebPress p = ui_.mj.press(c, *s, now);
    if (p.commands.empty()) {
        const std::string n = ui_.mj.notice(now);
        if (!n.empty()) return {n, Message::Warn};
        if (c.kind == MjControl::Arm)
            return ui_.mj.armed(now) ? Message{"MechJeb ARMED for 5 s: engage now", Message::Warn}
                                     : Message{"MechJeb disarmed", Message::Info};
        if (c.kind == MjControl::Value && ui_.mj.keypad().is_open())
            return {"type the value: Enter sets, Esc cancels", Message::Info};
        return {"", Message::Info};
    }
    Message m;
    if (!send(p.commands, s, now, origin, &m)) return m;
    return {"ok  " + command_name(p.commands.front()), Message::Ok};
}

Message Controller::execute(const std::string& line, const Snapshot* s, double now, const std::string& origin) {
    if (const size_t semi = line.find(';'); semi != std::string::npos) {
        // "scene mechjeb; mj page maneuver": each part in turn, the last result shown
        auto trim = [](std::string t) {
            t.erase(0, t.find_first_not_of(' '));
            t.erase(t.find_last_not_of(' ') + 1);
            return t;
        };
        Message first = execute(trim(line.substr(0, semi)), s, now, origin);
        Message rest = execute(trim(line.substr(semi + 1)), s, now, origin);
        return rest.text.empty() ? first : rest;
    }
    const ParsedCommand p = parse_command(line);
    const std::string& v = p.verb;
    const std::string a0 = p.args.empty() ? "" : p.args[0];
    auto result = [&]() -> Message {
        if (v.empty()) return {"", Message::Info};
        if (v == "help" || v == "?") {
            for (const std::string& h : command_help()) ui_.log.push_back({"", {h, Message::Info}});
            return {"commands listed above", Message::Info};
        }
        if (v == "clear") {
            ui_.log.clear();
            return {"", Message::Info};
        }
        // ---- the guard: STAGE / ABORT typed in capitals arm it
        if (p.raw_verb == "STAGE" || p.raw_verb == "ABORT") {
            ui_.guard.arm(now);
            log::info(LOG, "armed by typing " + p.raw_verb + " (" + origin + ")");
            return {p.raw_verb + " armed for 5 s: :" + lower(p.raw_verb) + " or click [ " + p.raw_verb + " ] sends it",
                    Message::Warn};
        }
        if (v == "stage") return guarded(false, s, now, origin);
        if (v == "abort") return guarded(true, s, now, origin);
        // ---- cockpit
        if (v == "sas") {
            if (!s || !s->nav) return cockpit(Ctl::Sas, s, now, origin, "");
            const bool on = s->nav->sas;
            if (a0.empty()) return cockpit(Ctl::Sas, s, now, origin, std::string("ok  SAS ") + (on ? "off" : "on"));
            if (a0 == "on" || a0 == "off") {
                if (on == (a0 == "on")) return {"SAS is already " + a0, Message::Info};
                return cockpit(Ctl::Sas, s, now, origin, "ok  SAS " + a0);
            }
            const auto mode = sas_mode(a0);
            if (!mode) return {"unknown SAS mode '" + a0 + "' (Tab lists them)", Message::Error};
            if (sas_mode_unavailable(*mode, *s)) return {std::string("SAS ") + SAS_MODES_HMI[*mode].legend +
                                                             " needs a " + (*mode == 9 ? "node" : "target"), Message::Warn};
            if (!on) {
                Message m = cockpit(Ctl::Sas, s, now, origin, "");
                if (m.level == Message::Warn) return m;
            }
            return cockpit(ctl_at(Ctl::Mode0, *mode), s, now, origin,
                           "ok  SAS mode " + upper(SAS_MODES_HMI[*mode].name));
        }
        if (const auto sw = switch_word(v)) {
            std::optional<bool> on;
            if (s && *sw == Ctl::Rcs && s->nav) on = s->nav->rcs;
            else if (s && s->cockpit)
                if (const auto k = switch_of(*sw)) on = s->cockpit->at(*k).on;
            if ((a0 == "on" || a0 == "off") && on && *on == (a0 == "on")) return {v + " is already " + a0, Message::Info};
            if (!a0.empty() && a0 != "on" && a0 != "off") return {v + " takes on or off", Message::Error};
            return cockpit(*sw, s, now, origin, "ok  " + upper(v) + " toggled");
        }
        if (v == "brakes") {
            const std::optional<bool> on = s && s->cockpit ? s->cockpit->at(CockpitSwitch::Brakes).on : std::nullopt;
            bool want = a0 == "on" ? true : a0 == "off" ? false : !on.value_or(false);
            Message m;
            if (!send({{Command::SetBrakes, want ? 1 : 0}}, s, now, origin, &m)) return m;
            return {std::string("ok  brakes ") + (want ? "on" : "off"), Message::Ok};
        }
        if (v == "chutes") return cockpit(Ctl::Deploy, s, now, origin, "ok  parachutes deployed");
        if (v == "ag") {
            const auto n = number(a0);
            if (!n || *n < 1 || *n > 10 || *n != std::floor(*n)) return {"ag takes 1-10", Message::Error};
            return cockpit(ctl_at(Ctl::Group1, int(*n) - 1), s, now, origin, fmt::str("ok  action group %d", int(*n)));
        }
        if (v == "throttle") {
            Command c{Command::SetThrottle};
            if (a0 == "full") c = {Command::ThrottleFull};
            else if (a0 == "cut") c = {Command::ThrottleCut};
            else {
                auto n = number(a0);
                if (!n) return {"throttle takes 0-100, full, cut, +N or -N", Message::Error};
                if (!a0.empty() && (a0[0] == '+' || a0[0] == '-')) {
                    if (!s || !s->nav) return {"the throttle is unknown", Message::Warn};
                    *n += s->nav->throttle * 100;
                }
                c.value = int(std::lround(std::max(0.0, std::min(100.0, *n))));
            }
            Message m;
            if (!send({c}, s, now, origin, &m)) return m;
            return {"ok  " + command_name(c), Message::Ok};
        }
        if (v == "warp") {
            std::vector<Command> cmds;
            if (a0 == "up") cmds = {{Command::WarpUp}};
            else if (a0 == "down") cmds = {{Command::WarpDown}};
            else if (a0 == "stop" || a0 == "0") cmds = {{Command::WarpStop}};
            else {
                const auto n = number(a0);
                if (!n || *n < 0 || *n > 7 || *n != std::floor(*n)) return {"warp takes 0-7, up, down or stop", Message::Error};
                std::optional<double> rate = s ? s->warp_rate : std::nullopt;
                if (!rate && s && s->cockpit) rate = s->cockpit->warp_rate;
                if (!rate) return {"the warp rate is unknown: use warp up / down / stop", Message::Warn};
                const int diff = int(*n) - warp_index(*rate);
                for (int i = 0; i < std::abs(diff); ++i) cmds.push_back({diff > 0 ? Command::WarpUp : Command::WarpDown});
                if (cmds.empty()) return {fmt::str("warp is already %dx", WARP_RATES[int(*n)]), Message::Info};
            }
            Message m;
            if (!send(cmds, s, now, origin, &m)) return m;
            return {"ok  " + command_name(cmds.front()) + (cmds.size() > 1 ? fmt::str(" x%d", int(cmds.size())) : ""),
                    Message::Ok};
        }
        // ---- views (no game command)
        if (v == "scene") {
            const auto sc = parse_scene(a0);
            if (!sc) return {"unknown scene '" + a0 + "'", Message::Error};
            scene_ = *sc;
            return {std::string("scene ") + scene_name(*sc), Message::Info};
        }
        if (v == "view") {
            if (a0 == "inertial") ui_.orbit_view = OrbitView::Inertial;
            else if (a0 == "side") ui_.orbit_view = ui_.orbit_view == OrbitView::Side ? OrbitView::Inertial : OrbitView::Side;
            else if (a0 == "system") ui_.orbit_view = ui_.orbit_view == OrbitView::System ? OrbitView::Inertial : OrbitView::System;
            else return {"view takes inertial, side or system", Message::Error};
            ui_.pan_x = ui_.pan_y = 0, ui_.orbit_zoom = 1;
            return {"view " + a0, Message::Info};
        }
        if (v == "zoom") {
            if (a0 == "in") ui_.orbit_zoom = std::min(64.0, ui_.orbit_zoom * 1.25), ui_.map.zoom(1.25);
            else if (a0 == "out") ui_.orbit_zoom = std::max(0.05, ui_.orbit_zoom / 1.25), ui_.map.zoom(1 / 1.25);
            else if (a0 == "reset") ui_.orbit_zoom = 1, ui_.pan_x = ui_.pan_y = 0, ui_.map.reset();
            else return {"zoom takes in, out or reset", Message::Error};
            return {fmt::str("zoom %.2fx", ui_.orbit_zoom), Message::Info};
        }
        if (v == "pan") {
            const double step = 0.1 / ui_.orbit_zoom;
            if (a0 == "left") ui_.pan_x -= step;
            else if (a0 == "right") ui_.pan_x += step;
            else if (a0 == "up") ui_.pan_y += step;
            else if (a0 == "down") ui_.pan_y -= step;
            else ui_.pan_x = ui_.pan_y = 0;
            return {"", Message::Info};
        }
        if (v == "follow") {
            ui_.map.toggle_mode();
            ui_.map_body = -1;
            if (ui_.map.mode() == MapControl::Mode::Follow && !(s && s->map_camera))
                return {"no game map camera: MAP shows the fitted view", Message::Info};
            return {ui_.map.mode() == MapControl::Mode::Follow ? "MAP follows the game camera" : "MAP camera free",
                    Message::Info};
        }
        if (v == "focus") {
            const MapControl::Focus f = a0 == "body" ? MapControl::Focus::Body
                                        : a0 == "target" ? MapControl::Focus::Target : MapControl::Focus::Vessel;
            ui_.map.set_free(ui_.map.yaw(), ui_.map.pitch(), 0, f);
            ui_.map_body = -1;
            return {"MAP focus " + (a0.empty() ? std::string("vessel") : a0), Message::Info};
        }
        if (v == "body") {
            if (!s || !s->map) return {"no map report", Message::Warn};
            const auto tree = map_body_tree(*s->map);
            for (size_t i = 0; i < tree.size(); ++i)
                if (lower(tree[i].first) == lower(a0) || a0 == std::to_string(i)) {
                    ui_.map_body = int(i);
                    ui_.map.set_mode(MapControl::Mode::Free);
                    return {"MAP " + tree[i].first, Message::Info};
                }
            return {"unknown body '" + a0 + "'", Message::Error};
        }
        if (v == "camera") {  // which view the plugin renders: no game command, never gated
            if (a0 == "next" || a0 == "prev") {
                ui_.camera_step += a0 == "next" ? 1 : -1;
                return {"", Message::Info};
            }
            const auto n = number(a0);
            if (!n || *n < 1) return {"camera takes next, prev or a number from 1", Message::Error};
            ui_.camera_pick = int(*n) - 1;
            return {"", Message::Info};
        }
        if (v == "contract") {
            const auto n = number(a0);
            if (!n) return {"contract takes a number", Message::Error};
            ui_.contract = std::max(0, int(*n));
            return {"", Message::Info};
        }
        // ---- MechJeb (the MECHJEB scene's rows and clicks use these)
        if (v == "mj") {
            const std::string what = a0;
            const std::string k = p.args.size() > 1 ? p.args[1] : "";
            const std::string val = p.args.size() > 2 ? p.args[2] : "";
            if (what == "page") {
                const auto page = mj_page_named(lower(k));
                if (!page || *page == MjPage::Menu) return {"unknown MechJeb page '" + k + "'", Message::Error};
                if (!s || s->state != State::Flight) { ui_.mj.set_page(*page); return {"", Message::Info}; }
                ui_.mj_row = 0, ui_.mj_list = false;
                return mechjeb({MjControl::Module, int(*page) - 1}, s, now, origin, false);
            }
            if (what == "arm") return mechjeb({MjControl::Arm}, s, now, origin, false);
            if (what == "flag") return mechjeb({MjControl::Flag, 0, k}, s, now, origin, true);
            if (what == "step") return mechjeb({val.size() && val[0] == '-' ? MjControl::Minus : MjControl::Plus, 0, k},
                                               s, now, origin, true);
            if (what == "edit") return mechjeb({MjControl::Value, 0, k}, s, now, origin, false);
            if (what == "path") {
                const auto n = number(k);
                if (!n) return {"mj path takes 0-2", Message::Error};
                return mechjeb({MjControl::Path, int(*n)}, s, now, origin, true);
            }
            if (what == "choice") {
                const auto n = number(val);
                if (!n) return {"mj choice takes a key and a value", Message::Error};
                return mechjeb({MjControl::Choice, int(*n), k}, s, now, origin, true);
            }
            if (what == "do") {
                const int i = mj_action_index(k);
                if (i < 0) return {"unknown MechJeb action '" + k + "'", Message::Error};
                return mechjeb({MjControl::Action, i}, s, now, origin, true);
            }
            if (what == "set") {
                const MjField* f = mj_field(k);
                const auto n = number(val);
                if (!f || f->flag || !n) return {"mj set takes a number key and a value", Message::Error};
                const std::string refusal = gate_refusal(s, ui_.shortcuts, now);
                if (!refusal.empty()) {
                    log::info(LOG, "refused: MechJeb " + k + "=" + val + " (" + origin + "): " + refusal);
                    return {"refused: " + refusal, Message::Warn};
                }
                Message m = mechjeb({MjControl::Value, 0, k}, s, now, origin, false);
                if (!ui_.mj.keypad().is_open()) return {"cannot edit " + k + " now", Message::Warn};
                ui_.mj.press({MjControl::Pad, PAD_DELETE}, *s, now);
                for (char c : val) {
                    if (c >= '0' && c <= '9') ui_.mj.press({MjControl::Pad, c - '0'}, *s, now);
                    else if (c == '.') ui_.mj.press({MjControl::Pad, PAD_POINT}, *s, now);
                    else if (c == '-') ui_.mj.press({MjControl::Pad, PAD_MINUS}, *s, now);
                }
                return mechjeb({MjControl::Pad, PAD_SET}, s, now, origin, true);
            }
            return {"mj takes page, arm, flag, step, edit, set, choice, path or do", Message::Error};
        }
        return {"unknown command '" + p.raw_verb + "' (:help)", Message::Error};
    };
    const Message m = result();
    if (origin == "cmd" && !line.empty()) {
        ui_.log.push_back({line, m});
        if (ui_.log.size() > 40) ui_.log.erase(ui_.log.begin(), ui_.log.end() - 40);
    }
    if (!m.text.empty()) say(m, now);
    return m;
}

bool Controller::mj_key(const InputEvent& e, const Snapshot* s, double now) {
    if (!s || s->state != State::Flight) return false;
    // The keypad is modal: digits, '.', '-', Backspace, Enter (SET) and Esc (CANCEL) go to it.
    if (ui_.mj.keypad().is_open()) {
        KeyEvent k;
        if (e.kind == InputEvent::Char && e.ch >= U'0' && e.ch <= U'9') k.key = Key::Digit, k.digit = int(e.ch - U'0');
        else if (e.kind == InputEvent::Char && e.ch == U'.') k.key = Key::Period;
        else if (e.kind == InputEvent::Char && e.ch == U'-') k.key = Key::Minus;
        else if ((e.kind == InputEvent::Char && e.ch == 0x7f) || e.kind == InputEvent::Backspace ||
                 (e.kind == InputEvent::Ctrl && e.ch == U'h'))
            k.key = Key::Backspace;
        else if (e.kind == InputEvent::Enter) k.key = Key::Enter;
        else if (e.kind == InputEvent::Escape) k.key = Key::Escape;
        else return true;  // modal: nothing else
        if (k.key == Key::Enter) {
            const std::string refusal = gate_refusal(s, ui_.shortcuts, now);
            if (!refusal.empty()) {
                log::info(LOG, "refused: MechJeb " + ui_.mj.keypad().key() + " (key): " + refusal);
                say({"refused: " + refusal, Message::Warn}, now);
                return true;
            }
        }
        MechJebPress out;
        ui_.mj.key(k, *s, now, out);
        Message m;
        if (!out.commands.empty() && send(out.commands, s, now, "key", &m)) m = {"ok  " + command_name(out.commands.front()), Message::Ok};
        if (!m.text.empty()) say(m, now);
        return true;
    }
    const auto rows = mj_rows(ui_.mj.page(), s->mechjeb && s->mechjeb->ok() ? s->mechjeb.get() : nullptr);
    if (e.kind == InputEvent::Tab) {
        ui_.mj_list = !ui_.mj_list;
        return true;
    }
    if (ui_.mj_list) {
        int i = int(ui_.mj.page()) - 1;
        if (e.kind == InputEvent::Up) i = (i + MJ_MODULE_COUNT - 1) % MJ_MODULE_COUNT;
        else if (e.kind == InputEvent::Down) i = (i + 1) % MJ_MODULE_COUNT;
        else if (e.kind == InputEvent::Enter || e.kind == InputEvent::Right) {
            ui_.mj_list = false, ui_.mj_row = 0;
            return true;
        } else return false;
        ui_.mj.press({MjControl::Module, i}, *s, now);
        ui_.mj_row = 0;
        return true;
    }
    if (e.kind == InputEvent::Escape) {
        ui_.mj_list = true;
        return true;
    }
    if (rows.empty()) return false;
    ui_.mj_row = std::max(0, std::min(ui_.mj_row, int(rows.size()) - 1));
    if (e.kind == InputEvent::Up) return ui_.mj_row = (ui_.mj_row + int(rows.size()) - 1) % int(rows.size()), true;
    if (e.kind == InputEvent::Down) return ui_.mj_row = (ui_.mj_row + 1) % int(rows.size()), true;
    const MjRow& r = rows[size_t(ui_.mj_row)];
    const bool enter = e.kind == InputEvent::Enter || (e.kind == InputEvent::Char && e.ch == U' ');
    const bool minus = e.kind == InputEvent::Left || (e.kind == InputEvent::Char && e.ch == U'-');
    const bool plus = e.kind == InputEvent::Right || (e.kind == InputEvent::Char && (e.ch == U'+' || e.ch == U'='));
    std::string line;
    switch (r.kind) {
        case MjRow::Arm: if (enter) line = "mj arm"; break;
        case MjRow::Flag: if (enter) line = "mj flag " + r.key; break;
        case MjRow::Number:
            if (enter) line = "mj edit " + r.key;
            else if (minus) line = "mj step " + r.key + " -1";
            else if (plus) line = "mj step " + r.key + " +1";
            break;
        case MjRow::Path:
        case MjRow::Choice: {
            if (!enter && !minus && !plus) break;
            const MechJebReport* mj = s->mechjeb.get();
            const int cur = int(mj ? mj->number(r.key).value_or(0) : 0);
            if (r.kind == MjRow::Path) {
                line = "mj path " + std::to_string((cur + (minus ? 2 : 1)) % 3);
            } else {
                const auto& c = *mj_row_choices(r.key);
                size_t i = 0;
                while (i < c.size() && c[i].value != cur) ++i;
                i = i >= c.size() ? 0 : (i + (minus ? c.size() - 1 : 1)) % c.size();
                line = "mj choice " + r.key + " " + std::to_string(c[i].value);
            }
            break;
        }
        case MjRow::Action: if (enter) line = "mj do " + r.key; break;
        case MjRow::Readout: break;
    }
    if (line.empty()) return false;
    execute(line, s, now, "key");
    return true;
}

bool Controller::key(const InputEvent& e, int& scene, const Snapshot* s, double now) {
    // F12: the guard's hold (key releases needed; elsewhere a hint)
    if (e.kind == InputEvent::FKey && e.n == 12) {
        if (e.repeat) return true;
        if (!ui_.kitty_keys) {
            say({"holding F12 needs key-release events: type STAGE or ABORT on the : line to arm", Message::Warn}, now);
            return true;
        }
        if (e.release) ui_.guard.hold_end();
        else ui_.guard.hold_start(now);
        return true;
    }
    if (e.release) return false;
    CommandLine& c = ui_.cmd;
    if (c.is_open()) {
        switch (e.kind) {
            case InputEvent::Char:
                if (e.ch == 0x7f) c.backspace();
                else if (e.ch >= 0x20) c.insert(e.ch);
                return true;
            case InputEvent::Backspace: c.backspace(); return true;
            case InputEvent::Ctrl:
                if (e.ch == U'h') c.backspace();
                else if (e.ch == U'u') c.clear();
                else return false;  // Ctrl+C still quits, Ctrl+L redraws
                return true;
            case InputEvent::Left: c.left(); return true;
            case InputEvent::Right: c.right(); return true;
            case InputEvent::Up: c.up(); return true;
            case InputEvent::Down: c.down(); return true;
            case InputEvent::Tab: c.tab(); return true;
            case InputEvent::Escape: c.close(); return true;
            case InputEvent::Enter: {
                const std::string line = c.accept();
                execute(line, s, now, "cmd");
                if (auto sc = take_scene()) scene = *sc;
                return true;
            }
            default: return false;
        }
    }
    if (e.kind == InputEvent::Char && e.ch == U':' && !(scene == MECHJEB && ui_.mj.keypad().is_open())) {
        c.open();
        return true;
    }
    if (scene == MECHJEB) return mj_key(e, s, now);
    auto run = [&](const std::string& line) {
        execute(line, s, now, "key");
        return true;
    };
    const bool ch = e.kind == InputEvent::Char;
    if (scene == ORBIT) {
        if (ch && e.ch == U'v') return run("view side");
        if (ch && e.ch == U's') return run("view system");
        if (ch && e.ch == U'i') return run("view inertial");
        if (ch && (e.ch == U'+' || e.ch == U'=')) return run("zoom in");
        if (ch && e.ch == U'-') return run("zoom out");
        if (ch && e.ch == U'0') return run("zoom reset");
        if (e.kind == InputEvent::Left) return run("pan left");
        if (e.kind == InputEvent::Right) return run("pan right");
        if (e.kind == InputEvent::Up) return run("pan up");
        if (e.kind == InputEvent::Down) return run("pan down");
    }
    if (scene == MAP) {
        if (ch && e.ch == U'f') return run("follow");
        if (ch && (e.ch == U'+' || e.ch == U'=')) return run("zoom in");
        if (ch && e.ch == U'-') return run("zoom out");
        if (ch && e.ch == U'0') return run("focus vessel");
        if (ch && e.ch == U'b') return run("focus body");
        if (ch && e.ch == U't') return run("focus target");
        if (e.kind == InputEvent::Left || e.kind == InputEvent::Right) {
            ui_.map.set_mode(MapControl::Mode::Free);
            ui_.map.drag(e.kind == InputEvent::Left ? -6 : 6, 0, 100);
            return true;
        }
        if ((e.kind == InputEvent::Up || e.kind == InputEvent::Down) && s && s->map) {
            const int n = int(map_body_tree(*s->map).size());
            if (n == 0) return false;
            const int cur = ui_.map_body < 0 ? 0 : ui_.map_body;
            return run("body " + std::to_string((cur + (e.kind == InputEvent::Up ? n - 1 : 1)) % n));
        }
    }
    if (scene == COCKPIT && ch) {
        const char32_t k = e.ch;
        if (k == U't') return run("sas");
        if (k == U'r') return run("rcs");
        if (k == U'g') return run("gear");
        if (k == U'u') return run("lights");
        if (k == U'b') return run("brakes");
        if (k == U'p') return run("panels");
        if (k == U'a') return run("antennas");
        if (k == U'z') return run("throttle full");
        if (k == U'x') return run("throttle cut");
        if (k == U',') return run("warp down");
        if (k == U'.') return run("warp up");
        if (k == U'/') return run("warp stop");
        if (k >= U'0' && k <= U'9') {
            static const char* const modes[] = {"maneuver", "stability", "prograde", "retrograde", "normal",
                                                "antinormal", "radial", "antiradial", "target", "antitarget"};
            return run(std::string("sas ") + modes[k - U'0']);
        }
    }
    if (scene == CAMERAS) {
        if (e.kind == InputEvent::Up) return --ui_.camera_step, true;
        if (e.kind == InputEvent::Down) return ++ui_.camera_step, true;
    }
    if (scene == CONTRACTS) {
        if (e.kind == InputEvent::Up) return ui_.contract = std::max(0, ui_.contract - 1), true;
        if (e.kind == InputEvent::Down) return ++ui_.contract, true;
    }
    return false;
}

void Controller::update(const Snapshot* s, int scene, double now) {
    if (ui_.guard.tick(now)) {
        log::info(LOG, "armed by holding F12");
        say({"STAGE / ABORT armed for 5 s", Message::Warn}, now);
    }
    if (s && s->state == State::Flight) {
        ui_.cockpit.update(*s, now);
        ui_.mj.update(*s, now);
    }
    if (s && s->body_looks) ui_.looks = s->body_looks;
    ui_.map_pose.reset();
    if (scene == MAP && s && s->state == State::Flight) {
        std::shared_ptr<const MapReport> r = s->map;
        if (r && !r->bodies.empty()) {
            const double dt = std::max(0.0, now - s->map_at);
            ui_.map_t = r->ut + (r->paused ? 0 : dt * r->warp);
            const auto tree = map_body_tree(*r);
            const MapBody* picked = ui_.map_body >= 0 && ui_.map_body < int(tree.size())
                                        ? r->body(tree[size_t(ui_.map_body)].first) : nullptr;
            // FOLLOW GAME only with KSP's live map camera (KSPHMIFlight.MapCamera); else the fitted view.
            ui_.map_following = !picked && s->map_camera && ui_.map.mode() == MapControl::Mode::Follow;
            if (ui_.map_following) ui_.map_pose = ui_.map.pose(*r, ui_.map_t, &*s->map_camera, now);
            else ui_.map_pose = map_fit_pose(*r, ui_.map_t, picked, ui_.map.focus() == MapControl::Focus::Target,
                                             ui_.map.yaw(), ui_.map.pitch(), ui_.orbit_zoom);
        }
    }
}

void Controller::scene_changed(double) {
    ui_.cockpit.reset();  // TUI brakes are never held: nothing to release
    ui_.mj.reset();
}

}  // namespace ksphmi::tui
