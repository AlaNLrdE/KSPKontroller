#include "mapview.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

#include "mechjeb.hpp"  // percent_decode
#include "model.hpp"

namespace ksphmi {
namespace {

constexpr double TWO_PI = 2 * PI;

double wrap_pi(double a) { return std::remainder(a, TWO_PI); }

/// Mean anomaly of true anomaly `nu` (elliptic E - e sin E, hyperbolic e sinh H - H); NaN past the asymptote.
double mean_of(double e, double nu) {
    if (e < 1) {
        const double E = 2 * std::atan2(std::sqrt(1 - e) * std::sin(nu / 2), std::sqrt(1 + e) * std::cos(nu / 2));
        return E - e * std::sin(E);
    }
    const double x = std::sqrt((e - 1) / (e + 1)) * std::tan(nu / 2);
    if (!(std::fabs(x) < 1)) return NAN;
    const double H = 2 * std::atanh(x);
    return e * std::sinh(H) - H;
}

/// True anomaly of mean anomaly `M`.
double true_of(double e, double M) {
    if (e < 1) {
        M = wrap_pi(M);
        double E = e < .8 ? M : (M < 0 ? -PI : PI);
        for (int i = 0; i < 60; ++i) {
            const double step = (E - e * std::sin(E) - M) / (1 - e * std::cos(E));
            E -= step;
            if (std::fabs(step) < 1e-13) break;
        }
        return 2 * std::atan2(std::sqrt(1 + e) * std::sin(E / 2), std::sqrt(1 - e) * std::cos(E / 2));
    }
    double H = std::asinh(M / e);
    for (int i = 0; i < 80; ++i) {
        const double step = (e * std::sinh(H) - H - M) / (e * std::cosh(H) - 1);
        H -= step;
        if (std::fabs(step) < 1e-13) break;
    }
    return 2 * std::atan(std::sqrt((e + 1) / (e - 1)) * std::tanh(H / 2));
}

Vec3 normalized(const Vec3& v, const Vec3& fallback) {
    auto u = unit(v);
    return u ? *u : fallback;
}

/// Rotate `v` about unit `axis` by `angle` (right-hand rule).
Vec3 rotate_about(const Vec3& v, const Vec3& axis, double angle) {
    const double c = std::cos(angle), s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1 - c));
}

std::optional<double> number(const std::string& s) {
    if (s.empty() || s == "-") return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::optional<Vec3> vector(const std::string& s) {
    double xyz[3];
    size_t from = 0;
    for (int i = 0; i < 3; ++i) {
        const size_t comma = s.find(',', from);
        if ((i < 2) != (comma != std::string::npos)) return std::nullopt;
        auto v = number(s.substr(from, i < 2 ? comma - from : std::string::npos));
        if (!v) return std::nullopt;
        xyz[i] = *v;
        from = comma + 1;
    }
    return Vec3{xyz[0], xyz[1], xyz[2]};
}

/// The words of a line as key=value pairs (later keys win; "body=" appears twice on a body line: the second is the
/// orbit's reference body, so orbit keys are read with `orbit_body`).
struct Words {
    std::string kind;
    std::vector<std::pair<std::string, std::string>> items;
    const std::string* get(const std::string& key, int nth = 0) const {
        for (const auto& [k, v] : items)
            if (k == key && nth-- == 0) return &v;
        return nullptr;
    }
    std::string text(const std::string& key, bool* ok, int nth = 0) const {
        const std::string* v = get(key, nth);
        if (!v) return "";
        bool good = true;
        std::string out = percent_decode(*v, &good);
        if (!good) *ok = false;
        return out;
    }
    std::optional<double> num(const std::string& key) const {
        const std::string* v = get(key);
        return v ? number(*v) : std::nullopt;
    }
    double num_or(const std::string& key, double fallback, bool* ok) const {
        const std::string* v = get(key);
        if (!v || *v == "-") return fallback;
        auto n = number(*v);
        if (!n) *ok = false;
        return n.value_or(fallback);
    }
    Vec3 vec(const std::string& key, const Vec3& fallback, bool* ok) const {
        const std::string* v = get(key);
        if (!v) return fallback;
        auto n = vector(*v);
        if (!n) *ok = false;
        return n.value_or(fallback);
    }
    bool flag(const std::string& key) const {
        const std::string* v = get(key);
        return v && *v == "1";
    }
};

Words split(const std::string& line) {
    Words w;
    std::istringstream in(line);
    std::string word;
    bool first = true;
    while (in >> word) {
        const size_t eq = word.find('=');
        if (first && eq == std::string::npos) {
            w.kind = word;
            first = false;
            continue;
        }
        first = false;
        if (eq == std::string::npos) continue;
        w.items.emplace_back(word.substr(0, eq), word.substr(eq + 1));
    }
    return w;
}

/// The ORBIT words of a line (sma= present); `body_nth` = which body= word is the orbit's.
std::optional<MapOrbit> orbit_of(const Words& w, int body_nth, bool* ok) {
    if (!w.get("sma")) return std::nullopt;
    MapOrbit o;
    o.body = w.text("body", ok, body_nth);
    o.sma = w.num_or("sma", 0, ok);
    o.ecc = w.num_or("ecc", 0, ok);
    o.inc = w.num_or("inc", 0, ok);
    o.lan = w.num_or("lan", 0, ok);
    o.argpe = w.num_or("argpe", 0, ok);
    o.mna = w.num_or("mna", 0, ok);
    o.epoch = w.num_or("epoch", 0, ok);
    o.p = w.vec("p", o.p, ok);
    o.q = w.vec("q", o.q, ok);
    return o;
}

MapCamera camera_of(const Words& w, bool* ok) {
    MapCamera c;
    c.focus = w.text("focus", ok);
    if (const std::string* k = w.get("kind")) c.kind = *k;
    c.map = w.flag("map");
    if (const std::string* f = w.get("framing")) c.framing = *f == "map";
    c.fov = w.num_or("fov", 60, ok);
    c.distance = w.num_or("distance", 0, ok);
    c.heading = w.num_or("hdg", 0, ok);
    c.pitch = w.num_or("pitch", 0, ok);
    c.pivot = w.vec("pivot", {}, ok);
    c.eye = w.vec("eye", {}, ok);
    c.forward = normalized(w.vec("fwd", c.forward, ok), {1, 0, 0});
    c.up = normalized(w.vec("up", c.up, ok), {0, 0, 1});
    if (!(c.fov > 1 && c.fov < 179)) c.fov = 60;
    return c;
}

std::vector<MapRgb> colors_of(const std::string& list) {
    std::vector<MapRgb> out;
    std::istringstream in(list);
    std::string item;
    while (std::getline(in, item, ','))
        if (!item.empty()) out.push_back(map_rgb(item));
    return out;
}

/// fade=LOWER,UPPER (OrbitRendererBase lower/upperCamVsSmaRatio); absent or malformed: the defaults stay.
void fade_of(const Words& w, double* lower, double* upper) {
    const std::string* v = w.get("fade");
    if (!v) return;
    const size_t comma = v->find(',');
    if (comma == std::string::npos) return;
    const auto lo = number(v->substr(0, comma)), hi = number(v->substr(comma + 1));
    if (lo && hi && *lo >= 0 && *hi > *lo) *lower = *lo, *upper = *hi;
}

}  // namespace

MapRgb map_rgb(const std::string& hex) {
    if (hex.size() != 6) return {};
    char* end = nullptr;
    const unsigned long v = std::strtoul(hex.c_str(), &end, 16);
    if (*end) return {};
    return {uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
}

// ------------------------------------------------------------------------------------------------ orbits
bool MapOrbit::usable() const {
    return std::isfinite(sma) && sma != 0 && std::isfinite(ecc) && ecc >= 0 && std::fabs(ecc - 1) > 1e-9 &&
           (ecc < 1) == (sma > 0) && p.finite() && q.finite() && semi_latus() > 0;
}

std::optional<double> MapOrbit::apoapsis() const {
    if (!(ecc < 1) || !(sma > 0)) return std::nullopt;
    return sma * (1 + ecc);
}

std::optional<double> MapOrbit::period(double mu) const {
    if (!usable() || ecc >= 1 || !(mu > 0)) return std::nullopt;
    return TWO_PI * std::sqrt(sma * sma * sma / mu);
}

std::optional<double> MapOrbit::anomaly_at(double mu, double ut) const {
    if (!usable() || !(mu > 0) || !std::isfinite(ut)) return std::nullopt;
    const double n = std::sqrt(mu / std::fabs(sma * sma * sma));
    const double nu = true_of(ecc, mna + n * (ut - epoch));
    if (!std::isfinite(nu)) return std::nullopt;
    return nu;
}

std::optional<Vec3> MapOrbit::at(double nu) const {
    const double d = 1 + ecc * std::cos(nu);
    if (!(d > 1e-9)) return std::nullopt;
    const double r = semi_latus() / d;
    return (p * std::cos(nu) + q * std::sin(nu)) * r;
}

std::optional<Vec3> MapOrbit::position(double mu, double ut) const {
    auto nu = anomaly_at(mu, ut);
    if (!nu) return std::nullopt;
    return at(*nu);
}

std::optional<double> MapOrbit::time_of(double mu, double nu, double after) const {
    if (!usable() || !(mu > 0)) return std::nullopt;
    const double n = std::sqrt(mu / std::fabs(sma * sma * sma));
    const double m = mean_of(ecc, nu);
    if (!std::isfinite(m)) return std::nullopt;
    if (ecc < 1) {
        const double now = mna + n * (after - epoch);
        double dm = std::fmod(m - now, TWO_PI);
        if (dm < 0) dm += TWO_PI;
        return after + dm / n;
    }
    const double t = epoch + (m - mna) / n;
    if (t < after - 1e-6) return std::nullopt;
    return t;
}

double MapPatch::ghost_ut(double mu) const {
    if (!orbit.usable() || !(mu > 0)) return start;
    if (orbit.ecc >= 1) {  // an open conic passes its periapsis once (before the start when it is already past it)
        const double n = std::sqrt(mu / std::fabs(orbit.sma * orbit.sma * orbit.sma));
        const double t = orbit.epoch - orbit.mna / n;
        return std::isfinite(t) ? t : start;
    }
    auto t = orbit.time_of(mu, 0, start);
    if (!t) return start;
    if (to != "final" && end && *t > *end)
        if (auto period = orbit.period(mu)) *t -= *period;
    return *t;
}

std::optional<MapOrbit> MapOrbit::from_state(const std::string& body, double mu, const Vec3& r, const Vec3& v, double ut) {
    const double rn = std::sqrt(dot(r, r)), v2 = dot(v, v);
    if (!(rn > 0) || !(mu > 0) || !r.finite() || !v.finite()) return std::nullopt;
    const Vec3 h = cross(r, v);
    const auto hn = unit(h);
    if (!hn) return std::nullopt;
    const Vec3 ev = (r * (v2 - mu / rn) - v * dot(r, v)) * (1 / mu);
    MapOrbit o;
    o.body = body;
    o.ecc = std::sqrt(dot(ev, ev));
    const double energy = v2 / 2 - mu / rn;
    if (std::fabs(energy) < 1e-12) return std::nullopt;  // parabolic
    o.sma = -mu / (2 * energy);
    o.p = o.ecc > 1e-9 ? normalized(ev, {1, 0, 0}) : normalized(r, {1, 0, 0});
    o.q = cross(*hn, o.p);
    o.inc = std::acos(std::clamp(hn->z, -1.0, 1.0)) * 180 / PI;
    const Vec3 node = cross({0, 0, 1}, h);
    o.lan = std::sqrt(dot(node, node)) > 1e-9 ? std::atan2(node.y, node.x) * 180 / PI : 0;
    const double nu = std::atan2(dot(r, o.q), dot(r, o.p));
    o.mna = mean_of(o.ecc, nu);
    o.epoch = ut;
    if (!std::isfinite(o.mna) || !o.usable()) return std::nullopt;
    return o;
}

// ------------------------------------------------------------------------------------------------ report
Vec3 MapBody::surface(double lat, double lon, double dt) const {
    Vec3 a, b;
    axes(dt, &a, &b);
    return (a * std::cos(lon) + b * std::sin(lon)) * std::cos(lat) + north * std::sin(lat);
}

void MapBody::axes(double dt, Vec3* a, Vec3* b) const {
    const Vec3 axis = normalized(cross(lon0, lon90), north);
    const double turn = spin * dt;
    *a = rotate_about(lon0, axis, turn);
    *b = rotate_about(lon90, axis, turn);
}

const MapBody* MapReport::body(const std::string& name) const {
    const int i = body_index(name);
    return i >= 0 ? &bodies[size_t(i)] : nullptr;
}

int MapReport::body_index(const std::string& name) const {
    for (size_t i = 0; i < bodies.size(); ++i)
        if (bodies[i].name == name) return int(i);
    return -1;
}

const MapVessel* MapReport::active() const {
    for (const MapVessel& v : vessels)
        if (v.active) return &v;
    return nullptr;
}

const MapVessel* MapReport::target_vessel() const {
    for (const MapVessel& v : vessels)
        if (v.target) return &v;
    return nullptr;
}

Vec3 MapReport::body_position(int index, double ut) const {
    if (index < 0 || index >= int(bodies.size())) return {};
    const MapBody& b = bodies[size_t(index)];
    if (!b.orbit || b.parent_index < 0 || b.parent_index == index) return b.pos;
    const MapBody& parent = bodies[size_t(b.parent_index)];
    // Depth is bounded by the parse (parents come first or the chain is cut there).
    const auto rel = b.orbit->position(parent.mu, ut);
    if (!rel) return b.pos;
    return body_position(b.parent_index, ut) + *rel;
}

Vec3 MapReport::body_position(const std::string& name, double ut) const { return body_position(body_index(name), ut); }

Vec3 MapReport::vessel_position(const MapVessel& v, double ut) const {
    const int bi = body_index(v.body);
    const Vec3 centre = body_position(bi, ut);
    if (bi < 0) return v.pos;
    const MapBody& b = bodies[size_t(bi)];
    if (v.fixed || !v.orbit) {
        const Vec3 axis = normalized(cross(b.lon0, b.lon90), b.north);
        return centre + rotate_about(v.pos, axis, b.spin * (ut - this->ut));
    }
    const auto rel = v.orbit->position(b.mu, ut);
    return centre + (rel ? *rel : v.pos);
}

std::optional<Vec3> MapReport::site_position(const MapSite& x, double t) const {
    const int bi = body_index(x.body);
    if (bi < 0) return std::nullopt;
    const MapBody& b = bodies[size_t(bi)];
    return body_position(bi, t) + b.surface(x.lat * PI / 180, x.lon * PI / 180, t - ut) * (b.radius + x.alt);
}

std::optional<MapReport> parse_map_report(const std::string& text, std::string* why) {
    auto fail = [&](const std::string& reason) -> std::optional<MapReport> {
        if (why) *why = reason;
        return std::nullopt;
    };
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return fail("empty report");
    const Words head = split("head " + line);
    if (!head.get("v") || *head.get("v") != "1") return fail("not format v1");
    MapReport r;
    bool ok = true;
    r.rev = uint32_t(std::max(0.0, head.num_or("rev", 0, &ok)));
    r.ut = head.num_or("ut", 0, &ok);
    r.warp = head.num_or("warp", 1, &ok);
    r.paused = head.flag("paused");
    if (const auto* s = head.get("scene")) r.scene = *s;
    r.sun = head.text("sun", &ok);
    r.filter = int(head.num_or("filter", -1, &ok));
    r.build_ms = head.num_or("build_ms", 0, &ok);
    if (!ok) return fail("bad first line");
    int number_line = 1;
    while (std::getline(in, line)) {
        ++number_line;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        const Words w = split(line);
        ok = true;
        if (w.kind == "colors") {
            if (const auto* p = w.get("patch")) r.patch_colors = colors_of(*p);
            if (const auto* t = w.get("target")) r.target_colors = colors_of(*t);
        } else if (w.kind == "camera") {
            r.camera = camera_of(w, &ok);
        } else if (w.kind == "body") {
            MapBody b;
            b.name = w.text("name", &ok);
            const std::string parent = w.text("parent", &ok);
            b.parent = parent == "-" ? "" : parent;
            b.radius = w.num_or("radius", 0, &ok);
            b.mu = w.num_or("mu", 0, &ok);
            b.soi = w.num_or("soi", 0, &ok);
            b.atmosphere = w.num_or("atmo", 0, &ok);
            if (const auto* c = w.get("color")) b.color = map_rgb(*c);
            b.spin = w.num_or("spin", 0, &ok);
            b.north = normalized(w.vec("north", b.north, &ok), {0, 0, 1});
            b.lon0 = normalized(w.vec("lon0", b.lon0, &ok), {1, 0, 0});
            b.lon90 = normalized(w.vec("lon90", b.lon90, &ok), {0, 1, 0});
            b.u0 = w.num("u0");
            b.u90 = w.num("u90");
            b.pos = w.vec("pos", {}, &ok);
            b.orbit_shown = w.flag("orbit");
            fade_of(w, &b.fade_lower, &b.fade_upper);
            b.orbit = orbit_of(w, 0, &ok);
            if (b.name.empty()) ok = false;
            if (r.bodies.size() < 512) r.bodies.push_back(std::move(b));  // body_position recurses up the chain
        } else if (w.kind == "vessel") {
            MapVessel v;
            v.name = w.text("name", &ok);
            if (const auto* t = w.get("type")) v.type = *t;
            if (const auto* t = w.get("situation")) v.situation = *t;
            v.body = w.text("body", &ok);
            v.active = w.flag("active");
            v.target = w.flag("target");
            v.shown = !w.get("shown") || w.flag("shown");
            v.orbit_shown = w.flag("orbit");
            v.fixed = w.flag("fixed");
            if (const auto* c = w.get("color")) v.color = map_rgb(*c);
            fade_of(w, &v.fade_lower, &v.fade_upper);
            v.pos = w.vec("pos", {}, &ok);
            v.orbit = orbit_of(w, 1, &ok);
            r.vessels.push_back(std::move(v));
        } else if (w.kind == "site") {
            MapSite x;
            if (const auto* k = w.get("kind")) x.kind = *k;
            const std::string icon = w.text("icon", &ok);
            x.icon = icon == "-" ? "" : icon;
            x.name = w.text("name", &ok);
            x.body = w.text("body", &ok);
            x.lat = w.num_or("lat", 0, &ok);
            x.lon = w.num_or("lon", 0, &ok);
            x.alt = w.num_or("alt", 0, &ok);
            if (const auto* c = w.get("color")) x.color = map_rgb(*c);
            x.shown = !w.get("shown") || w.flag("shown");
            x.surface = !w.get("surface") || w.flag("surface");
            r.sites.push_back(std::move(x));
        } else if (w.kind == "patch") {
            MapPatch p;
            p.plan = w.flag("plan");
            p.index = int(w.num_or("i", 0, &ok));
            p.start = w.num_or("start", 0, &ok);
            p.end = w.num("end");
            p.approach = w.num("approach");
            if (const auto* f = w.get("from")) p.from = *f;
            if (const auto* t = w.get("to")) p.to = *t;
            if (const auto* c = w.get("color")) p.color = map_rgb(*c);
            p.dashed = w.flag("dashed");
            auto o = orbit_of(w, 0, &ok);
            if (!o) ok = false;
            else p.orbit = std::move(*o);
            r.patches.push_back(std::move(p));
        } else if (w.kind == "node") {
            MapNode n;
            n.index = int(w.num_or("i", 0, &ok));
            n.ut = w.num_or("ut", 0, &ok);
            n.dv = w.vec("dv", {}, &ok);
            r.nodes.push_back(n);
        } else if (w.kind == "target") {
            if (const auto* k = w.get("kind")) r.target_kind = *k;
            r.target_name = w.text("name", &ok);
        }
        if (!ok) return fail("bad " + (w.kind.empty() ? std::string("line") : w.kind) + " on line " + std::to_string(number_line));
    }
    // Parents by index; a parent must come before its moons (KSP lists the Sun first), so chains always end.
    for (size_t i = 0; i < r.bodies.size(); ++i) {
        const int parent = r.body_index(r.bodies[i].parent);
        r.bodies[i].parent_index = parent >= 0 && size_t(parent) < i ? parent : -1;
    }
    return r;
}

std::optional<MapCamera> parse_map_camera(const std::string& text, double* ut) {
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return std::nullopt;
    const Words head = split("head " + line);
    if (!head.get("v") || *head.get("v") != "1") return std::nullopt;
    bool ok = true;
    if (ut) *ut = head.num_or("ut", 0, &ok);
    if (!std::getline(in, line)) return std::nullopt;
    const Words w = split(line);
    if (w.kind != "camera") return std::nullopt;
    MapCamera c = camera_of(w, &ok);
    if (!ok) return std::nullopt;
    return c;
}

namespace {
std::shared_ptr<const MapReport>& demo_map_slot() {
    static std::shared_ptr<const MapReport> report = [] {
        auto r = parse_map_report(std::string(demo_map_text()));
        return r ? std::make_shared<const MapReport>(std::move(*r)) : std::make_shared<const MapReport>();
    }();
    return report;
}
}  // namespace

std::shared_ptr<const MapReport> demo_map_report() { return demo_map_slot(); }

bool set_demo_map_text(const std::string& text, std::string* why) {
    auto r = parse_map_report(text, why);
    if (!r) return false;
    demo_map_slot() = std::make_shared<const MapReport>(std::move(*r));
    return true;
}

// ------------------------------------------------------------------------------------------------ kRPC fallback
MapReport map_from_snapshot(const Snapshot& s) {
    MapReport r;
    r.source = "krpc";
    r.ut = s.ut;
    r.warp = s.warp_rate.value_or(1);
    r.scene = "flight";
    if (!s.orbit_state || s.body.empty()) return r;
    // kRPC's body frame is left-handed with y towards the north pole: swapping y and z gives the map's frame.
    auto conv = [](const Vec3& v) { return Vec3{v.x, v.z, v.y}; };
    const OrbitState& st = *s.orbit_state;
    MapBody body;
    body.name = s.body;
    body.radius = s.body_radius;
    body.mu = st.mu;
    body.atmosphere = s.atmosphere_depth;
    body.color = {79, 134, 224};
    r.bodies.push_back(body);
    r.sun = s.body == "Kerbol" || s.body == "Sun" ? s.body : "";
    if (s.sun_direction) r.sun_direction = conv(*s.sun_direction);
    for (const SystemBody& m : s.satellites) {
        MapBody b;
        b.name = m.name;
        b.parent = s.body;
        b.parent_index = 0;
        b.radius = m.radius;
        b.soi = m.soi;
        b.pos = conv(m.position);
        b.color = {155, 155, 155};
        b.orbit_shown = true;
        b.orbit = MapOrbit::from_state(s.body, st.mu, conv(m.position), conv(m.velocity), s.ut);
        r.bodies.push_back(std::move(b));
    }
    MapVessel v;
    v.name = s.vessel;
    v.type = s.vessel_type.empty() ? "ship" : s.vessel_type;
    v.situation = s.situation;
    v.body = s.body;
    v.active = true;
    v.orbit_shown = true;
    v.pos = conv(st.position);
    v.fixed = s.on_ground();
    v.orbit = MapOrbit::from_state(s.body, st.mu, v.pos, conv(st.velocity), s.ut);
    r.patch_colors = {{77, 210, 255}, {255, 161, 58}, {196, 92, 255}};
    if (v.orbit && !v.fixed) {
        MapPatch p;
        p.start = s.ut;
        p.color = r.patch_colors[0];
        p.orbit = *v.orbit;
        r.patches.push_back(p);
    }
    r.vessels.push_back(v);
    if (s.maneuver_orbit) {
        const ManeuverOrbit& m = *s.maneuver_orbit;
        if (auto o = MapOrbit::from_state(s.body, st.mu, conv(m.position), conv(m.velocity), m.ut)) {
            MapPatch p;
            p.plan = true;
            p.start = m.ut;
            p.from = "maneuver";
            p.color = r.patch_colors[1];
            p.dashed = true;
            p.orbit = *o;
            r.patches.push_back(p);
            MapNode n;
            n.ut = m.ut;
            if (s.nav && s.nav->node_dv) n.dv = {*s.nav->node_dv, 0, 0};  // its size only: kRPC gives no split here
            r.nodes.push_back(n);
        }
    }
    if (s.target_orbit) {
        const TargetOrbit& t = *s.target_orbit;
        r.target_name = t.name;
        r.target_kind = t.body ? "body" : "vessel";
        if (!t.body) {
            MapVessel tv;
            tv.name = t.name;
            tv.type = "unknown";
            tv.body = s.body;
            tv.target = true;
            tv.orbit_shown = true;
            tv.color = {255, 90, 215};
            tv.pos = conv(t.position);
            tv.orbit = MapOrbit::from_state(s.body, st.mu, tv.pos, conv(t.velocity), s.ut);
            r.vessels.push_back(std::move(tv));
        }
    }
    return r;
}

// ------------------------------------------------------------------------------------------------ camera
void MapControl::toggle_mode() { set_mode(mode_ == Mode::Follow ? Mode::Free : Mode::Follow); }

void MapControl::set_mode(Mode m) {
    if (m == Mode::Free && mode_ == Mode::Follow) take_over();
    mode_ = m;
}

void MapControl::next_focus() {
    if (mode_ == Mode::Follow) take_over(), mode_ = Mode::Free;
    focus_ = focus_ == Focus::Vessel ? Focus::Body : focus_ == Focus::Body ? Focus::Target : Focus::Vessel;
    fitted_ = false;
}

void MapControl::drag(double dx, double dy, double height) {
    if (mode_ == Mode::Follow) take_over(), mode_ = Mode::Free;
    const double k = PI / std::max(1.0, height);
    yaw_ -= dx * k;
    pitch_ = std::clamp(pitch_ + dy * k, -1.53, 1.53);
}

void MapControl::zoom(double factor) {
    if (!(factor > 0) || !std::isfinite(factor)) return;
    if (mode_ == Mode::Follow) take_over(), mode_ = Mode::Free;
    if (distance_ > 0) distance_ = std::clamp(distance_ / factor, 1e3, 1e13);
}

void MapControl::reset() {
    yaw_ = -1.0, pitch_ = DEFAULT_PITCH;
    fitted_ = false;
}

void MapControl::set_free(double yaw, double pitch, double distance, Focus focus) {
    mode_ = Mode::Free;
    focus_ = focus;
    yaw_ = yaw, pitch_ = std::clamp(pitch, -1.53, 1.53);
    distance_ = distance > 0 ? distance : 0;
    fitted_ = distance > 0;
    fitted_for_.clear();
}

bool MapControl::configure(const std::string& spec) {
    std::vector<std::string> parts;
    std::istringstream in(spec);
    std::string item;
    while (std::getline(in, item, ',')) parts.push_back(item);
    if (parts.empty()) return false;
    if (parts[0] == "follow" && parts.size() == 1) return set_mode(Mode::Follow), true;
    if (parts[0] != "free" || parts.size() > 5) return false;
    double v[3] = {-57.3, DEFAULT_PITCH * 180 / PI, 0};
    for (size_t i = 1; i < parts.size() && i < 4; ++i) {
        auto n = number(parts[i]);
        if (!n) return false;
        v[i - 1] = *n;
    }
    Focus f = Focus::Vessel;
    if (parts.size() == 5) {
        if (parts[4] == "body") f = Focus::Body;
        else if (parts[4] == "target") f = Focus::Target;
        else if (parts[4] != "vessel") return false;
    }
    set_free(v[0] * PI / 180, v[1] * PI / 180, v[2] * 1000, f);
    return true;
}

void MapControl::take_over() {
    // Start FREE from the view on screen: the same eye around the focus it showed.
    if (!have_last_) return;
    const Vec3 offset = last_.eye - last_.pivot;
    const double d = std::sqrt(dot(offset, offset));
    if (!(d > 0)) return;
    distance_ = d;
    pitch_ = std::clamp(std::asin(std::clamp(offset.z / d, -1.0, 1.0)), -1.53, 1.53);
    yaw_ = std::atan2(offset.y, offset.x);
    fitted_ = true;
    fitted_for_.clear();  // keep these angles for whatever the focus is
}

std::pair<Vec3, std::string> MapControl::focus_point(const MapReport& r, double t) const {
    const MapVessel* active = r.active();
    if (focus_ == Focus::Target) {
        if (const MapVessel* tv = r.target_vessel()) return {r.vessel_position(*tv, t), tv->name};
        if (r.target_kind == "body" && r.body(r.target_name)) return {r.body_position(r.target_name, t), r.target_name};
    }
    if (focus_ == Focus::Body || !active) {
        const std::string name = active ? active->body : (r.camera ? r.camera->focus : std::string());
        if (r.body(name)) return {r.body_position(name, t), name};
        if (!r.bodies.empty()) return {r.body_position(0, t), r.bodies[0].name};
        return {{}, ""};
    }
    return {r.vessel_position(*active, t), active->name};
}

MapRgb visible_body_color(const MapRgb& c, const uint8_t* average) {
    double r = c.r, g = c.g, b = c.b;
    if (std::max({r, g, b}) < 8) {
        if (average && std::max({average[0], average[1], average[2]}) >= 8) r = average[0], g = average[1], b = average[2];
        else r = g = b = 150;
    }
    const double lum = .2126 * r + .7152 * g + .0722 * b, want = 90;
    if (lum < want) {
        const double k = want / std::max(lum, 1.0);
        r = std::min(r * k, 255.0), g = std::min(g * k, 255.0), b = std::min(b * k, 255.0);
        // A saturated dark colour cannot reach the luminance by scaling alone: blend towards white for the rest.
        const double now = .2126 * r + .7152 * g + .0722 * b;
        if (now < want) {
            const double t = (want - now) / (255 - now);
            r += (255 - r) * t, g += (255 - g) * t, b += (255 - b) * t;
        }
    }
    auto q = [](double x) { return uint8_t(std::clamp(std::lround(x), 0L, 255L)); };
    return MapRgb{q(r), q(g), q(b)};
}

Point2 pin_clear_of_disc(Point2 tip, double w, double h, Point2 centre, double radius, double u, double top) {
    const double keep = std::min(std::max(radius, 0.0), 4 * u) + .4 * u;  // the protected circle
    const double x0 = tip.first - w / 2, x1 = tip.first + w / 2, y0 = tip.second - h, y1 = tip.second;
    const double nx = std::clamp(centre.first, x0, x1), ny = std::clamp(centre.second, y0, y1);
    if (std::hypot(nx - centre.first, ny - centre.second) >= keep) return tip;
    // Lift: the box's bottom edge (the tip) just above the circle where the box spans it.
    const double dx = std::max(0.0, std::max(x0 - centre.first, centre.first - x1));
    const double above = centre.second - std::sqrt(std::max(0.0, keep * keep - dx * dx)) - .2 * u;
    if (above - h >= top) return Point2{tip.first, std::min(tip.second, above)};
    // No room above: below the circle (the box's top edge under it).
    return Point2{tip.first, centre.second + std::sqrt(std::max(0.0, keep * keep - dx * dx)) + .2 * u + h};
}

double map_fit_distance(const MapReport& r, const std::string& focus_kind, const Vec3& focus, double t, double fov_deg) {
    const double half = std::tan(std::clamp(fov_deg, 10.0, 120.0) * PI / 360);
    double extent = 0;
    auto around = [&](const std::string& body_name, const MapOrbit* orbit) {
        const MapBody* b = r.body(body_name);
        if (!b) return;
        const Vec3 centre = r.body_position(body_name, t);
        const Vec3 off = focus - centre;
        double reach = 3 * b->radius;
        if (orbit) {
            double far = orbit->apoapsis().value_or(orbit->periapsis() * 4);
            if (b->soi > 0) far = std::min(far, b->soi);
            reach = std::max(reach, far);
        }
        extent = std::max(extent, reach + std::sqrt(dot(off, off)));
    };
    const MapVessel* active = r.active();
    if (focus_kind == "vessel" && active) {
        const MapOrbit* o = nullptr;
        for (const MapPatch& p : r.patches)
            if (!p.plan) {
                o = &p.orbit;
                break;
            }
        if (!o && active->orbit) o = &*active->orbit;
        around(active->body, active->fixed ? nullptr : o);
    } else {
        // A body: itself and the orbits of whatever we follow around it.
        for (size_t i = 0; i < r.bodies.size(); ++i) {
            const Vec3 c = r.body_position(int(i), t);
            const Vec3 d = c - focus;
            if (dot(d, d) < 1) around(r.bodies[i].name, active && active->body == r.bodies[i].name && active->orbit ? &*active->orbit : nullptr);
        }
    }
    if (!(extent > 0)) extent = 1e6;
    return extent / half * 1.1;
}

MapPose MapControl::pose(const MapReport& r, double t, const MapCamera* game, double now) {
    MapPose target;
    following_ = mode_ == Mode::Follow && game;
    if (following_) {
        Vec3 pivot = game->pivot;
        // The pivot moves with what it follows; the eye keeps its offset, as KSP's camera does.
        if (game->kind == "vessel")
            for (const MapVessel& v : r.vessels)
                if (v.name == game->focus) {
                    pivot = r.vessel_position(v, t);
                    break;
                }
        if (game->kind == "body" && r.body(game->focus)) pivot = r.body_position(game->focus, t);
        target.pivot = pivot;
        target.fov = game->fov;
        if (game->map) {
            // KSP's map camera: exactly as the game shows it.
            target.eye = pivot + game->eye;
            target.forward = normalized(game->forward, {1, 0, 0});
            target.up = normalized(game->up, {0, 0, 1});
        } else {
            // The game in its flight view (user, 2026-12-05: approaching the Mun, KSP's map framing put the camera
            // 11.7 Mm away and the Mun was a dot under the markers; MAP VIEW must be useful without pressing M):
            // a map of the active vessel's body, the body and the vessel's orbit (up to its SOI) filling the view,
            // seen from the direction KSP's map view would open with (framing=map, plugin 0.19.16.0), else (an older
            // plugin sends the flight camera) from above the vessel's longitude at KSP's map pitch.
            const MapVessel* active = r.active();
            const bool around_body = active && r.body(active->body);
            if (around_body) target.pivot = r.body_position(active->body, t);
            Vec3 dir;
            if (game->framing && dot(game->eye, game->eye) > 0) {
                dir = normalized(game->eye, {1, 0, 0});
                target.forward = normalized(game->forward, dir * -1.0);
                target.up = normalized(game->up, {0, 0, 1});
            } else {
                const double pitch = std::clamp(game->pitch * PI / 180, -1.53, 1.53);
                double yaw = yaw_;
                for (const MapVessel& v : r.vessels)
                    if (v.name == game->focus && r.body(v.body)) {
                        const Vec3 rel = r.vessel_position(v, t) - r.body_position(v.body, t);
                        if (std::hypot(rel.x, rel.y) > 0) yaw = std::atan2(rel.y, rel.x);
                        break;
                    }
                dir = Vec3{std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
                target.forward = dir * -1.0;
                const Vec3 right = normalized(cross(target.forward, {0, 0, 1}), {1, 0, 0});
                target.up = cross(right, target.forward);
            }
            double d = around_body ? map_fit_distance(r, "vessel", target.pivot, t, game->fov) : 0;
            if (!(d > 0)) d = game->framing ? std::sqrt(dot(game->eye, game->eye))
                            : game->distance > 0 ? game->distance * STOCK_SCALED_SPACE : 0;
            if (!(d > 0)) d = map_fit_distance(r, game->kind == "body" ? "body" : "vessel", pivot, t, game->fov);
            d = std::clamp(d, 1e3, 1e13);
            target.eye = target.pivot + dir * d;
        }
    } else {
        const auto [focus, name] = focus_point(r, t);
        if (!fitted_ || fitted_for_ != name) {
            const std::string kind = focus_ == Focus::Body || !r.active() ? "body" : "vessel";
            if (!fitted_) distance_ = map_fit_distance(r, kind, focus, t, 60);
            fitted_ = true;
            fitted_for_ = name;
        }
        const Vec3 dir{std::cos(pitch_) * std::cos(yaw_), std::cos(pitch_) * std::sin(yaw_), std::sin(pitch_)};
        target.pivot = focus;
        target.eye = focus + dir * distance_;
        target.forward = dir * -1.0;
        const Vec3 right = normalized(cross(target.forward, {0, 0, 1}), {1, 0, 0});
        target.up = cross(right, target.forward);
        target.fov = 60;
    }
    // Smooth the followed camera's turns between samples (the pivot itself is never smoothed: it moves with the
    // vessel); a FREE view responds at once.
    if (following_ && have_last_) {
        const double dt = std::clamp(now - last_now_, 0.0, 1.0);
        const double k = 1 - std::exp(-dt / 0.12);
        const Vec3 off0 = last_.eye - last_.pivot, off1 = target.eye - target.pivot;
        const Vec3 off = off0 + (off1 - off0) * k;
        target.eye = target.pivot + off;
        target.forward = normalized(last_.forward + (target.forward - last_.forward) * k, target.forward);
        target.up = normalized(last_.up + (target.up - last_.up) * k, target.up);
        target.fov = last_.fov + (target.fov - last_.fov) * k;
    }
    last_ = target;
    have_last_ = true;
    last_now_ = now;
    return target;
}

// ------------------------------------------------------------------------------------------------ projection
MapProjector::MapProjector(const MapPose& pose, double w, double h, double x0, double y0) {
    eye = pose.eye;
    forward = normalized(pose.forward, {1, 0, 0});
    right = normalized(cross(forward, pose.up), normalized(cross(forward, {0, 0, 1}), {0, 1, 0}));
    up = cross(right, forward);
    f = (h / 2) / std::tan(std::clamp(pose.fov, 5.0, 150.0) * PI / 360);
    cx = x0 + w / 2, cy = y0 + h / 2;
    const Vec3 d = pose.pivot - pose.eye;
    near_plane = std::max(1.0, std::sqrt(dot(d, d)) * 1e-5);
}

std::optional<Point2> MapProjector::project(const Vec3& p, double* depth) const {
    const Vec3 d = p - eye;
    const double z = dot(d, forward);
    if (depth) *depth = z;
    if (!(z > near_plane)) return std::nullopt;
    return Point2{cx + f * dot(d, right) / z, cy - f * dot(d, up) / z};
}

double MapProjector::sphere_radius(const Vec3& center, double radius) const {
    const Vec3 d = center - eye;
    const double D2 = dot(d, d), z = dot(d, forward);
    if (!(D2 > radius * radius) || !(z > near_plane)) return 0;
    return f * radius / std::sqrt(D2 - radius * radius);
}

bool MapProjector::hidden_by(const Vec3& p, const Vec3& center, double radius) const {
    const Vec3 d = p - eye;
    const double L = std::sqrt(dot(d, d));
    if (!(L > 0) || !(radius > 0)) return false;
    const Vec3 u = d * (1 / L);
    const Vec3 m = center - eye;
    const double tca = dot(m, u);
    if (tca < 0) return false;
    const double d2 = dot(m, m) - tca * tca;
    if (d2 > radius * radius) return false;
    const double t0 = tca - std::sqrt(radius * radius - d2);
    return t0 > 0 && t0 < L - radius * 1e-3;
}

}  // namespace ksphmi
