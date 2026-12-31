// Drawing on an SDL_Renderer: rects, circles, rings, arcs, thick lines and anchored text.
//
// Everything is batched into SDL_RenderGeometry calls: consecutive shapes share one draw call, text comes from a
// per-size glyph atlas (no texture upload per changed string) and the batch is only flushed when the texture or
// the clip changes. With a GPU renderer edges get a one-pixel alpha feather (cheap anti-aliasing); the software
// renderer (fbdev, off-screen frames) skips it to save CPU.
#pragma once
#include <optional>

#include <tuple>

#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ksphmi {

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    bool operator==(const Color& o) const { return r == o.r && g == o.g && b == o.b && a == o.a; }
};

/// Integer rectangle (truncating constructor, C integer halves).
struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    Rect() = default;
    Rect(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}
    static Rect f(double x, double y, double w, double h) {
        return {static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h)};
    }
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    int centerx() const { return x + w / 2; }
    int centery() const { return y + h / 2; }
    Rect inflate(double dx, double dy) const {
        int ix = static_cast<int>(dx), iy = static_cast<int>(dy);
        return {x - ix / 2, y - iy / 2, w + ix, h + iy};
    }
    Rect move(double dx, double dy) const { return {x + static_cast<int>(dx), y + static_cast<int>(dy), w, h}; }
    bool contains(const Rect& o) const {
        return x <= o.x && y <= o.y && right() >= o.right() && bottom() >= o.bottom() && right() > o.x &&
               bottom() > o.y;
    }
    bool collides(const Rect& o) const {
        return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom() && w > 0 && h > 0 && o.w > 0 &&
               o.h > 0;
    }
    Rect clip(const Rect& o) const {
        int l = std::max(x, o.x), t = std::max(y, o.y);
        int r = std::min(right(), o.right()), b = std::min(bottom(), o.bottom());
        if (r <= l || b <= t) return {l, t, 0, 0};
        return {l, t, r - l, b - t};
    }
    bool operator==(const Rect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

struct Pt {
    float x = 0, y = 0;
};

enum class Anchor { TopLeft, TopRight, Center, MidTop, MidLeft, MidRight };

/// Text sizes (style review S-001, owner 2026-12-05). A size in units (1u = screen height / 100) is the nominal
/// size Canvas::font() opens: px = int(size * u), point size = int(0.6875 * px). It is not the font's own line
/// height (TTF_FontHeight is 0.77-0.94 of it) and not the cap height: capitals measure 0.47-0.50 of the size in
/// FreeSans/Arial Bold, Barlow, Roboto and Chakra Petch condensed and Cinzel, 0.40 in Crimson Pro. On the 15"
/// panel 1u = 2.11 mm, so at 1 m a cap of c units subtends 7.25 c arcmin (a size s about 3.5 s arcmin).
/// The five tiers are specified by size, with the cap height each must reach (checked by the render test
/// type_ramp_cap_heights_meet_their_targets).
struct TypeTier {
    float size;  ///< units passed to Canvas::text / Canvas::font
    float cap;   ///< target cap height in units
};
namespace type_ramp {
constexpr TypeTier HERO{6.4f, 3.1f};      ///< 1-2 values per scene, 22 arcmin
constexpr TypeTier CRITICAL{4.6f, 2.2f};  ///< values read in a glance (tiles, caution word), 16 arcmin
constexpr TypeTier VALUE{3.4f, 1.65f};    ///< other values, list rows, 12 arcmin
constexpr TypeTier LABEL{2.6f, 1.25f};    ///< labels, panel titles, ribbon, scene indicator, 9 arcmin
constexpr TypeTier CAPTION{2.2f, 1.05f};  ///< units, column headers, sub-lines: the floor for data, 7.6 arcmin
constexpr TypeTier ALL[] = {HERO, CRITICAL, VALUE, LABEL, CAPTION};
}  // namespace type_ramp

/// The smallest text, in units of screen height / 100, for anything that carries a value on INSTRUMENTS (owner
/// 2026-12-05, R-006): ORBIT inset distances and T- times, node data, percentages. Captions may stay smaller.
/// It is the CAPTION tier of the type ramp.
constexpr float VALUE_FLOOR = type_ramp::CAPTION.size;

/// One font size of FreeSansBold with a glyph atlas texture.
class Font {
public:
    Font(SDL_Renderer* renderer, const std::string& path, int px, bool bold);
    /// A bitmap face of the pixel skins (pixfont.hpp; `face` 0 = the 3x5 tiny face, 1 = 5x7, 2 = the tall 6x10 face) at `scale` px a dot:
    /// no TTF, no anti-aliasing, a fixed advance, capitals only, a box for a character the face lacks.
    Font(SDL_Renderer* renderer, int face, int scale);
    ~Font();
    bool bitmap() const { return font_ == nullptr; }
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    struct Glyph {
        SDL_Rect src{0, 0, 0, 0};  ///< in the atlas; w = 0 for an empty glyph (space)
        int advance = 0, xoff = 0;
    };
    const Glyph& glyph(uint32_t codepoint);
    int height() const { return height_; }
    int px() const { return px_; }  ///< the nominal size in pixels (size units * u)
    int kerning(uint32_t previous, uint32_t current) const;
    SDL_Texture* texture() const { return atlas_; }
    TTF_Font* ttf() const { return font_; }

private:
    SDL_Renderer* renderer_;
    TTF_Font* font_ = nullptr;
    SDL_Texture* atlas_ = nullptr;
    int atlas_w_, atlas_h_, pen_x_ = 1, pen_y_ = 1, shelf_h_ = 0, height_ = 0, px_ = 0;
    int face_ = 0, scale_ = 1;  ///< bitmap faces only
    std::map<uint32_t, Glyph> glyphs_;
};

/// Decode UTF-8 into code points (invalid bytes become U+FFFD).
std::vector<uint32_t> utf8_decode(const std::string& s);

/// Path of the TTF font: $KSPHMI_FONT, else FreeSansBold (fonts-freefont-ttf), else DejaVu Sans Bold (on Windows,
/// else Arial Bold from C:/Windows/Fonts).
std::string find_font();

class Canvas {
public:
    /// `antialias`: one-pixel feathered edges (worth it on a GPU renderer only).
    Canvas(SDL_Renderer* renderer, int width, int height, bool antialias, std::string font_path = find_font());
    ~Canvas();

    SDL_Renderer* renderer() const { return renderer_; }
    int w, h;
    double u;  ///< layout unit: 1 % of the screen height (the touch screen's portrait scenes set their own)

    // What the screen this canvas draws is for (docs/hmi.rst "Two displays"); one screen keeps the defaults.
    /// The flight scenes this screen shows, a bit per FlightScene: the ribbon's tabs and INSTRUMENTS' "1/N" counter
    /// list only these (the main screen of two displays leaves out the touch screen's scenes).
    uint32_t scene_mask = 0xFFFFFFFFu;
    /// The touch screen of two displays: flight scenes draw no header and no scene ribbon (its control strip is the
    /// navigation), and COCKPIT / MECHJEB use their portrait layouts when the canvas is taller than wide.
    bool touch_panel = false;
    /// The main screen of two displays drawing a scene with a portrait layout (INSTRUMENTS, GLANCE) on its portrait
    /// canvas, with the main screen's portrait unit (set_main_portrait in cockpit.hpp).
    bool main_portrait = false;
    /// The main screen of two displays (not touchable; the touch screen picks its scene): flight scenes draw no scene
    /// indicator and no ribbon (ribbon_layout(), scene_indicator()), so nothing there takes a click as a scene change.
    bool main_of_two = false;
    /// The HMI's own Ctrl shortcuts work here ([input] hmi_shortcuts and one display): only then are they printed.
    bool shortcut_hints = false;
    /// Copy u and the screen's role (above) from the live canvas into an art canvas of the same size.
    void same_screen_as(const Canvas& o) {
        u = o.u, scene_mask = o.scene_mask, touch_panel = o.touch_panel, main_portrait = o.main_portrait;
        retro = o.retro;
        if (retro) retro->halo = false;  // cached art gets its glow baked in instead
        on_box = o.on_box, on_layout_text = o.on_layout_text;  // layout tests see the cached art too
        main_of_two = o.main_of_two, shortcut_hints = o.shortcut_hints;
    }

    void clear(Color c);
    /// Submit the pending batch (call before present / read-back).
    void flush();

    Rect clip() const { return clip_; }
    void set_clip(const Rect& r);
    /// How untextured shapes meet what is under them: SDL_BLENDMODE_BLEND (the default) or SDL_BLENDMODE_NONE
    /// (replace, alpha included: painting onto a transparent cache texture). Every batch applies it to the renderer
    /// itself, so a blend mode another caller left on the renderer never reaches the Canvas's shapes.
    void set_blend(SDL_BlendMode mode);
    SDL_BlendMode blend() const { return blend_; }

    // Shapes. Coordinates in pixels (floats), colours with alpha.
    /// Draw into `texture` (a SDL_TEXTUREACCESS_TARGET texture), or the screen with nullptr. Flushes the batch
    /// and re-applies the current clip on the new target (SDL keeps one clip per target).
    void set_target(SDL_Texture* texture);
    /// The canvas's own "screen": a render target texture standing for the window (two displays draw each screen's
    /// scene into a texture that is turned and scaled onto the panel), nullptr for the window itself. set_target
    /// (nullptr) then means this texture. Selects it as the target now.
    void set_screen(SDL_Texture* texture);
    SDL_Texture* screen() const { return screen_; }
    /// The pixel pipeline of the pixel skins (retro_pixel.hpp): with `scale` > 1 the canvas becomes a logical canvas
    /// of w / scale x h / scale pixels with u divided the same way, drawn into its own render target without
    /// anti-aliasing; present_pixels() copies it to the real screen with nearest-neighbour by exactly `scale` (a
    /// remainder of the real size stays cleared at the right / bottom edge). Layouts, caches and hit boxes are then
    /// in logical pixels: a point of the real screen is divided by pixels(). 0 or 1 turns it off and restores w, h
    /// and u. False (and off) when the render target cannot be made.
    bool set_pixels(int scale);
    int pixels() const { return pixel_scale_; }
    /// Copy the logical canvas to the real screen (nothing without set_pixels). Call once per finished frame; the
    /// real screen is then the render target (for a read-back or present) until the next set_target(nullptr).
    void present_pixels();
    /// The real screen's size (w and h without set_pixels).
    int real_w() const { return pixel_scale_ > 1 ? real_w_ : w; }
    int real_h() const { return pixel_scale_ > 1 ? real_h_ : h; }
    /// Exact, unclipped copy of `src` in `texture` to `dst` (pixels; use a texture with SDL_BLENDMODE_NONE).
    void blit(SDL_Texture* texture, const Rect& src, const Rect& dst);

    void rect(const Rect& r, Color c);
    void fill_rect(float x, float y, float w, float h, Color c);
    void rounded_rect(const Rect& r, float radius, Color c);
    void circle(float cx, float cy, float radius, Color c);
    /// A ring of `width` pixels whose outer edge is `radius`.
    void ring(float cx, float cy, float radius, float width, Color c);
    void line(Pt a, Pt b, float width, Color c);
    void polyline(const std::vector<Pt>& points, bool closed, float width, Color c);
    /// Filled convex polygon; `feather` adds the anti-aliased edge (off for tiling cells).
    void polygon(const std::vector<Pt>& points, Color c, bool feather = true);
    /// A check mark `h` pixels tall whose left edge is `x`, centred on `cy`: two convex quads (R-005).
    void check_mark(float x, float cy, float h, Color c);
    static float check_mark_width(float h) { return h * 1.15f; }
    /// Filled convex polygon with a colour per point, blended across the triangles (no feathered edge).
    void gradient_polygon(const std::vector<Pt>& points, const std::vector<Color>& colors);
    /// Arc on the square around (cx, cy): thickness inwards, angles counter-clockwise in radians.
    void arc(float cx, float cy, float radius, double start, double stop, float width, Color c);
    /// Raw triangles (positions in pixels, texture coordinates normalised).
    void triangles(SDL_Texture* texture, const SDL_Vertex* vertices, int count_vertices, const int* indices,
                   int count_indices);
    void image(SDL_Texture* texture, float x, float y, float w, float h, Color mod = {255, 255, 255, 255});

    // Text, sized in layout units as display.py: px = max(8, int(size_units * u)).
    /// Switch typeface without discarding other faces' glyph atlases. Returns the previous path.
    std::string use_font(const std::string& path);
    const std::string& font_path() const { return font_path_; }
    Font& font(float size_units, bool bold = false);
    Font& font_px(int px, bool bold = false);
    int text_width(Font& f, const std::string& s);
    /// Extra pixels between the glyphs of `s` (style review S-008): upper-case text (no lower-case letter) gets
    /// +0.08 em up to 2.6u and +0.04 em up to 3.4u, so small bold capitals do not touch; anything else none.
    int tracking(Font& f, const std::vector<uint32_t>& codepoints) const;
    /// Off while a fitter draws a label that would otherwise be shortened: tracking gives way before letters do.
    bool track_caps = true;
    struct NoTracking {
        Canvas& c;
        bool was;
        explicit NoTracking(Canvas& canvas) : c(canvas), was(canvas.track_caps) { c.track_caps = false; }
        ~NoTracking() { c.track_caps = was; }
        NoTracking(const NoTracking&) = delete;
        NoTracking& operator=(const NoTracking&) = delete;
    };
    Rect text(const std::string& s, float size_units, Color c, double x, double y, Anchor a = Anchor::TopLeft);
    /// While alive, text() returns where it would draw and draws nothing (sizes text drawn through a skin hook).
    struct Measure {
        Canvas& c;
        bool was;
        explicit Measure(Canvas& canvas) : c(canvas), was(canvas.measuring_) { c.measuring_ = true; }
        ~Measure() { c.measuring_ = was; }
        Measure(const Measure&) = delete;
        Measure& operator=(const Measure&) = delete;
    };
    /// Called with every text rectangle (layout tests).
    std::function<void(const std::string&, const Rect&)> on_text;
    /// Called with the text of every lit seven-segment readout (seg::draw) and its window (layout tests).
    std::function<void(const std::string&, const Rect&)> on_segments;
    /// Layout tests (tests/test_render.cpp "layout boxes"): a framed group or a key (button, lamp, tab) as a painter
    /// draws it. A frame's contents must stay inside `r` and out of `band` (its title band); its own title stays
    /// inside `label` (or `r`); a key's legend stays inside its face.
    struct LayoutBox {
        /// Cover: an opaque overlay (popup, keypad, sheet) that hides what was drawn under it before.
        enum Kind { Frame, Key, Cover } kind = Frame;
        Rect r;      ///< the frame's outer edge / the key's face
        Rect band;   ///< Frame: the header its contents keep out of (empty: none)
        Rect label;  ///< where its own title / legend must stay (empty: inside r)
        std::string title;
    };
    std::function<void(const LayoutBox&)> on_box;
    /// Every text rectangle with the frame / key lettering it (text_owner, null for free text); copied into art
    /// canvases by same_screen_as, so the cached art's lettering is reported too.
    std::function<void(const std::string&, const Rect&, const LayoutBox*)> on_layout_text;
    /// While a painter letters a frame's title or a key's legend: that box (on_text hooks attribute the text to it).
    const LayoutBox* text_owner = nullptr;
    /// Reports `b` (on_box) and owns the text drawn while alive.
    struct Owned {
        Canvas& c;
        const LayoutBox* was;
        LayoutBox b;
        Owned(Canvas& canvas, LayoutBox box) : c(canvas), was(canvas.text_owner), b(std::move(box)) {
            if (c.on_box && !c.measuring_) c.on_box(b);
            c.text_owner = &b;
        }
        ~Owned() { c.text_owner = was; }
        Owned(const Owned&) = delete;
        Owned& operator=(const Owned&) = delete;
    };
    /// A frame / key without lettering of its own (reported only).
    void layout_box(const LayoutBox& b) {
        if (on_box && !measuring_) on_box(b);
    }
    /// When set, every text drawn is appended with its face, size and ink (the retro skin's cached art: the
    /// lettering its glyph flicker may touch).
    struct TextRun {
        std::string text, face;
        Rect r;
        int px = 0;
        Color ink;
        bool key = false;  ///< lettered while a Key box owned the text (a button's or lamp's legend)
    };
    std::vector<TextRun>* text_runs = nullptr;
    /// When set, every text rectangle drawn is appended (Display: where stale tags may go without covering text).
    std::vector<Rect>* text_log = nullptr;
    /// Stale telemetry (Display, live pass only): text and lit segment digits are drawn in this dim value colour
    /// instead of their own, except warm warning colours (amber and red keep their meaning).
    std::optional<Color> stale_ink;
    Color ink(Color c) const {
        if (!stale_ink || int(c.r) + c.g + c.b < 240) return c;  // dark lettering on light plates stays readable
        if (retro && c == retro->hot) return c;  // the one-hue skins' caution / lit step keeps its meaning
        const bool warning = c.r >= 200 && c.b <= 130 && c.g <= 205;  // amber, orange, red
        return warning ? c : Color{stale_ink->r, stale_ink->g, stale_ink->b, c.a};
    }

    /// The one-hue guard of the retro "terminal" skin (retroskin.hpp; owner decision D1, 2026-12-06). While set,
    /// every colour drawn through this canvas is mapped onto the skin's brightness ramp (the ramp's own colours pass
    /// unchanged) and nothing is filled except in the background colour: a filled rect, circle or polygon becomes
    /// its outline over a background-coloured interior, thin fills (rules, ticks, dots) stay strokes, wide strokes
    /// are thinned. Textures other than glyph atlases are not drawn unless a RetroTextures scope says the texture is
    /// already in the ramp (the skin's cached panel, converted rasters). So shared compositions and Display's own
    /// drawing (ORBIT, VESSEL, MAP VIEW, popups, stale tags, badges) cannot show another hue or a fill in that skin.
    struct Retro {
        Color bg, faint, dim, ink, value, hot;
        /// The pixel variants (bit8; retro_pixel.hpp): a flat palette instead of one hue. Every colour drawn is
        /// replaced by the nearest of `palette` (exactly; nothing translucent is ever blended: a shape under half
        /// alpha is not drawn, anything else is opaque), fills stay fills, primitives are drawn without feathering
        /// on whole pixels (Bresenham lines, scanline discs), and text comes from the bitmap faces (pixfont.hpp)
        /// behind the same font() / text() / text_width() calls. Textures stay blocked as in the one-hue skins.
        bool flat = false;
        /// bit16 (retro_bit16.hpp): the tall 6x10 face with lower case joins the bitmap faces (sizes by pixels, see
        /// Canvas::bitmap_font), text gets a one-pixel `shadow` below right (dark lettering an `emboss` edge
        /// instead), and, while `line_shadow` is set (the skin sets it around ORBIT), lines and polylines too.
        bool tall = false;
        std::optional<Color> shadow, emboss, line_shadow;
        const Color* palette = nullptr;
        int colors = 0;
        Color nearest(Color c) const;
        /// A body drawn as the variant's own sprite globe (MAP VIEW; centre and radius in pixels).
        std::function<void(Canvas&, double cx, double cy, double radius, const std::string& body)> globe;
        /// Live strokes get a wide FAINT stroke under polylines, arcs and rings (the cheap two-pass halo, D2).
        bool halo = false;
        /// The ramp step for a stroke or outline in colour `c` (alpha kept): warm cautions and warnings -> hot,
        /// violet (planned) -> value, else by luminance.
        Color shape(Color c) const;
        /// As shape(), but lettering is never below `dim`; dark lettering (meant for a lit face) is `hot`.
        Color text(Color c) const;
        bool is_bg(Color c) const { return c.r == bg.r && c.g == bg.g && c.b == bg.b; }
    };
    std::optional<Retro> retro;
    /// While alive, textured draws (image, textured triangles) pass the retro guard: the texture is in the ramp.
    struct RetroTextures {
        Canvas& c;
        explicit RetroTextures(Canvas& canvas) : c(canvas) { ++c.retro_textures_; }
        ~RetroTextures() { --c.retro_textures_; }
        RetroTextures(const RetroTextures&) = delete;
        RetroTextures& operator=(const RetroTextures&) = delete;
    };
    /// While alive, shapes are drawn as given (the retro skin's own materials, already in the ramp).
    struct RetroRaw {
        Canvas& c;
        explicit RetroRaw(Canvas& canvas) : c(canvas) { ++c.retro_raw_; }
        ~RetroRaw() { --c.retro_raw_; }
        RetroRaw(const RetroRaw&) = delete;
        RetroRaw& operator=(const RetroRaw&) = delete;
    };

private:
    bool guarded() const { return retro && !retro->flat && retro_raw_ == 0; }
    bool flat() const { return retro && retro->flat; }
    /// Flat palette: `c` becomes its palette colour, opaque; false when the shape is not drawn (under half alpha).
    bool flat_ink(Color& c) const;
    void pixel_rects(const std::vector<SDL_Rect>& rects, Color c);
    void pixel_line(Pt a, Pt b, int thickness, std::vector<SDL_Rect>& out) const;
    Font& bitmap_font(double px);
    SDL_Texture* pixel_tex_ = nullptr;  ///< set_pixels: the logical canvas
    int pixel_scale_ = 1, real_w_ = 0, real_h_ = 0;
    bool real_aa_ = false;
    float retro_stroke() const { return std::max(1.0f, float(int(.13 * u + .5))); }
    int retro_textures_ = 0, retro_raw_ = 0;
    void begin(SDL_Texture* texture, int vertices, int indices);
    int vertex(float x, float y, Color c, float u = 0, float v = 0);
    void tri(int a, int b, int c);
    void feather_edge(Pt a, Pt b, Pt outward, Color c);
    bool outside(float x0, float y0, float x1, float y1) const;
    void copy(SDL_Texture* texture, const SDL_Rect& src, const SDL_FRect& dst, Color mod);

    SDL_Texture* screen_ = nullptr;  ///< set_screen: what set_target(nullptr) selects
    SDL_Renderer* renderer_;
    bool aa_;
    std::string font_path_;
    Rect clip_;
    SDL_Texture* batch_texture_ = nullptr;
    bool batch_opaque_ = true;
    SDL_BlendMode blend_ = SDL_BLENDMODE_BLEND;
    bool measuring_ = false;
    std::vector<SDL_Vertex> vertices_;
    std::vector<int> indices_;
    std::map<std::tuple<std::string, int, bool>, std::unique_ptr<Font>> fonts_;
};

/// ARGB8888 pixels onto a retro ramp in place: each pixel's luminance picks bg, faint, dim, ink, value or hot (the
/// VESSEL wireframe raster, whose colours carry data). Alpha is kept.
void retro_quantise(uint32_t* argb, size_t count, const Canvas::Retro& ramp);
/// A one-bit ordered dither (4x4 Bayer) of `src` into `dst` (both w * h ARGB8888): `on` where the luminance beats
/// the threshold, else `off` (camera feeds, the DESCENT ground map).
void retro_dither(const uint32_t* src, uint32_t* dst, int w, int h, Color on, Color off);

/// The window's (or software surface's) own pixel size, whatever render target is selected. SDL2's
/// SDL_GetRendererOutputSize answers the selected target texture's size instead: measured while a dual screen's
/// scene texture was the target, it turned a 1920x1080 panel into a 1080x608 "window" (Pi, 2026-12-05).
bool window_output_size(SDL_Renderer* renderer, int* w, int* h);

}  // namespace ksphmi
