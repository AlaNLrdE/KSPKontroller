#include "dockingscene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "docking.hpp"
#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace {

constexpr double ANGLE_FULL_SCALE = 20;  ///< degrees at the crosshair's rim for the alignment marker
constexpr double DRIFT_SECONDS = 10;     ///< the drift arrow shows where the target will be this much later

Color shade(Color a, Color b, double t) {
    auto m = [&](uint8_t x, uint8_t y) { return uint8_t(std::lround(x + (y - x) * t)); };
    return Color{m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}

/// Status colours on the panel, darkened on a light painted panel (dark lettering), as the ORBIT scene does.
struct Inks {
    Color text, dim, value, good, warn, bad;
    explicit Inks(CockpitPainter& p) {
        text = p.ink(), dim = p.dim_ink();
        value = p.in_data_module() ? p.value_ink() : text;  // S-019: phosphor values on Apollo's data module
        const bool light = theme::dark_lettering(text);
        good = light ? theme::PLATE_GOOD : theme::GOOD;
        warn = light ? theme::PLATE_CAUTION : theme::WARN;  // S-018 plate inks
        bad = light ? theme::PLATE_WARNING : theme::BAD;
    }
};

/// Colours inside the dark well (every skin's well is dark, so its drawing is light on dark).
struct WellInks {
    Color grid, scale, text, port, drift, align, good, warn;
    explicit WellInks(CockpitPainter& p) {
        const Color w = p.well();
        grid = shade(w, Color{200, 214, 222}, .28), scale = shade(w, Color{200, 214, 222}, .6);
        text = Color{214, 222, 226}, port = theme::ACCENT, drift = theme::WARN, align = Color{246, 120, 236};
        good = theme::GOOD, warn = theme::WARN;
    }
};

std::string degrees(std::optional<double> v) {
    if (!v || !std::isfinite(*v)) return "--";
    return fmt::str("%+.1f\xC2\xB0", *v);
}

std::string speed(double v, bool sign = false) {
    if (!std::isfinite(v)) return "--";
    const double a = std::fabs(v);
    return fmt::str(sign ? (a < 10 ? "%+.2f m/s" : "%+.1f m/s") : (a < 10 ? "%.2f m/s" : "%.1f m/s"), v);
}

std::string state_name(const std::string& s) {
    std::string out;
    for (char ch : s) out += ch == '_' ? ' ' : char(std::toupper(static_cast<unsigned char>(ch)));
    return out;
}

/// A point at (dx, dy) of the crosshair's radius `r` from (cx, cy) (dy up), clamped to the rim; true when clamped.
Pt place(double cx, double cy, double r, double dx, double dy, bool& clamped) {
    double len = std::hypot(dx, dy);
    clamped = len > 1;
    if (clamped) dx /= len, dy /= len;
    return Pt{float(cx + dx * r), float(cy - dy * r)};
}

void arrow(Canvas& c, Pt a, Pt b, float width, Color col) {
    const double dx = b.x - a.x, dy = b.y - a.y, len = std::hypot(dx, dy);
    if (len < 1) return;
    const double ux = dx / len, uy = dy / len, head = std::min(len * .5, width * 4.5);
    c.line(a, b, width, col);
    const Pt l{float(b.x - ux * head - uy * head * .55), float(b.y - uy * head + ux * head * .55)};
    const Pt r{float(b.x - ux * head + uy * head * .55), float(b.y - uy * head - ux * head * .55)};
    c.polygon({b, l, r}, col);
}

/// The ALIGNMENT indicator inside the well.
void paint_indicator(Canvas& c, CockpitPainter& p, const Rect& well, const Docking& d, const DockingSolution& sol) {
    const double u = c.u;
    const WellInks k(p);
    const double cx = well.centerx(), cy = well.y + (well.h - 4.0 * u) / 2 + .6 * u;
    const double r = std::min(double(well.w), well.h - 4.0 * u) * .42;
    const float thin = float(std::max(1.0, .14 * u)), thick = float(std::max(1.5, .32 * u));
    // Grid: crosshair, half and full scale rings, roll index on the rim.
    c.line({float(cx - r), float(cy)}, {float(cx + r), float(cy)}, thin, k.grid);
    c.line({float(cx), float(cy - r)}, {float(cx), float(cy + r)}, thin, k.grid);
    c.ring(float(cx), float(cy), float(r * .5), thin, k.grid);
    c.ring(float(cx), float(cy), float(r), thin, k.scale);
    for (int i = 1; i < 10; ++i) {  // tick marks every tenth of the scale on the cross
        const double t = r * i / 10, h = (i == 5 ? .9 : .45) * u;
        for (int sgn : {-1, 1}) {
            c.line({float(cx + sgn * t), float(cy - h)}, {float(cx + sgn * t), float(cy + h)}, thin, k.grid);
            c.line({float(cx - h), float(cy + sgn * t)}, {float(cx + h), float(cy + sgn * t)}, thin, k.grid);
        }
    }
    // The scale holds the target and where its drift takes it.
    const double scale = docking_scale(std::max(std::hypot(sol.x, sol.y), std::hypot(sol.x + sol.vx * DRIFT_SECONDS,
                                                                                    sol.y + sol.vy * DRIFT_SECONDS)));
    // The main screen's portrait well is about twice the landscape one: its letters 1.35 times larger (the 1.3u ring
    // label was ~9 px caps there: visual QA K1-30, K2-13).
    const float g = main_portrait(c) ? 1.35f : 1.0f;
    p.text(c, "SCALE " + docking_metres(scale), 1.6f * g, k.scale, well.x + 1.2 * u, well.y + 1.6 * g * u, Anchor::MidLeft,
           well.w * .45);
    p.text(c, fmt::str("ANGLE %.0f\xC2\xB0", ANGLE_FULL_SCALE), 1.6f * g, k.align, well.right() - 1.2 * u,
           well.y + 1.6 * g * u, Anchor::MidRight, well.w * .45);
    p.text(c, docking_metres(scale / 2), 1.3f * g, k.scale, cx + r * .5 + .5 * u, cy + .5 * u, Anchor::TopLeft);
    // Roll: the fixed index at the top, the target's top on the rim.
    const float rim = float(r + 1.1 * u);
    c.polygon({{float(cx), float(cy - r - .3 * u)}, {float(cx - .9 * u), float(cy - rim - .9 * u)},
               {float(cx + .9 * u), float(cy - rim - .9 * u)}},
              k.scale);
    if (sol.roll) {
        const double a = *sol.roll * PI / 180;
        const Color col = std::fabs(*sol.roll) < DOCKING_ROLL_DEGREES ? k.good : k.warn;
        const double sx = std::sin(a), sy = -std::cos(a);
        const Pt tip{float(cx + sx * (r + .2 * u)), float(cy + sy * (r + .2 * u))};
        const Pt back{float(cx + sx * (rim + 1.4 * u)), float(cy + sy * (rim + 1.4 * u))};
        const Pt l{float(back.x - sy * 1.0 * u), float(back.y + sx * 1.0 * u)};
        const Pt rr{float(back.x + sy * 1.0 * u), float(back.y - sx * 1.0 * u)};
        c.polygon({tip, l, rr}, col);
    }
    // Boresight: our port's axis.
    c.ring(float(cx), float(cy), float(.9 * u), thin, k.text);
    c.circle(float(cx), float(cy), float(.22 * u), k.text);
    // Target port: lateral offset, and its drift over the next seconds.
    bool clamped = false;
    const Pt port = place(cx, cy, r, sol.x / scale, sol.y / scale, clamped);
    bool drift_clamped = false;
    const Pt ahead = place(cx, cy, r, (sol.x + sol.vx * DRIFT_SECONDS) / scale, (sol.y + sol.vy * DRIFT_SECONDS) / scale,
                           drift_clamped);
    if (std::hypot(ahead.x - port.x, ahead.y - port.y) > .8 * u) arrow(c, port, ahead, thick, k.drift);
    const Color pc = sol.on_axis ? k.good : k.port;
    const float s = float(1.5 * u);
    if (clamped) {  // off the scale: an arrowhead on the rim pointing at it
        arrow(c, Pt{float(cx + (port.x - cx) * .8), float(cy + (port.y - cy) * .8)}, port, thick * 1.4f, pc);
    } else {
        c.polyline({{port.x - s, port.y - s}, {port.x + s, port.y - s}, {port.x + s, port.y + s}, {port.x - s, port.y + s}},
                   true, thick, pc);
        c.line({port.x - s * 1.7f, port.y}, {port.x + s * 1.7f, port.y}, thin, pc);
        c.line({port.x, port.y - s * 1.7f}, {port.x, port.y + s * 1.7f}, thin, pc);
    }
    // Alignment: where to steer the port to face the target head on (a ring with wings).
    if (sol.yaw && sol.pitch) {
        bool a_clamped = false;
        const Pt a = place(cx, cy, r, *sol.yaw / ANGLE_FULL_SCALE, *sol.pitch / ANGLE_FULL_SCALE, a_clamped);
        const Color ac = sol.aligned ? k.good : k.align;
        c.ring(a.x, a.y, float(1.2 * u), thick, ac);
        c.line({a.x - float(2.6 * u), a.y}, {a.x - float(1.2 * u), a.y}, thick, ac);
        c.line({a.x + float(1.2 * u), a.y}, {a.x + float(2.6 * u), a.y}, thick, ac);
        c.line({a.x, a.y - float(1.2 * u)}, {a.x, a.y - float(2.2 * u)}, thick, ac);
    }
    // Legend along the bottom of the well.
    const double ly = well.bottom() - 1.9 * g * u, third = well.w / 3;
    const std::string target = d.target == Docking::Target::Vessel ? "VESSEL CENTRE" : "TARGET PORT";
    p.text(c, target, 1.5f * g, k.port, well.x + third * .5, ly, Anchor::Center, third - u);
    p.text(c, "STEER TO ALIGN", 1.5f * g, k.align, well.x + third * 1.5, ly, Anchor::Center, third - u);
    p.text(c, fmt::str("DRIFT %.0f s", DRIFT_SECONDS), 1.5f * g, k.drift, well.x + third * 2.5, ly,
           Anchor::Center, third - u);
}

/// A labelled value cell: caption above, value below at `size` text units (S-023: HERO 6.4u for distance and closure,
/// VALUE 3.4u for the rest of APPROACH, 4.0u for the alignment errors), shrunk only to fit the cell's width.
void cell(Canvas& c, CockpitPainter& p, const Rect& r, const std::string& label, const std::string& value, Color ink,
          bool art, float size = 3.4f) {
    const double u = c.u;
    if (art) {
        // S-019: on a data module the labels are its bright caption ink (#EBECE0), the values phosphor green.
        p.text(c, label, 1.5f, p.in_data_module() ? p.ink() : p.dim_ink(), r.x, r.y + 1.1 * u, Anchor::MidLeft, r.w);
        return;
    }
    const double top = r.y + 2.4 * u;  // below the caption
    p.text(c, value, exact_units(size), ink, r.x, top + (r.bottom() - top) / 2, Anchor::MidLeft, r.w);
}

/// The cells of a frame: `n` cells in two columns below its title.
/// The data module inside a data frame (S-019): under the frame's title, inside its sides.
Rect module_of(const Rect& frame, double u) {
    return Rect::f(frame.x + .8 * u, frame.y + 3.2 * u, frame.w - 1.6 * u, frame.h - 4.0 * u);
}

// S-023: APPROACH's first row (DISTANCE, CLOSURE) is the hero row, 9u tall; the other rows 6u, the alignment
// errors' rows 6.6u.
constexpr double HERO_ROW = 9.0, ROW = 6.0, ERROR_ROW = 6.6;
Rect cell_at(const Rect& frame, double u, int i, bool hero = false, double row = ROW) {
    const double x0 = frame.x + 1.6 * u, w = (frame.w - 3.2 * u) / 2, y0 = frame.y + 4.4 * u;
    const int r = i / 2;
    const double y = y0 + (hero && r > 0 ? HERO_ROW + (r - 1) * row : r * row) * u;
    const double h = (hero && r == 0 ? HERO_ROW : row) - .4;
    return Rect::f(x0 + (i % 2) * w, y, w - u, h * u);
}

}  // namespace

std::string docking_metres(double m, bool sign) {
    if (!std::isfinite(m)) return "--";
    const double a = std::fabs(m);
    const char* f = a >= 1000 ? (sign ? "%+.2f km" : "%.2f km") : a >= 100 ? (sign ? "%+.0f m" : "%.0f m")
                    : a >= 10 ? (sign ? "%+.1f m" : "%.1f m") : (sign ? "%+.2f m" : "%.2f m");
    std::string out = fmt::str(f, a >= 1000 ? m / 1000 : m);
    if (out[0] == '-' && out.find_first_of("123456789") == std::string::npos) out[0] = '+';  // no "-0.00 m"
    return out;
}

DockingNotice docking_notice(const Snapshot& s) {
    if (s.game == "ksp2") return {"NO DOCKING DATA IN KSP 2", "the indicator reads KSP 1 docking ports through kRPC"};
    if (!s.docking) {
        if (s.docking_problem.empty()) return {"READING DOCKING PORTS...", ""};
        return {"NO DOCKING DATA", s.docking_problem};
    }
    const Docking& d = *s.docking;
    if (d.own_state == "docked")
        return {"DOCKED", d.docked_to.empty() ? "" : "to " + d.docked_to + (d.target_vessel.empty() ? "" : " (" + d.target_vessel + ")")};
    if (d.target == Docking::Target::None) return {"NO TARGET", "in KSP: right-click a docking port > Set as Target"};
    if (d.target == Docking::Target::Body)
        return {"TARGET IS A BODY: " + d.target_name, "target a docking port or a vessel to dock with"};
    if (!d.geometry) return {"NO GEOMETRY", "the target is out of physics range or just changed"};
    return {};
}

DockingSceneLayout docking_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u, gap = 1.8 * u;
    DockingSceneLayout l;
    l.ribbon = ribbon_layout(c);
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): the indicator across the width (its well as tall as the
        // landscape one), then PORTS across the width, APPROACH (as wide as the landscape column) beside ALIGNMENT
        // ERRORS, and the lamps across the width at the foot.
        const double ptop = l.ribbon.ribbon.bottom() + 1.6 * u, w = W - 2 * m;
        const double approach_h = (4.4 + HERO_ROW + 2 * ROW + .6) * u, lh = 9.5 * u;
        const double block = 14.0 * u + 1.4 * u + approach_h + 1.6 * u + lh;
        l.view = Rect::f(m, ptop, w, bottom - ptop - gap - block);
        l.well = Rect::f(l.view.x + 1.2 * u, l.view.y + 4.0 * u, l.view.w - 2.4 * u, l.view.h - 5.2 * u);
        l.ports = Rect::f(m, l.view.bottom() + gap, w, 14.0 * u);
        const double aw = 61.0 * u;
        l.approach = Rect::f(m, l.ports.bottom() + 1.4 * u, aw, approach_h);
        // as tall as APPROACH beside it: the shorter panel left a hole above the lamps (visual QA K1-30, K2-14, SP-16)
        l.alignment = Rect::f(l.approach.right() + gap, l.approach.y, w - aw - gap, approach_h);
        const double lamps_y = bottom - lh;  // along the foot (the rows above round down)
        const double lgap = .8 * u, warn_gap = 2.0 * u, lw = (w - 3 * lgap - warn_gap) / 5;
        for (size_t i = 0; i < l.lamps.size(); ++i)
            l.lamps[i] = Rect::f(m + double(i) * (lw + lgap) + (i == 4 ? warn_gap - lgap : 0), lamps_y, lw, lh);
        return l;
    }
    const double side = std::max(40.0 * u, std::min(bottom - top, W - 2 * m - gap - 52.0 * u));
    l.view = Rect::f(m, top, side, bottom - top);
    l.well = Rect::f(l.view.x + 1.2 * u, l.view.y + 4.0 * u, l.view.w - 2.4 * u, l.view.h - 5.2 * u);
    const double x = l.view.right() + gap, w = W - m - x;
    // S-023: PORTS in two lines, APPROACH with its hero row, ALIGNMENT ERRORS at 4.0u, then lamps 9.5u tall in the
    // band the column used to leave empty.
    l.ports = Rect::f(x, top, w, 14.0 * u);
    l.approach = Rect::f(x, l.ports.bottom() + 1.4 * u, w, (4.4 + HERO_ROW + 2 * ROW + .6) * u);
    l.alignment = Rect::f(x, l.approach.bottom() + 1.4 * u, w, (4.4 + 2 * ERROR_ROW + .6) * u);
    const double lamps_y = l.alignment.bottom() + 1.6 * u, lh = std::min(9.5 * u, bottom - lamps_y);
    // R-032: the four "good" lamps side by side, then a 2u gap before the red TOO FAST lamp.
    const double lgap = .8 * u, warn_gap = 2.0 * u, lw = (w - 3 * lgap - warn_gap) / 5;
    for (size_t i = 0; i < l.lamps.size(); ++i)
        l.lamps[i] = Rect::f(x + double(i) * (lw + lgap) + (i == 4 ? warn_gap - lgap : 0), lamps_y, lw, lh);
    return l;
}

std::optional<DockingHit> docking_scene_hit(const DockingSceneLayout& l, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return DockingHit{i};
    return std::nullopt;
}

void paint_docking_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p) {
    const DockingSceneLayout l = docking_scene_layout(c);
    const double u = c.u;
    static const char* const lamps[] = {"ALIGNED", "ON AXIS", "ROLL OK", "DOCKED", "TOO FAST"};
    static const char* const approach[] = {"DISTANCE", "CLOSURE", "SAFE SPEED", "AHEAD", "LATERAL X / Y", "DRIFT X / Y"};
    static const char* const alignment[] = {"PITCH", "YAW", "ROLL", "OFF AXIS"};
    paint_ribbon(c, art, FlightScene::Docking, p);
    // The PORTS / APPROACH / ALIGNMENT ERRORS columns are data: lettered on the skin's data module, if it has one.
    CockpitPainter& data = p.data_module(c, Rect(), false);
    // PORTS rows: caption x, value x.
    const double px = l.ports.x + 1.6 * u, vx = l.ports.x + 13.0 * u, vroom = l.ports.right() - 1.4 * u - vx;
    const double rows[] = {l.ports.y + 6.0 * u, l.ports.y + 10.6 * u};
    if (art) {
        p.frame(c, l.view, "ALIGNMENT");
        c.rounded_rect(l.well, float(.6 * u), p.well());
        p.frame(c, l.ports, "PORTS");
        p.frame(c, l.approach, "APPROACH");
        p.frame(c, l.alignment, "ALIGNMENT ERRORS");
        for (const Rect* f : {&l.ports, &l.approach, &l.alignment}) p.data_module(c, module_of(*f, u), true);
        static const char* const captions[] = {"OWN", "TARGET"};
        for (int i = 0; i < 2; ++i) data.text(c, captions[i], 1.5f, data.in_data_module() ? data.ink() : data.dim_ink(), px, rows[i], Anchor::MidLeft, vx - px - u);
        for (int i = 0; i < 6; ++i) cell(c, data, cell_at(l.approach, u, i, true), approach[i], "", data.ink(), true);
        for (int i = 0; i < 4; ++i) cell(c, data, cell_at(l.alignment, u, i, false, ERROR_ROW), alignment[i], "", data.ink(), true);
        for (size_t i = 0; i < l.lamps.size(); ++i) p.lamp(c, l.lamps[i], lamps[i], Lamp::Off, true);
        return;
    }
    const Inks k(data);
    const Docking* d = s.docking ? &*s.docking : nullptr;
    const std::optional<DockingSolution> sol = d ? solve_docking(*d) : std::nullopt;
    const DockingNotice notice = docking_notice(s);
    // PORTS.
    if (d) {
        std::string own = d->own_name.empty() ? "vessel centre (no docking port)" : d->own_name;
        Color own_ink = d->own_name.empty() ? k.warn : k.value;
        if (!d->own_name.empty()) {
            own += d->own_controlling ? "  CONTROL" : "  FACING TARGET";
            if (!d->own_state.empty() && d->own_state != "ready") {
                own += "  " + state_name(d->own_state);
                if (d->own_state != "docked") own_ink = k.warn;
            }
        }
        data.text(c, own, 2.1f, own_ink, vx, rows[0], Anchor::MidLeft, vroom);
        std::string target = d->target == Docking::Target::None ? "none" : d->target_name;
        if (d->target == Docking::Target::VesselPort) target += "  NEAREST FREE";
        if (d->target == Docking::Target::Vessel) target = "centre of mass (no free port)";
        if (d->target == Docking::Target::Body) target += "  BODY";
        Color target_ink = d->target == Docking::Target::None || d->target == Docking::Target::Body ? k.dim : k.value;
        if (!d->target_state.empty() && d->target_state != "ready") {
            target += "  " + state_name(d->target_state);
            if (d->own_state != "docked") target_ink = k.warn;
        }
        if (!d->target_vessel.empty() && d->target != Docking::Target::None && d->target != Docking::Target::Body)
            target += "  (" + d->target_vessel + ")";  // the target vessel joins its port's line (two lines, S-023)
        data.text(c, target, 2.1f, target_ink, vx, rows[1], Anchor::MidLeft, vroom);
    }
    if (!d || d->target == Docking::Target::None)  // how to choose them, only while nothing is chosen
        data.text(c, "chosen in KSP: Control From Here, Set as Target", 1.4f, data.dim_ink(), px,
                  l.ports.bottom() - 1.8 * u, Anchor::MidLeft, l.ports.w - 3.2 * u);
    // APPROACH and ALIGNMENT ERRORS.
    auto value = [&](const Rect& frame, int i, const std::string& text, Color ink) {
        const bool approach = &frame == &l.approach;
        cell(c, data, approach ? cell_at(frame, u, i, true) : cell_at(frame, u, i, false, ERROR_ROW), "", text, ink,
             false, approach ? (i < 2 ? 6.4f : 3.4f) : 4.0f);
    };
    if (sol) {
        value(l.approach, 0, docking_metres(sol->distance), k.value);
        value(l.approach, 1, speed(sol->closure, true), sol->too_fast ? k.bad : sol->closure < 0 ? k.warn : k.value);
        value(l.approach, 2, speed(sol->speed_limit), k.dim);
        value(l.approach, 3, docking_metres(sol->axial, true), sol->axial < 0 ? k.bad : k.value);
        value(l.approach, 4, docking_metres(sol->x, true) + " / " + docking_metres(sol->y, true), k.value);
        auto drift = [](double v) { return std::fabs(v) < .005 ? std::string("0.00") : fmt::str("%+.2f", v); };
        value(l.approach, 5, drift(sol->vx) + " / " + drift(sol->vy) + " m/s", k.value);
        // R-032: an error out of the lamps' tolerance is amber, inside it green.
        const auto ang = [&](std::optional<double> v, double limit) {
            return !v ? k.dim : std::fabs(*v) < limit ? k.good : k.warn;
        };
        value(l.alignment, 0, degrees(sol->pitch), ang(sol->pitch, DOCKING_ALIGN_DEGREES));
        value(l.alignment, 1, degrees(sol->yaw), ang(sol->yaw, DOCKING_ALIGN_DEGREES));
        value(l.alignment, 2, degrees(sol->roll), ang(sol->roll, DOCKING_ROLL_DEGREES));
        value(l.alignment, 3,
              sol->off_axis ? docking_metres(*sol->off_axis) + fmt::str("  %.1f\xC2\xB0", *sol->cone) : "--",
              sol->on_axis ? k.good : sol->cone ? k.warn : k.dim);
    } else {
        for (int i = 0; i < 6; ++i) value(l.approach, i, "--", k.dim);
        for (int i = 0; i < 4; ++i) value(l.alignment, i, "--", k.dim);
    }
    // Lamps.
    const bool docked = d && d->own_state == "docked";
    const bool roll_ok = sol && sol->roll && std::fabs(*sol->roll) < DOCKING_ROLL_DEGREES;
    p.lamp(c, l.lamps[0], lamps[0], sol && sol->aligned ? Lamp::Green : Lamp::Off, false);
    p.lamp(c, l.lamps[1], lamps[1], sol && sol->on_axis ? Lamp::Green : Lamp::Off, false);
    p.lamp(c, l.lamps[2], lamps[2], roll_ok ? Lamp::Green : Lamp::Off, false);
    p.lamp(c, l.lamps[3], lamps[3], docked ? Lamp::Green : Lamp::Off, false);
    p.lamp(c, l.lamps[4], lamps[4], sol && sol->too_fast ? Lamp::Red : Lamp::Off, false);
    // The indicator, or why there is none.
    if (sol && notice.headline.empty()) {
        const Rect keep = c.clip();
        c.set_clip(l.well);
        paint_indicator(c, p, l.well, *d, *sol);
        c.set_clip(keep);
        return;
    }
    const WellInks w(p);
    p.text(c, notice.headline, 3.0f, docked ? w.good : w.text, l.well.centerx(), l.well.centery() - 1.6 * u,
           Anchor::Center, l.well.w - 4 * u);
    if (!notice.hint.empty())
        p.text(c, notice.hint, 1.7f, w.scale, l.well.centerx(), l.well.centery() + 2.6 * u, Anchor::Center,
               l.well.w - 4 * u);
}

}  // namespace ksphmi
