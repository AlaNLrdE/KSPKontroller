#include "scansat.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "bodylooks.hpp"  // decode_png, fnv1a_hex
#include "mechjeb.hpp"    // percent_decode

namespace ksphmi {
namespace {

constexpr double PI = 3.14159265358979323846;
constexpr size_t MAX_MAP_BYTES = size_t(64) << 20;  // a PNG of at most 8192 x 8192: more is a malformed reply
constexpr double D2R = PI / 180.0, R2D = 180.0 / PI;

const char* const TYPE_WORDS[SCAN_TYPES] = {"alt_lo",         "alt_hi",    "visual_lo",   "biome",      "anomaly",
                                            "anomaly_detail", "visual_hi", "resource_lo", "resource_hi"};
const char* const TYPE_LABELS[SCAN_TYPES] = {"ALT LO",  "ALT HI",  "VIS LO", "BIOME", "ANOM",
                                             "ANOM ID", "VIS HI", "RES LO", "RES HI"};

std::optional<double> finite(const std::string& text) {
    if (text.empty() || text == "-") return std::nullopt;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) return std::nullopt;
    return v;
}

/// "k=v" words after the first (the record type).
std::vector<std::pair<std::string, std::string>> words(const std::string& line) {
    std::vector<std::pair<std::string, std::string>> out;
    std::istringstream in(line);
    std::string w;
    in >> w;  // the record type
    while (in >> w) {
        const auto eq = w.find('=');
        if (eq != std::string::npos) out.emplace_back(w.substr(0, eq), w.substr(eq + 1));
    }
    return out;
}

std::string text_of(const std::string& v) { return v == "-" ? std::string() : percent_decode(v); }

double number_or(const std::string& v, double fallback) { return finite(v).value_or(fallback); }

std::string escape(const std::string& text) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char b : text) {
        const bool plain = (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '.' ||
                           b == '_' || b == '~' || b == '-';
        if (plain) out += char(b);
        else out += '%', out += hex[b >> 4], out += hex[b & 15];
    }
    return out.empty() ? "-" : out;
}

/// The plugin's numbers (ScansatFormat.N): at most `decimals` decimals, no trailing zeros, no "-0".
std::string num(double v, int decimals) {
    if (!std::isfinite(v)) return "-";
    const double scale = std::pow(10.0, decimals);
    double r = std::round(v * scale) / scale + 0.0;
    if (r == 0) r = 0;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, r);
    std::string s = buf;
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}

double wrap180(double lon) { return std::fmod(std::fmod(lon + 180.0, 360.0) + 360.0, 360.0) - 180.0; }

/// C#'s % on doubles: the sign of the dividend (std::fmod), as SCANsat's normalisations use it.
double cs_mod(double a, double b) { return std::fmod(a, b); }

}  // namespace

const char* scan_type_word(ScanType t) { return TYPE_WORDS[static_cast<int>(t)]; }
const char* scan_type_label(ScanType t) { return TYPE_LABELS[static_cast<int>(t)]; }

uint32_t parse_scan_types(const std::string& list) {
    uint32_t bits = 0;
    std::string w;
    std::istringstream in(list);
    while (std::getline(in, w, ','))
        for (int i = 0; i < SCAN_TYPES; ++i)
            if (w == TYPE_WORDS[i]) bits |= 1u << i;
    return bits;
}

const char* scanner_state_label(ScansatScanner::State s) {
    switch (s) {
        case ScansatScanner::State::Off: return "OFF";
        case ScansatScanner::State::TooLow: return "TOO LOW";
        case ScansatScanner::State::TooHigh: return "TOO HIGH";
        case ScansatScanner::State::Ok: return "SCANNING";
        case ScansatScanner::State::Ideal: return "IDEAL";
        case ScansatScanner::State::Dark: return "NO LIGHT";
    }
    return "";
}

const ScansatWaypoint* ScansatReport::target() const {
    for (const auto& w : waypoints)
        if (w.target) return &w;
    return nullptr;
}

std::optional<ScansatReport> parse_scansat_report(const std::string& text, std::string* error) {
    auto fail = [&](const std::string& why) -> std::optional<ScansatReport> {
        if (error) *error = why;
        return std::nullopt;
    };
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line)) return fail("empty report");
    {
        std::istringstream head(line);
        std::string v, kind;
        if (!(head >> v >> kind) || v != "v1" || kind != "scansat") return fail("not a v1 scansat report");
    }
    ScansatReport r;
    r.coverage.fill(std::nan(""));
    bool state = false;
    for (const auto& [k, v] : words(line)) {
        if (k == "state") {
            state = true;
            if (v == "ok") r.status = ScansatReport::Status::Ok;
            else if (v == "missing") r.status = ScansatReport::Status::Missing;
            else if (v == "nobody") r.status = ScansatReport::Status::NoBody;
            else {
                r.status = ScansatReport::Status::Error;
                r.error = percent_decode(v.rfind("error:", 0) == 0 ? v.substr(6) : v);
            }
        } else if (k == "version") r.version = text_of(v);
        else if (k == "body") r.body = text_of(v);
        else if (k == "ut") r.ut = number_or(v, 0);
    }
    if (!state) return fail("no state");
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream rec(line);
        std::string kind;
        if (!(rec >> kind)) continue;
        const auto ws = words(line);
        auto get = [&](const char* key) -> std::string {
            for (auto it = ws.rbegin(); it != ws.rend(); ++it)
                if (it->first == key) return it->second;
            return "";
        };
        if (kind == "vessel") {
            r.has_vessel = true;
            r.vessel = text_of(get("name"));
            r.lat = number_or(get("lat"), 0), r.lon = number_or(get("lon"), 0), r.alt = number_or(get("alt"), 0);
        } else if (kind == "coverage") {
            for (int i = 0; i < SCAN_TYPES; ++i) r.coverage[size_t(i)] = finite(get(TYPE_WORDS[i])).value_or(std::nan(""));
        } else if (kind == "legend") {
            r.legend_min = number_or(get("min"), 0), r.legend_max = number_or(get("max"), 0);
            r.legend_clamp = finite(get("clamp"));
            std::istringstream cs(get("colors"));
            std::string c;
            r.legend_colors.clear();
            while (std::getline(cs, c, ',')) {
                if (c.size() != 6) continue;
                char* end = nullptr;
                const unsigned long rgb = std::strtoul(c.c_str(), &end, 16);
                if (end == c.c_str() + 6) r.legend_colors.push_back(uint32_t(rgb));
            }
            if (r.legend_colors.size() < 2) r.legend_colors.clear();
        } else if (kind == "resource") {
            ScansatResource x{text_of(get("name")), text_of(get("display"))};
            if (x.display.empty()) x.display = x.name;
            if (!x.name.empty()) r.resources.push_back(x);
        } else if (kind == "scanner") {
            ScansatScanner s;
            s.name = text_of(get("name"));
            s.types = parse_scan_types(get("types"));
            s.fov = number_or(get("fov"), 0), s.min = number_or(get("min"), 0);
            s.best = number_or(get("best"), 0), s.max = number_or(get("max"), 0);
            const std::string st = get("state");
            using S = ScansatScanner::State;
            s.state = st == "too_low" ? S::TooLow : st == "too_high" ? S::TooHigh : st == "ok" ? S::Ok
                    : st == "ideal" ? S::Ideal : st == "dark" ? S::Dark : S::Off;
            s.needs_light = get("light") == "1";
            r.scanners.push_back(s);
        } else if (kind == "anomaly") {
            const auto lat = finite(get("lat")), lon = finite(get("lon"));
            if (!lat || !lon) continue;
            ScansatAnomaly a;
            a.identified = get("state") == "identified";
            a.name = a.identified ? text_of(get("name")) : std::string();
            a.lat = *lat, a.lon = *lon;
            r.anomalies.push_back(a);
        } else if (kind == "waypoint") {
            const auto lat = finite(get("lat")), lon = finite(get("lon"));
            if (!lat || !lon) continue;
            r.waypoints.push_back({text_of(get("name")), *lat, *lon, get("target") == "1"});
        }
    }
    return r;
}

std::optional<ScansatSite> parse_scansat_site(const std::string& text, std::string* error) {
    std::istringstream head(text);
    std::string v, kind;
    if (!(head >> v >> kind) || v != "v1" || kind != "site") {
        if (error) *error = "not a v1 site";
        return std::nullopt;
    }
    ScansatSite s;
    std::string line = text.substr(0, text.find('\n'));
    for (const auto& [k, val] : words(line.substr(line.find("site")))) {
        if (k == "lat") s.lat = number_or(val, 0);
        else if (k == "lon") s.lon = number_or(val, 0);
        else if (k == "covered") s.covered = parse_scan_types(val);
        else if (k == "elevation") s.elevation = finite(val);
        else if (k == "slope") s.slope = finite(val);
        else if (k == "biome") s.biome = text_of(val);
        else if (k == "resource") {
            const auto colon = val.rfind(':');
            if (colon == std::string::npos) continue;
            s.resource = text_of(val.substr(0, colon));
            s.resource_percent = finite(val.substr(colon + 1));
        }
    }
    return s;
}

const char* map_type_word(ScansatMapType t) {
    static const char* const w[] = {"altimetry", "slope", "biome", "visual"};
    return w[static_cast<int>(t)];
}
const char* map_type_label(ScansatMapType t) {
    static const char* const w[] = {"ALTIMETRY", "SLOPE", "BIOME", "VISUAL"};
    return w[static_cast<int>(t)];
}
const char* projection_word(ScansatProjection p) {
    static const char* const w[] = {"rect", "kavrayskiy", "polar"};
    return w[static_cast<int>(p)];
}
const char* projection_label(ScansatProjection p) {
    static const char* const w[] = {"RECT", "KAVRAYSKIY", "POLAR"};
    return w[static_cast<int>(p)];
}

std::string ScansatMapRequest::text() const {
    return "body=" + escape(body) + " type=" + map_type_word(type) + " projection=" + projection_word(projection) +
           " width=" + std::to_string(width) + " height=" + std::to_string(height) + " color=" + (color ? "1" : "0") +
           " resource=" + escape(resource) + " lat=" + num(lat, 3) + " lon=" + num(wrap180(lon), 3) +
           " zoom=" + num(zoom, 2);
}

std::optional<ScansatMapReply> parse_scansat_map_reply(const std::string& text) {
    std::istringstream head(text);
    std::string v, kind;
    if (!(head >> v >> kind) || v != "v1") return std::nullopt;
    ScansatMapReply r;
    const std::string line = text.substr(0, text.find('\n'));
    const auto ws = words(line.substr(3));
    if (kind == "pending") {
        r.kind = ScansatMapReply::Kind::Pending;
        for (const auto& [k, val] : ws)
            if (k == "progress") r.progress = std::clamp(number_or(val, 0), 0.0, 1.0);
        return r;
    }
    if (kind == "none") {
        r.kind = ScansatMapReply::Kind::None;
        for (const auto& [k, val] : ws)
            if (k == "reason") r.reason = text_of(val);
        return r;
    }
    if (kind != "map") return std::nullopt;
    r.kind = ScansatMapReply::Kind::Ready;
    r.scale = 0;
    for (const auto& [k, val] : ws) {
        if (k == "hash") r.hash = val;
        else if (k == "width") r.width = int(number_or(val, 0));
        else if (k == "height") r.height = int(number_or(val, 0));
        else if (k == "bytes") r.bytes = size_t(std::max(0.0, number_or(val, 0)));
        else if (k == "projection") r.projection = val == "polar" ? ScansatProjection::Polar
                                                 : val == "kavrayskiy" ? ScansatProjection::Kavrayskiy
                                                                       : ScansatProjection::Rect;
        else if (k == "scale") r.scale = number_or(val, 0);
        else if (k == "lon_offset") r.lon_offset = number_or(val, 0);
        else if (k == "lat_offset") r.lat_offset = number_or(val, 0);
    }
    if (r.hash.empty() || r.width <= 0 || r.height <= 0 || r.bytes == 0) return std::nullopt;
    if (r.width > 8192 || r.height > 8192 || r.bytes > MAX_MAP_BYTES) return std::nullopt;
    if (!(std::abs(r.lon_offset) <= 720) || !(std::abs(r.lat_offset) <= 720) || r.scale > 1e6) return std::nullopt;
    if (r.scale <= 0) r.scale = r.width / 360.0;  // the whole body, as SCANsat's setSize frames it
    return r;
}

// ------------------------------------------------------------------------------------------- SCANsat's projections
double scansat_project_lon(ScansatProjection p, double lon, double lat) {
    lon = cs_mod(lon + 3600 + 180, 360) - 180;
    lat = cs_mod(lat + 1800 + 90, 180) - 90;
    switch (p) {
        case ScansatProjection::Kavrayskiy: {
            const double lo = D2R * lon, la = D2R * lat;
            return R2D * ((3.0 * lo / 2.0 / PI) * std::sqrt(PI * PI / 3.0 - la * la));
        }
        case ScansatProjection::Polar: {
            const double lo = D2R * lon, la = D2R * lat;
            return R2D * (la < 0 ? 1.3 * std::cos(la) * std::sin(lo) - PI / 2 : 1.3 * std::cos(la) * std::sin(lo) + PI / 2);
        }
        case ScansatProjection::Rect: break;
    }
    return lon;
}

double scansat_project_lat(ScansatProjection p, double lon, double lat) {
    lon = cs_mod(lon + 3600 + 180, 360) - 180;
    lat = cs_mod(lat + 1800 + 90, 180) - 90;
    if (p == ScansatProjection::Polar) {
        const double lo = D2R * lon, la = D2R * lat;
        return R2D * (la < 0 ? 1.3 * std::cos(la) * std::cos(lo) : -1.3 * std::cos(la) * std::cos(lo));
    }
    return lat;
}

namespace {
void fold(double& lon, double& lat) {
    if (lat > 90) lat = 180 - lat, lon += 180;
    else if (lat < -90) lat = -180 - lat, lon += 180;
    lon = cs_mod(lon + 3600 + 180, 360) - 180;
    lat = cs_mod(lat + 1800 + 90, 180) - 90;
}

/// Polar: the inverse azimuthal projection (SCANmap.unprojectLongitude / Latitude); NaN off a disc.
void polar_inverse(double x, double y, double& lon, double& lat) {
    double lo = D2R * x, la = D2R * y, lat0 = PI / 2;
    if (lo < 0) lo += PI / 2, lat0 = -PI / 2;
    else lo -= PI / 2;
    lo /= 1.3, la /= 1.3;
    const double p = std::sqrt(lo * lo + la * la);
    if (p > 1) {
        lon = lat = std::nan("");
        return;
    }
    const double c = std::asin(p);
    if (p < 1e-12) {
        lon = 0, lat = R2D * lat0;
        return;
    }
    lon = std::atan2(lo * std::sin(c), p * std::cos(lat0) * std::cos(c) - la * std::sin(lat0) * std::sin(c));
    lon = cs_mod(R2D * lon + 180, 360) - 180;
    if (lon <= -180) lon = -180;
    lat = R2D * std::asin(std::cos(c) * std::sin(lat0) + (la * std::sin(c) * std::cos(lat0)) / p);
}
}  // namespace

double scansat_unproject_lon(ScansatProjection p, double x, double y) {
    fold(x, y);
    if (p == ScansatProjection::Kavrayskiy) {
        const double lo = D2R * x, la = D2R * y;
        return R2D * (lo / std::sqrt(PI * PI / 3.0 - la * la) * 2.0 * PI / 3.0);
    }
    if (p == ScansatProjection::Polar) {
        double lon, lat;
        polar_inverse(x, y, lon, lat);
        return lon;
    }
    return x;
}

double scansat_unproject_lat(ScansatProjection p, double x, double y) {
    fold(x, y);
    if (p == ScansatProjection::Polar) {
        double lon, lat;
        polar_inverse(x, y, lon, lat);
        return lat;
    }
    return y;
}

bool ScansatMap::to_pixel(double lat, double lon, double& x, double& y) const {
    if (scale <= 0 || width <= 0 || height <= 0) return false;
    const double px = scansat_project_lon(projection, lon, lat), py = scansat_project_lat(projection, lon, lat);
    x = (px + 180 - lon_offset) * scale;
    const double turn = 360 * scale;
    if (projection == ScansatProjection::Rect) {  // the map's left edge may sit anywhere in longitude
        x = std::fmod(x, turn);
        if (x < 0) x += turn;
    }
    y = height - (py + 90 - lat_offset) * scale;
    return x >= 0 && x <= width && y >= 0 && y <= height;
}

bool ScansatMap::to_body(double x, double y, double& lat, double& lon) const {
    if (scale <= 0) return false;
    const double rx = x / scale - 180 + lon_offset, ry = (height - y) / scale - 90 + lat_offset;
    if (projection == ScansatProjection::Rect) {
        lon = wrap180(rx), lat = ry;
        return lat >= -90 && lat <= 90;
    }
    if (projection == ScansatProjection::Kavrayskiy) {
        if (ry < -90 || ry > 90) return false;
        const double la = D2R * ry;
        const double limit = R2D * ((3.0 * PI / 2.0 / PI) * std::sqrt(PI * PI / 3.0 - la * la));  // the shape at lon 180
        if (std::abs(rx) > limit + 1e-9) return false;
    }
    lon = scansat_unproject_lon(projection, rx, ry), lat = scansat_unproject_lat(projection, rx, ry);
    return std::isfinite(lon) && std::isfinite(lat);
}

std::shared_ptr<const ScansatMap> make_scansat_map(const ScansatMapReply& reply, const std::string& request,
                                                   const std::vector<uint8_t>& png, std::string* why) {
    auto fail = [&](const std::string& reason) -> std::shared_ptr<const ScansatMap> {
        if (why) *why = reason;
        return nullptr;
    };
    if (reply.kind != ScansatMapReply::Kind::Ready) return fail("not a finished map");
    if (png.size() != reply.bytes || fnv1a_hex(png) != reply.hash) return fail("the PNG does not match its hash");
    const auto img = decode_png(png);
    if (!img) return fail(png_supported() ? "the PNG does not decode" : "no zlib in this build");
    if (img->width != reply.width || img->height != reply.height) return fail("the PNG's size is not the map's");
    auto m = std::make_shared<ScansatMap>();
    m->request = request, m->hash = reply.hash;
    m->width = img->width, m->height = img->height;
    m->projection = reply.projection;
    m->scale = reply.scale, m->lon_offset = reply.lon_offset, m->lat_offset = reply.lat_offset;
    m->argb.resize(size_t(m->width) * size_t(m->height));
    const int ch = img->channels;
    for (size_t i = 0; i < m->argb.size(); ++i) {
        const uint8_t* p = img->pixels.data() + i * size_t(ch);
        m->argb[i] = 0xff000000u | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
    }
    return m;
}

std::string scansat_target_command(double lat, double lon) {
    return "target.set " + num(std::clamp(lat, -90.0, 90.0), 4) + " " + num(wrap180(lon), 4);
}
std::string scansat_clear_command() { return "target.clear"; }

std::vector<ScansatPoi> scansat_pois(const ScansatReport& r) {
    std::vector<ScansatPoi> out;
    for (const auto& a : r.anomalies)
        if (a.identified) out.push_back({ScansatPoi::Kind::Anomaly, a.name, a.lat, a.lon, true});
    for (const auto& a : r.anomalies)
        if (!a.identified) out.push_back({ScansatPoi::Kind::Anomaly, "", a.lat, a.lon, false});
    for (const auto& w : r.waypoints)
        out.push_back({w.target ? ScansatPoi::Kind::Target : ScansatPoi::Kind::Waypoint, w.name, w.lat, w.lon, true});
    return out;
}

double scansat_arc_degrees(double lat1, double lon1, double lat2, double lon2) {
    const double a = D2R * lat1, b = D2R * lat2, d = D2R * (lon2 - lon1);
    const double c = std::sin(a) * std::sin(b) + std::cos(a) * std::cos(b) * std::cos(d);
    return R2D * std::acos(std::clamp(c, -1.0, 1.0));
}

// ------------------------------------------------------------------------------------------------- the demo
namespace {

/// A value in [0, 1) for a lattice point (integer hash: the same on every machine).
double lattice(int x, int y, int seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xffffff) / double(0x1000000);
}

/// Smooth value noise over the body, `cells` lattice rows pole to pole, wrapping in longitude.
double value_noise(double lat, double lon, int cells, int seed) {
    const double fy = (90 - lat) / 180 * cells, fx = (wrap180(lon) + 180) / 360 * (cells * 2);
    const int y0 = std::clamp(int(std::floor(fy)), 0, cells - 1), x0 = int(std::floor(fx)) % (cells * 2);
    double ty = std::clamp(fy - y0, 0.0, 1.0), tx = fx - std::floor(fx);
    ty = ty * ty * (3 - 2 * ty), tx = tx * tx * (3 - 2 * tx);
    const int x1 = (x0 + 1) % (cells * 2);
    const double a = lattice(x0, y0, seed), b = lattice(x1, y0, seed), c = lattice(x0, y0 + 1, seed),
                 d = lattice(x1, y0 + 1, seed);
    return a * (1 - tx) * (1 - ty) + b * tx * (1 - ty) + c * (1 - tx) * ty + d * tx * ty;
}

/// The demo body's ground, metres (sea at 0): synthetic, never game terrain.
double demo_height(double lat, double lon) {
    static const int cells[] = {3, 6, 12, 24, 48, 96};
    double z = 0, amp = 1, total = 0;
    for (int i = 0; i < 6; ++i) z += amp * value_noise(lat, lon, cells[i], 7 + i), total += amp, amp *= 0.4;
    z /= total;
    z = (z - 0.08 * std::pow(std::abs(lat) / 90, 3) - 0.47) * 16000;
    return z > 0 ? z * 0.6 : z;
}

/// The demo's scanned swaths: ground tracks of a polar orbit, two passes missed.
struct DemoCoverage {
    static constexpr int W = 720, H = 360;
    std::vector<uint8_t> cells = std::vector<uint8_t>(size_t(W) * H, 0);
    DemoCoverage() {
        for (int orbit = 0; orbit < 16; ++orbit) {
            if (orbit == 5 || orbit == 11) continue;
            for (int k = 0; k <= 900; ++k) {
                const double u = 2 * PI * k / 900;
                const double lat = R2D * std::asin(std::sin(82 * D2R) * std::sin(u));
                const double lon = wrap180(R2D * std::atan2(std::cos(82 * D2R) * std::sin(u), std::cos(u)) -
                                           23 * (orbit + k / 900.0) - 40);
                const double half_lon = 6.5 / std::max(0.25, std::cos(lat * D2R)), half_lat = 2.4;
                for (double la = lat - half_lat; la <= lat + half_lat; la += 0.5)
                    for (double lo = -half_lon; lo <= half_lon; lo += 0.5) {
                        const double e = (la - lat) * (la - lat) / (half_lat * half_lat) + lo * lo / (half_lon * half_lon);
                        if (e > 1 || la < -90 || la > 90) continue;
                        const int y = std::clamp(int((90 - la) / 180 * H), 0, H - 1);
                        const int x = std::clamp(int((wrap180(lon + lo) + 180) / 360 * W), 0, W - 1);
                        cells[size_t(y) * W + size_t(x)] = 1;
                    }
            }
        }
    }
    bool covered(double lat, double lon) const {
        const int y = std::clamp(int((90 - lat) / 180 * H), 0, H - 1);
        const int x = std::clamp(int((wrap180(lon) + 180) / 360 * W), 0, W - 1);
        return cells[size_t(y) * W + size_t(x)] != 0;
    }
};

const DemoCoverage& demo_coverage() {
    static const DemoCoverage c;
    return c;
}

/// SCANsat's default altimetry colours (palette "Default", Kerbin's terrain config: -1500 .. 6500, clamp 0).
const uint32_t DEMO_PALETTE[] = {0x35063e, 0x0485d1, 0x4b5d16, 0xffff14, 0xe50000, 0xc20078, 0xffffff};
constexpr double DEMO_MIN = -1500, DEMO_MAX = 6500, DEMO_CLAMP = 0;

uint32_t lerp_rgb(uint32_t a, uint32_t b, double t) {
    auto ch = [&](int s) {
        return uint32_t(std::lround(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t)) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

/// SCANsat's altimetry colour with a clamp: below it from the first to the second colour, above it across the rest.
uint32_t altimetry_rgb(double z) {
    constexpr int n = sizeof DEMO_PALETTE / sizeof DEMO_PALETTE[0];
    if (z <= DEMO_CLAMP) return lerp_rgb(DEMO_PALETTE[0], DEMO_PALETTE[1], std::clamp((z - DEMO_MIN) / (DEMO_CLAMP - DEMO_MIN), 0.0, 1.0));
    const double v = std::clamp((z - DEMO_CLAMP) / (DEMO_MAX - DEMO_CLAMP), 0.0, 1.0) * (n - 3);
    const int i = std::min(int(v), n - 4);
    return lerp_rgb(DEMO_PALETTE[i + 2], DEMO_PALETTE[i + 3], v - i);
}

uint32_t grey(uint32_t rgb) {
    const int g = int(std::lround(0.299 * ((rgb >> 16) & 255) + 0.587 * ((rgb >> 8) & 255) + 0.114 * (rgb & 255)));
    return uint32_t(g) * 0x010101u;
}

}  // namespace

ScansatReport demo_scansat_report() {
    ScansatReport r;
    r.version = "22.1", r.body = "Kerbin", r.ut = 5012345.7;
    r.has_vessel = true, r.vessel = "Scan Sat 1", r.lat = 12.3457, r.lon = -74.5571, r.alt = 312456;
    r.coverage = {100, 100, 87.3, 64.5, 100, 12, 0, 45.7, std::nan("")};
    r.legend_min = DEMO_MIN, r.legend_max = DEMO_MAX, r.legend_clamp = DEMO_CLAMP;
    r.legend_colors.assign(std::begin(DEMO_PALETTE), std::end(DEMO_PALETTE));
    r.resources = {{"Ore", "Ore"}, {"LqdHeavyWater", "Heavy Water"}};
    using S = ScansatScanner::State;
    r.scanners.push_back({"SCAN RADAR Altimetry Sensor", scan_bit(ScanType::AltLo), 5, 5000, 70000, 500000, S::Ideal, false});
    r.scanners.push_back({"SCAN Multispectral Sensor",
                          scan_bit(ScanType::VisualLo) | scan_bit(ScanType::Biome) | scan_bit(ScanType::Anomaly), 4, 5000,
                          250000, 500000, S::Ideal, true});
    r.anomalies = {{"KSC", 0.1023, -74.5751, true}, {"", 20.6735, -146.4224, false}};
    r.waypoints = {{"HMI target", -0.0972, -74.5577, true}, {"Survey Site Alpha", 8.25, -120.5, false}};
    return r;
}

std::shared_ptr<const ScansatMap> demo_scansat_map(const ScansatMapRequest& q) {
    auto m = std::make_shared<ScansatMap>();
    m->request = q.text();
    m->width = std::clamp(q.width, 16, 1440), m->height = std::clamp(q.height, 16, 1440);
    m->projection = q.projection;
    // SCANmap.setSize, MapScale *= zoom and centerAround, as the plugin asks SCANsat to frame it.
    m->scale = m->width / 360.0 * std::max(1.0, q.zoom);
    const double centre_lat = q.zoom <= 1 ? 0.0 : q.lat;
    // SCANmap.centerAround (every projection but orthographic): the centre in plain degrees.
    m->lon_offset = 180 + wrap180(q.lon) - (m->width / m->scale) / 2;
    m->lat_offset = 90 + centre_lat - (m->height / m->scale) / 2;
    m->argb.assign(size_t(m->width) * size_t(m->height), 0xff808080u);
    const DemoCoverage& cov = demo_coverage();
    const double dd = 0.25;  // slope step, degrees
    for (int y = 0; y < m->height; ++y)
        for (int x = 0; x < m->width; ++x) {
            double lat, lon;
            uint32_t& px = m->argb[size_t(y) * size_t(m->width) + size_t(x)];
            if (!m->to_body(x + 0.5, y + 0.5, lat, lon)) {
                px = 0xff000000u;  // off the projection's shape: SCANsat leaves it black
                continue;
            }
            if (!cov.covered(lat, lon)) {
                px = 0xff808080u;  // SCANsat's grey for what is not scanned
                continue;
            }
            const double z = demo_height(lat, lon);
            uint32_t rgb = 0;
            switch (q.type) {
                case ScansatMapType::Altimetry: rgb = altimetry_rgb(z); break;
                case ScansatMapType::Slope: {
                    const double gz = std::hypot(demo_height(lat, lon + dd) - z, demo_height(lat + dd, lon) - z);
                    const double t = std::clamp(gz / 140.0, 0.0, 1.0);
                    rgb = lerp_rgb(0x0d1d2e, 0xe8e8b0, t);
                    break;
                }
                case ScansatMapType::Biome: {
                    static const uint32_t biomes[] = {0x1c3f86, 0x3a7bd5, 0xd8c47a, 0x5f9c3a, 0x2f6b2a, 0x8a7d6b, 0xf2f2f2};
                    const int band = z <= -600 ? 0 : z <= 0 ? 1 : z <= 120 ? 2 : z <= 900 ? 3 : z <= 1800 ? 4 : z <= 3000 ? 5 : 6;
                    rgb = biomes[band];
                    break;
                }
                case ScansatMapType::Visual:
                    rgb = z <= 0 ? lerp_rgb(0x0b2a4a, 0x2f6fa0, std::clamp((z + 1500) / 1500, 0.0, 1.0))
                                 : lerp_rgb(0x4f6b34, 0xbdb6a5, std::clamp(z / 3000, 0.0, 1.0));
                    break;
            }
            if (!q.color) rgb = grey(rgb);
            if (!q.resource.empty() && z > 200 && value_noise(lat, lon, 24, 91) > 0.62)  // SCANsat's resource overlay
                rgb = lerp_rgb(rgb, 0xff00ff, 0.45);
            px = 0xff000000u | rgb;
        }
    // SCANsat's dotted graticule, every 30 degrees.
    for (int y = 0; y < m->height; y += 1)
        for (int x = 0; x < m->width; x += 1) {
            if ((x + y) % 6) continue;
            double lat, lon;
            if (!m->to_body(x + 0.5, y + 0.5, lat, lon)) continue;
            const double step = 1.0 / m->scale * 0.9;
            const double la = std::remainder(lat, 30.0), lo = std::remainder(lon, 30.0);
            if (std::abs(la) < step || std::abs(lo) < step) {
                uint32_t& px = m->argb[size_t(y) * size_t(m->width) + size_t(x)];
                px = 0xff000000u | lerp_rgb(px & 0xffffff, 0xffffff, 0.6);
            }
        }
    std::vector<uint8_t> bytes(m->argb.size() * 4);
    for (size_t i = 0; i < m->argb.size(); ++i)
        for (int k = 0; k < 4; ++k) bytes[i * 4 + size_t(k)] = uint8_t(m->argb[i] >> (8 * k));
    m->hash = fnv1a_hex(bytes);
    return m;
}

ScansatSite demo_scansat_site(double lat, double lon) {
    ScansatSite s;
    s.lat = lat, s.lon = wrap180(lon);
    if (!demo_coverage().covered(lat, s.lon)) return s;
    s.covered = scan_bit(ScanType::AltLo) | scan_bit(ScanType::AltHi) | scan_bit(ScanType::VisualLo) |
                scan_bit(ScanType::Biome) | scan_bit(ScanType::ResourceLo);
    const double z = demo_height(lat, s.lon);
    s.elevation = std::round(std::max(z, 0.0));
    s.slope = std::round(std::clamp(std::hypot(demo_height(lat, s.lon + 0.05) - z, demo_height(lat + 0.05, s.lon) - z) / 30.0,
                                    0.0, 45.0) * 10) / 10;
    s.biome = z <= -600 ? "Deep Water" : z <= 0 ? "Water" : z <= 120 ? "Shores" : z <= 900 ? "Grasslands"
            : z <= 1800 ? "Highlands" : z <= 3000 ? "Mountains" : "Ice Caps";
    s.resource = "Ore";
    s.resource_percent = std::round(value_noise(lat, s.lon, 24, 91) * 800) / 100;
    return s;
}

}  // namespace ksphmi
