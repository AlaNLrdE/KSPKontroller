#include "descent.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>

#include "events.hpp"
#include "model.hpp"

namespace ksphmi {
namespace {

std::optional<double> number(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

std::string unescape(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const std::string hex = text.substr(i + 1, 2);
            char* end = nullptr;
            const long v = std::strtol(hex.c_str(), &end, 16);
            if (end == hex.c_str() + 2) {
                out += static_cast<char>(v);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

std::vector<std::string> split(const std::string& text, char sep) {
    std::vector<std::string> out;
    std::string item;
    std::istringstream in(text);
    while (std::getline(in, item, sep)) out.push_back(item);
    return out;
}

/// The first time on the path where the height over the ground drops to `height` (linear between samples).
std::optional<double> time_at_clearance(const std::vector<DescentSample>& path, double height) {
    for (size_t i = 1; i < path.size(); ++i) {
        const double a = path[i - 1].altitude - path[i - 1].ground, b = path[i].altitude - path[i].ground;
        if (a >= height && b < height) {
            const double k = a - b > 0 ? (a - height) / (a - b) : 0;
            return path[i - 1].time + k * (path[i].time - path[i - 1].time);
        }
    }
    return std::nullopt;
}

/// The first time on the path at `altitude` above sea level, descending.
std::optional<double> time_at_altitude(const std::vector<DescentSample>& path, double altitude) {
    for (size_t i = 1; i < path.size(); ++i) {
        const double a = path[i - 1].altitude, b = path[i].altitude;
        if (a >= altitude && b < altitude) {
            const double k = a - b > 0 ? (a - altitude) / (a - b) : 0;
            return path[i - 1].time + k * (path[i].time - path[i - 1].time);
        }
    }
    return std::nullopt;
}

/// Without the plugin: the conic from now to sea level, evenly in time (inertial ground distance, sea-level ground).
std::optional<Descent> conic_descent(const Snapshot& s) {
    if (!s.orbit_state || !(s.periapsis < 0) || !(s.body_radius > 0)) return std::nullopt;
    const OrbitState& st = *s.orbit_state;
    const auto conic = st.conic();
    if (!conic) return std::nullopt;
    const double R = s.body_radius;
    const double now = anomaly_of(*conic, st.position);
    const auto hit = inbound_anomaly(*conic, R);
    if (!hit) return std::nullopt;
    const auto t = seconds_between(*conic, st.mu, now, *hit);
    if (!t || !(*t > 0) || !std::isfinite(*t)) return std::nullopt;
    Descent d;
    d.impact_in = *t;
    const auto here = unit(st.position);
    constexpr int N = 48;
    for (int i = 0; i <= N; ++i) {
        const double dt = *t * i / N;
        const auto nu = i == N ? hit : anomaly_after(*conic, st.mu, now, dt);
        if (!nu) continue;
        const auto p = conic->position(*nu);
        if (!p || !here) continue;
        const double r = std::sqrt(dot(*p, *p));
        const double angle = std::acos(std::max(-1.0, std::min(1.0, dot(*here, *p) / r)));
        d.profile.push_back({dt, angle * R, r - R, 0, 0, 0});
    }
    if (!d.profile.empty()) d.range = d.profile.back().range;
    const double r_now = R + s.altitude;
    const double v2 = s.surface_speed * s.surface_speed + 2 * st.mu * (1 / R - 1 / r_now);
    if (std::isfinite(v2) && v2 >= 0) d.impact_speed = std::sqrt(v2);
    const double e = conic->eccentricity, p = conic->p;
    if (p > 0) d.impact_down = -std::sqrt(st.mu / p) * e * std::sin(*hit);
    return d;
}

}  // namespace

std::optional<DescentReport> parse_descent(const std::string& text) {
    const auto words = split(text, ' ');
    if (words.size() < 2 || words[0] != "v1" || words[1] == "none") return std::nullopt;
    std::map<std::string, std::string> kv;
    for (size_t i = 1; i < words.size(); ++i) {
        const auto eq = words[i].find('=');
        if (eq == std::string::npos) continue;
        kv[words[i].substr(0, eq)] = words[i].substr(eq + 1);
    }
    auto get = [&](const char* k) { return kv.count(k) ? number(kv[k]) : std::nullopt; };
    DescentReport r;
    const auto in = get("in"), lat = get("lat"), lon = get("lon"), ground = get("ground");
    if (!in || !lat || !lon || !ground || *in < 0) return std::nullopt;
    r.in = *in, r.lat = *lat, r.lon = *lon, r.ground = *ground;
    r.water = kv["water"] == "1";
    r.ocean = kv["ocean"] == "1";
    if (kv.count("biome")) r.biome = unescape(kv["biome"]);
    r.speed = get("speed"), r.down = get("down"), r.radar = get("radar"), r.elevation = get("elevation");
    r.g = get("g"), r.mass = get("mass"), r.thrust = get("thrust"), r.range = get("range");
    r.mj_in = get("mj_in"), r.mj_lat = get("mj_lat"), r.mj_lon = get("mj_lon");
    r.slope = get("slope"), r.depth = get("depth");
    if (kv.count("terrain") && kv["terrain"].size() == 8) {
        char* end = nullptr;
        const unsigned long sig = std::strtoul(kv["terrain"].c_str(), &end, 16);
        if (end == kv["terrain"].c_str() + 8) r.terrain = uint32_t(sig);
    }
    if (kv.count("sites"))
        for (const auto& item : split(kv["sites"], ';')) {
            const auto f = split(item, ':');
            if (f.size() != 4) continue;  // a malformed landmark is left out, never the report
            const auto la = number(f[1]), lo = number(f[2]);
            if (!la || !lo || f[0].empty()) continue;
            r.sites.push_back({f[0], *la, *lo, unescape(f[3])});
        }
    if (kv.count("profile")) {
        const auto points = split(kv["profile"], ';');
        for (size_t i = 0; i < points.size(); ++i) {
            const auto f = split(points[i], ',');
            if (f.size() != 5) return std::nullopt;
            DescentSample p;
            const auto range = number(f[0]), alt = number(f[1]), gr = number(f[2]), la = number(f[3]), lo = number(f[4]);
            if (!range || !alt || !gr || !la || !lo) return std::nullopt;
            p.time = points.size() > 1 ? r.in * double(i) / double(points.size() - 1) : 0;
            p.range = *range, p.altitude = *alt, p.ground = *gr, p.lat = *la, p.lon = *lo;
            r.profile.push_back(p);
        }
    }
    return r;
}

std::string descent_site_name(const Descent& d) {
    if (!d.water || !*d.water) return d.biome;
    std::string lower;
    for (char c : d.biome) lower += char(std::tolower(static_cast<unsigned char>(c)));
    const bool wet = lower.empty() || lower.find("water") != std::string::npos || lower.find("ocean") != std::string::npos ||
                     lower.find("sea") != std::string::npos || lower.find("shore") != std::string::npos ||
                     lower.find("lake") != std::string::npos || lower.find("bay") != std::string::npos;
    if (wet) return d.biome.empty() ? "WATER" : d.biome;
    return "WATER, " + d.biome + " biome";
}

std::string descent_latlon(double lat, double lon) {
    lon = std::fmod(lon, 360.0);
    if (lon > 180) lon -= 360;
    if (lon <= -180) lon += 360;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.2f\xc2\xb0%c %.2f\xc2\xb0%c", std::fabs(lat), lat >= 0 ? 'N' : 'S', std::fabs(lon),
                  lon >= 0 ? 'E' : 'W');
    return buf;
}

int slope_level(double degrees) { return degrees < 10 ? 0 : degrees < 20 ? 1 : 2; }

std::optional<SuicideBurn> suicide_burn(double speed, double thrust, double mass, double g) {
    if (!(speed >= 0) || !(thrust >= 0) || !(mass > 0) || !(g > 0) || !std::isfinite(speed + thrust + mass + g))
        return std::nullopt;
    SuicideBurn b;
    b.twr = thrust / (mass * g);
    b.possible = b.twr > 1;
    if (!b.possible) return b;
    // Falling from height h at speed v(h) and stopping at the ground under full thrust: v(h)^2 = 2 (T/m - g) h, and
    // the impact speed without the burn v^2 = v(h)^2 + 2 g h, so h = m v^2 / 2T.
    b.height = mass * speed * speed / (2 * thrust);
    const double at_burn = speed * std::sqrt(std::max(0.0, 1 - 1 / b.twr));
    b.duration = at_burn / (thrust / mass - g);
    return b;
}

std::optional<Descent> descent(const Snapshot& s, bool active) {
    if (s.state != State::Flight || s.on_ground()) return std::nullopt;
    if (!(s.vertical_speed < (active ? 15.0 : -1.0))) return std::nullopt;
    std::optional<Descent> out;
    const double age = s.descent ? std::max(0.0, s.received - s.descent_at) : 0;
    if (s.descent) {
        const DescentReport& r = *s.descent;
        Descent d;
        d.terrain = true;
        d.impact_in = std::max(0.0, r.in - age);
        d.impact_speed = r.speed, d.impact_down = r.down;
        d.located = true, d.lat = r.lat, d.lon = r.lon, d.ground = r.ground;
        d.water = r.water, d.biome = r.biome;
        d.radar = r.radar, d.range = r.range;
        d.slope = r.slope, d.depth = r.depth;
        d.profile = r.profile;
        for (auto& p : d.profile) p.time -= age;
        if (r.mj_in) d.drag_in = std::max(0.0, *r.mj_in - age), d.drag_lat = r.mj_lat, d.drag_lon = r.mj_lon;
        out = d;
    } else if (!s.descent_known) {
        out = conic_descent(s);
    }
    if (!out) return std::nullopt;
    Descent& d = *out;
    if (s.atmosphere_depth > 0) {
        d.in_atmosphere = true;
        if (s.altitude > s.atmosphere_depth) d.atmosphere_in = time_at_altitude(d.profile, s.atmosphere_depth);
    }
    // The burn: the plugin's thrust and mass (same frame), else the navball's.
    std::optional<double> thrust = s.descent ? s.descent->thrust : std::nullopt;
    std::optional<double> mass = s.descent ? s.descent->mass : std::nullopt;
    if (!thrust && s.nav) thrust = s.nav->thrust;
    if (!mass && s.nav) mass = s.nav->mass;
    std::optional<double> g = s.descent ? s.descent->g : std::nullopt;
    if (!g && s.orbit_state && s.orbit_state->mu > 0) {
        const double r = s.body_radius + d.ground;
        g = s.orbit_state->mu / (r * r);
    }
    if (thrust && mass && g && d.impact_speed && !s.eva()) {
        d.burn = suicide_burn(*d.impact_speed, *thrust, *mass, *g);
        if (d.burn && d.burn->possible) {
            const double clearance = d.radar ? *d.radar : s.altitude - d.ground;
            if (clearance <= d.burn->height) d.burn->in = -1;  // late: burn now
            else d.burn->in = time_at_clearance(d.profile, d.burn->height);
        }
    }
    return out;
}

}  // namespace ksphmi
