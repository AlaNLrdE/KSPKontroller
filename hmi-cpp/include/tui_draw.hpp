// ksptui drawing helpers shared by the scene files (tui_scenes.cpp, tui_orbit.cpp, tui_map.cpp, tui_panels.cpp):
// text helpers, the layout Area (cells relative to the 80x24 / 120x40 layout origin) and its clickable regions.
// Internal to ksptui_lib; scenes draw, they never send anything.
#pragma once

#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cautions.hpp"
#include "model.hpp"
#include "tui_cells.hpp"
#include "tui_control.hpp"
#include "tui_gfx.hpp"
#include "tui_scenes.hpp"

namespace ksphmi::tui {

inline std::string upper(std::string s) {
    for (char& c : s) c = char(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    return s;
}

inline std::string clip(const std::string& s, int n) {
    if (n <= 0) return "";
    std::u32string u = utf8_decode(s);
    if (int(u.size()) <= n) return s;
    u.resize(size_t(n));
    if (n > 1) u.back() = U'~';
    std::string out;
    for (char32_t c : u) utf8_append(out, c);
    return out;
}

inline std::string pad(const std::string& s, int n) {
    const int w = text_width(s);
    return w >= n ? clip(s, n) : s + std::string(size_t(n - w), ' ');
}

/// "2265.4 m/s" -> {"2265.4", "m/s"}.
inline std::pair<std::string, std::string> split_unit(const std::string& s) {
    const size_t sp = s.rfind(' ');
    if (sp == std::string::npos) return {s, ""};
    return {s.substr(0, sp), s.substr(sp + 1)};
}

inline Rgb level_colour(const Theme& t, Level l, Rgb normal) {
    return l == Level::Bad ? t.bad : l == Level::Warn ? t.warn : normal;
}

constexpr int PLUS[5][2] = {{0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
constexpr int CROSS[5][2] = {{0, 0}, {1, 1}, {-1, -1}, {1, -1}, {-1, 1}};

/// Cells relative to a layout origin: scenes are designed for 80x24 or 120x40 and centred in larger terminals.
struct Area {
    Buffer& b;
    int ox, oy;
    Tier tier;
    const Theme& t;
    std::vector<Hit>* hits = nullptr;
    void put(int x, int y, char32_t ch, std::optional<Rgb> fg = {}, std::optional<Rgb> bg = {}, uint8_t a = 0) {
        b.put(ox + x, oy + y, ch, fg, bg, a);
    }
    int text(int x, int y, const std::string& s, std::optional<Rgb> fg = {}, std::optional<Rgb> bg = {}, uint8_t a = 0) {
        return b.text(ox + x, oy + y, s, fg, bg, a) - ox;
    }
    int text_right(int right, int y, const std::string& s, std::optional<Rgb> fg = {}, std::optional<Rgb> bg = {},
                   uint8_t a = 0) {
        return b.text_right(ox + right, oy + y, s, fg, bg, a) - ox;
    }
    void fill(int x, int y, int w, int h, Rgb bg) { b.fill(ox + x, oy + y, w, h, bg); }
    void box(int x, int y, int w, int h, const std::string& title, BoxStyle style = BoxStyle::Round) {
        b.box(ox + x, oy + y, w, h, tier == Tier::T0 ? BoxStyle::Light : style, t.frame, title, t.title);
    }
    void hbar(int x, int y, int w, double frac, Rgb fg) { tui::hbar(b, tier, ox + x, oy + y, w, frac, fg, t.bar); }
    int big(int x, int y, const std::string& s, Rgb fg, int scale) {
        return big_text(b, tier, ox + x, oy + y, s, fg, scale) - ox;
    }
    /// A selected row: a coloured background, or reverse video on the VT100.
    void select(int x, int y, int w) {
        if (tier != Tier::T0) fill(x, y, w, 1, t.sel);
        else
            for (int i = 0; i < w; ++i)
                if (b.inside(ox + x + i, oy + y)) b.at(ox + x + i, oy + y).attr |= REVERSE;
    }
    /// A clickable region that runs command line `action` when clicked.
    void hit(int x, int y, int w, const std::string& action) {
        if (hits && w > 0) hits->push_back({ox + x, oy + y, w, action});
    }
    /// A bar the mouse drags: the program appends the percent under the pointer to `action` ("throttle 40").
    void drag(int x, int y, int w, const std::string& action) {
        if (hits && w > 0) hits->push_back({ox + x, oy + y, w, action, true});
    }
    /// Text that is also a click target; returns the column after it.
    int button(int x, int y, const std::string& s, const std::string& action, std::optional<Rgb> fg = {},
               uint8_t a = 0) {
        const int end = text(x, y, s, fg, std::nullopt, a);
        hit(x, y, end - x, action);
        return end;
    }
};

/// The body of a scene: draws into `a` (layout W x H), reading the snapshot, the View and the interactive state.
struct SceneContext {
    Area& a;
    const Snapshot& s;
    const View& v;
    const Ui& ui;
    int W, H;
    bool compact() const { return W < STD_W; }
};

/// Resource bars (the Snapshot's Systems), one per row; `brief`: two-letter names (tui_scenes.cpp).
void resources(Area& a, int x, int y, int w, int rows, const Snapshot& s, bool brief);
std::string resource_label(const std::string& name, bool brief);
/// The stage list with the current stage selected and the total delta-v under it (tui_scenes.cpp).
void staging(Area& a, int x, int y, int w, int rows, const Snapshot& s);
double total_dv(const Systems& sys);
const Stage* current_stage(const Systems& sys);

/// A neutral, empty Ui (render without a Controller: tests of the read-only scenes).
const Ui& default_ui();

// Scene bodies (tui_orbit.cpp, tui_map.cpp, tui_panels.cpp).
void orbit_scene(SceneContext& c);
void docking_scene(SceneContext& c);
void map_scene(SceneContext& c);
void cockpit_scene(SceneContext& c);
void mechjeb_scene(SceneContext& c);
void contracts_scene(SceneContext& c);
void vessel_scene(SceneContext& c);
void cameras_scene(SceneContext& c);
/// The VAB / SPH ship report and the Tracking Station's fleet (outside flight, when the snapshot has them).
bool facility_scene(SceneContext& c);

/// A picture as characters by brightness (" .:-=+*#%@"): the VT100 form of half-block pictures.
void ascii_picture(Area& a, int x, int y, const Image& img);
/// A picture at the tier: half blocks (dithered by convert() at T1), brightness characters at T0.
void picture(Area& a, int x, int y, const Image& img);

}  // namespace ksphmi::tui
