#include "terrain.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif
#include <sstream>

#include "bodylooks.hpp"
#include "vec.hpp"

namespace ksphmi {
namespace {

std::vector<std::string> split(const std::string& text, char sep) {
    std::vector<std::string> out;
    std::string item;
    std::istringstream in(text);
    while (std::getline(in, item, sep)) out.push_back(item);
    return out;
}

std::string unescape(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const std::string hex = text.substr(i + 1, 2);
            char* end = nullptr;
            const long v = std::strtol(hex.c_str(), &end, 16);
            if (hex.size() == 2 && end == hex.c_str() + 2) {
                out += static_cast<char>(v);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

std::string escape(const std::string& text) {
    static const char* HEX = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '.' || c == '_' || c == '~' || c == '-') out += char(c);
        else out += '%', out += HEX[c >> 4], out += HEX[c & 15];
    }
    return out;
}

std::optional<long> integer(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end = nullptr;
    const long v = std::strtol(text.c_str(), &end, 10);
    if (end != text.c_str() + text.size()) return std::nullopt;
    return v;
}

double wrap180(double lon) {
    lon = std::fmod(lon, 360.0);
    if (lon > 180) lon -= 360;
    if (lon <= -180) lon += 360;
    return lon;
}

/// Deterministic pseudo-random number in [0, 1) from three integers.
double hash01(long a, long b, long c) {
    uint64_t h = 1469598103934665603ull;
    for (long v : {a, b, c}) {
        h ^= uint64_t(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
        h *= 1099511628211ull;
    }
    h ^= h >> 29;
    return double(h % 1000003) / 1000003.0;
}

/// Smooth value noise on a lattice of `cell` degrees, in [-1, 1].
double value_noise(double lat, double lon, double cell, long seed) {
    const double x = lon / cell, y = lat / cell;
    const long i = long(std::floor(x)), j = long(std::floor(y));
    const double fx = x - double(i), fy = y - double(j);
    const double sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
    auto v = [&](long a, long b) { return hash01(a, b, seed) * 2 - 1; };
    const double top = v(i, j) + sx * (v(i + 1, j) - v(i, j)), bottom = v(i, j + 1) + sx * (v(i + 1, j + 1) - v(i, j + 1));
    return top + sy * (bottom - top);
}

/// Rolling ground: five octaves of value noise, metres around zero.
double rolling(double lat, double lon) {
    double h = 0, amplitude = 620, cell = 6.0;
    for (int k = 0; k < 6; ++k, amplitude *= .48, cell *= .47) h += amplitude * value_noise(lat, lon, cell, 100 + k);
    return h;
}

struct Crater {
    double depth = 0;      ///< metres added (negative in the bowl)
    double inside = 0;     ///< 1 inside the biggest crater's rim, 0 outside
};

/// The synthetic craters at three scales: a bowl inside the rim, a raised rim around it.
Crater craters(double lat, double lon) {
    Crater out;
    const double scales[] = {4.2, 1.3, .38};
    for (int s = 0; s < 3; ++s) {
        const double g = scales[s];
        const long ci = long(std::floor(lon / g)), cj = long(std::floor(lat / g));
        for (long di = -1; di <= 1; ++di)
            for (long dj = -1; dj <= 1; ++dj) {
                const long i = ci + di, j = cj + dj;
                if (hash01(i, j, s * 7 + 1) > (s == 0 ? .5 : s == 1 ? .45 : .6)) continue;
                const double cx = (i + .2 + .6 * hash01(i, j, s * 7 + 2)) * g, cy = (j + .2 + .6 * hash01(i, j, s * 7 + 3)) * g;
                const double r = g * (.18 + .22 * hash01(i, j, s * 7 + 4));
                const double d = std::hypot(lon - cx, lat - cy) / r;
                const double depth = std::min(1100.0, r * 3490 * .1);  // a 200 km moon: 3.49 km per degree, depth 1/5 of the radius
                if (d < 1) out.depth -= depth * (1 - d * d) * .9;
                out.depth += depth * .32 * std::exp(-std::pow((d - 1) / .28, 2));
                if (s == 0 && d < 1.05) out.inside = 1;
            }
    }
    return out;
}

}  // namespace

std::optional<TerrainTile> parse_terrain_tile(const std::string& text) {
    const auto words = split(text, ' ');
    if (words.size() < 3 || words[0] != "v1" || words[1] != "tile") return std::nullopt;
    std::map<std::string, std::string> kv;
    for (size_t i = 2; i < words.size(); ++i) {
        const auto eq = words[i].find('=');
        if (eq != std::string::npos) kv[words[i].substr(0, eq)] = words[i].substr(eq + 1);
    }
    TerrainTile t;
    const auto level = integer(kv["level"]), x = integer(kv["x"]), y = integer(kv["y"]), size = integer(kv["size"]);
    if (!level || !x || !y || !size || *level < 0 || *level > TERRAIN_MAX_LEVEL || *size < 1 || *size > 512) return std::nullopt;
    if (*x < 0 || *y < 0 || *x >= (2L << *level) || *y >= (1L << *level)) return std::nullopt;
    t.body = unescape(kv["body"]);
    t.level = int(*level), t.x = int(*x), t.y = int(*y), t.size = int(*size);
    char* end = nullptr;
    t.sig = uint32_t(std::strtoul(kv["sig"].c_str(), &end, 16));
    t.ocean = kv["ocean"] == "1";
    const size_t n = size_t(t.size) * size_t(t.size);
    const auto heights = base64_decode(kv["heights"]);
    const auto colors = base64_decode(kv["colors"]);
    const auto biome = base64_decode(kv["biome"]);
    if (!heights || heights->size() != 2 * n || !colors || colors->size() != 3 * n || !biome || biome->size() != n)
        return std::nullopt;
    t.heights.resize(n);
    for (size_t k = 0; k < n; ++k)
        t.heights[k] = int16_t(uint16_t((*heights)[2 * k]) | uint16_t((*heights)[2 * k + 1]) << 8);
    t.rgb = *colors;
    t.has_color = std::any_of(t.rgb.begin(), t.rgb.end(), [](uint8_t c) { return c != 0; });
    if (!kv["biomes"].empty())
        for (const auto& name : split(kv["biomes"], ',')) t.biomes.push_back(unescape(name));
    t.biome = *biome;
    for (uint8_t& b : t.biome)
        if (b != 255 && b >= t.biomes.size()) b = 255;
    return t;
}

bool terrain_tile_pending(const std::string& text) { return text.rfind("v1 pending", 0) == 0; }

double tile_span(int level) { return 180.0 / double(1L << level); }

GeoWindow descent_window(const std::vector<DescentSample>& path, std::optional<double> mj_lat,
                         std::optional<double> mj_lon, double aspect, double radius, double min_km) {
    GeoWindow w;
    if (path.empty()) return w;
    aspect = std::max(.5, std::min(8.0, aspect));
    const double lon0 = path.front().lon;
    auto unwrap = [&](double lon) { return lon0 + wrap180(lon - lon0); };
    double lat_min = 90, lat_max = -90, lon_min = 1e9, lon_max = -1e9;
    auto add = [&](double lat, double lon) {
        lat_min = std::min(lat_min, lat), lat_max = std::max(lat_max, lat);
        lon_min = std::min(lon_min, unwrap(lon)), lon_max = std::max(lon_max, unwrap(lon));
    };
    for (const DescentSample& p : path) add(p.lat, p.lon);
    if (mj_lat && mj_lon) add(*mj_lat, *mj_lon);
    const double mid_lat = (lat_min + lat_max) / 2, mid_lon = (lon_min + lon_max) / 2;
    const double coslat = std::max(.05, std::cos(std::round(mid_lat * 2) / 2 * PI / 180));
    const double km_per_degree = std::max(1.0, radius) * PI / 180 / 1000;
    // The width in degrees of a great circle, then the longitudes it spans at this latitude.
    double width = std::max({(lon_max - lon_min) * coslat * 1.35, (lat_max - lat_min) * 1.35 * aspect,
                             min_km / km_per_degree, 1e-3});
    width = std::min(180.0, std::pow(1.25, std::ceil(std::log(width) / std::log(1.25))));
    const double step = width / 40;
    w.lon_span = std::min(360.0, width / coslat);
    w.lat_span = std::min(170.0, width / aspect);
    w.clon = std::round(mid_lon / (step / coslat)) * (step / coslat);
    w.clat = std::round(mid_lat / step) * step;
    w.clat = std::max(-90 + w.lat_span / 2, std::min(90 - w.lat_span / 2, w.clat));
    return w;
}

int terrain_level(const GeoWindow& w) {
    const double want = std::max(1e-6, w.lon_span / 2);
    const int level = int(std::lround(std::log2(180 / want)));
    return std::max(0, std::min(TERRAIN_MAX_LEVEL, level));
}

std::vector<TileId> tiles_covering(const GeoWindow& w, int level) {
    const double s = tile_span(level);
    const long cols = 2L << level, rows = 1L << level;
    const long x0 = long(std::floor((w.clon - w.lon_span / 2 + 180) / s)), x1 = long(std::floor((w.clon + w.lon_span / 2 + 180) / s));
    const long y0 = std::max(0L, long(std::floor((90 - (w.clat + w.lat_span / 2)) / s)));
    const long y1 = std::min(rows - 1, long(std::floor((90 - (w.clat - w.lat_span / 2)) / s)));
    std::vector<std::pair<double, TileId>> found;
    for (long x = x0; x <= x1 && x - x0 < cols; ++x)
        for (long y = y0; y <= y1; ++y) {
            const double cx = -180 + (x + .5) * s, cy = 90 - (y + .5) * s;
            const double d = std::hypot(cx - w.clon, cy - w.clat);
            found.push_back({d, TileId{level, int(((x % cols) + cols) % cols), int(y)}});
        }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<TileId> out;
    for (const auto& f : found)
        if (std::find(out.begin(), out.end(), f.second) == out.end()) out.push_back(f.second);
    return out;
}

std::optional<TerrainSet::Sample> TerrainSet::at(double lat, double lon, int max_level) const {
    if (tiles.empty()) return std::nullopt;
    lat = std::max(-90.0, std::min(90.0, lat));
    lon = wrap180(lon);
    for (int level = std::min(max_level, TERRAIN_MAX_LEVEL); level >= 0; --level) {
        auto first = tiles.lower_bound(TileId{level, 0, 0});
        if (first == tiles.end() || first->first.level != level) continue;
        const int size = first->second->size;
        const long cols = (2L << level) * size, rows = (1L << level) * size;
        const double cell = tile_span(level) / size;
        const double fx = (lon + 180) / cell - .5, fy = (90 - lat) / cell - .5;
        const long i0 = long(std::floor(fx)), j0 = long(std::floor(fy));
        const double tx = fx - double(i0), ty = fy - double(j0);
        const TerrainTile* corner[4] = {};
        size_t index[4] = {};
        bool ok = true;
        const TerrainTile* last = nullptr;
        TileId last_id{-1, 0, 0};
        for (int k = 0; k < 4 && ok; ++k) {
            const long gi = (((i0 + (k & 1)) % cols) + cols) % cols;
            const long gj = std::max(0L, std::min(rows - 1, j0 + (k >> 1)));
            const TileId id{level, int(gi / size), int(gj / size)};
            if (!(id == last_id)) {
                const auto it = tiles.find(id);
                last = it == tiles.end() || it->second->size != size ? nullptr : it->second.get();
                last_id = id;
            }
            corner[k] = last;
            index[k] = size_t(gj % size) * size_t(size) + size_t(gi % size);
        }
        // At the edge of the tiles held, the cells present stand in for the missing ones (half a cell at most).
        double wgt[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
        double held = 0;
        for (int k = 0; k < 4; ++k) held += corner[k] ? wgt[k] : 0;
        const int near_corner = (tx < .5 ? 0 : 1) + (ty < .5 ? 0 : 2);
        if (!corner[near_corner] || held <= 0) ok = false;
        if (!ok) continue;
        for (int k = 0; k < 4; ++k) wgt[k] = corner[k] ? wgt[k] / held : 0;
        for (int k = 0; k < 4; ++k)
            if (!corner[k]) corner[k] = corner[near_corner], index[k] = index[near_corner];
        Sample s;
        s.level = level;
        double r = 0, g = 0, b = 0;
        s.color = true;
        for (int k = 0; k < 4; ++k) {
            s.height += wgt[k] * corner[k]->heights[index[k]];
            r += wgt[k] * corner[k]->rgb[3 * index[k]];
            g += wgt[k] * corner[k]->rgb[3 * index[k] + 1];
            b += wgt[k] * corner[k]->rgb[3 * index[k] + 2];
            s.color = s.color && corner[k]->has_color;
        }
        s.r = uint8_t(std::lround(r)), s.g = uint8_t(std::lround(g)), s.b = uint8_t(std::lround(b));
        const uint8_t bi = corner[near_corner]->biome[index[near_corner]];
        if (bi != 255) s.biome = &corner[near_corner]->biomes[bi];
        return s;
    }
    return std::nullopt;
}

bool TerrainSet::ocean() const {
    for (const auto& t : tiles)
        if (t.second->ocean) return true;
    return false;
}

std::string terrain_cache_dir() {
    if (const char* dir = std::getenv("KSPHMI_TERRAIN_CACHE")) return dir;
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) return std::string(xdg) + "/ksphmi/terrain";
    if (const char* home = std::getenv("HOME"); home && *home) return std::string(home) + "/.cache/ksphmi/terrain";
    return "";
}

std::string terrain_cache_file(const std::string& dir, const std::string& body, uint32_t sig, const TileId& id) {
    char hex[16];
    std::snprintf(hex, sizeof hex, "%08x", unsigned(sig));
    return dir + "/" + escape(body) + "-" + hex + "/" + std::to_string(id.level) + "_" + std::to_string(id.x) + "_" +
           std::to_string(id.y) + ".txt";
}

std::optional<std::string> terrain_load(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    std::string out = text.str();
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

bool terrain_save(const std::string& file, const std::string& text) {
    for (size_t slash = file.find_first_of("/\\", 1); slash != std::string::npos; slash = file.find_first_of("/\\", slash + 1)) {
        const std::string dir = file.substr(0, slash);
#ifdef _WIN32
        _mkdir(dir.c_str());
#else
        mkdir(dir.c_str(), 0755);
#endif
    }
    const std::string part = file + ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text << '\n';
        if (!out) return false;
    }
    return std::rename(part.c_str(), file.c_str()) == 0;
}

double demo_terrain_height(double lat, double lon) {
    return 1650 + rolling(lat, lon) + craters(lat, lon).depth;
}

TerrainTile demo_terrain_tile(const std::string& body, int level, int x, int y, int size) {
    TerrainTile t;
    t.body = body, t.level = level, t.x = x, t.y = y, t.size = size, t.sig = 0xdec0de01u;
    const size_t n = size_t(size) * size_t(size);
    t.heights.resize(n), t.rgb.resize(3 * n), t.biome.resize(n);
    t.biomes = {"Midlands", "Midland Craters", "Highlands"};
    t.has_color = true;
    const double cell = tile_span(level) / size;
    for (int j = 0; j < size; ++j)
        for (int i = 0; i < size; ++i) {
            const double lat = 90 - (y * size + j + .5) * cell, lon = -180 + (x * size + i + .5) * cell;
            const Crater c = craters(lat, lon);
            const double h = demo_terrain_height(lat, lon);
            const size_t k = size_t(j) * size_t(size) + size_t(i);
            t.heights[k] = int16_t(std::lround(std::max(-32768.0, std::min(32767.0, h))));
            // Regolith: grey, lighter on the highlands, darker on crater floors, a faint warm/cool mottle.
            const double light = std::max(0.0, std::min(1.0, .45 + (h - 1650) / 3200 + .07 * value_noise(lat, lon, .9, 7) +
                                                           .1 * value_noise(lat, lon, 5, 8)));
            const double v = 88 + 80 * light - (c.inside > 0 ? 10 : 0);
            t.rgb[3 * k] = uint8_t(std::max(0.0, std::min(255.0, v + 4)));
            t.rgb[3 * k + 1] = uint8_t(std::max(0.0, std::min(255.0, v + 2)));
            t.rgb[3 * k + 2] = uint8_t(std::max(0.0, std::min(255.0, v - 3)));
            t.biome[k] = uint8_t(c.inside > 0 ? 1 : h - c.depth > 2000 ? 2 : 0);
        }
    return t;
}

std::shared_ptr<const TerrainSet> demo_terrain(const std::string& body, const GeoWindow& w) {
    auto set = std::make_shared<TerrainSet>();
    set->body = body, set->sig = 0xdec0de01u;
    const int fine = terrain_level(w);
    for (int level : {std::max(0, fine - 2), fine})
        for (const TileId& id : tiles_covering(w, level))
            set->tiles[id] = std::make_shared<const TerrainTile>(demo_terrain_tile(body, id.level, id.x, id.y));
    set->revision = set->tiles.size();
    return set;
}

}  // namespace ksphmi
