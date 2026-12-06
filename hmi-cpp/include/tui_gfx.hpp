// ksptui sub-cell graphics and tier conversion (docs/tui.rst "Graphics"): eighth-block bars and sparklines, braille
// plots (2 x 4 dots per cell), half-block pictures (2 pixels per cell), a 3 x 5 big-digit font, 4 x 4 Bayer dithering
// with palette snapping, and the conversion of a drawn buffer to what a tier can show.
#pragma once

#include <array>
#include <map>
#include <string>
#include <vector>

#include "tui_cells.hpp"

namespace ksphmi::tui {

// ------------------------------------------------------------------------------------------------- palettes
/// The 16 ANSI colours as a VGA would show them (the Linux console with our palette).
const std::array<Rgb, 16>& vga16();
/// xterm's 256-colour palette entry `i`.
Rgb xterm_colour(int i);
/// The nearest xterm colour among the cube and the grey ramp (16..255): the first 16 follow the user's profile.
int nearest_xterm(Rgb c);
/// The nearest of the first `count` VGA colours (8: what a Linux console background can be).
int nearest_vga(Rgb c, int count);
/// A colour moved by the 4 x 4 Bayer threshold at pixel (x, y), +-amplitude / 2.
Rgb dither(Rgb c, int x, int y, double amplitude = 56);

// ------------------------------------------------------------------------------------------------- pictures
/// A small RGB picture with transparent pixels.
struct Image {
    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), px(size_t(w_ * h_)), on(size_t(w_ * h_), 0) {}
    int w = 0, h = 0;
    std::vector<Rgb> px;
    std::vector<uint8_t> on;
    void set(int x, int y, Rgb c) {
        if (x >= 0 && y >= 0 && x < w && y < h) px[size_t(y * w + x)] = c, on[size_t(y * w + x)] = 1;
    }
    bool has(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h && on[size_t(y * w + x)]; }
    Rgb get(int x, int y) const { return px[size_t(y * w + x)]; }
};

/// The picture with U+2580 / U+2584 half blocks: one cell is 1 x 2 pixels (top = foreground, bottom = background).
void halfblocks(Buffer& b, int x, int y, const Image& img);

// ------------------------------------------------------------------------------------------------- bars and plots
/// A horizontal gauge `w` cells wide filled to `frac`: 1/8-cell steps (T2/T3), half cells (T1), reverse-video
/// cells and dots (T0).
void hbar(Buffer& b, Tier tier, int x, int y, int w, double frac, Rgb fg, Rgb track);
/// One cell per value, scaled between the values' minimum and maximum (eighth blocks; coarser below T2).
void spark(Buffer& b, Tier tier, int x, int y, const std::vector<double>& values, Rgb fg);

/// Braille dots, 2 x 4 per cell (U+2800..U+28FF). Below T2 each cell becomes one dot character by density.
class Braille {
public:
    Braille(int cells_w, int cells_h) : cw_(cells_w), ch_(cells_h) {}
    int width() const { return cw_ * 2; }
    int height() const { return ch_ * 4; }
    void dot(double px, double py, Rgb colour);
    void line(double x0, double y0, double x1, double y1, Rgb colour, int dash = 0);
    /// Into the blank cells of the buffer from (x, y).
    void blit(Buffer& b, Tier tier, int x, int y) const;

private:
    struct Dots {
        uint8_t bits = 0;
        Rgb colour;
    };
    int cw_, ch_;
    std::map<std::pair<int, int>, Dots> dots_;
};

// ------------------------------------------------------------------------------------------------- big digits
/// Cells a big text takes (1: seven segments, 3 x 3 cells a digit; 2: the 3 x 5 font, two cells a pixel, 5 rows).
int big_width(const std::string& text, int scale);
/// Big text (digits, ",", ".", ":", "+", "-", " "): scale 2 draws background-coloured spaces (gapless in every
/// terminal, reverse video on T0), scale 1 bold seven segments in heavy box drawing (the DEC line set on T0; half
/// blocks leave seams in Terminal.app). Returns the column after it.
int big_text(Buffer& b, Tier tier, int x, int y, const std::string& text, Rgb fg, int scale);

// ------------------------------------------------------------------------------------------------- tiers
/// A DEC Special Graphics letter ("q", "x", "l", ...) as the Unicode line it draws.
char32_t dec_to_unicode(char32_t letter);
/// Every colour to a level of one hue between `bg` and `hi` (the Phosphor and Amber themes), pictures included.
void tint(Buffer& b, Rgb bg, Rgb hi);
/// Limit a drawn buffer to what `tier` shows: T3 unchanged; T2 colours snapped to the xterm cube; T1 no braille or
/// eighth blocks, dithered pictures, 16 foreground / 8 background colours; T0 ASCII + DEC line drawing,
/// bold / reverse / underline only, colours reset to the buffer's defaults.
void convert(Buffer& b, Tier tier);

}  // namespace ksphmi::tui
