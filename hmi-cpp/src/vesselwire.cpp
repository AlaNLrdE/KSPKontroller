// Colour rules, spin/tilt, engine cones and the centre-of-mass marker ported from Vessel Viewer
// (github.com/linuxgurugamer/VesselViewer, VesselView/VesselViewer.cs):
//   MIT License, Copyright (c) 2014 PeteTimesSix.
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above
//   copyright notice and this permission notice shall be included in all copies or substantial portions of the
//   Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED.
#include "vesselwire.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "config.hpp"

namespace ksphmi {

const char* vessel_mode_name(VesselMode m) {
    switch (m) {
        case VesselMode::Real: return "REAL";
        case VesselMode::Wire: return "WIRE";
        case VesselMode::Fuel: return "FUEL";
        case VesselMode::Heat: return "HEAT";
        case VesselMode::State: return "STATE";
    }
    return "REAL";
}

std::optional<VesselMode> parse_vessel_mode(std::string_view name) {
    for (int i = 0; i < VESSEL_MODES; ++i) {
        const std::string_view want = vessel_mode_name(static_cast<VesselMode>(i));
        if (name.size() == want.size() &&
            std::equal(name.begin(), name.end(), want.begin(),
                       [](char a, char b) { return std::toupper(static_cast<unsigned char>(a)) == b; }))
            return static_cast<VesselMode>(i);
    }
    return std::nullopt;
}

VesselMode step_vessel_mode(VesselMode m, int steps) {
    const int i = ((static_cast<int>(m) + steps) % VESSEL_MODES + VESSEL_MODES) % VESSEL_MODES;
    return static_cast<VesselMode>(i);
}

namespace {

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    if (s.empty()) return out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t end = s.find(sep, start);
        if (end == std::string_view::npos) end = s.size();
        out.push_back(s.substr(start, end - start));
        start = end + 1;
    }
    return out;
}

std::vector<std::string_view> lines(std::string_view text) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view l = text.substr(start, end - start);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.remove_suffix(1);
        if (!l.empty()) out.push_back(l);
        start = end + 1;
    }
    return out;
}

/// A decimal integer (optional minus sign), at most 10 digits.
bool integer(std::string_view s, long long& out) {
    if (s.empty() || s.size() > 11) return false;
    size_t i = 0;
    const bool negative = s[0] == '-';
    if (negative && s.size() == 1) return false;
    long long v = 0;
    for (i = negative ? 1 : 0; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    out = negative ? -v : v;
    return true;
}

/// "key=value" fields of a header line, in order: each must match `keys`.
bool header(std::string_view line, std::initializer_list<const char*> keys, std::vector<long long>& values) {
    auto fields = split(line, ' ');
    if (fields.size() != keys.size() + 1 || fields[0] != "v=1") return false;
    size_t i = 1;
    for (const char* key : keys) {
        const std::string_view k(key);
        long long v;
        if (fields[i].size() <= k.size() + 1 || fields[i].substr(0, k.size()) != k || fields[i][k.size()] != '=' ||
            !integer(fields[i].substr(k.size() + 1), v) || v < 0 || v > 4294967295LL)
            return false;
        values.push_back(v);
        ++i;
    }
    return true;
}

constexpr size_t MAX_POINTS = 400000, MAX_EDGES = 400000;

}  // namespace

std::optional<VesselWire> parse_vessel_wire(std::string_view text) {
    auto ls = lines(text);
    std::vector<long long> h;
    if (ls.empty() || !header(ls[0], {"rev", "parts", "stages"}, h)) return std::nullopt;
    VesselWire w;
    w.revision = static_cast<uint32_t>(h[0]);
    w.stages = static_cast<int>(std::min(h[2], 1000LL));
    const long long count = h[1];
    if (count > 100000) return std::nullopt;
    size_t part_points = 0;  // first point of the current part
    for (size_t i = 1; i < ls.size(); ++i) {
        const std::string_view l = ls[i];
        if (l.size() < 2 || l[1] != '=') continue;
        const std::string_view body = l.substr(2);
        if (l[0] == 'p') {
            auto f = split(body, ',');
            long long stage, root;
            if (f.size() < 2 || !integer(f[0], stage) || !integer(f[1], root) || (root != 0 && root != 1)) return std::nullopt;
            WirePart p;
            p.stage = static_cast<int>(std::clamp(stage, -1000LL, 1000LL));
            p.root = root == 1;
            p.first_edge = static_cast<uint32_t>(w.edges.size());
            w.parts.push_back(p);
            part_points = w.points.size();
            continue;
        }
        if (w.parts.empty()) continue;  // only the header's own lines before the first part
        if (l[0] == 'x') {
            for (std::string_view e : split(body, ',')) {
                auto c = split(e, ':');
                long long x, y, z;
                if (c.size() != 3 || !integer(c[0], x) || !integer(c[1], y) || !integer(c[2], z) ||
                    w.points.size() >= MAX_POINTS)
                    return std::nullopt;
                w.points.push_back({float(x / 100.0), float(y / 100.0), float(z / 100.0)});
            }
        } else if (l[0] == 'e') {
            const size_t available = w.points.size() - part_points;
            for (std::string_view e : split(body, ',')) {
                auto c = split(e, ':');
                long long a, b;
                if (c.size() != 2 || !integer(c[0], a) || !integer(c[1], b) || a < 0 || b < 0 ||
                    size_t(a) >= available || size_t(b) >= available || w.edges.size() >= MAX_EDGES)
                    return std::nullopt;
                w.edges.push_back({uint32_t(part_points + size_t(a)), uint32_t(part_points + size_t(b))});
                ++w.parts.back().edges;
            }
        } else if (l[0] == 'g') {
            auto c = split(body, ':');
            long long v[6];
            if (c.size() != 7 || c[6].size() != 1) return std::nullopt;
            for (int k = 0; k < 6; ++k)
                if (!integer(c[size_t(k)], v[k])) return std::nullopt;
            WireEngine g;
            g.pos = {float(v[0] / 100.0), float(v[1] / 100.0), float(v[2] / 100.0)};
            g.dir = {float(v[3] / 1000.0), float(v[4] / 1000.0), float(v[5] / 1000.0)};
            g.kind = c[6][0];
            w.engines.push_back(g);
        }
    }
    if (static_cast<long long>(w.parts.size()) != count) return std::nullopt;
    if (!w.points.empty()) {
        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f, z0 = 1e30f, z1 = -1e30f;
        for (const Vec3f& p : w.points) {
            x0 = std::min(x0, p[0]), x1 = std::max(x1, p[0]);
            y0 = std::min(y0, p[1]), y1 = std::max(y1, p[1]);
            z0 = std::min(z0, p[2]), z1 = std::max(z1, p[2]);
        }
        w.cx = (x0 + x1) / 2, w.cy = (y0 + y1) / 2, w.cz = (z0 + z1) / 2, w.half_height = (y1 - y0) / 2;
        float r2 = 0;
        for (const Vec3f& p : w.points) {
            const float dx = p[0] - w.cx, dz = p[2] - w.cz;
            r2 = std::max(r2, dx * dx + dz * dz);
        }
        w.radius = std::sqrt(r2);
    }
    return w;
}

bool apply_vessel_wire_state(VesselWire& wire, std::string_view text) {
    auto ls = lines(text);
    std::vector<long long> h;
    if (ls.empty() || !header(ls[0], {"rev", "parts", "engines"}, h) || h[0] != wire.revision ||
        size_t(h[1]) != wire.parts.size() || size_t(h[2]) != wire.engines.size())
        return false;
    std::vector<WirePart> parts = wire.parts;
    std::vector<WireEngine> engines = wire.engines;
    Vec3f com{};
    bool have_s = false, have_g = false, have_c = false;
    for (size_t i = 1; i < ls.size(); ++i) {
        const std::string_view l = ls[i];
        if (l.size() < 2 || l[1] != '=') continue;
        const auto entries = split(l.substr(2), ',');
        if (l[0] == 's') {
            if (entries.size() != parts.size()) return false;
            for (size_t k = 0; k < entries.size(); ++k) {
                auto c = split(entries[k], ':');
                long long fuel, heat;
                if (c.size() != 3 || !integer(c[0], fuel) || !integer(c[1], heat) || c[2].size() != 1) return false;
                parts[k].fuel = int(std::clamp(fuel, -1LL, 1000LL));
                parts[k].heat = int(std::clamp(heat, 0LL, 1000LL));
                parts[k].state = c[2][0];
            }
            have_s = true;
        } else if (l[0] == 'g') {
            if (entries.size() != engines.size()) return false;
            for (size_t k = 0; k < entries.size(); ++k) {
                auto c = split(entries[k], ':');
                long long thrust, offset;
                if (c.size() != 2 || !integer(c[0], thrust) || !integer(c[1], offset)) return false;
                engines[k].thrust = int(std::clamp(thrust, 0LL, 1000LL));
                engines[k].offset = int(std::clamp(offset, 0LL, 100000LL));
            }
            have_g = true;
        } else if (l[0] == 'c') {
            auto c = split(l.substr(2), ':');
            long long x, y, z;
            if (c.size() != 3 || !integer(c[0], x) || !integer(c[1], y) || !integer(c[2], z)) return false;
            com = {float(x / 100.0), float(y / 100.0), float(z / 100.0)};
            have_c = true;
        }
    }
    if (!have_s || !have_g) return false;
    wire.parts = std::move(parts);
    wire.engines = std::move(engines);
    wire.com = com;
    wire.com_known = have_c && !wire.parts.empty();
    return true;
}

namespace {
std::shared_ptr<const VesselWire> parsed(std::string_view geometry, std::string_view state) {
    auto w = parse_vessel_wire(geometry);
    if (!w || !apply_vessel_wire_state(*w, state)) return nullptr;
    return std::make_shared<const VesselWire>(std::move(*w));
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}
}  // namespace

std::shared_ptr<const VesselWire> embedded_vessel_wire() {
    static const auto wire = parsed(demo_vessel_wire_text(), demo_vessel_wire_state_text());
    return wire;
}

std::shared_ptr<const VesselWire> demo_vessel_wire() {
    static const auto demo = [] {
        // $KSPHMI_DEMO_VESSEL: a folder with a vessel dumped from the live game (vessel_wire.txt, vessel_wire_state.txt,
        // vessel_model.txt), to reproduce a real vessel offline; never committed (docs/hmi.rst "VESSEL 3D model").
        if (const char* live = std::getenv("KSPHMI_DEMO_VESSEL"); live && *live) {
            const std::string dir = std::string(live) + "/";
            if (auto w = parsed(read_file(dir + "vessel_wire.txt"), read_file(dir + "vessel_wire_state.txt"))) return w;
        }
        const std::string dir = find_app_dir() + "/tests/data/";
        auto w = parsed(read_file(dir + "vessel_wire_kerbal_x_v1.txt"), read_file(dir + "vessel_wire_kerbal_x_state_v1.txt"));
        return w ? w : embedded_vessel_wire();
    }();
    return demo;
}

// ------------------------------------------------------------------------------------------- Vessel Viewer colours
namespace {
uint8_t channel(double v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255)); }
Rgb rgb(double r, double g, double b) { return {channel(r), channel(g), channel(b)}; }
}  // namespace

namespace {
// Style review S-024: ramps whose lightness rises monotonically, so the order survives colour-vision deficiencies
// (the red-yellow-green FUEL ramp made "57 %" and "full" the same yellow under deuteranopia) and red keeps meaning
// warning elsewhere. Six equally spaced stops, linear between them.
Rgb ramp(const Rgb (&stops)[6], double t) {
    if (!std::isfinite(t)) t = 0;
    t = std::clamp(t, 0.0, 1.0) * 5;
    const int i = std::min(4, int(t));
    const double f = t - i;
    auto mix = [f](uint8_t a, uint8_t b) { return uint8_t(std::lround(a + (b - a) * f)); };
    return {mix(stops[i].r, stops[i + 1].r), mix(stops[i].g, stops[i + 1].g), mix(stops[i].b, stops[i + 1].b)};
}
constexpr Rgb FUEL[6] = {{27, 42, 94}, {43, 76, 155}, {46, 143, 208}, {127, 211, 196}, {232, 227, 75}, {255, 247, 168}};
constexpr Rgb HEAT[6] = {{42, 10, 4}, {122, 26, 6}, {208, 58, 0}, {255, 140, 0}, {255, 210, 74}, {255, 244, 208}};
}  // namespace

Rgb vv_fraction_color(double f) { return ramp(FUEL, f); }

Rgb vv_fuel_color(int permille) {
    if (permille < 0) return rgb(.2, .2, .2);
    return vv_fraction_color(permille / 1000.0);
}

Rgb vv_heat_color(int permille) { return ramp(HEAT, permille / 1000.0); }

Rgb vv_state_color(bool root, char state) {
    if (root) return rgb(1, 0, 1);
    switch (state) {
        case 'a': return rgb(0, 0, 1);
        case 'd': return rgb(1, 0, 0);
        case 'x': return rgb(.5, .5, .5);
        case 'i': return rgb(0, 1, 0);
        default: return rgb(1, 0, 0);
    }
}

Rgb vv_engine_color(char kind) {
    switch (kind) {
        case 'L': return rgb(1, .5, 0);
        case 'S': return rgb(1, .1, .1);
        case 'A': return rgb(.9, .7, .8);
        case 'X': return rgb(0, .5, 1);
        case 'M': return rgb(.9, .9, .9);
        default: return rgb(1, 0, 1);
    }
}

Rgb vv_real_color() { return {200, 204, 208}; }

Rgb vv_part_color(const WirePart& part, VesselMode mode) {
    switch (mode) {
        case VesselMode::Real:
        case VesselMode::Wire: return vv_real_color();
        case VesselMode::Fuel: return vv_fuel_color(part.fuel);
        case VesselMode::Heat: return vv_heat_color(part.heat);
        case VesselMode::State: return vv_state_color(part.root, part.state);
    }
    return rgb(1, 1, 1);
}

// ------------------------------------------------------------------------------------------------------ projection
namespace {
/// Where Vessel Viewer's cone ends: offset plus the pulse's largest length (thrust 100 %, +20 %).
double cone_reach(const WireEngine& g) { return g.offset / 100.0 * 2.2; }
}  // namespace

WireProjection fit_vessel_wire(const VesselWire& wire, double x, double y, double w, double h, double spin_deg) {
    WireProjection p;
    p.cx = wire.cx, p.cy = wire.cy, p.cz = wire.cz;
    double radius = wire.radius, y0 = wire.cy - wire.half_height, y1 = wire.cy + wire.half_height;
    for (const WireEngine& g : wire.engines) {  // a cone at full thrust stays inside, whatever the spin
        const double r = cone_reach(g);
        for (double f : {0.0, 1.0}) {
            const double px = g.pos[0] + g.dir[0] * r * f - wire.cx, py = g.pos[1] + g.dir[1] * r * f;
            const double pz = g.pos[2] + g.dir[2] * r * f - wire.cz;
            radius = std::max(radius, std::sqrt(px * px + pz * pz) + r * .3), y0 = std::min(y0, py), y1 = std::max(y1, py);
        }
    }
    p.cy = (y0 + y1) / 2;
    const double half = (y1 - y0) / 2;
    const double tilt = VESSEL_TILT_DEG * PI / 180, spin = spin_deg * PI / 180;
    p.ct = std::cos(tilt), p.st = std::sin(tilt), p.cs = std::cos(spin), p.sn = std::sin(spin);
    const double span_x = 2 * std::max(radius, 1e-3), span_y = 2 * std::max(half * p.ct + radius * std::fabs(p.st), 1e-3);
    p.scale = .94 * std::min(w / span_x, h / span_y);
    p.ox = x + w / 2, p.oy = y + h / 2;
    return p;
}

// ---------------------------------------------------------------------------------------------------------- raster
void WireRaster::resize(int w, int h) {
    w_ = std::max(0, w), h_ = std::max(0, h);
    px_.assign(size_t(w_) * size_t(h_), 0xFF000000u);
}

void WireRaster::clear(uint32_t c) { std::fill(px_.begin(), px_.end(), c); }

void WireRaster::fill_rect(int x, int y, int w, int h, uint32_t c) {
    const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(w_, x + w), y1 = std::min(h_, y + h);
    for (int yy = y0; yy < y1; ++yy) std::fill(px_.begin() + yy * w_ + x0, px_.begin() + yy * w_ + std::max(x0, x1), c);
}

void WireRaster::line(double x0, double y0, double x1, double y1, uint32_t c) {
    if (w_ <= 0 || h_ <= 0 || !std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return;
    // Cohen-Sutherland against the pixel centres' box [0, w-1] x [0, h-1]
    const double xmax = w_ - 1, ymax = h_ - 1;
    auto code = [&](double x, double y) {
        return (x < 0 ? 1 : x > xmax ? 2 : 0) | (y < 0 ? 4 : y > ymax ? 8 : 0);
    };
    int c0 = code(x0, y0), c1 = code(x1, y1);
    while (c0 | c1) {
        if (c0 & c1) return;
        const int out = c0 ? c0 : c1;
        double x, y;
        if (out & 8) x = x0 + (x1 - x0) * (ymax - y0) / (y1 - y0), y = ymax;
        else if (out & 4) x = x0 + (x1 - x0) * (0 - y0) / (y1 - y0), y = 0;
        else if (out & 2) y = y0 + (y1 - y0) * (xmax - x0) / (x1 - x0), x = xmax;
        else y = y0 + (y1 - y0) * (0 - x0) / (x1 - x0), x = 0;
        if (out == c0) x0 = x, y0 = y, c0 = code(x0, y0);
        else x1 = x, y1 = y, c1 = code(x1, y1);
    }
    int ax = int(std::lround(x0)), ay = int(std::lround(y0));
    const int bx = int(std::lround(x1)), by = int(std::lround(y1));
    const int dx = std::abs(bx - ax), dy = -std::abs(by - ay), sx = ax < bx ? 1 : -1, sy = ay < by ? 1 : -1;
    int err = dx + dy;
    uint32_t* px = px_.data();
    for (;;) {
        px[size_t(ay) * size_t(w_) + size_t(ax)] = c;
        if (ax == bx && ay == by) break;
        const int e2 = 2 * err;
        if (e2 >= dy) err += dy, ax += sx;
        if (e2 <= dx) err += dx, ay += sy;
    }
}

VesselOverlay vessel_overlay(const VesselWire& wire, const WireProjection& proj, double pulse, double marker) {
    VesselOverlay out;
    auto seg = [&](const Point2& a, const Point2& b, uint32_t c) { out.lines.push_back({a, b, c, false}); };
    // Engine cones (renderCone): on engines above 1 % thrust, length thrust x sqrt(mass), pulsing +0..20 %.
    const double k = 20 * (1 - std::fabs(1 - 2 * (pulse - std::floor(pulse))));  // 0 -> 20 -> 0 over a period
    for (const WireEngine& g : wire.engines) {
        if (g.thrust <= 10) continue;
        const double offset = g.offset / 100.0;
        double scale = g.thrust / 1000.0 * offset;
        scale += scale / 100 * k;
        const double side = scale / 4;
        const auto dir = unit(Vec3{g.dir[0], g.dir[1], g.dir[2]});
        if (!dir) continue;
        const Vec3 d = *dir, helper = std::fabs(d.y) > .9 ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
        const Vec3 u = unit(cross(d, helper)).value_or(Vec3{1, 0, 0}), v = cross(d, u), at{g.pos[0], g.pos[1], g.pos[2]};
        auto pt = [&](const Vec3& q) { return proj(q.x, q.y, q.z); };
        const Point2 start = pt(at + d * offset), end = pt(at + d * (offset + scale));
        const Point2 ring[4] = {pt(at + d * (offset + side) - u * side), pt(at + d * (offset + side) - v * side),
                                pt(at + d * (offset + side) + u * side), pt(at + d * (offset + side) + v * side)};
        const uint32_t c = argb(vv_engine_color(g.kind));
        for (int i = 0; i < 4; ++i) {
            seg(ring[i], ring[(i + 1) % 4], c);
            seg(ring[i], end, c);
            seg(ring[i], start, c);
        }
    }
    // Centre of mass (renderCOM): a magenta square with a diamond inside, on a black square.
    if (wire.com_known && marker >= 1) {
        const Point2 m = proj(wire.com[0], wire.com[1], wire.com[2]);
        const double r = marker, x0 = m.first - r, x1 = m.first + r, y0 = m.second - r, y1 = m.second + r;
        out.lines.push_back({{x0, y0}, {x0 + 2 * r, y0 + 2 * r}, 0xFF000000u, true});
        const uint32_t c = argb(Rgb{255, 0, 255});
        seg({x0, y0}, {x1, y0}, c), seg({x1, y0}, {x1, y1}, c), seg({x1, y1}, {x0, y1}, c), seg({x0, y1}, {x0, y0}, c);
        seg({m.first, y0}, {x1, m.second}, c), seg({x1, m.second}, {m.first, y1}, c);
        seg({m.first, y1}, {x0, m.second}, c), seg({x0, m.second}, {m.first, y0}, c);
    }
    return out;
}

size_t draw_vessel_wire(WireRaster& raster, const VesselWire& wire, VesselMode mode, double spin_deg, double pulse,
                        double marker) {
    raster.clear(0xFF000000u);
    const WireProjection proj = fit_vessel_wire(wire, 0, 0, raster.width(), raster.height(), spin_deg);
    std::vector<Point2> screen(wire.points.size());
    for (size_t i = 0; i < wire.points.size(); ++i)
        screen[i] = proj(wire.points[i][0], wire.points[i][1], wire.points[i][2]);
    size_t drawn = 0;
    for (const WirePart& part : wire.parts) {
        const uint32_t c = argb(vv_part_color(part, mode));
        for (uint32_t e = part.first_edge; e < part.first_edge + part.edges && e < wire.edges.size(); ++e) {
            const Point2& a = screen[wire.edges[e][0]];
            const Point2& b = screen[wire.edges[e][1]];
            raster.line(a.first, a.second, b.first, b.second, c);
            ++drawn;
        }
    }
    const VesselOverlay overlay = vessel_overlay(wire, proj, pulse, marker);
    for (const WireSegment& l : overlay.lines) {
        if (l.black_box) {
            raster.fill_rect(int(std::lround(l.a.first)), int(std::lround(l.a.second)), int(std::lround(l.b.first - l.a.first)) + 1,
                             int(std::lround(l.b.second - l.a.second)) + 1, 0xFF000000u);
            continue;
        }
        raster.line(l.a.first, l.a.second, l.b.first, l.b.second, l.argb);
        ++drawn;
    }
    return drawn;
}

}  // namespace ksphmi
