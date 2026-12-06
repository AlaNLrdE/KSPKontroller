// ksptui MAP (F4): the map report (KSPHMIFlight.MapView, or map_from_snapshot from kRPC) seen through the HMI's map
// camera (MapControl: FOLLOW GAME mirrors KSP's map camera, FREE orbits the focus), ray-cast into a half-block
// picture: bodies with their real looks when the source sent them (held at runtime, never in the repo; else the
// game's map colour, lit by the Sun), orbit patches, the ground track and vessel markers. Nothing is sent from here.
#include <algorithm>
#include <cmath>

#include "fmt.hpp"
#include "tui_draw.hpp"

namespace ksphmi::tui {

namespace {

Rgb look_colour(const BodyLook& look, double lat, double lon, double u0, double du) {
    double u = u0 + du * lon / (PI / 2);
    u -= std::floor(u);
    const double v = std::clamp(0.5 - lat / PI, 0.0, 0.999999);
    const int x = std::clamp(int(u * look.width), 0, look.width - 1), y = std::clamp(int(v * look.height), 0, look.height - 1);
    const size_t i = (size_t(y) * size_t(look.width) + size_t(x)) * 3;
    if (i + 2 >= look.rgb.size()) return {look.average[0], look.average[1], look.average[2]};
    return {look.rgb[i], look.rgb[i + 1], look.rgb[i + 2]};
}

void plot_line(Image& img, Point2 a, Point2 b, Rgb c) {
    const int n = int(std::max(std::fabs(b.first - a.first), std::fabs(b.second - a.second))) + 1;
    if (n > 2000) return;
    for (int i = 0; i <= n; ++i) {
        const double t = double(i) / n;
        img.set(int(std::lround(a.first + (b.first - a.first) * t)), int(std::lround(a.second + (b.second - a.second) * t)), c);
    }
}

Rgb rgb(const MapRgb& c) { return {c.r, c.g, c.b}; }

}  // namespace

void map_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Theme& t = a.t;
    const Ui& ui = c.ui;
    const bool compact = c.compact();
    const int bx = compact ? 0 : 1, by = compact ? 1 : 2, bw = compact ? 52 : 82, bh = compact ? 21 : 36;
    const int rx = bx + bw + (compact ? 0 : 1), rw = (compact ? 80 : 119) - rx;
    std::shared_ptr<const MapReport> rep = s.map;
    const bool follow = ui.map.mode() == MapControl::Mode::Follow && ui.map_body < 0;
    std::string focus = upper(fmt::body(s.body));
    std::vector<std::pair<std::string, int>> tree;
    if (rep) tree = map_body_tree(*rep);
    if (ui.map_body >= 0 && ui.map_body < int(tree.size())) focus = upper(tree[size_t(ui.map_body)].first);
    a.box(bx, by, bw, bh, "MAP VIEW · " + focus + (follow ? " · FOLLOW GAME" : " · FREE"));
    a.button(bx + bw - (compact ? 10 : 14), by, compact ? "[f]ollow" : "[ follow f ]", "follow", t.acc);

    // the side panel: body tree, vessels, keys
    a.box(rx, by, rw, bh, "BODIES");
    int row = by + 1;
    const int vessel_rows = compact ? 4 : 7, hint_rows = compact ? 1 : 3;
    const int tree_rows = bh - 2 - vessel_rows - hint_rows - 1;
    if (rep) {
        int first = 0;
        if (ui.map_body >= tree_rows) first = ui.map_body - tree_rows + 1;
        for (int i = first; i < int(tree.size()) && row < by + 1 + tree_rows; ++i, ++row) {
            const auto& [name, depth] = tree[size_t(i)];
            const bool sel = i == ui.map_body || (ui.map_body < 0 && name == s.body);
            if (sel) a.select(rx + 1, row, rw - 2);
            const std::string ln = std::string(size_t(std::min(depth, 4) * 2), ' ') + (depth ? "├ " : "") + name;
            a.button(rx + 2, row, clip(ln, rw - 4), "body " + std::to_string(i), sel ? t.acc : t.fg, sel ? BOLD : 0);
        }
    } else {
        a.text(rx + 2, row, "no map report", t.dim);
        if (!s.map_problem.empty()) a.text(rx + 2, row + 1, clip(s.map_problem, rw - 4), t.dim);
    }
    row = by + bh - 1 - vessel_rows - hint_rows;
    a.text(rx + 2, row++, "VESSELS", t.dim, std::nullopt, BOLD);
    if (rep)
        for (const MapVessel& mv : rep->vessels) {
            if (row >= by + bh - 1 - hint_rows) break;
            const Rgb col = mv.active ? t.warn : mv.target ? t.bad : t.fg;
            a.text(rx + 2, row++, clip(std::string(mv.active ? "▸ " : mv.target ? "◎ " : "  ") + mv.name, rw - 4), col);
        }
    row = by + bh - 1 - hint_rows;
    if (compact) a.text(rx + 2, row, clip("↑↓ body f follow +/- zoom", rw - 4), t.dim);
    else {
        a.text(rx + 2, row, "↑↓ body   0 vessel   b body", t.dim);
        a.text(rx + 2, row + 1, "t target  f follow   ←→ turn", t.dim);
        a.text(rx + 2, row + 2, "+/- zoom", t.dim);
    }

    const int px = bx + 1, py = by + 1, cw = bw - 2, ch = bh - 2;
    if (!rep || !ui.map_pose) {
        a.text(px + 2, py + ch / 2, rep ? "no camera yet" : "no map data yet", t.dim);
        return;
    }
    const MapReport& r = *rep;
    const double tt = ui.map_t, dt = tt - r.ut;
    Image img(cw, ch * 2);
    const MapProjector pj(*ui.map_pose, img.w, img.h);
    // the Sun's light, per body
    std::optional<Vec3> sun_pos;
    if (!r.sun.empty() && r.body(r.sun)) sun_pos = r.body_position(r.sun, tt);
    struct Ball {
        const MapBody* b;
        Vec3 c;
        double rad;
    };
    std::vector<Ball> balls;
    for (const MapBody& b : r.bodies) {
        const Vec3 cen = r.body_position(b.name, tt);
        if (pj.sphere_radius(cen, b.radius) > 0.4) balls.push_back({&b, cen, b.radius});
    }
    for (int j = 0; j < img.h; ++j)
        for (int i = 0; i < img.w; ++i) {
            const Vec3 dir = unit(pj.forward + pj.right * ((i + 0.5 - pj.cx) / pj.f) - pj.up * ((j + 0.5 - pj.cy) / pj.f))
                                 .value_or(pj.forward);
            double best = 1e300;
            const Ball* hit = nullptr;
            Vec3 point;
            for (const Ball& bl : balls) {
                const Vec3 m = bl.c - pj.eye;
                const double tca = dot(m, dir), d2 = dot(m, m) - tca * tca, r2 = bl.rad * bl.rad;
                if (tca <= 0 || d2 > r2) continue;
                const double th = tca - std::sqrt(r2 - d2);
                if (th > 0 && th < best) best = th, hit = &bl, point = pj.eye + dir * th;
            }
            if (!hit) continue;
            const MapBody& b = *hit->b;
            const Vec3 n = unit(point - hit->c).value_or(Vec3{0, 0, 1});
            if (b.name == r.sun) {
                img.set(i, j, {255, 236, 160});
                continue;
            }
            Rgb col;
            std::shared_ptr<const BodyLook> look;
            if (ui.looks)
                if (auto it = ui.looks->find(b.name); it != ui.looks->end()) look = it->second;
            if (look && look->width > 0) {
                Vec3 ea, eb;
                b.axes(dt, &ea, &eb);
                const double lat = std::asin(std::clamp(dot(n, b.north), -1.0, 1.0));
                const double lon = std::atan2(dot(n, eb), dot(n, ea));
                const double u0 = b.u0.value_or(0.25), du = b.u90.value_or(0.0) - u0;
                col = look_colour(*look, lat, lon, u0, du);
            } else {
                const MapRgb mc = visible_body_color(b.color);
                col = {mc.r, mc.g, mc.b};
            }
            Vec3 light = r.sun_direction.value_or(dir * -1.0);
            if (sun_pos) light = unit(*sun_pos - hit->c).value_or(light);
            const double k = 0.18 + 0.82 * std::max(0.0, dot(n, light));
            img.set(i, j, {int(col.r * k), int(col.g * k), int(col.b * k)});
        }
    // orbit patches of the vessel (current and planned), hidden behind the bodies
    auto hidden = [&](const Vec3& p) {
        for (const Ball& bl : balls)
            if (pj.hidden_by(p, bl.c, bl.rad)) return true;
        return false;
    };
    for (const MapPatch& pt : r.patches) {
        const MapBody* ref = r.body(pt.orbit.body);
        if (!ref || !pt.orbit.usable()) continue;
        const Vec3 cen = r.body_position(pt.orbit.body, tt);
        const double lim = pt.orbit.ecc < 1 ? PI : std::acos(-1 / pt.orbit.ecc) * 0.97;
        std::optional<Point2> prev;
        for (int k = 0; k <= 200; ++k) {
            const auto rel = pt.orbit.at(-lim + 2 * lim * k / 200);
            if (!rel || (ref->soi > 0 && std::sqrt(dot(*rel, *rel)) > ref->soi)) { prev.reset(); continue; }
            const Vec3 p = cen + *rel;
            const auto sp = pj.project(p);
            if (!sp || hidden(p)) { prev.reset(); continue; }
            if (prev && !(pt.dashed && k % 4 < 2)) plot_line(img, *prev, *sp, rgb(pt.color));
            prev = sp;
        }
    }
    // the ground track: the sub-vessel points over the next period, drawn on the turning body where they are now
    const MapVessel* act = r.active();
    if (act && act->orbit && act->orbit->usable())
        if (const MapBody* b = r.body(act->body)) {
            const double period = act->orbit->period(b->mu).value_or(3600);
            const Vec3 cen = r.body_position(b->name, tt);
            for (int k = 0; k <= 360; ++k) {
                const double ut = tt + period * k / 360;
                const auto rel = act->orbit->position(b->mu, ut);
                if (!rel) break;
                const Vec3 u = unit(*rel).value_or(b->north);
                Vec3 ea, eb;
                b->axes(ut - r.ut, &ea, &eb);
                const double lat = std::asin(std::clamp(dot(u, b->north), -1.0, 1.0)), lon = std::atan2(dot(u, eb), dot(u, ea));
                const Vec3 p = cen + b->surface(lat, lon, dt) * (b->radius * 1.003);
                const auto sp = pj.project(p);
                if (sp && !hidden(p)) img.set(int(sp->first), int(sp->second), {250, 210, 60});
            }
        }
    picture(a, px, py, img);
    // vessel markers and labels
    for (const MapVessel& mv : r.vessels) {
        if (!mv.shown) continue;
        const Vec3 p = r.vessel_position(mv, tt);
        const auto sp = pj.project(p);
        if (!sp || hidden(p)) continue;
        const int cx = int(sp->first), cy = int(sp->second / 2);
        if (cx < 0 || cy < 0 || cx >= cw || cy >= ch) continue;
        const Rgb col = mv.active ? t.warn : mv.target ? t.bad : t.fg;
        a.put(px + cx, py + cy, mv.active ? U'◆' : U'◇', col, std::nullopt, BOLD);
        if (mv.active || mv.target) a.text(px + std::min(cw - 1, cx + 2), py + cy, clip(mv.name, std::max(0, cw - cx - 3)), col, std::nullopt, BOLD);
    }
    if (!compact)
        a.text(px + 1, py + ch - 1,
               clip(r.source == "krpc" ? "kRPC fallback: current body, moons, node, target" :
                    (ui.looks ? "the game's body looks, held at runtime" : "map colours (no body looks from the game)"), cw - 2),
               t.dim);
}

}  // namespace ksphmi::tui
