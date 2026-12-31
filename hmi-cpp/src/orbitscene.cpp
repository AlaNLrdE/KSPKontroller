#include "orbitscene.hpp"

#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "display.hpp"
#include "events.hpp"
#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace {

std::string deg(double radians) { return fmt::str("%.2f°", radians * 180 / PI); }

// The data column's countdowns read as clocks, like the DESCENT chips: "T-1:05", "T-1:02:03" (owner, 2026-12-05).
std::string countdown(double seconds) { return fmt::countdown(seconds); }

}  // namespace

OrbitSceneLayout orbit_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u;
    OrbitSceneLayout l;
    l.ribbon = ribbon_layout(c);
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): the view across the width, taller than in landscape,
        // and ORBIT DATA below it in two columns with SIDE VIEW / SYSTEM along its foot.
        const double ptop = l.ribbon.ribbon.bottom() + 1.6 * u, data_h = 46.0 * u;
        l.view = Rect::f(m, ptop, W - 2 * m, bottom - ptop - 1.8 * u - data_h);
        l.data = Rect::f(m, l.view.bottom() + 1.8 * u, W - 2 * m, bottom - l.view.bottom() - 1.8 * u);
        const double bw = (l.data.w - 3.6 * u) / 2, by = l.data.bottom() - 9.6 * u;
        l.side = Rect::f(l.data.x + 1.2 * u, by, bw, 5.6 * u);
        l.system = Rect::f(l.side.right() + 1.2 * u, by, bw, 5.6 * u);
        l.side_key = Rect::f(l.side.centerx() - 3.2 * u, l.side.bottom() + .7 * u, 6.4 * u, 2.2 * u);
        l.system_key = Rect::f(l.system.centerx() - 3.2 * u, l.system.bottom() + .7 * u, 6.4 * u, 2.2 * u);
        return l;
    }
    const double data_w = std::max(40.0 * u, W * .27);
    l.view = Rect::f(m, top, W - 2 * m - 1.8 * u - data_w, bottom - top);
    l.data = Rect::f(l.view.right() + 1.8 * u, top, data_w, bottom - top);
    const double bw = (l.data.w - 3.6 * u) / 2, by = l.data.bottom() - 9.6 * u;
    l.side = Rect::f(l.data.x + 1.2 * u, by, bw, 5.6 * u);
    l.system = Rect::f(l.side.right() + 1.2 * u, by, bw, 5.6 * u);
    l.side_key = Rect::f(l.side.centerx() - 3.2 * u, l.side.bottom() + .7 * u, 6.4 * u, 2.2 * u);
    l.system_key = Rect::f(l.system.centerx() - 3.2 * u, l.system.bottom() + .7 * u, 6.4 * u, 2.2 * u);
    return l;
}

std::optional<OrbitHit> orbit_scene_hit(const OrbitSceneLayout& l, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return OrbitHit{OrbitHit::Tab, i};
    if (in(l.side)) return OrbitHit{OrbitHit::Side, 0};
    if (in(l.system)) return OrbitHit{OrbitHit::System, 0};
    return std::nullopt;
}

void paint_orbit_scene(Canvas& c, bool art, const Snapshot& s, Display& d, CockpitPainter& p,
                       const std::function<void(const Rect&)>& draw_orbit) {
    const OrbitSceneLayout l = orbit_scene_layout(c);
    const double u = c.u;
    paint_ribbon(c, art, FlightScene::Orbit, p);
    if (art) {
        p.frame(c, l.view, "ORBIT");
        p.frame(c, l.data, "ORBIT DATA");
        p.lamp(c, l.side, "SIDE VIEW", Lamp::Off, true);
        p.lamp(c, l.system, "SYSTEM", Lamp::Off, true);
        p.shortcut_cap(c, l.side_key, "Ctrl+8");
        p.shortcut_cap(c, l.system_key, "Ctrl+9");
        return;
    }
    p.lamp(c, l.side, "SIDE VIEW", d.orbit_side ? Lamp::White : Lamp::Off, false);
    p.lamp(c, l.system, "SYSTEM", d.orbit_system ? Lamp::White : Lamp::Off, false);
    {
        struct Detail {
            Display& d;
            ~Detail() { d.orbit_detail = false; }
        } detail{d};
        d.orbit_detail = true;
        const DescentTitleScope title(d, Rect::f(l.view.x, l.view.y + 1.1 * u, l.view.w - 1.5 * u, 3.6 * u), 4.5f);
        draw_orbit(l.view);
    }

    // The data column: sections of label / value rows, stopping above the buttons. On the main screen's portrait
    // canvas the wide panel holds two such columns: the rows continue at the top of the second one.
    const bool two = main_portrait(c);
    const double col_w = two ? (l.data.w - 1.2 * u) / 2 : l.data.w;
    double x = l.data.x + 1.6 * u, value_x = l.data.x + col_w * .42, room = l.data.x + col_w - 1.2 * u - value_x;
    const double limit = l.side.y - 1.2 * u;
    double y = l.data.y + 6.4 * u;
    DataColumns columns{x, value_x, value_x + room};
    bool second = false;
    auto make_room = [&](double need) {  // true when `need` more fits (moving to the second column if there is one)
        if (y + need <= limit) return true;
        if (!two || second) return false;
        second = true;
        x += col_w, value_x += col_w, y = l.data.y + 6.4 * u;
        columns = DataColumns{x, value_x, value_x + room};
        return true;
    };
    auto section = [&](const std::string& title) {
        if (!make_room(two ? 5.3 * u : 2.6 * u)) return false;  // portrait: a title never ends a column
        y += .6 * u;
        p.text(c, title, 1.6f, p.dim_ink(), x, y, Anchor::MidLeft, col_w - 3 * u);
        y += 2.6 * u;
        return true;
    };
    // S-006: label | number on the decimal point + unit | countdown right-aligned.
    const Color value = p.value_ink(), plan = p.plan_ink();
    auto row = [&](const std::string& label, const std::string& text, Color ink, const std::string& when = "") {
        if (!make_room(2.2 * u)) return;
        data_label(c, p, columns, y, label);
        data_value(c, p, columns, y, text, ink, when, ink == value ? p.ink() : ink);
        y += 2.7 * u;
    };
    // Coming down: the DESCENT readouts first (the orbit's own rows follow while there is room).
    if (const auto& dv = d.last_descent; dv && !d.orbit_system) {
        // Status colours darkened on a light painted panel (dark lettering), as the Tracking Station does.
        const Color ink = p.ink();
        const bool light = theme::dark_lettering(ink);
        const Color bad = light ? theme::PLATE_WARNING : theme::BAD, warn = light ? theme::PLATE_CAUTION : theme::WARN;
        const Color burn = light ? Color{150, 80, 0} : plan, good = light ? theme::PLATE_GOOD : theme::GOOD;
        const std::string kind = dv->water ? (*dv->water ? "SPLASHDOWN" : "LANDING") : "IMPACT";
        if (section(kind + (dv->terrain ? "" : " (SEA LEVEL)"))) {
            row("IMPACT IN", countdown(dv->impact_in), bad);
            if (dv->impact_speed)
                row("IMPACT SPEED", fmt::speed(*dv->impact_speed) +
                    (dv->impact_down ? "  (" + fmt::speed(std::max(0.0, *dv->impact_down)) + " down)" : ""), warn);
            if (dv->water || !dv->biome.empty()) {
                const std::string site = descent_site_name(*dv);
                row("SITE", !site.empty() ? site : (*dv->water ? "WATER" : "LAND"), value);
            }
            if (dv->located) row("IMPACT AT", descent_latlon(dv->lat, dv->lon), value);
            if (dv->terrain && dv->water && *dv->water)
                row("SITE HEIGHT", "SEA LEVEL" + (dv->depth ? "  (" + fmt::distance(*dv->depth) + " deep)" : std::string()), value);
            else if (dv->terrain) row("SITE HEIGHT", fmt::distance(dv->ground), value);
            if (dv->slope && !(dv->water && *dv->water)) {
                const int level = slope_level(*dv->slope);
                row("SITE SLOPE", fmt::str("%.0f°", *dv->slope) + (level == 2 ? "  STEEP" : level == 1 ? "  ROUGH" : "  FLAT"),
                    level == 2 ? bad : level == 1 ? warn : good);
            }
            if (dv->range) row("RANGE", fmt::distance(*dv->range), value);
            if (dv->radar) row("RADAR ALT", fmt::distance(*dv->radar), value);
            if (dv->burn) {
                if (!dv->burn->possible) row("SUICIDE BURN", fmt::str("TWR %.2f: CANNOT STOP", dv->burn->twr), bad);
                else if (dv->burn->in && *dv->burn->in < 0) row("SUICIDE BURN", "NOW", bad);
                else row("SUICIDE BURN", (dv->burn->in ? countdown(*dv->burn->in) + "  " : "") + "at " +
                         fmt::distance(dv->burn->height), burn);
                if (dv->burn->possible)
                    row("BURN TIME", fmt::duration(dv->burn->duration) + fmt::str("  TWR %.2f", dv->burn->twr), burn);
            }
            if (dv->atmosphere_in) row("ATMOSPHERE", "", value, countdown(*dv->atmosphere_in));
            if (dv->drag_in) row("MECHJEB (DRAG)", "", good, countdown(*dv->drag_in));
            else if (dv->in_atmosphere) row("DRAG", "not included", warn);
        }
    }
    if (section("ORBIT AROUND " + s.body)) {
        row("APOAPSIS", s.eccentricity >= 1 ? "ESCAPE" : fmt::distance(s.apoapsis), value,
            s.eccentricity >= 1 ? "" : countdown(s.time_to_apoapsis));
        row("PERIAPSIS", fmt::distance(s.periapsis),
            s.periapsis < 0 ? theme::BAD : s.periapsis < s.atmosphere_depth ? theme::WARN : value, countdown(s.time_to_periapsis));
        row("PERIOD", s.eccentricity >= 1 ? "--" : fmt::duration(s.period), value);
        row("INCLINATION", fmt::str("%.2f°", s.inclination), value);
        row("ECCENTRICITY", fmt::str("%.4f", s.eccentricity), value);
        row("ORBIT SPEED", fmt::speed(s.orbital_speed), value);
    }
    if (s.nav && s.nav->node_time && section("MANEUVER NODE (PLAN)")) {
        const std::optional<double> dv = s.nav->node_remaining ? s.nav->node_remaining : s.nav->node_dv;
        row("DELTA-V", dv ? fmt::speed(std::max(0.0, *dv)) : "--", plan);
        row("NODE IN", "", plan, countdown(*s.nav->node_time));
        row("BURN", s.nav->burn_seconds ? fmt::duration(*s.nav->burn_seconds) : "--", plan);
    }
    const auto conic = s.orbit_state ? s.orbit_state->conic() : std::nullopt;
    if (s.target_orbit && s.orbit_state && section("TARGET " + s.target_orbit->name)) {
        const OrbitState& st = *s.orbit_state;
        const Vec3 gap = s.target_orbit->position - st.position;
        row("SEPARATION", fmt::distance(std::sqrt(dot(gap, gap))), value);
        std::optional<RelativeNodes> nodes;
        if (conic) nodes = relative_nodes(*conic, st.position, st.velocity, s.target_orbit->position, s.target_orbit->velocity);
        row("REL INCLINATION", deg(nodes ? nodes->inclination : 0), value);
        if (nodes && conic && s.game != "ksp2") {
            const double now = anomaly_of(*conic, st.position);
            auto above = [&](double anomaly) {  // a node under the surface is never reached
                auto v = conic->position(anomaly);
                return v && dot(*v, *v) >= s.body_radius * s.body_radius;
            };
            if (auto t = seconds_between(*conic, st.mu, now, nodes->an); t && above(nodes->an)) row("AN IN", "", value, countdown(*t));
            if (auto t = seconds_between(*conic, st.mu, now, nodes->dn); t && above(nodes->dn)) row("DN IN", "", value, countdown(*t));
        }
        if (auto phase = phase_angle(st.position, st.velocity, s.target_orbit->position)) row("PHASE", deg(*phase), value);
        if (s.approach && std::isfinite(s.ut) && s.approach->ut > s.ut)
            row("CLOSEST", fmt::distance(s.approach->distance()), s.approach->planned ? plan : value,
                countdown(s.approach->ut - s.ut));
    }
    if (!s.satellites.empty() && section(s.body == "Kerbol" ? "PLANETS" : "MOONS")) {
        std::string names;
        for (const SystemBody& b : s.satellites) names += (names.empty() ? "" : "  ") + b.name;
        p.text(c, names, 1.75f, value, x, y, Anchor::MidLeft, col_w - 3 * u);
        y += 2.7 * u;
    }
    const std::vector<FlightEvent> events = flight_events(s);
    if (!events.empty() && section("NEXT EVENTS"))
        for (size_t i = 0; i < events.size() && i < 4; ++i)
            row(events[i].label, "", events[i].warning ? theme::WARN : events[i].planned ? plan : value,
                countdown(events[i].seconds));
}

}  // namespace ksphmi
