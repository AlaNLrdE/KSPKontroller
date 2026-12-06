// bit16 ("16-BIT", owner, 2026-12-06): the third retro skin, a pixel variant on the pipeline of retro_pixel.hpp
// (logical canvas, nearest-neighbour upscale, flat palette guard, bitmap faces).
//
// Look and rules (approved design, proposals/retro-skins "3 - 16-bit"): a 16-bit home-console era look in an
// ORIGINAL style (no logo, character, sprite, screen layout, font or hardware palette of any console or game).
//  * Logical pixel 3x3 on the Pi's portrait screens (560x840 and 360x640); pixel_scale_of() gives smaller screens a
//    smaller pixel by the same rule as bit8, so bit16 is never coarser than bit8 on the same screen.
//  * Colour: named ramps of 4-6 steps, all in one palette table (bit16::palette(), 63 colours), light from the upper
//    left. Between two NEIGHBOURING steps of one ramp a 4x4 ordered (Bayer) dither (bit16::shade); nothing is
//    blended, no smooth alpha gradients. Windows are banded (no dither), keys, bars, gems, dials and spheres are
//    dithered.
//  * Lettering: the 5x7 face where small, and the tall 6x10 face with lower case (pixfont_tall.cpp) for names and
//    prose; every text has a one-pixel dark drop shadow (dark lettering on a lit face a light edge instead):
//    Canvas::Retro::tall / shadow / emboss.
//  * Decision D5: camera feeds are shown, quantised to the ramps with the ordered dither at logical size
//    (bit16::feed). VESSEL stays the schematic (the 3D view is off in every retro skin) and planets are the skin's
//    own lit spheres (synthetic continents, never game art).
//
// Its controls are its own (owner, 2026-12-06), not another skin's keys recoloured: panels are bevelled menu
// windows with a gold title and rule; keys are bevelled ramp pads that sink and light when on; choice lists (SAS
// MODE, speed reference, MechJeb, the scene picker) are menu rows with a gem bullet, a highlight bar and a pointing
// glove cursor; switches are slide switches (the knob runs to the lit end of its track); action groups are item
// slots holding a gem that lights with a dithered glow; readouts are inset wells; meters are ramp-filled bars with
// a highlight line and, for resources, round shaded dials; guards are bevelled hazard covers with a padlock;
// staging is an equipment list; the touch status bar is a party/status window with orb lamps; the control strip
// has large pads with shaded arrow sprites; the waiting screens are a title screen (parallax starfield, a planet's
// limb, a sprite rocket, a blinking prompt).
#pragma once

#include <SDL.h>

#include <memory>
#include <optional>
#include <string>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"
#include "navmath.hpp"
#include "netinfo.hpp"
#include "retro_pixel.hpp"
#include "retroskin.hpp"
#include "touchstatus.hpp"

namespace ksphmi {

class Display;

namespace bit16 {
/// A colour ramp: `n` steps of the palette from light (0) to dark (n - 1).
struct Ramp {
    Color step[6];
    int n = 0;
};
enum class RampId { Window, Key, Sky, Ground, Sea, Land, Good, Caution, Warning, Accent, Metal, Violet };
const Ramp& ramp(RampId id);
/// The ramp colour at `t` (0 the lightest step, 1 the darkest) for the pixel (x, y): a whole step on its plateau,
/// and the 4x4 ordered dither with the NEXT step in between. Never any other colour.
Color shade(const Ramp& r, double t, int x, int y);
/// The palette table: every colour the skin may put on screen.
const Color* palette();
int palette_size();
/// The colours by role (PixelStyle), the Canvas guard and the touch chrome of the skin.
const PixelStyle& style();
Canvas::Retro guard();
const ChromePainter* chrome();
/// A camera frame on the skin's ramps (grey, blue, green and brown by the pixel's hue, the step by its brightness,
/// ordered dither between neighbouring steps), resampled to dw x dh logical pixels (decision D5).
void feed(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh);
/// The NavBall as a lit, dithered sphere computed per logical pixel from the attitude (a lookup for the latitude,
/// no per-pixel trigonometry beyond one arctangent approximation), into `argb` of (2 * radius + 1)^2 pixels
/// (0 outside the disc).
void navball_pixels(int radius, const Basis& axes, uint32_t* argb);
}  // namespace bit16

/// The shared compositions' materials in bit16.
class Bit16Painter : public CockpitPainter {
public:
    explicit Bit16Painter(double now = 0) : st_(bit16::style()), now_(now) {}
    Color ink() const override { return st_.ink; }
    Color dim_ink() const override { return st_.dim; }
    Color lit_ink() const override { return st_.black; }
    Color unlit_ink() const override { return st_.ink; }
    Color veil_ink() const override { return st_.dim; }
    Color lamp_color(Lamp l) const override;
    Color well() const override;
    Color key_fill() const override { return st_.key; }
    Color key_ink() const override { return st_.ink; }
    Color plate_ink() const override { return st_.ink; }
    Color value_ink() const override { return st_.ink; }
    Color plan_ink() const override { return st_.planned; }
    Color ribbon_fill() const override;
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
    void sas_mode(Canvas& c, const Rect& r, int index, const std::string& legend, Lamp lit, bool art) override;
    void choice(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override;
    void group_key(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override;
    bool guard_cover(Canvas& c, const Rect& r, const std::string& legend, Lamp lit) override;
    bool vessel_3d() const override { return false; }  // the 3D view is off in every retro skin (Display)
    bool module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                    const std::string& summary, bool home, bool shown, int run, bool art) override;
    bool badge(Canvas& c, const Rect& r, const std::string& word, Lamp lit) override;
    bool meter(Canvas& c, const Rect& r, double fraction) override;

private:
    const PixelStyle& st_;
    double now_;
};

/// The screens of bit16 (RetroSkin::draw hands over to it): header, INSTRUMENTS, the waiting screens, facilities and
/// the editor are its own; every other scene is a shared composition through Bit16Painter.
class Bit16Skin {
public:
    Bit16Skin(Display& display, RetroVariant variant);
    ~Bit16Skin();
    Bit16Skin(const Bit16Skin&) = delete;
    Bit16Skin& operator=(const Bit16Skin&) = delete;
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

}  // namespace ksphmi
