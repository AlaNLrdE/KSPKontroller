#include "vesselscene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "fmt.hpp"
#include "resource_ui.hpp"
#include "theme.hpp"
#include "vesselview.hpp"

namespace ksphmi {
namespace {

/// Status colours, darkened on a light painted panel (dark lettering), as the ORBIT scene does.
struct Inks {
    Color text, dim, value, good, warn, bad;
    explicit Inks(CockpitPainter& p) {
        text = p.ink(), dim = p.dim_ink();
        const bool light = theme::dark_lettering(text);
        value = light ? text : p.in_data_module() ? p.value_ink() : theme::VALUE;
        good = light ? theme::PLATE_GOOD : theme::GOOD;
        warn = light ? theme::PLATE_CAUTION : theme::WARN;
        bad = light ? theme::PLATE_WARNING : theme::BAD;
    }
};

std::string amount(double v) {
    if (!std::isfinite(v)) return "--";
    if (std::fabs(v) >= 10000) return fmt::str("%.0f", v);
    if (std::fabs(v) >= 100) return fmt::str("%.0f", v);
    return fmt::str("%.1f", v);
}

}  // namespace

VesselSceneLayout vessel_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u;
    VesselSceneLayout l;
    l.ribbon = ribbon_layout(c);
    const double data_w = std::max(44.0 * u, W * .34);
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): the view across the width, larger than in landscape, and
        // the data below it in two columns as wide as the landscape one (the rows continue at the top of the second).
        const double ptop = l.ribbon.ribbon.bottom() + 1.6 * u, data_h = 50.0 * u;
        l.view = Rect::f(m, ptop, W - 2 * m, bottom - ptop - 1.8 * u - data_h);
        l.data = Rect::f(m, l.view.bottom() + 1.8 * u, W - 2 * m, bottom - l.view.bottom() - 1.8 * u);
    } else {
        l.view = Rect::f(m, top, W - 2 * m - 1.8 * u - data_w, bottom - top);
        l.data = Rect::f(l.view.right() + 1.8 * u, top, data_w, bottom - top);
    }
    const double bw = std::min(9.0 * u, (l.view.w - 13.0 * u) / VESSEL_MODES), bh = 3.6 * u, by = l.view.y + 5.4 * u;
    for (int i = VESSEL_MODES - 1; i >= 0; --i)
        l.modes[size_t(i)] = Rect::f(l.view.right() - 1.6 * u - bw - (VESSEL_MODES - 1 - i) * (bw + .8 * u), by, bw, bh);
    l.key = Rect::f(l.modes[0].x - 1.2 * u - 7.0 * u, by + (bh - 2.2 * u) / 2, 7.0 * u, 2.2 * u);
    const double vw = std::min(7.0 * u, bw);
    l.view3d = Rect::f(l.key.x - 1.2 * u - vw, by, vw, bh);
    l.drawing = Rect::f(l.view.x + 1.4 * u, by + bh + 1.0 * u, l.view.w - 2.8 * u,
                        l.view.bottom() - 1.4 * u - (by + bh + 1.0 * u));
    return l;
}

std::optional<VesselHit> vessel_scene_hit(const VesselSceneLayout& l, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return VesselHit{VesselHit::Tab, i};
    for (int i = 0; i < VESSEL_MODES; ++i)
        if (in(l.modes[size_t(i)])) return VesselHit{VesselHit::Mode, i};
    if (in(l.view3d)) return VesselHit{VesselHit::View, 0};
    return std::nullopt;
}

void paint_vessel_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, VesselMode mode,
                        const std::function<void(const Rect&)>& draw_vessel, std::optional<bool> view_3d) {
    const VesselSceneLayout l = vessel_scene_layout(c);
    const double u = c.u;
    paint_ribbon(c, art, FlightScene::Vessel, p);
    const bool eva = s.eva();
    if (art) {
        p.frame(c, l.view, eva ? "KERBAL" : "VESSEL VIEW");
        p.frame(c, l.data, eva ? "KERBAL DATA" : "VESSEL DATA");
        // S-019: the data column on the skin's data module (Apollo's charcoal module, as ORBIT DATA).
        p.data_module(c, Rect::f(l.data.x + .8 * u, l.data.y + 3.2 * u, l.data.w - 1.6 * u, l.data.h - 4.0 * u), true);
        if (!eva) {
            // A skin without a 3D model (CockpitPainter::vessel_3d, the pixel skins) has no REAL key and no 3D switch.
            for (int i = p.vessel_3d() ? 0 : 1; i < VESSEL_MODES; ++i)
                p.lamp(c, l.modes[size_t(i)], vessel_mode_name(static_cast<VesselMode>(i)), Lamp::Off, true);
            p.shortcut_cap(c, l.key, "Ctrl+0");
            if (p.vessel_3d()) p.lamp(c, l.view3d, "3D", Lamp::Off, true);
            c.rounded_rect(l.drawing, float(.6 * u), p.well());  // the view's dark well, as the VESSEL panel's
        }
        return;
    }
    if (!eva) {
        // without a 3D model REAL is drawn as (and lights) WIRE
        const VesselMode lit_mode = !p.vessel_3d() && mode == VesselMode::Real ? VesselMode::Wire : mode;
        for (int i = p.vessel_3d() ? 0 : 1; i < VESSEL_MODES; ++i) {
            const auto m = static_cast<VesselMode>(i);
            p.lamp(c, l.modes[size_t(i)], vessel_mode_name(m),
                   m != lit_mode ? Lamp::Off : m == VesselMode::Heat ? Lamp::Amber : Lamp::Green, false);
        }
        if (p.vessel_3d()) p.lamp(c, l.view3d, "3D", view_3d && *view_3d ? Lamp::Green : Lamp::Off, false);
    }
    draw_vessel(eva ? Rect::f(l.view.x + 1.4 * u, l.view.y + 5.4 * u, l.view.w - 2.8 * u, l.view.h - 6.8 * u)
                    : l.drawing);

    // The data column: sections of label / value rows, as the ORBIT scene's. On the main screen's portrait canvas the
    // wide panel holds two such columns: the rows continue at the top of the second one.
    CockpitPainter& data = p.data_module(c, Rect(), false);
    const Inks k(data);
    const bool two = main_portrait(c);
    const double col_w = two ? l.data.w / 2.0 : l.data.w;
    double x = l.data.x + 1.6 * u, value_x = l.data.x + col_w * .46, right = l.data.x + col_w - 1.6 * u;
    const double limit = l.data.bottom() - 1.2 * u;
    double y = l.data.y + 6.4 * u;
    DataColumns columns{x, value_x, right};
    bool second = false;
    auto make_room = [&](double need) {  // true when `need` more fits (moving to the second column if there is one)
        if (y + need <= limit) return true;
        if (!two || second) return false;
        second = true;
        x += col_w, value_x += col_w, right += col_w, y = l.data.y + 6.4 * u;
        columns = DataColumns{x, value_x, right};
        return true;
    };
    auto section = [&](const std::string& title) {
        if (!make_room(two ? 6.5 * u : 2.6 * u)) return false;  // portrait: a title never ends a column
        y += .8 * u;
        data.text(c, title, 1.9f, k.dim, x, y, Anchor::MidLeft, col_w - 3 * u);
        y += 3.1 * u;
        return true;
    };
    // S-006: label | number on the decimal point + unit, as the ORBIT and MAP data columns.
    auto row = [&](const std::string& label, const std::string& value, Color ink) {
        if (!make_room(2.6 * u)) return;
        data_label(c, data, columns, y, label);
        data_value(c, data, columns, y, value, ink);
        y += 3.3 * u;
    };
    const VesselView* view = s.vessel_view.get();
    const VesselWire* wire = s.vessel_wire.get();
    if (!eva && section("VESSEL")) {
        if (wire && !wire->parts.empty()) {
            int tanks = 0, hottest = 0, firing = 0;
            for (const WirePart& part : wire->parts) tanks += part.fuel >= 0, hottest = std::max(hottest, part.heat);
            for (const WireEngine& g : wire->engines) firing += g.thrust > 10;
            hottest = (hottest + 5) / 10;
            row("PARTS", std::to_string(wire->parts.size()), k.value);
            row("TANKS", std::to_string(tanks), k.value);
            row("HOTTEST PART", fmt::str("%d%% of max", hottest), hottest >= 85 ? k.bad : hottest >= 65 ? k.warn : k.value);
            row("ENGINES FIRING", fmt::str("%d of %zu", firing, wire->engines.size()), firing ? k.good : k.value);
        } else if (view && !view->parts.empty()) {
            int tanks = 0, hottest = 0;
            for (const VesselPart& part : view->parts) tanks += part.fuel >= 0, hottest = std::max(hottest, part.heat);
            row("PARTS", std::to_string(view->parts.size()), k.value);
            row("TANKS", std::to_string(tanks), k.value);
            row("HOTTEST PART", fmt::str("%d%% of max", hottest), hottest >= 85 ? k.bad : hottest >= 65 ? k.warn : k.value);
        } else {
            row("SIDE VIEW", "no data", k.dim);
        }
        if (s.nav && s.nav->mass) row("MASS", fmt::str("%.2f t", *s.nav->mass / 1000), k.value);
        if (s.nav && s.nav->thrust) row("THRUST", fmt::str("%.1f kN", *s.nav->thrust / 1000), k.value);
    }
    if (eva && section("KERBAL")) {
        row("NAME", s.vessel.empty() ? "--" : s.vessel, k.value);
        if (s.kerbal && !s.kerbal->trait.empty()) row("TRAIT", s.kerbal->trait, k.value);
        if (s.kerbal && s.kerbal->level) row("LEVEL", std::to_string(*s.kerbal->level), k.value);
    }
    // Resources: name, amount / capacity and a bar each, the ones the vessel carries.
    if (s.systems) {
        const auto names = hmi_resource_names(s);
        const auto labels = hmi_resource_labels(s, RESOURCE_LABELS.data());
        bool titled = false;
        for (size_t i = 0; i < names.size(); ++i) {
            const Resource* r = nullptr;
            for (const Resource& res : s.systems->resources)
                if (res.name == names[i]) r = &res;
            if (!r || r->capacity.value_or(0) <= 0) continue;
            if (!titled && !(titled = section("RESOURCES"))) break;
            if (!make_room(4.6 * u)) break;
            const auto f = r->fraction();
            data.text(c, labels[i], 1.9f, k.text, x, y, Anchor::MidLeft, value_x - x - u);
            data.text(c, (r->amount ? amount(*r->amount) : "--") + " / " + amount(*r->capacity) +
                          (f ? fmt::str("  %.0f%%", *f * 100) : ""),
                   1.9f, f && *f < .1 ? k.warn : k.value, right, y, Anchor::MidRight, right - value_x);
            const Rect bar = Rect::f(x, y + 1.5 * u, right - x, 1.3 * u);
            data.bar(c, bar, 0, true);
            if (f) data.bar(c, bar, *f, false);
            y += 4.8 * u;
        }
    }
    // The stage KSP fires next, and the delta-v of every stage left.
    if (s.systems && !s.systems->stages.empty() && !eva) {
        const Stage* now = nullptr;
        double total = 0;
        bool any = false;
        for (const Stage& st : s.systems->stages) {
            if (s.systems->current_stage && st.number == *s.systems->current_stage) now = &st;
            if (st.delta_v) total += *st.delta_v, any = true;
        }
        if (!now) now = &s.systems->stages.front();
        if (section(fmt::str("STAGE %d", now->number))) {
            if (now->delta_v) row("DELTA-V", fmt::str("%.0f m/s", *now->delta_v), k.good);
            if (now->twr) row("TWR", fmt::str("%.2f", *now->twr), *now->twr < 1 ? k.warn : k.value);
            if (now->burn_time) row("BURN TIME", fmt::duration(*now->burn_time), k.value);
            // S-032: the stage's detail, moved here from INSTRUMENTS' STAGING (KSP1 / KSP2).
            if (now->isp && std::isfinite(*now->isp)) row("ISP", fmt::str("%.0f s", *now->isp), k.value);
            if (now->thrust && std::isfinite(*now->thrust)) row("THRUST", fmt::str("%.0f kN", *now->thrust / 1000), k.value);
            if (now->start_mass && now->end_mass && std::isfinite(*now->start_mass) && std::isfinite(*now->end_mass))
                row("MASS FULL > EMPTY", fmt::str("%.1f > %.1f t", *now->start_mass / 1000, *now->end_mass / 1000), k.value);
            if (any) row("TOTAL DELTA-V", fmt::str("%.0f m/s", total), k.good);
        }
    }
}

}  // namespace ksphmi
