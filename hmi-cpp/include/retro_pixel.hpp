// The pixel variants of the retro skins (owner, 2026-12-06): today `bit8` ("8-BIT"); `bit16` is planned and plugs
// in here with its own PixelStyle (3 px logical pixel, colour ramps with ordered dither, bevelled windows).
//
// The pixel pipeline (shared by every pixel variant):
//  * the whole screen is drawn on a logical canvas of W / s x H / s pixels (Canvas::set_pixels; s = 4 for bit8) and
//    copied to the screen with nearest-neighbour by exactly s, once per frame (Canvas::present_pixels). Layouts run
//    unchanged because the canvas unit u is divided by s as well; hit boxes are the logical rects times s (a point
//    of the real screen is divided by Canvas::pixels() before any hit test);
//  * every colour drawn through the canvas is replaced by the nearest colour of the variant's palette, nothing is
//    blended or feathered, primitives are drawn on whole pixels (Canvas::Retro::flat), textures are blocked unless
//    their pixels were made by this file (Canvas::RetroTextures);
//  * lettering comes from our own bitmap faces (pixfont.hpp) behind Canvas::font / text / text_width, so every
//    fitter keeps working: the 5x7 face at 1x / 2x / 3x, and the 3x5 tiny face for what does not fit at 5x7.
//
// bit8's look and rules (approved design, proposals/retro-skins "2 - 8-bit"): an 8-bit home-console era look in an
// ORIGINAL style (no logo, character, sprite, screen layout, font or hardware palette of any console or game); a
// flat palette of 15 colours; no anti-aliasing, gradients, in-between colours, glow or CRT overlay; decision D5: no
// real 3D and no photographs (NavBall and planets are two-tone pixel discs, VESSEL is the wire schematic, camera
// feeds are four grey-green steps with an ordered dither).
//
// Its controls are its own (owner, 2026-12-06), not the other skins' keys with a new stroke: windows are dialog
// boxes with a tile border, choices are menu entries with a blinking arrow cursor, switches are ON / OFF word
// pairs with the active word shown by palette swap, guards are a striped LOCK tile that flips to the key, meters
// are rows of blocks, action groups are numbered tile slots, the touch status bar is a score line (label over
// value) and the strip's previous / next are chunky arrow sprites.
#pragma once

#include <SDL.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "controlstrip.hpp"
#include "model.hpp"
#include "navmath.hpp"
#include "netinfo.hpp"
#include "retroskin.hpp"
#include "touchsheet.hpp"
#include "touchstatus.hpp"

namespace ksphmi {

class Display;

/// A pixel variant's colours by role, its pixel size and its palette (every colour it may put on screen).
struct PixelStyle {
    int scale = 4;  ///< screen pixels per logical pixel
    Color black, ink, edge, dim, key, good, caution, warning, accent, sky_line, sea, land, ground, ground_line, planned;
    const Color* palette = nullptr;
    int colors = 0;
};
/// bit8: #000000, #FCFCFC ink, #BCBCBC edge, #7C7C7C dim (and stale values), #202848 key, #58D854 good, #F8B800
/// caution and titles, #E43418 warning, #3CBCFC accent / sky, #0070EC sky lines, #0058F8 sea, #00A844 land, #AC6418
/// ground, #7C3C00 ground lines, #B894FC planned.
const PixelStyle& pixel_style(RetroVariant v);
inline bool is_pixel_variant(RetroVariant v) { return v != RetroVariant::Terminal; }
/// Screen pixels per logical pixel for a skin name: 4 for "bit8", 1 for every skin without the pixel pipeline.
int pixel_scale_of(const std::string& skin);
/// The pixel size a screen of w x h really gets: the skin's own (4) when the logical canvas is big enough for the
/// layouts, else 3 or 2. Rule: a landscape screen (w > h) needs a logical height of at least 360 pixels, a portrait
/// one a logical width of at least 270 (the touch screen, 1080 / 4). So 2520x1680 and both Pi screens draw at 4,
/// 1920x1080 and 1600x1200 at 3, 1280x800 at 2. 1 for every skin without the pixel pipeline.
inline constexpr int PIXEL_MIN_LANDSCAPE_H = 360, PIXEL_MIN_PORTRAIT_W = 270;
int pixel_scale_of(const std::string& skin, int w, int h);
/// The Canvas guard of a pixel variant (flat palette, bitmap faces, whole-pixel primitives, the globe hook).
Canvas::Retro pixel_guard(RetroVariant v);

namespace pixel {
/// A sprite from rows of characters: '#' (or '1') is a dot in `ink`, anything else is clear. Centred on (cx, cy),
/// `scale` logical pixels a dot; `outline` first lays the same dots one pixel fatter in that colour.
void sprite(Canvas& c, const char* const* rows, int count, double cx, double cy, Color ink, int scale = 1,
            std::optional<Color> outline = std::nullopt);
template <int N>
void sprite(Canvas& c, const char* const (&rows)[N], double cx, double cy, Color ink, int scale = 1,
            std::optional<Color> outline = std::nullopt) {
    sprite(c, rows, N, cx, cy, ink, scale, outline);
}
/// A two-tone sprite globe: synthetic continents (value noise on the sphere, never game art) in the body's two
/// palette colours, a one-step night side with a checker terminator, turned `spin` degrees.
void globe(Canvas& c, const PixelStyle& st, double cx, double cy, double radius, const std::string& body, double spin);
/// The NavBall as a two-tone pixel disc, computed per logical pixel from the attitude: sky / ground with darker
/// grid lines every 10 degrees of pitch and 30 of heading, a white horizon, N E S W on it.
void navball_disc(Canvas& c, const PixelStyle& st, double cx, double cy, double radius, const Basis& axes);
/// NavBall markers as sprites ("prograde" ... "maneuver", and "level" for the fixed boresight).
void navball_symbol(Canvas& c, const PixelStyle& st, const std::string& kind, Color ink, float x, float y);
/// A camera frame reduced to four grey-green steps with a 4x4 ordered dither, resampled to dw x dh logical pixels.
void feed(const PixelStyle& st, const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh);
/// A horizontal block meter in `r`: `cells` blocks, `lit` of them in `ink`, the rest in the key colour.
void meter(Canvas& c, const PixelStyle& st, const Rect& r, double fraction, Color ink, bool art, bool vertical = false);
/// Diagonal stripes of `a` and `b`, three pixels wide, over `r`.
void stripes(Canvas& c, const Rect& r, Color a, Color b);
/// A dialog-box window: a white rule and a grey inner rule with notched corners, the title in the top rule.
void window(Canvas& c, const PixelStyle& st, const Rect& r, const std::string& title);
/// The blinking menu cursor (an arrow sprite) with its tip at (x, cy); shown for the first 0.6 s of every second.
void cursor(Canvas& c, const PixelStyle& st, double x, double cy, double now, Color ink);
/// The short form of a key legend that does not fit its key even in the tiny face: a whole word or a standard
/// abbreviation ("STOWED" -> "STOW", "ANTENNA" -> "ANT"), never a cut word with dots. `s` itself when the table has
/// none (compared without case).
std::string short_legend(const std::string& s);
}  // namespace pixel

/// The shared compositions' materials in a pixel variant.
class PixelPainter : public CockpitPainter {
public:
    explicit PixelPainter(RetroVariant v, double now = 0) : st_(pixel_style(v)), now_(now) {}
    Color ink() const override { return st_.ink; }
    Color dim_ink() const override { return st_.dim; }
    Color lit_ink() const override { return st_.black; }
    Color unlit_ink() const override { return st_.edge; }
    Color veil_ink() const override { return st_.dim; }
    Color lamp_color(Lamp l) const override;
    Color well() const override { return st_.black; }
    Color key_fill() const override { return st_.key; }
    Color key_ink() const override { return st_.edge; }
    Color plate_ink() const override { return st_.ink; }
    Color value_ink() const override { return st_.ink; }
    Color plan_ink() const override { return st_.planned; }
    Color ribbon_fill() const override { return st_.black; }
    void frame(Canvas& c, const Rect& r, const std::string& title) override;
    void text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a,
              double room = 0) override;
    int measure(Canvas& c, const std::string& s, float units) override;
    void lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override;
    float lamp_units(Canvas& c, const Rect& r, const std::string& legend) override;
    void lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art) override;
    void readout(Canvas& c, const Rect& r, const std::string& pattern, const std::string& text, bool art) override;
    void keycap(Canvas& c, const Rect& r, const std::string& key) override;
    void bar(Canvas& c, const Rect& r, double fraction, bool art) override;
    void guard(Canvas& c, const Rect& r, bool open) override;
    void veil(Canvas& c, const Rect& r) override;
    void feedback(Canvas& c, const Rect& r, CockpitInput::Feedback f, double now) override;
    // The controls redrawn whole in the skin's idiom (cockpit.hpp "whole-control hooks").
    void sas_mode(Canvas& c, const Rect& r, int index, const std::string& legend, Lamp lit, bool art) override;
    void choice(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override;
    void group_key(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override;
    bool guard_cover(Canvas& c, const Rect& r, const std::string& legend, Lamp lit) override;
    bool vessel_3d() const override { return false; }  // D5
    // main's whole-control hooks (terminal controls redesign), in the pixel idiom.
    bool module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                    const std::string& summary, bool home, bool shown, int run, bool art) override;
    bool badge(Canvas& c, const Rect& r, const std::string& word, Lamp lit) override;
    bool meter(Canvas& c, const Rect& r, double fraction) override;

    /// A tile key: unlit the key colour with a grey rim and a light legend; lit a palette swap to `fill` with a
    /// white rim and a black legend. The legend is 5x7, or the tiny face when it does not fit.
    void tile(Canvas& c, const Rect& r, const std::string& legend, std::optional<Color> fill, bool mark = false,
              bool warning = false);

private:
    const PixelStyle& st_;
    double now_;
};

/// The screens of a pixel variant (RetroSkin::draw hands over to it): header, INSTRUMENTS, the waiting screens,
/// facilities and the editor are its own; every other scene is a shared composition through PixelPainter.
class PixelSkin {
public:
    PixelSkin(Display& display, RetroVariant variant);
    ~PixelSkin();
    PixelSkin(const PixelSkin&) = delete;
    PixelSkin& operator=(const PixelSkin&) = delete;
    void draw(const Snapshot& s, double now);
    int builds = 0;  ///< how often the static art was rebuilt

private:
    void build(const Snapshot& s, const std::string& key);
    void paint(Canvas& c, bool art, const Snapshot& s, double now);
    void header(Canvas& c, bool art, const Snapshot& s, double now);
    void flight(Canvas& c, bool art, const Snapshot& s, double now);
    void waiting(Canvas& c, bool art, const Snapshot& s, double now);
    void facility(Canvas& c, bool art, const Snapshot& s);
    void editor(Canvas& c, bool art, const Snapshot& s);
    void construction(Canvas& c, bool art, const Snapshot& s);
    void orbit(Canvas& c, const Rect& r, const Snapshot& s);
    void orbit_style(Canvas& c, const Snapshot& s);
    void events(Canvas& c, bool art, const Rect& r, const Snapshot& s);
    void staging(Canvas& c, bool art, const Rect& r, const Snapshot& s);

    Display& d_;
    RetroVariant variant_;
    const PixelStyle& st_;
    double now_ = 0;
    SDL_Texture* panel_ = nullptr;
    std::string key_;
    double failed_at_ = -1e9;
    std::string failed_key_;
    NetInfo net_;
};

// The touch chrome in a pixel variant, painted on the overlay's logical canvas (Canvas::set_pixels): every box of
// the real layout divided by the pixel size, so the hit boxes stay the real ones.
void paint_pixel_strip(Canvas& c, const ControlStrip& strip, const StripView& view, RetroVariant v);
void paint_pixel_status(Canvas& c, const Box& bar, const TouchStatus& st, RetroVariant v);
void paint_pixel_sheet(Canvas& c, const TouchSheet& sheet, RetroVariant v);
/// The three painters above as ChromeStyle::painter (chrome_style sets it): the shared chrome entry points paint a
/// pixel variant's chrome, the caller only selects the logical canvas before and presents it after.
const ChromePainter* pixel_chrome(RetroVariant v);

}  // namespace ksphmi
