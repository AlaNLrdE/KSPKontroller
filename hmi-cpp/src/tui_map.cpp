// ksptui MAP (F4): the map report (KSPHMIFlight.MapView, or map_from_snapshot from kRPC) seen through the HMI's map
// camera (MapControl: FOLLOW GAME mirrors KSP's map camera, FREE orbits the focus), ray-cast into a half-block
// picture: bodies with their real looks when the source sent them (held at runtime, never in the repo; else the
// game's map colour, lit by the Sun) and the ground track on them, then orbit patches as braille dots off the
// bodies, vessel markers and labels that never overlap. Without KSP's camera (the demo) MAP fits the vessel's body
// and orbit (map_fit_pose). Nothing is sent from here.
#include <algorithm>
#include <cmath>
#include <iterator>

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
    const bool follow = ui.map_following;
    std::string focus = upper(fmt::body(s.body));
    std::vector<std::pair<std::string, int>> tree;
    if (rep) tree = map_body_tree(*rep);
    if (ui.map_body >= 0 && ui.map_body < int(tree.size())) focus = upper(tree[size_t(ui.map_body)].first);
    // FOLLOW GAME exists only with KSP's live map camera; otherwise MAP fits the body and the vessel's orbit itself.
    const std::string mode = follow ? "FOLLOW GAME" : ui.map.mode() == MapControl::Mode::Free ? "FREE" : "FIT VIEW";
    a.box(bx, by, bw, bh, "MAP VIEW · " + focus + " · " + mode);
    if (s.map_camera) a.button(bx + bw - (compact ? 10 : 14), by, compact ? "[f]ollow" : "[ follow f ]", "follow", t.acc);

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
    std::vector<uint8_t> body_cell(size_t(cw * ch), 0);  // cells the half-block bodies own: no braille, no labels
    auto on_body = [&](int x, int y) { return x >= 0 && y >= 0 && x < cw && y < ch && body_cell[size_t(y * cw + x)]; };
    const MapProjector pj(*ui.map_pose, img.w, img.h);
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
    // 1. the bodies, ray-cast into half-block pixels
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
            body_cell[size_t((j / 2) * cw + i)] = 1;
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
    auto hidden = [&](const Vec3& p) {
        for (const Ball& bl : balls)
            if (pj.hidden_by(p, bl.c, bl.rad)) return true;
        return false;
    };
    // 2. the ground track on the body: one thin line of half-block pixels (the sub-vessel points over a period)
    const MapVessel* act = r.active();
    if (act && act->orbit && act->orbit->usable())
        if (const MapBody* b = r.body(act->body)) {
            const double period = act->orbit->period(b->mu).value_or(3600);
            const Vec3 cen = r.body_position(b->name, tt);
            for (int k = 0; k <= 720; ++k) {
                const double ut = tt + period * k / 720;
                const auto rel = act->orbit->position(b->mu, ut);
                if (!rel) break;
                const Vec3 u = unit(*rel).value_or(b->north);
                Vec3 ea, eb;
                b->axes(ut - r.ut, &ea, &eb);
                const double lat = std::asin(std::clamp(dot(u, b->north), -1.0, 1.0)), lon = std::atan2(dot(u, eb), dot(u, ea));
                const Vec3 p = cen + b->surface(lat, lon, dt) * (b->radius * 1.002);
                const auto sp = pj.project(p);
                if (!sp || hidden(p)) continue;
                const int x = int(sp->first), y = int(sp->second);
                if (on_body(x, y / 2)) img.set(x, y, {250, 210, 60});
            }
        }
    picture(a, px, py, img);

    // 3. orbit patches as braille dots, off the bodies (a braille cell cannot share a half-block body cell) and
    //    behind nothing; markers and labels are drawn over them afterwards
    Braille br(cw, ch);
    for (const MapPatch& pt : r.patches) {
        const MapBody* ref = r.body(pt.orbit.body);
        if (!ref || !pt.orbit.usable()) continue;
        const Vec3 cen = r.body_position(pt.orbit.body, tt);
        const double lim = pt.orbit.ecc < 1 ? PI : std::acos(-1 / pt.orbit.ecc) * 0.97;
        const Rgb col = rgb(pt.color);
        std::optional<Point2> prev;
        for (int k = 0; k <= 360; ++k) {
            const auto rel = pt.orbit.at(-lim + 2 * lim * k / 360);
            if (!rel || (ref->soi > 0 && std::sqrt(dot(*rel, *rel)) > ref->soi)) { prev.reset(); continue; }
            const Vec3 p = cen + *rel;
            const auto sp = pj.project(p);
            if (!sp || hidden(p)) { prev.reset(); continue; }
            const Point2 d{sp->first * 2, sp->second * 2};  // image pixels to braille dots (2 x 4 per cell)
            if (prev && !(pt.dashed && k % 6 < 3)) {
                const double len = std::max(std::fabs(d.first - prev->first), std::fabs(d.second - prev->second));
                if (len < 4000)
                    for (int i = 0, n = int(len) + 1; i <= n; ++i) {
                        // the dot Braille::dot will set (rounded), so the body test checks the cell it lands in
                        const int x = int(std::lround(prev->first + (d.first - prev->first) * i / n));
                        const int y = int(std::lround(prev->second + (d.second - prev->second) * i / n));
                        if (x < 0 || y < 0 || x >= cw * 2 || y >= ch * 4 || on_body(x / 2, y / 4)) continue;
                        br.dot(x, y, col);
                    }
            }
            prev = d;
        }
    }
    br.blit(a.b, a.tier, a.ox + px, a.oy + py);

    // 4. vessel markers, then their labels where they collide with nothing (other labels, markers, body centres)
    struct Box {
        int x, y, w;
    };
    std::vector<Box> taken;
    auto overlaps = [&](int x, int y, int w) {
        for (const Box& b : taken)
            if (y == b.y && x < b.x + b.w && b.x < x + w) return true;
        return false;
    };
    for (const Ball& bl : balls)
        if (bl.b->name != r.sun)
            if (const auto c = pj.project(bl.c)) {
                const int x = int(c->first), y = int(c->second / 2);
                for (int dy = -1; dy <= 1; ++dy) taken.push_back({x - 3, y + dy, 7});
            }
    struct Mark {
        const MapVessel* v;
        int x, y;
    };
    std::vector<Mark> marks;
    for (const MapVessel& mv : r.vessels) {
        if (!mv.shown) continue;
        const Vec3 p = r.vessel_position(mv, tt);
        const auto sp = pj.project(p);
        if (!sp || hidden(p)) continue;
        const int x = int(sp->first), y = int(sp->second / 2);
        if (x < 0 || y < 0 || x >= cw || y >= ch) continue;
        marks.push_back({&mv, x, y});
    }
    // the active vessel first, then the target, then the rest: the important labels get the free places
    std::stable_sort(marks.begin(), marks.end(), [](const Mark& l, const Mark& m) {
        return (l.v->active ? 0 : l.v->target ? 1 : 2) < (m.v->active ? 0 : m.v->target ? 1 : 2);
    });
    for (const Mark& m : marks) {
        taken.push_back({m.x, m.y, 1});
        const Rgb col = m.v->active ? t.warn : m.v->target ? t.bad : t.fg;
        a.put(px + m.x, py + m.y, m.v->active ? U'◆' : U'◇', col, std::nullopt, BOLD);
    }
    int labelled = 0;
    for (const Mark& m : marks) {
        const std::string name = clip(m.v->name, compact ? 14 : 22);
        const int w = text_width(name);
        const int cand[][2] = {{m.x + 2, m.y},         {m.x - 1 - w, m.y},     {m.x - w / 2, m.y - 1},
                               {m.x - w / 2, m.y + 1}, {m.x + 1, m.y - 1},     {m.x - w, m.y - 1},
                               {m.x + 1, m.y + 1},     {m.x - w, m.y + 1},     {m.x + 3, m.y - 2},
                               {m.x + 3, m.y + 2},     {m.x - w - 2, m.y - 2}, {m.x - w - 2, m.y + 2}};
        int best = -1, best_cost = 1 << 20;
        for (int k = 0; k < int(std::size(cand)); ++k) {
            const int x = cand[k][0], y = cand[k][1];
            if (x < 0 || y < 0 || x + w > cw || y >= ch - (compact ? 0 : 1) || overlaps(x, y, w)) continue;
            int cost = k;  // in order of preference; off the body is better
            for (int i = 0; i < w; ++i) cost += on_body(x + i, y) ? 20 : 0;
            if (cost < best_cost) best = k, best_cost = cost;
        }
        if (best < 0 || (!m.v->active && !m.v->target && labelled >= 6)) continue;  // no room: the marker alone
        const int x = cand[best][0], y = cand[best][1];
        taken.push_back({x, y, w});
        ++labelled;
        const Rgb col = m.v->active ? t.warn : m.v->target ? t.bad : t.fg;
        a.text(px + x, py + y, name, col, std::nullopt, m.v->active || m.v->target ? BOLD : 0);
    }
    if (!compact) {
        const std::string note = r.source == "krpc" ? "kRPC fallback: current body, moons, node, target"
                                 : ui.looks       ? "the game's body looks, held at runtime"
                                                  : "map colours (no body looks from the game)";
        a.text(px + 1, py + ch - 1, clip(note, cw - 2), t.dim);
    }

}

}  // namespace ksphmi::tui
