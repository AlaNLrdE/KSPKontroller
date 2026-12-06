#include "glancescene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "cautions.hpp"
#include "events.hpp"
#include "fmt.hpp"
#include "navball.hpp"
#include "resource_ui.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace {

/// Status colours for the data (on a light painted panel the plate inks), as the ORBIT and DOCKING scenes do.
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

/// The data module inside a frame (Apollo's charcoal module, S-019), under its title.
Rect module_of(const Rect& frame, double u) {
    return Rect::f(frame.x + .8 * u, frame.y + 3.2 * u, frame.w - 1.6 * u, frame.h - 4.0 * u);
}

// Text at `size` text units (the type ramp), shrunk only to fit `room`; numbers are never shortened (P1-C): the
// room only scales them.
void big(Canvas& c, CockpitPainter& p, const std::string& s, float size, Color ink, double x, double y, Anchor a,
         double room) {
    if (s.empty()) return;
    float units = exact_units(size);
    const int w = p.measure(c, s, units);
    if (room > 0 && w > room) units = std::max(1.4f, float(units * room / w));
    p.text(c, s, units, ink, x, y, a);
}

std::string signed_speed(double v) { return std::isfinite(v) ? fmt::str("%+.1f m/s", v) : "--"; }

}  // namespace

namespace {

/// The main screen's portrait canvas (two displays): the caution band, then NEXT EVENT and ALTITUDE / VERTICAL each
/// across the width, then the three apsis modules and THROTTLE / LOWEST RESOURCE / SAS in rows of three; the rows
/// share the height below the two-row ribbon in proportion to their landscape heights.
GlanceSceneLayout glance_portrait(const Canvas& c) {
    const double u = c.u, W = c.w, m = 2.5 * u, gap = 1.6 * u;
    GlanceSceneLayout l;
    l.ribbon = ribbon_layout(c);
    const double top = l.ribbon.ribbon.bottom() + 1.6 * u, bottom = c.h - 2.0 * u, w = W - 2 * m;
    constexpr double CAUTION = 9, EVENT = 29, HEIGHT = 29, APSIS = 19, LAST = 19;
    l.caution = Rect::f(m, top, w, CAUTION * u);  // the band keeps its height: the values take the room
    const double grow = std::max(1.0, (bottom - top - 4 * gap - CAUTION * u) / ((EVENT + HEIGHT + APSIS + LAST) * u));
    double y = l.caution.bottom() + gap;
    l.event = Rect::f(m, y, w, EVENT * grow * u);
    y = l.event.bottom() + gap;
    l.height = Rect::f(m, y, w, HEIGHT * grow * u);
    y = l.height.bottom() + gap;
    const double cw = (w - 2 * gap) / 3, row3_h = APSIS * grow * u;
    for (int i = 0; i < 3; ++i) l.apsis[i] = Rect::f(m + i * (cw + gap), y, cw, row3_h);
    y += row3_h + gap;
    l.throttle = Rect::f(m, y, cw, bottom - y);
    l.resource = Rect::f(m + cw + gap, y, cw, bottom - y);
    l.sas = Rect::f(m + 2 * (cw + gap), y, cw, bottom - y);
    return l;
}

}  // namespace

GlanceSceneLayout glance_scene_layout(const Canvas& c) {
    if (main_portrait(c)) return glance_portrait(c);
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u, gap = 1.6 * u;
    GlanceSceneLayout l;
    l.ribbon = ribbon_layout(c);
    const double w = W - 2 * m;
    l.caution = Rect::f(m, top, w, 9.0 * u);
    const double row2 = l.caution.bottom() + gap, row2_h = 29.0 * u;
    l.event = Rect::f(m, row2, (w - gap) * .52, row2_h);
    l.height = Rect::f(l.event.right() + gap, row2, w - l.event.w - gap, row2_h);
    const double row3 = row2 + row2_h + gap, row3_h = 19.0 * u, cw = (w - 2 * gap) / 3;
    for (int i = 0; i < 3; ++i) l.apsis[i] = Rect::f(m + i * (cw + gap), row3, cw, row3_h);
    const double row4 = row3 + row3_h + gap, row4_h = bottom - row4;
    l.throttle = Rect::f(m, row4, cw, row4_h);
    l.resource = Rect::f(m + cw + gap, row4, cw, row4_h);
    l.sas = Rect::f(m + 2 * (cw + gap), row4, cw, row4_h);
    return l;
}

std::optional<GlanceHit> glance_scene_hit(const GlanceSceneLayout& l, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return GlanceHit{i};
    return std::nullopt;
}

void paint_glance_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now) {
    const GlanceSceneLayout l = glance_scene_layout(c);
    const double u = c.u;
    // The main screen's portrait modules are taller and as wide as the canvas: the big values grow with them.
    const float grow = main_portrait(c) ? 1.3f : 1.0f;
    paint_ribbon(c, art, FlightScene::Glance, p);
    const Rect frames[] = {l.event, l.height, l.apsis[0], l.apsis[1], l.apsis[2], l.throttle, l.resource, l.sas};
    static const char* const titles[] = {"NEXT EVENT", "", "APOAPSIS", "PERIAPSIS",
                                         "STAGE \xCE\x94V", "THROTTLE", "LOWEST RESOURCE", "SAS"};
    if (art) {
        p.frame(c, l.caution, "");
        for (size_t i = 0; i < std::size(frames); ++i) {
            // the main screen's portrait block has a title like every other block (visual QA K1-32, K2-19)
            p.frame(c, frames[i], i == 1 && main_portrait(c) ? "ALTITUDE  \xC2\xB7  VERTICAL" : titles[i]);
            if (i < 7) p.data_module(c, module_of(frames[i], u), true);
        }
        return;
    }
    CockpitPainter& data = p.data_module(c, Rect(), false);
    const Inks k(data);

    // ---- the caution band: the top caution and "+N", 6.4u on its colour (dark legend and mark, S-004) ----
    {
        const auto fuel = resource_fraction(s, "LiquidFuel");
        const CautionFlags flags = caution_flags(s, now, fuel);
        const Caution top = top_caution(flags);
        const Rect band = Rect::f(l.caution.x + .6 * u, l.caution.y + .6 * u, l.caution.w - 1.2 * u, l.caution.h - 1.2 * u);
        if (top != Caution::None) {
            const bool red = caution_red(top, flags.link_lost);
            c.rounded_rect(band, float(.5 * u), red ? Color{248, 85, 67} : Color{248, 199, 47});
            theme::caution_mark(c, band.x + 1.6 * u, band.centery(), 3.4 * u, red, theme::BAND_INK);
            const std::string text = caution_text(caution_legend(top, flags.link_lost), other_cautions(flags));
            big(c, p, text, 6.4f, theme::BAND_INK, band.centerx(), band.centery(), Anchor::Center, band.w - 12 * u);
        } else {
            p.text(c, "NO CAUTION", exact_units(3.4f), p.dim_ink(), band.centerx(), band.centery(), Anchor::Center);
        }
    }

    // ---- NEXT EVENT: name 4.6u, countdown m:ss 9u, detail 3.4u ----
    {
        const Rect m = module_of(l.event, u);
        const std::vector<FlightEvent> events = flight_events(s);
        if (events.empty()) {
            data.text(c, "NO UPCOMING EVENTS", exact_units(3.4f), k.dim, m.centerx(), m.centery(), Anchor::Center, m.w - 2 * u);
        } else {
            const FlightEvent& ev = events.front();
            const Color ink = ev.warning ? (ev.label == "SURFACE" ? k.bad : k.warn) : ev.planned ? data.plan_ink() : k.text;
            data.text(c, ev.planned ? ev.label + " (PLAN)" : ev.label, exact_units(4.6f), ink, m.x + 1.2 * u,
                      m.y + 3.6 * u, Anchor::MidLeft, m.w - 2.4 * u);
            big(c, data, "T-" + fmt::mmss(ev.seconds), 9.0f * grow, ev.warning ? ink : k.value, m.x + 1.2 * u,
                m.y + m.h * .52, Anchor::MidLeft, m.w - 2.4 * u);
            data.text(c, ev.detail, exact_units(3.4f), k.dim, m.x + 1.2 * u, m.bottom() - 2.6 * u, Anchor::MidLeft,
                      m.w - 2.4 * u);
        }
    }

    // ---- ALTITUDE and VERTICAL: 6.4u ----
    {
        const Rect m = module_of(l.height, u);
        const double half = m.h / 2;
        // Portrait (as wide as the canvas): each caption on its value's line, larger, not in the corner far from it
        // (visual QA K1-32, K2-19).
        const bool beside = main_portrait(c);
        const float cap = exact_units(beside ? 3.0f : 2.2f);
        const double alt_y = beside ? m.y + half * .58 : m.y + 1.6 * u, vert_y = beside ? m.y + half * 1.58 : m.y + half + 1.6 * u;
        data.text(c, "ALTITUDE", cap, k.dim, m.x + 1.2 * u, alt_y, Anchor::MidLeft, beside ? m.w * .3 : m.w);
        big(c, data, fmt::distance(s.altitude), 6.4f * grow, k.value, m.right() - 1.2 * u, m.y + half * .58, Anchor::MidRight,
            beside ? m.w * .66 : m.w - 2.4 * u);
        data.text(c, "VERTICAL", cap, k.dim, m.x + 1.2 * u, vert_y, Anchor::MidLeft, beside ? m.w * .3 : m.w);
        const Color vs = std::isfinite(s.vertical_speed) && s.vertical_speed < 0 && s.altitude < 10000 ? k.warn : k.value;
        big(c, data, signed_speed(s.vertical_speed), 6.4f * grow, vs, m.right() - 1.2 * u, m.y + half * 1.58,
            Anchor::MidRight, beside ? m.w * .66 : m.w - 2.4 * u);
    }

    // ---- APOAPSIS | PERIAPSIS | STAGE delta-v: 4.6u, countdowns 3.4u ----
    {
        const Level pe = periapsis_level(s);
        const bool escape = s.eccentricity >= 1;
        std::optional<double> stage_dv;
        if (s.systems && s.systems->current_stage)
            for (const Stage& st : s.systems->stages)
                if (st.number == *s.systems->current_stage) stage_dv = st.delta_v;
        const std::string values[3] = {escape ? "ESCAPE" : fmt::distance(s.apoapsis), fmt::distance(s.periapsis),
                                       stage_dv ? fmt::str("%.0f m/s", *stage_dv) : "--"};
        const std::string whens[3] = {escape || !std::isfinite(s.time_to_apoapsis) ? "" : "T-" + fmt::mmss(s.time_to_apoapsis),
                                      std::isfinite(s.time_to_periapsis) ? "T-" + fmt::mmss(s.time_to_periapsis) : "",
                                      ""};
        const Color inks[3] = {escape ? k.warn : k.value, pe == Level::Bad ? k.bad : pe == Level::Warn ? k.warn : k.value,
                               stage_dv ? k.value : k.dim};
        for (int i = 0; i < 3; ++i) {
            const Rect m = module_of(l.apsis[i], u);
            big(c, data, values[i], 4.6f * grow, inks[i], m.x + 1.2 * u, m.y + m.h * .36, Anchor::MidLeft, m.w - 2.4 * u);
            if (!whens[i].empty())
                data.text(c, whens[i], exact_units(3.4f), k.dim, m.x + 1.2 * u, m.y + m.h * .78, Anchor::MidLeft,
                          m.w - 2.4 * u);
        }
    }

    // ---- THROTTLE bar and %, the lowest resource with LOW / CRIT, the SAS mode ----
    {
        const Rect m = module_of(l.throttle, u);
        if (s.nav && !s.eva()) {
            const double t = std::clamp(s.nav->throttle, 0.0, 1.0);
            const Rect bar = Rect::f(m.x + 1.2 * u, m.y + m.h * .62, m.w - 2.4 * u, 2.6 * u);
            if (!p.meter(c, bar, t)) {  // a skin with a bar idiom of its own (terminal) draws it whole
                c.rounded_rect(bar, float(.4 * u), Color{30, 34, 38});
                if (t > 0) c.rounded_rect(Rect::f(bar.x, bar.y, std::max(1.0, bar.w * t), bar.h), float(.4 * u), theme::GOOD);
            }
            big(c, data, fmt::str("%.0f %%", t * 100), 4.6f * grow, k.value, m.x + 1.2 * u, m.y + m.h * .3, Anchor::MidLeft,
                m.w - 2.4 * u);
        } else {
            data.text(c, "--", exact_units(4.6f), k.dim, m.x + 1.2 * u, m.y + m.h * .3, Anchor::MidLeft);
        }
    }
    {
        const Rect m = module_of(l.resource, u);
        const Resource* lowest = nullptr;
        if (s.systems)
            for (const Resource& r : s.systems->resources) {
                const auto f = r.fraction();
                if (!f) continue;
                if (!lowest || *f < *lowest->fraction()) lowest = &r;
            }
        if (lowest) {
            const auto f = lowest->fraction();
            const Level level = resource_level(f);
            const Color ink = level == Level::Bad ? k.bad : level == Level::Warn ? k.warn : k.value;
            data.text(c, hmi_resource_label(lowest->name), exact_units(2.6f), k.text, m.x + 1.2 * u, m.y + 2.2 * u,
                      Anchor::MidLeft, m.w - 2.4 * u);
            const std::string tag = resource_tag(f);
            big(c, data, fmt::str("%.0f %%", *f * 100) + (tag.empty() ? "" : "  " + tag), 4.6f * grow, ink, m.x + 1.2 * u,
                m.y + m.h * .62, Anchor::MidLeft, m.w - 2.4 * u);
        } else {
            data.text(c, "--", exact_units(4.6f), k.dim, m.x + 1.2 * u, m.y + m.h * .5, Anchor::MidLeft);
        }
    }
    {
        const Rect m = Rect::f(l.sas.x + 1.2 * u, l.sas.y + 4.4 * u, l.sas.w - 2.4 * u, l.sas.h - 5.6 * u);
        if (s.nav && !s.eva()) {
            std::string mode = "OFF";
            if (s.nav->sas)
                for (const auto& [name, legend] : Navball::sas_modes())
                    if (s.nav->sas_mode == name) mode = legend;
            if (s.nav->sas && mode == "OFF") mode = "ON";
            if (s.nav->sas) {  // the lit chip, its legend at CRITICAL size (a lamp letters at most ~2u)
                p.lamp(c, m, "", Lamp::Green, false);
                big(c, p, mode, 4.6f * grow, p.face_ink(Lamp::Green), m.centerx(), m.centery(), Anchor::Center, m.w - 2 * u);
            }
            else p.text(c, "SAS OFF", exact_units(3.4f), p.dim_ink(), m.centerx(), m.centery(), Anchor::Center);
        }
    }
}

}  // namespace ksphmi
