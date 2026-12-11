#include "shipreport.hpp"

#include "fmt.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace ksphmi {

namespace {

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t at = 0;
    while (true) {
        size_t next = s.find(sep, at);
        out.push_back(s.substr(at, next == std::string::npos ? std::string::npos : next - at));
        if (next == std::string::npos) return out;
        at = next + 1;
    }
}

// A finite or "nan" number (strtod also accepts inf and hex: refuse those, the plugin never sends them).
bool number(const std::string& s, double& out) {
    if (s == "nan") {
        out = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (s.empty() || s.size() > 32) return false;
    for (char c : s)
        if (!(std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '.' || c == '+' || c == 'e' || c == 'E'))
            return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return *end == 0 && std::isfinite(out);
}

bool integer(const std::string& s, long long lo, long long hi, long long& out) {
    if (s.empty() || s.size() > 19) return false;
    size_t i = s[0] == '-' ? 1 : 0;
    if (i == s.size()) return false;
    for (; i < s.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    out = std::strtoll(s.c_str(), nullptr, 10);
    return out >= lo && out <= hi;
}

bool count(const std::string& s, std::optional<int>& out) {
    long long v;
    if (!integer(s, 0, 1000000, v)) return false;
    out = static_cast<int>(v);
    return true;
}

bool optional_number(const std::string& s, std::optional<double>& out) {
    double v;
    if (!number(s, v)) return false;
    if (std::isnan(v)) out.reset();
    else out = v;
    return true;
}

struct Fail {
    std::string what;
};

double finite_sum(const std::vector<StageReport>& stages, double StageReport::*field) {
    double total = 0;
    for (const auto& s : stages)
        if (std::isfinite(s.*field)) total += s.*field;
    return total;
}

}  // namespace

double ShipReport::total_delta_v() const { return finite_sum(stages, &StageReport::delta_v); }
double ShipReport::total_delta_v_vac() const { return finite_sum(stages, &StageReport::delta_v_vac); }

namespace {
size_t situation_split(const std::string& s) {
    for (const char* suffix : {"_asl", "_alt", "_vac"})
        if (s.size() > 4 && s.compare(s.size() - 4, 4, suffix) == 0) return s.size() - 4;
    return std::string::npos;
}
}  // namespace

std::string ShipReport::situation_body() const {
    const size_t at = situation_split(situation);
    return at == std::string::npos ? std::string() : situation.substr(0, at);
}

std::string ShipReport::situation_mode() const {
    const size_t at = situation_split(situation);
    return at == std::string::npos ? std::string() : situation.substr(at + 1);
}

MissionDeltaV mission_delta_v(const ShipReport& report, double atmosphere_dv) {
    MissionDeltaV m;
    m.kerbin_asl = report.has_kerbin_asl || report.situation == "kerbin_asl";
    m.per_stage.assign(report.stages.size(), 0.0);
    if (report.delta_v_pending) return m;
    double ascent = 0;  // delta-v of the stages already counted at sea level
    for (size_t i = 0; i < report.stages.size(); ++i) {
        const StageReport& st = report.stages[i];
        // without a kasl= value the situation value stands in (exact when the app shows Kerbin sea level)
        double asl = std::isfinite(st.delta_v_kerbin_asl) ? st.delta_v_kerbin_asl : st.delta_v;
        if (!std::isfinite(asl) || asl < 0) asl = 0;
        const double vac = std::isfinite(st.delta_v_vac) && st.delta_v_vac > 0 ? st.delta_v_vac : 0;
        if (asl <= 0 && vac <= 0) continue;  // a stage that burns nothing
        double v = vac;
        if (ascent < atmosphere_dv) {
            v = asl;
            ascent += asl;
        }
        m.per_stage[i] = v;
        m.total += v;
    }
    return m;
}

std::string mission_basis(const ShipReport& report, const MissionDeltaV& mission) {
    if (mission.kerbin_asl) return "ASCENT KERBIN ASL, UPPER STAGES VAC";
    return "ASCENT " + report.situation_label() + " (NO KERBIN ASL DATA), UPPER STAGES VAC";
}

ReachMark reach_mark(double mission, double need, bool pending) {
    ReachMark m;
    if (pending || !std::isfinite(mission) || !std::isfinite(need)) return m;
    m.known = true, m.reach = mission >= need;
    if (!m.reach) m.shortfall = "-" + std::to_string(std::max(1LL, std::llround(need - mission)));
    return m;
}

TargetChoice choose_target(const ShipReport* report, const std::vector<Destination>& destinations,
                           const std::string& configured) {
    auto find = [&](const std::string& key) -> const Destination* {
        for (const auto& d : destinations)
            if (d.key == key) return &d;
        return nullptr;
    };
    if (report) {
        const std::string body = report->situation_body(), mode = report->situation_mode();
        if (!body.empty() && body != "kerbin") {
            const bool vac = mode == "vac";
            const Destination* d = find(body + (vac ? "_orbit" : "_landing"));
            if (!d) d = find(body + (vac ? "_landing" : "_orbit"));
            if (d) return {d, true};
        }
    }
    return {find(configured), false};
}

std::string ShipReport::situation_label() const {
    static const std::pair<const char*, const char*> suffixes[] = {
        {"_asl", "SEA LEVEL"}, {"_alt", "ALTITUDE"}, {"_vac", "VACUUM"}};
    for (const auto& [suffix, label] : suffixes) {
        const size_t n = std::char_traits<char>::length(suffix);
        if (situation.size() > n && situation.compare(situation.size() - n, n, suffix) == 0)
            return destination_label(situation.substr(0, situation.size() - n)) + " \xC2\xB7 " + label;
    }
    return destination_label(situation);
}

std::optional<std::string> percent_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        if (i + 2 >= s.size()) return std::nullopt;  // needs two hex digits after '%'
        if (!std::isxdigit(static_cast<unsigned char>(s[i + 1])) || !std::isxdigit(static_cast<unsigned char>(s[i + 2])))
            return std::nullopt;
        out += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
        i += 2;
    }
    return out;
}

std::string destination_label(const std::string& key) {
    std::string out = key == "sun" ? "kerbol" : key;  // KSP's internal name for Kerbol
    for (char& c : out) c = c == '_' ? ' ' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

int launch_stage_index(const ShipReport& report) {
    if (report.delta_v_pending) return -1;
    for (size_t i = 0; i < report.stages.size(); ++i)
        if (std::isfinite(report.stages[i].delta_v) && report.stages[i].delta_v > 0) return static_cast<int>(i);
    return -1;
}

TwrLevel twr_level(const ShipReport& report, size_t index, const TwrLimits& limits) {
    if (report.delta_v_pending || index >= report.stages.size()) return TwrLevel::None;
    const StageReport& st = report.stages[index];
    if (!std::isfinite(st.twr) || !std::isfinite(st.delta_v) || st.delta_v <= 0) return TwrLevel::None;
    const int launch = launch_stage_index(report);
    if (static_cast<int>(index) == launch) {
        if (st.twr < limits.launch_bad) return TwrLevel::Bad;
        return st.twr < limits.launch_warn ? TwrLevel::Warn : TwrLevel::Ok;
    }
    // stages fired before the launch stage cannot have delta-v (it is the first with some): only later ones here
    return st.twr < limits.upper_warn ? TwrLevel::Warn : TwrLevel::Ok;
}

TwrLevel launch_twr_level(const ShipReport& report, const TwrLimits& limits) {
    const int launch = launch_stage_index(report);
    return launch < 0 ? TwrLevel::None : twr_level(report, static_cast<size_t>(launch), limits);
}

TwrLevel upper_twr_level(const ShipReport& report, const TwrLimits& limits) {
    TwrLevel worst = TwrLevel::None;
    const int launch = launch_stage_index(report);
    for (size_t i = static_cast<size_t>(launch + 1); launch >= 0 && i < report.stages.size(); ++i)
        worst = std::max(worst, twr_level(report, i, limits));
    return worst;
}

namespace {

bool same_number(double a, double b) { return (std::isnan(a) && std::isnan(b)) || a == b; }

// Whether anything the readout is made from moved: the stages (delta-v in the app's situation, vacuum and Kerbin sea
// level, TWR; their order decides the mission delta-v), the wet mass and the part count.
bool figures_differ(const ShipReport& a, const ShipReport& b) {
    if (a.parts != b.parts || a.mass != b.mass || a.stages.size() != b.stages.size()) return true;
    for (size_t i = 0; i < a.stages.size(); ++i) {
        const StageReport &x = a.stages[i], &y = b.stages[i];
        if (x.stage != y.stage || !same_number(x.delta_v, y.delta_v) || !same_number(x.delta_v_vac, y.delta_v_vac) ||
            !same_number(x.delta_v_kerbin_asl, y.delta_v_kerbin_asl) || !same_number(x.twr, y.twr))
            return true;
    }
    return false;
}

// The same craft seen the same way: another name is another craft (loaded, or New then saved), another situation of
// KSP's delta-v app changes every stage's delta-v and TWR without an edit.
bool comparable(const ShipReport& a, const ShipReport& b) {
    return a.facility == b.facility && a.name == b.name && a.situation == b.situation;
}

// The launch stage's TWR (the first stage in firing order with delta-v); NaN without one.
double launch_twr(const ShipReport& r) {
    const int i = launch_stage_index(r);
    return i < 0 ? std::numeric_limits<double>::quiet_NaN() : r.stages[static_cast<size_t>(i)].twr;
}

// "+212 m/s", "-1.20 t", "+3": the sign always shown, never "-0".
std::string signed_text(double v, int decimals, const char* unit) {
    const double scale = std::pow(10.0, decimals);
    double rounded = std::round(v * scale) / scale;
    if (rounded == 0) rounded = 0;  // -0
    return fmt::str("%s%.*f%s", rounded > 0 ? "+" : rounded < 0 ? "-" : "", decimals, std::fabs(rounded), unit);
}

}  // namespace

std::shared_ptr<const ShipChange> ShipChangeTracker::update(const std::shared_ptr<const ShipReport>& report, double now) {
    if (!report) {  // scene left, service gone: the next report starts again
        base_.reset(), revision_.reset(), change_.reset();
        return nullptr;
    }
    if (!revision_ || *revision_ != report->revision) {
        revision_ = report->revision;
        if (report->empty_craft()) {  // New: nothing to compare the first part with
            base_.reset(), change_.reset();
        } else if (report->delta_v_pending) {  // an edit in progress: the old readout no longer describes the ship
            change_.reset();
        } else if (!base_ || !comparable(*base_, *report)) {
            base_ = report, change_.reset();
        } else {
            if (figures_differ(*base_, *report)) change_ = std::make_shared<const ShipChange>(ShipChange{base_, report, now});
            base_ = report;
        }
    }
    if (change_ && now - change_->at >= SHIP_CHANGE_SECONDS) change_.reset();
    return change_;
}

std::vector<ChangeItem> change_items(const ShipChange& change, double atmosphere_dv, const TwrLimits& limits) {
    std::vector<ChangeItem> items;
    if (!change.before || !change.after) return items;
    const ShipReport &a = *change.before, &b = *change.after;
    if (a.delta_v_pending || b.delta_v_pending) return items;
    // mission delta-v, whole m/s as the screens show it
    const double dv = std::round(mission_delta_v(b, atmosphere_dv).total) - std::round(mission_delta_v(a, atmosphere_dv).total);
    if (dv != 0)
        items.push_back({"MISSION DELTA-V", signed_text(dv, 0, " m/s"), dv > 0 ? ChangeTone::Better : ChangeTone::Worse,
                         "DELTA-V"});
    // launch TWR, two decimals as the stage tables show it
    const double ta = launch_twr(a), tb = launch_twr(b);
    auto twr = [](double t) { return std::isfinite(t) && t > 0 ? fmt::str("%.2f", t) : std::string("--"); };
    if (twr(ta) != twr(tb)) {
        const TwrLevel la = launch_twr_level(a, limits), lb = launch_twr_level(b, limits);
        // the [vab] level decides the tone (None, a stage without delta-v, counts as the worst: nothing lifts off)
        auto rank = [](TwrLevel l) { return l == TwrLevel::Ok ? 2 : l == TwrLevel::Warn ? 1 : 0; };
        const ChangeTone tone = rank(lb) > rank(la)   ? ChangeTone::Better
                                : rank(lb) == rank(la) ? ChangeTone::Neutral
                                : rank(lb) == 0        ? ChangeTone::Bad
                                                       : ChangeTone::Worse;
        items.push_back({"LAUNCH TWR", twr(ta) + " TO " + twr(tb), tone, "TWR"});
    }
    if (a.mass && b.mass) {
        const std::string m = signed_text(*b.mass - *a.mass, 2, " t");
        if (m != "0.00 t") items.push_back({"MASS", m, ChangeTone::Neutral, "MASS"});
    }
    if (a.parts && b.parts && *a.parts != *b.parts) items.push_back({"PARTS", signed_text(*b.parts - *a.parts, 0, ""), ChangeTone::Neutral, "PARTS"});
    return items;
}

std::string change_line(const std::vector<ChangeItem>& items, const char* separator) {
    std::string out;
    for (const auto& item : items) out += (out.empty() ? "" : separator) + item.label + " " + item.value;
    return out;
}

std::string events_text(const StageReport& stage) {
    static const std::pair<const char*, const char*> names[] = {
        {"engines", "ENG"}, {"decouplers", "DECOUPLE"}, {"chutes", "CHUTE"}, {"clamps", "CLAMP"}, {"fairings", "FAIRING"}};
    std::string out;
    for (const auto& e : stage.events) {
        if (e.count <= 0) continue;
        std::string name = destination_label(e.kind);
        for (const auto& n : names)
            if (e.kind == n.first) name = n.second;
        if (!out.empty()) out += "  ";
        out += (e.count > 1 ? std::to_string(e.count) + " " : std::string()) + name;
    }
    return out;
}

std::optional<ShipReport> parse_ship_report(const std::string& text, std::string* error) {
    ShipReport r;
    std::vector<std::pair<int, double>> kasl;
    std::vector<std::pair<int, StageReport::Item>> stage_items;
    try {
        if (text.empty()) throw Fail{"empty report"};
        if (text.size() > 1024 * 1024) throw Fail{"report too large"};
        std::vector<std::string> lines = split(text, '\n');
        if (!lines.empty() && lines.back().empty()) lines.pop_back();
        bool header = false;
        for (size_t n = 0; n < lines.size(); ++n) {
            std::string line = lines[n];
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            for (const std::string& group : split(line, ' ')) {
                const size_t eq = group.find('=');
                if (eq == std::string::npos || eq == 0) throw Fail{"line " + std::to_string(n + 1) + ": bad group '" + group + "'"};
                const std::string key = group.substr(0, eq), value = group.substr(eq + 1);
                auto bad = [&] { return Fail{"line " + std::to_string(n + 1) + ": bad " + key + " '" + value + "'"}; };
                if (n == 0 && !header) {
                    if (key != "v") throw Fail{"no version field"};
                    long long v;
                    if (!integer(value, 0, 1000000, v)) throw bad();
                    if (v != SHIP_REPORT_VERSION) throw Fail{"unsupported version " + value};
                    header = true;
                    continue;
                }
                if (!header) throw Fail{"no version field"};
                if (key == "rev") {
                    long long v;
                    if (!integer(value, 0, 4294967295LL, v)) throw bad();
                    r.revision = static_cast<uint32_t>(v);
                } else if (key == "facility" || key == "name" || key == "sit") {
                    auto decoded = percent_decode(value);
                    if (!decoded) throw bad();
                    (key == "facility" ? r.facility : key == "name" ? r.name : r.situation) = *decoded;
                } else if (key == "mass") {
                    if (!optional_number(value, r.mass)) throw bad();
                } else if (key == "dry") {
                    if (!optional_number(value, r.dry)) throw bad();
                } else if (key == "cost") {
                    if (!optional_number(value, r.cost)) throw bad();
                } else if (key == "funds") {
                    if (!optional_number(value, r.funds)) throw bad();
                } else if (key == "parts") {
                    if (!count(value, r.parts)) throw bad();
                } else if (key == "crew") {
                    if (!count(value, r.crew)) throw bad();
                } else if (key == "seats") {
                    if (!count(value, r.seats)) throw bad();
                } else if (key == "engines") {
                    if (!count(value, r.engines)) throw bad();
                } else if (key == "size") {
                    auto hw = split(value, ',');
                    if (hw.size() != 2 || !optional_number(hw[0], r.height) || !optional_number(hw[1], r.width)) throw bad();
                } else if (key == "dv") {
                    if (value != "pending") throw bad();
                    r.delta_v_pending = true;
                } else if (key == "st") {
                    auto f = split(value, ',');
                    StageReport st;
                    long long stage;
                    if (f.size() < 5 || !integer(f[0], 0, 1000, stage) || !number(f[1], st.delta_v) ||
                        !number(f[2], st.delta_v_vac) || !number(f[3], st.twr) || !number(f[4], st.burn))
                        throw bad();
                    st.stage = static_cast<int>(stage);
                    // A stage without thrust (no engines: decouplers, chutes) has no TWR or burn time: KSP sends 0 for
                    // both, which the tables showed as valid values ("0.00", "0s"). Unknown instead, drawn as "--"
                    // (visual QA SIM-03).
                    if (!(st.twr > 0)) st.twr = std::numeric_limits<double>::quiet_NaN();
                    if (!(st.burn > 0) && !(st.delta_v > 0)) st.burn = std::numeric_limits<double>::quiet_NaN();
                    for (size_t i = 5; i < f.size(); ++i) {
                        const size_t colon = f[i].find(':');
                        long long k;
                        if (colon == std::string::npos || colon == 0 || !integer(f[i].substr(colon + 1), 0, 100000, k))
                            throw bad();
                        auto kind = percent_decode(f[i].substr(0, colon));
                        if (!kind) throw bad();
                        st.events.push_back({*kind, static_cast<int>(k)});
                    }
                    r.stages.push_back(std::move(st));
                } else if (key == "editor") {
                    auto f = split(value, ',');
                    if (f.size() != 2 || r.has_editor) throw bad();
                    if (f[0] != "construction" && f[0] != "actions" && f[0] != "crew" && f[0] != "cargo") throw bad();
                    auto selected = percent_decode(f[1]);
                    if (!selected) throw bad();
                    r.has_editor = true;
                    r.editor_mode = f[0];
                    r.selected_group = *selected;
                } else if (key == "ac" || key == "seat" || key == "inv" || key == "cargo" || key == "sp") {
                    auto f = split(value, ',');
                    auto text_at = [&](size_t i) {
                        if (i >= f.size()) throw bad();
                        auto t = percent_decode(f[i]);
                        if (!t) throw bad();
                        return *t;
                    };
                    auto int_at = [&](size_t i) {
                        long long v;
                        if (i >= f.size() || !integer(f[i], 0, 1000000, v)) throw bad();
                        return static_cast<int>(v);
                    };
                    auto num_at = [&](size_t i) {
                        std::optional<double> v;
                        if (i >= f.size() || !optional_number(f[i], v)) throw bad();
                        return v;
                    };
                    if (key == "ac") {
                        if (f.size() != 3) throw bad();
                        r.actions.push_back({text_at(0), text_at(1), text_at(2)});
                    } else if (key == "seat") {
                        if (f.size() != 6) throw bad();
                        r.manifest.push_back({text_at(0), text_at(1), text_at(3), text_at(4), int_at(2), int_at(5)});
                    } else if (key == "inv") {
                        if (f.size() != 7) throw bad();
                        r.inventories.push_back({text_at(0), text_at(1), int_at(2), num_at(3), num_at(4), num_at(5), num_at(6)});
                    } else if (key == "cargo") {
                        if (f.size() != 6) throw bad();
                        r.cargo.push_back({text_at(0), text_at(2), int_at(1), int_at(3), num_at(4), num_at(5)});
                    } else {
                        if (f.size() != 4) throw bad();
                        stage_items.push_back({int_at(0), {text_at(1), text_at(2), int_at(3)}});
                    }
                } else if (key == "kasl") {
                    // stage:dv pairs, matched to the st= lines once the whole report is read
                    for (const std::string& pair : split(value, ',')) {
                        const size_t colon = pair.find(':');
                        long long stage;
                        double v;
                        if (colon == std::string::npos || !integer(pair.substr(0, colon), 0, 1000, stage) ||
                            !number(pair.substr(colon + 1), v))
                            throw bad();
                        kasl.emplace_back(static_cast<int>(stage), v);
                    }
                    r.has_kerbin_asl = true;
                }
                // anything else: a field or line kind of a later phase (chk=, lim=), ignored
            }
        }
        if (!header) throw Fail{"no version field"};
        for (const auto& item : stage_items) {
            auto stage = std::find_if(r.stages.begin(), r.stages.end(), [&](const StageReport& st) { return st.stage == item.first; });
            if (stage == r.stages.end()) throw Fail{"stage item without a stage"};
            stage->items.push_back(item.second);
        }
        for (const auto& cargo : r.cargo)
            if (std::none_of(r.inventories.begin(), r.inventories.end(), [&](const EditorInventory& i) { return i.key == cargo.inventory; }))
                throw Fail{"cargo without an inventory"};
        for (const auto& [stage, v] : kasl)
            for (auto& st : r.stages)
                if (st.stage == stage) st.delta_v_kerbin_asl = v;
        if (r.delta_v_pending && !r.stages.empty()) throw Fail{"dv=pending together with st= lines"};
    } catch (const Fail& f) {
        if (error) *error = f.what;
        return std::nullopt;
    }
    if (error) error->clear();
    return r;
}

}  // namespace ksphmi
