#include "touchsheet.hpp"

#include <algorithm>
#include <optional>

#include "controlstrip.hpp"
#include "steampunk.hpp"
#include "theme.hpp"

namespace ksphmi {

std::string SheetView::key() const {
    std::string k = std::to_string(int(main_scene)) + '|' + std::to_string(int(vessel_mode)) + (vessel_3d ? "3" : "w") +
                    (vessel_3d_usable ? "u" : "-") + (orbit_side ? "s" : "-") + (orbit_system ? "y" : "-") +
                    (map_free ? "f" : "-") + map_focus + '|' + std::to_string(camera);
    k += '|' + std::to_string(scansat_type) + std::to_string(scansat_projection) + (scansat_colour ? "c" : "-") +
         (scansat_resource ? "r" : "-") + (scansat_track ? "t" : "-") + (scansat_sites ? "s" : "-") +
         (scansat_waypoints ? "w" : "-") + (scansat_vessel ? "v" : "-") + (scansat_target ? "T" : "-") +
         scansat_resource_label;
    for (FlightScene s : scenes) k += char('a' + int(s));
    for (const std::string& c : cameras) k += '|' + c;
    return k;
}

bool TouchSheet::has_controls(FlightScene s) {
    switch (s) {
        case FlightScene::Instruments:
        case FlightScene::Vessel:
        case FlightScene::Orbit:
        case FlightScene::Map:
        case FlightScene::Cameras:
        case FlightScene::Contracts:
        case FlightScene::Scansat: return true;
        default: return false;
    }
}

void TouchSheet::open(FlightScene main, double now) {
    open_ = true;
    tab_ = has_controls(main) ? Tab::Controls : Tab::Scenes;
    touched_at_ = now;
}

void TouchSheet::layout(const Box& area, const SheetView& view) {
    area_ = area;
    buttons_.clear();
    notice_.clear();
    notice_box_ = Box{};
    const int W = area.w;
    const int m = std::max(12, W / 36), gap = std::max(8, W / 80);
    const int rh = std::max(100, std::min(130, W / 9));  // every button >= 90 px tall (about 12 mm on the 15.6 in)
    const int title_h = std::max(48, rh / 2);
    const int inner = W - 2 * m;
    // Rows from the top of the sheet; moved down to sit on the strip once the height is known.
    int y = m;
    title_ = {area.x + m, y, inner, title_h};
    title_text_ = "MAIN SCREEN  \xC2\xB7  " + strip_scene_title(view.main_scene);
    y += title_h + gap;
    auto row = [&](std::vector<SheetButton> bs, int h) {
        const int n = int(bs.size());
        const int bw = (inner - (n - 1) * gap) / std::max(1, n);
        for (int i = 0; i < n; ++i) {
            bs[size_t(i)].r = {area.x + m + i * (bw + gap), y, bw, h};
            buttons_.push_back(bs[size_t(i)]);
        }
        y += h + gap;
    };
    auto act = [](SheetAction::Kind k) {
        SheetAction a;
        a.kind = k;
        return a;
    };
    auto button = [](const std::string& label, const SheetAction& a, bool lit = false, bool dim = false) {
        SheetButton b;
        b.label = label, b.action = a, b.lit = lit, b.dim = dim;
        return b;
    };
    const bool controls = tab_ == Tab::Controls;
    row({button("CONTROLS", act(SheetAction::Controls), controls), button("SCENES", act(SheetAction::Scenes), !controls),
         button("CLOSE", act(SheetAction::Close))},
        rh);
    y += gap;
    auto say = [&](const std::string& text) {
        notice_ = text;
        notice_box_ = {area.x + m, y, inner, rh};
        y += rh + gap;
    };
    if (!controls) {
        for (FlightScene s : view.scenes) {
            SheetAction a = act(SheetAction::Pick);
            a.scene = s;
            row({button(strip_scene_title(s), a, s == view.main_scene)}, rh);
        }
    } else {
        switch (view.main_scene) {
            case FlightScene::Instruments:
            case FlightScene::Vessel: {
                std::vector<SheetButton> modes;
                for (int i = 0; i < VESSEL_MODES; ++i) {
                    SheetAction a = act(SheetAction::Vessel);
                    a.vessel = VesselHit{VesselHit::Mode, i};
                    modes.push_back(button(vessel_mode_name(VesselMode(i)), a, int(view.vessel_mode) == i));
                }
                row(modes, rh);
                std::vector<SheetButton> views;
                for (const bool want : {true, false}) {
                    SheetAction a = act(SheetAction::Vessel);
                    a.vessel = VesselHit{VesselHit::View, 0};
                    a.want_3d = want;
                    views.push_back(button(want ? "3D MODEL" : "WIREFRAME", a, view.vessel_3d == want && view.vessel_3d_usable,
                                           !view.vessel_3d_usable));
                }
                row(views, rh);
                break;
            }
            case FlightScene::Orbit: {
                SheetAction side = act(SheetAction::Orbit), system = act(SheetAction::Orbit);
                side.orbit = OrbitHit{OrbitHit::Side, 0}, system.orbit = OrbitHit{OrbitHit::System, 0};
                row({button("SIDE VIEW", side, view.orbit_side), button("SYSTEM", system, view.orbit_system)}, rh);
                break;
            }
            case FlightScene::Map: {
                auto map = [&](MapHit::Kind k) {
                    SheetAction a = act(SheetAction::Map);
                    a.map = MapHit{k, 0};
                    return a;
                };
                row({button("FOLLOW GAME", map(MapHit::Follow), !view.map_free), button("FREE", map(MapHit::Free), view.map_free)}, rh);
                row({button("FOCUS  \xC2\xB7  " + view.map_focus, map(MapHit::Focus)), button("RESET VIEW", map(MapHit::Reset))}, rh);
                row({button("ZOOM OUT", map(MapHit::ZoomOut)), button("ZOOM IN", map(MapHit::ZoomIn))}, rh);
                // The arrow pad instead of the drag: each press turns the camera a twelfth of a drag across the view.
                const int cell = std::min(rh + 30, (inner - 2 * gap) / 3);
                const int px = area.x + area.w / 2 - (3 * cell + 2 * gap) / 2;
                auto turn = [&](int dx, int dy, int arrow, int col, int line) {
                    SheetAction a = act(SheetAction::MapTurn);
                    a.dx = dx, a.dy = dy;
                    SheetButton b = button("", a);
                    b.arrow = arrow;
                    b.r = {px + col * (cell + gap), y + line * (rh + gap), cell, rh};
                    buttons_.push_back(b);
                };
                turn(0, -1, 1, 1, 0);
                turn(-1, 0, 3, 0, 1);
                turn(1, 0, 4, 2, 1);
                turn(0, 1, 2, 1, 2);
                y += 3 * (rh + gap);
                break;
            }
            case FlightScene::Cameras: {
                const bool any = !view.cameras.empty();
                SheetAction prev = act(SheetAction::Camera), next = act(SheetAction::Camera);
                prev.camera = CamerasHit{CamerasHit::Prev, 0}, next.camera = CamerasHit{CamerasHit::Next, 0};
                row({button("PREV", prev, false, !any), button("NEXT", next, false, !any)}, rh);
                if (!any) {
                    say("NO CAMERAS ON THIS VESSEL");
                    break;
                }
                const int count = int(view.cameras.size()), rows = std::min(count, 6);
                const int first = camera_list_first(rows, count, view.camera);
                for (int i = first; i < first + rows && i < count; ++i) {
                    SheetAction a = act(SheetAction::Camera);
                    a.camera = CamerasHit{CamerasHit::Pick, i};
                    row({button(std::to_string(i + 1) + "/" + std::to_string(count) + "  " + view.cameras[size_t(i)], a,
                                i == view.camera)},
                        rh);
                }
                break;
            }
            case FlightScene::Contracts: {
                SheetAction prev = act(SheetAction::Contracts), next = act(SheetAction::Contracts);
                prev.contracts = ContractsHit{ContractsHit::PrevPage, 0}, next.contracts = ContractsHit{ContractsHit::NextPage, 0};
                row({button("PREV PAGE", prev), button("NEXT PAGE", next)}, rh);
                break;
            }
            case FlightScene::Scansat: {
                // The scene's keys in its order (scansatscene.hpp): the map, what it shows, the zoom inset's focus,
                // and an arrow pad that pans the inset (the scene's map and list take a press on the main screen).
                auto sat = [&](ScansatHit::Kind k, int index = 0, int dx = 0, int dy = 0) {
                    SheetAction a = act(SheetAction::Scansat);
                    a.scansat.kind = k, a.scansat.index = index, a.scansat.dx = dx, a.scansat.dy = dy;
                    return a;
                };
                static const char* const types[4] = {"ALTIMETRY", "SLOPE", "BIOME", "VISUAL"};
                static const char* const projections[3] = {"RECT", "KAV-VII", "POLAR"};
                std::vector<SheetButton> r1, r2;
                for (int i = 0; i < 4; ++i) r1.push_back(button(types[i], sat(ScansatHit::Type, i), view.scansat_type == i));
                for (int i = 0; i < 3; ++i)
                    r2.push_back(button(projections[i], sat(ScansatHit::Projection, i), view.scansat_projection == i));
                r2.push_back(button("COLOUR", sat(ScansatHit::Colour), view.scansat_colour));
                row(r1, rh);
                row(r2, rh);
                row({button("TRACK", sat(ScansatHit::Overlay, 0), view.scansat_track),
                     button("SITES", sat(ScansatHit::Overlay, 1), view.scansat_sites),
                     button("WAYPOINTS", sat(ScansatHit::Overlay, 2), view.scansat_waypoints),
                     button(view.scansat_resource_label, sat(ScansatHit::Resource), view.scansat_resource)},
                    rh);
                row({button("< PREV", sat(ScansatHit::Prev)), button("NEXT >", sat(ScansatHit::Next)),
                     button("VESSEL", sat(ScansatHit::Vessel), view.scansat_vessel),
                     button(view.scansat_target ? "CLEAR TARGET" : "SET TARGET", sat(ScansatHit::Target), view.scansat_target)},
                    rh);
                row({button("ZOOM OUT", sat(ScansatHit::ZoomOut)), button("ZOOM IN", sat(ScansatHit::ZoomIn))}, rh);
                const int cell = std::min(rh + 30, (inner - 2 * gap) / 3);
                const int px = area.x + area.w / 2 - (3 * cell + 2 * gap) / 2;
                auto pan = [&](int dx, int dy, int arrow, int col, int line) {
                    SheetButton b = button("", sat(ScansatHit::Pan, 0, dx, dy));
                    b.arrow = arrow;
                    b.r = {px + col * (cell + gap), y + line * (rh + gap), cell, rh};
                    buttons_.push_back(b);
                };
                pan(0, -1, 1, 1, 0);
                pan(-1, 0, 3, 0, 1);
                pan(1, 0, 4, 2, 1);
                pan(0, 1, 2, 1, 2);
                y += 3 * (rh + gap);
                break;
            }
            default:
                say("NO CONTROLS FOR " + strip_scene_title(view.main_scene) + ": SEE SCENES");
                break;
        }
    }
    // Sit the sheet on the strip: everything moves down so its bottom meets the bottom of `area`.
    const int height = y - gap + m;
    const int top = std::max(area.y, area.y + area.h - height);
    const int shift = top - 0;
    title_.y += shift;
    notice_box_.y += notice_.empty() ? 0 : shift;
    for (SheetButton& b : buttons_) b.r.y += shift;
    panel_ = {area.x, top, area.w, std::min(height, area.h)};
}

SheetAction TouchSheet::hit(int x, int y) const {
    SheetAction none;
    if (!open_) return none;
    if (!panel_.contains(x, y)) {
        none.kind = SheetAction::Close;
        return none;
    }
    for (const SheetButton& b : buttons_)
        if (b.r.contains(x, y)) return b.dim ? none : b.action;
    return none;
}

namespace {

void fit_label(Canvas& c, const std::string& s, const Box& r, double px, Color ink) {
    float units = float(px / c.u);
    for (int i = 0; i < 8 && c.text_width(c.font(units, true), s) > r.w * .9; ++i) units *= .9f;
    c.text(s, units, ink, r.x + r.w / 2.0, r.y + r.h / 2.0, Anchor::Center);
}

}  // namespace

void paint_touch_sheet(Canvas& c, const TouchSheet& sheet, const ChromeStyle& st) {
    if (!sheet.is_open()) return;
    std::optional<TypefaceScope> face;
    if (!st.face.empty()) face.emplace(c, st.face);
    if (st.painter) {
        st.painter->sheet(c, sheet, st);
        return;
    }
    const Box& a = sheet.area();
    const Box& p = sheet.panel();
    // The cockpit above stays visible but dimmed: a press there only closes the sheet.
    if (p.y > a.y) c.fill_rect(float(a.x), float(a.y), float(a.w), float(p.y - a.y), {0, 0, 0, 150});
    c.fill_rect(float(p.x), float(p.y), float(p.w), float(p.h), st.bg);
    c.fill_rect(float(p.x), float(p.y), float(p.w), 3, st.accent);
    c.layout_box({Canvas::LayoutBox::Cover, Rect(a.x, a.y, a.w, a.h), {}, {}, ""});
    const Box& t = sheet.title();
    {
        const Rect band(t.x, t.y, t.w, t.h);
        Canvas::Owned own(c, {Canvas::LayoutBox::Frame, Rect(p.x, p.y, p.w, p.h), band, band, sheet.title_text()});
        c.text(sheet.title_text(), float(t.h * .55 / c.u), st.label, t.x, t.y + t.h / 2.0, Anchor::MidLeft);
    }
    for (const SheetButton& b : sheet.buttons()) {
        const Rect r(b.r.x, b.r.y, b.r.w, b.r.h);
        Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, b.label});
        const float radius = float(r.h) * .14f;
        c.rounded_rect(r, radius, b.lit ? st.accent : st.frame);
        if (!b.lit) c.rounded_rect(r.inflate(-4, -4), radius - 2, st.panel);
        const Color ink = b.lit ? st.accent_ink : b.dim ? st.muted : st.value;
        if (b.arrow) {
            const float s = float(r.h) * .24f, cx = float(r.centerx()), cy = float(r.centery());
            switch (b.arrow) {
                case 1: c.polygon({{cx, cy - s}, {cx + s, cy + s * .7f}, {cx - s, cy + s * .7f}}, ink); break;
                case 2: c.polygon({{cx - s, cy - s * .7f}, {cx + s, cy - s * .7f}, {cx, cy + s}}, ink); break;
                case 3: c.polygon({{cx - s, cy}, {cx + s * .7f, cy - s}, {cx + s * .7f, cy + s}}, ink); break;
                default: c.polygon({{cx - s * .7f, cy - s}, {cx + s, cy}, {cx - s * .7f, cy + s}}, ink); break;
            }
        } else {
            fit_label(c, b.label, b.r, std::min(r.h * .34, 44.0), ink);
        }
    }
    if (!sheet.notice().empty()) fit_label(c, sheet.notice(), sheet.notice_box(), sheet.notice_box().h * .3, st.label);
}

}  // namespace ksphmi
