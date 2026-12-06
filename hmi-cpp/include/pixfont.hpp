// The pixel skins' bitmap faces (retro_pixel.hpp): our own artwork, drawn for this project as glyph tables in code.
// No font file and no third-party glyph set. Two faces: NORMAL is 5x7 in a 6 px cell (drawn at 1x, 2x and 3x) and
// TINY is 3x5 in a 4 px cell, for legends that do not fit their key at 5x7. Capitals only: lower case letters show
// their capital. A character a face lacks shows a visible placeholder (a box), never nothing.
#pragma once

#include <cstdint>

namespace ksphmi::pixfont {

enum class Face { Tiny, Normal };

struct Metrics {
    int w, h, advance;  ///< glyph box and pen advance, in dots
};
constexpr Metrics metrics(Face f) { return f == Face::Tiny ? Metrics{3, 5, 4} : Metrics{5, 7, 6}; }

/// The code point a face draws for `cp` (lower case -> capitals).
uint32_t folded(uint32_t cp);
/// Whether `f` has its own glyph for `cp` (after folding); the space counts.
bool has(Face f, uint32_t cp);
/// Row `y` of the glyph for `cp` (the placeholder when the face lacks it): bit (w - 1) is the leftmost dot.
uint8_t row(Face f, uint32_t cp, int y);

}  // namespace ksphmi::pixfont
