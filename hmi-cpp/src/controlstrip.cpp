#include "controlstrip.hpp"

#include <algorithm>
#include <cctype>
#include <optional>

#include "steampunk.hpp"
#include "theme.hpp"

namespace ksphmi {

std::string strip_scene_title(FlightScene s) {
    if (s == FlightScene::Map) return "MAP VIEW";
    std::string t = flight_scene_name(s);
    if (s == FlightScene::MechJeb) return "MECHJEB";
    for (char& ch : t) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return t;
}

namespace {

/// Text `px` pixels tall in a box, shrunk until it fits the width.
void label(Canvas& c, const std::string& s, const Rect& r, double px, Color ink) {
    Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, s});
    float units = float(px / c.u);
    for (int i = 0; i < 6 && c.text_width(c.font(units), s) > r.w * .9; ++i) units *= .88f;
    c.text(s, units, ink, r.centerx(), r.centery(), Anchor::Center);
}

void button(Canvas& c, const Rect& r, bool lit, const ChromeStyle& st) {
    const float radius = float(r.h) * .14f;
    c.rounded_rect(r, radius, lit ? st.accent : st.frame);
    if (!lit) c.rounded_rect(r.inflate(-4, -4), radius - 2, st.panel);
}

}  // namespace

void paint_control_strip(Canvas& c, const ControlStrip& strip, const StripView& view, const ChromeStyle& st) {
    std::optional<TypefaceScope> face;
    if (!st.face.empty()) face.emplace(c, st.face);
    c.set_blend(SDL_BLENDMODE_NONE);  // the overlay starts transparent: paint replaces, alpha included
    c.fill_rect(0, 0, float(c.w), float(c.h), {0, 0, 0, 0});
    c.set_blend(SDL_BLENDMODE_BLEND);
    if (st.painter) {
        st.painter->strip(c, strip, view, st);
        return;
    }
    const Rect bar = to_rect(strip.strip());
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), st.bg);
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w), 3, st.rule);
    using B = ControlStrip::Button;
    const Rect prev = to_rect(strip.button(B::Prev)), next = to_rect(strip.button(B::Next));
    const Rect name = to_rect(strip.button(B::Name));
    const Rect cockpit = to_rect(strip.button(B::Cockpit)), mechjeb = to_rect(strip.button(B::MechJeb));
    const double text_px = prev.h * .34;
    auto arrow = [&](const Rect& r, bool left) {
        button(c, r, false, st);
        const float s = float(r.h) * .22f, cx = float(r.centerx()), cy = float(r.centery()), d = left ? 1.0f : -1.0f;
        c.polygon({{cx - d * s, cy}, {cx + d * s * .8f, cy - s}, {cx + d * s * .8f, cy + s}}, st.value);
    };
    arrow(prev, true);
    arrow(next, false);
    button(c, name, strip.picker_open(), st);
    const Color name_ink = strip.picker_open() ? st.accent_ink : st.value;
    const int caret = int(name.h * .3);
    label(c, strip_scene_title(view.main_scene), Rect(name.x, name.y, name.w - caret, name.h), text_px, name_ink);
    {
        const float s = float(caret) * .3f, cx = float(name.right() - caret * .8), cy = float(name.centery());
        c.polygon({{cx - s, cy - s * .5f}, {cx + s, cy - s * .5f}, {cx, cy + s * .6f}}, name_ink);
    }
    const bool on_cockpit = view.touch_scene == FlightScene::Cockpit, on_mechjeb = view.touch_scene == FlightScene::MechJeb;
    button(c, cockpit, on_cockpit, st);
    label(c, "COCKPIT", cockpit, text_px, on_cockpit ? st.accent_ink : st.value);
    button(c, mechjeb, on_mechjeb, st);
    label(c, "MECHJEB", mechjeb, text_px, on_mechjeb ? st.accent_ink : st.value);
    if (!strip.picker_open()) return;
    // The picker: the touch screen's scene dimmed, one row per main-screen scene just above the strip.
    const Rect area = to_rect(strip.picker());
    c.fill_rect(float(area.x), float(area.y), float(area.w), float(area.h), {0, 0, 0, 190});
    c.layout_box({Canvas::LayoutBox::Cover, area, {}, {}, ""});
    const auto& rows = strip.rows();
    const auto& scenes = strip.scenes();
    for (size_t i = 0; i < rows.size(); ++i) {
        const Rect r = to_rect(rows[i]).inflate(0, -6);
        const bool current = scenes[i] == view.main_scene;
        button(c, r, current, st);
        label(c, strip_scene_title(scenes[i]), r, std::min(text_px, r.h * .45), current ? st.accent_ink : st.value);
    }
}

}  // namespace ksphmi
