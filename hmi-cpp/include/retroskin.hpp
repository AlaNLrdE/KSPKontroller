// The "retro" instrument skins (owner, 2026-12-06): one class with a variant, as GameSkin has two and ApolloSkin two.
// Terminal is a green phosphor console of lettering and stroked lines on black; Bit8 (retro_pixel.hpp) and Bit16
// (retro_bit16.hpp) are pixel skins on a small logical canvas with their own palette, painter materials and faces;
// nothing else in the HMI needs to know more than is_retro_skin() and retro_variant().
//
// Terminal's rules (approved design, /Users/alan/Claude_Designs/proposals/retro-skins on the Mac):
//  * strictly ONE hue (decision D1): meaning is carried by five brightness steps over the background (RetroPalette);
//    cautions and warnings are the brightest step with a double border, the outlined caution mark and a 1 Hz blink
//    for warnings; planned (maneuver) items are dashed in the VALUE step;
//  * nothing is filled except in the background colour (to clear behind a title or a popup);
//  * capitals, one typeface (retro_font);
//  * CRT effects (decision D2, [display] crt_effects): scanlines and vignette are ONE static overlay texture blitted
//    last, glow is baked once into the cached static art, live polylines get a two-pass halo. No per-frame blur;
//  * glyph flicker ([display] glyph_flicker): now and then one to three letters of the cached art's captions and
//    titles show a katakana glyph for 80-150 ms, in the letter's own cell; never live values, cautions or keys;
//  * code rain on the waiting screens: columns of our own bitmap glyphs behind the link texts.
//
// The one-hue and no-fill rules are enforced below every painter by Canvas::retro (canvas.hpp), which Display sets
// while a retro skin is shown: shared compositions and Display's own drawing cannot break them.
#pragma once

#include <SDL.h>

#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"
#include "netinfo.hpp"

namespace ksphmi {

class Display;

class PixelSkin;  // retro_pixel.hpp: the pixel variants' own screens
class Bit16Skin;  // retro_bit16.hpp

enum class RetroVariant { Terminal, Bit8, Bit16 };
/// The variant a skin name selects ("terminal", "bit8", "bit16"), nullopt for every other skin.
std::optional<RetroVariant> retro_variant(const std::string& skin);
inline bool is_retro_skin(const std::string& skin) { return retro_variant(skin).has_value(); }
const char* retro_skin_name(RetroVariant v);

/// A variant's brightness ramp. Terminal: BG #010602, FAINT #0E3A1A (unlit rims, grid; never text), DIM #259040
/// (captions, frames; 5.0:1 on BG), INK #40DC60 (legends, lines), VALUE #96FFA0 (live values), HOT #DCFFD7 (lit
/// lamps, needles, cautions and warnings); `stale` is the dim value colour of stale telemetry.
struct RetroPalette {
    Color bg, faint, dim, ink, value, hot, stale;
};
const RetroPalette& retro_palette(RetroVariant v);
/// The Canvas guard for a variant (Canvas::retro): terminal's one-hue ramp, or a pixel variant's flat palette
/// (retro_pixel.hpp pixel_guard).
std::optional<Canvas::Retro> retro_guard(const std::string& skin);
/// The variant's typeface file. Terminal: $KSPHMI_RETRO_FONT when set, else assets/fonts/terminal.ttf when someone
/// dropped one in, else the bundled IBM Plex Mono SemiBold (OFL), else Chakra Petch SemiBold.
std::string retro_font(RetroVariant v);

/// A wire globe: outline, parallels every 30 degrees and meridians every 30 degrees as polylines, turned `spin`
/// degrees about its axis, the axis tilted `tilt` degrees towards the viewer. Outline in `rim`, net in `net`.
void retro_wire_globe(Canvas& c, double cx, double cy, double radius, double spin, double tilt, Color rim, Color net,
                      Color bg);

/// Our own bitmap glyphs (original artwork drawn for this project, 5x7 cells: 46 katakana in the plain half-width
/// style, the digits and a few symbols; no font file and no third-party glyph set).
namespace retro_glyphs {
constexpr int W = 5, H = 7;
int count();
int katakana();  ///< the first katakana() glyphs are the kana
/// Row `y` of glyph `i`: bit 4 is the leftmost pixel.
uint8_t row(int i, int y);
}  // namespace retro_glyphs

/// One character of the cached art showing another glyph for a moment (RetroSkin::flicker_cells).
struct FlickerCell {
    Rect cell;        ///< the letter's own cell: its advance wide, the text's height tall
    std::string run;  ///< the text it belongs to
    size_t index = 0; ///< which character of it
    int glyph = 0;    ///< retro_glyphs index
    Color ink;
};

/// The shared compositions' materials in a retro variant (paint_cockpit, paint_mechjeb, the scene compositions,
/// the touch panel, popups).
class RetroPainter : public CockpitPainter {
public:
    explicit RetroPainter(RetroVariant v, double now = 0) : pal_(retro_palette(v)), now_(now), variant_(v) {}
    bool cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& view) override;  // retro_terminal.cpp
    bool module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                    const std::string& summary, bool home, bool shown, int run, bool art) override;
    bool badge(Canvas& c, const Rect& r, const std::string& word, Lamp lit) override;
    bool meter(Canvas& c, const Rect& r, double fraction) override;
    bool terminal() const { return variant_ == RetroVariant::Terminal; }
    Color ink() const override { return pal_.ink; }
    Color dim_ink() const override { return pal_.dim; }
    Color lit_ink() const override { return pal_.hot; }
    Color unlit_ink() const override { return pal_.dim; }
    Color veil_ink() const override { return pal_.dim; }
    Color lamp_color(Lamp l) const override { return l == Lamp::Off ? pal_.faint : pal_.hot; }
    Color well() const override { return pal_.bg; }
    Color key_fill() const override { return pal_.bg; }
    Color key_ink() const override { return pal_.dim; }
    Color plate_ink() const override { return pal_.ink; }
    Color value_ink() const override { return pal_.value; }
    Color plan_ink() const override { return pal_.value; }
    Color ribbon_fill() const override { return pal_.bg; }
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
    /// Live text is laid on a background-coloured cover (the waiting screens' code rain runs behind it).
    bool cover_text = false;

private:
    const RetroPalette& pal_;
    double now_;
    RetroVariant variant_;
};

class RetroSkin {
public:
    RetroSkin(Display& display, RetroVariant variant);
    ~RetroSkin();
    RetroSkin(const RetroSkin&) = delete;
    RetroSkin& operator=(const RetroSkin&) = delete;
    void draw(const Snapshot& s, double now);
    /// The CRT overlay (scanlines and vignette, one static texture per screen size) over `area` of the frame: Display
    /// blits it last, after its own tags and badges, and again over the NavBall square of a NavBall-only frame.
    void overlay(Canvas& c, const Rect& area);
    /// How often the static panel art was rebuilt (tests: once per screen kind, not per frame).
    int builds = 0;
    RetroVariant variant() const { return variant_; }

    /// Glyph flicker: the characters swapped at `now`, at most three, each from the cached art's captions, titles
    /// and static labels (never a key's legend, a figure or anything the live pass draws). Deterministic in `now`.
    std::vector<FlickerCell> flicker_cells(double now) const;
    /// A number that changes exactly when flicker_cells() does: the frame loop redraws on its change only.
    uint64_t flicker_stamp(double now) const;
    bool flicker = true;  ///< [display] glyph_flicker, and off for --screenshot
    bool crt = true;      ///< [display] crt_effects
    /// The code rain's lit cells in the last waiting frame (tests; 0 on any other screen).
    int rain_cells() const { return rain_cells_; }
    /// Most lit cells the rain draws in a frame (the Pi's software renderer: about 0.9 k px each, blended 1:1).
    static constexpr int RAIN_CELL_CAP = 700;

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
    void rain(Canvas& c, double now);
    void draw_flicker(Canvas& c, double now);
    SDL_Texture* glyph_atlas(Canvas& c, int scale);
    void bake_glow(SDL_Surface* surface) const;

    Display& d_;
    RetroVariant variant_;
    const RetroPalette& pal_;
    double now_ = 0;
    SDL_Texture* panel_ = nullptr;
    std::string key_;
    double failed_at_ = -1e9;
    std::string failed_key_;
    NetInfo net_;
    std::unique_ptr<PixelSkin> pixel_;  // Bit8: every screen is PixelSkin's
    std::unique_ptr<Bit16Skin> bit16_;  // Bit16: every screen is Bit16Skin's
    // CRT overlay
    SDL_Texture* overlay_ = nullptr;
    int overlay_w_ = 0, overlay_h_ = 0;
    // glyph atlas: count() glyphs across, one row per ramp step (hot, value, ink, dim, faint), at `scale` px a dot
    SDL_Texture* atlas_ = nullptr;
    int atlas_scale_ = 0;
    // the cached art's lettering (flicker candidates) and the cells the rain keeps out of
    struct Run {
        std::string text, face;
        Rect r;
        int px = 0;
        Color ink;
        std::vector<int> edge;  ///< x of each character's left edge from r.x, and the text's end
    };
    std::vector<Run> runs_;
    std::vector<Rect> art_text_;
    std::vector<Rect> live_text_;  ///< the last raining frame's live texts (and wells): the rain keeps out
    int rain_cells_ = 0;
};

}  // namespace ksphmi
