#include "mapscene.hpp"
#include "labelplace.hpp"
#include "gputextures.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "fmt.hpp"
#include "glyphs.hpp"
#include "orbitart.hpp"
#include "theme.hpp"
#include "waitglobe.hpp"

namespace ksphmi {
namespace {

constexpr double TWO_PI = 2 * PI;

Color rgb(const MapRgb& c, uint8_t a = 255) { return Color{c.r, c.g, c.b, a}; }

Color scaled(Color c, double k, uint8_t a = 255) {
    auto f = [&](uint8_t v) { return uint8_t(std::clamp(v * k, 0.0, 255.0)); };
    return Color{f(c.r), f(c.g), f(c.b), a};
}

// Pin countdowns read as clocks, "T-9:39" / "T-1:02:03" (owner's countdown rule, 2026-12-05).
std::string countdown(double seconds) { return fmt::countdown(seconds); }

std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

/// Restores the caller's clip on every exit path (exceptions too).
struct ClipScope {
    Canvas& c;
    Rect previous;
    ClipScope(Canvas& canvas, const Rect& r) : c(canvas), previous(canvas.clip()) { c.set_clip(r); }
    ~ClipScope() { c.set_clip(previous); }
};

/// KSP's map icons and lines in this HMI's colours.
const Color AP_PE{78, 182, 255}, NODES{126, 216, 74}, NODE_ICON{120, 200, 255}, APPROACH_VESSEL{255, 140, 40},
    APPROACH_TARGET{255, 90, 215}, SOI{255, 190, 60}, IMPACT{255, 80, 70}, LABEL_INK{232, 238, 245},
    LABEL_DIM{150, 162, 180}, SHADOW{0, 0, 0, 200};

/// One sphere that can hide lines and markers behind it.
struct Occluder {
    Vec3 center;
    double radius = 0;
};

/// A body as drawn this frame.
struct BodyView {
    int index = 0;
    Vec3 center;
    double depth = 0, screen = 0;
    std::optional<Point2> at;
};

struct Label {
    Rect box;
};

/// The frame's drawing state: projection, occluders, placed labels.
struct Frame {
    Canvas& c;
    const MapReport& r;
    const MapProjector& P;
    double t, u;
    Rect area;
    std::vector<Occluder> occluders;
    std::vector<Rect> labels;
    MapFrameInfo& info;

    /// KSP's MapNode.NodeUpdate raycasts each icon (vessels, Ap/Pe, impact, nodes, bodies) against the scaled
    /// planets and fades it to GameSettings.MAPNODE_BEHINDBODY_OPACITY (0.5) behind one instead of hiding it.
    static constexpr double BEHIND_BODY_OPACITY = .5;
    /// Opacity of what marker() / node() last placed: 1, or BEHIND_BODY_OPACITY behind a body.
    double dim = 1;
    /// The focused body's disc on screen (centre, radius in pixels) once the bodies are placed: cluster pins keep
    /// its centre clear, and markers over a small one are drawn see-through (user 2026-12-05: "MUN ·5" and the
    /// vessel's icons hid the whole Mun).
    std::optional<std::pair<Pt, double>> focus_disc;
    /// Markers over a focused disc smaller than this many units are see-through.
    static constexpr double SMALL_DISC_UNITS = 3, OVER_SMALL_DISC_OPACITY = .55;
    /// `c` at the current marker's opacity.
    Color k(Color c) const { return Color{c.r, c.g, c.b, uint8_t(std::lround(c.a * dim))}; }
    /// Deep inside a body (the part of an orbit under the surface): never drawn, not even faded.
    bool buried(const Vec3& p) const {
        for (const Occluder& o : occluders) {
            const Vec3 d = p - o.center;
            const double d2 = dot(d, d), r2 = o.radius * o.radius;
            if (d2 >= 1 && d2 < r2 * .81) return true;
        }
        return false;
    }
    bool hidden(const Vec3& p) const {
        for (const Occluder& o : occluders) {
            const Vec3 d = p - o.center;
            const double d2 = dot(d, d), r2 = o.radius * o.radius;
            if (d2 < 1) continue;  // its own centre: a body's icon and name
            if (d2 < r2) {
                // Inside the body: deep points (a periapsis under the surface, the part of an orbit through it)
                // are hidden as the opaque planet hides them in KSP; a point just under the sea-level radius (a
                // landed vessel in a low place) only on the far side.
                if (d2 < r2 * .81 || dot(d, P.eye - p) < 0) return true;
                continue;
            }
            if (P.hidden_by(p, o.center, o.radius)) return true;
        }
        return false;
    }
    /// Screen point of p when in front of the camera and not behind a body.
    std::optional<Pt> visible(const Vec3& p) const {
        auto q = P.project(p);
        if (!q || hidden(p)) return std::nullopt;
        if (std::fabs(q->first) > 1e6 || std::fabs(q->second) > 1e6) return std::nullopt;
        return Pt{float(q->first), float(q->second)};
    }
    /// Where an icon may go (inside the view, in front of the camera, not buried in a body); sets `dim` to
    /// BEHIND_BODY_OPACITY when a body hides it, as KSP fades its map icons behind planets.
    std::optional<Pt> marker(const Vec3& p) {
        dim = 1;
        auto q = P.project(p);
        if (!q || buried(p)) return std::nullopt;
        const Pt at{float(q->first), float(q->second)};
        if (at.x < area.x || at.x >= area.right() || at.y < area.y || at.y >= area.bottom()) return std::nullopt;
        if (hidden(p)) dim = BEHIND_BODY_OPACITY;
        if (focus_disc && focus_disc->second < SMALL_DISC_UNITS * u &&
            std::hypot(at.x - focus_disc->first.x, at.y - focus_disc->first.y) < focus_disc->second + .6 * u)
            dim = std::min(dim, OVER_SMALL_DISC_OPACITY);
        return at;
    }
    bool free(const Rect& box) const {
        if (!area.contains(box)) return false;  // labels stay whole inside the view
        for (const Rect& l : labels)
            if (l.collides(box)) return false;
        return true;
    }
    /// Text with a dark shadow, placed only where no other label is (returns false when it did not fit).
    bool label(const std::string& s, float units, Color ink, double x, double y, Anchor a, bool force = false) {
        Font& f = c.font(units);
        const int w = c.text_width(f, s), h = f.height();
        double left = x, top = y;
        if (a == Anchor::Center) left -= w / 2.0, top -= h / 2.0;
        else if (a == Anchor::MidLeft) top -= h / 2.0;
        else if (a == Anchor::MidRight) left -= w, top -= h / 2.0;
        else if (a == Anchor::MidTop) left -= w / 2.0;
        else if (a == Anchor::TopRight) left -= w;
        const Rect box = Rect::f(left - 2, top - 1, w + 4, h + 2);
        if (!area.contains(box) || (!force && !free(box))) return false;
        labels.push_back(box);
        c.text(s, units, k(SHADOW), x + 1, y + 1, a);
        c.text(s, units, k(ink), x, y, a);
        return true;
    }
    void mark(const std::string& name, Pt p) { info.marks.emplace_back(name, p); }
    /// A marker's label, placed once every marker is drawn (place_tags): first free of right, left, above, below
    /// its marker on an opaque plate, never hidden; or folded into a cluster pin. `name` / `value` list it there.
    struct Tag {
        Pt at;
        Rect anchor;
        std::string top, bottom;
        Color ink;
        float big = 1.6f;
        double dim = 1;
        std::string name, value;
    };
    std::vector<Tag> tags{};
    /// Icons drawn after the pins, on top of them (the active vessel), and lifted pins: a pin whose box they would
    /// cover rises above them on a stalk (visual QA 2026-12-06: the vessel at periapsis hid the "Pe" pin).
    std::vector<Rect> above{};
    void tag(Pt at, const Rect& anchor, const std::string& top, const std::string& bottom, Color ink, float big,
             const std::string& name) {
        std::string value = top;
        if (!bottom.empty()) value += (value.empty() ? "" : "  ") + bottom;
        // The MAP DATA row shows the name beside the value: do not repeat it ("CA 1.2 km" under CA, a vessel's name).
        const std::string bare = name.rfind("body:", 0) == 0 ? name.substr(5) : name;
        if (upper(value) == upper(bare)) value.clear();
        else if (upper(value).rfind(upper(bare) + " ", 0) == 0) value.erase(0, bare.size() + 1);
        tags.push_back(Tag{at, anchor, top, bottom, ink, big, dim, name, value});
    }
    /// A box of `half` pixels around a marker point.
    static Rect around(Pt q, double half) { return Rect::f(q.x - half, q.y - half, 2 * half, 2 * half); }
};

// ------------------------------------------------------------------------------------------------ geometry
/// The true-anomaly range a patch covers: [from, to] in the direction of motion, and whether it is the whole ellipse.
struct Span {
    double from = 0, to = 0;
    bool whole = false;
    std::optional<double> impact;  ///< the patch meets the surface there (to = that anomaly)
};

/// Where a conic whose periapsis is under the surface (`radius`) next meets it on the way down after true anomaly
/// `nu0`: KSP's line ends there (the planet hides the rest). Nothing when it never does.
std::optional<double> surface_crossing(const MapOrbit& o, double radius, double nu0) {
    if (!(radius > 0) || !(o.ecc > 1e-9) || !(o.periapsis() < radius)) return std::nullopt;
    const double k = (o.semi_latus() / radius - 1) / o.ecc;
    if (!(k > -1 && k < 1)) return std::nullopt;  // wholly inside the body
    const double c = std::acos(k);                // above the surface where |nu| > c
    double impact = -c;
    if (o.ecc < 1) {
        while (impact <= nu0) impact += TWO_PI;
        while (impact - TWO_PI > nu0) impact -= TWO_PI;
    } else if (impact <= nu0) {
        return std::nullopt;  // an open conic already past its way down
    }
    return impact;
}

std::optional<Span> patch_span(const MapPatch& p, double mu, double soi, double radius, double t, bool current) {
    const MapOrbit& o = p.orbit;
    if (!o.usable()) return std::nullopt;
    const double start_t = current ? std::max(p.start, t) : p.start;
    auto a0 = o.anomaly_at(mu, start_t);
    if (!a0) return std::nullopt;
    const auto period = o.period(mu);
    const auto impact = surface_crossing(o, radius, *a0);
    if (o.ecc < 1 && (!p.end || (period && *p.end - start_t >= *period) || (current && p.to == "maneuver"))) {
        // A closed patch drawn whole: from the vessel (or the patch start) once around, as KSP draws an orbit; a
        // sub-orbital one up to where it meets the surface.
        if (impact) return Span{*a0, *impact, false, impact};
        if (!(soi > 0) || o.apoapsis().value_or(0) <= soi) return Span{*a0, *a0 + TWO_PI, true, std::nullopt};
    }
    double limit;
    if (p.end) {
        auto a1 = o.anomaly_at(mu, *p.end);
        if (!a1) return std::nullopt;
        limit = *a1;
        while (limit <= *a0) limit += TWO_PI;
        if (o.ecc >= 1) limit = std::min(limit, std::acos(-1 / o.ecc) * .999);
    } else {
        // No end: up to the sphere of influence, or short of the asymptote.
        limit = o.ecc >= 1 ? std::acos(-1 / o.ecc) * .97 : *a0 + TWO_PI;
        if (soi > 0 && o.ecc > 1e-9) {
            const double k = (o.semi_latus() / soi - 1) / o.ecc;
            if (k > -1 && k < 1) {
                double edge = std::acos(k);
                if (o.ecc < 1) while (edge <= *a0) edge += TWO_PI;
                limit = std::min(limit, edge);
            }
        }
    }
    if (impact && *impact < limit) return Span{*a0, *impact, false, impact};
    if (!(limit > *a0)) return std::nullopt;
    return Span{*a0, limit, false, std::nullopt};
}

/// Points of a conic (relative to `anchor`) from span.from to span.to.
std::vector<Vec3> conic_points(const MapOrbit& o, const Span& s, const Vec3& anchor, int samples) {
    std::vector<Vec3> out;
    out.reserve(size_t(samples) + 1);
    for (int i = 0; i <= samples; ++i) {
        const double nu = s.from + (s.to - s.from) * i / samples;
        if (auto v = o.at(nu)) out.push_back(anchor + *v);
    }
    return out;
}

/// Draw a 3D polyline: hidden or clipped points split it; `fade` dims it from the start (bright, the object) to
/// the end, as KSP fades an orbit behind what flies on it; `dashed` cuts it into screen-space dashes.
void line3d(Frame& f, const std::vector<Vec3>& pts, Color color, float width, bool dashed, double fade) {
    std::vector<Pt> run;
    std::vector<double> runk;
    f.info.line_points += pts.size();
    const double dash = 1.4 * f.u, gap = .9 * f.u;
    double phase = 0;
    auto flush = [&] {
        if (run.size() < 2) {
            run.clear(), runk.clear();
            return;
        }
        if (dashed) {
            std::vector<Point2> as;
            as.reserve(run.size());
            for (const Pt& p : run) as.push_back({p.x, p.y});
            const auto dashes = dash_polyline(as, dash, gap, phase);
            const Color ink = scaled(color, 1, uint8_t(color.a * (1 - fade * .5 * runk.front())));
            for (const auto& d : dashes) {
                std::vector<Pt> seg;
                for (const Point2& q : d) seg.push_back({float(q.first), float(q.second)});
                f.c.polyline(seg, false, width, ink);
            }
        } else {
            // Chunks of a few points, each with its own fade.
            const size_t chunk = 8;
            for (size_t i = 0; i + 1 < run.size(); i += chunk) {
                const size_t end = std::min(run.size(), i + chunk + 1);
                std::vector<Pt> seg(run.begin() + long(i), run.begin() + long(end));
                const double k = runk[i];
                f.c.polyline(seg, false, width, Color{color.r, color.g, color.b, uint8_t(color.a * (1 - fade * k))});
            }
        }
        run.clear(), runk.clear();
    };
    for (size_t i = 0; i < pts.size(); ++i) {
        auto q = f.visible(pts[i]);
        if (!q) {
            flush();
            continue;
        }
        run.push_back(*q);
        runk.push_back(pts.size() > 1 ? double(i) / double(pts.size() - 1) : 0);
    }
    flush();
}

/// KSP's little map pin: a rounded box with `legend` above a point at p.
Rect pin(Frame& f, Pt p, const std::string& legend, Color fill) {
    Canvas& c = f.c;
    const double u = f.u;
    const float units = 1.5f;
    const double w = c.text_width(c.font(units), legend) + .9 * u, h = 2.0 * u, tip = .6 * u;
    Rect box = Rect::f(p.x - w / 2, p.y - tip - h, w, h);
    auto P = [](double x, double y) { return Pt{float(x), float(y)}; };
    // Under an icon drawn later: lifted clear of it and of the pins already drawn (at most 6u; else just clear of
    // the icon), a stalk from the point to the pin's tip.
    double lift = 0;
    for (const Rect& r : f.above)
        if (r.collides(box)) lift = std::max(lift, double(box.bottom() - r.y) + .2 * u);
    if (lift > 0) {
        auto clear = [&](double up) {
            const Rect b = box.move(0, -up);
            for (const Rect& r : f.above)
                if (r.collides(b)) return false;
            for (const Rect& r : f.labels)
                if (r.collides(b)) return false;
            return true;
        };
        double best = lift;
        for (double up = lift; up <= 6 * u; up += .5 * u)
            if (clear(up)) {
                best = up;
                break;
            }
        lift = best;
        const Pt top = P(p.x, p.y - lift);
        c.line(p, top, float(std::max(2.0, .4 * u)), f.k(Color{0, 0, 0, 220}));
        c.line(p, top, float(std::max(1.0, .15 * u)), f.k(fill));
        p = top;
        box = Rect::f(p.x - w / 2, p.y - tip - h, w, h);
        f.above.push_back(box);  // a pin drawn later rises above a lifted one too (Pe lifted onto DN)
    }
    const std::vector<Pt> shape{P(box.x, box.y), P(box.right(), box.y), P(box.right(), box.bottom()),
                                P(p.x + tip, box.bottom()), P(p.x, p.y), P(p.x - tip, box.bottom()), P(box.x, box.bottom())};
    std::vector<Pt> rim;
    const double cx = box.x + box.w / 2.0, cy = box.y + box.h / 2.0;
    for (const Pt& q : shape) {
        const double dx = q.x - cx, dy = q.y - cy, k = std::hypot(dx, dy);
        rim.push_back(P(q.x + (k > 0 ? dx / k : 0) * .15 * u, q.y + (k > 0 ? dy / k : 0) * .15 * u));
    }
    c.polygon({rim[0], rim[1], rim[2], rim[6]}, f.k(Color{0, 0, 0, 220}));
    c.polygon({rim[3], rim[4], rim[5]}, f.k(Color{0, 0, 0, 220}));
    c.polygon({shape[0], shape[1], shape[2], shape[6]}, f.k(fill));
    c.polygon({shape[3], shape[4], shape[5]}, f.k(fill));
    c.text(legend, units, f.k(Color{8, 12, 16}), cx, cy, Anchor::Center);
    f.labels.push_back(box);
    return box;
}

/// The value lines beside a pin (queued: see Frame::tag).
void pin_text(Frame& f, Pt at, const Rect& box, const std::string& top, const std::string& bottom, Color ink,
              const std::string& name) {
    f.tag(at, box, top, bottom, ink, 1.6f, name);
}

/// Every queued marker label (review R-023 / R-034). Markers are all drawn and reserved first. Three or more
/// labelled markers within 4u of each other become one cluster pin, "KERBIN ·5" (the body among them, else the
/// nearest body on screen), listed in the MAP DATA column; every other label takes the first free position of
/// right, left, above and below its marker (labelplace.hpp) on an opaque plate of the view's colour.
void place_tags(Frame& f, const std::vector<std::pair<std::string, Pt>>& bodies, const Color well) {
    Canvas& c = f.c;
    const double u = f.u;
    const float small = 1.4f;
    LabelPlacer placer(std::max(1, int(std::lround(.25 * u))), f.area);
    for (const Rect& r : f.labels) placer.reserve(r);
    for (const Frame::Tag& t : f.tags) placer.reserve(t.anchor);
    // The focused body's disc (its bounding square) when it is not most of the view: labels keep off it if they can,
    // as in the ORBIT panel (visual QA 2026-12-06: "846.9 m/s T-9:58" over Kerbin), and cover it rather than a pin.
    if (f.focus_disc && f.focus_disc->second < .3 * std::min(f.area.w, f.area.h))
        placer.reserve(Frame::around(f.focus_disc->first, f.focus_disc->second), LabelPlacer::SOFT);
    std::vector<Pt> points;
    for (const Frame::Tag& t : f.tags) points.push_back(t.at);
    std::vector<bool> clustered(f.tags.size(), false);
    // Clusters whose 4u neighbourhoods or pins touch merge into one (until none do), so one place never shows two
    // cluster pins: the members' bounding box grown by 2u, joined with the pin's box above their centre.
    std::vector<std::vector<size_t>> groups = cluster_points(points, 4 * u, 3);
    auto region = [&](const std::vector<size_t>& g, Rect& near, Rect& pin_box) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, cx = 0, cy = 0;
        for (size_t i : g) {
            const Pt q = points[i];
            x0 = std::min(x0, q.x), y0 = std::min(y0, q.y), x1 = std::max(x1, q.x), y1 = std::max(y1, q.y);
            cx += q.x / float(g.size()), cy += q.y / float(g.size());
        }
        near = Rect::f(x0 - 2 * u, y0 - 2 * u, x1 - x0 + 4 * u, y1 - y0 + 4 * u);
        const double w = c.text_width(c.font(1.5f), "KERBIN \u00b799") + .9 * u;
        pin_box = Rect::f(cx - w / 2, cy - 2.6 * u, w, 2.6 * u);
    };
    auto inside = [](const Rect& r, Pt q) { return q.x >= r.x && q.x <= r.right() && q.y >= r.y && q.y <= r.bottom(); };
    for (bool merged = true; merged;) {
        merged = false;
        // A lone labelled marker inside a cluster's neighbourhood or under its pin joins it.
        for (size_t g = 0; g < groups.size() && !merged; ++g) {
            Rect near, pin_box;
            region(groups[g], near, pin_box);
            const Rect grown = pin_box.inflate(4 * u, 4 * u);
            for (size_t i = 0; i < points.size(); ++i) {
                bool member = false;
                for (const auto& other : groups) member = member || std::find(other.begin(), other.end(), i) != other.end();
                if (!member && (inside(near, points[i]) || inside(grown, points[i]))) {
                    groups[g].push_back(i);
                    std::sort(groups[g].begin(), groups[g].end());
                    merged = true;
                    break;
                }
            }
        }
        for (size_t a = 0; a < groups.size() && !merged; ++a)
            for (size_t b = a + 1; b < groups.size() && !merged; ++b) {
                Rect na, pa, nb, pb;
                region(groups[a], na, pa), region(groups[b], nb, pb);
                const Rect ga = pa.inflate(4 * u, 4 * u), gb = pb.inflate(4 * u, 4 * u);  // pins and their 2u around
                if (na.collides(nb) || ga.collides(gb) || na.collides(gb) || ga.collides(nb)) {
                    groups[a].insert(groups[a].end(), groups[b].begin(), groups[b].end());
                    std::sort(groups[a].begin(), groups[a].end());
                    groups.erase(groups.begin() + long(b));
                    merged = true;
                }
            }
    }
    for (const auto& group : groups) {
        Pt at{0, 0};
        for (size_t i : group) at.x += f.tags[i].at.x / float(group.size()), at.y += f.tags[i].at.y / float(group.size());
        std::string body;
        for (size_t i : group)
            if (body.empty() && f.tags[i].name.rfind("body:", 0) == 0) body = f.tags[i].name.substr(5);
        double best = 1e300;
        if (body.empty())
            for (const auto& [name, q] : bodies)
                if (double d = std::hypot(double(q.x) - at.x, double(q.y) - at.y); d < best) best = d, body = name;
        MapFrameInfo::Cluster cl;
        cl.legend = upper(body.empty() ? std::string("MARKERS") : body) + " \u00b7" + std::to_string(group.size());
        cl.at = at;
        for (size_t i : group) {
            clustered[i] = true;
            const std::string& n = f.tags[i].name;
            cl.members.emplace_back(n.rfind("body:", 0) == 0 ? upper(n.substr(5)) : n, f.tags[i].value);
        }
        f.dim = 1;
        // Never over the focused body's centre: lifted off it, a leader to the markers (body-retry). Then a cluster
        // pin that would land on a pin drawn before it (AN on KERBIN ·3, visual QA 2026-12-05) rises until it is clear
        // (at most 6u), a leader line joining its tip to the cluster.
        Pt tip = at;
        if (f.focus_disc) {
            const double w = c.text_width(c.font(1.5f), cl.legend) + .9 * u, h = 2.6 * u;
            const Point2 moved = pin_clear_of_disc({at.x, at.y}, w, h, {f.focus_disc->first.x, f.focus_disc->first.y},
                                                   f.focus_disc->second, u, f.area.y);
            tip = Pt{float(moved.first), float(moved.second)};
            if (tip.y != at.y) ++f.info.pins_moved;
        }
        {
            const Pt base = tip;
            const double w = c.text_width(c.font(1.5f), cl.legend) + .9 * u, h = 2.0 * u, t = .6 * u;
            auto clear = [&](Pt q) {
                const Rect b = Rect::f(q.x - w / 2, q.y - t - h, w, h);
                for (const Rect& r : f.labels)
                    if (r.collides(b)) return false;
                return true;
            };
            for (int k = 0; k < 6 && !clear(tip); ++k) tip.y -= float(u);
            if (!clear(tip)) tip = base;
            // The leader stops at every pin it passes (drawn before it): it must not strike through "DN".
            if (tip.y != at.y)
                for (const auto& [a, b] : segment_outside(at, tip, f.labels))
                    c.line(a, b, float(std::max(1.0, .15 * u)), f.k(Color{255, 255, 255}));
        }
        const Rect box = pin(f, tip, cl.legend, Color{255, 255, 255});
        cl.pin = box;
        placer.reserve(box);
        f.mark("cluster", at);
        f.info.clusters.push_back(std::move(cl));
    }
    struct Placed {
        Rect plate;
        int top_h;
    };
    const int pad = std::max(1, int(std::lround(.3 * u))), gap = std::max(1, int(std::lround(.3 * u)));
    std::vector<Placed> placed(f.tags.size());
    for (size_t i = 0; i < f.tags.size(); ++i) {
        if (clustered[i]) continue;
        const Frame::Tag& t = f.tags[i];
        const int tw = t.top.empty() ? 0 : c.text_width(c.font(t.big), t.top), th = t.top.empty() ? 0 : c.font(t.big).height();
        const int bw = t.bottom.empty() ? 0 : c.text_width(c.font(small), t.bottom), bh = t.bottom.empty() ? 0 : c.font(small).height();
        if (tw + bw == 0) continue;
        placed[i] = Placed{placer.place(t.anchor, std::max(tw, bw) + 2 * pad, th + bh + 2 * pad, gap), th};
        ++f.info.tags;
    }
    // Opaque plates first, one batch of rectangles. A marker faded behind a body (KSP's MAPNODE_BEHINDBODY_OPACITY)
    // keeps a faded caption with its shadow and no plate: a black box would stand out over the planet hiding it.
    for (size_t i = 0; i < f.tags.size(); ++i)
        if (placed[i].plate.w > 0 && f.tags[i].dim >= 1)
            c.fill_rect(float(placed[i].plate.x), float(placed[i].plate.y), float(placed[i].plate.w), float(placed[i].plate.h), well);
    for (size_t i = 0; i < f.tags.size(); ++i) {
        if (placed[i].plate.w <= 0) continue;
        const Frame::Tag& t = f.tags[i];
        f.dim = t.dim;
        const Rect& r = placed[i].plate;
        if (t.dim < 1) {
            if (!t.top.empty()) c.text(t.top, t.big, f.k(SHADOW), r.x + pad + 1, r.y + pad + 1);
            if (!t.bottom.empty()) c.text(t.bottom, small, f.k(SHADOW), r.x + pad + 1, r.y + pad + placed[i].top_h + 1);
        }
        if (!t.top.empty()) c.text(t.top, t.big, f.k(t.ink), r.x + pad, r.y + pad);
        if (!t.bottom.empty()) c.text(t.bottom, small, f.k(LABEL_DIM), r.x + pad, r.y + pad + placed[i].top_h);
    }
    f.dim = 1;
    f.tags.clear();
}

/// Ascending / descending node directions of orbit `a` against the plane of `b` (right-handed frame).
std::optional<std::pair<Vec3, double>> node_line(const MapOrbit& a, const MapOrbit& b) {
    const auto n1 = unit(cross(a.p, a.q)), n2 = unit(cross(b.p, b.q));
    if (!n1 || !n2) return std::nullopt;
    const Vec3 an = cross(*n2, *n1);
    if (!(std::sqrt(dot(an, an)) > 1e-9)) return std::nullopt;
    return std::make_pair(an, std::acos(std::clamp(dot(*n1, *n2), -1.0, 1.0)));
}

// ------------------------------------------------------------------------------------------------ spheres
/// Equirectangular RGB texture from a stock disc illustration (assets/bodies): the front hemisphere by orthographic
/// projection, mirrored for the back, so a body without the game's look still turns. Longitudes are drawn from the
/// inner 63 degrees of the disc: its limb is so foreshortened that stretching it smeared the map into horizontal
/// bands (the Pi, 2026-12-04, Kerbin before the game sent its look).
SDL_Surface* equirect_from_disc(SDL_Surface* disc) {
    SDL_Surface* src = SDL_ConvertSurfaceFormat(disc, SDL_PIXELFORMAT_ARGB8888, 0);
    if (!src) return nullptr;
    constexpr int W = 512, H = 256;
    SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!out) {
        SDL_FreeSurface(src);
        return nullptr;
    }
    for (int y = 0; y < H; ++y) {
        auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(out->pixels) + y * out->pitch);
        const double lat = PI / 2 - (y + .5) / H * PI;
        for (int x = 0; x < W; ++x) {
            double lon = (x + .5) / W * TWO_PI - PI;
            if (lon > PI / 2) lon = PI - lon;
            if (lon < -PI / 2) lon = -PI - lon;
            const double px = std::cos(lat) * std::sin(lon * .7) * .92, py = std::sin(lat) * .92;  // off the baked limb
            const double fx = (.5 + .466 * px) * src->w - .5, fy = (.5 - .466 * py) * src->h - .5;
            const int x0 = std::clamp(int(std::floor(fx)), 0, src->w - 2), y0 = std::clamp(int(std::floor(fy)), 0, src->h - 2);
            const double ax = std::clamp(fx - x0, 0.0, 1.0), ay = std::clamp(fy - y0, 0.0, 1.0);
            auto at = [&](int xx, int yy, int shift) {
                return double((reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(src->pixels) + yy * src->pitch)[xx] >> shift) & 255);
            };
            uint32_t pixel = 0xff000000u;
            for (int shift : {16, 8, 0}) {
                const double v = (at(x0, y0, shift) * (1 - ax) + at(x0 + 1, y0, shift) * ax) * (1 - ay) +
                                 (at(x0, y0 + 1, shift) * (1 - ax) + at(x0 + 1, y0 + 1, shift) * ax) * ay;
                pixel |= uint32_t(std::clamp(v, 0.0, 255.0)) << shift;
            }
            row[x] = pixel;
        }
    }
    SDL_FreeSurface(src);
    return out;
}

/// A glow ring from radius r to outer around a screen point. With `light` (a unit vector towards the Sun) the
/// side facing away from the Sun fades, as an atmosphere lit from one side does.
void halo(Frame& f, Pt centre, double r, double outer, Color tint, const std::optional<Vec3>& light = std::nullopt) {
    constexpr int n = 48;
    auto alpha = [&](double a) {
        if (!light) return 170.0;
        const Vec3 limb = f.P.right * std::cos(a) - f.P.up * std::sin(a);  // screen y grows downwards
        return 170.0 * std::clamp(.15 + .85 * (dot(limb, *light) + .35), .08, 1.0);
    };
    for (int i = 0; i < n; ++i) {
        const double a0 = TWO_PI * i / n, a1 = TWO_PI * (i + 1) / n;
        auto at = [&](double a, double rr) { return Pt{float(centre.x + rr * std::cos(a)), float(centre.y + rr * std::sin(a))}; };
        const uint8_t k0 = uint8_t(alpha(a0)), k1 = uint8_t(alpha(a1));
        f.c.gradient_polygon({at(a0, r), at(a1, r), at(a1, outer), at(a0, outer)},
                             {Color{tint.r, tint.g, tint.b, k0}, Color{tint.r, tint.g, tint.b, k1},
                              Color{tint.r, tint.g, tint.b, 0}, Color{tint.r, tint.g, tint.b, 0}});
    }
}

/// The halo of a sphere whose outline on screen is `limb` (a closed polygon round `mid`): from just inside the
/// outline out to `grow` times it, fading on the side away from the Sun. In perspective an off-centre sphere's
/// outline is an ellipse larger than its angular radius (Minmus near the view's edge, 60 degree field: 8 % wider),
/// so the halo, the rim and the cached square follow the projected limb, not a circle.
void halo_limb(Frame& f, const std::vector<Pt>& limb, Pt mid, double grow, Color tint, const Vec3& light) {
    const size_t n = limb.size();
    auto alpha = [&](const Pt& p) {
        const double a = std::atan2(p.y - mid.y, p.x - mid.x);
        const Vec3 dir = f.P.right * std::cos(a) - f.P.up * std::sin(a);  // screen y grows downwards
        return uint8_t(170.0 * std::clamp(.15 + .85 * (dot(dir, light) + .35), .08, 1.0));
    };
    auto scale = [&](const Pt& p, double k) { return Pt{float(mid.x + (p.x - mid.x) * k), float(mid.y + (p.y - mid.y) * k)}; };
    for (size_t i = 0; i < n; ++i) {
        const Pt& a = limb[i];
        const Pt& b = limb[(i + 1) % n];
        const uint8_t k0 = alpha(a), k1 = alpha(b);
        f.c.gradient_polygon({scale(a, .98), scale(b, .98), scale(b, grow), scale(a, grow)},
                             {Color{tint.r, tint.g, tint.b, k0}, Color{tint.r, tint.g, tint.b, k1},
                              Color{tint.r, tint.g, tint.b, 0}, Color{tint.r, tint.g, tint.b, 0}});
    }
}

/// One EVE cloud layer over a body now (KSPHMIBodies.Clouds + its texture): a translucent shell `altitude` above
/// the surface, its texture placed through `m` (geographic to EVE's texture frame at this frame's game time).
struct CloudShell {
    const CloudLayer* layer = nullptr;
    std::shared_ptr<const CloudLayer> owned;    ///< a merged layer's own description (`layer` points to it)
    std::shared_ptr<const BodyDetail> texture;  ///< ARGB, alpha the cover, rows from EVE's v = 0
    double m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
};

/// EVE's cloud light (SphereCloud.shader: lit colour times the terminator, _MinLight 0): dark on the night side, never
/// brighter there than by day. `lambert`: the shell's normal against the Sun.
double cloud_light(double lambert) { return .03 + .97 * std::pow(std::clamp(lambert * 1.2 + .1, 0.0, 1.0), .8); }

/// The cloud shell's colour at geographic direction `p` (body frame): straight ARGB, alpha the cover times the tint's.
uint32_t cloud_sample(const CloudShell& s, const double p[3], double lambert) {
    const BodyDetail& t = *s.texture;
    double u, v;
    cloud_uv(s.m, p, &u, &v);
    const double fx = (u - std::floor(u)) * t.width - .5, fy = std::clamp(v * t.height - .5, 0.0, t.height - 1.0);
    const int x0 = int(std::floor(fx)), y0 = std::min(int(fy), t.height - 1), y1 = std::min(y0 + 1, t.height - 1);
    const double ax = fx - x0, ay = fy - y0;
    const int xa = ((x0 % t.width) + t.width) % t.width, xb = (xa + 1) % t.width;
    const uint32_t* row0 = &t.argb[size_t(y0) * size_t(t.width)];
    const uint32_t* row1 = &t.argb[size_t(y1) * size_t(t.width)];
    const double light = cloud_light(lambert);
    double out[4];
    for (int k = 0; k < 4; ++k) {  // k = 0 alpha, 1..3 red, green, blue
        const int shift = 24 - 8 * k;
        auto ch = [&](uint32_t q) { return double((q >> shift) & 255u); };
        out[k] = (ch(row0[xa]) * (1 - ax) + ch(row0[xb]) * ax) * (1 - ay) + (ch(row1[xa]) * (1 - ax) + ch(row1[xb]) * ax) * ay;
    }
    const double* tint = s.layer->tint;
    const uint32_t a = uint32_t(std::clamp(out[0] * tint[3], 0.0, 255.0));
    uint32_t px = a << 24;
    for (int k = 0; k < 3; ++k) px |= uint32_t(std::clamp(out[k + 1] * tint[k] * light, 0.0, 255.0)) << (16 - 8 * k);
    return px;
}

/// Straight-alpha "over": `top` over `under`.
uint32_t over(uint32_t top, uint32_t under) {
    const double ta = (top >> 24) / 255.0, ua = (under >> 24) / 255.0, oa = ta + ua * (1 - ta);
    if (oa <= 0) return 0;
    uint32_t px = uint32_t(std::lround(oa * 255)) << 24;
    for (int shift = 16; shift >= 0; shift -= 8) {
        const double c = (((top >> shift) & 255u) * ta + ((under >> shift) & 255u) * ua * (1 - ta)) / oa;
        px |= uint32_t(std::clamp(std::lround(c), 0L, 255L)) << shift;
    }
    return px;
}

/// What a ray-cast sphere needs: the body, its frame now, the light and its colour map.
struct RaySphere {
    const MapBody* body = nullptr;
    Vec3 eye;                 ///< the eye relative to the body's centre
    Vec3 a, b;                ///< longitude 0 / 90 on the equator, turned with the body
    Vec3 light{1, 0, 0};      ///< unit vector towards the Sun
    double u0 = .25, du = -.25;
    const uint32_t* texture = nullptr;  ///< ARGB colour map, top row north (null: the body's colour)
    const uint8_t* gloss = nullptr;     ///< tw x th, 255 = water (null: no oceans)
    const BodyRelief* relief = nullptr; ///< the game's relief: lit per pixel with its normals (null: smooth)
    const BodyDetail* normal = nullptr; ///< the game's normal look (east, north, up per texel; preferred over `relief`)
    int tw = 0, th = 0;
    Color base, air;          ///< the body's colour, the atmosphere's
    std::vector<CloudShell> clouds;  ///< EVE's layers, lowest first
};

/// Ray-cast sphere `s` into `out` (w x h ARGB samples, sample (i, j) at screen (x0 + (i + .5) step, y0 + (j + .5)
/// step)): the lit surface with its colour map (bilinear), an atmosphere glow past the limb fading on the night side
/// and a haze towards the limb, transparent elsewhere. Exact however close the eye is, unlike a mesh.
void ray_cast_sphere(std::vector<uint32_t>& out, int w, int h, double x0, double y0, double step, const MapProjector& P,
                     const RaySphere& s) {
    const MapBody& b = *s.body;
    const double R = b.radius, R2 = R * R, mm = dot(s.eye, s.eye), c = mm - R2;
    const double glow = b.atmosphere > 0 ? R * std::clamp(1.4 * b.atmosphere / R, .05, .4) : 0;
    const double G2 = (R + glow) * (R + glow);
    out.assign(size_t(w) * size_t(h), 0u);
    auto sample = [&](double tu, double tv, double* rgb) {
        const double fx = (tu - std::floor(tu)) * s.tw - .5, fy = std::clamp(tv * s.th - .5, 0.0, s.th - 1.0);
        const int x0i = int(std::floor(fx)), y0i = std::min(int(fy), s.th - 1), y1i = std::min(y0i + 1, s.th - 1);
        const double ax = fx - x0i, ay = fy - y0i;
        const int xa = ((x0i % s.tw) + s.tw) % s.tw, xb = (xa + 1) % s.tw;
        const uint32_t p00 = s.texture[size_t(y0i) * size_t(s.tw) + size_t(xa)], p01 = s.texture[size_t(y0i) * size_t(s.tw) + size_t(xb)];
        const uint32_t p10 = s.texture[size_t(y1i) * size_t(s.tw) + size_t(xa)], p11 = s.texture[size_t(y1i) * size_t(s.tw) + size_t(xb)];
        for (int k = 0; k < 3; ++k) {
            const int shift = 16 - 8 * k;
            auto ch = [&](uint32_t p) { return double((p >> shift) & 255u); };
            rgb[k] = (ch(p00) * (1 - ax) + ch(p01) * ax) * (1 - ay) + (ch(p10) * (1 - ax) + ch(p11) * ax) * ay;
        }
    };
    for (int j = 0; j < h; ++j) {
        const double sy = y0 + (j + .5) * step;
        const Vec3 row = P.forward - P.up * ((sy - P.cy) / P.f);
        uint32_t* line = &out[size_t(j) * size_t(w)];
        for (int i = 0; i < w; ++i) {
            const double sx = x0 + (i + .5) * step;
            Vec3 d = row + P.right * ((sx - P.cx) / P.f);
            d = d * (1 / std::sqrt(dot(d, d)));
            const double bb = dot(s.eye, d);
            if (bb >= 0) continue;  // looking away from the body
            const double closest2 = mm - bb * bb;
            if (closest2 > G2 && glow > 0) continue;
            if (closest2 <= R2 && c > 0) {
                const double tt = -bb - std::sqrt(std::max(0.0, bb * bb - c));
                const Vec3 n = (s.eye + d * tt) * (1 / R);
                const double lambert = dot(n, s.light);
                const double lat = std::asin(std::clamp(dot(n, b.north), -1.0, 1.0));
                const double lon = std::atan2(dot(n, s.b), dot(n, s.a));
                double lit = lambert;
                if (s.normal) {  // the game's normal map, as its scaled shader lights it
                    const double tu = s.u0 + lon / (PI / 2) * s.du, tv = (PI / 2 - lat) / PI;
                    const int nx = std::clamp(int((tu - std::floor(tu)) * s.normal->width), 0, s.normal->width - 1);
                    const int ny = std::clamp(int(tv * s.normal->height), 0, s.normal->height - 1);
                    double g[3];
                    geographic_normal(s.normal->argb[size_t(ny) * size_t(s.normal->width) + size_t(nx)], g);
                    const double cl = std::cos(lon), sl = std::sin(lon), ct = std::cos(lat), st = std::sin(lat);
                    const Vec3 east = s.b * cl - s.a * sl, north = b.north * ct - (s.a * cl + s.b * sl) * st;
                    lit = std::min(dot(east * g[0] + north * g[1] + n * g[2], s.light), lambert + .15);
                } else if (s.relief) {  // the terrain's own slope against the Sun (true vertical scale)
                    float m[3];
                    s.relief->normal_at(lat, lon, m);
                    lit = dot(s.a * m[0] + s.b * m[1] + b.north * m[2], s.light);
                }
                const double shade = .07 + .93 * std::pow(std::clamp(lit * 1.15 + .08, 0.0, 1.0), .75);
                double rgb[3] = {double(s.base.r), double(s.base.g), double(s.base.b)};
                double glint = 0;
                if (s.texture) {
                    const double tu = s.u0 + lon / (PI / 2) * s.du, tv = (PI / 2 - lat) / PI;
                    sample(tu, tv, rgb);
                    if (s.gloss && lambert > 0) {  // the sun's glint on water, soft as KSP's scaled oceans
                        const int gx = std::clamp(int((tu - std::floor(tu)) * s.tw), 0, s.tw - 1);
                        const int gy = std::clamp(int(tv * s.th), 0, s.th - 1);
                        const double water = s.gloss[size_t(gy) * size_t(s.tw) + size_t(gx)] / 255.0;
                        if (water > 0) {
                            const auto half = unit(s.light - d);
                            const double nh = half ? std::max(0.0, dot(n, *half)) : 0;
                            const double x4 = nh * nh * nh * nh, x32 = x4 * x4 * x4 * x4 * x4 * x4 * x4 * x4;  // no pow per pixel
                            glint = water * std::clamp(lambert * 4, 0.0, 1.0) * (.4 * x32 * x4 + .06 * x4 * nh);
                        }
                    }
                }
                // Haze towards the limb on the day side, as the atmosphere seen from above.
                double haze = 0;
                if (glow > 0) {
                    const double edge = 1 + dot(n, d);  // 0 facing the eye, 1 at the limb
                    haze = .55 * std::pow(std::clamp(edge, 0.0, 1.0), 3) * std::clamp(lambert + .3, 0.0, 1.0);
                }
                const double air[3] = {double(s.air.r), double(s.air.g), double(s.air.b)};
                uint32_t px = 0xff000000u;
                for (int k = 0; k < 3; ++k) {
                    const double v = (rgb[k] * shade + glint * (k == 2 ? 235 : 255)) * (1 - haze) + air[k] * haze;
                    px |= uint32_t(std::clamp(v, 0.0, 255.0)) << (16 - 8 * k);
                }
                line[i] = px;
            } else if (glow > 0) {
                const double dist = std::sqrt(closest2);
                const double k = std::clamp(1 - (dist - R) / glow, 0.0, 1.0);
                const Vec3 n = (s.eye + d * -bb) * (1 / dist);
                const double lit = std::clamp(.15 + .85 * (dot(n, s.light) + .35), .08, 1.0);
                const uint32_t alpha = uint32_t(std::clamp(170 * k * k * lit, 0.0, 255.0));
                if (alpha)
                    line[i] = alpha << 24 | uint32_t(s.air.r) << 16 | uint32_t(s.air.g) << 8 | uint32_t(s.air.b);
            }
            // The cloud shells, lowest first: where the ray meets each (in front of the ground), over what it saw.
            for (const CloudShell& cl : s.clouds) {
                const double Rc = R + cl.layer->altitude, cc = mm - Rc * Rc, disc = bb * bb - cc;
                if (disc < 0 || (cc > 0 && closest2 > Rc * Rc)) continue;
                const double tc = cc > 0 ? -bb - std::sqrt(disc) : -bb + std::sqrt(disc);  // outside: the near side
                if (tc <= 0) continue;
                if (closest2 <= R2 && c > 0 && tc > -bb - std::sqrt(std::max(0.0, bb * bb - c))) continue;  // under the ground
                const Vec3 n = (s.eye + d * tc) * (1 / Rc);
                const double p[3] = {dot(n, s.a), dot(n, s.b), dot(n, b.north)};
                const uint32_t px = cloud_sample(cl, p, dot(n, s.light));
                if (px >> 24) line[i] = over(px, line[i]);
            }
        }
    }
}

}  // namespace

// ================================================================================================ layout
MapSceneLayout map_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u;
    MapSceneLayout l;
    l.ribbon = ribbon_layout(c);
    const double data_w = std::max(36.0 * u, W * .24);
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): the view across the width, taller than in landscape, and
        // MAP CAMERA below it: the landscape column's buttons (as wide) with CAMERA under them on the left, the other
        // sections in a second column on the right (map_data_columns()).
        const double ptop = l.ribbon.ribbon.bottom() + 1.6 * u, data_h = 48.0 * u;
        l.view = Rect::f(m, ptop, W - 2 * m, bottom - ptop - 1.8 * u - data_h);
        l.data = Rect::f(m, l.view.bottom() + 1.8 * u, W - 2 * m, bottom - l.view.bottom() - 1.8 * u);
    } else {
        l.view = Rect::f(m, top, W - 2 * m - 1.8 * u - data_w, bottom - top);
        l.data = Rect::f(l.view.right() + 1.8 * u, top, data_w, bottom - top);
    }
    l.viewport = Rect::f(l.view.x + 1.0 * u, l.view.y + 4.4 * u, l.view.w - 2.0 * u, l.view.h - 5.4 * u);
    const double bw = (std::min(double(l.data.w), data_w) - 3.6 * u) / 2, bh = 4.6 * u, x0 = l.data.x + 1.2 * u,
                 x1 = x0 + bw + 1.2 * u;
    double y = l.data.y + 5.6 * u;
    l.follow = Rect::f(x0, y, bw, bh);
    l.free = Rect::f(x1, y, bw, bh);
    l.follow_key = Rect::f(l.follow.centerx() - 3.4 * u, l.follow.bottom() + .5 * u, 6.8 * u, 2.2 * u);
    y = l.follow_key.bottom() + 1.2 * u;
    l.focus = Rect::f(x0, y, bw, bh);
    l.reset = Rect::f(x1, y, bw, bh);
    l.focus_key = Rect::f(l.focus.centerx() - 3.4 * u, l.focus.bottom() + .5 * u, 6.8 * u, 2.2 * u);
    y = l.focus_key.bottom() + 1.2 * u;
    l.zoom_in = Rect::f(x0, y, bw, bh);
    l.zoom_out = Rect::f(x1, y, bw, bh);
    if (c.main_of_two) {
        // The main screen of two displays has no touch (user, 2026-12-05): FOLLOW GAME / FREE stay as the camera
        // mode's lamps; FOCUS, RESET VIEW and the zoom keys (actions, no state) and the key hints go, and the data
        // rows start under the lamps. Zero-width rects keep the columns' edges.
        l.follow_key = l.focus_key = l.focus = l.reset = Rect();
        l.zoom_in = Rect(int(x0), l.follow.y, 0, l.follow.h);
        l.zoom_out = Rect(int(x1 + bw), l.follow.y, 0, l.follow.h);
    }
    return l;
}

std::optional<MapHit> map_scene_hit(const MapSceneLayout& l, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return MapHit{MapHit::Tab, i};
    if (in(l.follow)) return MapHit{MapHit::Follow, 0};
    if (in(l.free)) return MapHit{MapHit::Free, 0};
    if (in(l.focus)) return MapHit{MapHit::Focus, 0};
    if (in(l.reset)) return MapHit{MapHit::Reset, 0};
    if (in(l.zoom_in)) return MapHit{MapHit::ZoomIn, 0};
    if (in(l.zoom_out)) return MapHit{MapHit::ZoomOut, 0};
    if (in(l.viewport)) return MapHit{MapHit::View, 0};
    return std::nullopt;
}

// ================================================================================================ renderer
MapRenderer::~MapRenderer() {
    for (auto& [name, t] : textures_) gpu::destroy(t.texture), gpu::destroy(t.gloss), gpu::destroy(t.shade);
    for (auto& [name, t] : spheres_)
        if (t.texture) gpu::destroy(t.texture);
    for (auto& [name, t] : rays_)
        if (t.texture) gpu::destroy(t.texture);
    for (auto& [name, t] : clouds_) gpu::destroy(t.texture);
}

SDL_Texture* MapRenderer::cloud_texture(Canvas& c, const std::string& name, const BodyDetail& d) {
    clouds_used_.push_back(name);
    CloudTexture& slot = clouds_[name];
    if (slot.texture && slot.hash == d.hash) return slot.texture;
    if (slot.texture) c.flush(), gpu::destroy(slot.texture), slot.texture = nullptr;
    slot.hash = d.hash;
    if (SDL_Surface* view = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uint32_t*>(d.argb.data()), d.width, d.height, 32, d.width * 4,
                                                               SDL_PIXELFORMAT_ARGB8888)) {
        slot.texture = gpu::from_surface(c.renderer(), view);
        SDL_FreeSurface(view);
    }
    if (slot.texture) SDL_SetTextureBlendMode(slot.texture, SDL_BLENDMODE_BLEND), SDL_SetTextureScaleMode(slot.texture, SDL_ScaleModeLinear);
    return slot.texture;
}

SDL_Texture* MapRenderer::body_texture(Canvas& c, const MapBody& b, double u0, double du) {
    const std::string& name = b.name;
    if (renderer_ != c.renderer()) {  // a new canvas (resize, render reset): its textures are gone
        for (auto& [n, t] : textures_) gpu::destroy(t.texture), gpu::destroy(t.gloss), gpu::destroy(t.shade);
        textures_.clear();
        for (auto& [n, t] : spheres_)
            if (t.texture) gpu::destroy(t.texture);
        spheres_.clear();
        for (auto& [n, t] : rays_)
            if (t.texture) gpu::destroy(t.texture);
        rays_.clear();
        for (auto& [n, t] : clouds_) gpu::destroy(t.texture);
        clouds_.clear();
        renderer_ = c.renderer();
    }
    // The detail look when the game sent one (MAP VIEW asks for it while the body is drawn large), else the small
    // look, else a map coloured from the game's relief (true coastlines), else the stock illustration turned into a
    // map (invented geography: only for bodies without either).
    const auto detail = OrbitArt::detail(name);
    const auto look = OrbitArt::look(name);
    const auto relief = OrbitArt::relief(name);
    const std::string material = OrbitArt::material_key(name);
    auto qz = [](double x) { return std::to_string(long(std::lround(x * 4096))); };
    const std::string key = detail ? "detail:" + detail->hash
                            : look ? "look:" + look->hash
                            : relief ? "relief:" + relief->sig + ":" + qz(u0) + "," + qz(du)
                                     : "disc:" + material;
    Texture& slot = textures_[name];
    if (slot.key == key) return slot.texture;
    c.flush();  // the old textures may still be referenced by queued draws
    gpu::destroy(slot.texture), gpu::destroy(slot.gloss), gpu::destroy(slot.shade);
    slot = Texture{};
    slot.key = key;
    SDL_Surface* surface = nullptr;
    if (detail && detail->argb.size() == size_t(detail->width) * size_t(detail->height)) {
        slot.detail = detail;
        slot.w = detail->width, slot.h = detail->height;
        SDL_Surface* view = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uint32_t*>(detail->argb.data()), slot.w, slot.h, 32,
                                                               slot.w * 4, SDL_PIXELFORMAT_ARGB8888);
        if (view) {
            slot.texture = gpu::from_surface(c.renderer(), view);
            SDL_FreeSurface(view);
        }
        if (slot.texture) SDL_SetTextureBlendMode(slot.texture, SDL_BLENDMODE_NONE);
        if (!detail->gloss.empty()) {  // half size is plenty for a soft glint
            const int gw = std::max(1, slot.w / 2), gh = std::max(1, slot.h / 2);
            if (SDL_Surface* g = SDL_CreateRGBSurfaceWithFormat(0, gw, gh, 32, SDL_PIXELFORMAT_ARGB8888)) {
                for (int y = 0; y < gh; ++y) {
                    auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(g->pixels) + y * g->pitch);
                    const size_t y0 = size_t(std::min(2 * y, slot.h - 1)), y1 = size_t(std::min(2 * y + 1, slot.h - 1));
                    for (int x = 0; x < gw; ++x) {
                        const size_t x0 = size_t(std::min(2 * x, slot.w - 1)), x1 = size_t(std::min(2 * x + 1, slot.w - 1));
                        const size_t W = size_t(slot.w);
                        const uint32_t v = (uint32_t(detail->gloss[y0 * W + x0]) + detail->gloss[y0 * W + x1] +
                                            detail->gloss[y1 * W + x0] + detail->gloss[y1 * W + x1]) / 4;
                        row[x] = 0xff000000u | v << 16 | v << 8 | v;
                    }
                }
                slot.gloss = gpu::from_surface(c.renderer(), g);
                SDL_FreeSurface(g);
                if (slot.gloss) SDL_SetTextureBlendMode(slot.gloss, SDL_BLENDMODE_ADD);
            }
        }
        return slot.texture;
    }
    if (look && look->rgb.size() == size_t(look->width) * size_t(look->height) * 3) {
        surface = SDL_CreateRGBSurfaceWithFormat(0, look->width, look->height, 32, SDL_PIXELFORMAT_ARGB8888);
        if (surface)
            for (int y = 0; y < look->height; ++y) {
                auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(surface->pixels) + y * surface->pitch);
                for (int x = 0; x < look->width; ++x) {
                    const uint8_t* p = &look->rgb[(size_t(y) * size_t(look->width) + size_t(x)) * 3];
                    row[x] = 0xff000000u | uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
                }
            }
    } else if (relief) {
        const Color base = rgb(b.color);
        const uint8_t tint[3] = {base.r, base.g, base.b};
        slot.w = 1024, slot.h = 512;
        slot.pixels = relief_colour_map(*relief, slot.w, slot.h, u0, du, tint);
        if (SDL_Surface* view = SDL_CreateRGBSurfaceWithFormatFrom(slot.pixels.data(), slot.w, slot.h, 32, slot.w * 4,
                                                                   SDL_PIXELFORMAT_ARGB8888)) {
            slot.texture = gpu::from_surface(c.renderer(), view);
            SDL_FreeSurface(view);
        }
        if (slot.texture) SDL_SetTextureBlendMode(slot.texture, SDL_BLENDMODE_NONE);
        return slot.texture;
    } else if (!material.empty() && material != "sun") {
        const std::string path = find_app_dir() + "/assets/bodies/" + material + ".bmp";
        if (SDL_Surface* disc = SDL_LoadBMP(path.c_str())) {
            surface = equirect_from_disc(disc);
            SDL_FreeSurface(disc);
        }
    }
    if (!surface) return nullptr;  // a plain lit sphere in the body's colour
    if (SDL_Surface* argb = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_ARGB8888, 0)) {
        slot.w = argb->w, slot.h = argb->h;
        slot.pixels.resize(size_t(slot.w) * size_t(slot.h));
        for (int y = 0; y < slot.h; ++y)
            std::memcpy(&slot.pixels[size_t(y) * size_t(slot.w)], static_cast<uint8_t*>(argb->pixels) + y * argb->pitch,
                        size_t(slot.w) * 4);
        SDL_FreeSurface(argb);
    }
    slot.texture = gpu::from_surface(c.renderer(), surface);
    SDL_FreeSurface(surface);
    if (slot.texture) SDL_SetTextureBlendMode(slot.texture, SDL_BLENDMODE_NONE);
    return slot.texture;
}

SDL_Texture* MapRenderer::surface_shade(Canvas& c, Texture& slot, const BodyRelief* relief, const BodyDetail* normal,
                                        const MapBody& b, double dt, const Vec3& light, double u0, double du) {
    // The Sun in the body's frame (x towards longitude 0, y towards 90, z north): the shade only changes when the
    // body turns or the Sun moves about a quarter of a degree.
    Vec3 a, e;
    b.axes(dt, &a, &e);
    const Vec3 sun{dot(light, a), dot(light, e), dot(light, b.north)};
    auto qz = [](double x) { return std::to_string(long(std::lround(x * 240))); };
    const std::string key = (normal ? "n" + normal->hash : relief ? relief->sig : "") + ":" + qz(sun.x) + "," + qz(sun.y) + "," +
                            qz(sun.z) + ":" + qz(u0) + "," + qz(du);
    // The game's normal map at its size (at most 1024 x 512, the plugin's), else the relief's 512 x 256.
    const int W = normal ? std::min(normal->width, 1024) : 512, H = normal ? std::min(normal->height, 512) : 256;
    if (slot.shade && (slot.shade_w != W || slot.shade_h != H)) {  // the normal map arrived: once per body
        c.flush();
        gpu::destroy(slot.shade);
        slot.shade = nullptr;
    }
    if (!slot.shade) {
        slot.shade = gpu::create(c.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H);
        if (!slot.shade) return nullptr;
        slot.shade_w = W, slot.shade_h = H;
        SDL_SetTextureBlendMode(slot.shade, SDL_BLENDMODE_MOD);
        SDL_SetTextureScaleMode(slot.shade, SDL_ScaleModeLinear);
        slot.shade_key.clear();
    }
    if (slot.shade_key == key) return slot.shade;
    static const std::vector<uint8_t> lut = [] {  // light for a cosine in [-1, 1]
        std::vector<uint8_t> t(2049);
        for (size_t i = 0; i < t.size(); ++i) {
            const double l = double(i) / 1024 - 1;
            t[i] = uint8_t(std::lround(255 * (.07 + .93 * std::pow(std::clamp(l * 1.15 + .08, 0.0, 1.0), .75))));
        }
        return t;
    }();
    slot.shade_px.resize(size_t(W) * H);
    for (int y = 0; y < H; ++y) {
        const double lat = PI / 2 - (y + .5) / H * PI;
        const double ct = std::cos(lat), st = std::sin(lat);
        const int ny = normal ? std::min(normal->height - 1, int((y + .5) / H * normal->height)) : 0;
        for (int x = 0; x < W; ++x) {  // the colour map's u (the mesh's texture coordinates) to KSP's longitude
            const double lon = std::remainder(((x + .5) / W - u0) / du * (PI / 2), TWO_PI);
            double l;
            if (normal) {  // east, north, up of the game's normal map in the body's frame, against the Sun
                const int nx = std::min(normal->width - 1, int((x + .5) / W * normal->width));
                double g[3];
                geographic_normal(normal->argb[size_t(ny) * size_t(normal->width) + size_t(nx)], g);
                const double cl = std::cos(lon), sl = std::sin(lon);
                const double up[3] = {ct * cl, ct * sl, st}, east[3] = {-sl, cl, 0}, north[3] = {-st * cl, -st * sl, ct};
                double d = 0, flat = 0;
                for (int k = 0; k < 3; ++k) {
                    const double sk = k == 0 ? sun.x : k == 1 ? sun.y : sun.z;
                    d += (east[k] * g[0] + north[k] * g[1] + up[k] * g[2]) * sk;
                    flat += up[k] * sk;
                }
                l = std::clamp(std::min(d, flat + .15), -1.0, 1.0);  // no lit peaks deep in the night
            } else {
                float n[3];
                relief->normal_at(lat, lon, n);
                l = std::clamp(n[0] * sun.x + n[1] * sun.y + n[2] * sun.z, -1.0, 1.0);
            }
            const uint32_t v = lut[size_t(std::lround((l + 1) * 1024))];
            slot.shade_px[size_t(y) * W + size_t(x)] = 0xff000000u | v << 16 | v << 8 | v;
        }
    }
    c.flush();
    SDL_UpdateTexture(slot.shade, nullptr, slot.shade_px.data(), W * 4);
    slot.shade_key = key;
    return slot.shade;
}

MapFrameInfo MapRenderer::draw(Canvas& c, const Rect& area, const Snapshot& s, MapControl& control, double now) {
    const auto t0 = std::chrono::steady_clock::now();
    MapFrameInfo info;
    ClipScope clip(c, area);
    const Color space{2, 3, 6};  // the view's background: also the plates under marker labels
    c.fill_rect(float(area.x), float(area.y), float(area.w), float(area.h), space);
    // The report: the plugin's, else what kRPC gives (older plugin), else nothing.
    MapReport fallback;
    const MapReport* report = s.map.get();
    double received = s.map_at;
    if (!report || report->bodies.empty()) {
        fallback = map_from_snapshot(s);
        report = &fallback;
        received = s.received;
    }
    info.problem = s.map_problem;
    if (report->bodies.empty()) {
        c.text("NO MAP DATA", 2.2f, LABEL_DIM, area.centerx(), area.centery(), Anchor::Center);
        return info;
    }
    const MapReport& r = *report;
    info.source = r.source;
    // Game time now: the report's UT moved on by the warp rate since it arrived (at most a minute of real time
    // without a new report).
    const double since = std::clamp(now - received, 0.0, 60.0);
    const double t = r.ut + (r.paused ? 0 : since * std::max(0.0, r.warp));
    info.t = t;
    const MapCamera* game = s.map_camera && s.map_camera_at >= received ? &*s.map_camera : r.camera ? &*r.camera : nullptr;
    if (r.source != "plugin") game = nullptr;
    info.game_camera = game != nullptr;
    info.game_map = game && game->map;
    const MapPose pose = control.pose(r, t, game, now);
    info.following = control.following();
    info.framing = info.following && !info.game_map;
    info.yaw = control.yaw(), info.pitch = control.pitch();
    {
        const Vec3 d = pose.eye - pose.pivot;
        info.distance = std::sqrt(dot(d, d));
    }
    info.focus = info.following && game ? game->focus : control.focus_point(r, t).second;
    const MapProjector P(pose, area.w, area.h, area.x, area.y);
    const double u = c.u;
    Frame f{c, r, P, t, u, area, {}, {}, info};
    // The ksp1 skin's game icons (plugin 0.19.23.0): KSP's own map sprites, tinted as KSP tints them; every other skin
    // (and ksp1 with an older plugin) keeps the drawn icons below.
    const GameIcons* gi = icons;
    auto game_icon = [&](const std::string& key, Pt q, double size_u, Color tint) {
        if (!gi || !gi->draw(c, key, q.x, q.y, float(size_u * u), f.k(tint))) return false;
        ++info.game_icons;
        return true;
    };
    // An icon with KSP's caption beside it (MapNode.AttachLabel: Ap / Pe above, AN right, DN left); its box for the
    // value lines. `side`: 0 above, 1 right, 2 left.
    auto game_pin = [&](Pt q, const std::string& key, const std::string& legend, Color tint, int side) -> std::optional<Rect> {
        if (!game_icon(key, q, 2.4, tint)) return std::nullopt;
        const double half = 1.2 * u;
        const Rect box = Rect::f(q.x - half, q.y - half, 2 * half, 2 * half);
        const double x = side == 1 ? q.x + half + .2 * u : side == 2 ? q.x - half - .2 * u : q.x;
        const double y = side == 0 ? q.y - half - .7 * u : q.y;
        const Anchor a = side == 1 ? Anchor::MidLeft : side == 2 ? Anchor::MidRight : Anchor::Center;
        c.text(legend, 1.4f, f.k(SHADOW), x + 1, y + 1, a);
        c.text(legend, 1.4f, f.k(tint), x, y, a);
        f.labels.push_back(box);
        return box;
    };
    // The overlay (what this view follows) is drawn last, on a backing, and its box is reserved first so no
    // vessel, body or marker label is placed under it.
    std::string mode = info.following ? "FOLLOW GAME" : "FREE CAMERA";
    if (info.following && !info.game_map) mode += "  (GAME IN FLIGHT VIEW: MAP FRAMING)";
    const Rect mode_box = Rect::f(area.x + .7 * u, area.y + .5 * u, c.text_width(c.font(1.7f), mode) + 1.0 * u,
                                  c.font(1.7f).height() + 1.0 * u);
    f.labels.push_back(mode_box);

    // Stars: fixed directions far away, so they turn with the camera.
    if (stars_.empty()) {
        std::mt19937 rng(1234);
        std::normal_distribution<double> g(0, 1);
        for (int i = 0; i < 500; ++i) {
            const Vec3 v{g(rng), g(rng), g(rng)};
            if (auto n = unit(v)) stars_.push_back(*n);
        }
    }
    for (size_t i = 0; i < stars_.size(); ++i) {
        const Vec3 far = pose.eye + stars_[i] * 1e15;
        if (auto q = P.project(far)) {
            const uint8_t k = uint8_t(60 + (i * 37) % 110);
            const float size = i % 9 == 0 ? 2.f : 1.f;
            c.fill_rect(float(q->first), float(q->second), size, size, Color{k, k, uint8_t(std::min(255, k + 20))});
        }
    }

    // Bodies: positions, screen sizes (from their angle, also when the centre is behind the eye), occluders.
    const int sun = r.body_index(r.sun);
    const Vec3 sun_pos = sun >= 0 ? r.body_position(sun, t) : Vec3{};
    std::vector<BodyView> views;
    for (size_t i = 0; i < r.bodies.size(); ++i) {
        BodyView v;
        v.index = int(i);
        v.center = r.body_position(int(i), t);
        v.at = P.project(v.center);
        const Vec3 rel = v.center - pose.eye;
        const double D2 = dot(rel, rel), R = r.bodies[i].radius;
        v.depth = std::sqrt(D2);  // drawn farthest first
        v.screen = D2 > R * R ? P.f * R / std::sqrt(D2 - R * R) : 0;
        if (v.screen > 1.5) f.occluders.push_back({v.center, R});
        views.push_back(v);
    }
    std::sort(views.begin(), views.end(), [](const BodyView& a, const BodyView& b) { return a.depth > b.depth; });
    info.bodies = int(r.bodies.size());
    {  // the focus's body (a body itself, a vessel's main body, else the active vessel's): its disc stays visible
        std::string name = r.body(info.focus) ? info.focus : std::string();
        for (const MapVessel& v : r.vessels)
            if (name.empty() && v.name == info.focus) name = v.body;
        if (name.empty())
            if (const MapVessel* a = r.active()) name = a->body;
        info.focus_body = name;
        for (const BodyView& v : views)
            if (v.at && r.bodies[size_t(v.index)].name == name) {
                info.focus_centre = Pt{float(v.at->first), float(v.at->second)};
                info.focus_radius = v.screen;
                f.focus_disc = std::make_pair(info.focus_centre, std::max(v.screen, .4 * u));
            }
    }
    const double half_diagonal = std::atan(std::hypot(area.w, area.h) / 2 / P.f);
    std::set<std::string> cached_now;  // bodies whose sphere or ray cache this frame used: the others are freed
    for (const BodyView& v : views) {
        const MapBody& b = r.bodies[size_t(v.index)];
        const double rs = v.screen, D = v.depth;
        if (rs < 3 || !(D > b.radius)) continue;  // an icon later (or the eye inside it: nothing to see)
        // Anything of it in the view? The angle off the view axis less its angular radius against the corners'.
        const double off = std::acos(std::clamp(dot(P.forward, (v.center - pose.eye) * (1 / D)), -1.0, 1.0));
        if (off - std::asin(std::clamp(b.radius / D, 0.0, 1.0)) > half_diagonal) continue;
        const bool star = v.index == sun;
        if (c.retro && c.retro->globe) {  // a pixel skin: its own sprite globe (retro_pixel.hpp)
            if (!v.at) continue;
            ++info.spheres;
            c.retro->globe(c, v.at->first, v.at->second, rs, b.name);
            continue;
        }
        if (star) {
            if (!v.at) continue;
            ++info.spheres;
            const Pt centre{float(v.at->first), float(v.at->second)};
            halo(f, centre, rs, rs * 2.4, Color{255, 214, 120});
            c.circle(centre.x, centre.y, float(rs), Color{255, 246, 214});
            continue;
        }
        if (c.retro) {  // a one-hue skin: a wire globe (limb, parallels and meridians in the view's own perspective)
            ++info.spheres;
            const Vec3 rel = pose.eye - v.center;
            const Vec3 axis = rel * (1 / D);
            const Vec3 helper = std::fabs(axis.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
            const Vec3 e1 = *unit(cross(axis, helper)), e2 = cross(axis, e1);
            const Vec3 mid = v.center + axis * (b.radius * b.radius / D);
            const double lr = b.radius * std::sqrt(std::max(0.0, 1 - b.radius * b.radius / (D * D)));
            std::vector<Pt> rim;
            for (int i = 0; i < 96; ++i) {
                const double a = TWO_PI * i / 96;
                if (auto q = P.project(mid + (e1 * std::cos(a) + e2 * std::sin(a)) * lr)) rim.push_back(Pt{float(q->first), float(q->second)});
            }
            if (rim.size() == 96) c.polygon(rim, c.retro->bg, false);  // clears the disc: the far orbits stay behind it
            const Vec3 north = unit(b.north).value_or(Vec3{0, 0, 1});
            const Vec3 side = std::fabs(north.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
            const Vec3 x0 = *unit(cross(side, north)), y0 = cross(north, x0);
            std::vector<Pt> seg;
            const float thin = std::max(1.0f, float(.08 * u));
            auto flush = [&] {
                if (seg.size() > 1) c.polyline(seg, false, thin, c.retro->dim);
                seg.clear();
            };
            auto add = [&](double lat, double lon) {
                const Vec3 n = (x0 * std::cos(lon) + y0 * std::sin(lon)) * std::cos(lat) + north * std::sin(lat);
                if (dot(n, rel) < b.radius) return flush();  // beyond the limb
                if (auto q = P.project(v.center + n * b.radius)) seg.push_back(Pt{float(q->first), float(q->second)});
                else flush();
            };
            if (rs >= 1.2 * u) {
                const int step = rs > 12 * u ? 4 : 8;
                for (int lat = -60; lat <= 60; lat += 30) {
                    for (int lon = 0; lon <= 360; lon += step) add(lat * TWO_PI / 360, lon * TWO_PI / 360);
                    flush();
                }
                for (int lon = 0; lon < 360; lon += 30) {
                    for (int lat = -90; lat <= 90; lat += step) add(lat * TWO_PI / 360, lon * TWO_PI / 360);
                    flush();
                }
            }
            if (rim.size() == 96) c.polyline(rim, true, std::max(1.0f, float(.16 * u)), c.retro->ink);
            continue;
        }
        // Lit by the Sun, textured with the body's colour map turned as the game turns it.
        Vec3 light = r.sun_direction.value_or(Vec3{1, 0, 0});
        if (sun >= 0 && sun != v.index)
            if (auto l = unit(sun_pos - v.center)) light = *l;
        // Drawn large: ask the game for its detail look (the telemetry thread fetches it, the Pi caches it on disk).
        if (rs >= 40) want_body_detail(b.name, monotonic()), want_body_detail(b.name + NORMAL_LOOK, monotonic());
        const auto relief = OrbitArt::relief(b.name);
        const auto normal = OrbitArt::detail(b.name + NORMAL_LOOK);
        // Texture u at longitude 0 and the step to longitude 90 (the plugin reads them off the scaled mesh); without
        // them KSP's layout: column 1 - (lon - 90) / 360, so u 0.25 at longitude 0 and 1.0 at 90 east (the live
        // game's Kerbin says the same: u0=0.25 u90=1).
        double u0 = b.u0.value_or(.25), du = b.u90 && b.u0 ? std::remainder(*b.u90 - *b.u0, 1.0) : -.25;
        if (std::fabs(du) < 1e-3) u0 = .25, du = -.25;
        SDL_Texture* texture = body_texture(c, b, u0, du);
        Texture& map = textures_[b.name];
        const double dt = t - r.ut;
        SDL_Texture* shade_map = relief || normal ? surface_shade(c, map, relief.get(), normal.get(), b, dt, light, u0, du) : nullptr;
        const auto own_look = OrbitArt::look(b.name);
        const Color base = rgb(visible_body_color(b.color, own_look ? own_look->average : nullptr));
        // EVE's cloud layers over it (plugin 0.19.24.0), lowest first, turned to this frame's game time; a layer whose
        // texture has not arrived yet is left out. Its texture is asked for with the body's detail look.
        std::vector<CloudShell> shells;
        std::string cloud_key;
        if (s.body_clouds)
            for (const CloudLayer* l : s.body_clouds->of(b.name)) {
                if (rs >= 40) want_body_detail(l->detail, monotonic());
                CloudShell shell;
                shell.layer = l;
                shell.texture = OrbitArt::detail(l->detail);
                if (!shell.texture || shell.texture->width < 2 || shell.texture->height < 2 ||
                    shell.texture->argb.size() != size_t(shell.texture->width) * size_t(shell.texture->height))
                    continue;
                cloud_frame(*l, s.body_clouds->ut, t, shell.m);
                shells.push_back(std::move(shell));
            }
        std::stable_sort(shells.begin(), shells.end(), [](const CloudShell& x, const CloudShell& y) { return x.layer->altitude < y.layer->altitude; });
        if (shells.size() > 1) {  // layers turning together: one shell, one blended pass (merged once, kept)
            std::vector<const CloudLayer*> ls;
            std::vector<const BodyDetail*> ts;
            std::string key;
            for (const CloudShell& sh : shells) {
                ls.push_back(sh.layer), ts.push_back(sh.texture.get());
                key += sh.texture->hash + ":";
                for (double x : sh.layer->tint) key += std::to_string(std::lround(x * 1000)) + ",";
            }
            MergedClouds& merged = merged_[b.name];
            if (merged.key != key) {
                merged.key = key;
                merged.texture.reset();
                if (auto m = merge_cloud_textures(ls, ts)) merged.texture = std::make_shared<const BodyDetail>(std::move(*m));
            }
            if (merged.texture) {
                auto layer = std::make_shared<CloudLayer>(*shells.back().layer);  // the highest: outside the others
                layer->detail = b.name + CLOUD_LOOK + "*";
                for (double& x : layer->tint) x = 1;  // baked into the merged texture
                CloudShell one;
                one.owned = layer, one.layer = layer.get(), one.texture = merged.texture;
                std::copy(shells[0].m, shells[0].m + 9, one.m);
                shells.assign(1, std::move(one));
            }
        }
        for (const CloudShell& sh : shells) {
            cloud_key += ":c" + sh.texture->hash;
            for (double x : sh.m) cloud_key += "," + std::to_string(long(std::lround(x * 600)));
        }
        // Close to it (or its centre behind the eye) a mesh folds behind the eye, its flat faces stand kilometres
        // above the true surface (a vessel near the ground would sink in) and its outline leaves the halo's
        // circle (wider than 30 degrees the projected limb is an ellipse): ray-cast it instead.
        bool ray = !v.at || D < 2.0 * b.radius;
        std::vector<SDL_Vertex> verts, glints;
        std::vector<int> idx;
        bool any_glint = false;
        Pt centre{0, 0};
        const double outer = b.atmosphere > 0 ? rs * (1 + std::clamp(1.4 * b.atmosphere / b.radius, .05, .4)) : rs * 1.02;
        if (!ray) {
            centre = Pt{float(v.at->first), float(v.at->second)};
            if (centre.x + outer < area.x || centre.x - outer > area.right() || centre.y + outer < area.y ||
                centre.y - outer > area.bottom())
                continue;
            // A UV sphere, back faces culled; finer when large (the light and the glint are per vertex).
            const int LAT = rs > 320 ? 40 : rs > 120 ? 24 : 14, LON = 2 * LAT;
            std::vector<Vec3> dirs;
            std::vector<char> behind;
            verts.reserve(size_t((LAT + 1) * (LON + 1)));
            for (int i = 0; i <= LAT; ++i) {
                const double lat = PI / 2 - PI * i / LAT;
                for (int j = 0; j <= LON; ++j) {
                    const double tu = double(j) / LON, lon = (tu - u0) / du * (PI / 2);
                    const Vec3 dir = b.surface(lat, lon, dt);
                    // Raised by the terrain (true scale: a few km on a 60 km Minmus show on its outline).
                    const double lift = relief ? relief->height_at(lat, std::remainder(lon, TWO_PI)) : 0;
                    auto q = P.project(v.center + dir * (b.radius + lift));
                    const double lambert = dot(dir, light);
                    // With a relief the light is the shade texture's (per texel, the terrain's normals), else per vertex.
                    // Without a colour map the night side keeps a little light: never black on the black sky.
                    const double night = texture ? .07 : .2;
                    const double shade = shade_map ? 1 : night + (1 - night) * std::pow(std::clamp(lambert * 1.15 + .08, 0.0, 1.0), .75);
                    const Color tint = texture ? scaled(Color{255, 255, 255}, shade) : scaled(base, shade);
                    verts.push_back({{q ? float(q->first) : 0.f, q ? float(q->second) : 0.f}, {tint.r, tint.g, tint.b, 255},
                                     {float(tu), float(double(i) / LAT)}});
                    if (map.gloss && texture) {  // the oceans' glint: Blinn-Phong per vertex, added through the gloss map
                        double glint = 0;
                        if (lambert > 0)
                            if (auto half = unit(light + *unit(pose.eye - (v.center + dir * b.radius) + Vec3{1e-9, 0, 0}))) {
                                const double nh = std::max(0.0, dot(dir, *half));
                                glint = std::clamp(lambert * 4, 0.0, 1.0) * (.32 * std::pow(nh, 18) + .05 * std::pow(nh, 4));
                            }
                        const auto g = uint8_t(std::clamp(glint * 255, 0.0, 255.0)), gb = uint8_t(g * 235 / 255);
                        glints.push_back({verts.back().position, {g, g, gb, 255}, verts.back().tex_coord});
                        any_glint = any_glint || g > 2;
                    }
                    dirs.push_back(dir);
                    behind.push_back(!q);
                }
            }
            for (int i = 0; i < LAT && !ray; ++i)
                for (int j = 0; j < LON; ++j) {
                    const int a = i * (LON + 1) + j, bb = a + 1, cc = a + LON + 1, d = cc + 1;
                    // Back-face culling on the quad's centre: a quad whose middle faces away is on the far side.
                    const Vec3 mid = dirs[size_t(a)] + dirs[size_t(bb)] + dirs[size_t(cc)] + dirs[size_t(d)];
                    const auto n = unit(mid);
                    if (!n || dot(*n, pose.eye - (v.center + *n * b.radius)) <= 0) continue;
                    if (behind[size_t(a)] || behind[size_t(bb)] || behind[size_t(cc)] || behind[size_t(d)]) {
                        ray = true;  // a face we see crosses the eye's plane
                        break;
                    }
                    idx.insert(idx.end(), {a, cc, bb, bb, cc, d});
                }
        }
        // The cloud shells as meshes laid out in each layer's own texture frame (no seam crosses a face), back faces
        // culled, lit per vertex like EVE's shader, alpha from the texture times the tint's.
        struct ShellMesh {
            SDL_Texture* texture = nullptr;
            std::vector<SDL_Vertex> verts;
            std::vector<int> idx;
        };
        std::vector<ShellMesh> shell_meshes;
        if (!ray && !shells.empty()) {
            Vec3 a0, a90;
            b.axes(dt, &a0, &a90);
            const int LAT = rs > 320 ? 40 : rs > 120 ? 24 : 14, LON = 2 * LAT;
            for (const CloudShell& sh : shells) {
                ShellMesh m;
                m.texture = cloud_texture(c, sh.layer->detail, *sh.texture);
                if (!m.texture) continue;
                const double Rc = b.radius + sh.layer->altitude;
                std::vector<Vec3> dirs;
                for (int i = 0; i <= LAT; ++i) {
                    const double tv = double(i) / LAT, sv = std::sin(PI * tv), cv = std::cos(PI * tv);
                    for (int j = 0; j <= LON; ++j) {
                        const double tu = double(j) / LON, phi = TWO_PI * (tu - .5);
                        const double cl[3] = {sv * std::sin(phi), cv, sv * std::cos(phi)};  // EVE's texture frame
                        double p[3];  // geographic: the frame is orthogonal, its inverse its transpose
                        for (int k = 0; k < 3; ++k) p[k] = sh.m[k] * cl[0] + sh.m[3 + k] * cl[1] + sh.m[6 + k] * cl[2];
                        const Vec3 dir = a0 * p[0] + a90 * p[1] + b.north * p[2];
                        auto q = P.project(v.center + dir * Rc);
                        const double light_k = cloud_light(dot(dir, light));
                        auto ch = [&](double tint) { return uint8_t(std::clamp(255 * tint * light_k, 0.0, 255.0)); };
                        m.verts.push_back({{q ? float(q->first) : 0.f, q ? float(q->second) : 0.f},
                                           {ch(sh.layer->tint[0]), ch(sh.layer->tint[1]), ch(sh.layer->tint[2]),
                                            uint8_t(std::clamp(255 * sh.layer->tint[3], 0.0, 255.0))},
                                           {float(tu), float(tv)}});
                        dirs.push_back(q ? dir : Vec3{0, 0, 0});
                    }
                }
                for (int i = 0; i < LAT; ++i)
                    for (int j = 0; j < LON; ++j) {
                        const int a = i * (LON + 1) + j, bb = a + 1, cc = a + LON + 1, d = cc + 1;
                        const Vec3 mid = dirs[size_t(a)] + dirs[size_t(bb)] + dirs[size_t(cc)] + dirs[size_t(d)];
                        const auto n = unit(mid);
                        if (!n || dot(*n, pose.eye - (v.center + *n * Rc)) <= 0) continue;
                        if (dot(dirs[size_t(a)], dirs[size_t(a)]) == 0 || dot(dirs[size_t(bb)], dirs[size_t(bb)]) == 0 ||
                            dot(dirs[size_t(cc)], dirs[size_t(cc)]) == 0 || dot(dirs[size_t(d)], dirs[size_t(d)]) == 0)
                            continue;  // a vertex behind the eye
                        m.idx.insert(m.idx.end(), {a, cc, bb, bb, cc, d});
                    }
                if (!m.idx.empty()) shell_meshes.push_back(std::move(m));
            }
        }
        ++info.spheres;
        if (ray) {
            // Per pixel at a reduced resolution (at most about 200,000 rays over the view: 8 ms on the PC), into a
            // streaming texture scaled up smoothly, redrawn only when the eye moved about a pixel's worth at the
            // surface, the view turned a pixel, or the light or the body's turn moved a step.
            ++info.ray_spheres;
            const int step = std::max(1, int(std::ceil(std::sqrt(area.w * double(area.h) / 200000.0))));
            const int w = std::max(1, (area.w + step - 1) / step), h = std::max(1, (area.h + step - 1) / step);
            RaySphere s;
            s.body = &b;
            s.eye = pose.eye - v.center;
            b.axes(dt, &s.a, &s.b);
            s.light = light;
            s.u0 = u0, s.du = du;
            const Texture& tex = textures_[b.name];
            if (texture && tex.argb()) s.texture = tex.argb(), s.tw = tex.w, s.th = tex.h;
            if (s.texture && tex.detail && !tex.detail->gloss.empty()) s.gloss = tex.detail->gloss.data();
            s.relief = relief.get();
            if (normal && normal->width > 0 && normal->argb.size() == size_t(normal->width) * size_t(normal->height))
                s.normal = normal.get();
            s.base = base;
            s.air = b.atmosphere > 0 ? scaled(OrbitArt::atmosphere_color(b.name), 2.6) : base;
            s.clouds = shells;
            info.cloud_shells += int(shells.size());
            auto qz = [](double x, double steps) { return std::to_string(long(std::lround(x * steps))); };
            std::string key = (s.texture ? "t" + textures_[b.name].key : "c") + (relief ? "r" + relief->sig : "") + (s.normal ? "n" + s.normal->hash : "") + std::to_string(w) + "x" + std::to_string(h) + ":" + std::to_string(step) + cloud_key;
            const double grain = std::max(1.0, (D - b.radius) / P.f * .7), turn_steps = std::max(300.0, P.f * 1.5);
            const Vec3 e = s.eye * (1 / grain);
            key += ":" + qz(e.x, 1) + "," + qz(e.y, 1) + "," + qz(e.z, 1);
            for (const Vec3& q : {pose.forward, pose.up})
                key += ":" + qz(q.x, turn_steps) + "," + qz(q.y, turn_steps) + "," + qz(q.z, turn_steps);
            key += ":" + qz(light.x, 300) + "," + qz(light.y, 300) + "," + qz(light.z, 300) + ":" +
                   qz(std::remainder(b.spin * dt, TWO_PI), 3000) + ":" + qz(P.f, 10);
            RayCache& cache = rays_[b.name];
            cached_now.insert("ray:" + b.name);
            if (!cache.texture || cache.w != w || cache.h != h) {
                if (cache.texture) gpu::destroy(cache.texture);
                cache = RayCache{};
                cache.texture = gpu::create(c.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
                if (!cache.texture) continue;
                SDL_SetTextureBlendMode(cache.texture, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(cache.texture, SDL_ScaleModeLinear);
                cache.w = w, cache.h = h;
            }
            if (cache.key != key) {
                ++info.sphere_renders;
                ray_cast_sphere(cache.pixels, w, h, area.x, area.y, step, P, s);
                SDL_UpdateTexture(cache.texture, nullptr, cache.pixels.data(), w * 4);
                cache.key = key;
            }
            c.image(cache.texture, float(area.x), float(area.y), float(w * step), float(h * step));
            continue;
        }
        info.triangles += idx.size() / 3;
        for (const ShellMesh& sm : shell_meshes) info.triangles += sm.idx.size() / 3, ++info.cloud_shells;
        // The outline on screen: the limb circle (where the eye's tangents touch the sphere) projected, an ellipse
        // when the body is off the view's axis. The mesh fills exactly this; a circle of the angular radius
        // round the projected centre is smaller (the Pi, 2026-12-04, Minmus: a dark rim inside the disc and the
        // disc cut by the cached square's edges).
        std::vector<Pt> limb;
        {
            const Vec3 rel = pose.eye - v.center;
            const Vec3 axis = rel * (1 / D);
            const Vec3 helper = std::fabs(axis.z) < .9 ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
            const Vec3 e1 = *unit(cross(axis, helper)), e2 = cross(axis, e1);
            const Vec3 at = v.center + axis * (b.radius * b.radius / D);
            const double lr = b.radius * std::sqrt(std::max(0.0, 1 - b.radius * b.radius / (D * D)));
            constexpr int N = 96;
            for (int i = 0; i < N; ++i) {
                const double a = TWO_PI * i / N;
                if (auto q = P.project(at + (e1 * std::cos(a) + e2 * std::sin(a)) * lr)) limb.push_back(Pt{float(q->first), float(q->second)});
            }
            if (limb.size() < size_t(N)) limb.clear();
        }
        Pt mid = centre;
        if (!limb.empty()) {
            double sx = 0, sy = 0;
            for (const Pt& p : limb) sx += p.x, sy += p.y;
            mid = Pt{float(sx / limb.size()), float(sy / limb.size())};
        }
        const double grow = outer / rs;
        // Halo, sphere and rim, drawn at `k` times their size around `origin` (k = 1, origin = centre: in place).
        // `cache`: into a cleared (transparent) cache texture, where the halo replaces the clear colour, alpha
        // included (blending it onto transparent black would darken it), and the sphere and rim blend as on screen.
        auto paint = [&](Pt origin, double k, bool cache) {
            auto move = [&](Pt q) {
                return Pt{float(origin.x + (q.x - centre.x) * k), float(origin.y + (q.y - centre.y) * k)};
            };
            std::vector<Pt> outline;
            for (const Pt& q : limb) outline.push_back(move(q));
            if (b.atmosphere > 0) {
                if (cache) c.set_blend(SDL_BLENDMODE_NONE);
                if (!outline.empty())
                    halo_limb(f, outline, move(mid), grow, scaled(OrbitArt::atmosphere_color(b.name), 2.6), light);
                else
                    halo(f, origin, rs * .98 * k, outer * k, scaled(OrbitArt::atmosphere_color(b.name), 2.6), light);
                c.set_blend(SDL_BLENDMODE_BLEND);
            }
            std::vector<SDL_Vertex> moved = verts;
            if (k != 1 || origin.x != centre.x || origin.y != centre.y)
                for (SDL_Vertex& q : moved) {
                    const Pt m = move(Pt{q.position.x, q.position.y});
                    q.position = {m.x, m.y};
                }
            if (!idx.empty()) c.triangles(texture, moved.data(), int(moved.size()), idx.data(), int(idx.size()));
            if (shade_map && !idx.empty()) {  // the light, per texel from the terrain's normals (multiplied)
                std::vector<SDL_Vertex> lit = moved;
                for (SDL_Vertex& q : lit) q.color = {255, 255, 255, 255};
                c.triangles(shade_map, lit.data(), int(lit.size()), idx.data(), int(idx.size()));
            }
            if (any_glint && !idx.empty()) {
                std::vector<SDL_Vertex> shine = glints;
                for (size_t i = 0; i < shine.size(); ++i) shine[i].position = moved[i].position;
                c.triangles(map.gloss, shine.data(), int(shine.size()), idx.data(), int(idx.size()));
            }
            for (const ShellMesh& sm : shell_meshes) {  // EVE's clouds over the surface (blended, lowest first)
                std::vector<SDL_Vertex> cv = sm.verts;
                if (k != 1 || origin.x != centre.x || origin.y != centre.y)
                    for (SDL_Vertex& q : cv) {
                        const Pt m = move(Pt{q.position.x, q.position.y});
                        q.position = {m.x, m.y};
                    }
                c.triangles(sm.texture, cv.data(), int(cv.size()), sm.idx.data(), int(sm.idx.size()));
            }
            // A thin rim on the outline keeps the limb crisp on the night side, as KSP's scaled-space shader does.
            // (none over a relief: its outline is the terrain's, not the smooth circle).
            if (relief) {
            } else if (!outline.empty()) c.polyline(outline, true, std::max(1.f, float(.08 * u * k)), scaled(base, .45, 140));
            else c.ring(origin.x, origin.y, float(rs * k), std::max(1.f, float(.08 * u * k)), scaled(base, .45, 140));
        };
        // A large sphere goes through a cached texture, redrawn only when the view, the body's turn or the light
        // moved a visible step (or it moved a pixel on screen): the software renderer then copies it 1:1 instead
        // of rasterising a textured mesh and a translucent halo over a large part of the screen every frame.
        // The sphere's square inside the view, at screen size (copied 1:1). The texture itself is the size of the
        // whole view and only `region` of it is used: a target sized to the region would change size with every zoom
        // and camera step, and on the Pi's GL renderer each new target size pinned its old texture (gputextures.hpp).
        double x0 = centre.x - outer, x1 = centre.x + outer, y0 = centre.y - outer, y1 = centre.y + outer;
        if (!limb.empty()) {  // the halo's bounds round the projected outline
            x0 = y0 = 1e9, x1 = y1 = -1e9;
            for (const Pt& q : limb) {
                const double gx = mid.x + (q.x - mid.x) * grow, gy = mid.y + (q.y - mid.y) * grow;
                x0 = std::min({x0, gx, double(q.x)}), x1 = std::max({x1, gx, double(q.x)});
                y0 = std::min({y0, gy, double(q.y)}), y1 = std::max({y1, gy, double(q.y)});
            }
        }
        const double raised = relief ? std::ceil(rs * relief->highest / b.radius) : 0;  // mountains on the outline
        const Rect region = Rect::f(std::floor(x0 - raised) - 2, std::floor(y0 - raised) - 2, std::ceil(x1 - x0 + 2 * raised) + 5,
                                    std::ceil(y1 - y0 + 2 * raised) + 5).clip(area);
        if (region.w <= 0 || region.h <= 0) continue;
        if (2 * outer < 240 || !SDL_RenderTargetSupported(c.renderer()) ||
            (!spheres_.count(b.name) && spheres_.size() >= MAX_SPHERE_CACHES)) {
            paint(centre, 1, false);
            continue;
        }
        auto qz = [](double x, double steps) { return std::to_string(long(std::lround(x * steps))); };
        const Vec3 to_eye = *unit(pose.eye - v.center + Vec3{1e-9, 0, 0});
        const double turn = std::remainder(b.spin * dt, TWO_PI);
        const Rect local(region.x - area.x, region.y - area.y, region.w, region.h);  // in the texture
        const Pt inside{float(centre.x - area.x), float(centre.y - area.y)};
        std::string key = (texture ? "t" + map.key : "c") + (shade_map ? "r" + map.shade_key : "") + std::to_string(local.x) + "," + std::to_string(local.y) + ":" +
                          std::to_string(region.w) + "x" + std::to_string(region.h) + ":" + qz(inside.x, 1) + "," +
                          qz(inside.y, 1) + ":" + qz(rs / outer, 400) + ":" + qz(turn, 300) + cloud_key;
        for (const Vec3& w : {to_eye, pose.up, pose.forward, light}) key += ":" + qz(w.x, 300) + "," + qz(w.y, 300) + "," + qz(w.z, 300);
        SphereCache& cache = spheres_[b.name];
        cached_now.insert("sphere:" + b.name);
        if (!cache.texture || cache.w != area.w || cache.h != area.h) {
            if (cache.texture) c.flush(), gpu::destroy(cache.texture);
            cache = SphereCache{};
            cache.texture = gpu::create(c.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, area.w, area.h);
            if (!cache.texture) {
                spheres_.erase(b.name);
                paint(centre, 1, false);
                continue;
            }
            SDL_SetTextureBlendMode(cache.texture, SDL_BLENDMODE_BLEND);
            cache.w = area.w, cache.h = area.h;
        }
        if (cache.key != key) {
            ++info.sphere_renders;
            SDL_Texture* previous = SDL_GetRenderTarget(c.renderer());
            const Rect keep = c.clip();
            struct Restore {
                Canvas& c;
                SDL_Texture* target;
                Rect clip;
                ~Restore() {
                    c.set_target(target);
                    c.set_clip(clip);
                }
            } restore{c, previous, keep};
            c.set_target(cache.texture);
            c.set_clip(local);
            SDL_SetRenderDrawBlendMode(c.renderer(), SDL_BLENDMODE_NONE);  // the Canvas sets its own per batch
            SDL_SetRenderDrawColor(c.renderer(), 0, 0, 0, 0);
            const SDL_Rect clear{local.x, local.y, local.w, local.h};
            SDL_RenderFillRect(c.renderer(), &clear);
            paint(inside, 1, true);
            c.flush();
            cache.key = key;
        }
        c.blit(cache.texture, local, region);
    }
    // Caches of bodies not drawn from a cache this frame (out of view, small, or another focus) are freed.
    c.flush();
    for (auto it = spheres_.begin(); it != spheres_.end();)
        if (!cached_now.count("sphere:" + it->first)) gpu::destroy(it->second.texture), it = spheres_.erase(it);
        else ++it;
    for (auto it = clouds_.begin(); it != clouds_.end();)
        if (std::find(clouds_used_.begin(), clouds_used_.end(), it->first) == clouds_used_.end()) gpu::destroy(it->second.texture), it = clouds_.erase(it);
        else ++it;
    clouds_used_.clear();
    for (auto it = rays_.begin(); it != rays_.end();)
        if (!cached_now.count("ray:" + it->first)) gpu::destroy(it->second.texture), it = rays_.erase(it);
        else ++it;

    // KSP's OrbitRendererBase shows an orbit line only while the camera's distance from its pivot over the orbit's
    // |sma| lies between lowerCamVsSmaRatio and upperCamVsSmaRatio (0.03 and 25 by default): zoomed out on the whole
    // system the moons' orbits go, zoomed in near Kerbin the planets' orbits (which would cross the view as long
    // nearly straight lines) go.
    auto in_range = [&](const MapOrbit& o, double lower, double upper) {
        const double sma = std::fabs(o.sma);
        if (!(sma > 0)) return false;
        const double ratio = info.distance / sma;
        return ratio > lower && ratio < upper;
    };
    // Orbits of the bodies (around their parent now), faded behind each body like KSP's, in the body's colour
    // (KSP's line is OrbitRendererBase.SetColor's nodeColor x 0.5).
    for (size_t i = 0; i < r.bodies.size(); ++i) {
        const MapBody& b = r.bodies[i];
        if (!b.orbit || !b.orbit_shown || b.parent_index < 0) continue;
        if (!in_range(*b.orbit, b.fade_lower, b.fade_upper)) continue;
        const MapBody& parent = r.bodies[size_t(b.parent_index)];
        auto nu = b.orbit->anomaly_at(parent.mu, t);
        if (!nu || b.orbit->ecc >= 1) continue;
        const Vec3 anchor = r.body_position(b.parent_index, t);
        line3d(f, conic_points(*b.orbit, Span{*nu, *nu + TWO_PI, true, std::nullopt}, anchor, 128),
               scaled(rgb(b.color), .75, 210),
               float(std::max(1.0, .11 * u)), false, .8);
    }
    // Other vessels' orbits KSP draws (the target's in the target colour).
    const MapVessel* active = r.active();
    const Color target_color = r.target_colors.empty() ? APPROACH_TARGET : rgb(r.target_colors[0]);
    for (const MapVessel& v : r.vessels) {
        if (v.active || !v.orbit || v.fixed || !(v.orbit_shown || v.target) || !v.shown) continue;
        if (!v.target && !in_range(*v.orbit, v.fade_lower, v.fade_upper)) continue;
        const MapBody* b = r.body(v.body);
        if (!b) continue;
        auto nu = v.orbit->anomaly_at(b->mu, t);
        if (!nu) continue;
        const Vec3 anchor = r.body_position(v.body, t);
        Span span{*nu, *nu + TWO_PI, true, std::nullopt};
        if (v.orbit->ecc >= 1) span = Span{*nu, std::acos(-1 / v.orbit->ecc) * .97, false, std::nullopt};
        if (span.to <= span.from) continue;
        line3d(f, conic_points(*v.orbit, span, anchor, 128), v.target ? target_color : rgb(v.color, 190),
               float(std::max(1.0, (v.target ? .14 : .1) * u)), false, .75);
    }

    // The active vessel's patches and flight plan, placed as KSP's PatchRendering does with its default
    // CONIC_PATCH_DRAW_MODE 3 (RELATIVE; PatchRendering.UpdatePR / GetScaledSpacePointFromTA, read from the IL):
    //  - LOCAL_TO_BODIES (around the patch body's position now) for a patch around the vessel's body, one of its
    //    ancestors, the camera focus's reference body (a body itself, a vessel's body) or a body holding it;
    //  - else LOCAL_AT_SOI_ENTRY_UT for a patch that ends the plan (FINAL): fixed where its body is at its start,
    //    relative to its body's parent;
    //  - else RELATIVE: each point where it really is relative to the body's parent at that point's UT
    //    (point + B(ut) - parent(ut) + parent(now)), with a ghost of the body at the encounter.
    enum class PatchFrame { Local, AtEntry, Relative };
    struct Placed {
        const MapPatch* patch;
        double mu;
        Span span;
        PatchFrame frame;
        std::string body, parent;
        const MapReport* r;
        double now;
        /// Where the patch body's centre is drawn for a point of the patch at `ut`.
        Vec3 at(double ut) const {
            if (frame == PatchFrame::Local || parent.empty()) return r->body_position(body, now);
            const double when = frame == PatchFrame::AtEntry ? patch->start : ut;
            return r->body_position(parent, now) + (r->body_position(body, when) - r->body_position(parent, when));
        }
    };
    std::vector<Placed> placed;
    const std::string here = active ? active->body : "";
    // The camera focus's reference body (MapObject.GetReferenceBody): a body itself, a vessel's main body.
    std::string focus_body = here;
    if (r.body(info.focus)) focus_body = info.focus;
    else
        for (const MapVessel& v : r.vessels)
            if (v.name == info.focus) focus_body = v.body;
    // a is b or one of b's ancestors.
    auto holds = [&](const std::string& a, const std::string& b) {
        for (int i = r.body_index(b), guard = 0; i >= 0 && guard < 64; i = r.bodies[size_t(i)].parent_index, ++guard)
            if (r.bodies[size_t(i)].name == a) return true;
        return false;
    };
    // Landed, splashed or on the pad KSP draws no orbit, only the vessel on the surface.
    const bool grounded = active && (active->fixed || active->situation == "landed" || active->situation == "splashed" ||
                                     active->situation == "prelaunch");
    for (const MapPatch& p : r.patches) {
        if (grounded) break;
        const MapBody* b = r.body(p.orbit.body);
        if (!b) continue;
        const bool local = here.empty() || b->parent_index < 0 || holds(p.orbit.body, here) ||
                           holds(p.orbit.body, focus_body);
        const PatchFrame frame = local ? PatchFrame::Local : p.to == "final" || !p.end ? PatchFrame::AtEntry : PatchFrame::Relative;
        const bool current = !p.plan && p.index == 0;
        auto span = patch_span(p, b->mu, b->soi, b->radius, t, current);
        if (!span) continue;
        if (p.end && *p.end < t) continue;  // already flown
        const Placed pl{&p, b->mu, *span, frame, p.orbit.body, local ? "" : r.bodies[size_t(b->parent_index)].name, &r, t};
        placed.push_back(pl);
        (p.plan ? info.plan : info.patches) += 1;
        const int samples = span->whole ? 200 : 140;
        std::vector<Vec3> pts;
        if (frame == PatchFrame::Relative) {
            // Each point at its own time: the path as it really runs relative to the parent.
            const double after = current ? std::max(p.start, t) : p.start;
            for (int i = 0; i <= samples; ++i) {
                const double nu = span->from + (span->to - span->from) * i / samples;
                auto v = p.orbit.at(nu);
                auto when = p.orbit.time_of(b->mu, nu, after - 1);
                if (v) pts.push_back(pl.at(when.value_or(p.start)) + *v);
            }
        } else {
            pts = conic_points(p.orbit, *span, pl.at(p.start), samples);
        }
        line3d(f, pts, rgb(p.color), float(std::max(1.5, .17 * u)), p.dashed, current && span->whole ? .7 : 0);
        // The encountered body's ghost: where KSP's PatchRendering puts it (cb at UTcb), fixed at the start for a
        // patch drawn at its sphere entry, else at the patch's periapsis, where the flyby bends round it (user,
        // 2026-12-18: on the way to the Mun the ghost sat at the sphere entry, away from the flyby and its Pe).
        const Vec3 anchor = pl.at(frame == PatchFrame::Relative ? p.ghost_ut(b->mu) : p.start);
        if (!local && p.from == "encounter") {
            const double gr = std::max(3.0, P.sphere_radius(anchor, b->radius));
            if (auto q = f.visible(anchor)) {
                f.mark("ghost:" + b->name, *q);
                f.dim = 1;
                c.ring(q->x, q->y, float(gr), std::max(1.f, float(.1 * u)), Color{b->color.r, b->color.g, b->color.b, 150});
                f.tag(*q, Frame::around(*q, gr), upper(b->name), "", scaled(rgb(b->color), 1.2), 1.5f, "body:" + b->name);
            }
        }
    }

    // ---- markers (over every line)
    if (active && active->shown)  // the active vessel's icon goes on top of them all (drawn last, below)
        if (auto q = f.marker(r.vessel_position(*active, t))) f.above.push_back(Frame::around(*q, 1.35 * u * 1.15));
    f.dim = 1;
    std::vector<MapFrameInfo::Event> events;
    auto radius_of = [&](const std::string& body) { const MapBody* b = r.body(body); return b ? b->radius : 0.0; };
    for (const Placed& pl : placed) {
        const MapPatch& p = *pl.patch;
        const MapOrbit& o = p.orbit;
        const double lo = std::max(p.start, t);
        double hi = p.end.value_or(1e300);
        // A sub-orbital patch ends where it meets the surface (KSP: the planet hides the rest, its periapsis too).
        std::optional<double> impact_ut;
        if (pl.span.impact) impact_ut = o.time_of(pl.mu, *pl.span.impact, lo);
        if (impact_ut) hi = std::min(hi, *impact_ut);
        auto place = [&](double nu, const char* name, Color fill, bool show_alt) {
            auto when = o.time_of(pl.mu, nu, lo);
            if (!when || *when > hi) return;
            auto rel = o.at(nu);
            if (!rel) return;
            auto q = f.marker(pl.at(*when) + *rel);
            if (!q) return;
            const auto icon = game_pin(*q, std::string(name) == "Ap" ? "map.ap" : "map.pe", name, fill, 0);
            const Rect box = icon ? *icon : pin(f, *q, name, fill);
            f.mark(name, *q);
            ++info.markers;
            const double alt = std::sqrt(dot(*rel, *rel)) - radius_of(o.body);
            pin_text(f, *q, box, show_alt ? fmt::distance(alt) : "", countdown(*when - t), alt < 0 && show_alt ? IMPACT : LABEL_INK,
                     std::string(name) + (p.plan ? " (PLAN)" : ""));
        };
        if (o.ecc < 1) place(PI, "Ap", AP_PE, true);
        place(0, "Pe", AP_PE, true);
        // Where the patch ends: an encounter, an escape, an impact (the plugin's, or where it meets the surface).
        if (impact_ut) {
            if (auto rel = o.at(*pl.span.impact))
                if (auto q = f.marker(pl.at(*impact_ut) + *rel)) {
                    if (!game_icon("map.impact", *q, 2.4, IMPACT)) {
                        c.circle(q->x, q->y, float(.75 * u), f.k(Color{0, 0, 0, 200}));
                        c.ring(q->x, q->y, float(.75 * u), float(std::max(1.5, .22 * u)), f.k(IMPACT));
                    }
                    f.tag(*q, Frame::around(*q, .8 * u), "IMPACT", "", IMPACT, 1.5f, "IMPACT");
                    f.mark("impact", *q);
                    ++info.markers;
                }
            events.push_back({"IMPACT", *impact_ut - t, p.plan, {}});
        } else if (p.end && (p.to == "encounter" || p.to == "escape" || p.to == "impact")) {
            auto nu = o.anomaly_at(pl.mu, *p.end);
            auto rel = nu ? o.at(*nu) : std::nullopt;
            if (rel)
                if (auto q = f.marker(pl.at(*p.end) + *rel)) {
                    const Color ink = p.to == "impact" ? IMPACT : SOI;
                    if (!game_icon("map." + p.to, *q, 2.4, ink)) {
                        c.circle(q->x, q->y, float(.75 * u), f.k(Color{0, 0, 0, 200}));
                        c.ring(q->x, q->y, float(.75 * u), float(std::max(1.5, .22 * u)), f.k(ink));
                    }
                    std::string what = p.to == "impact" ? "IMPACT" : p.to == "escape" ? "ESCAPE" : "ENCOUNTER";
                    if (p.to == "encounter")
                        for (const MapPatch& next : r.patches)
                            if (next.plan == p.plan && next.index == p.index + 1) what += " " + upper(next.orbit.body);
                    f.tag(*q, Frame::around(*q, .8 * u), what, "", ink, 1.5f, what);
                    f.mark(p.to == "impact" ? "impact" : p.to == "escape" ? "escape" : "encounter", *q);
                    ++info.markers;
                }
            if (*p.end >= t) events.push_back({p.to == "impact" ? "IMPACT" : p.to == "escape" ? "ESCAPE " + upper(o.body)
                                                                                                : "ENCOUNTER",
                                               *p.end - t, p.plan, {}});
        }
        // Closest approach to the target on this patch.
        if (p.approach && *p.approach >= t && (!p.end || *p.approach <= *p.end)) {
            auto me = o.position(pl.mu, *p.approach);
            Vec3 them;
            bool known = false;
            if (const MapVessel* tv = r.target_vessel()) {
                them = r.vessel_position(*tv, *p.approach) - r.body_position(o.body, *p.approach);
                known = true;
            } else if (r.target_kind == "body" && r.body(r.target_name)) {
                them = r.body_position(r.target_name, *p.approach) - r.body_position(o.body, *p.approach);
                known = true;
            }
            if (me && known) {
                const Vec3 a = pl.at(*p.approach) + *me, b = pl.at(*p.approach) + them;
                const Vec3 gap = them - *me;
                const double sep = std::sqrt(dot(gap, gap));
                auto chevron = [&](const Vec3& at, Color ink, const char* name) -> std::optional<Pt> {
                    auto q = f.marker(at);
                    if (!q) return std::nullopt;
                    const float k = float(.9 * u);
                    if (!game_icon(std::string(name) == "approach" ? "map.approach" : "map.approach_target", *q, 2.4, ink))
                        c.polygon({{q->x, q->y + k}, {q->x - k, q->y - k * .6f}, {q->x + k, q->y - k * .6f}}, f.k(ink));
                    f.mark(name, *q);
                    ++info.markers;
                    return q;
                };
                chevron(b, APPROACH_TARGET, "approach_target");
                auto qa = chevron(a, APPROACH_VESSEL, "approach");  // last: its label takes its opacity
                if (qa) f.tag(*qa, Frame::around(*qa, .9 * u), "CA " + fmt::distance(sep), countdown(*p.approach - t),
                              APPROACH_VESSEL, 1.5f, "CA");
                events.push_back({"CLOSEST", *p.approach - t, p.plan, fmt::distance(sep)});  // the distance in the value column
            }
        }
    }
    // AN / DN of the current patch against the target's plane (same body only).
    if (!placed.empty() && !placed.front().patch->plan) {
        const Placed& cur = placed.front();
        const MapOrbit* other = nullptr;
        if (const MapVessel* tv = r.target_vessel())
            if (tv->orbit && tv->orbit->body == cur.patch->orbit.body) other = &*tv->orbit;
        if (!other && r.target_kind == "body")
            if (const MapBody* tb = r.body(r.target_name))
                if (tb->orbit && tb->orbit->body == cur.patch->orbit.body) other = &*tb->orbit;
        if (other)
            if (auto nl = node_line(cur.patch->orbit, *other)) {
                const MapOrbit& o = cur.patch->orbit;
                for (int k = 0; k < 2; ++k) {
                    const Vec3 dir = k == 0 ? nl->first : nl->first * -1.0;
                    const double nu = std::atan2(dot(dir, o.q), dot(dir, o.p));
                    auto rel = o.at(nu);
                    auto when = o.time_of(cur.mu, nu, t);
                    if (!rel || !when || (cur.patch->end && *when > *cur.patch->end)) continue;
                    auto q = f.marker(cur.at(*when) + *rel);
                    if (!q) continue;
                    const char* name = k == 0 ? "AN" : "DN";
                    const auto icon = game_pin(*q, k == 0 ? "map.an" : "map.dn", name, NODES, k == 0 ? 1 : 2);
                    const Rect box = icon ? *icon : pin(f, *q, name, NODES);
                    f.mark(name, *q);
                    ++info.markers;
                    pin_text(f, *q, box, fmt::str("%s%.1f°", k == 0 ? "" : "-", nl->second * 180 / PI), countdown(*when - t),
                             LABEL_INK, name);
                }
            }
    }
    // Maneuver nodes on the patch that holds their UT.
    for (const MapNode& n : r.nodes) {
        ++info.nodes;
        for (const Placed& pl : placed) {
            const MapPatch& p = *pl.patch;
            if (p.plan || n.ut < p.start - 1 || (p.end && n.ut > *p.end + 1)) continue;
            auto rel = p.orbit.position(pl.mu, n.ut);
            if (!rel) break;
            if (auto q = f.marker(pl.at(n.ut) + *rel)) {
                const float k = float(1.0 * u);
                if (!game_icon("map.node", *q, 2.6, NODE_ICON)) {
                    c.circle(q->x, q->y, k * 1.15f, f.k(Color{0, 0, 0, 220}));
                    c.ring(q->x, q->y, k, std::max(1.5f, float(.25 * u)), f.k(NODE_ICON));
                    c.circle(q->x, q->y, k * .35f, f.k(NODE_ICON));
                }
                f.mark("node", *q);
                ++info.markers;
                f.tag(*q, Frame::around(*q, 1.15 * u), fmt::str("%.1f m/s", n.magnitude()), countdown(n.ut - t), NODE_ICON, 1.6f,
                      "NODE");
            }
            break;
        }
        if (n.ut >= t) events.push_back({fmt::str("NODE %.1f m/s", n.magnitude()), n.ut - t, true, {}});
    }
    // Small bodies as KSP's body icons, and every body's name.
    std::vector<std::pair<std::string, Pt>> body_points;  // where each body is on screen: names cluster pins
    for (const BodyView& v : views) {
        const MapBody& b = r.bodies[size_t(v.index)];
        if (!v.at) continue;
        const Vec3 p = v.center;
        const Pt q{float(v.at->first), float(v.at->second)};
        if (q.x < area.x - 50 || q.x > area.right() + 50 || q.y < area.y - 50 || q.y > area.bottom() + 50) continue;
        f.dim = f.hidden(p) ? Frame::BEHIND_BODY_OPACITY : 1;  // behind a nearer body: faded, as KSP's icons
        if (v.screen < 3) {
            const Color ink = v.index == sun ? Color{255, 240, 190} : rgb(visible_body_color(b.color));
            if (!game_icon("map.body", q, 1.8, ink)) {
                c.circle(q.x, q.y, float(.55 * u), f.k(Color{0, 0, 0, 200}));
                c.circle(q.x, q.y, float(.4 * u), f.k(ink));
            }
        }
        f.mark("body:" + b.name, q);
        body_points.emplace_back(b.name, q);
        if (v.screen < 2 * u)  // a body small on screen is a marker: its name is a marker label
            f.tag(q, Frame::around(q, std::max(v.screen, .6 * u)), b.name, "", LABEL_DIM, 1.5f, "body:" + b.name);
        else
            f.label(b.name, 1.5f, LABEL_DIM, q.x, q.y + v.screen + .4 * u, Anchor::MidTop);
    }
    // KSP's markers on the bodies (plugin 0.19.23.0): launch sites, the runway, KSC and contract / custom waypoints,
    // where KSP shows them (its visible flag and site filter), faded behind a body like every map icon. KSP fades a
    // waypoint out as the camera moves away (Waypoint.SetFadeRange): here a body under 2.5u across shows none.
    for (const MapSite& x : r.sites) {
        if (!x.shown) continue;
        const int bi = r.body_index(x.body);
        if (bi < 0) continue;
        bool big = false;
        for (const BodyView& v : views) big = big || (v.index == bi && v.screen * 2 > 2.5 * u);
        if (!big) continue;
        const auto p = r.site_position(x, t);
        if (!p) continue;
        auto q = f.marker(*p);
        if (!q) continue;
        ++info.sites;
        f.mark("site:" + x.name, *q);
        const Color ink = rgb(x.color);
        if (x.kind == "waypoint") {
            const bool marker = gi && gi->has("waypoint.marker");
            // KSP: the waypoint's icon in its colour over the "marker" background (Waypoint.SetupMapNode).
            if (marker) game_icon("waypoint.marker", *q, 2.8, Color{0, 0, 0, 200});
            if (game_icon("waypoint." + x.icon, *q, marker ? 1.6 : 2.2, ink)) continue;
            // Drawn: a pin in the waypoint's colour.
            const float k = float(.8 * u);
            c.polygon({{q->x, q->y}, {q->x - k, q->y - 1.3f * k}, {q->x, q->y - 2.4f * k}, {q->x + k, q->y - 1.3f * k}}, f.k(Color{0, 0, 0, 200}));
            c.polygon({{q->x, q->y - .3f * k}, {q->x - .7f * k, q->y - 1.3f * k}, {q->x, q->y - 2.2f * k}, {q->x + .7f * k, q->y - 1.3f * k}}, f.k(ink));
            continue;
        }
        if (game_icon("map." + x.kind, *q, 2.2, ink)) continue;
        // Drawn: a tower (launch site), a strip (runway) or a roofed block (KSC), white on a dark disc.
        const float k = float(.75 * u);
        c.circle(q->x, q->y, k * 1.3f, f.k(Color{0, 0, 0, 170}));
        if (x.kind == "runway") {
            c.polygon({{q->x - 1.1f * k, q->y - .3f * k}, {q->x + 1.1f * k, q->y - .3f * k}, {q->x + 1.1f * k, q->y + .3f * k},
                       {q->x - 1.1f * k, q->y + .3f * k}}, f.k(ink));
        } else if (x.kind == "ksc") {
            c.polygon({{q->x - .8f * k, q->y}, {q->x, q->y - .8f * k}, {q->x + .8f * k, q->y}}, f.k(ink));
            c.polygon({{q->x - .6f * k, q->y}, {q->x + .6f * k, q->y}, {q->x + .6f * k, q->y + .7f * k}, {q->x - .6f * k, q->y + .7f * k}}, f.k(ink));
        } else {
            c.polygon({{q->x, q->y - k}, {q->x + .55f * k, q->y + .8f * k}, {q->x - .55f * k, q->y + .8f * k}}, f.k(ink));
        }
    }
    // Vessels by type (KSP's filter), the target and the active vessel last so they stay on top.
    info.vessels_total = int(r.vessels.size());
    std::vector<const MapVessel*> order;
    for (const MapVessel& v : r.vessels)
        if (!v.active && !v.target) order.push_back(&v);
    for (const MapVessel& v : r.vessels)
        if (v.target) order.push_back(&v);
    if (active) order.push_back(active);
    for (const MapVessel* v : order) {
        if (!v->shown) continue;
        ++info.vessels_listed;
        auto q = f.marker(r.vessel_position(*v, t));
        if (!q) continue;
        ++info.vessels;
        const double k = v->active ? 1.15 : .85;
        const Color ink = v->active ? Color{255, 255, 255} : v->target ? target_color : Color{200, 208, 220};
        if (!game_icon(game_art_vessel_key(v->type), *q, 2.6 * k, ink)) {
            c.circle(q->x, q->y, float(1.35 * u * k), f.k(Color{0, 0, 0, 170}));
            vessel_glyph(c, *q, v->type, u * k, f.k(ink));
        }
        f.mark(v->active ? "vessel" : v->target ? "target" : "other:" + v->name, *q);
        f.labels.push_back(Frame::around(*q, 1.35 * u * k));
        if (v->active || v->target) f.tag(*q, Frame::around(*q, 1.35 * u * k), v->name, "", ink, 1.6f, v->name);
    }
    // A small focused disc under its markers keeps an outline in its colour on top of them (user 2026-12-05: the Mun
    // was lost under the vessel, Ap / Pe and node icons).
    if (f.focus_disc && info.focus_radius >= 3 && info.focus_radius < Frame::SMALL_DISC_UNITS * u)
        if (const MapBody* fb = r.body(info.focus_body)) {
            const Color ink = rgb(visible_body_color(fb->color), 200);
            c.ring(f.focus_disc->first.x, f.focus_disc->first.y, float(info.focus_radius + .25 * u), std::max(1.5f, float(.14 * u)), ink);
        }
    place_tags(f, body_points, space);
    // Overlay: what this view follows.
    {
        c.fill_rect(float(mode_box.x), float(mode_box.y), float(mode_box.w), float(mode_box.h), Color{2, 3, 6, 215});
        c.text(mode, 1.7f, SHADOW, area.x + 1.2 * u + 1, area.y + 1.0 * u + 1);
        c.text(mode, 1.7f, info.following ? Color{120, 220, 255} : LABEL_INK, area.x + 1.2 * u, area.y + 1.0 * u);
        if (r.source != "plugin") {
            const std::string note = "kRPC ONLY: UPDATE KSPSerialIO.Hmi FOR KSP'S MAP DATA";
            c.text(note, 1.6f, theme::WARN, area.x + 1.2 * u, area.bottom() - 1.0 * u, Anchor::MidLeft);
        }
    }
    std::sort(events.begin(), events.end(), [](const auto& a, const auto& b) { return a.seconds < b.seconds; });
    info.events = std::move(events);
    if (const MapVessel* tv = r.target_vessel()) info.target = tv->name;
    else info.target = r.target_name;
    info.drawn = true;
    info.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return info;
}

// ================================================================================================ the scene
void paint_map_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const MapControl* control,
                     const std::function<MapFrameInfo(const Rect&)>& draw_view) {
    const MapSceneLayout l = map_scene_layout(c);
    const double u = c.u;
    paint_ribbon(c, art, FlightScene::Map, p);
    if (art) {
        p.frame(c, l.view, "MAP VIEW");
        p.frame(c, l.data, "MAP CAMERA");
        p.lamp(c, l.follow, "FOLLOW GAME", Lamp::Off, true);
        p.lamp(c, l.free, "FREE", Lamp::Off, true);
        for (const auto& [r, legend] : {std::pair<Rect, const char*>{l.focus, "FOCUS"}, {l.reset, "RESET VIEW"},
                                        {l.zoom_in, "ZOOM IN"}, {l.zoom_out, "ZOOM OUT"}})
            if (r.w > 0) p.lamp(c, r, legend, Lamp::Off, true);
        p.shortcut_cap(c, l.follow_key, "Ctrl+6");
        p.shortcut_cap(c, l.focus_key, "Ctrl+7");
        // S-019: the data rows under the buttons on the skin's data module (Apollo's charcoal module, as ORBIT DATA);
        // on the portrait canvas a second module holds the right-hand column from the frame's title down.
        const double top = l.zoom_in.bottom() + 1.0 * u;
        const double col_w = main_portrait(c) ? l.zoom_out.right() + 1.2 * u - l.data.x : l.data.w;
        p.data_module(c, Rect::f(l.data.x + .8 * u, top, col_w - 1.6 * u, l.data.bottom() - 1.0 * u - top), true);
        if (main_portrait(c))
            p.data_module(c, Rect::f(l.data.x + col_w, l.data.y + 3.2 * u, l.data.w - col_w - .8 * u, l.data.h - 4.2 * u),
                          true);
        return;
    }
    const bool follow = !control || control->mode() == MapControl::Mode::Follow;
    p.lamp(c, l.follow, "FOLLOW GAME", follow ? Lamp::Green : Lamp::Off, false);
    p.lamp(c, l.free, "FREE", follow ? Lamp::Off : Lamp::White, false);
    const MapFrameInfo info = draw_view ? draw_view(l.viewport) : MapFrameInfo{};

    // The data column, lettered by the data module's painter (S-019).
    CockpitPainter& data = p.data_module(c, Rect(), false);
    const Color ink = data.ink();
    const bool light = theme::dark_lettering(ink);
    const Color value = light ? ink : data.value_ink(), warn = light ? theme::PLATE_CAUTION : theme::WARN;
    const Color plan = light ? Color{150, 80, 0} : data.plan_ink();
    // On the main screen's portrait canvas the rows start under the buttons (the landscape column's width) and continue
    // in a second, wider column right of them, from under the frame's title; MAP DATA always opens the second one.
    const bool two = main_portrait(c);
    double col_x = l.data.x, col_w = two ? l.zoom_out.right() + 1.2 * u - l.data.x : l.data.w;
    double x = col_x + 1.6 * u, value_x = col_x + col_w * .44, room = col_x + col_w - 1.2 * u - value_x;
    const double limit = l.data.bottom() - 1.0 * u;
    double y = l.zoom_in.bottom() + 2.4 * u;
    DataColumns columns{x, value_x, value_x + room};
    bool second = false;
    auto next_column = [&] {
        if (!two || second) return false;
        second = true;
        col_x += col_w, col_w = l.data.right() - col_x;
        x = col_x + 1.6 * u, value_x = col_x + col_w * .30, room = col_x + col_w - 1.2 * u - value_x;
        y = l.data.y + 5.6 * u;
        columns = DataColumns{x, value_x, value_x + room};
        return true;
    };
    auto make_room = [&](double need) { return y + need <= limit || next_column(); };
    auto section = [&](const std::string& title) {
        if (!make_room(two ? 5.3 * u : 2.6 * u)) return false;  // portrait: a title never ends a column
        y += .6 * u;
        data.text(c, title, 1.6f, data.dim_ink(), x, y, Anchor::MidLeft, col_w - 3 * u);
        y += 2.6 * u;
        return true;
    };
    // S-006: label | number on the decimal point + unit | countdown right-aligned.
    auto row = [&](const std::string& label, const std::string& text, Color color, const std::string& when = "") {
        if (!make_room(2.2 * u)) return;
        data_label(c, data, columns, y, label);
        data_value(c, data, columns, y, text, color, when, color == value ? ink : color);
        y += 2.7 * u;
    };
    if (section("CAMERA")) {
        std::string focus_mode = !control ? "VESSEL" : control->focus() == MapControl::Focus::Vessel ? "VESSEL"
                                                     : control->focus() == MapControl::Focus::Body   ? "BODY"
                                                                                                     : "TARGET";
        row("MODE", info.following ? "FOLLOW GAME" : follow ? "FOLLOW (NO GAME CAMERA)" : "FREE", follow && !info.following ? warn : value);
        row("FOCUS", info.focus.empty() ? "--" : info.focus + (info.following ? "" : "  (" + focus_mode + ")"), value);
        row("DISTANCE", info.drawn ? fmt::distance(info.distance) : "--", value);
        if (!info.following && info.drawn)
            row("PITCH / HDG", fmt::str("%.0f°  %.0f°", info.pitch * 180 / PI, std::fmod(info.yaw * 180 / PI + 720, 360.0)), value);
        row("GAME VIEW", !info.game_camera ? "--" : info.game_map ? "MAP" : info.following ? "FLIGHT: MAP FRAMING" : "FLIGHT", value);
    }
    if (two) next_column();
    if (section("MAP DATA")) {
        row("SOURCE", info.source == "plugin" ? "KSP MAP (PLUGIN)" : info.source == "krpc" ? "kRPC ONLY" : "--",
            info.source == "plugin" ? value : warn);
        if (info.source != "plugin" && !info.problem.empty()) row("WHY", info.problem, warn);
        row("PATCHES", fmt::str("%d  +%d PLANNED", info.patches, info.plan), value);
        row("VESSELS", fmt::str("%d SHOWN OF %d", info.vessels_listed, info.vessels_total), value);
        if (!info.target.empty()) row("TARGET", info.target, value);
    }
    if (!info.events.empty() && section("NEXT EVENTS"))
        for (size_t i = 0; i < info.events.size() && i < 4; ++i)
            row(info.events[i].label, info.events[i].detail, info.events[i].planned ? plan : value,
                fmt::countdown(info.events[i].seconds));
    // Review R-034: what each cluster pin holds, after the events: its legend, then all its members' names wrapped
    // over as many 2.2u lines as they need (never cut short while the column has room).
    if (!info.clusters.empty() && section("CLUSTERS"))
        for (const MapFrameInfo::Cluster& cl : info.clusters) {
            if (!make_room(2.2 * u)) break;
            data.text(c, cl.legend, 1.75f, ink, x, y, Anchor::MidLeft, value_x - x - u);
            Font& f = c.font(2.2f);
            std::string line;
            auto flush = [&] {
                if (line.empty() || y + 2.2 * u > limit) return;
                data.text(c, line, 2.2f, value, value_x, y, Anchor::MidLeft, room);
                y += 2.9 * u;
                line.clear();
            };
            // The last line that fits says how many are left ("+3 MORE") instead of ending on a comma (visual QA
            // 2026-12-05: the list was cut at the panel's foot mid-sentence).
            bool cut = false;
            for (size_t i = 0; i < cl.members.size() && !cut; ++i) {
                const std::string word = cl.members[i].first + (i + 1 < cl.members.size() ? "," : "");
                const std::string next = line.empty() ? word : line + " " + word;
                if (!line.empty() && c.text_width(f, next) > room) {
                    if (y + 2.9 * u + 2.2 * u > limit) {  // no line after this one: close it with the count
                        size_t left = cl.members.size() - i;
                        std::string closing = line;
                        while (true) {
                            const std::string more = fmt::str(" +%zu MORE", left);
                            std::string trimmed = closing;
                            if (!trimmed.empty() && trimmed.back() == ',') trimmed.pop_back();
                            if (c.text_width(f, trimmed + more) <= room || closing.find(' ') == std::string::npos) {
                                line = trimmed + more;
                                break;
                            }
                            closing = closing.substr(0, closing.rfind(' ')), ++left;
                        }
                        cut = true;
                    } else {
                        flush(), line = word;
                    }
                } else {
                    line = next;
                }
            }
            flush();
            if (cut) break;
        }
    if (y + 6.2 * u <= limit && !c.main_of_two) {  // D-007: no touch or keyboard hints on the main screen of two
        data.text(c, "DRAG: ROTATE   WHEEL / PINCH: ZOOM", 1.5f, data.dim_ink(), x, limit - 4.2 * u, Anchor::MidLeft, col_w - 3 * u);
        data.text(c, "NUMPAD 6: FOLLOW / FREE   7: FOCUS", 1.5f, data.dim_ink(), x, limit - 1.6 * u, Anchor::MidLeft, col_w - 3 * u);
    }
    (void)s;
}

}  // namespace ksphmi

// ================================================================================================ waiting globe
namespace ksphmi {

std::vector<uint32_t> render_globe(const GlobeLook& look, int size, double radius, Color air, double lon) {
    std::vector<uint32_t> out;
    if (size < 2) return out;
    if (!look.color || !(radius > 0)) return std::vector<uint32_t>(size_t(size) * size_t(size), 0u);
    MapBody b;  // Kerbin's size: the glow and the cloud shells' height in proportion
    b.name = look.body, b.radius = 600000, b.atmosphere = 70000;
    const double R = b.radius, D = 12 * R, lat = 20 * PI / 180;
    const Vec3 dir{std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
    MapPose pose;
    pose.eye = dir * D, pose.forward = dir * -1.0, pose.up = Vec3{0, 0, 1}, pose.pivot = Vec3{0, 0, 0};
    const double f = radius * std::sqrt(D * D - R * R) / R;  // the limb `radius` pixels from the centre
    pose.fov = 2 * std::atan(size / 2.0 / f) * 180 / PI;
    const MapProjector P(pose, size, size);
    RaySphere s;
    s.body = &b;
    s.eye = pose.eye;
    s.a = b.lon0, s.b = b.lon90;
    s.light = unit(P.right * -.62 + P.up * .38 + dir * .69).value_or(dir);  // upper left, the terminator on the right
    s.u0 = .25, s.du = -.25;  // KSP's layout (MAP VIEW's default; the live game's Kerbin says the same)
    const BodyDetail& color = *look.color;
    s.texture = color.argb.data(), s.tw = color.width, s.th = color.height;
    if (!color.gloss.empty()) s.gloss = color.gloss.data();
    if (look.normal) s.normal = look.normal.get();
    s.base = Color{120, 140, 160};
    s.air = air;
    // The EVE layers without their report (not cached): untinted shells a few km up, in a fixed frame.
    std::vector<CloudLayer> layers(look.clouds.size());
    for (size_t i = 0; i < look.clouds.size(); ++i) {
        layers[i].altitude = 2200 + 3000.0 * double(i);
        CloudShell shell;
        shell.layer = &layers[i];
        shell.texture = look.clouds[i];
        const double m[9] = {0, 1, 0, 0, 0, 1, 1, 0, 0};
        std::copy(m, m + 9, shell.m);
        s.clouds.push_back(std::move(shell));
    }
    ray_cast_sphere(out, size, size, 0, 0, 1, P, s);
    return out;
}

}  // namespace ksphmi
