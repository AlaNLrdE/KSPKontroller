#include "scansatscene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "camerascene.hpp"
#include "fmt.hpp"
#include "theme.hpp"
#include "vec.hpp"

namespace ksphmi {
namespace {

constexpr double ZOOM_LINE = 2.6;       ///< the ZOOM inset's line under its picture
constexpr double TITLE = 4.2;           ///< a frame's title row
constexpr double FLASH_SECONDS = 6;     ///< how long SET TARGET's answer shows
constexpr double D2R = PI / 180;

const char* const TYPE_KEYS[4] = {"ALTIMETRY", "SLOPE", "BIOME", "VISUAL"};
const char* const PROJECTION_KEYS[3] = {"RECT", "KAV-VII", "POLAR"};
const char* const ZOOM_KEYS[4] = {"ZOOM -", "ZOOM +", "VESSEL", "SET TARGET"};
const char* const SITE_LABELS[6] = {"POSITION", "BIOME", "ELEVATION", "SLOPE", "RESOURCE", "TARGET"};

/// Status colours on the panel, darkened on a light painted panel (dark lettering), as the ORBIT scene does.
struct Inks {
    Color text, dim, value, good, warn, bad;
    explicit Inks(CockpitPainter& p) {
        text = p.ink(), dim = p.dim_ink();
        value = p.in_data_module() ? p.value_ink() : text;
        const bool light = theme::dark_lettering(text);
        good = light ? theme::PLATE_GOOD : theme::GOOD;
        warn = light ? theme::PLATE_CAUTION : theme::WARN;
        bad = light ? theme::PLATE_WARNING : theme::BAD;
    }
};

/// The overlays on SCANsat's picture: light marks with a dark edge, readable on every map colour.
struct MapInks {
    Color text{246, 246, 238}, edge{12, 14, 16}, vessel = theme::ACCENT, known = theme::ACCENT,
        unknown = theme::WARN, waypoint{255, 150, 40}, target = theme::GOOD, focus{255, 255, 255},
        track{235, 240, 245}, empty{150, 156, 160};
};

bool inside(const Rect& r, int x, int y) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); }

double wrap180(double lon) { return std::fmod(std::fmod(lon + 180.0, 360.0) + 360.0, 360.0) - 180.0; }

/// The whole map's framing (no zoom) for `projection` at `w` x `h` pixels: what a map not yet drawn will show.
ScansatMap full_framing(ScansatProjection projection, int w, int h) {
    ScansatMap m;
    m.projection = projection, m.width = w, m.height = h, m.scale = w / 360.0, m.lon_offset = 0, m.lat_offset = 0;
    return m;
}

/// A point of the body on `shown` drawn in `r`: canvas pixels; false off the picture.
bool place(const ScansatMap& m, const Rect& r, double lat, double lon, double& x, double& y) {
    double px = 0, py = 0;
    if (!m.width || !m.height || !m.to_pixel(lat, lon, px, py)) return false;
    x = r.x + px * r.w / m.width, y = r.y + py * r.h / m.height;
    return x >= r.x && x <= r.right() && y >= r.y && y <= r.bottom();
}

/// Text with a dark edge (over the map's colours).
void edged(Canvas& c, CockpitPainter& p, const std::string& s, float units, Color ink, Color edge, double x, double y,
           Anchor a, double room = 0) {
    const double o = std::max(1.0, .12 * c.u);
    for (const auto& d : {std::pair<double, double>{-o, 0}, {o, 0}, {0, -o}, {0, o}})
        p.text(c, s, units, edge, x + d.first, y + d.second, a, room);
    p.text(c, s, units, ink, x, y, a, room);
}

/// A point-of-interest mark at (x, y): a disc with "!" (identified), "?" (detected), a diamond (waypoint), a
/// cross (SCANsat's landing target).
void mark(Canvas& c, CockpitPainter& p, const MapInks& k, const ScansatPoi& poi, double x, double y, double r) {
    const float fx = float(x), fy = float(y), fr = float(r), w = float(std::max(1.5, .26 * c.u));
    switch (poi.kind) {
        case ScansatPoi::Kind::Anomaly: {
            const Color col = poi.identified ? k.known : k.unknown;
            c.circle(fx, fy, fr + w, k.edge);
            c.circle(fx, fy, fr, col);
            p.text(c, poi.identified ? "!" : "?", float(r * 1.5 / c.u), k.edge, x, y, Anchor::Center);
            break;
        }
        case ScansatPoi::Kind::Waypoint:
            c.polygon({{fx, fy - fr - w}, {fx + fr + w, fy}, {fx, fy + fr + w}, {fx - fr - w, fy}}, k.edge);
            c.polygon({{fx, fy - fr}, {fx + fr, fy}, {fx, fy + fr}, {fx - fr, fy}}, k.waypoint);
            break;
        case ScansatPoi::Kind::Target: {
            const float a = fr * 1.6f, gap = fr * .45f;
            for (Color col : {k.edge, k.target}) {
                const float ww = col == k.edge ? w * 2.2f : w;
                c.line({fx - a, fy}, {fx - gap, fy}, ww, col), c.line({fx + gap, fy}, {fx + a, fy}, ww, col);
                c.line({fx, fy - a}, {fx, fy - gap}, ww, col), c.line({fx, fy + gap}, {fx, fy + a}, ww, col);
            }
            break;
        }
    }
}

/// The zoom's focus: a broken ring around (x, y).
void focus_ring(Canvas& c, const MapInks& k, double x, double y, double r) {
    const float w = float(std::max(1.5, .24 * c.u));
    for (int i = 0; i < 4; ++i) {
        const double a0 = (i * 90 + 15) * D2R, a1 = (i * 90 + 75) * D2R;
        Pt prev{float(x + r * std::cos(a0)), float(y + r * std::sin(a0))};
        for (int s = 1; s <= 6; ++s) {
            const double a = a0 + (a1 - a0) * s / 6;
            const Pt next{float(x + r * std::cos(a)), float(y + r * std::sin(a))};
            c.line(prev, next, w, k.focus);
            prev = next;
        }
    }
}

void vessel_mark(Canvas& c, const MapInks& k, double x, double y, double r) {
    const float w = float(std::max(1.5, .24 * c.u));
    c.circle(float(x), float(y), float(r + w), k.edge);
    c.circle(float(x), float(y), float(r), k.vessel);
    c.line({float(x - r * 2.0), float(y)}, {float(x - r * 1.2), float(y)}, w, k.vessel);
    c.line({float(x + r * 1.2), float(y)}, {float(x + r * 2.0), float(y)}, w, k.vessel);
}

/// The overlays on one picture: track, points of interest, the vessel, the focus. `labels`: names beside the marks.
void overlays(Canvas& c, CockpitPainter& p, const ScansatMap& m, const Rect& r, const ScansatReport& rep,
              const ScansatControl& ctl, const std::optional<ScansatControl::Centre>& centre, bool labels) {
    const double u = c.u;
    const MapInks k;
    double x = 0, y = 0;
    if (ctl.track && ctl.track_points().size() > 1) {
        const float w = float(std::max(1.0, .18 * u));
        bool have = false;
        double px = 0, py = 0;
        int n = 0;
        for (const auto& pt : ctl.track_points()) {
            double qx = 0, qy = 0;
            const bool ok = place(m, r, pt.first, pt.second, qx, qy);
            // dotted: every other segment, broken where the track leaves the picture or wraps round it
            if (ok && have && std::hypot(qx - px, qy - py) < r.w / 4.0 && (n++ % 2 == 0))
                c.line({float(px), float(py)}, {float(qx), float(qy)}, w, k.track);
            have = ok, px = qx, py = qy;
        }
    }
    const double mr = std::max(4.0, .85 * u);
    // Names beside the marks, the vessel's first, then the landing target's, then the rest in the report's order; a
    // name that would run into one already placed is left out (two points a few km apart in the zoom).
    struct Label {
        std::string text;
        double x, y, room;
        int rank;
    };
    std::vector<Label> names;
    for (const ScansatPoi& poi : scansat_pois(rep)) {
        const bool waypoint = poi.kind != ScansatPoi::Kind::Anomaly;
        if (waypoint ? !ctl.waypoints : !ctl.sites) continue;
        if (!place(m, r, poi.lat, poi.lon, x, y)) continue;
        mark(c, p, k, poi, x, y, mr);
        if (labels && !poi.name.empty())
            names.push_back({poi.name, x + mr * 1.8, y, std::max(0.0, r.right() - x - mr * 2),
                             poi.kind == ScansatPoi::Kind::Target ? 1 : 2});
    }
    if (rep.has_vessel && place(m, r, rep.lat, rep.lon, x, y)) {
        vessel_mark(c, k, x, y, mr * .9);
        if (labels && !rep.vessel.empty())
            names.push_back({rep.vessel, x + mr * 2.4, y - mr * 1.6, std::max(0.0, r.right() - x - mr * 2.6), 0});
    }
    std::stable_sort(names.begin(), names.end(), [](const Label& a, const Label& b) { return a.rank < b.rank; });
    std::vector<Rect> placed;
    for (const Label& n : names) {
        const double w = std::min(n.room, double(p.measure(c, n.text, 1.4f))), h = 1.9 * u;
        const Rect box = Rect::f(n.x - .2 * u, n.y - h / 2, w + .4 * u, h);
        if (std::any_of(placed.begin(), placed.end(), [&](const Rect& o) { return o.collides(box); })) continue;
        placed.push_back(box);
        edged(c, p, n.text, 1.4f, k.text, k.edge, n.x, n.y, Anchor::MidLeft, n.room);
    }
    if (centre && place(m, r, centre->focus_lat, centre->focus_lon, x, y)) focus_ring(c, k, x, y, mr * 2.2);
}

/// A nice length for the zoom's scale bar, about a quarter of `span` metres: 1, 2 or 5 times a power of ten.
double nice_length(double span) {
    const double want = span / 4, p = std::pow(10.0, std::floor(std::log10(want)));
    for (double f : {5.0, 2.0, 1.0})
        if (f * p <= want) return f * p;
    return p;
}

std::string metres_text(double m) {
    if (m >= 1000) return fmt::str("%.0f km", m / 1000);
    return fmt::str("%.0f m", m);
}

std::string percent(double v) { return std::isfinite(v) ? fmt::str("%.0f %%", v) : std::string("--"); }

/// Scanner state colours: ideal green, in range plain, too low / high amber, off or dark dim.
Color scanner_ink(ScansatScanner::State st, const Inks& k) {
    switch (st) {
        case ScansatScanner::State::Ideal: return k.good;
        case ScansatScanner::State::Ok: return k.text;
        case ScansatScanner::State::TooLow:
        case ScansatScanner::State::TooHigh: return k.warn;
        default: return k.dim;
    }
}

/// "SAR ALT LO" style: the scan types a scanner covers.
std::string types_text(uint32_t types) {
    std::string out;
    for (int i = 0; i < SCAN_TYPES; ++i)
        if (types & (1u << i)) out += (out.empty() ? "" : "  ") + std::string(scan_type_label(ScanType(i)));
    return out;
}

/// "SCAN RADAR Altimetry Sensor" -> "SCAN RADAR ALTIMETRY SENSOR" (scanner names are part titles).
std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

}  // namespace

ScansatSceneLayout scansat_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, gap = 1.6 * u, bottom = H - 2.0 * u;
    ScansatSceneLayout l;
    l.ribbon = ribbon_layout(c);
    const bool portrait = main_portrait(c);
    const double top = portrait ? l.ribbon.ribbon.bottom() + 1.6 * u : 16.5 * u;
    const double keys_h = 4.4 * u, legend_h = 2.8 * u;
    // The map frame's inside: the title row, the picture, the legend and the buttons.
    auto map_frame = [&](const Rect& f) {
        l.map_frame = f;
        const double ix = f.x + 1.2 * u, iw = f.w - 2.4 * u;
        const double keys_y = f.bottom() - 1.2 * u - keys_h;
        l.legend = Rect::f(ix, keys_y - 1.0 * u - legend_h, iw, legend_h);
        const Rect area = Rect::f(ix, f.y + TITLE * u, iw, l.legend.y - .8 * u - (f.y + TITLE * u));
        l.map = letterbox(area, 2.0);
        // ALTIMETRY SLOPE BIOME VISUAL | RECT KAV-VII POLAR | ORE COLOUR: nine keys, two wider gaps between groups.
        const double kg = .6 * u, group = 2.4 * u, kw = (iw - 6 * kg - 2 * group) / 9;
        double x = ix;
        for (size_t i = 0; i < 4; ++i, x += kw + kg) l.types[i] = Rect::f(x, keys_y, kw, keys_h);
        x += group - kg;
        for (size_t i = 0; i < 3; ++i, x += kw + kg) l.projections[i] = Rect::f(x, keys_y, kw, keys_h);
        x += group - kg;
        l.resource = Rect::f(x, keys_y, kw, keys_h);
        l.colour = Rect::f(x + kw + kg, keys_y, kw, keys_h);
    };
    auto zoom_frame = [&](const Rect& f, double max_h) {
        l.zoom_frame = f;
        const double iw = f.w - 2.4 * u, kh = 3.6 * u;
        // the picture, a 2.6u line (what the zoom is locked on, SET TARGET's answer) and the keys
        const double zh = std::max(0.0, std::min({iw / 2, max_h, f.h - (TITLE + ZOOM_LINE + 3.6 + 1.0) * u}));
        l.zoom = Rect::f(f.x + 1.2 * u + (iw - zh * 2) / 2, f.y + TITLE * u, zh * 2, zh);
        const double ky = f.bottom() - 1.0 * u - kh, kg = .6 * u, kw = (iw - 3 * kg) / 4;
        for (size_t i = 0; i < 4; ++i) l.zoom_keys[i] = Rect::f(f.x + 1.2 * u + i * (kw + kg), ky, kw, kh);
    };
    auto zoom_height = [&](double w, double max_img) {
        return (TITLE + ZOOM_LINE + 3.6 + 1.0) * u + std::min((w - 2.4 * u) / 2, max_img);
    };
    auto poi_frame = [&](const Rect& f) {
        l.poi_frame = f;
        // < PREV and NEXT > along the frame's bottom (the count of points at their left), the rows above them
        const double kw = 7.0 * u, kh = 3.2 * u;
        l.next = Rect::f(f.right() - 1.2 * u - kw, f.bottom() - .9 * u - kh, kw, kh);
        l.prev = Rect::f(l.next.x - .6 * u - kw, l.next.y, kw, kh);
        l.poi_header = Rect::f(f.x + 1.2 * u, f.y + TITLE * u, f.w - 2.4 * u, 2.4 * u);
        const double rh = 3.3 * u;
        for (double y = l.poi_header.bottom() + .3 * u; y + rh <= l.next.y - .5 * u; y += rh)
            l.poi_rows.push_back(Rect::f(l.poi_header.x, y, l.poi_header.w, rh));
    };
    auto site_frame = [&](const Rect& f) {
        l.site_frame = f;
        const double rh = std::min(2.9 * u, (f.h - (TITLE + .8) * u) / 6);
        for (int i = 0; i < 6; ++i)
            l.site_rows.push_back(Rect::f(f.x + 1.2 * u, f.y + TITLE * u + i * rh, f.w - 2.4 * u, rh));
    };
    const double site_h = (TITLE + 6 * 2.9 + .8) * u;
    if (portrait) {
        // The main screen's portrait canvas: the map across the width, ZOOM beside POINTS OF INTEREST, then SCANNERS
        // beside COVERAGE over SELECTED SITE.
        const double w = W - 2 * m, half = (w - gap) / 2;
        const double map_h = (w - 2.4 * u) / 2 + (TITLE + .8 + 2.8 + 1.0 + 4.4 + 1.2) * u;
        map_frame(Rect::f(m, top, w, map_h));
        const double row2 = l.map_frame.bottom() + gap, zh = zoom_height(half, 24 * u);
        zoom_frame(Rect::f(m, row2, half, zh), 24 * u);
        poi_frame(Rect::f(m + half + gap, row2, half, zh));
        const double row3 = row2 + zh + gap, rest = bottom - row3;
        l.scanners = Rect::f(m, row3, half, rest);
        const double cov_h = std::max(16.0 * u, rest - site_h - gap);
        l.coverage = Rect::f(m + half + gap, row3, half, cov_h);
        site_frame(Rect::f(m + half + gap, l.coverage.bottom() + gap, half, bottom - l.coverage.bottom() - gap));
        return l;
    }
    // Landscape: the map on the left over SCANNERS beside COVERAGE; ZOOM, POINTS OF INTEREST and SELECTED SITE in
    // the right column. The map frame is as wide as its 2:1 picture needs (the column takes the rest).
    const double low_h = 24.0 * u, map_h = bottom - top - gap - low_h;
    const double pic_h = map_h - (TITLE + .8 + 2.8 + 1.0 + 4.4 + 1.2) * u;
    const double left_w = std::max(70.0 * u, std::min((W - 2 * m - gap) * .68, pic_h * 2 + 2.4 * u));
    map_frame(Rect::f(m, top, left_w, map_h));
    const double half = (left_w - gap) / 2, low_y = l.map_frame.bottom() + gap;
    l.scanners = Rect::f(m, low_y, half, bottom - low_y);
    l.coverage = Rect::f(m + half + gap, low_y, left_w - half - gap, bottom - low_y);
    const double rx = m + left_w + gap, rw = W - m - rx;
    const double zh = zoom_height(rw, 20 * u);
    zoom_frame(Rect::f(rx, top, rw, zh), 20 * u);
    site_frame(Rect::f(rx, bottom - site_h, rw, site_h));
    poi_frame(Rect::f(rx, l.zoom_frame.bottom() + gap, rw, l.site_frame.y - gap - (l.zoom_frame.bottom() + gap)));
    return l;
}

std::optional<ScansatHit> scansat_scene_hit(const ScansatSceneLayout& l, const ScansatMap* map,
                                            ScansatProjection projection, const std::vector<ScansatPoiRow>& rows,
                                            int x, int y) {
    auto hit = [](ScansatHit::Kind k, int i = 0) {
        ScansatHit h;
        h.kind = k, h.index = i;
        return h;
    };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (inside(l.ribbon.tabs[size_t(i)], x, y)) return hit(ScansatHit::Tab, i);
    for (int i = 0; i < 4; ++i)
        if (inside(l.types[size_t(i)], x, y)) return hit(ScansatHit::Type, i);
    for (int i = 0; i < 3; ++i)
        if (inside(l.projections[size_t(i)], x, y)) return hit(ScansatHit::Projection, i);
    if (inside(l.resource, x, y)) return hit(ScansatHit::Resource);
    if (inside(l.colour, x, y)) return hit(ScansatHit::Colour);
    static const ScansatHit::Kind zoom_kinds[4] = {ScansatHit::ZoomOut, ScansatHit::ZoomIn, ScansatHit::Vessel,
                                                  ScansatHit::Target};
    for (int i = 0; i < 4; ++i)
        if (inside(l.zoom_keys[size_t(i)], x, y)) return hit(zoom_kinds[i]);
    if (inside(l.prev, x, y)) return hit(ScansatHit::Prev);
    if (inside(l.next, x, y)) return hit(ScansatHit::Next);
    for (size_t i = 0; i < l.poi_rows.size() && i < rows.size(); ++i)
        if (inside(l.poi_rows[i], x, y)) {
            ScansatHit h = hit(ScansatHit::Poi, int(i));
            h.lat = rows[i].poi.lat, h.lon = rows[i].poi.lon;
            return h;
        }
    if (inside(l.map, x, y)) {
        const ScansatMap framing = map ? *map : full_framing(projection, 720, 360);
        double lat = 0, lon = 0;
        const double px = (x - l.map.x + .5) * framing.width / double(l.map.w);
        const double py = (y - l.map.y + .5) * framing.height / double(l.map.h);
        if (!framing.to_body(px, py, lat, lon)) return std::nullopt;  // off a polar map's discs
        ScansatHit h = hit(ScansatHit::MapPoint);
        h.lat = lat, h.lon = lon;
        return h;
    }
    return std::nullopt;
}

ScansatNotice scansat_notice(const Snapshot& s) {
    if (s.game == "ksp2") return {"NO SCANSAT IN KSP 2", "SCANsat is a KSP 1 mod"};
    const ScansatReport* r = s.scansat.get();
    if (!r) {
        if (s.scansat_problem.empty()) return {"READING SCANSAT...", ""};
        return {"NO SCANSAT DATA", s.scansat_problem + " (KSPSerialIO.Hmi with SCANsat support)"};
    }
    switch (r->status) {
        case ScansatReport::Status::Missing: return {"SCANSAT NOT INSTALLED", "install SCANsat 22 in KSP to map bodies"};
        case ScansatReport::Status::NoBody: return {"NO BODY TO MAP", "SCANsat maps the active vessel's body"};
        case ScansatReport::Status::Error: return {"SCANSAT ERROR", r->error};
        default: break;
    }
    if (!s.scansat_map) {
        if (!s.scansat_map_problem.empty()) return {"NO MAP FROM SCANSAT", s.scansat_map_problem};
        if (s.scansat_map_progress >= 0)
            return {fmt::str("SCANSAT IS DRAWING THE MAP  %.0f %%", s.scansat_map_progress * 100), ""};
        return {"ASKING SCANSAT FOR THE MAP...", ""};
    }
    return {};
}

std::string scansat_reply_text(const std::string& command, const std::string& reply) {
    const bool clear = command.rfind("target.clear", 0) == 0;
    if (reply == "ok") return clear ? "LANDING TARGET CLEARED" : "LANDING TARGET SET";
    if (reply == "off") return "SET TARGET IS OFF: HmiScansatTarget = 1 in the plugin's config.xml turns it on";
    if (reply == "unavailable") return "SCANSAT CANNOT CHANGE THE TARGET NOW";
    if (reply == "invalid") return "SCANSAT DID NOT TAKE THAT TARGET";
    return reply.empty() ? std::string() : upper(reply);
}

void paint_scansat_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const ScansatView& view,
                         const std::function<void(int, const Rect&, const ScansatMap&)>& image) {
    const ScansatSceneLayout l = scansat_scene_layout(c);
    const double u = c.u;
    paint_ribbon(c, art, FlightScene::Scansat, p);
    if (art) {
        p.frame(c, l.map_frame, "SCANSAT");
        c.rounded_rect(l.map.inflate(.8 * u, .8 * u), float(.4 * u), p.well());
        p.frame(c, l.zoom_frame, "ZOOM");
        c.rounded_rect(l.zoom.inflate(.8 * u, .8 * u), float(.4 * u), p.well());
        p.frame(c, l.poi_frame, "POINTS OF INTEREST");
        p.frame(c, l.site_frame, "SELECTED SITE");
        p.frame(c, l.scanners, "SCANNERS");
        p.frame(c, l.coverage, "COVERAGE");
        for (size_t i = 0; i < 4; ++i) p.lamp(c, l.types[i], TYPE_KEYS[i], Lamp::Off, true);
        for (size_t i = 0; i < 3; ++i) p.lamp(c, l.projections[i], PROJECTION_KEYS[i], Lamp::Off, true);
        p.lamp(c, l.resource, "ORE", Lamp::Off, true);
        p.lamp(c, l.colour, "COLOUR", Lamp::Off, true);
        for (size_t i = 0; i < 4; ++i) p.lamp(c, l.zoom_keys[i], ZOOM_KEYS[i], Lamp::Off, true);
        p.lamp(c, l.prev, "< PREV", Lamp::Off, true);
        p.lamp(c, l.next, "NEXT >", Lamp::Off, true);
        const Rect& h = l.poi_header;
        const double cy = h.centery();
        p.text(c, "NAME", 1.3f, p.dim_ink(), h.x, cy, Anchor::MidLeft);
        p.text(c, "DIST", 1.3f, p.dim_ink(), h.x + h.w * .64, cy, Anchor::MidRight);
        p.text(c, "BRG", 1.3f, p.dim_ink(), h.x + h.w * .78, cy, Anchor::MidRight);
        p.text(c, "STATE", 1.3f, p.dim_ink(), h.right(), cy, Anchor::MidRight);
        for (size_t i = 0; i < l.site_rows.size(); ++i)
            p.text(c, SITE_LABELS[i], 1.4f, p.dim_ink(), l.site_rows[i].x, l.site_rows[i].centery(), Anchor::MidLeft,
                   l.site_rows[i].w * .4);
        return;
    }
    const Inks k(p);
    const MapInks mk;
    static const ScansatControl defaults;
    const ScansatControl& ctl = view.control ? *view.control : defaults;
    const ScansatReport* r = s.scansat.get();
    const bool ok = r && r->ok();
    const auto rows = ok ? scansat_poi_rows(*r, s.body_radius) : std::vector<ScansatPoiRow>{};
    const auto centre = ok ? ctl.centre(r, s.body_radius) : std::nullopt;
    // Lit keys.
    for (size_t i = 0; i < 4; ++i) p.lamp(c, l.types[i], TYPE_KEYS[i], int(ctl.type) == int(i) ? Lamp::White : Lamp::Off, false);
    for (size_t i = 0; i < 3; ++i)
        p.lamp(c, l.projections[i], PROJECTION_KEYS[i], int(ctl.projection) == int(i) ? Lamp::White : Lamp::Off, false);
    const std::string resource = ScansatControl::resource_name(r);
    std::string resource_key = "ORE";
    if (r)
        for (const auto& res : r->resources)
            if (res.name == resource && !res.display.empty()) resource_key = upper(res.display);
    p.lamp(c, l.resource, resource_key, ctl.resource && !resource.empty() ? Lamp::White : Lamp::Off, false);
    p.lamp(c, l.colour, "COLOUR", ctl.colour ? Lamp::White : Lamp::Off, false);
    p.lamp(c, l.zoom_keys[2], "VESSEL", ctl.focus == ScansatControl::Focus::Vessel ? Lamp::White : Lamp::Off, false);
    if (centre && centre->target) p.lamp(c, l.zoom_keys[3], "CLEAR TARGET", Lamp::Green, false);
    // The map frame's live title: body and map type.
    const std::string body = ok ? upper(r->body) : std::string();
    if (!body.empty())
        p.text(c, body + "  \xC2\xB7  " + map_type_label(ctl.type), 1.8f, k.text, l.map_frame.right() - 1.4 * u,
               l.map_frame.y + 2.1 * u, Anchor::MidRight, l.map_frame.w * .55);
    // The map, its overlays, or why there is none.
    const ScansatNotice notice = scansat_notice(s);
    if (notice.headline.empty() && s.scansat_map) {
        const ScansatMap& m = *s.scansat_map;
        if (image) image(0, l.map, m);
        const Rect keep = c.clip();
        c.set_clip(l.map);
        overlays(c, p, m, l.map, *r, ctl, centre, true);
        c.set_clip(keep);
        if (s.scansat_map_progress >= 0 && s.scansat_map_progress < 1)  // a newer map on its way
            edged(c, p, fmt::str("DRAWING %.0f %%", s.scansat_map_progress * 100), 1.4f, mk.text, mk.edge,
                  l.map.right() - .8 * u, l.map.bottom() - 1.4 * u, Anchor::MidRight);
    } else {
        p.text(c, notice.headline, 2.6f, mk.empty, l.map.centerx(), l.map.centery() - 1.4 * u, Anchor::Center,
               l.map.w - 4 * u);
        if (!notice.hint.empty())
            p.text(c, notice.hint, 1.5f, mk.empty, l.map.centerx(), l.map.centery() + 2.4 * u, Anchor::Center,
                   l.map.w - 4 * u);
    }
    // The legend: altimetry's colours from the body's minimum to its maximum, else the type's name; then the
    // coverage the map shows.
    {
        const Rect& g = l.legend;
        const double cy = g.centery();
        double right = g.right();
        if (ok) {
            const std::string cov = std::string(map_type_label(ctl.type)) + "  " + percent(ctl.type_coverage(*r)) + "  SCANNED";
            p.text(c, cov, 1.5f, k.text, right, cy, Anchor::MidRight, g.w * .4);
            right -= p.measure(c, cov, 1.5f) + 2 * u;
        }
        if (ok && ctl.type == ScansatMapType::Altimetry && r->legend_colors.size() > 1) {
            const std::string lo = fmt::str("%.1f km", r->legend_min / 1000), hi = fmt::str("%.1f km", r->legend_max / 1000);
            const double lw = p.measure(c, lo, 1.4f), hw = p.measure(c, hi, 1.4f);
            p.text(c, lo, 1.4f, k.dim, g.x, cy, Anchor::MidLeft);
            const double bx = g.x + lw + .8 * u, bw = std::max(0.0, right - hw - 1.6 * u - bx);
            const size_t n = r->legend_colors.size();
            const int steps = 48;
            for (int i = 0; i < steps && bw > 0; ++i) {
                const double t = (i + .5) / steps * (n - 1);
                const size_t a = std::min(n - 1, size_t(t)), b = std::min(n - 1, a + 1);
                const double f = t - a;
                auto ch = [&](int shift) {
                    const double x0 = (r->legend_colors[a] >> shift) & 255, x1 = (r->legend_colors[b] >> shift) & 255;
                    return uint8_t(std::lround(x0 + (x1 - x0) * f));
                };
                c.fill_rect(float(bx + bw * i / steps), float(g.y + .5 * u), float(bw / steps + 1), float(g.h - u),
                            Color{ch(16), ch(8), ch(0), 255});
            }
            p.text(c, hi, 1.4f, k.dim, bx + bw + .8 * u, cy, Anchor::MidLeft);
        } else if (ok) {
            const char* what = ctl.type == ScansatMapType::Slope   ? "SLOPE: FLAT TO STEEP"
                               : ctl.type == ScansatMapType::Biome ? "BIOMES AS SCANSAT COLOURS THEM"
                               : ctl.type == ScansatMapType::Visual ? "VISUAL MAP"
                                                                    : "";
            p.text(c, what, 1.4f, k.dim, g.x, cy, Anchor::MidLeft, std::max(0.0, right - g.x - u));
        }
    }
    // ZOOM.
    if (centre)
        p.text(c, fmt::str("%.0fX  \xC2\xB7  ", ctl.zoom()) + centre->name, 1.8f, k.text, l.zoom_frame.right() - 1.4 * u,
               l.zoom_frame.y + 2.1 * u, Anchor::MidRight, l.zoom_frame.w * .62);
    if (ok && s.scansat_zoom) {
        const ScansatMap& z = *s.scansat_zoom;
        if (image) image(1, l.zoom, z);
        const Rect keep = c.clip();
        c.set_clip(l.zoom);
        overlays(c, p, z, l.zoom, *r, ctl, centre, true);
        // The scale bar: SCANsat's zoom map is a RECT map, so a degree of longitude is the radius times cos(lat).
        if (s.body_radius > 0 && z.scale > 0) {
            const double lat = centre ? centre->lat : 0;
            const double metres_per_px = s.body_radius * D2R * std::cos(lat * D2R) / z.scale * z.width / l.zoom.w;
            if (metres_per_px > 0) {
                const double len = nice_length(metres_per_px * l.zoom.w);
                const double bw = len / metres_per_px, bx = l.zoom.x + 1.2 * u, by = l.zoom.bottom() - 1.4 * u;
                const std::string t = metres_text(len);
                const double tw = p.measure(c, t, 1.3f);
                c.fill_rect(float(bx - .4 * u), float(by - 1.8 * u), float(bw + tw + 2.0 * u), float(2.8 * u), mk.edge);
                c.line({float(bx), float(by)}, {float(bx + bw), float(by)}, float(std::max(2.0, .3 * u)), mk.text);
                p.text(c, t, 1.3f, mk.text, bx + bw + .8 * u, by - .5 * u, Anchor::MidLeft);
            }
        }
        c.set_clip(keep);
        if (s.scansat_zoom_progress >= 0 && s.scansat_zoom_progress < 1)
            edged(c, p, fmt::str("DRAWING %.0f %%", s.scansat_zoom_progress * 100), 1.3f, mk.text, mk.edge,
                  l.zoom.right() - .8 * u, l.zoom.y + 1.4 * u, Anchor::MidRight);
    } else if (ok) {
        const std::string why = !centre ? "NOTHING TO ZOOM ON"
                                : s.scansat_zoom_progress >= 0
                                    ? fmt::str("DRAWING THE ZOOM MAP  %.0f %%", s.scansat_zoom_progress * 100)
                                    : "ASKING SCANSAT FOR THE ZOOM MAP...";
        p.text(c, why, 1.7f, mk.empty, l.zoom.centerx(), l.zoom.centery(), Anchor::Center, l.zoom.w - 2 * u);
    }
    // SET TARGET's answer, else what the zoom is locked on, on the line under the picture's frame.
    {
        const bool fresh = !view.flash.empty();
        const std::string line = fresh ? view.flash : centre ? "LOCKED ON: " + centre->locked : std::string();
        if (!line.empty())
            p.text(c, line, 1.3f, fresh ? k.warn : k.dim, l.zoom_frame.x + 1.2 * u,
                   l.zoom.bottom() + ZOOM_LINE / 2 * u, Anchor::MidLeft, l.zoom_frame.w - 2.4 * u);
    }
    // POINTS OF INTEREST.
    if (ok)
        p.text(c, std::to_string(rows.size()) + (rows.size() == 1 ? " POINT" : " POINTS"), 1.4f, k.dim,
               l.poi_frame.x + 1.2 * u, l.prev.centery(), Anchor::MidLeft, l.prev.x - l.poi_frame.x - 2.4 * u);
    if (rows.empty()) {
        if (ok)
            p.text(c, "NONE FOUND YET: ANOMALY SCANS DETECT THEM", 1.5f, k.dim, l.poi_frame.centerx(),
                   l.poi_rows.empty() ? l.poi_frame.centery() : l.poi_rows.front().centery() + 2 * u, Anchor::Center,
                   l.poi_frame.w - 3 * u);
    } else {
        // the selected row is kept in view: the list starts a page before it when it is further down
        size_t first = 0, selected = rows.size();
        if (centre && ctl.focus == ScansatControl::Focus::Poi)
            for (size_t i = 0; i < rows.size(); ++i)
                if (std::fabs(rows[i].poi.lat - centre->focus_lat) < 1e-6 && std::fabs(rows[i].poi.lon - centre->focus_lon) < 1e-6)
                    selected = i;
        const size_t n = l.poi_rows.size();
        if (n && selected < rows.size() && selected >= n) first = selected - n + 1;
        for (size_t i = 0; i < n && first + i < rows.size(); ++i) {
            const ScansatPoiRow& row = rows[first + i];
            const Rect& rr = l.poi_rows[i];
            const bool sel = first + i == selected;
            if (sel) c.rounded_rect(rr, float(.4 * u), Color{40, 70, 96, 255}), c.rounded_rect(rr.inflate(-.3 * u, -.3 * u), float(.3 * u), p.well());
            const bool unknown = row.poi.kind == ScansatPoi::Kind::Anomaly && !row.poi.identified;
            const Color ink = unknown ? k.warn : row.poi.kind == ScansatPoi::Kind::Target ? k.good : k.text;
            const double cy = rr.centery(), pad = sel ? .6 * u : 0;
            p.text(c, row.label, 1.8f, sel ? Color{235, 242, 245, 255} : ink, rr.x + pad, cy, Anchor::MidLeft, rr.w * .44);
            p.text(c, scansat_distance(row.distance), 1.8f, sel ? Color{235, 242, 245, 255} : k.text, rr.x + rr.w * .64, cy, Anchor::MidRight,
                   rr.w * .17);
            p.text(c, row.bearing ? fmt::str("%03.0f\xC2\xB0", std::fmod(std::round(*row.bearing), 360.0)) : "--", 1.8f,
                   sel ? Color{235, 242, 245, 255} : k.text, rr.x + rr.w * .78, cy, Anchor::MidRight, rr.w * .12);
            p.text(c, row.state, 1.4f, sel ? Color{235, 242, 245, 255} : unknown ? k.warn : k.dim, rr.right() - pad, cy, Anchor::MidRight,
                   rr.w * .2);
        }
    }
    // SELECTED SITE: SCANsat's readout of the focus (what its scans cover there).
    {
        std::string values[6];
        Color inks[6];
        for (Color& ink : inks) ink = k.text;
        for (std::string& v : values) v = "--";
        if (centre) values[0] = scansat_latlon(centre->focus_lat, centre->focus_lon);
        const std::optional<ScansatSite>& site = s.scansat_site;
        const bool here = site && centre && std::fabs(site->lat - centre->focus_lat) < .01 &&
                          std::fabs(wrap180(site->lon - centre->focus_lon)) < .01;
        if (here || (site && ctl.focus == ScansatControl::Focus::Vessel)) {
            if (!site->biome.empty()) values[1] = site->biome;
            else if (!site->has(ScanType::Biome)) values[1] = "NOT SCANNED", inks[1] = k.dim;
            if (site->elevation) values[2] = fmt::str("%.0f m", *site->elevation);
            else if (!site->has(ScanType::AltLo) && !site->has(ScanType::AltHi)) values[2] = "NOT SCANNED", inks[2] = k.dim;
            if (site->slope) values[3] = fmt::str("%.1f\xC2\xB0", *site->slope);
            if (site->resource_percent && !site->resource.empty())
                values[4] = upper(site->resource) + fmt::str("  %.1f %%", *site->resource_percent);
        }
        if (ok) {
            const ScansatWaypoint* t = r->target();
            values[5] = t ? scansat_latlon(t->lat, t->lon) : "NONE";
            if (!t) inks[5] = k.dim;
            if (centre && centre->target) values[5] = "THIS SITE", inks[5] = k.good;
        }
        for (size_t i = 0; i < l.site_rows.size(); ++i) {
            const Rect& sr = l.site_rows[i];
            p.text(c, values[i], 1.8f, inks[i], sr.right(), sr.centery(), Anchor::MidRight, sr.w * .6);
        }
    }
    // SCANNERS: name, types, state, and the altitude band (min to max, the best altitude marked) with the vessel.
    {
        const Rect& f = l.scanners;
        const double x0 = f.x + 1.6 * u, x1 = f.right() - 1.6 * u;
        if (ok) p.text(c, std::to_string(r->scanners.size()), 1.8f, k.text, f.right() - 1.4 * u, f.y + 2.1 * u, Anchor::MidRight);
        if (!ok || r->scanners.empty()) {
            if (ok) p.text(c, "NO SCANSAT SCANNERS ABOARD", 1.6f, k.dim, f.centerx(), f.centery(), Anchor::Center, f.w - 3 * u);
        } else {
            double top_alt = 1;
            for (const auto& sc : r->scanners) top_alt = std::max(top_alt, sc.max);
            top_alt *= 1.15;
            const double foot = 2.4 * u, avail = f.h - TITLE * u - foot - .4 * u;
            const size_t count = std::min(r->scanners.size(), size_t(std::max(1.0, std::floor(avail / (4.2 * u)))));
            const double rh = avail / count;
            for (size_t i = 0; i < count; ++i) {
                const ScansatScanner& sc = r->scanners[i];
                const double y = f.y + TITLE * u + i * rh, cy = y + rh * .36;
                const Color st = scanner_ink(sc.state, k);
                c.circle(float(x0 + .5 * u), float(cy), float(.5 * u), st);
                const std::string state = scanner_state_label(sc.state);
                const double sw = p.measure(c, state, 1.4f);
                p.text(c, state, 1.4f, st, x1, cy, Anchor::MidRight);
                p.text(c, types_text(sc.types), 1.5f, k.text, x0 + 1.6 * u, cy, Anchor::MidLeft,
                       std::max(0.0, x1 - sw - 1.2 * u - (x0 + 1.6 * u)));
                // the band
                const double by = y + rh * .78, bx = x0 + 1.6 * u, bw = x1 - bx;
                const auto ax = [&](double alt) { return bx + bw * std::clamp(alt / top_alt, 0.0, 1.0); };
                c.fill_rect(float(bx), float(by - .2 * u), float(bw), float(.4 * u), Color{60, 66, 72, 255});
                c.fill_rect(float(ax(sc.min)), float(by - .35 * u), float(std::max(1.0, ax(sc.max) - ax(sc.min))),
                            float(.7 * u), Color{70, 160, 90, 255});
                c.fill_rect(float(ax(sc.best) - .15 * u), float(by - .6 * u), float(.3 * u), float(1.2 * u), k.good);
                if (r->has_vessel) {
                    const float vx = float(ax(r->alt));
                    c.polygon({{vx - float(.6 * u), float(by - 1.5 * u)}, {vx + float(.6 * u), float(by - 1.5 * u)},
                               {vx, float(by - .5 * u)}},
                              k.text);
                }
            }
            const std::string foot_text =
                (r->has_vessel ? "ALTITUDE " + scansat_distance(r->alt) + "   " : std::string()) + "GREEN: SCANNER'S ALTITUDE BAND";
            p.text(c, foot_text, 1.2f, k.dim, x0, f.bottom() - 1.6 * u, Anchor::MidLeft, x1 - x0);
        }
    }
    // COVERAGE: the body's share scanned per type SCANsat reports.
    {
        const Rect& f = l.coverage;
        if (ok) p.text(c, body, 1.8f, k.text, f.right() - 1.4 * u, f.y + 2.1 * u, Anchor::MidRight, f.w * .5);
        std::vector<int> shown;
        if (ok)
            for (int i = 0; i < SCAN_TYPES; ++i)
                if (std::isfinite(r->coverage[size_t(i)])) shown.push_back(i);
        if (!shown.empty()) {
            const double avail = f.h - TITLE * u - .8 * u, rh = std::min(3.4 * u, avail / shown.size());
            const double lx = f.x + 1.6 * u, bx = f.x + f.w * .36, px = f.right() - 1.4 * u, bw = px - 6.2 * u - bx;
            for (size_t j = 0; j < shown.size(); ++j) {
                const int i = shown[j];
                const double v = std::clamp(r->coverage[size_t(i)], 0.0, 100.0), cy = f.y + TITLE * u + (j + .5) * rh;
                const bool resource_type = i == int(ScanType::ResourceLo) || i == int(ScanType::ResourceHi);
                const bool visual = i == int(ScanType::VisualLo) || i == int(ScanType::VisualHi);
                p.text(c, scan_type_label(ScanType(i)), 1.4f, k.dim, lx, cy, Anchor::MidLeft, bx - lx - u);
                c.fill_rect(float(bx), float(cy - .55 * u), float(bw), float(1.1 * u), Color{40, 46, 54, 255});
                c.fill_rect(float(bx), float(cy - .55 * u), float(bw * v / 100), float(1.1 * u),
                            resource_type || visual ? theme::WARN : theme::ACCENT);
                p.text(c, percent(r->coverage[size_t(i)]), 1.6f, k.text, px, cy, Anchor::MidRight);
            }
        }
    }
}

}  // namespace ksphmi
