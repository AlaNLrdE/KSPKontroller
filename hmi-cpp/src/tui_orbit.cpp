// ksptui ORBIT (F3) and DOCKING (F7): braille plots from the Snapshot's orbit, maneuver, target, encounter and
// docking data, with the core's conic and docking geometry (orbitview.cpp, docking.cpp). Nothing is sent from here.
#include <algorithm>
#include <cmath>

#include "docking.hpp"
#include "fmt.hpp"
#include "tui_draw.hpp"

namespace ksphmi::tui {

namespace {

/// The view plane of ORBIT's modes: the inertial plane of the orbit, or edge-on with the body's north up (kRPC's
/// body frame has y towards the north pole).
Axes view_axes_for(const OrbitState& os, OrbitView view) {
    if (view != OrbitView::Side) return os.axes;
    const Vec3 north{0, 1, 0};
    Vec3 x = os.axes.x - north * dot(os.axes.x, north);
    return {unit(x).value_or(Vec3{1, 0, 0}), north};
}

Point2 proj(const Axes& ax, const Vec3& v) { return {dot(v, ax.x), dot(v, ax.y)}; }

/// Braille canvas with metres-to-dots mapping.
struct Plot {
    Braille br;
    double k = 1, cx = 0, cy = 0, px = 0, py = 0;  ///< dots per metre, centre in dots, pan in metres
    Plot(int cw, int ch) : br(cw, ch) {}
    Point2 at(const Point2& m) const { return {cx + (m.first - px) * k, cy - (m.second - py) * k}; }
    void track(const std::vector<Point2>& pts, Rgb c, int dash = 0, Point2 offset = {}) {
        for (size_t i = 1; i < pts.size(); ++i) {
            const Point2 a = at({pts[i - 1].first + offset.first, pts[i - 1].second + offset.second});
            const Point2 b = at({pts[i].first + offset.first, pts[i].second + offset.second});
            if (dash && (i / size_t(dash)) % 2) continue;
            br.line(a.first, a.second, b.first, b.second, c);
        }
    }
    void disc(const Point2& centre_m, double radius_m, Rgb c, bool dither) {
        const Point2 o = at(centre_m);
        const double r = std::max(0.8, radius_m * k);
        for (int y = int(o.second - r) - 1; y <= int(o.second + r) + 1; ++y)
            for (int x = int(o.first - r) - 1; x <= int(o.first + r) + 1; ++x)
                if ((!dither || (x + y) % 2 == 0) && std::hypot(x - o.first, y - o.second) <= r) br.dot(x, y, c);
    }
    void mark(const Point2& m, Rgb c, bool cross = false) {
        const Point2 p = at(m);
        for (const auto& o : cross ? CROSS : PLUS) br.dot(p.first + o[0], p.second + o[1], c);
    }
};

std::vector<Point2> whole(const Conic& c, const Axes& ax, double limit_r = 0) {
    std::vector<Point2> pts;
    const double lim = c.eccentricity < 1 ? PI : std::acos(-1 / c.eccentricity) * 0.97;
    for (int i = 0; i <= 240; ++i) {
        const double nu = -lim + 2 * lim * i / 240.0;
        if (auto p = c.position(nu)) {
            if (limit_r > 0 && std::sqrt(dot(*p, *p)) > limit_r) continue;
            pts.push_back(proj(ax, *p));
        }
    }
    return pts;
}

/// A label in the plot's cell grid at the cell of point `m`, nudged right of it and kept inside the box.
void label(Area& a, int x0, int y0, int cw, int ch, const Plot& pl, const Point2& m, const std::string& text, Rgb c,
           bool left = false) {
    const Point2 p = pl.at(m);
    int cx = int(p.first / 2), cy = int(p.second / 4);
    const int w = text_width(text);
    cx = left ? cx - w - 1 : cx + 2;
    cx = std::max(0, std::min(cw - w, cx));
    cy = std::max(0, std::min(ch - 1, cy));
    a.text(x0 + cx, y0 + cy, text, c, std::nullopt, BOLD);
}

void elements(Area& a, int x, int y, int w, int rows, const Snapshot& s, const Theme& t) {
    const std::pair<const char*, std::string> lines[] = {
        {"Apoapsis", fmt::distance(s.apoapsis)},
        {"Periapsis", fmt::distance(s.periapsis)},
        {"Eccentricity", fmt::str("%.4f", s.eccentricity)},
        {"Inclination", fmt::degrees(s.inclination)},
        {"Period", s.period > 0 ? fmt::duration(s.period) : "--"},
        {"Semi-major", fmt::distance(s.semi_major_axis)},
        {"True anomaly", fmt::str("%.1f°", degrees_of(s.true_anomaly))},
        {"Time to Ap", fmt::countdown(s.time_to_apoapsis)},
        {"Time to Pe", fmt::countdown(s.time_to_periapsis)},
    };
    for (int i = 0; i < rows && i < 9; ++i) {
        a.text(x, y + i, lines[i].first, t.dim);
        a.text_right(x + w, y + i, lines[i].second, t.fg, std::nullopt, BOLD);
    }
}

/// Altitude over one period from now, from the conic (orbitview.cpp's anomaly arithmetic).
std::vector<double> altitude_profile(const Snapshot& s, int n) {
    std::vector<double> out;
    if (!s.orbit_state) return out;
    const auto c = s.orbit_state->conic();
    if (!c || c->eccentricity >= 1 || s.period <= 0) return out;
    const double nu0 = anomaly_of(*c, s.orbit_state->position);
    for (int i = 0; i < n; ++i) {
        const auto nu = anomaly_after(*c, s.orbit_state->mu, nu0, s.period * i / n);
        if (!nu) return {};
        out.push_back(c->p / (1 + c->eccentricity * std::cos(*nu)) - s.body_radius);
    }
    return out;
}

void node_panel(Area& a, int x, int y, int w, int rows, const Snapshot& s, const Theme& t) {
    if (!s.nav || !s.nav->node_dv) {
        a.text(x, y, "no maneuver node", t.dim);
        a.text(x, y + 2, clip("plan one in MECHJEB (F6):", w), t.dim);
        a.button(x, y + 3, "[ MANEUVER PLANNER ]", "scene mechjeb; mj page maneuver", t.acc);
        return;
    }
    std::vector<std::pair<std::string, std::string>> lines = {
        {"Total ΔV", fmt::str("%.1f m/s", *s.nav->node_dv)},
        {"Remaining", s.nav->node_remaining ? fmt::str("%.1f m/s", *s.nav->node_remaining) : "--"},
        {"Burn time", s.nav->burn_seconds ? fmt::mmss(*s.nav->burn_seconds) : "--"},
        {"Starts in", s.nav->node_time ? fmt::countdown(*s.nav->node_time) : "--"}};
    if (s.maneuver_orbit && s.orbit_state)
        if (const auto c = s.maneuver_orbit->conic(*s.orbit_state)) {
            lines.push_back({"New Ap", c->apoapsis() ? fmt::distance(*c->apoapsis() - s.body_radius) : "escape"});
            lines.push_back({"New Pe", fmt::distance(c->periapsis() - s.body_radius)});
        }
    int row = 0;
    for (const auto& [l, val] : lines) {
        if (row >= rows - 2) break;
        a.text(x, y + row, l, t.dim);
        a.text_right(x + w, y + row, val, l == "Total ΔV" ? t.warn : t.fg, std::nullopt, BOLD);
        ++row;
    }
    a.button(x, y + rows - 1, "[ NODE EXECUTOR ]", "scene mechjeb; mj page node", t.acc);
}

}  // namespace

// ================================================================================================= ORBIT
void orbit_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Theme& t = a.t;
    const Ui& ui = c.ui;
    const bool compact = c.compact();
    const int bx = compact ? 0 : 1, by = compact ? 1 : 2, bw = compact ? 52 : 82, bh = compact ? 21 : 36;
    const char* mode = ui.orbit_view == OrbitView::Side ? "SIDE" : ui.orbit_view == OrbitView::System ? "SYSTEM" : "INERTIAL";
    a.box(bx, by, bw, bh, std::string("ORBIT · ") + mode + " · " + upper(fmt::body(s.body)));
    const int px = bx + 1, py = by + 1, cw = bw - 2, ch = bh - (compact ? 2 : 3);
    if (!compact)
        a.text(px + 1, by + bh - 2, clip("wheel +/- zoom   ←↑↓→ pan   v side   s system   i inertial   0 reset", cw - 2),
               t.dim);
    // the view buttons (clicks)
    {
        int hx = bx + bw - (compact ? 22 : 30);
        hx = a.button(hx, by, compact ? "[v]" : "[ side ]", "view side", t.acc) + 1;
        hx = a.button(hx, by, compact ? "[s]" : "[ system ]", "view system", t.acc) + 1;
        a.button(hx, by, compact ? "[+]" : "[ + ]", "zoom in", t.acc);
        a.button(hx + (compact ? 3 : 5), by, compact ? "[-]" : "[ - ]", "zoom out", t.acc);
    }
    // the side panels
    const int rx = compact ? 52 : 84, rw = compact ? 28 : 35;
    a.box(rx, by, rw, compact ? 12 : 18, "ELEMENTS");
    elements(a, rx + 2, by + 1, rw - 4, compact ? 9 : 9, s, t);
    if (!compact) {
        a.text(rx + 2, by + 11, "Altitude over one period", t.dim);
        const auto prof = altitude_profile(s, rw - 4);
        if (!prof.empty()) {
            spark(a.b, a.tier, a.ox + rx + 2, a.oy + by + 13, prof, t.acc);
            a.text(rx + 2, by + 14, "now", t.dim);
            a.text_right(rx + rw - 2, by + 14, "+1 period", t.dim);
        }
    }
    const int ny = compact ? by + 12 : by + 18;
    a.box(rx, ny, rw, compact ? 9 : 18, "NODE");
    node_panel(a, rx + 2, ny + 1, rw - 4, compact ? 7 : 16, s, t);

    if (!s.orbit_state) {
        a.text(px + 2, py + ch / 2, "no orbit data", t.dim);
        return;
    }
    const OrbitState& os = *s.orbit_state;
    const Axes ax = view_axes_for(os, ui.orbit_view);
    Plot pl(cw, ch);
    const auto conic = os.conic();
    const Point2 me = proj(ax, os.position);
    double extent = std::max(s.body_radius * 1.05, std::hypot(me.first, me.second));
    if (conic && conic->apoapsis()) extent = std::max(extent, *conic->apoapsis());
    else extent = std::max(extent, std::hypot(me.first, me.second) * 2.5);
    if (ui.orbit_view == OrbitView::System)
        for (const SystemBody& b : s.satellites)
            if (const auto bc = b.conic(os); bc && bc->apoapsis()) extent = std::max(extent, *bc->apoapsis() * 1.05);
    extent /= std::max(0.01, ui.orbit_zoom);
    const double pw = pl.br.width(), ph = pl.br.height();
    pl.k = std::min(pw, ph) / 2 * 0.9 / std::max(1.0, extent);
    pl.cx = pw / 2, pl.cy = ph / 2;
    pl.px = ui.pan_x * extent * ui.orbit_zoom, pl.py = ui.pan_y * extent * ui.orbit_zoom;

    // Labels first (blit fills only blank cells), then dots: vessel, markers, orbits, body (first dot colours a cell).
    label(a, px, py, cw, ch, pl, me, s.vessel.empty() ? "vessel" : clip(s.vessel, 16), t.hero);
    if (conic && ui.orbit_view != OrbitView::System) {
        if (const auto ap = conic->apoapsis(); ap && conic->eccentricity < 1)
            if (const auto p = conic->position(PI))
                label(a, px, py, cw, ch, pl, proj(ax, *p), "Ap " + fmt::distance(*ap - s.body_radius), t.acc, true);
        if (const auto p = conic->position(0))
            label(a, px, py, cw, ch, pl, proj(ax, *p), "Pe " + fmt::distance(conic->periapsis() - s.body_radius),
                  level_colour(t, periapsis_level(s), t.acc));
    }
    a.text(px + std::max(0, cw / 2 - int(s.body.size()) / 2), py + ch / 2, upper(fmt::body(s.body)), t.hero, std::nullopt, BOLD);
    pl.mark(me, t.good);
    // the maneuver: node point and planned orbit (dashed)
    if (s.maneuver_orbit) {
        const Point2 n = proj(ax, s.maneuver_orbit->position);
        pl.mark(n, t.warn, true);
        if (ui.orbit_view != OrbitView::System) label(a, px, py, cw, ch, pl, n, "node", t.warn);
        if (const auto mc = s.maneuver_orbit->conic(os)) {
            const double soi = s.maneuver_orbit->soi;
            if (const auto span = conic_span(*mc, anomaly_of(*mc, s.maneuver_orbit->position), soi))
                pl.track(conic_track(*mc, *span, ax, 240), t.warn, 3);
        }
    }
    // the target and its orbit, the closest approach
    if (s.target_orbit) {
        const Point2 tp = proj(ax, s.target_orbit->position);
        pl.mark(tp, t.bad);
        label(a, px, py, cw, ch, pl, tp, clip(s.target_orbit->name, 14), t.bad);
        if (const auto tc = s.target_orbit->conic(os)) pl.track(whole(*tc, ax), t.bad, 4);
    }
    if (s.approach) {
        pl.mark(proj(ax, s.approach->vessel), t.bad, true);
        pl.mark(proj(ax, s.approach->target), t.bad, true);
    }
    // encounters: the patch around the moon where it enters
    for (const Encounter& e : s.encounters) {
        const Point2 entry = proj(ax, e.entry());
        pl.mark(entry, t.warn);
        std::string l = "→ " + e.body;
        if (const auto pe = e.periapsis_altitude()) l += " Pe " + fmt::distance(*pe);
        label(a, px, py, cw, ch, pl, entry, clip(l, 24), t.warn);
        if (const auto ec = e.conic())
            if (const auto sp = e.span()) pl.track(conic_track(*ec, *sp, ax, 160), e.planned ? t.warn : t.acc, e.planned ? 3 : 0,
                                                   proj(ax, e.center));
        pl.disc(proj(ax, e.center), e.radius, t.dim, false);
    }
    // moons: their orbits in the system view, an arrow with the distance at the edge otherwise
    int edge_row = 0;
    for (const SystemBody& b : s.satellites) {
        const Point2 bp = proj(ax, b.position);
        const Point2 d = pl.at(bp);
        const bool inside = d.first >= 0 && d.second >= 0 && d.first < pw && d.second < ph;
        if (ui.orbit_view == OrbitView::System || inside) {
            if (ui.orbit_view == OrbitView::System)
                if (const auto bc = b.conic(os)) pl.track(whole(*bc, ax), t.dim, 2);
            pl.disc(bp, b.radius, Rgb{150, 150, 150}, false);
            label(a, px, py, cw, ch, pl, bp, b.name, t.fg);
        } else if (edge_row < 2) {
            const double dx = bp.first - pl.px, dy = bp.second - pl.py;
            const char* arrow = std::fabs(dx) > std::fabs(dy) * 2 ? (dx > 0 ? "→" : "←")
                                : std::fabs(dy) > std::fabs(dx) * 2 ? (dy > 0 ? "↑" : "↓")
                                : dx > 0 ? (dy > 0 ? "↗" : "↘") : (dy > 0 ? "↖" : "↙");
            const std::string l = b.name + " " + arrow + " " + fmt::distance(std::hypot(dx, dy));
            a.text_right(px + cw - 1, py + edge_row, clip(l, cw / 2), t.dim);
            ++edge_row;
        }
    }
    // the current orbit
    if (conic) {
        const double soi = s.maneuver_orbit ? s.maneuver_orbit->soi : 0;
        pl.track(whole(*conic, ax, soi > 0 && std::isfinite(soi) ? soi : 0), t.acc);
    }
    // the body (dithered so orbits read across it); the equator in the side view
    pl.disc({0, 0}, s.body_radius, Rgb{60, 120, 200}, true);
    if (ui.orbit_view == OrbitView::Side) {
        const Point2 l0 = pl.at({-extent * 2, 0}), l1 = pl.at({extent * 2, 0});
        pl.br.line(std::max(0.0, l0.first), l0.second, std::min(pw - 1, l1.first), l1.second, t.dim, 2);
    }
    pl.br.blit(a.b, a.tier, a.ox + px, a.oy + py);
}

// ================================================================================================= DOCKING
void docking_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Theme& t = a.t;
    const bool compact = c.compact();
    const int bx = compact ? 0 : 1, by = compact ? 1 : 2, bw = compact ? 44 : 64, bh = compact ? 21 : 36;
    a.box(bx, by, bw, bh, "DOCKING · ALIGNMENT");
    const int rx = bx + bw + 1, rw = (compact ? 80 : 119) - rx;
    a.box(rx, by, rw, bh, "APPROACH");
    if (!s.docking) {
        a.text(bx + 3, by + 3, s.docking_problem.empty() ? "no docking data yet" : clip(s.docking_problem, bw - 6), t.dim);
        a.text(bx + 3, by + 5, clip("Target a docking port or a vessel in KSP.", bw - 6), t.dim);
        return;
    }
    const Docking& d = *s.docking;
    int row = by + 1;
    auto line = [&](const std::string& l, const std::string& val, Rgb col) {
        if (row >= by + bh - 1) return;
        a.text(rx + 2, row, l, t.dim);
        a.text_right(rx + rw - 2, row, clip(val, rw - 4 - text_width(l) - 1), col, std::nullopt, BOLD);
        ++row;
    };
    static const char* const kinds[] = {"none", "body", "port", "vessel port", "vessel"};
    line("Target", d.target_name.empty() ? "none" : d.target_name, t.fg);
    if (!d.target_vessel.empty()) line("Of", d.target_vessel, t.fg);
    line("Kind", kinds[int(d.target)], t.fg);
    line("Own port", d.own_name.empty() ? "no docking port" : d.own_name, t.fg);
    if (!d.own_state.empty()) line("State", d.own_state + (d.docked_to.empty() ? "" : " → " + d.docked_to), t.fg);
    const auto sol = solve_docking(d);
    if (!sol) {
        a.text(bx + 3, by + 3, d.target == Docking::Target::None ? "no target" : "no geometry for this target", t.dim);
        return;
    }
    ++row;
    line("Distance", fmt::str("%.2f m", sol->distance), t.hero);
    line("Closing", fmt::str("%+.2f m/s", sol->closure), sol->too_fast ? t.bad : t.good);
    line("Safe speed", fmt::str("%.2f m/s", sol->speed_limit), t.fg);
    if (row < by + bh - 2) {
        a.text(rx + 2, row, "speed", t.dim);
        a.hbar(rx + 8, row, rw - 10, sol->speed_limit > 0 ? std::fabs(sol->closure) / (sol->speed_limit * 2) : 0,
               sol->too_fast ? t.bad : t.good);
        ++row;
    }
    line("Lateral X / Y", fmt::str("%+.2f / %+.2f m", sol->x, sol->y), t.fg);
    line("Drift X / Y", fmt::str("%+.2f / %+.2f m/s", sol->vx, sol->vy), t.fg);
    if (sol->yaw && sol->pitch) line("Yaw / Pitch", fmt::str("%+.1f° / %+.1f°", *sol->yaw, *sol->pitch), sol->aligned ? t.good : t.warn);
    if (sol->roll) line("Roll", fmt::str("%+.1f°", *sol->roll), std::fabs(*sol->roll) < DOCKING_ROLL_DEGREES ? t.good : t.warn);
    if (sol->cone) line("Off axis", fmt::str("%.1f° %.2f m", *sol->cone, sol->off_axis.value_or(0)), sol->on_axis ? t.good : t.warn);
    ++row;
    if (row < by + bh - 1) {
        int x = rx + 2;
        x = a.text(x, row, sol->aligned ? "[x] ALIGNED" : "[ ] ALIGNED", sol->aligned ? t.good : t.dim, std::nullopt, BOLD) + 2;
        x = a.text(x, row, sol->on_axis ? "[x] ON AXIS" : "[ ] ON AXIS", sol->on_axis ? t.good : t.dim, std::nullopt, BOLD) + 2;
        if (sol->too_fast) a.text(x, row, "TOO FAST", t.bad, std::nullopt, BOLD);
    }
    // the crosshair: rings, axes, the target's lateral offset (+), its drift and where to steer (x)
    const int pcw = bw - 2, pch = bh - 2;
    Braille br(pcw, pch);
    const double pw = br.width(), ph = br.height(), cx = pw / 2, cy = ph / 2, r = std::min(pw, ph) / 2 - 2;
    const double scale = docking_scale(std::max(std::fabs(sol->x), std::fabs(sol->y)));
    const Point2 tp{cx + sol->x / scale * r, cy - sol->y / scale * r};
    for (const auto& o : PLUS) br.dot(tp.first + o[0], tp.second + o[1], sol->on_axis ? t.good : t.warn);
    br.line(tp.first, tp.second, tp.first + sol->vx / scale * r * 5, tp.second - sol->vy / scale * r * 5, t.warn, 1);
    if (sol->yaw && sol->pitch) {
        const Point2 ap{cx + *sol->yaw / 10 * r, cy - *sol->pitch / 10 * r};
        for (const auto& o : CROSS) br.dot(ap.first + o[0], ap.second + o[1], t.acc);
    }
    for (double f : {1.0, 0.5}) {
        for (int i = 0; i < 180; ++i) {
            const double an = i * 2 * PI / 180;
            br.dot(cx + std::cos(an) * r * f, cy + std::sin(an) * r * f, t.dim);
        }
    }
    br.line(cx - r, cy, cx + r, cy, t.frame, 2);
    br.line(cx, cy - r, cx, cy + r, t.frame, 2);
    a.text(bx + 2, by + bh - 2, clip(fmt::str("scale ±%g m   + target   x steer (±10°)", scale), bw - 4), t.dim);
    br.blit(a.b, a.tier, a.ox + bx + 1, a.oy + by + 1);
}

}  // namespace ksphmi::tui
