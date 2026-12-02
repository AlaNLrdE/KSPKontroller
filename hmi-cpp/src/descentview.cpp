// The DESCENT view (descent.hpp): the side profile of the fall (altitude over ground distance, the terrain, the sea,
// the atmosphere, the impact cross and the suicide-burn mark) and, in the full-screen ORBIT scene, a map of the
// ground around the path drawn from the body's real colour map (KSPHMIBodies). Display members, drawn inside
// Display::orbit's clip with the ORBIT inks (Apollo's green CRT included) and labels (the skins' lettering).
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "display.hpp"
#include "fmt.hpp"
#include "orbitart.hpp"
#include "theme.hpp"

namespace ksphmi {

using namespace theme;

namespace {

constexpr Color EARTH{120, 92, 62}, EARTH_EDGE{176, 140, 96}, SEA{30, 84, 140}, SEA_EDGE{70, 150, 220};

std::string countdown(double seconds) {
    return std::isfinite(seconds) && seconds >= 0 ? "T-" + fmt::duration(seconds) : "--";
}

double wrap180(double lon) {
    lon = std::fmod(lon, 360.0);
    if (lon > 180) lon -= 360;
    if (lon <= -180) lon += 360;
    return lon;
}

std::string latlon(double lat, double lon) {
    return fmt::str("%.2f°%c %.2f°%c", std::fabs(lat), lat >= 0 ? 'N' : 'S', std::fabs(wrap180(lon)),
                    wrap180(lon) >= 0 ? 'E' : 'W');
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
    std::string where = d.biome;
    if (d.water && *d.water && where.empty()) where = "WATER";
    const float big = orbit_detail ? 2.2f : 1.8f, small = orbit_detail ? 1.8f : 1.5f;
    const double badge_y = area.y + 1.4 * u;
    Rect badge = orbit_text(kind, big, d.water && *d.water ? ACCENT : WARN, area.x + .8 * u, badge_y, Anchor::MidLeft);
    if (!where.empty()) badge = orbit_text(where, small, VALUE, badge.right() + 1.2 * u, badge_y, Anchor::MidLeft);
    if (d.radar)
        orbit_text("RADAR " + fmt::distance(*d.radar), small, MUTED, badge.right() + 1.6 * u, badge_y, Anchor::MidLeft);
    if (path.size() < 2) {
        orbit_text("T-IMPACT " + fmt::duration(d.impact_in), big, VALUE, area.centerx(), area.centery(), Anchor::Center);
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
    // Atmosphere entry tick.
    if (d.atmosphere_in)
        if (auto p = at_time(path, *d.atmosphere_in)) {
            const Pt q{X(p->range), Y(p->altitude)};
            c_.ring(q.x, q.y, float(.7 * u), float(std::max(1.0, .18 * u)), orbit_ink(VALUE));
            orbit_text("ENTRY " + countdown(*d.atmosphere_in), small, VALUE, q.x, q.y - 2.2 * u, Anchor::Center);
        }
    // The suicide burn: where to light the engines.
    if (d.burn && d.burn->possible && d.burn->in && *d.burn->in >= 0)
        if (auto p = at_time(path, *d.burn->in)) {
            const Pt q{X(p->range), Y(p->altitude)};
            const float k = float(.8 * u);
            c_.polygon({{q.x, q.y - k}, {q.x + k, q.y}, {q.x, q.y + k}, {q.x - k, q.y}}, orbit_ink(MANEUVER), false);
            last_burn_marker = q;
            orbit_text("BURN " + countdown(*d.burn->in), small, MANEUVER, q.x, q.y - 2.3 * u, Anchor::Center);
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
    const Anchor side = hit.x > box.x + box.w * .75 ? Anchor::MidRight : Anchor::MidLeft;
    const double side_x = side == Anchor::MidRight ? hit.x - 1.2 * u : hit.x + 1.2 * u;
    orbit_text(countdown(d.impact_in), big, BAD, side_x, hit.y - 3.2 * u, side);
    vessel_icon(ship, s.vessel_type);
    last_vessel_marker = ship;
    if (!readouts)
        orbit_text("RANGE " + fmt::distance(path.back().range), small, MUTED, box.right(), floor + 1.1 * u, Anchor::MidRight);

    if (!readouts) return;
    // The small panel's two lines: the impact, then the burn.
    const double y1 = area.bottom() - 3.7 * u, y2 = area.bottom() - 1.4 * u;
    std::string impact = "IMPACT " + countdown(d.impact_in);
    if (d.impact_speed) impact += "  " + fmt::speed(*d.impact_speed);
    orbit_text(impact, small, BAD, area.x + .8 * u, y1, Anchor::MidLeft);
    orbit_text("RANGE " + fmt::distance(path.back().range), small, MUTED, area.right() - .8 * u, y1, Anchor::MidRight);
    std::string burn;
    Color ink = MANEUVER;
    if (!d.burn) burn = "";
    else if (!d.burn->possible) burn = fmt::str("TWR %.2f: CANNOT STOP", d.burn->twr), ink = BAD;
    else if (d.burn->in && *d.burn->in < 0) burn = "BURN NOW", ink = BAD;
    else if (d.burn->in) burn = "BURN " + countdown(*d.burn->in) + " AT " + fmt::distance(d.burn->height);
    if (!burn.empty()) orbit_text(burn, small, ink, area.x + .8 * u, y2, Anchor::MidLeft);
    if (d.drag_in) orbit_text("MJ " + countdown(*d.drag_in), small, GOOD, area.right() - .8 * u, y2, Anchor::MidRight);
}

void Display::descent_map(const Rect& area, const Snapshot& s, const Descent& d) {
    const double u = c_.u;
    const auto& path = d.profile;
    // The window: the path's extent with a margin, equal degrees across and up, unwrapped around the first point.
    const double lon0 = path.front().lon;
    double lat_min = 90, lat_max = -90, lon_min = 1e9, lon_max = -1e9;
    auto unwrap = [&](double lon) { return lon0 + wrap180(lon - lon0); };
    for (const DescentSample& p : path) {
        lat_min = std::min(lat_min, p.lat), lat_max = std::max(lat_max, p.lat);
        lon_min = std::min(lon_min, unwrap(p.lon)), lon_max = std::max(lon_max, unwrap(p.lon));
    }
    if (d.drag_lat && d.drag_lon) {
        lat_min = std::min(lat_min, *d.drag_lat), lat_max = std::max(lat_max, *d.drag_lat);
        lon_min = std::min(lon_min, unwrap(*d.drag_lon)), lon_max = std::max(lon_max, unwrap(*d.drag_lon));
    }
    const double aspect = double(area.w) / std::max(1, area.h);
    double span = std::max({(lon_max - lon_min) * 1.3, (lat_max - lat_min) * 1.3 * aspect, 8.0});
    span = std::min(360.0, std::pow(1.25, std::ceil(std::log(span) / std::log(1.25))));  // steps: no rebuild per frame
    const double step = span / 40;
    const double clon = std::round((lon_min + lon_max) / 2 / step) * step;
    double clat = std::round((lat_min + lat_max) / 2 / step) * step;
    const double lat_span = span / aspect;
    clat = std::max(-90 + lat_span / 2, std::min(90 - lat_span / 2, clat));
    auto to_screen = [&](double lat, double lon) {
        return Pt{float(area.x + (unwrap(lon) - clon) / span * area.w + area.w / 2.0),
                  float(area.y - (lat - clat) / lat_span * area.h + area.h / 2.0)};
    };

    // The ground: the game's colour map (KSP's map layout: column 1 - (lon - 90) / 360, top row north), cached.
    const auto look = OrbitArt::look(s.body);
    const int mw = std::max(16, area.w / 2), mh = std::max(8, area.h / 2);
    const std::string key = s.body + "#" + (look ? look->hash : "-") + fmt::str("#%d#%d#%g#%g#%g#%d", mw, mh, span, clon, clat, int(orbit_crt));
    if (key != descent_map_key_) {
        if (descent_map_) SDL_DestroyTexture(descent_map_), descent_map_ = nullptr;
        descent_map_key_ = key;
        std::vector<uint32_t> pixels(size_t(mw) * size_t(mh));
        const Color flat{78, 80, 86};  // no look from the game: plain ground
        for (int y = 0; y < mh; ++y)
            for (int x = 0; x < mw; ++x) {
                const double lat = clat - ((y + .5) / mh - .5) * lat_span, lon = clon + ((x + .5) / mw - .5) * span;
                int r = flat.r, g = flat.g, b = flat.b;
                if (look && std::fabs(lat) <= 90) {
                    double col = 1 - std::fmod(std::fmod(lon - 90, 360.0) + 360.0, 360.0) / 360.0;
                    const int px = std::min(look->width - 1, std::max(0, int(col * look->width)));
                    const int py = std::min(look->height - 1, std::max(0, int((90 - lat) / 180 * look->height)));
                    const size_t i = (size_t(py) * size_t(look->width) + size_t(px)) * 3;
                    r = look->rgb[i], g = look->rgb[i + 1], b = look->rgb[i + 2];
                }
                if (orbit_crt) {
                    const double light = std::pow((.2126 * r + .7152 * g + .0722 * b) / 255, .72);
                    r = int(7 + 43 * light), g = int(19 + 218 * light), b = int(8 + 68 * light);
                }
                pixels[size_t(y) * size_t(mw) + size_t(x)] = 0xff000000u | uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b);
            }
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), mw, mh, 32, mw * 4, SDL_PIXELFORMAT_ARGB8888);
        if (surface) {
            descent_map_ = SDL_CreateTextureFromSurface(c_.renderer(), surface);
            SDL_FreeSurface(surface);
        }
    }
    if (descent_map_) c_.image(descent_map_, float(area.x), float(area.y), float(area.w), float(area.h));
    else c_.fill_rect(float(area.x), float(area.y), float(area.w), float(area.h), orbit_ink(ATMOSPHERE));
    last_descent_map = true;
    // A graticule every few degrees.
    const double every = span > 120 ? 30 : span > 40 ? 10 : span > 15 ? 5 : 2;
    const Color grid = orbit_crt ? Color{20, 70, 34} : Color{0, 0, 0, 90};
    for (double lon = std::ceil((clon - span / 2) / every) * every; lon <= clon + span / 2; lon += every) {
        const float x = to_screen(clat, lon).x;
        c_.line({x, float(area.y)}, {x, float(area.bottom())}, 1.f, grid);
    }
    for (double lat = std::ceil((clat - lat_span / 2) / every) * every; lat <= clat + lat_span / 2; lat += every) {
        const float y = to_screen(lat, clon).y;
        c_.line({float(area.x), y}, {float(area.right()), y}, 1.f, grid);
    }
    // The ground track, the vessel, MechJeb's landing and the impact.
    std::vector<Pt> track;
    for (const DescentSample& p : path) track.push_back(to_screen(p.lat, p.lon));
    orbit_line(track, false, float(std::max(2.0, .3 * u)), ACCENT);
    if (d.drag_lat && d.drag_lon) {
        const Pt q = to_screen(*d.drag_lat, *d.drag_lon);
        c_.ring(q.x, q.y, float(1.0 * u), float(std::max(1.5, .25 * u)), orbit_ink(GOOD));
        orbit_text("MJ (DRAG) " + (d.drag_in ? countdown(*d.drag_in) : ""), 1.7f, GOOD, q.x, q.y + 1.4 * u, Anchor::MidTop);
    }
    const Pt hit = to_screen(d.lat, d.lon);
    const float k = float(1.1 * u), w = float(std::max(2.0, .38 * u));
    c_.line({hit.x - k, hit.y - k}, {hit.x + k, hit.y + k}, w + float(.3 * u), orbit_ink(BG));
    c_.line({hit.x - k, hit.y + k}, {hit.x + k, hit.y - k}, w + float(.3 * u), orbit_ink(BG));
    c_.line({hit.x - k, hit.y - k}, {hit.x + k, hit.y + k}, w, orbit_ink(BAD));
    c_.line({hit.x - k, hit.y + k}, {hit.x + k, hit.y - k}, w, orbit_ink(BAD));
    vessel_icon(track.front(), s.vessel_type);
    const std::string where = latlon(d.lat, d.lon);
    const double tw = c_.text_width(c_.font(1.8f), where);
    c_.fill_rect(float(area.x), float(area.bottom() - 2.7 * u), float(tw + 1.6 * u), float(2.7 * u), orbit_crt ? Color{0, 8, 3, 200} : Color{8, 11, 16, 200});
    orbit_text(where, 1.8f, VALUE, area.x + .8 * u, area.bottom() - 1.3 * u, Anchor::MidLeft);
    if (!look) orbit_text("NO GROUND MAP FROM THE GAME", 1.5f, MUTED, area.right() - .8 * u, area.bottom() - 1.3 * u, Anchor::MidRight);
}

}  // namespace ksphmi
