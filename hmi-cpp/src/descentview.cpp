// The DESCENT view (descent.hpp): the side profile of the fall (altitude over ground distance, the terrain, the sea,
// the atmosphere, the impact cross and the suicide-burn mark) and, in the full-screen ORBIT scene, a map of the
// ground around the path drawn from the body's real colour map (KSPHMIBodies). Display members, drawn inside
// Display::orbit's clip with the ORBIT inks (Apollo's green CRT included) and labels (the skins' lettering).
#include <SDL.h>

#include <algorithm>
#include <array>
#include <map>
#include <cctype>
#include <cmath>
#include <vector>

#include "display.hpp"
#include "gputextures.hpp"
#include "fmt.hpp"
#include "labelplace.hpp"
#include "orbitart.hpp"
#include "terrain.hpp"
#include "theme.hpp"

namespace ksphmi {

using namespace theme;

namespace {

constexpr Color EARTH{120, 92, 62}, EARTH_EDGE{176, 140, 96}, SEA{30, 84, 140}, SEA_EDGE{70, 150, 220};

/// "T-1:05": m:ss like the title row's BURN / IMPACT chips (fmt::mmss).
std::string countdown(double seconds) {
    return std::isfinite(seconds) && seconds >= 0 ? "T-" + fmt::mmss(seconds) : "--";
}

double wrap180(double lon) {
    lon = std::fmod(lon, 360.0);
    if (lon > 180) lon -= 360;
    if (lon <= -180) lon += 360;
    return lon;
}


/// Point on the path at `time` seconds from now (linear between samples).
std::optional<DescentSample> at_time(const std::vector<DescentSample>& path, double time) {
    if (path.empty() || !std::isfinite(time)) return std::nullopt;
    if (time <= path.front().time) return path.front();
    for (size_t i = 1; i < path.size(); ++i)
        if (time <= path[i].time) {
            const DescentSample& a = path[i - 1];
            const DescentSample& b = path[i];
            const double k = b.time > a.time ? (time - a.time) / (b.time - a.time) : 0;
            DescentSample p;
            p.time = time;
            p.range = a.range + k * (b.range - a.range);
            p.altitude = a.altitude + k * (b.altitude - a.altitude);
            p.ground = a.ground + k * (b.ground - a.ground);
            p.lat = a.lat + k * (b.lat - a.lat);
            p.lon = a.lon + k * wrap180(b.lon - a.lon);
            return p;
        }
    return path.back();
}

/// Ground distance between two points on a sphere of radius `r`.
double great_circle(double lat1, double lon1, double lat2, double lon2, double r) {
    const double d2r = PI / 180, p1 = lat1 * d2r, p2 = lat2 * d2r, dl = (lon2 - lon1) * d2r;
    const double h = std::pow(std::sin((p2 - p1) / 2), 2) + std::cos(p1) * std::cos(p2) * std::pow(std::sin(dl / 2), 2);
    return 2 * r * std::asin(std::min(1.0, std::sqrt(h)));
}

}  // namespace

void Display::descent_view(const Rect& rect, const Snapshot& s, const Descent& d) {
    const double u = c_.u;
    last_vessel_marker.reset();
    last_impact_marker.reset();
    last_burn_marker.reset();
    last_descent_map = false;
    orbit_labels_.clear();
    const Rect plot = Rect::f(rect.x + 1.2 * u, rect.y + 5 * u, rect.w - 2.4 * u, rect.h - 6.2 * u);
    // A dark well under the drawing: readable on the light painted panels (Apollo, Steampunk) as on the dark ones.
    c_.rounded_rect(plot, float(.6 * u), orbit_crt ? Color{0, 8, 3} : Color{8, 11, 16});
    const bool map = orbit_detail && d.located && d.profile.size() > 1;
    if (map) {
        const double split = plot.h * .56;
        descent_profile(Rect::f(plot.x, plot.y, plot.w, split - .6 * u), s, d, false);
        descent_map(Rect::f(plot.x, plot.y + split + .6 * u, plot.w, plot.h - split - .6 * u), s, d);
    } else {
        descent_profile(plot, s, d, !orbit_detail);
    }
}

void Display::descent_profile(const Rect& area, const Snapshot& s, const Descent& d, bool readouts) {
    const double u = c_.u;
    const auto& path = d.profile;
    // The badge: what kind of arrival, and where.
    const std::string kind = d.water ? (*d.water ? "SPLASHDOWN" : "LANDING") : "IMPACT";
    const std::string where = descent_site_name(d);
    const float big = orbit_detail ? 2.2f : 1.8f, small = orbit_detail ? 1.8f : 1.5f;
    const double badge_y = area.y + 1.4 * u;
    Rect badge = orbit_text(kind, big, d.water && *d.water ? ACCENT : WARN, area.x + .8 * u, badge_y, Anchor::MidLeft);
    if (!where.empty()) badge = orbit_text(where, small, VALUE, badge.right() + 1.2 * u, badge_y, Anchor::MidLeft);
    if (d.radar)
        orbit_text("RADAR " + fmt::distance(*d.radar), small, MUTED, badge.right() + 1.6 * u, badge_y, Anchor::MidLeft);
    if (path.size() < 2) {
        orbit_text("T-IMPACT " + fmt::mmss(d.impact_in), big, VALUE, area.centerx(), area.centery(), Anchor::Center);
        return;
    }

    // Scales: ground distance across, altitude up, both from the path's own extent.
    const double bottom_pad = (readouts ? 5.4 : 2.6) * u;
    const Rect box = Rect::f(area.x + 9.5 * u, area.y + 3.6 * u, area.w - 11 * u, area.h - 3.6 * u - bottom_pad);
    double reach = path.back().range, top = 0, low = 0;
    for (const DescentSample& p : path) {
        top = std::max({top, p.altitude, p.ground});
        low = std::min({low, p.ground, p.altitude});
    }
    if (s.atmosphere_depth > 0 && s.atmosphere_depth < top * 1.6) top = std::max(top, s.atmosphere_depth);
    top += std::max(50.0, (top - low) * .08);
    low -= std::max(20.0, (top - low) * .04);
    reach = std::max(reach * 1.04, 100.0);
    auto X = [&](double range) { return float(box.x + range / reach * box.w); };
    auto Y = [&](double alt) { return float(box.bottom() - (alt - low) / (top - low) * box.h); };
    const float floor = float(area.bottom() - bottom_pad + .4 * u);

    // The atmosphere, under its edge.
    if (s.atmosphere_depth > 0 && s.atmosphere_depth > low) {
        const float edge = std::max(float(box.y), Y(s.atmosphere_depth));
        Color air = orbit_crt ? orbit_ink(ATMOSPHERE) : OrbitArt::atmosphere_color(s.body);
        c_.fill_rect(float(box.x), edge, float(box.w), floor - edge, air);
        if (Y(s.atmosphere_depth) > box.y)
            orbit_text("ATMOSPHERE " + fmt::distance(s.atmosphere_depth), small, MUTED, box.right() - .4 * u,
                       Y(s.atmosphere_depth) - .9 * u, Anchor::MidRight);
    }
    // The sea, where the body has one (or the only ground known without the plugin).
    const bool ocean = (s.descent && s.descent->ocean) || !d.terrain;
    if (ocean && Y(0) < floor) {
        c_.fill_rect(float(box.x), Y(0), float(box.w), floor - Y(0), orbit_crt ? Color{4, 30, 14} : SEA);
        c_.line({float(box.x), Y(0)}, {float(box.right()), Y(0)}, float(std::max(1.0, .15 * u)), orbit_ink(SEA_EDGE));
    }
    // The terrain under the path (convex quads, one per segment), only where it stands above the sea.
    if (d.terrain) {
        std::vector<Pt> ridge;
        for (size_t i = 0; i < path.size(); ++i) ridge.push_back({X(path[i].range), Y(path[i].ground)});
        ridge.push_back({float(box.right()), ridge.back().y});
        for (size_t i = 1; i < ridge.size(); ++i) {
            const Pt a = ridge[i - 1], b = ridge[i];
            if (ocean && a.y >= Y(0) - .5f && b.y >= Y(0) - .5f) continue;
            c_.polygon({a, b, {b.x, floor}, {a.x, floor}}, orbit_crt ? Color{10, 52, 22} : EARTH, false);
        }
        orbit_line(ridge, false, float(std::max(1.5, .22 * u)), EARTH_EDGE);
    }
    // Altitude ticks on the left.
    for (int i = 0; i <= 2; ++i) {
        const double alt = low + (top - low) * (i == 0 ? .1 : i == 1 ? .5 : .9);
        const float y = Y(alt);
        c_.line({float(box.x - .8 * u), y}, {float(box.x), y}, 1.f, orbit_ink(MUTED));
        orbit_text(fmt::distance(alt), small * .9f, MUTED, box.x - 2.4 * u, y, Anchor::MidRight);
    }

    // The path, the vessel and the impact.
    std::vector<Pt> line;
    for (const DescentSample& p : path) line.push_back({X(p.range), Y(p.altitude)});
    orbit_line(line, false, float(std::max(2.0, .3 * u)), ACCENT);
    const Pt ship = line.front(), hit = line.back();
    std::vector<Rect> marks;  // the plot's own labels, which the impact time keeps clear of
    // Atmosphere entry tick.
    if (d.atmosphere_in)
        if (auto p = at_time(path, *d.atmosphere_in)) {
            const Pt q{X(p->range), Y(p->altitude)};
            c_.ring(q.x, q.y, float(.7 * u), float(std::max(1.0, .18 * u)), orbit_ink(VALUE));
            marks.push_back(orbit_text("ENTRY " + countdown(*d.atmosphere_in), small, VALUE, q.x, q.y - 2.2 * u, Anchor::Center));
        }
    // The suicide burn: where to light the engines.
    if (d.burn && d.burn->possible && d.burn->in && *d.burn->in >= 0)
        if (auto p = at_time(path, *d.burn->in)) {
            const Pt q{X(p->range), Y(p->altitude)};
            const float k = float(.8 * u);
            c_.polygon({{q.x, q.y - k}, {q.x + k, q.y}, {q.x, q.y + k}, {q.x - k, q.y}}, orbit_ink(orbit_style.planned), false);
            last_burn_marker = q;
            marks.push_back(orbit_text("BURN " + countdown(*d.burn->in), small, orbit_style.planned, q.x, q.y - 2.3 * u, Anchor::Center));
        }
    // MechJeb's landing with drag, on the ground line.
    if (d.drag_lat && d.drag_lon && d.located && !path.empty()) {
        const double r = s.body_radius + d.ground;
        const double range = great_circle(path.front().lat, path.front().lon, *d.drag_lat, *d.drag_lon, r);
        if (range < reach) {
            const auto g = at_time(path, d.drag_in.value_or(d.impact_in));
            const Pt q{X(range), Y(g ? g->ground : d.ground)};
            c_.ring(q.x, q.y, float(.9 * u), float(std::max(1.5, .25 * u)), orbit_ink(GOOD));
            orbit_text("MJ", small, GOOD, q.x, q.y + 1.2 * u, Anchor::MidTop);
        }
    }
    const float k = float(1.0 * u), w = float(std::max(2.0, .35 * u));
    c_.line({hit.x - k, hit.y - k}, {hit.x + k, hit.y + k}, w, orbit_ink(BAD));
    c_.line({hit.x - k, hit.y + k}, {hit.x + k, hit.y - k}, w, orbit_ink(BAD));
    last_impact_marker = hit;
    // The impact time above the cross, on the side away from the panel's edge, raised or moved to the other side
    // until neither the trajectory nor the other labels cross it (visual QA 2026-12-06: "T-2:32" struck through by
    // the path coming down from the left).
    const std::string when = countdown(d.impact_in);
    Rect size;
    {
        const Canvas::Measure measure(c_);  // through the skin's lettering hook: its size, case and spacing
        size = orbit_text(when, big, BAD, 0, 0, Anchor::TopLeft);
    }
    const bool right_first = hit.x <= box.x + box.w * .75;
    const double margin = std::max(2.0, .5 * u);  // the path's width and a little air
    auto spot = [&](bool right, double cy) {
        const double x = right ? hit.x + 1.2 * u : hit.x - 1.2 * u - size.w;
        return Rect::f(x, cy - size.h / 2.0, size.w, size.h);
    };
    auto clear = [&](const Rect& r) {
        if (r.x < area.x || r.right() > area.right() || r.y < area.y + 2.6 * u) return false;  // under the badge row
        if (polyline_hits(line, r.inflate(2 * margin, 2 * margin))) return false;
        for (const Rect& m : marks)
            if (m.collides(r)) return false;
        return true;
    };
    Rect tag = spot(right_first, hit.y - 3.2 * u);
    bool found = false;
    for (const bool right : {right_first, !right_first}) {  // upwards on one side, then on the other
        for (double cy = hit.y - 3.2 * u; !found && cy - size.h / 2.0 >= area.y; cy -= .5 * u)
            if (const Rect r = spot(right, cy); clear(r)) tag = r, found = true;
        if (found) break;
    }
    for (const bool right : {right_first, !right_first})  // then under the path, down to the cross's height
        for (double cy = hit.y - 3.2 * u; !found && cy <= hit.y; cy += .5 * u)
            if (const Rect r = spot(right, cy); clear(r)) tag = r, found = true;
    orbit_text(when, big, BAD, tag.x, tag.y, Anchor::TopLeft);
    vessel_icon(ship, s.vessel_type);
    last_vessel_marker = ship;
    if (!readouts)
        orbit_text("RANGE " + fmt::distance(path.back().range), small, MUTED, box.right(), floor + 1.1 * u, Anchor::MidRight);

    if (!readouts) return;
    // The small panel's two lines (the countdowns are in the title row: descent_title_chips): the impact speed, then
    // the burn height and the prediction model.
    const double y1 = area.bottom() - 3.7 * u, y2 = area.bottom() - 1.4 * u;
    if (d.impact_speed) orbit_text("IMPACT AT " + fmt::speed(*d.impact_speed), small, BAD, area.x + .8 * u, y1, Anchor::MidLeft);
    orbit_text("RANGE " + fmt::distance(path.back().range), small, MUTED, area.right() - .8 * u, y1, Anchor::MidRight);
    std::string burn;
    Color ink = orbit_style.planned;
    if (!d.burn) burn = "";
    else if (!d.burn->possible) burn = fmt::str("TWR %.2f: CANNOT STOP", d.burn->twr), ink = BAD;
    else if (d.burn->in && *d.burn->in < 0) burn = "BURN NOW", ink = BAD;
    else if (d.burn->in) burn = "BURN AT " + fmt::distance(d.burn->height);
    if (!burn.empty()) orbit_text(burn, small, ink, area.x + .8 * u, y2, Anchor::MidLeft);
    if (d.drag_in) orbit_text("MJ " + countdown(*d.drag_in), small, GOOD, area.right() - .8 * u, y2, Anchor::MidRight);
    else orbit_text(d.terrain ? "TERRAIN, NO DRAG" : "SEA LEVEL, NO DRAG", 1.6f, MUTED, area.right() - .8 * u, y2, Anchor::MidRight);
}

void Display::descent_map(const Rect& area, const Snapshot& s, const Descent& d) {
    const double u = c_.u;
    const auto& path = d.profile;
    const double radius = s.body_radius > 0 ? s.body_radius : 600000;
    // The window: the path and MechJeb's site with a margin, equal distances across and up (terrain.hpp).
    const GeoWindow w = descent_window(path, d.drag_lat, d.drag_lon, double(area.w) / std::max(1, area.h), radius);
    auto unwrap = [&](double lon) { return w.clon + wrap180(lon - w.clon); };
    auto to_screen = [&](double lat, double lon) {
        return Pt{float(area.x + (unwrap(lon) - w.clon) / w.lon_span * area.w + area.w / 2.0),
                  float(area.y - (lat - w.clat) / w.lat_span * area.h + area.h / 2.0)};
    };
    const double coslat = std::max(.05, std::cos(w.clat * PI / 180));
    const double metres_per_px = w.lon_span * coslat * PI / 180 * radius / std::max(1, area.w);
    const int fine = terrain_level(w);
    const auto& terrain = s.terrain;
    const auto look = OrbitArt::look(s.body);

    // The ground, built once per window, size, terrain revision, look and colour mode (no per-pixel work per frame).
    const int mw = std::max(16, area.w / 2), mh = std::max(8, area.h / 2);
    const std::string key = s.body + "#" + (look ? look->hash : "-") +
        fmt::str("#%d#%d#%.9g#%.9g#%.9g#%.9g#%d", mw, mh, w.lon_span, w.lat_span, w.clon, w.clat, int(orbit_crt) + 2 * int(c_.retro.has_value())) +
        (terrain ? fmt::str("#%08x#%llu", unsigned(terrain->sig), (unsigned long long)terrain->revision) : "#none");
    if (key != descent_map_key_) {
        if (descent_map_) gpu::destroy(descent_map_), descent_map_ = nullptr;
        descent_map_key_ = key;
        descent_map_labels_.clear();
        descent_map_cover_ = 0;
        descent_map_low_ = descent_map_high_ = 0;
        const size_t n = size_t(mw) * size_t(mh);
        std::vector<float> height(n, std::nanf(""));
        std::vector<uint32_t> base(n, 0);
        std::vector<const std::string*> biome(n, nullptr);
        std::vector<uint8_t> has_color(n, 0);
        const bool ocean = terrain && terrain->ocean();
        double lo = 1e9, hi = -1e9;
        int covered = 0;
        for (int y = 0; y < mh; ++y)
            for (int x = 0; x < mw; ++x) {
                const double lat = w.clat - ((y + .5) / mh - .5) * w.lat_span, lon = w.clon + ((x + .5) / mw - .5) * w.lon_span;
                const size_t i = size_t(y) * size_t(mw) + size_t(x);
                const auto g = terrain ? terrain->at(lat, lon, fine) : std::nullopt;
                if (g) {
                    height[i] = float(g->height);
                    biome[i] = g->biome;
                    if (g->color) base[i] = uint32_t(g->r) << 16 | uint32_t(g->g) << 8 | g->b, has_color[i] = 1;
                    ++covered;
                    if (!(ocean && g->height < 0)) lo = std::min(lo, g->height), hi = std::max(hi, g->height);
                }
                if (!has_color[i] && look && std::fabs(lat) <= 90) {  // the game's colour map, coarse but true in hue
                    const double col = 1 - std::fmod(std::fmod(lon - 90, 360.0) + 360.0, 360.0) / 360.0;
                    const int px = std::min(look->width - 1, std::max(0, int(col * look->width)));
                    const int py = std::min(look->height - 1, std::max(0, int((90 - lat) / 180 * look->height)));
                    const size_t k = (size_t(py) * size_t(look->width) + size_t(px)) * 3;
                    base[i] = uint32_t(look->rgb[k]) << 16 | uint32_t(look->rgb[k + 1]) << 8 | look->rgb[k + 2];
                    has_color[i] = 2;
                }
            }
        if (hi < lo) lo = hi = 0;
        descent_map_low_ = lo, descent_map_high_ = hi;
        descent_map_cover_ = int(std::lround(100.0 * covered / double(n)));
        // Contours every `step` metres, about eight across the heights in view.
        const double range = std::max(1.0, hi - lo);
        double step = 10;
        for (double c : {10.0, 20.0, 50.0, 100.0, 200.0, 250.0, 500.0, 1000.0, 2000.0})
            if (range / c >= 5) step = c;
        descent_map_contour_ = step;
        // Hypsometric tint when the game gives no colour: lowland green to snow on bodies with a sea, grey regolith
        // elsewhere; heights relative to what is in view, at least 1.5 km of range.
        const double span = std::max(1500.0, hi - lo);
        auto tint = [&](double h) {
            const double t = std::max(0.0, std::min(1.0, (h - (ocean ? 0.0 : lo)) / span));
            static const double sea_stops[][4] = {{0, 92, 138, 78}, {.25, 146, 160, 92}, {.5, 176, 150, 102},
                                                  {.75, 136, 112, 90}, {.92, 190, 184, 176}, {1, 240, 240, 240}};
            static const double dry_stops[][4] = {{0, 92, 90, 86}, {.5, 136, 132, 124}, {1, 196, 192, 184}};
            const auto* stops = ocean ? sea_stops : dry_stops;
            const int count = ocean ? 6 : 3;
            for (int k = 1; k < count; ++k)
                if (t <= stops[k][0]) {
                    const double f = (t - stops[k - 1][0]) / (stops[k][0] - stops[k - 1][0]);
                    return std::array<double, 3>{stops[k - 1][1] + f * (stops[k][1] - stops[k - 1][1]),
                                                 stops[k - 1][2] + f * (stops[k][2] - stops[k - 1][2]),
                                                 stops[k - 1][3] + f * (stops[k][3] - stops[k - 1][3])};
                }
            return std::array<double, 3>{stops[count - 1][1], stops[count - 1][2], stops[count - 1][3]};
        };
        // Hillshade: light from the north-west, 40 degrees up; relief exaggerated so gentle ground still reads.
        const double px_m = metres_per_px * area.w / double(mw);
        const double exaggerate = std::max(1.5, std::min(6.0, 2400.0 / range));
        const double el = 40 * PI / 180, az = 315 * PI / 180;
        const double lx = std::cos(el) * std::sin(az), ly = std::cos(el) * std::cos(az), lz = std::sin(el);
        std::vector<uint32_t> pixels(n);
        std::map<std::string, std::array<double, 3>> biome_sum;  // count, x, y
        for (int y = 0; y < mh; ++y)
            for (int x = 0; x < mw; ++x) {
                const size_t i = size_t(y) * size_t(mw) + size_t(x);
                double r, g, b;
                const float h = height[i];
                if (std::isnan(h)) {  // no tile here (yet): the look's colour, else plain ground
                    if (has_color[i]) r = (base[i] >> 16) & 255, g = (base[i] >> 8) & 255, b = base[i] & 255;
                    else r = 78, g = 80, b = 86;
                } else if (ocean && h < 0) {  // the sea, darker with depth
                    const double k = std::min(1.0, -h / 1500.0);
                    r = 52 - 30 * k, g = 112 - 54 * k, b = 168 - 52 * k;
                } else {
                    if (has_color[i]) r = (base[i] >> 16) & 255, g = (base[i] >> 8) & 255, b = base[i] & 255;
                    else {
                        const auto c = tint(h);
                        r = c[0], g = c[1], b = c[2];
                    }
                    auto at = [&](int xx, int yy) {
                        xx = std::max(0, std::min(mw - 1, xx)), yy = std::max(0, std::min(mh - 1, yy));
                        const float v = height[size_t(yy) * size_t(mw) + size_t(xx)];
                        return std::isnan(v) ? double(h) : double(ocean ? std::max(0.0f, v) : v);
                    };
                    const double gx = (at(x + 1, y) - at(x - 1, y)) / (2 * px_m) * exaggerate;
                    const double gy = (at(x, y - 1) - at(x, y + 1)) / (2 * px_m) * exaggerate;  // northward
                    const double shade = (-gx * lx - gy * ly + lz) / std::sqrt(gx * gx + gy * gy + 1);
                    const double k = std::max(.35, std::min(1.35, .25 + .75 * shade / lz));
                    r *= k, g *= k, b *= k;
                    // Contours, then biome borders (dotted, lighter).
                    const double hb = x + 1 < mw ? double(height[i + 1]) : double(h), hd = y + 1 < mh ? double(height[i + size_t(mw)]) : double(h);
                    if ((!std::isnan(hb) && std::floor(hb / step) != std::floor(h / step)) ||
                        (!std::isnan(hd) && std::floor(hd / step) != std::floor(h / step)))
                        r *= .8, g *= .8, b *= .8;
                    const std::string* br = x + 1 < mw ? biome[i + 1] : biome[i];
                    const std::string* bd = y + 1 < mh ? biome[i + size_t(mw)] : biome[i];
                    auto differs = [&](const std::string* o) { return o && biome[i] && o != biome[i] && *o != *biome[i]; };
                    if ((differs(br) || differs(bd)) && ((x + y) % 3 != 0)) r = r * .6 + 96, g = g * .6 + 96, b = b * .6 + 96;
                }
                if (biome[i]) {
                    auto& sum = biome_sum[*biome[i]];
                    sum[0] += 1, sum[1] += x, sum[2] += y;
                }
                if (orbit_crt || c_.retro) {  // also the one-hue skins: the ground in green by brightness
                    const double light = std::pow(std::max(0.0, std::min(1.0, (.2126 * r + .7152 * g + .0722 * b) / 255)), .72);
                    r = 7 + 43 * light, g = 19 + 218 * light, b = 8 + 68 * light;
                }
                auto clamp8 = [](double v) { return uint32_t(std::max(0.0, std::min(255.0, v))); };
                pixels[i] = 0xff000000u | clamp8(r) << 16 | clamp8(g) << 8 | clamp8(b);
            }
        // Biome names where each biome mostly lies: the cell of it nearest its centroid (at most six, 4 % or more).
        std::vector<std::pair<double, std::string>> big;
        for (const auto& [name, sum] : biome_sum)
            if (sum[0] >= .04 * double(n)) big.push_back({sum[0], name});
        std::sort(big.rbegin(), big.rend());
        for (size_t k = 0; k < big.size() && k < 6; ++k) {
            const auto& sum = biome_sum[big[k].second];
            const double cx = sum[1] / sum[0], cy = sum[2] / sum[0];
            double best = 1e18, bx = cx, by = cy;
            for (int y = 0; y < mh; y += 2)
                for (int x = 0; x < mw; x += 2) {
                    const std::string* name = biome[size_t(y) * size_t(mw) + size_t(x)];
                    if (!name || *name != big[k].second) continue;
                    const double dd = (x - cx) * (x - cx) + (y - cy) * (y - cy);
                    if (dd < best) best = dd, bx = x, by = y;
                }
            descent_map_labels_.push_back({big[k].second, float((bx + .5) / mw), float((by + .5) / mh)});
        }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), mw, mh, 32, mw * 4, SDL_PIXELFORMAT_ARGB8888);
        if (surface) {
            descent_map_ = gpu::from_surface(c_.renderer(), surface);
            if (descent_map_) SDL_SetTextureScaleMode(descent_map_, SDL_ScaleModeLinear);
            SDL_FreeSurface(surface);
        }
    }
    if (descent_map_) {
        const Canvas::RetroTextures ramp(c_);  // green by brightness in a one-hue skin (above)
        c_.image(descent_map_, float(area.x), float(area.y), float(area.w), float(area.h));
    }
    else c_.fill_rect(float(area.x), float(area.y), float(area.w), float(area.h), orbit_ink(ATMOSPHERE));
    last_descent_map = true;
    last_descent_terrain_cover = terrain ? descent_map_cover_ : -1;

    const Color halo = orbit_crt ? Color{0, 8, 3, 190} : Color{8, 11, 16, 185};
    // Labels: each takes the first free place around its point, with a dark backing so it reads over any ground.
    // Widths are measured in capitals (the instrument skins letter in capitals).
    std::vector<Rect> placed;
    std::vector<Pt> track;  // the ground track, filled below: labels keep off the line itself
    // Map labels are lettered in the skin's own face straight on the canvas (not the ORBIT label hook), so their
    // backings are measured exactly.
    auto say = [&](const std::string& text, float size, Color ink, double x, double y, Anchor a) {
        return c_.text(text, size, orbit_ink(ink), x, y, a);
    };
    auto overlaps = [&](const Rect& r) {
        if (r.x < area.x + 2 || r.y < area.y + 2 || r.right() > area.right() - 2 || r.bottom() > area.bottom() - 2) return true;
        for (const Rect& o : placed)
            if (r.x < o.right() && o.x < r.right() && r.y < o.bottom() && o.y < r.bottom()) return true;
        return polyline_hits(track, r.inflate(u, u));
    };
    auto box_for = [&](const std::string& text, float size, double x, double y, Anchor a) {
        const double tw = c_.text_width(c_.font(size), text), th = size * u * 1.1;
        double left = a == Anchor::MidRight ? x - tw : a == Anchor::Center ? x - tw / 2 : x;
        return Rect::f(left - .45 * u, y - th / 2 - .15 * u, tw + .9 * u, th + .3 * u);
    };
    // Candidate places: right, above, below, left of (x, y), `gap` away, then the four corners, then all eight
    // twice as far (visual QA 2026-12-06: "Site Alpha-7" on the track, "Crater Survey" under the impact cross). A
    // label that must show and finds no free place takes the first one.
    auto place = [&](const std::string& text, float size, Color ink, double x, double y, double gap, bool backing = true,
                     bool must = false) {
        const double th = size * u * 1.1;
        std::vector<std::pair<Pt, Anchor>> options;
        for (const double g : {gap, 2 * gap}) {
            const float l = float(x - g), r = float(x + g), up = float(y - g - th / 2), down = float(y + g + th / 2);
            for (const auto& o : std::initializer_list<std::pair<Pt, Anchor>>{
                     {{r, float(y)}, Anchor::MidLeft}, {{float(x), up}, Anchor::Center}, {{float(x), down}, Anchor::Center},
                     {{l, float(y)}, Anchor::MidRight}, {{r, up}, Anchor::MidLeft}, {{l, up}, Anchor::MidRight},
                     {{r, down}, Anchor::MidLeft}, {{l, down}, Anchor::MidRight}})
                options.push_back(o);
        }
        const size_t n = options.size();
        for (size_t k = 0; k < n + (must ? 1 : 0); ++k) {
            const auto& o = options[k % n];
            const Rect r = box_for(text, size, o.first.x, o.first.y, o.second);
            if (k < n && overlaps(r)) continue;
            if (backing) c_.rounded_rect(r, float(.4 * u), halo);
            say(text, size, ink, o.first.x, o.first.y, o.second);
            placed.push_back(r);
            return true;
        }
        return false;
    };
    // A graticule every few degrees, faint over the relief.
    const double every = w.lon_span > 120 ? 30 : w.lon_span > 40 ? 10 : w.lon_span > 15 ? 5 : w.lon_span > 6 ? 2 :
                         w.lon_span > 3 ? 1 : w.lon_span > 1.2 ? .5 : w.lon_span > .5 ? .2 : .1;
    const Color grid = orbit_crt ? Color{20, 70, 34, 160} : Color{255, 255, 255, 38};
    for (double lon = std::ceil((w.clon - w.lon_span / 2) / every) * every; lon <= w.clon + w.lon_span / 2; lon += every) {
        const float x = to_screen(w.clat, lon).x;
        c_.line({x, float(area.y)}, {x, float(area.bottom())}, 1.f, grid);
    }
    for (double lat = std::ceil((w.clat - w.lat_span / 2) / every) * every; lat <= w.clat + w.lat_span / 2; lat += every) {
        const float y = to_screen(lat, w.clon).y;
        c_.line({float(area.x), y}, {float(area.right()), y}, 1.f, grid);
    }

    // The fixed furniture first, so labels keep clear of it: north arrow (top right), scale bar and source (bottom).
    {
        const float nx = float(area.right() - 2.4 * u), ny = float(area.y + 2.6 * u), a = float(1.3 * u);
        c_.circle(nx, ny + float(.4 * u), float(1.9 * u), halo);
        c_.polygon({{nx, ny - a}, {nx + a * .55f, ny + a * .8f}, {nx, ny + a * .35f}}, orbit_ink(VALUE), false);
        c_.polygon({{nx, ny - a}, {nx, ny + a * .35f}, {nx - a * .55f, ny + a * .8f}}, orbit_ink(MUTED), false);
        say("N", 1.3f, VALUE, nx, ny + 1.9 * u, Anchor::Center);
        placed.push_back(Rect::f(nx - 2 * u, ny - 1.6 * u, 4 * u, 4.6 * u));
    }
    {
        const double want = area.w * .18 * metres_per_px;
        double nice = 1;
        for (double p = 1; p < 1e8; p *= 10)
            for (double m : {1.0, 2.0, 5.0})
                if (m * p <= want) nice = m * p;
        const double px = nice / metres_per_px;
        const float x1 = float(area.right() - 1.2 * u), x0 = float(x1 - px), y = float(area.bottom() - 1.4 * u);
        const Rect r = Rect::f(x0 - .8 * u, y - 2.9 * u, px + 1.6 * u, 3.6 * u);
        c_.rounded_rect(r, float(.4 * u), halo);
        placed.push_back(r);
        c_.line({x0, y}, {x1, y}, float(std::max(2.0, .3 * u)), orbit_ink(VALUE));
        c_.line({x0, y - float(.6 * u)}, {x0, y}, float(std::max(1.5, .2 * u)), orbit_ink(VALUE));
        c_.line({x1, y - float(.6 * u)}, {x1, y}, float(std::max(1.5, .2 * u)), orbit_ink(VALUE));
        say(fmt::distance(nice), 1.55f, VALUE, (x0 + x1) / 2, y - 1.6 * u, Anchor::Center);
    }
    {
        std::string what;
        Color ink = MUTED;
        if (!terrain && !(s.descent && s.descent->terrain)) what = look ? "GROUND: GAME COLOUR MAP, NO RELIEF" : "NO TERRAIN FROM THE GAME";
        else if (!terrain || descent_map_cover_ < 99)
            what = fmt::str("LOADING TERRAIN %d%%", terrain ? descent_map_cover_ : 0), ink = WARN;
        else
            what = "ELEV " + fmt::distance(descent_map_low_) + " - " + fmt::distance(descent_map_high_) + "   CONTOURS " +
                   fmt::distance(descent_map_contour_);
        const double x = area.x + .9 * u, y = area.bottom() - 1.5 * u;
        const Rect r = box_for(what, 1.55f, x, y, Anchor::MidLeft);
        c_.rounded_rect(r, float(.4 * u), halo);
        say(what, 1.55f, ink, x, y, Anchor::MidLeft);
        placed.push_back(r);
    }

    // The ground track (the path's own samples: the real, curved track).
    for (const DescentSample& p : path) track.push_back(to_screen(p.lat, p.lon));
    orbit_line(track, false, float(std::max(3.0, .5 * u)), BG);
    orbit_line(track, false, float(std::max(2.0, .3 * u)), ACCENT);
    const Pt hit = to_screen(d.lat, d.lon), ship = track.front();
    placed.push_back(Rect::f(hit.x - 1.4 * u, hit.y - 1.4 * u, 2.8 * u, 2.8 * u));
    placed.push_back(Rect::f(ship.x - 2 * u, ship.y - 2 * u, 4 * u, 4 * u));

    // MechJeb's site (with drag) and the gap the drag makes.
    std::optional<Pt> mj;
    if (d.drag_lat && d.drag_lon) {
        const Pt q = to_screen(*d.drag_lat, *d.drag_lon);
        mj = q;
        const double gap = std::hypot(q.x - hit.x, q.y - hit.y);
        for (double f = 0; f < 1 && gap > 2 * u; f += 2 * u / gap)  // dashes from the vacuum impact to MechJeb's
            c_.line({float(hit.x + (q.x - hit.x) * f), float(hit.y + (q.y - hit.y) * f)},
                    {float(hit.x + (q.x - hit.x) * std::min(1.0, f + u / gap)), float(hit.y + (q.y - hit.y) * std::min(1.0, f + u / gap))},
                    float(std::max(1.5, .22 * u)), orbit_ink(GOOD));
        c_.ring(q.x, q.y, float(1.0 * u), float(std::max(1.5, .25 * u)), orbit_ink(GOOD));
        placed.push_back(Rect::f(q.x - 1.3 * u, q.y - 1.3 * u, 2.6 * u, 2.6 * u));
    }
    // The impact: cross and its callout (where, what, how high, how steep), placed first among the labels.
    const float k = float(1.1 * u), lw = float(std::max(2.0, .38 * u));
    c_.line({hit.x - k, hit.y - k}, {hit.x + k, hit.y + k}, lw + float(.3 * u), orbit_ink(BG));
    c_.line({hit.x - k, hit.y + k}, {hit.x + k, hit.y - k}, lw + float(.3 * u), orbit_ink(BG));
    c_.line({hit.x - k, hit.y - k}, {hit.x + k, hit.y + k}, lw, orbit_ink(BAD));
    c_.line({hit.x - k, hit.y + k}, {hit.x + k, hit.y - k}, lw, orbit_ink(BAD));
    last_impact_marker = hit;
    {
        std::vector<std::pair<std::string, Color>> lines;
        lines.push_back({"IMPACT " + descent_latlon(d.lat, d.lon), BAD});
        const std::string site = descent_site_name(d);
        if (!site.empty()) lines.push_back({site, VALUE});
        std::string height;
        if (d.water && *d.water) height = "SEA LEVEL" + (d.depth ? ", " + fmt::distance(*d.depth) + " DEEP" : std::string());
        else if (d.terrain) height = "HEIGHT " + fmt::distance(d.ground);
        Color slope_ink = VALUE;
        if (d.slope && !(d.water && *d.water)) {
            const int level = slope_level(*d.slope);
            height += fmt::str("  SLOPE %.0f°", *d.slope) + (level == 2 ? " STEEP" : "");
            slope_ink = level == 2 ? BAD : level == 1 ? WARN : GOOD;
        }
        if (!height.empty()) lines.push_back({height, slope_ink});
        const float size = 1.75f;
        double tw = 0;
        for (const auto& l : lines) {
            tw = std::max<double>(tw, c_.text_width(c_.font(size), l.first));
        }
        const double lh = 2.3 * u, bh = lines.size() * lh + .6 * u, bw = tw + 1.6 * u;
        // Up-right, up-left, down-right, down-left of the cross: the first that fits clear.
        Rect box;
        bool found = false;
        for (int option = 0; option < 4 && !found; ++option) {
            const double bx = option % 2 == 0 ? hit.x + 2 * u : hit.x - 2 * u - bw;
            const double by = option < 2 ? hit.y - bh - 1.4 * u : hit.y + 1.6 * u;
            box = Rect::f(bx, by, bw, bh);
            found = !overlaps(box);
        }
        if (!found) box = Rect::f(std::max(double(area.x) + .5 * u, std::min(hit.x + 2 * u, area.right() - bw - .5 * u)),
                                  std::max(double(area.y) + .5 * u, hit.y - bh - 1.4 * u), bw, bh);
        c_.rounded_rect(box, float(.5 * u), halo);
        const bool on_right = box.x > hit.x;
        c_.line({hit.x, hit.y}, {float(on_right ? box.x : box.right()), float(box.y + box.h / 2.0)}, 1.f, orbit_ink(MUTED));
        for (size_t i = 0; i < lines.size(); ++i)
            say(lines[i].first, size, lines[i].second, box.x + .8 * u, box.y + .3 * u + lh * (i + .5), Anchor::MidLeft);
        placed.push_back(box);
    }
    // The vessel and its own position.
    vessel_icon(ship, s.vessel_type);
    place("SHIP " + descent_latlon(path.front().lat, path.front().lon), 1.6f, VALUE, ship.x, ship.y - .6 * u, 2.4 * u, true, true);
    if (mj) place("MJ (DRAG) " + (d.drag_in ? countdown(*d.drag_in) : ""), 1.6f, GOOD, mj->x, mj->y, 1.6 * u, true, true);

    // Time ticks along the track (seconds from now), about seven at most.
    const double total = path.back().time - path.front().time;
    double tick = 600;
    for (double t : {600.0, 300.0, 120.0, 60.0, 30.0, 15.0, 10.0, 5.0})
        if (total / t <= 7) tick = t;
    for (double t = std::ceil((std::max(0.0, path.front().time) + tick * .3) / tick) * tick; t < path.back().time - tick * .3; t += tick) {
        const auto p = at_time(path, t);
        const auto q = at_time(path, t + std::max(.5, tick * .05));
        if (!p || !q) continue;
        const Pt a = to_screen(p->lat, p->lon), b = to_screen(q->lat, q->lon);
        const double dx = b.x - a.x, dy = b.y - a.y, len = std::max(1e-3, std::hypot(dx, dy));
        const float nx = float(-dy / len * .8 * u), ny = float(dx / len * .8 * u);
        c_.line({a.x - nx, a.y - ny}, {a.x + nx, a.y + ny}, float(std::max(1.5, .25 * u)), orbit_ink(VALUE));
        place(fmt::mmss(t), 1.5f, VALUE, a.x, a.y, 1.3 * u);
    }
    // Landmarks in view: the Space Center, launch sites, contract waypoints.
    for (const DescentSite& site : s.descent ? s.descent->sites : std::vector<DescentSite>{}) {
        const Pt q = to_screen(site.lat, site.lon);
        if (q.x < area.x + u || q.x > area.right() - u || q.y < area.y + u || q.y > area.bottom() - u) continue;
        const float m = float(.75 * u);
        placed.push_back(Rect::f(q.x - m, q.y - 2 * m, 2 * m, 2.7 * m));  // its own mark: no label over it
        const Color ink = site.kind == "waypoint" ? WARN : site.kind == "ksc" ? GOOD : VALUE;
        if (site.kind == "waypoint") {  // KSP's waypoint: a pin
            c_.circle(q.x, q.y - m, m * .75f, orbit_ink(BG));
            c_.ring(q.x, q.y - m, m * .75f, float(std::max(1.0, .2 * u)), orbit_ink(ink));
            c_.line({q.x, q.y - m * .25f}, {q.x, q.y}, float(std::max(1.0, .2 * u)), orbit_ink(ink));
        } else {
            c_.polygon({{q.x, q.y - m}, {q.x + m, q.y + m * .7f}, {q.x - m, q.y + m * .7f}}, orbit_ink(BG), false);
            c_.polygon({{q.x, q.y - m * .6f}, {q.x + m * .6f, q.y + m * .45f}, {q.x - m * .6f, q.y + m * .45f}}, orbit_ink(ink), false);
        }
        place(site.name, 1.6f, ink, q.x, q.y - .4 * u, 1.2 * u, true, true);
    }
    // Biome names, in the biome's own place, wherever they fit clear of everything else, on the same dark backing
    // as every other map label (visual QA 2026-12-06: cream "Midlands" on light ground was unreadable, and a skin's
    // lettering shadow doubled the drop shadow).
    for (const auto& label : descent_map_labels_) {
        const double x = area.x + label.x * area.w, y = area.y + label.y * area.h;
        const Color ink = orbit_crt ? MUTED : Color{236, 232, 214};
        const Rect r = box_for(label.text, 1.7f, x, y, Anchor::Center);
        if (overlaps(r)) {
            if (!place(label.text, 1.7f, ink, x, y, 1.5 * u)) continue;
        } else {
            c_.rounded_rect(r, float(.4 * u), halo);
            say(label.text, 1.7f, ink, x, y, Anchor::Center);
            placed.push_back(r);
        }
    }
}

}  // namespace ksphmi
