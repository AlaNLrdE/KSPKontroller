// ksptui layout, themes and scenes (tui_scenes.hpp): chrome, GLANCE, INSTRUMENTS, the waiting screens, the command
// line and the scene dispatch; the phase 2 scenes are in tui_orbit.cpp, tui_map.cpp and tui_panels.cpp. Values come
// from the same Snapshot as ksphmi and are formatted with fmt.hpp, cautions.hpp and events.hpp: no flight logic of
// its own, and nothing is sent from here.
#include "tui_scenes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "cautions.hpp"
#include "events.hpp"
#include "fmt.hpp"
#include "navmath.hpp"
#include "netinfo.hpp"
#include "tui_control.hpp"
#include "tui_draw.hpp"
#include "tui_gfx.hpp"
#include "vec.hpp"

namespace ksphmi::tui {

// ------------------------------------------------------------------------------------------------- themes, names

const std::vector<Theme>& themes() {
    static const std::vector<Theme> list = {
        {"stock", {10, 12, 16}, {200, 205, 210}, {110, 118, 130}, {70, 90, 110}, {120, 200, 255}, {120, 200, 255},
         {90, 210, 120}, {240, 190, 60}, {240, 80, 70}, {235, 240, 245}, {40, 44, 52}, {30, 60, 90}, false},
        {"phosphor", {4, 12, 6}, {80, 230, 110}, {30, 120, 55}, {40, 160, 70}, {140, 255, 160}, {140, 255, 160},
         {80, 230, 110}, {180, 255, 180}, {200, 255, 200}, {170, 255, 185}, {10, 40, 18}, {20, 70, 35}, true},
        {"amber", {14, 8, 2}, {255, 176, 40}, {140, 90, 20}, {190, 120, 20}, {255, 210, 120}, {255, 210, 120},
         {255, 176, 40}, {255, 220, 150}, {255, 240, 200}, {255, 215, 130}, {50, 30, 6}, {80, 50, 10}, true},
    };
    return list;
}

const Theme* find_theme(const std::string& name) {
    for (const Theme& t : themes())
        if (name == t.name) return &t;
    return nullptr;
}

namespace {
const char* const SCENE_NAMES[] = {"GLANCE",  "INSTRUMENTS", "ORBIT",     "MAP",     "COCKPIT", "MECHJEB",
                                   "DOCKING", "CONTRACTS",   "CAMERAS",   "QUIT",    "VESSEL"};
const char* const FKEY_LONG[] = {"GLANCE", "INSTR", "ORBIT", "MAP",  "COCKPT", "MECHJB",
                                 "DOCK",   "CONTR", "CAMS",  "QUIT", "VESSEL"};
const char* const FKEY_SHORT[] = {"GLNC", "INST", "ORBT", "MAP", "CKPT", "MJ", "DOCK", "CTR", "CAM", "QUIT", "VSL"};
/// The biggest readable form of a distance that fits `cells` in the big font.
std::pair<std::string, std::string> hero_distance(double m, int cells, int scale) {
    if (!std::isfinite(m)) return {"--", "m"};
    std::vector<std::pair<std::string, std::string>> forms;
    if (std::fabs(m) < 1e5) forms.push_back({grouped(m, 0), "m"});
    forms.push_back({grouped(m / 1e3, 1), "km"});
    forms.push_back({grouped(m / 1e3, 0), "km"});
    forms.push_back({grouped(m / 1e6, 1), "Mm"});
    forms.push_back({grouped(m / 1e6, 0), "Mm"});
    forms.push_back({grouped(m / 1e9, 1), "Gm"});
    forms.push_back({grouped(m / 1e9, 0), "Gm"});
    for (const auto& f : forms)
        if (big_width(f.first, scale) <= cells) return f;
    return forms.back();
}

std::pair<std::string, std::string> hero_speed(double v, int cells, int scale) {
    if (!std::isfinite(v)) return {"--", "m/s"};
    std::pair<std::string, std::string> f{grouped(v, 0), "m/s"};
    if (std::fabs(v) >= 1e5 || big_width(f.first, scale) > cells) f = {grouped(v / 1e3, 1), "km/s"};
    return f;
}

// ------------------------------------------------------------------------------------------------- pictures

/// The NavBall as a d x d picture from the vessel's surface attitude: sky and ground, horizon, pitch bands every
/// 30 degrees, meridians every 45, the prograde / normal / radial / target / maneuver markers and the boresight.
Image navball_image(const Navigation& n, int d) {
    Image img(d, d);
    Basis axes;
    try {
        axes = basis(n.rotation);
    } catch (const std::invalid_argument&) {
        axes = basis(Quat{0, 0, 0, 1});
    }
    const double r = d / 2.0 - 0.5;
    const double line = std::max(1.2, 120.0 / d);  // degrees: about one pixel at the ball's centre
    const Rgb sky{40, 110, 190}, ground{150, 96, 50};
    for (int py = 0; py < d; ++py) {
        for (int px = 0; px < d; ++px) {
            const double nx = (px - r) / r, ny = (py - r) / r;
            if (nx * nx + ny * ny > 1) continue;
            const double nz = std::sqrt(std::max(0.0, 1 - nx * nx - ny * ny));
            const Vec3 v = axes.right * nx + axes.up * (-ny) + axes.forward * nz;
            const double pitch = degrees_of(std::asin(std::max(-1.0, std::min(1.0, v.x))));
            const double heading = degrees_of(std::atan2(v.z, v.y));
            Rgb c = pitch > 0 ? sky : ground;
            double boost = 1;
            if (std::fabs(pitch) < line) {
                c = {235, 235, 235};
            } else if (std::fabs(std::fmod(std::fabs(pitch) + line / 2, 30.0)) < line) {
                boost = 1.35;
            } else if (std::fabs(pitch) < 70 && std::fabs(std::fmod(heading + 360 + line, 45.0)) < line * 1.4) {
                boost = 1.25;
            }
            const double shade = (0.55 + 0.45 * nz) * boost;
            img.set(px, py, {std::min(255, int(c.r * shade)), std::min(255, int(c.g * shade)), std::min(255, int(c.b * shade))});
        }
    }
    struct Marker {
        const std::optional<Vec3>* v;
        Rgb colour;
        bool both;
    } markers[] = {{&n.prograde, {235, 210, 40}, true},  {&n.normal, {220, 90, 220}, true},
                   {&n.radial, {80, 220, 230}, true},    {&n.target, {255, 120, 200}, false},
                   {&n.maneuver, {65, 140, 255}, false}};
    for (const Marker& m : markers) {
        if (!*m.v) continue;
        const auto u = unit(**m.v);
        if (!u) continue;
        for (int side = 0; side < (m.both ? 2 : 1); ++side) {
            const Vec3 p = projected(side ? -*u : *u, axes);
            if (p.z < 0.03) continue;
            const int cx = int(std::lround(r + p.x * r * 0.92)), cy = int(std::lround(r + p.y * r * 0.92));
            if (side == 0) {  // the vector itself: a plus
                for (const auto& o : PLUS) img.set(cx + o[0], cy + o[1], m.colour);
            } else {  // the opposite: a cross
                for (const auto& o : CROSS) img.set(cx + o[0], cy + o[1], m.colour);
            }
        }
    }
    const int c = int(r + 0.5);
    for (int dx = -std::max(3, d / 6); dx <= std::max(3, d / 6); ++dx)  // the fixed boresight
        if (std::abs(dx) > 1) img.set(c + dx, c, {255, 140, 0});
    img.set(c, c, {255, 140, 0});
    return img;
}

/// The VT100 attitude indicator: ground ':', horizon '_', reticle '-w-' (from the proposal's VT100 frame).
void ascii_attitude(Area& a, int x0, int y0, int w, int h, double pitch, double roll) {
    const double rr = radians(roll);
    for (int yy = 0; yy < h; ++yy) {
        for (int xx = 0; xx < w; ++xx) {
            const double nx = (xx - (w - 1) / 2.0) / ((w - 1) / 2.0), ny = (yy - (h - 1) / 2.0) / ((h - 1) / 2.0);
            if (nx * nx + ny * ny > 1.05) continue;
            const double ry = nx * std::sin(rr) + ny * std::cos(rr);
            const double lat = -ry * 60 + pitch;
            char32_t ch = U' ';
            if (std::fabs(lat) < 60.0 / h) ch = U'_';
            else if (lat < 0) ch = U':';
            else if ((xx + yy) % 7 == 0) ch = U'.';
            a.put(x0 + xx, y0 + yy, ch, a.t.fg);
        }
    }
    const int cx = x0 + w / 2, cy = y0 + h / 2;
    a.text(cx - 1, cy, "-w-", a.t.fg, std::nullopt, BOLD);
}

void navball(Area& a, int x, int y, int cells, const Snapshot& s) {
    if (!s.nav) {
        a.text(x, y + cells / 4, "no attitude data", a.t.dim);
        return;
    }
    if (a.tier == Tier::T0) {
        ascii_attitude(a, x, y, cells, cells / 2, s.nav->pitch, s.nav->roll);
        return;
    }
    const Image img = navball_image(*s.nav, cells);
    halfblocks(a.b, a.ox + x, a.oy + y, img);
}

/// The orbit in braille: the body, its atmosphere, the orbit, the planned orbit dashed and the vessel.
void orbit_plot(Area& a, int x, int y, int cw, int ch, const Snapshot& s) {
    if (!s.orbit_state) {
        a.text(x + 1, y + ch / 2, "no orbit data", a.t.dim);
        return;
    }
    const OrbitState& os = *s.orbit_state;
    Braille br(cw, ch);
    const auto conic = os.conic();
    std::vector<Point2> track;
    if (conic) {
        const double limit = conic->eccentricity < 1 ? PI : std::acos(-1 / conic->eccentricity) * 0.97;
        for (int i = 0; i <= 240; ++i) {
            const double nu = -limit + 2 * limit * i / 240.0;
            if (auto p = conic->position(nu)) track.push_back(os.project(*p));
        }
    }
    const Point2 me = os.vessel_point();
    // Zoom so the apoapsis (or the vessel, on an escape) reaches 90 % of the box's half height.
    double extent = std::max(s.body_radius * 1.05, std::hypot(me.first, me.second));
    if (conic && conic->apoapsis()) extent = std::max(extent, *conic->apoapsis());
    else extent = std::max(extent, std::hypot(me.first, me.second) * 2.5);
    const double pw = br.width(), ph = br.height();
    const double k = std::min(pw, ph) / 2 * 0.9 / std::max(1.0, extent);
    const double cx = pw / 2, cy = ph / 2;
    auto px = [&](const Point2& p) { return Point2{cx + p.first * k, cy - p.second * k}; };
    // First dot of a cell sets its colour: the vessel first, then the orbits, then the body.
    const Point2 v = px(me);
    for (const auto& o : PLUS) br.dot(v.first + o[0], v.second + o[1], a.t.good);
    for (size_t i = 1; i < track.size(); ++i) {
        const Point2 p0 = px(track[i - 1]), p1 = px(track[i]);
        br.line(p0.first, p0.second, p1.first, p1.second, a.t.acc);
    }
    if (s.maneuver_orbit) {
        if (auto planned = s.maneuver_orbit->conic(os)) {
            const double limit = planned->eccentricity < 1 ? PI : std::acos(-1 / planned->eccentricity) * 0.97;
            Point2 prev{};
            for (int i = 0; i <= 240; ++i) {
                const auto p = planned->position(-limit + 2 * limit * i / 240.0);
                if (!p) continue;
                const Point2 q = px(os.project(*p));
                if (i && i % 4 < 2) br.line(prev.first, prev.second, q.first, q.second, a.t.warn);
                prev = q;
            }
        }
    }
    // The body dithered (every other dot), so the orbit stays readable across it; no atmosphere ring at this size.
    const double rb = s.body_radius * k;
    for (int yy = 0; yy < br.height(); ++yy)
        for (int xx = 0; xx < br.width(); ++xx)
            if ((xx + yy) % 2 == 0 && std::hypot(xx - cx, yy - cy) <= rb) br.dot(xx, yy, Rgb{60, 120, 200});
    br.blit(a.b, a.tier, a.ox + x, a.oy + y);
}

// ------------------------------------------------------------------------------------------------- chrome

void status_bar(Buffer& b, const Snapshot& s, const View& v, const Theme& t) {
    const int w = b.width();
    const uint8_t rev = v.tier == Tier::T0 ? REVERSE : 0;
    for (int x = 0; x < w; ++x) b.put(x, 0, U' ', t.fg, t.sel, rev);
    int x = b.text(1, 0, "KSPKontroller", t.title, t.sel, BOLD | rev);
    x = b.text(x, 0, " ▸ ", t.dim, t.sel, rev);
    if (s.state == State::Flight) {
        x = b.text(x, 0, clip(s.vessel, w < STD_W ? 18 : 28), t.fg, t.sel, BOLD | rev);
        b.text(x, 0, clip(" · " + upper(fmt::situation(s.situation)) + " " + upper(fmt::body(s.body)), w < STD_W ? 24 : 34),
               t.dim, t.sel, rev);
    } else {
        b.text(x, 0, "terminal HMI", t.fg, t.sel, rev);
    }
    const LinkStatus st = link_status(s, v.now);
    const Rgb sc = level_colour(t, link_status_level(st), t.good);
    int r = w - 1;
    r = b.text_right(r, 0, upper(tier_name(v.tier)), t.dim, t.sel, rev) - 2;
    if (s.state == State::Flight && w >= 100) r = b.text_right(r, 0, fmt::clock(s.ut, v.day_hours), t.fg, t.sel, rev) - 2;
    {  // the command gate (docs/tui.rst "Commands"): CMD OFF / CMD ON, ARMED while STAGE / ABORT are armed
        const Ui& ui = v.ui ? *v.ui : default_ui();
        const bool off = !gate_refusal(&s, ui.shortcuts, v.now).empty();
        if (ui.guard.armed(v.now))
            r = b.text_right(r, 0, fmt::str("ARMED %.0fs", std::ceil(ui.guard.left(v.now))), t.bad, t.sel, BOLD | rev) - 2;
        r = b.text_right(r, 0, off ? "CMD OFF" : "CMD ON", off ? t.dim : t.good, t.sel, (off ? 0 : BOLD) | rev) - 2;
    }
    r = b.text_right(r, 0, link_status_text(st, s, v.now), sc, t.sel, BOLD | rev) - 1;
    r = b.text_right(r, 0, "●", sc, t.sel, rev) - 1;
    if (!s.source_label.empty()) b.text_right(r - 1, 0, s.source_label, t.warn, t.sel, BOLD | rev);
}

void fkey_bar(Buffer& b, const View& v, const Theme& t) {
    const int y = b.height() - 1;
    const bool compact = b.width() < STD_W;
    const auto spans = fkey_spans(b.width());
    b.fill(0, y, b.width(), 1, t.bg);
    for (int i = 0; i < int(spans.size()); ++i) {
        const bool active = i + 1 == v.scene;
        const std::string key = compact ? std::to_string((i + 1) % 10) : "F" + std::to_string(i + 1);
        int x = b.text(spans[size_t(i)].first, y, key, t.fg, t.bg, BOLD);
        const std::string label = pad(compact ? FKEY_SHORT[i] : FKEY_LONG[i], 6);
        if (v.tier == Tier::T0)
            b.text(x, y, label, t.fg, t.bg, active ? REVERSE | BOLD | UNDERLINE : REVERSE);
        else
            b.text(x, y, label, t.bg, active ? t.acc : t.dim, active ? BOLD : 0);
    }
}

void caution_row(Area& a, int x, int y, int w, const Snapshot& s, const View& v, bool tall = false) {
    const CautionLine c = master_caution(s, v.now);
    if (c.legend.empty()) {
        a.text(x + 1, y + (tall ? 1 : 0), "MASTER CAUTION · clear", a.t.dim);
        return;
    }
    const Rgb col = c.red ? a.t.bad : a.t.warn;
    const Rgb bg = v.caution_on ? col : a.t.bg, fg = v.caution_on ? a.t.bg : col;
    const int h = tall ? 3 : 1;
    a.fill(x, y, w, h, bg);
    const uint8_t attr = BOLD | (a.tier == Tier::T0 && v.caution_on ? REVERSE : 0);
    if (a.tier == Tier::T0)
        for (int yy = 0; yy < h; ++yy)
            for (int xx = 0; xx < w; ++xx) a.put(x + xx, y + yy, U' ', fg, bg, v.caution_on ? REVERSE : 0);
    const std::string text = "◆ MASTER CAUTION ◆  " + c.legend + (w >= 70 ? "  ·  " + c.hint : "");
    a.text(x + 2, y + (tall ? 1 : 0), clip(text, w - 3), fg, bg, attr);
}

/// SAS, RCS, switches and throttle as the game reports them (COCKPIT, F5, changes them).
void systems_row(Area& a, int x, int y, int w, const Snapshot& s, bool compact) {
    const Theme& t = a.t;
    if (!s.nav) return;
    const Navigation& n = *s.nav;
    int cx = a.text(x, y, "SAS", t.dim) + 1;
    static const std::pair<const char*, const char*> modes[] = {
        {"stability_assist", "STAB"}, {"prograde", "PRO"}, {"retrograde", "RETRO"}, {"normal", "NORM"},
        {"anti_normal", "ANRM"},      {"radial", "RAD"},   {"anti_radial", "ARAD"}, {"target", "TGT"},
        {"anti_target", "ATGT"},      {"maneuver", "MNV"}};
    if (compact) {
        std::string mode = "?";
        for (const auto& m : modes)
            if (n.sas_mode == m.first) mode = m.second;
        cx = a.text(cx, y, n.sas ? "(•)" + mode : "( )OFF", n.sas ? t.acc : t.fg) + 1;
    } else {
        cx = a.text(cx, y, n.sas ? "[x]" : "[ ]", n.sas ? t.acc : t.fg) + 1;
        for (int i = 0; i < 6; ++i) {
            const bool on = n.sas && n.sas_mode == modes[i].first;
            cx = a.text(cx, y, std::string(on ? "(•)" : "( )") + modes[i].second, on ? t.acc : t.fg) + 1;
        }
        for (int i = 6; i < 10; ++i)
            if (n.sas && n.sas_mode == modes[i].first) cx = a.text(cx, y, std::string("(•)") + modes[i].second, t.acc) + 1;
        cx += 1;
    }
    auto flag = [&](const char* label, std::optional<bool> on, std::optional<bool> fitted) {
        const bool absent = fitted && !*fitted;
        const std::string mark = absent ? "[-]" : !on ? "[?]" : *on ? "[x]" : "[ ]";
        cx = a.text(cx, y, mark + label, on && *on && !absent ? t.acc : absent ? t.dim : t.fg) + (compact ? 1 : 2);
    };
    flag("RCS", n.rcs, true);
    if (s.cockpit) {
        flag("GEAR", s.cockpit->at(CockpitSwitch::Gear).on, s.cockpit->at(CockpitSwitch::Gear).fitted);
        flag("LIGHTS", s.cockpit->at(CockpitSwitch::Lights).on, s.cockpit->at(CockpitSwitch::Lights).fitted);
        if (!compact) {
            flag("BRAKES", s.cockpit->at(CockpitSwitch::Brakes).on, s.cockpit->at(CockpitSwitch::Brakes).fitted);
            flag("PANELS", s.cockpit->at(CockpitSwitch::SolarPanels).on, s.cockpit->at(CockpitSwitch::SolarPanels).fitted);
        }
    }
    const int bw = compact ? std::max(4, x + w - cx - 9) : 16;
    const int bx = x + w - bw - 5;
    if (bx > cx) {
        a.text(bx - 4, y, "THR", t.dim);
        a.hbar(bx, y, bw, n.throttle, t.acc);
        a.text_right(x + w, y, fmt::str("%3.0f%%", n.throttle * 100), t.fg);
    }
}

}  // namespace

std::string resource_label(const std::string& name, bool brief) {
    static const char* const brief_names[] = {"EC", "LF", "OX", "MP", "SF", "XE"};
    for (size_t i = 0; i < RESOURCE_NAMES.size(); ++i)
        if (name == RESOURCE_NAMES[i]) return brief ? brief_names[i] : RESOURCE_LABELS[i];
    return brief ? clip(upper(name), 2) : upper(name);
}

void resources(Area& a, int x, int y, int w, int rows, const Snapshot& s, bool brief) {
    const Theme& t = a.t;
    if (!s.systems || s.systems->resources.empty()) {
        a.text(x, y, "no resource data", t.dim);
        return;
    }
    const int label = brief ? 3 : 15;
    const int bw = w - label - 5;  // label, bar, a space and the percent; LOW / CRIT sit in the bar's empty end
    int row = 0;
    for (const Resource& r : s.systems->resources) {
        if (row >= rows) break;
        const auto f = r.fraction();
        const Rgb c = level_colour(t, resource_level(f), t.good);
        a.text(x, y + row, clip(resource_label(r.name, brief), label - 1), t.fg);
        a.hbar(x + label, y + row, bw, f.value_or(0), c);
        a.text(x + label + bw + 1, y + row, f ? fmt::str("%3.0f%%", *f * 100) : " --", c);
        const char* tag = resource_tag(f);
        const int tw = int(std::strlen(tag));
        if (tw && f.value_or(0) * bw <= bw - tw - 1) a.text(x + label + bw - tw, y + row, tag, c, std::nullopt, BOLD);
        ++row;
    }
}

double total_dv(const Systems& sys) {
    double dv = 0;
    for (const Stage& st : sys.stages) dv += st.delta_v.value_or(0);
    return dv;
}

const Stage* current_stage(const Systems& sys) {
    for (const Stage& st : sys.stages)
        if (sys.current_stage && st.number == *sys.current_stage) return &st;
    return sys.stages.empty() ? nullptr : &sys.stages.front();
}

void staging(Area& a, int x, int y, int w, int rows, const Snapshot& s) {
    const Theme& t = a.t;
    if (!s.systems || s.systems->stages.empty()) {
        a.text(x, y, "no staging data", t.dim);
        return;
    }
    const Systems& sys = *s.systems;
    int row = 0;
    for (const Stage& st : sys.stages) {
        if (row >= rows) break;
        const bool cur = sys.current_stage && st.number == *sys.current_stage;
        if (cur) a.select(x - 1, y + row, w + 2);
        a.text(x, y + row, fmt::str("%s S%d", cur ? "▶" : " ", st.number), cur ? t.acc : t.dim, std::nullopt, cur ? BOLD : 0);
        if (st.parts) a.text(x + 7, y + row, fmt::str("%d parts", *st.parts), t.fg);
        if (st.delta_v) a.text_right(x + w, y + row, "ΔV " + grouped(*st.delta_v, 0), t.fg, std::nullopt, cur ? BOLD : 0);
        ++row;
    }
    const Stage* c = current_stage(sys);
    std::string total = "TOTAL ΔV " + grouped(total_dv(sys), 0) + " m/s";
    if (c && c->twr) total += fmt::str("   TWR %.2f", *c->twr);
    a.text(x, y + rows, clip(total, w), t.dim);
}

namespace {

void events(Area& a, int x, int y, int w, int rows, int step, const Snapshot& s) {
    const Theme& t = a.t;
    const auto list = flight_events(s);
    if (list.empty()) {
        a.text(x, y, "no upcoming events", t.dim);
        return;
    }
    for (int i = 0; i < rows && i < int(list.size()); ++i) {
        const FlightEvent& e = list[size_t(i)];
        const Rgb c = e.warning ? t.warn : e.planned ? t.acc : t.fg;
        a.text_right(x + 10, y + i * step, fmt::countdown(e.seconds), t.dim);
        a.text(x + 11, y + i * step, clip(e.label + (e.detail.empty() ? "" : "  " + e.detail), w - 11), c);
    }
}

void tile(Area& a, int x, int y, int w, const std::string& label, const std::string& formatted, Rgb colour) {
    const auto [value, unit] = split_unit(formatted);
    a.text(x, y, label, a.t.dim);
    a.text_right(x + w - int(unit.size()) - 1, y + 1, value, colour, std::nullopt, BOLD);
    a.text(x + w - int(unit.size()), y + 1, unit, a.t.dim);
}

std::string speed_label(const Snapshot& s) {
    const std::string mode = s.nav ? s.nav->speed_mode : "orbit";
    return mode == "surface" ? "SRF SPEED" : mode == "target" ? "TGT SPEED" : "ORB SPEED";
}

double shown_speed(const Snapshot& s) {
    if (s.nav && s.nav->speed) return *s.nav->speed;
    return s.orbital_speed;
}

// ------------------------------------------------------------------------------------------------- INSTRUMENTS

void instruments_standard(Area& a, const Snapshot& s, const View& v) {
    const Theme& t = a.t;
    a.box(1, 2, 30, 17, "NAVBALL");
    navball(a, 3, 3, 26, s);
    if (s.nav) {
        a.text(3, 16, clip(speed_label(s) + "  " + fmt::speed(shown_speed(s)), 26), t.fg);
        a.text(3, 17, clip(fmt::str("HDG %03.0f° PIT %+.0f° RLL %+.0f°", s.nav->heading, s.nav->pitch, s.nav->roll), 26), t.fg);
    }
    a.box(32, 2, 46, 7, "ALTITUDE (SEA LEVEL)");
    const auto [alt, unit] = hero_distance(s.altitude, 40, 2);
    a.big(34, 3, alt, t.hero, 2);
    a.text(75, 7, unit, t.dim);
    a.text(75, 3, s.vertical_speed >= 0 ? "▲" : "▼", s.vertical_speed >= 0 ? t.good : t.warn);

    a.box(32, 9, 46, 10, "FLIGHT");
    tile(a, 34, 10, 20, speed_label(s), fmt::speed(shown_speed(s)), t.hero);
    tile(a, 56, 10, 20, "VERT SPEED", (s.vertical_speed > 0 ? "+" : "") + fmt::speed(s.vertical_speed),
         s.vertical_speed >= 0 ? t.good : t.warn);
    tile(a, 34, 13, 20, "APOAPSIS", fmt::distance(s.apoapsis), t.hero);
    tile(a, 56, 13, 20, "PERIAPSIS", fmt::distance(s.periapsis), level_colour(t, periapsis_level(s), t.hero));
    tile(a, 34, 16, 20, "TIME TO AP", fmt::countdown(s.time_to_apoapsis), t.hero);
    tile(a, 56, 16, 20, "G-FORCE", s.nav ? fmt::str("%.2f g", s.nav->g_force) : "-- g", t.hero);

    a.box(79, 2, 40, 9, "RESOURCES");
    resources(a, 81, 3, 36, 5, s, false);
    if (v.ec_history.size() >= 4) {
        std::vector<double> tail(v.ec_history.end() - std::min<ptrdiff_t>(16, ptrdiff_t(v.ec_history.size())),
                                 v.ec_history.end());
        const double rate = (tail.back() - tail.front()) / double(tail.size() - 1);
        a.text(81, 9, "EC trend", t.dim);
        spark(a.b, a.tier, a.ox + 90, a.oy + 9, tail, rate < 0 ? t.warn : t.good);
        a.text(107, 9, fmt::str("%+.1f/s", rate), rate < 0 ? t.warn : t.good);
    }

    a.box(79, 11, 40, 8, "STAGING");
    staging(a, 81, 12, 36, 4, s);
    if (s.cockpit && s.cockpit->next_known && !s.cockpit->next_stage.empty())
        a.text(81, 16, clip("next: " + s.cockpit->next_stage.front().first, 36), t.dim);

    a.box(1, 19, 46, 13, "ORBIT");
    orbit_plot(a, 2, 20, 44, 11, s);
    a.box(48, 19, 71, 13, "NEXT EVENTS");
    events(a, 50, 20, 67, 4, 2, s);
    if (s.nav && s.nav->node_dv && s.nav->node_remaining && *s.nav->node_dv > 0) {
        const double frac = *s.nav->node_remaining / *s.nav->node_dv;
        a.text(50, 29, "Node ΔV left", t.dim);
        a.hbar(63, 29, 30, frac, t.acc);
        a.text(95, 29, clip(fmt::str("%.0f m/s", *s.nav->node_remaining) +
                                 (s.nav->burn_seconds ? "  burn " + fmt::mmss(*s.nav->burn_seconds) : ""), 22), t.dim);
    }
    caution_row(a, 1, 33, 118, s, v);
    systems_row(a, 1, 35, 118, s, false);
    a.text(1, 37, "F5 COCKPIT changes SAS, systems, throttle and warp   : command line   :help lists commands", t.dim);
}

void instruments_compact(Area& a, const Snapshot& s, const View& v) {
    const Theme& t = a.t;
    a.box(0, 1, 24, 12, "NAVBALL", BoxStyle::Light);
    navball(a, 2, 2, 20, s);
    a.box(24, 1, 56, 12, "FLIGHT", BoxStyle::Light);
    const auto [alt, unit] = hero_distance(s.altitude, 24, 1);
    const int end = a.big(26, 2, alt, t.hero, 1);
    a.text(end + 1, 4, unit + " ALT", t.dim);
    const std::pair<const char*, std::pair<std::string, Rgb>> side[] = {
        {"VSPD", {(s.vertical_speed > 0 ? "+" : "") + fmt::speed(s.vertical_speed), s.vertical_speed >= 0 ? t.good : t.warn}},
        {"SPD", {fmt::speed(shown_speed(s)), t.fg}},
        {"G", {s.nav ? fmt::str("%.2f g", s.nav->g_force) : "--", t.fg}}};
    for (int i = 0; i < 3; ++i) {
        a.text(57, 2 + i, side[i].first, t.dim);
        a.text_right(79, 2 + i, side[i].second.first, side[i].second.second, std::nullopt, BOLD);
    }
    const std::pair<const char*, std::pair<std::string, Rgb>> vals[] = {
        {"APOAPSIS", {fmt::distance(s.apoapsis), t.fg}},
        {"PERIAPSIS", {fmt::distance(s.periapsis), level_colour(t, periapsis_level(s), t.fg)}},
        {"TIME TO AP", {fmt::countdown(s.time_to_apoapsis), t.fg}},
        {"INCL", {fmt::degrees(s.inclination), t.fg}}};
    for (int i = 0; i < 4; ++i) {
        const int y = 6 + i / 2 * 2, x = 26 + (i % 2) * 27;
        a.text(x, y, vals[i].first, t.dim);
        a.text_right(x + 25, y + 1, vals[i].second.first, vals[i].second.second, std::nullopt, BOLD);
    }
    if (s.nav && s.nav->node_time && s.nav->node_dv)
        a.text(26, 10, clip("NODE " + fmt::countdown(*s.nav->node_time) + "  ΔV " + fmt::str("%.0f m/s", *s.nav->node_dv) +
                                (s.nav->burn_seconds ? "  burn " + fmt::mmss(*s.nav->burn_seconds) : ""), 52), t.acc);
    else if (s.nav)
        a.text(26, 10, fmt::str("HDG %03.0f°  PIT %+.0f°  RLL %+.0f°", s.nav->heading, s.nav->pitch, s.nav->roll), t.dim);
    a.box(0, 13, 40, 7, "RESOURCES", BoxStyle::Light);
    resources(a, 2, 14, 36, 5, s, true);
    a.box(40, 13, 40, 7, "STAGING", BoxStyle::Light);
    staging(a, 42, 14, 36, 4, s);
    caution_row(a, 0, 20, 80, s, v);
    systems_row(a, 1, 21, 78, s, true);
    a.text(1, 22, "F1-F9 scenes  F10 quits  : commands  Ctrl+T theme", t.dim);
}

/// INSTRUMENTS for the VT100 at 80x24, built for it: a double-height altitude line, the ASCII attitude, reverse-video
/// bars (the proposal's capture 12).
void instruments_vt100(Area& a, const Snapshot& s, const View& v) {
    const Theme& t = a.t;
    const auto [alt, unit] = hero_distance(s.altitude, 1000, 1);
    const std::string hero = " ALT " + alt + " " + unit + "    AP " + fmt::distance(s.apoapsis);
    for (int r = 1; r <= 2; ++r) {
        a.b.set_line_mode(a.oy + r, r == 1 ? LineMode::DoubleTop : LineMode::DoubleBottom);
        a.text(0, r, clip(hero, 40), t.fg, std::nullopt, BOLD);
    }
    a.box(0, 3, 26, 12, "ATTITUDE");
    if (s.nav) ascii_attitude(a, 2, 4, 22, 10, s.nav->pitch, s.nav->roll);
    a.box(26, 3, 54, 12, "FLIGHT");
    const std::pair<const char*, std::string> rows[] = {
        {"VERT SPEED", (s.vertical_speed > 0 ? "+" : "") + fmt::speed(s.vertical_speed)},
        {"SPEED", fmt::speed(shown_speed(s))},
        {"PERIAPSIS", fmt::distance(s.periapsis)},
        {"TIME TO AP", fmt::countdown(s.time_to_apoapsis)},
        {"INCLINATION", fmt::str("%.2f deg", s.inclination)},
        {"G-FORCE", s.nav ? fmt::str("%.2f g", s.nav->g_force) : "--"}};
    for (int i = 0; i < 6; ++i) {
        a.text(28, 4 + i, i == 1 ? speed_label(s) : rows[i].first, t.fg);
        a.text_right(53, 4 + i, rows[i].second, t.fg, std::nullopt, BOLD);
    }
    if (s.nav && s.nav->node_time && s.nav->node_dv) {
        a.text(55, 4, "NODE  " + fmt::countdown(*s.nav->node_time), t.fg, std::nullopt, BOLD);
        a.text(55, 5, fmt::str("dV    %.0f m/s", *s.nav->node_dv), t.fg);
        if (s.nav->burn_seconds) a.text(55, 6, "BURN  " + fmt::mmss(*s.nav->burn_seconds), t.fg);
    }
    if (s.systems) {
        if (const Stage* st = current_stage(*s.systems)) {
            a.text(55, 8, fmt::str("STAGE %d", st->number), t.fg, std::nullopt, BOLD);
            std::string line = "dV " + grouped(st->delta_v.value_or(0), 0);
            if (st->twr) line += fmt::str("  TWR %.2f", *st->twr);
            a.text(55, 9, clip(line, 24), t.fg);
        }
    }
    resources(a, 28, 11, 50, 3, s, true);
    a.box(0, 15, 80, 5, "SYSTEMS");
    systems_row(a, 2, 16, 76, s, true);
    if (s.nav) a.text(2, 17, fmt::str("HDG %03.0f  PIT %+.0f  RLL %+.0f", s.nav->heading, s.nav->pitch, s.nav->roll), t.fg);
    a.text(2, 18, "ESC 5 COCKPIT, : command line", t.fg);
    caution_row(a, 0, 20, 80, s, v);
    a.text(0, 21, " PF1-PF4 / ESC 1..9 scenes   ESC 0 or ^C quit", t.fg);
}

// ------------------------------------------------------------------------------------------------- GLANCE

void glance_standard(Area& a, const Snapshot& s, const View& v) {
    const Theme& t = a.t;
    a.text(4, 3, "ALTITUDE", t.dim, std::nullopt, BOLD);
    auto [alt, au] = hero_distance(s.altitude, 66, 2);
    int x = a.big(4, 5, alt, t.hero, 2);
    a.text(x + 2, 9, au, t.dim);
    a.text(x + 2, 7, (s.vertical_speed >= 0 ? "▲ +" : "▼ ") + fmt::speed(s.vertical_speed),
           s.vertical_speed >= 0 ? t.good : t.warn);
    a.text(4, 12, "APOAPSIS", t.dim, std::nullopt, BOLD);
    auto [ap, apu] = hero_distance(s.apoapsis, 60, 2);
    x = a.big(4, 14, ap, t.hero, 2);
    a.text(x + 2, 18, apu + "   in " + fmt::countdown(s.time_to_apoapsis), t.dim);
    a.text(4, 21, speed_label(s) == "ORB SPEED" ? "ORBITAL SPEED" : speed_label(s), t.dim, std::nullopt, BOLD);
    auto [spd, su] = hero_speed(shown_speed(s), 66, 2);
    x = a.big(4, 23, spd, t.hero, 2);
    a.text(x + 2, 27, su, t.dim);

    a.box(80, 3, 38, 26, "", BoxStyle::Light);
    a.text(82, 4, "PERIAPSIS", t.dim);
    auto [pe, peu] = hero_distance(s.periapsis, 26, 1);
    x = a.big(82, 5, pe, level_colour(t, periapsis_level(s), t.fg), 1);
    a.text(x + 1, 7, peu, t.dim);
    const bool node = s.nav && s.nav->node_time;
    a.text(82, 9, node ? "TIME TO NODE" : "TIME TO PE", t.dim);
    a.big(82, 10, fmt::mmss(node ? *s.nav->node_time : s.time_to_periapsis), t.acc, 1);
    a.text(82, 14, "ΔV LEFT", t.dim);
    if (s.systems) {
        x = a.big(82, 15, grouped(total_dv(*s.systems), 0), t.fg, 1);
        a.text(x + 1, 17, "m/s", t.dim);
    } else {
        a.text(82, 16, "--", t.fg);
    }
    auto bar = [&](int y, const char* label, const char* name) {
        a.text(82, y, label, t.dim);
        const auto f = resource_fraction(s, name);
        a.hbar(89, y, 27, f.value_or(0), level_colour(t, resource_level(f), t.good));
    };
    bar(20, "FUEL", "LiquidFuel");
    bar(22, "EC", "ElectricCharge");
    bar(24, "MONO", "MonoPropellant");
    a.text(82, 26, "THR", t.dim);
    a.hbar(89, 26, 27, s.nav ? s.nav->throttle : 0, t.acc);
    caution_row(a, 4, 31, 112, s, v, true);
    const auto list = flight_events(s);
    for (int i = 0; i < 2 && i < int(list.size()); ++i) {
        const FlightEvent& e = list[size_t(i)];
        a.text(4, 35 + i, i ? "    " : "NEXT", t.dim, std::nullopt, BOLD);
        a.text_right(20, 35 + i, fmt::countdown(e.seconds), t.dim);
        a.text(22, 35 + i, clip(e.label + "  " + e.detail, 94), e.warning ? t.warn : e.planned ? t.acc : t.fg);
    }
}

void glance_compact(Area& a, const Snapshot& s, const View& v) {
    const Theme& t = a.t;
    if (a.tier == Tier::T0) {  // double-height lines carry the hero values on the VT100
        const auto [alt, au] = hero_distance(s.altitude, 1000, 1);
        const auto [spd, su] = hero_speed(shown_speed(s), 1000, 1);
        const std::string heroes[] = {" ALT " + alt + " " + au, " AP  " + fmt::distance(s.apoapsis), " SPD " + spd + " " + su};
        for (int i = 0; i < 3; ++i)
            for (int r = 0; r < 2; ++r) {
                a.b.set_line_mode(a.oy + 2 + i * 2 + r, r ? LineMode::DoubleBottom : LineMode::DoubleTop);
                a.text(0, 2 + i * 2 + r, clip(heroes[i], 40), t.fg, std::nullopt, BOLD);
            }
    } else {
        a.text(2, 2, "ALTITUDE", t.dim, std::nullopt, BOLD);
        auto [alt, au] = hero_distance(s.altitude, 34, 1);
        int x = a.big(2, 3, alt, t.hero, 1);
        a.text(x + 1, 5, au, t.dim);
        a.text(2, 7, "APOAPSIS", t.dim, std::nullopt, BOLD);
        auto [ap, apu] = hero_distance(s.apoapsis, 34, 1);
        x = a.big(2, 8, ap, t.hero, 1);
        a.text(x + 1, 10, apu, t.dim);
        a.text(2, 12, speed_label(s), t.dim, std::nullopt, BOLD);
        auto [spd, su] = hero_speed(shown_speed(s), 34, 1);
        x = a.big(2, 13, spd, t.hero, 1);
        a.text(x + 1, 15, su, t.dim);
    }
    const int rx = 46, ry = a.tier == Tier::T0 ? 9 : 2;
    const std::pair<const char*, std::pair<std::string, Rgb>> vals[] = {
        {"VERT SPEED", {(s.vertical_speed > 0 ? "+" : "") + fmt::speed(s.vertical_speed), s.vertical_speed >= 0 ? t.good : t.warn}},
        {"PERIAPSIS", {fmt::distance(s.periapsis), level_colour(t, periapsis_level(s), t.fg)}},
        {"TIME TO AP", {fmt::countdown(s.time_to_apoapsis), t.fg}},
        {"TIME TO NODE", {s.nav && s.nav->node_time ? fmt::countdown(*s.nav->node_time) : "--", t.acc}},
        {"ΔV LEFT", {s.systems ? grouped(total_dv(*s.systems), 0) + " m/s" : "--", t.fg}}};
    for (int i = 0; i < 5; ++i) {
        a.text(rx, ry + i, vals[i].first, t.dim);
        a.text_right(78, ry + i, vals[i].second.first, vals[i].second.second, std::nullopt, BOLD);
    }
    const int by = ry + 6;
    const std::pair<const char*, const char*> bars[] = {{"FUEL", "LiquidFuel"}, {"EC", "ElectricCharge"}, {"MONO", "MonoPropellant"}};
    for (int i = 0; i < 3; ++i) {
        const auto f = resource_fraction(s, bars[i].second);
        a.text(rx, by + i, bars[i].first, t.dim);
        a.hbar(rx + 6, by + i, 21, f.value_or(0), level_colour(t, resource_level(f), t.good));
        a.text_right(78, by + i, f ? fmt::str("%.0f%%", *f * 100) : "--", t.fg);
    }
    a.text(rx, by + 3, "THR", t.dim);
    a.hbar(rx + 6, by + 3, 21, s.nav ? s.nav->throttle : 0, t.acc);
    a.text_right(78, by + 3, s.nav ? fmt::str("%.0f%%", s.nav->throttle * 100) : "--", t.fg);
    caution_row(a, 0, 19, 80, s, v);
    const auto list = flight_events(s);
    for (int i = 0; i < 2 && i < int(list.size()); ++i) {
        const FlightEvent& e = list[size_t(i)];
        a.text(1, 20 + i, i ? "    " : "NEXT", t.dim, std::nullopt, BOLD);
        a.text_right(16, 20 + i, fmt::countdown(e.seconds), t.dim);
        a.text(18, 20 + i, clip(e.label + "  " + e.detail, 61), e.warning ? t.warn : e.planned ? t.acc : t.fg);
    }
}

// ------------------------------------------------------------------------------------------------- other screens

void waiting(Area& a, int W, int H, const Snapshot& s, const View& v) {
    const Theme& t = a.t;
    std::string title;
    Rgb col;
    if (s.state == State::NoVessel) title = "NOT IN FLIGHT", col = t.acc;
    else if (s.link_lost) title = "LINK LOST", col = t.bad;
    else title = "LINK SEARCH", col = t.warn;
    const int bw = std::min(W - 4, 76), bh = 13, x = (W - bw) / 2, y = std::max(2, (H - bh) / 2);
    a.box(x, y, bw, bh, "", BoxStyle::Heavy);
    static const char32_t spin_braille[] = U"⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏";
    static const char spin_ascii[] = "|/-\\";
    if (s.state != State::NoVessel) {
        const char32_t ch = a.tier >= Tier::T2 ? spin_braille[v.spinner % 10] : char32_t(spin_ascii[v.spinner % 4]);
        a.put(x + 3, y + 2, ch, col);
    }
    a.text(x + 5, y + 2, title, col, std::nullopt, BOLD);
    if (!s.source_label.empty()) a.text_right(x + bw - 3, y + 2, s.source_label, t.warn, std::nullopt, BOLD);
    auto shown = [&](const std::string& text) { return shown_address(text, v.hidden, v.hide_addresses || addresses_hidden()); };
    int row = y + 4;
    auto line = [&](const char* label, const std::string& value, Rgb c) {
        if (value.empty()) return;
        a.text(x + 3, row, label, t.dim);
        a.text(x + 16, row, clip(value, bw - 19), c);
        ++row;
    };
    line("Game", shown(s.server), t.fg);
    line("Status", shown(s.detail), t.fg);
    if (s.state == State::NoVessel) line("Scene", s.scene.empty() ? "(no context)" : s.scene, t.fg);
    line("Source", s.source_label.empty() ? "GAME" : s.source_label, t.fg);
    line("Network", shown(v.display_line), t.dim);
    row = y + bh - 3;
    if (s.state == State::NoVessel)
        a.text(x + 3, row, clip("ksptui shows flight scenes, the VAB / SPH report and the Tracking Station.", bw - 6), t.dim);
    else {
        // The game is usually on another computer (the Mac / Pi against the gaming PC): say how to reach it. A local
        // address means discovery found nothing yet; a refused remote address is mostly kRPC listening on localhost.
        const bool local = s.server.find("localhost") != std::string::npos || s.server.find("127.0.0.1") != std::string::npos;
        if (!s.link_lost)
            a.text(x + 3, row - 1,
                   clip(local ? "Game on another PC? ./ci tui --address HOST, or KSPSerialIO finds it."
                              : "Refused? kRPC must listen on Any (server window), not on localhost.",
                        bw - 6),
                   t.dim);
        a.text(x + 3, row, clip("Waiting for kRPC: start KSP with the kRPC server, or ./ci tui --demo.", bw - 6), t.dim);
    }
    a.text(x + 3, row + 1, clip("Terminal HMI   F10 quits   Ctrl+T theme", bw - 6), t.dim);
}

void too_small(Buffer& b, const Theme& t) {
    const std::string lines[] = {"Terminal too small", fmt::str("%dx%d: ksptui needs at least %dx%d", b.width(), b.height(), MIN_W, MIN_H),
                                 "Enlarge the window, or press F10 / Ctrl+C to quit."};
    for (int i = 0; i < 3; ++i) {
        const std::string l = clip(lines[i], b.width());
        b.text(std::max(0, (b.width() - text_width(l)) / 2), b.height() / 2 - 1 + i, l, i ? t.dim : t.warn, std::nullopt,
               i ? 0 : BOLD);
    }
}
/// The ':' command line (open), else the newest result for a few seconds, on the row above the F-key bar.
void command_line(Buffer& b, const Ui& ui, const View& v, const Theme& t) {
    const int y = b.height() - 2;
    if (ui.cmd.is_open()) {
        b.fill(0, y, b.width(), 1, t.bg);
        int x = b.text(1, y, ": ", t.acc, std::nullopt, BOLD);
        const std::u32string u = utf8_decode(ui.cmd.text());
        for (size_t i = 0; i <= u.size() && x < b.width() - 1; ++i, ++x) {
            const bool cur = int(i) == ui.cmd.cursor();
            const char32_t ch = i < u.size() ? u[i] : U' ';
            if (cur) b.put(x, y, ch, t.bg, t.acc, v.tier == Tier::T0 ? REVERSE : 0);
            else b.put(x, y, ch, t.fg);
        }
        if (x + 4 < b.width())
            b.text(x + 2, y, clip("Tab completes · ↑ history · Enter runs · Esc closes · :help", b.width() - x - 3), t.dim);
        return;
    }
    if (ui.status.text.empty() || v.now >= ui.status_until) return;
    const Rgb c = ui.status.level == Message::Ok ? t.good : ui.status.level == Message::Warn ? t.warn
                  : ui.status.level == Message::Error ? t.bad : t.fg;
    b.fill(0, y, b.width(), 1, t.bg);
    b.text(1, y, clip(ui.status.text, b.width() - 2), c, std::nullopt, BOLD);
}
}  // namespace

// ------------------------------------------------------------------------------------------------- public

const char* scene_name(int scene) { return valid_scene(scene) ? SCENE_NAMES[scene - 1] : "?"; }

std::optional<int> parse_scene(const std::string& text) {
    if (text.size() == 1 && text[0] >= '1' && text[0] <= '9') return text[0] - '0';
    if (text == "11") return int(VESSEL);
    const std::string u = upper(text);
    if (u == "INSTR") return int(INSTRUMENTS);
    if (u == "DOCK") return int(DOCKING);
    for (int i = 1; i <= VESSEL; ++i)
        if (valid_scene(i) && u == SCENE_NAMES[i - 1]) return i;
    return std::nullopt;
}

std::string grouped(double v, int decimals) {
    if (!std::isfinite(v)) return "--";
    std::string s = fmt::str("%.*f", decimals, std::fabs(v));
    const size_t dot = s.find('.');
    std::string ip = s.substr(0, dot), fp = dot == std::string::npos ? "" : s.substr(dot);
    std::string out;
    for (size_t i = 0; i < ip.size(); ++i) {
        if (i && (ip.size() - i) % 3 == 0) out += ',';
        out += ip[i];
    }
    const bool zero = s.find_first_of("123456789") == std::string::npos;
    return (v < 0 && !zero ? "-" : "") + out + fp;
}

std::vector<std::pair<int, int>> fkey_spans(int w) {
    std::vector<std::pair<int, int>> spans;
    const bool compact = w < STD_W;
    int x = 0;
    for (int i = 0; i < (compact ? 10 : 11); ++i) {
        const int key = compact ? 1 : (i < 9 ? 2 : 3);
        spans.push_back({x, x + key + 6});
        x += key + 6 + 1;
    }
    return spans;
}

int fkey_at(int w, int x) {
    const auto spans = fkey_spans(w);
    for (size_t i = 0; i < spans.size(); ++i)
        if (x >= spans[i].first && x < spans[i].second) return int(i) + 1;
    return 0;
}

CautionLine master_caution(const Snapshot& s, double now) {
    const CautionFlags f = caution_flags(s, now, caution_fuel(s, false));
    const Caution c = top_caution(f);
    CautionLine out;
    if (c == Caution::None) return out;
    out.legend = caution_text(caution_legend(c, f.link_lost), other_cautions(f));
    out.red = caution_red(c, f.link_lost);
    switch (c) {
        case Caution::NoLink: out.hint = f.link_lost ? "the game link dropped" : "no game link yet"; break;
        case Caution::NoData: out.hint = "telemetry older than 3 s"; break;
        case Caution::PeSurf: out.hint = "periapsis below the surface"; break;
        case Caution::PeAtmo: out.hint = "periapsis inside the atmosphere"; break;
        case Caution::LowPower: out.hint = "electric charge low"; break;
        case Caution::LowFuel: out.hint = "liquid fuel low"; break;
        case Caution::Escape: out.hint = "escape trajectory"; break;
        case Caution::None: break;
    }
    return out;
}

std::string window_title(const Snapshot* s, const View& v) {
    std::string title = std::string("ksptui - ") + scene_name(v.scene);
    if (s && s->state == State::Flight) title += " - " + s->vessel + " - ALT " + fmt::distance(s->altitude);
    else if (s && s->state == State::NoVessel) title += " - not in flight";
    else title += " - waiting for the game";
    std::string clean;  // no control characters in an OSC string
    for (char c : title) clean += (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) ? ' ' : c;
    return clean;
}

const Ui& default_ui() {
    static const Ui ui;
    return ui;
}

void ascii_picture(Area& a, int x, int y, const Image& img) {
    static const char ramp[] = " .:-=+*#%@";
    for (int r = 0; r + 1 < img.h + 1; r += 2)
        for (int c = 0; c < img.w; ++c) {
            double lum = -1;
            for (int k = 0; k < 2; ++k)
                if (img.has(c, r + k)) lum = std::max(lum, luminance(img.get(c, r + k)));
            if (lum < 0) continue;
            a.put(x + c, y + r / 2, char32_t(ramp[std::min(9, 1 + int(lum / 256 * 9))]), a.t.fg);
        }
}

void picture(Area& a, int x, int y, const Image& img) {
    if (a.tier == Tier::T0) ascii_picture(a, x, y, img);
    else halfblocks(a.b, a.ox + x, a.oy + y, img);
}

Buffer render(const Snapshot* sp, int w, int h, const View& v) {
    const Theme& t = v.theme ? *v.theme : themes().front();
    Buffer b(w, h, t.fg, t.bg);
    static const Snapshot none;
    const Snapshot& s = sp ? *sp : none;
    if (w < MIN_W || h < MIN_H) {
        too_small(b, t);
    } else {
        const bool compact = w < STD_W || h < STD_H;
        const int W = compact ? MIN_W : STD_W, H = compact ? MIN_H : STD_H;
        Area a{b, (w - W) / 2, (h - H) / 2, v.tier, t};
        status_bar(b, s, v, t);
        a.hits = v.hits;
        const Ui& ui = v.ui ? *v.ui : default_ui();
        SceneContext c{a, s, v, ui, W, H};
        if (s.state != State::Flight) {
            if (!facility_scene(c)) waiting(a, W, H, s, v);
        } else if (v.scene == GLANCE) {
            compact ? glance_compact(a, s, v) : glance_standard(a, s, v);
        } else if (v.scene == INSTRUMENTS) {
            if (compact && v.tier == Tier::T0) instruments_vt100(a, s, v);
            else if (compact) instruments_compact(a, s, v);
            else instruments_standard(a, s, v);
        } else if (v.scene == ORBIT) {
            orbit_scene(c);
        } else if (v.scene == MAP) {
            map_scene(c);
        } else if (v.scene == COCKPIT) {
            cockpit_scene(c);
        } else if (v.scene == MECHJEB) {
            mechjeb_scene(c);
        } else if (v.scene == DOCKING) {
            docking_scene(c);
        } else if (v.scene == CONTRACTS) {
            contracts_scene(c);
        } else if (v.scene == VESSEL) {
            vessel_scene(c);
        } else {
            cameras_scene(c);
        }
        command_line(b, ui, v, t);
        fkey_bar(b, v, t);
        if (v.hits) {  // the F-key bar: a click picks that scene (F10 quits, handled by the program)
            const auto spans = fkey_spans(w);
            for (size_t i = 0; i < spans.size(); ++i)
                if (i != 9)
                    v.hits->push_back({spans[i].first, h - 1, spans[i].second - spans[i].first,
                                       "scene " + std::to_string(i + 1)});
        }
    }
    if (t.mono) tint(b, t.bg, t.hero);
    convert(b, v.tier);
    return b;
}

}  // namespace ksphmi::tui
