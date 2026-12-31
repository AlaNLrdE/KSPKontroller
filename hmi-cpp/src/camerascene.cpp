#include "camerascene.hpp"

#include <algorithm>
#include <cmath>

#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {

namespace {

constexpr double ROW = 4.4;  ///< list row height (u)
/// The main screen of two displays (no touch, 1680x2520): taller rows with larger letters. At 4.4u the sub-lines were
/// ~11 px caps and the list filled a third of its panel (visual QA K1-31, K2-08, CL-05, SP-15).
constexpr double ROW_MAIN = 6.6;

}  // namespace

CamerasSceneLayout cameras_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u;
    CamerasSceneLayout l;
    l.ribbon = ribbon_layout(c);
    const double side_w = std::max(36.0 * u, W * .25);
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): KSP's 16:9 picture across the width, VESSEL CAMERAS below
        // it with PREV / NEXT and the list on the left, the facts on the right. Narrower margins: the picture is as wide
        // as the canvas allows (the canvas's width, about the landscape picture's).
        const double pm = 1.2 * u, ptop = l.ribbon.ribbon.bottom() + 1.6 * u, view_w = W - 2 * pm;
        l.view = Rect::f(pm, ptop, view_w, (view_w - 2.0 * u) * 9 / 16 + 5.4 * u);
        l.viewport = Rect::f(l.view.x + 1.0 * u, l.view.y + 4.4 * u, l.view.w - 2.0 * u, l.view.h - 5.4 * u);
        l.side = Rect::f(pm, l.view.bottom() + 1.8 * u, view_w, bottom - l.view.bottom() - 1.8 * u);
        // the list starts under the frame's title (x + 1.6u), not left of it (CL-06)
        const double lw = l.side.w / 2, bw = (lw - 3.6 * u) / 2, bh = 4.6 * u, x0 = l.side.x + 1.6 * u;
        l.prev = Rect::f(x0, l.side.y + 5.6 * u, bw, bh);
        l.next = Rect::f(x0 + bw + 1.2 * u, l.prev.y, bw, bh);
        l.prev_key = Rect::f(l.prev.centerx() - 3.4 * u, l.prev.bottom() + .5 * u, 6.8 * u, 2.2 * u);
        l.next_key = Rect::f(l.next.centerx() - 3.4 * u, l.next.bottom() + .5 * u, 6.8 * u, 2.2 * u);
        // The main screen of two displays has no touch: no PREV / NEXT (the touch sheet steps the cameras), the list
        // starts under the title (user, 2026-12-05).
        if (c.main_of_two) l.prev = l.next = l.prev_key = l.next_key = Rect();
        const double list_top = c.main_of_two ? l.side.y + 5.6 * u : l.prev_key.bottom() + 1.6 * u;
        const double row = (c.main_of_two ? ROW_MAIN : ROW) * u;
        const int fit = int(std::floor((l.side.bottom() - 1.0 * u - list_top - 2.6 * u) / row));
        const int rows = std::clamp(fit, 1, c.main_of_two ? 16 : 10);
        l.list = Rect::f(x0, list_top, lw - 2.8 * u, 2.6 * u + rows * row);
        for (int i = 0; i < rows; ++i) l.rows.push_back(Rect::f(l.list.x, l.list.y + 2.6 * u + i * row, l.list.w, row - .4 * u));
        l.info = Rect::f(l.side.x + lw, l.side.y + 4.4 * u, l.side.w - lw, l.side.h - 4.4 * u);
        return l;
    }
    l.view = Rect::f(m, top, W - 2 * m - 1.8 * u - side_w, bottom - top);
    l.viewport = Rect::f(l.view.x + 1.0 * u, l.view.y + 4.4 * u, l.view.w - 2.0 * u, l.view.h - 5.4 * u);
    l.side = Rect::f(l.view.right() + 1.8 * u, top, side_w, bottom - top);
    const double bw = (l.side.w - 3.6 * u) / 2, bh = 4.6 * u, x0 = l.side.x + 1.2 * u, x1 = x0 + bw + 1.2 * u;
    l.prev = Rect::f(x0, l.side.y + 5.6 * u, bw, bh);
    l.next = Rect::f(x1, l.prev.y, bw, bh);
    l.prev_key = Rect::f(l.prev.centerx() - 3.4 * u, l.prev.bottom() + .5 * u, 6.8 * u, 2.2 * u);
    l.next_key = Rect::f(l.next.centerx() - 3.4 * u, l.next.bottom() + .5 * u, 6.8 * u, 2.2 * u);
    // The list takes what the facts below leave (eight rows of facts), at most six rows.
    const double list_top = l.prev_key.bottom() + 1.6 * u, facts = 8 * 2.7 * u + 4.0 * u;
    const int fit = int(std::floor((l.side.bottom() - 1.0 * u - facts - list_top - 2.6 * u) / (ROW * u)));
    const int rows = std::clamp(fit, 1, 6);
    l.list = Rect::f(x0, list_top, l.side.w - 2.4 * u, 2.6 * u + rows * ROW * u);
    for (int i = 0; i < rows; ++i) l.rows.push_back(Rect::f(l.list.x, l.list.y + 2.6 * u + i * ROW * u, l.list.w, ROW * u - .4 * u));
    l.info = Rect::f(l.side.x, l.list.bottom() + 1.0 * u, l.side.w, l.side.bottom() - l.list.bottom() - 1.0 * u);
    return l;
}

Rect letterbox(const Rect& area, double aspect) {
    if (area.w <= 0 || area.h <= 0 || !(aspect > 0)) return area;
    double w = area.w, h = w / aspect;
    if (h > area.h) h = area.h, w = h * aspect;
    return Rect::f(area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h);
}

int camera_list_first(int rows, int count, int selected) {
    if (rows <= 0 || count <= rows || selected < 0) return 0;
    return std::min(selected / rows * rows, count - 1);
}

std::string camera_age_text(double seconds) {
    if (!(seconds >= 0) || !std::isfinite(seconds)) return "--";
    if (seconds < 1) return fmt::str("%.0f ms", seconds * 1000);
    if (seconds < 100) return fmt::str("%.1f s", seconds);
    return fmt::duration(seconds);
}

std::optional<CamerasHit> cameras_scene_hit(const CamerasSceneLayout& l, const CameraFeedState* feed, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return CamerasHit{CamerasHit::Tab, i};
    if (in(l.prev)) return CamerasHit{CamerasHit::Prev, 0};
    if (in(l.next) || in(l.viewport)) return CamerasHit{CamerasHit::Next, 0};  // a touch on the picture: next camera
    if (feed) {
        const int count = int(feed->list.cameras.size());
        const int first = camera_list_first(int(l.rows.size()), count, feed->selected);
        for (size_t i = 0; i < l.rows.size(); ++i)
            if (in(l.rows[i]) && first + int(i) < count) return CamerasHit{CamerasHit::Pick, first + int(i)};
    }
    return std::nullopt;
}

void paint_cameras_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const CameraFeedState* feed,
                         double now, const std::function<void(const Rect&)>& image) {
    const CamerasSceneLayout l = cameras_scene_layout(c);
    const double u = c.u;
    paint_ribbon(c, art, FlightScene::Cameras, p);
    if (art) {
        p.frame(c, l.view, "CAMERAS");
        p.frame(c, l.side, "VESSEL CAMERAS");
        if (l.prev.w > 0) p.lamp(c, l.prev, "PREV", Lamp::Off, true);
        if (l.next.w > 0) p.lamp(c, l.next, "NEXT", Lamp::Off, true);
        p.shortcut_cap(c, l.prev_key, "Ctrl+6");
        p.shortcut_cap(c, l.next_key, "Ctrl+7");
        // S-019: the facts on the skin's data module (Apollo's charcoal module, as ORBIT DATA).
        p.data_module(c, Rect::f(l.info.x + .8 * u, l.info.y, l.info.w - 1.6 * u, l.info.h - 1.0 * u), true);
        return;
    }
    const Color ink = p.ink();
    const bool light = theme::dark_lettering(ink);  // dark lettering on a light painted panel
    const Color value = light ? ink : theme::VALUE, warn = light ? theme::PLATE_CAUTION : theme::WARN;
    const Color good = light ? theme::PLATE_GOOD : theme::GOOD;
    const int count = feed ? int(feed->list.cameras.size()) : 0;
    const CameraInfo* cam = feed ? feed->current() : nullptr;
    const bool ksp2 = s.game == "ksp2";
    // D-007: PREV / NEXT hold no state, so on the main screen of two displays (status lamps only) they stay unlit
    const Lamp steps = count > 1 && !c.main_of_two ? Lamp::White : Lamp::Off;
    if (l.prev.w > 0) p.lamp(c, l.prev, "PREV", steps, false);
    if (l.next.w > 0) p.lamp(c, l.next, "NEXT", steps, false);

    // The picture, or why there is none, on black.
    c.fill_rect(float(l.viewport.x), float(l.viewport.y), float(l.viewport.w), float(l.viewport.h), Color{0, 0, 0});
    const bool picture = !ksp2 && feed && cam && feed->frame && feed->link == CameraFeedState::Link::Linked;
    std::string why, hint;
    if (ksp2) {
        why = "NO CAMERAS IN KSP 2", hint = "the camera channel is a KSPSerialIO (KSP 1) feature";
    } else if (!feed) {
        why = "NO CAMERA FEED";
    } else if (feed->link == CameraFeedState::Link::Unreachable) {
        why = "NO CAMERA LINK";
        hint = feed->problem + " (the camera channel needs KSPSerialIO.Hmi 0.19.26.0 or newer)";
    } else if (feed->link != CameraFeedState::Link::Linked || !feed->listed) {
        why = "CONNECTING TO THE CAMERAS...";
    } else if (!count) {
        why = "NO CAMERAS ON THIS VESSEL";
        hint = "docking ports, claws, RasterPropMonitor and Hullcam cameras show here";
    } else if (!feed->frame) {
        why = feed->status.state == "paused" && !feed->status.reason.empty() ? "CAMERA PAUSED" : "WAITING FOR THE FIRST FRAME";
        hint = feed->status.reason;
    }
    if (picture) {
        if (image) image(l.viewport);
        const Rect shown = letterbox(l.viewport, double(feed->frame->w) / feed->frame->h);
        // The camera's name on the picture, and a note while the newest frame is still the previous camera's.
        const std::string tag = fmt::str("%d/%d  ", feed->selected + 1, count) + cam->name;
        const int tw = p.measure(c, tag, 1.8f);
        c.fill_rect(float(shown.x + .8 * u), float(shown.y + .8 * u), float(tw + 1.6 * u), float(3.0 * u), Color{0, 0, 0, 150});
        p.text(c, tag, 1.8f, Color{232, 236, 232}, shown.x + 1.6 * u, shown.y + 2.3 * u, Anchor::MidLeft, shown.w - 3 * u);
        if (feed->frame->id != cam->id)
            p.text(c, "SWITCHING CAMERA...", 2.4f, theme::WARN, shown.centerx(), shown.y + 6 * u, Anchor::Center, shown.w);
        const double age = feed->frame_age(now);
        if (age > 2)
            p.text(c, "FRAME " + camera_age_text(age) + " OLD", 2.4f, theme::WARN, shown.centerx(), shown.bottom() - 3 * u,
                   Anchor::Center, shown.w);
    } else {
        const Color hot = why == "NO CAMERAS ON THIS VESSEL" || why.rfind("CONNECTING", 0) == 0 || why.rfind("WAITING", 0) == 0
                              ? Color{214, 220, 214} : theme::WARN;
        p.text(c, why, 3.0f, hot, l.viewport.centerx(), l.viewport.centery() - 1.8 * u, Anchor::Center, l.viewport.w - 2 * u);
        if (!hint.empty())
            p.text(c, hint, 1.8f, Color{160, 166, 160}, l.viewport.centerx(), l.viewport.centery() + 2.4 * u, Anchor::Center,
                   l.viewport.w - 2 * u);
    }

    // The list.
    p.text(c, count ? fmt::str("%d ON %s", count, feed->list.vessel.empty() ? "THE VESSEL" : feed->list.vessel.c_str())
                    : "NONE",
           1.6f, p.dim_ink(), l.list.x, l.list.y + 1.2 * u, Anchor::MidLeft, l.list.w);
    const int first = camera_list_first(int(l.rows.size()), count, feed ? feed->selected : -1);
    for (size_t i = 0; i < l.rows.size() && first + int(i) < count; ++i) {
        const int index = first + int(i);
        const CameraInfo& ci = feed->list.cameras[size_t(index)];
        const Rect& r = l.rows[i];
        const bool sel = index == feed->selected;
        if (sel) c.rounded_rect(r, float(.5 * u), p.lamp_color(Lamp::Green));
        const Color text = sel ? p.lit_ink() : ink;
        // letters grow with the row (1.9u / 1.4u at the 4.0u touch row); the sub-line clear of the highlight's bottom
        // edge (CL-06: its descenders touched it)
        const float name_units = float(std::max(1.9, r.h / u * .40)), sub_units = float(std::max(1.4, r.h / u * .30));
        p.text(c, fmt::str("%d  ", index + 1) + ci.name, name_units, text, r.x + .8 * u, r.y + r.h * .32, Anchor::MidLeft,
               r.w - 1.6 * u);
        p.text(c, camera_kind_label(ci.kind) + "  " + ci.part, sub_units, sel ? p.lit_ink() : p.dim_ink(), r.x + .8 * u,
               r.y + r.h * .72, Anchor::MidLeft, r.w - 1.6 * u);
    }
    if (count > int(l.rows.size()))
        p.text(c, fmt::str("%d-%d OF %d", first + 1, std::min(count, first + int(l.rows.size())), count), 1.5f,
               p.dim_ink(), l.list.right(), l.list.y + 1.2 * u, Anchor::MidRight, l.list.w * .4);

    // The facts, lettered by the data module's painter (its own inks when it has one).
    CockpitPainter& data = p.data_module(c, Rect(), false);
    const bool module = data.in_data_module();
    const Color fact_ink = module ? data.ink() : ink, fact_value = module ? data.value_ink() : value;
    const Color fact_warn = module ? theme::WARN : warn, fact_good = module ? theme::GOOD : good;
    const double x = l.info.x + 1.6 * u, value_x = l.info.x + l.info.w * .40, room = l.info.right() - 1.2 * u - value_x;
    double y = l.info.y + 1.8 * u;
    auto row = [&](const std::string& label, const std::string& text, Color color) {
        if (y + 2.2 * u > l.info.bottom()) return;
        data.text(c, label, 1.75f, fact_ink, x, y, Anchor::MidLeft, value_x - x - u);
        data.text(c, text, 1.9f, color, value_x, y, Anchor::MidLeft, room);
        y += 2.7 * u;
    };
    const CameraFrame* f = feed && feed->frame ? feed->frame.get() : nullptr;
    row("PART", cam ? cam->part : "--", fact_value);
    row("KIND", cam ? camera_kind_label(cam->kind) : "--", fact_value);
    row("FIELD", cam ? fmt::str("%.0f°", cam->fov) : "--", fact_value);
    const double age = feed ? feed->frame_age(now) : -1;
    row("FRAME AGE", camera_age_text(age), age > 1 ? fact_warn : age >= 0 ? fact_good : fact_value);
    row("RATE", f && feed->fps > 0 ? fmt::str("%.1f FPS (ASKED %d)", feed->fps, feed->rate) : "--", fact_value);
    // The frame's own size: the plugin sends a smaller picture (640 wide) while a render costs the game too much or
    // the link backs up, so a size below the asked one says so.
    const bool smaller = f && feed->width > 0 && (f->w < feed->width || f->h < feed->height);
    row("SIZE", !f ? "--" : smaller ? fmt::str("%dx%d OF %dx%d  %.0f KB", f->w, f->h, feed->width, feed->height, feed->kb_per_frame)
                                    : fmt::str("%dx%d  %.0f KB", f->w, f->h, feed->kb_per_frame),
        smaller ? fact_warn : fact_value);
    row("GAME RENDER", f ? fmt::str("%.1f ms", f->render_ms) : "--", f && f->render_ms > 8 ? fact_warn : fact_value);
    std::string link = "--";
    Color link_ink = fact_value;
    if (feed) {
        switch (feed->link) {
            case CameraFeedState::Link::Linked: link = feed->status.state.empty() ? "LINKED" : "LINKED, " + feed->status.state; link_ink = fact_good; break;
            case CameraFeedState::Link::Connecting: link = "CONNECTING"; break;
            case CameraFeedState::Link::Unreachable: link = "NO LINK"; link_ink = fact_warn; break;
            case CameraFeedState::Link::Off: link = "OFF"; break;
        }
        for (char& ch : link) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    }
    row("LINK", link, link_ink);
}

}  // namespace ksphmi
