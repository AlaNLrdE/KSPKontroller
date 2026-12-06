#include "tracking.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include "fmt.hpp"
#include "glyphs.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace {

std::string upper(std::string text) {
    for (char& ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return text;
}

Color with_alpha(Color c, double a) {
    c.a = static_cast<uint8_t>(std::clamp(a, 0.0, 1.0) * 255);
    return c;
}

// Planet colours for the map (KSP's own map tints, roughly); other bodies a neutral grey.
Color stock_planet_color(const std::string& name) {
    static const std::map<std::string, Color> colors = {
        {"Moho", {170, 120, 90}}, {"Eve", {150, 100, 200}},  {"Kerbin", {80, 150, 230}}, {"Duna", {215, 95, 55}},
        {"Dres", {160, 150, 140}}, {"Jool", {120, 200, 80}}, {"Eeloo", {215, 225, 235}}, {"Plock", {170, 160, 190}}};
    auto it = colors.find(name);
    return it != colors.end() ? it->second : Color{150, 150, 140};
}

// The game's own colours when KSPHMIBodies sent the body's look (themes included), else the stock tint.
Color planet_color(const Snapshot& s, const std::string& name) {
    if (s.body_looks) {
        auto it = s.body_looks->find(name);
        if (it != s.body_looks->end()) {
            const uint8_t* a = it->second->average;
            const double boost = 1.25;  // a map's average is darker than the lit side the eye remembers
            auto lift = [&](uint8_t v) { return uint8_t(std::min(255.0, v * boost + 12)); };
            return {lift(a[0]), lift(a[1]), lift(a[2])};
        }
    }
    return stock_planet_color(name);
}

std::string short_situation(const std::string& s) {
    if (s == "orbiting") return "ORBIT";
    if (s == "sub_orbital") return "SUB-ORB";
    if (s == "escaping") return "ESCAPE";
    if (s == "flying") return "FLYING";
    if (s == "landed") return "LANDED";
    if (s == "splashed") return "SPLASHED";
    if (s == "pre_launch") return "PAD";
    if (s == "docked") return "DOCKED";
    return upper(s);
}

bool on_ground(const FleetVessel& v) {
    return v.situation == "landed" || v.situation == "splashed" || v.situation == "pre_launch";
}

std::string apsides(const FleetVessel& v) {
    if (on_ground(v)) return "";
    if (v.situation == "escaping" || !(v.apoapsis >= 0) || !std::isfinite(v.apoapsis)) return "Pe " + fmt::distance(v.periapsis);
    return fmt::distance(v.apoapsis) + " x " + fmt::distance(v.periapsis);
}

// The skin's surface: Apollo's and Steampunk's painted metal is light, the others dark. Status colours are
// darkened on a light surface so they stay readable; the radar scope is always a dark well.
struct Inks {
    Color value, accent, warn, good;
};
Inks inks_for(CockpitPainter& p) {
    const Color ink = p.ink();
    const bool light = theme::dark_lettering(ink);  // dark lettering: light panel
    if (light) return {ink, Color{18, 84, 140}, theme::PLATE_CAUTION, theme::PLATE_GOOD};
    return {theme::VALUE, theme::ACCENT, theme::WARN, theme::GOOD};
}


}  // namespace

TrackingLayout tracking_layout(const Canvas& c, double top) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, gap = 1.6 * u;
    TrackingLayout l;
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): the strip in two rows, the radar across the width (as
        // tall as the landscape one) and the fleet list below it.
        l.status = Rect::f(m, top, W - 2 * m, PROGRAM_STRIP_PORTRAIT_U * u);
        l.map = Rect::f(m, l.status.bottom() + gap, W - 2 * m, 72.0 * u);
        l.fleet = Rect::f(m, l.map.bottom() + gap, W - 2 * m, H - 2 * u - l.map.bottom() - gap);
        return l;
    }
    l.status = Rect::f(m, top, W - 2 * m, 10.0 * u);
    const double y = l.status.bottom() + gap, h = H - 2 * u - y;
    const double map_w = std::min(h * 1.05, (W - 2 * m - gap) * .5);
    l.map = Rect::f(m, y, map_w, h);
    l.fleet = Rect::f(l.map.right() + gap, y, W - 2 * m - gap - map_w, h);
    return l;
}

FacilityPortrait facility_portrait(const Canvas& c, double top, double margin, double checklist_h) {
    const double u = c.u, w = c.w - 2 * margin, bottom = c.h - 6.0 * u, gap = 2.0 * u;
    FacilityPortrait f;
    f.strip = Rect::f(margin, top, w, PROGRAM_STRIP_PORTRAIT_U * u);
    f.checklist = Rect::f(margin, bottom - checklist_h, w, checklist_h);
    f.data = Rect::f(margin, f.strip.bottom() + gap, w, f.checklist.y - gap - (f.strip.bottom() + gap));
    return f;
}

void paint_program_strip(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const Rect& r) {
    const double u = c.u;
    if (art) {
        p.frame(c, r, "SPACE PROGRAM");
        return;
    }
    if (!s.fleet) {  // owner Q3: only what is received, no placeholders
        p.text(c, "NO SPACE PROGRAM DATA FROM THE GAME HERE", 1.6f, p.dim_ink(), r.x + 1.8 * u, r.y + 6.6 * u,
               Anchor::MidLeft, r.w - 3.6 * u);
        return;
    }
    const Fleet& f = *s.fleet;
    const Inks k = inks_for(p);
    int kerbals = 0;
    for (const FleetVessel& v : f.vessels) kerbals += v.crew;
    std::vector<std::pair<std::string, std::string>> cells = {{"DATE", fmt::clock(f.ut)}};
    if (f.funds) cells.push_back({"FUNDS", program_value(*f.funds)});
    if (f.science) cells.push_back({"SCIENCE", program_value(*f.science)});
    if (f.reputation) cells.push_back({"REPUTATION", program_value(*f.reputation)});
    if (f.contracts) cells.push_back({"CONTRACTS", std::to_string(*f.contracts)});
    cells.push_back({"VESSELS", std::to_string(f.vessels.size())});
    cells.push_back({"CREW IN FLIGHT", std::to_string(kerbals)});
    // On the main screen's portrait canvas the cells take two rows (four, then the rest), each wider than in landscape.
    const size_t per_row = main_portrait(c) && cells.size() > 4 ? 4 : cells.size();
    const double inner = r.w - 2.4 * u, cw = inner / double(per_row);
    for (size_t i = 0; i < cells.size(); ++i) {
        const double x = r.x + 1.2 * u + cw * double(i % per_row), y = r.y + double(i / per_row) * 6.4 * u;
        p.text(c, cells[i].first, 1.5f, p.dim_ink(), x + .6 * u, y + 5.4 * u, Anchor::MidLeft, cw - 1.2 * u);
        p.text(c, cells[i].second, 2.2f, i == 0 ? k.accent : k.value, x + .6 * u, y + 8.0 * u, Anchor::MidLeft,
               cw - 1.2 * u);
    }
}

std::string facility_data_title(const std::string& scene) {
    if (scene == "space_center") return "FLEET IN FLIGHT";
    if (scene == "mission_control") return "ACTIVE CONTRACTS";
    if (scene == "astronaut_complex") return "CREW IN FLIGHT";
    if (scene == "research") return "RESEARCH";
    if (scene == "administration") return "PROGRAM STANDING";
    if (scene == "vab") return "VESSELS IN FLIGHT";
    if (scene == "sph") return "AIRCRAFT IN FLIGHT";
    return "BUILDING DATA";
}

void paint_facility_data(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const Rect& r) {
    const double u = c.u;
    if (art) {
        p.frame(c, r, facility_data_title(s.scene));
        return;
    }
    const double x = r.x + 1.8 * u, room = r.w - 3.6 * u, right = r.right() - 1.8 * u;
    if (!s.fleet) {  // owner Q3: only what is received, no placeholders that look like values
        p.text(c, "NO BUILDING DATA FROM THE GAME HERE", 2.2f, p.dim_ink(), x, r.y + 6.6 * u, Anchor::MidLeft, room);
        return;
    }
    const Fleet& f = *s.fleet;
    const Inks k = inks_for(p);
    struct Row {
        std::string label, value;
        Color ink;
    };
    std::string hero, hero_caption;  // one figure at HERO size, when the building has one
    Color hero_ink = k.value;
    std::vector<Row> rows;
    std::string gap;  // what the game does not send here (a dim line at the bottom)
    auto in_flight = [](const FleetVessel& v) {
        return v.type != "debris" && v.type != "flag" && v.type != "space_object" && v.type != "unknown" &&
               v.type.compare(0, 9, "deployed_") != 0 && v.type != "dropped_part";
    };
    if (s.scene == "space_center") {
        std::vector<std::pair<std::string, int>> bodies;  // in the report's order
        int count = 0;
        for (const FleetVessel& v : f.vessels) {
            if (!in_flight(v)) continue;
            ++count;
            auto it = std::find_if(bodies.begin(), bodies.end(), [&](const auto& b) { return b.first == v.body; });
            if (it == bodies.end()) bodies.push_back({v.body, 1});
            else ++it->second;
        }
        hero = std::to_string(count), hero_caption = "VESSELS (DEBRIS AND FLAGS LEFT OUT)";
        for (const FleetVessel& v : f.vessels)
            if (in_flight(v) && v.decaying()) rows.push_back({"COMING DOWN", v.name + "  \xC2\xB7  " + upper(v.body), k.warn});
        for (const auto& b : bodies) rows.push_back({upper(b.first), std::to_string(b.second), k.value});
    } else if (s.scene == "mission_control") {
        if (f.contracts) hero = std::to_string(*f.contracts), hero_caption = "ACTIVE";
        for (const std::string& title : f.contract_titles) rows.push_back({title, "", k.value});
        if (!f.contracts) gap = "No contract system in this game mode";
        else gap = "Deadlines and rewards: in flight only (CONTRACTS scene)";
    } else if (s.scene == "astronaut_complex") {
        int kerbals = 0;
        for (const FleetVessel& v : f.vessels)
            if (v.crew > 0) {
                kerbals += v.crew;
                rows.push_back({v.name, fmt::str("%d  \xC2\xB7  ", v.crew) + upper(v.body) + " " + short_situation(v.situation),
                                k.value});
            }
        hero = std::to_string(kerbals), hero_caption = "KERBALS IN FLIGHT";
        gap = "Roster (available kerbals): not sent by the game";
    } else if (s.scene == "research") {
        if (f.science) hero = program_value(*f.science), hero_caption = "SCIENCE TO SPEND", hero_ink = k.accent;
        gap = f.science ? "Tech tree: not sent by the game" : "No science in this game mode";
    } else if (s.scene == "administration") {
        if (f.funds) hero = program_value(*f.funds), hero_caption = "FUNDS", hero_ink = k.accent;
        if (f.reputation) rows.push_back({"REPUTATION", program_value(*f.reputation), k.value});
        if (f.science) rows.push_back({"SCIENCE", program_value(*f.science), k.value});
        gap = f.funds ? "Active strategies: not sent by the game" : "No funds in this game mode";
    } else if (s.scene == "vab" || s.scene == "sph") {
        const bool planes = s.scene == "sph";
        int count = 0;
        for (const FleetVessel& v : f.vessels)
            if (in_flight(v) && v.type != "eva" && (v.type == "plane") == planes) {
                ++count;
                rows.push_back({v.name, upper(v.body) + " " + short_situation(v.situation), k.value});
            }
        hero = std::to_string(count), hero_caption = planes ? "AIRCRAFT" : "VESSELS";
    }
    double y = r.y + 5.0 * u;
    if (!hero.empty()) {
        p.text(c, hero_caption, 2.2f, p.dim_ink(), x, y, Anchor::TopLeft, room);
        y += 3.4 * u;
        p.text(c, hero, 6.4f, hero_ink, x, y, Anchor::TopLeft, room);
        y += 8.6 * u;
    }
    const double row = 4.2 * u, bottom = r.bottom() - (gap.empty() ? 1.0 : 4.6) * u;
    const int fits = std::max(0, int((bottom - y) / row));
    const int shown = int(rows.size()) <= fits ? int(rows.size()) : std::max(0, fits - 1);
    for (int i = 0; i < shown; ++i) {
        const Row& w = rows[size_t(i)];
        const double cy = y + (i + .5) * row;
        if (w.value.empty()) {
            p.text(c, w.label, 2.8f, w.ink, x, cy, Anchor::MidLeft, room);
            continue;
        }
        const double value_room = room * .55;
        p.text(c, w.value, 2.8f, w.ink, right, cy, Anchor::MidRight, value_room);
        const double label_room = room - std::min<double>(value_room, p.measure(c, w.value, 2.8f)) - 2 * u;
        p.text(c, w.label, 2.8f, w.ink == k.warn ? k.warn : p.ink(), x, cy, Anchor::MidLeft, label_room);
    }
    if (shown < int(rows.size()))
        p.text(c, fmt::str("+%d MORE", int(rows.size()) - shown), 2.6f, p.dim_ink(), x, y + (shown + .5) * row,
               Anchor::MidLeft, room);
    if (!gap.empty()) p.text(c, gap, 2.2f, p.dim_ink(), x, r.bottom() - 2.4 * u, Anchor::MidLeft, room);
}

void paint_tracking_station(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now, double top) {
    const TrackingLayout l = tracking_layout(c, top);
    const double u = c.u;
    if (art) {
        paint_program_strip(c, true, s, p, l.status);
        p.frame(c, l.map, "KERBOL SYSTEM");
        p.frame(c, l.fleet, "FLEET");
        return;
    }
    if (!s.fleet) return;
    const Fleet& f = *s.fleet;
    const Inks k = inks_for(p);
    paint_program_strip(c, false, s, p, l.status);

    // ---- the system map: a radar scope with Kerbol in the middle ----
    std::map<std::string, int> at_planet;  // vessels at each planet or its moons
    int at_star = 0;
    for (const FleetVessel& v : f.vessels) {
        const std::string planet = f.planet_of(v.body);
        if (planet.empty()) ++at_star;
        else ++at_planet[planet];
    }
    {
        const Rect inner = Rect::f(l.map.x + 1.2 * u, l.map.y + 3.6 * u, l.map.w - 2.4 * u, l.map.h - 4.8 * u);
        const float cx = float(inner.x + inner.w / 2.0), cy = float(inner.y + inner.h / 2.0);
        const double R = std::min(inner.w, inner.h) / 2.0 - 1.2 * u;
        c.rounded_rect(inner, float(.8 * u), p.well());
        const Color grid = with_alpha(theme::ACCENT, .16);
        for (int i = 1; i <= 4; ++i) c.ring(cx, cy, float(R * i / 4), float(std::max(1.0, .08 * u)), grid);
        c.line({float(cx - R), cy}, {float(cx + R), cy}, float(std::max(1.0, .08 * u)), grid);
        c.line({cx, float(cy - R)}, {cx, float(cy + R)}, float(std::max(1.0, .08 * u)), grid);

        // The sweep: one turn every 6 s, a fading wedge behind it.
        constexpr double TURN = 6.0;
        const double sweep = std::fmod(now, TURN) / TURN * 2 * PI;
        constexpr int TRAIL = 24;
        for (int i = 0; i < TRAIL; ++i) {
            const double a0 = sweep - (i + 1) * (PI / 3) / TRAIL, a1 = sweep - i * (PI / 3) / TRAIL;
            c.polygon({{cx, cy},
                       {float(cx + R * std::cos(a0)), float(cy + R * std::sin(a0))},
                       {float(cx + R * std::cos(a1)), float(cy + R * std::sin(a1))}},
                      with_alpha(theme::GOOD, .22 * (1 - double(i) / TRAIL)), false);
        }
        c.line({cx, cy}, {float(cx + R * std::cos(sweep)), float(cy + R * std::sin(sweep))},
               float(std::max(1.5, .18 * u)), with_alpha(theme::GOOD, .85));

        // Planets on square-root distances, so Moho and Eeloo both fit; the map's y is the screen's down.
        double farthest = 0;
        for (const FleetBody& b : f.bodies)
            if (b.parent.empty()) farthest = std::max(farthest, b.distance);
        const double star_r = 1.4 * u;
        c.circle(cx, cy, float(star_r * 1.6), with_alpha(theme::GOLD, .25));
        c.circle(cx, cy, float(star_r), theme::GOLD);
        p.text(c, at_star ? "KERBOL  " + std::to_string(at_star) : std::string("KERBOL"), 1.4f, theme::GOLD, cx,
               float(cy + 2.8 * u), Anchor::Center);
        if (farthest > 0)
            for (const FleetBody& b : f.bodies) {
                if (!b.parent.empty()) continue;
                const double r = star_r * 2.5 + (R - star_r * 2.5) * std::sqrt(b.distance / farthest);
                c.ring(cx, cy, float(r), float(std::max(1.0, .1 * u)), with_alpha(planet_color(s, b.name), .35));
                const float px = float(cx + r * std::cos(b.angle)), py = float(cy - r * std::sin(b.angle));
                const auto count = at_planet.find(b.name);
                const int n = count == at_planet.end() ? 0 : count->second;
                if (n) {
                    // A blip: bright when the sweep has just passed it, fading over the rest of the turn.
                    double since = std::fmod(sweep - std::atan2(py - cy, px - cx) + 4 * PI, 2 * PI) / (2 * PI);
                    const double glow = std::exp(-since * 4.0);
                    c.circle(px, py, float(1.6 * u + glow * 1.2 * u), with_alpha(theme::GOOD, .15 + .45 * glow));
                }
                c.circle(px, py, float(.85 * u), planet_color(s, b.name));
                const Color label = n ? theme::VALUE : theme::LABEL;  // the scope is dark in every skin
                const std::string text = n ? upper(b.name) + "  " + std::to_string(n) : upper(b.name);
                // a dark plate under the name: orbit rings and the sweep crossed it (visual QA CL-19, K2-37)
                const float units = n ? 1.5f : 1.3f;
                const double tw = p.measure(c, text, units) + .8 * u, th = units * u * 1.25;
                c.rounded_rect(Rect::f(px - tw / 2, py + 2.4 * u - th / 2, tw, th), float(.3 * u), Color{0, 0, 0, 170});
                p.text(c, text, units, label, px, float(py + 2.4 * u), Anchor::Center);
            }
    }

    // ---- the fleet list, paged every 8 s when it does not fit ----
    {
        const std::vector<FleetRow> all = fleet_rows(f);
        const double row_h = 2.75 * u, y0 = l.fleet.y + 4.6 * u, bottom = l.fleet.bottom() - 3.2 * u;
        const size_t per_page = std::max<size_t>(1, size_t((bottom - y0) / row_h));
        const auto paged = fleet_pages(all, per_page);
        const size_t pages = paged.size();
        const size_t page = pages > 1 ? size_t(std::fmod(now / 8.0, double(pages))) : 0;
        const std::vector<FleetRow>& rows = paged[page];
        const double x = l.fleet.x + 1.4 * u, right = l.fleet.right() - 1.4 * u;
        const double name_x = x + 3.4 * u, info_x = right - (l.fleet.w * .36), crew_x = info_x - 1.2 * u;
        double y = y0;
        if (rows.empty())
            p.text(c, "NO VESSELS IN FLIGHT", 1.8f, p.dim_ink(), l.fleet.centerx(), l.fleet.centery(), Anchor::Center);
        for (size_t i = 0; i < rows.size(); ++i) {
            const FleetRow& r = rows[i];
            const float cy = float(y + row_h / 2);
            if (r.kind == FleetRow::Heading) {
                const Color ink = r.text == "COMING DOWN" ? k.warn : k.accent;
                p.text(c, r.text + "  \xC2\xB7  " + std::to_string(r.count), 1.6f, ink, x, cy, Anchor::MidLeft, right - x);
                c.line({float(x), float(y + row_h - .2 * u)}, {float(right), float(y + row_h - .2 * u)},
                       float(std::max(1.0, .08 * u)), with_alpha(ink, .35));
            } else {
                const FleetVessel& v = *r.vessel;
                const bool alert = r.kind == FleetRow::Alert;
                const Color ink = alert ? k.warn : v.crew > 0 ? k.value : dimmed(v) ? p.dim_ink() : p.ink();
                vessel_glyph(c, Pt{float(x + 1.3 * u), cy}, v.type, .9 * u, ink);
                std::string info = alert ? "Pe " + fmt::distance(v.periapsis) + "  " + upper(v.body)
                                         : short_situation(v.situation);
                if (!alert && !on_ground(v)) info += "  " + apsides(v);
                p.text(c, v.name, 1.7f, ink, name_x, cy, Anchor::MidLeft, (v.crew > 0 ? crew_x - 5 * u : info_x - u) - name_x);
                if (v.crew > 0)
                    p.text(c, std::to_string(v.crew) + " CREW", 1.4f, k.good, info_x - 1.2 * u, cy, Anchor::MidRight);
                p.text(c, info, 1.5f, alert ? k.warn : p.dim_ink(), info_x, cy, Anchor::MidLeft, right - info_x);
            }
            y += row_h;
        }
        if (pages > 1)
            p.text(c, fmt::str("PAGE %zu / %zu", page + 1, pages), 1.4f, p.dim_ink(), right, float(l.fleet.bottom() - 1.6 * u),
                   Anchor::MidRight);
    }
}

}  // namespace ksphmi
