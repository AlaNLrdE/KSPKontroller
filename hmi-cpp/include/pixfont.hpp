// The pixel skins' bitmap faces (retro_pixel.hpp): our own artwork, drawn for this project as glyph tables in code.
// No font file and no third-party glyph set. Two faces: NORMAL is 5x7 in a 6 px cell (drawn at 1x, 2x and 3x) and
// TINY is 3x5 in a 4 px cell, for legends that do not fit their key at 5x7. Capitals only: lower case letters show
// their capital. A character a face lacks shows a visible placeholder (a box), never nothing.
// TALL (bit16; pixfont_tall.cpp) is 6x10 in a 7 px cell with lower case of its own: capitals and digits are eight
// rows high on the baseline (row 7), lower case has a five-row x-height and two rows of descenders.
#pragma once

#include <cstdint>

namespace ksphmi::pixfont {

enum class Face { Tiny, Normal, Tall };

struct Metrics {
    int w, h, advance;  ///< glyph box and pen advance, in dots
};
constexpr Metrics metrics(Face f) {
    return f == Face::Tiny ? Metrics{3, 5, 4} : f == Face::Tall ? Metrics{6, 10, 7} : Metrics{5, 7, 6};
}

/// The code point a face draws for `cp` (lower case -> capitals).
uint32_t folded(uint32_t cp);
/// The same for one face: TALL has lower case of its own and folds nothing.
inline uint32_t folded(Face f, uint32_t cp) { return f == Face::Tall ? cp : folded(cp); }
/// TALL's glyph tables (pixfont_tall.cpp): whether it has `cp`, and row `y` (0..9) of it, bit 5 the leftmost dot
/// (the placeholder box when it lacks `cp`).
bool tall_has(uint32_t cp);
uint8_t tall_row(uint32_t cp, int y);
/// Whether `f` has its own glyph for `cp` (after folding); the space counts.
bool has(Face f, uint32_t cp);
/// Row `y` of the glyph for `cp` (the placeholder when the face lacks it): bit (w - 1) is the leftmost dot.
uint8_t row(Face f, uint32_t cp, int y);

}  // namespace ksphmi::pixfont
