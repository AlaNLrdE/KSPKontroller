// bit16's palette, lettering helpers and materials, shared by retro_bit16.cpp (painter, chrome) and
// retro_bit16_screens.cpp (the skin's own screens). Internal to the skin: everything else uses retro_bit16.hpp.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "retro_bit16.hpp"

namespace ksphmi::bit16 {

// ---------------------------------------------------------------------------------------------- the palette
// The one table of the skin (63 colours). Ramps run from light to dark.
inline constexpr Color PALETTE[] = {
    {8, 8, 24},      // 0 SPACE: the background
    {0, 0, 8},       // 1 BLACK: outlines, dark lettering
    {16, 16, 40},    // 2 SHADOW: drop shadows
    {8, 16, 40},     // 3 WELL: inset readouts and tracks
    {200, 208, 255}, // 4 STAR_HI: the brightest star
    {24, 40, 120},   {20, 34, 106},   {16, 28, 92},   {12, 22, 78},   {10, 18, 66},  {8, 14, 54},  // 5-10 window ramp
    {176, 184, 232}, // 11 BEVEL_L1: bevel light, metal
    {112, 120, 184}, // 12 BEVEL_L2
    {24, 24, 56},    // 13 BEVEL_D1: bevel dark
    {40, 40, 88},    // 14 BEVEL_D2
    {56, 72, 152},   // 15 RULE: title rules
    {96, 104, 168},  {72, 80, 144},   {56, 64, 120},  {40, 48, 96},                                 // 16-19 key ramp
    {136, 144, 200}, // 20 KEY_HI: a key's lit edge
    {176, 232, 255}, {128, 208, 248}, {80, 176, 232}, {48, 136, 208}, {32, 96, 176},                // 21-25 sky
    {232, 168, 96},  {200, 128, 64},  {168, 96, 40},  {128, 64, 24},  {88, 40, 16},                 // 26-30 ground
    {120, 184, 248}, {72, 136, 224},  {40, 96, 192},  {24, 64, 152},  {16, 40, 104}, {8, 20, 56},   // 31-36 sea
    {176, 224, 112}, {120, 192, 80},  {72, 152, 56},  {48, 112, 40},  {32, 72, 32},  {16, 40, 24},  // 37-42 land
    {176, 255, 176}, {112, 232, 120}, {64, 192, 80},  {40, 144, 56},                                // 43-46 good
    {255, 236, 160}, {255, 208, 80},  {232, 160, 32}, {176, 112, 16},                               // 47-50 caution
    {255, 160, 144}, {248, 96, 72},   {208, 48, 40},  {144, 24, 24},                                // 51-54 warning
    {200, 240, 255}, {120, 208, 255}, {64, 160, 232}, {32, 104, 184},                               // 55-58 accent
    {255, 216, 112}, // 59 GOLD: titles
    {208, 160, 255}, // 60 PLANNED: maneuver plans
    {248, 248, 248}, // 61 INK
    {152, 160, 200}, // 62 DIM: captions
};
inline constexpr int COLORS = int(sizeof PALETTE / sizeof PALETTE[0]);
inline constexpr Color SPACE = PALETTE[0], BLACK = PALETTE[1], SHADOW = PALETTE[2], WELL = PALETTE[3], STAR_HI = PALETTE[4],
                       BEVEL_L1 = PALETTE[11], BEVEL_L2 = PALETTE[12], BEVEL_D1 = PALETTE[13], BEVEL_D2 = PALETTE[14],
                       RULE = PALETTE[15], KEY_HI = PALETTE[20], GOLD = PALETTE[59], PLANNED = PALETTE[60],
                       INK = PALETTE[61], DIM = PALETTE[62];
inline const Ramp& WIN = ramp(RampId::Window);
inline const Ramp& KEY = ramp(RampId::Key);
inline const Ramp& GOOD = ramp(RampId::Good);
inline const Ramp& CAUTION = ramp(RampId::Caution);
inline const Ramp& WARNING = ramp(RampId::Warning);
inline const Ramp& ACCENT = ramp(RampId::Accent);
inline const Ramp& METAL = ramp(RampId::Metal);
/// The lamp ramp of a meaning given as a role colour of style() (good, caution, warning, accent), else nullptr.
const Ramp* ramp_of(Color role);
const Ramp& lamp_ramp(Lamp l);

// ---------------------------------------------------------------------------------------------- lettering
// The faces by the size that selects them (Canvas::bitmap_font, Retro::tall): 3x5, 5x7, the tall 6x10 face with
// lower case (TALL, and WIDE: a size between that draws the same face), and the tall face at 2x and 3x. The rules for text that does not fit are bit8's
// (retro_bit8.cpp "lettering"): a key legend is never cut with dots, free text is cut after a whole word, only a
// single long word ends in "..".
enum Face { TINY, SMALL, TALL, WIDE, BIG, GIANT };
float units_of(const Canvas& c, Face f);
Face face_of(const Canvas& c, float units);
/// The face of a shared composition's text of `units`: face_of(), but a caption size (two units or less) never
/// takes a face wider than 1.2 units a character (the shared layouts give a caption about one unit a character).
Face caption_face(const Canvas& c, float units);
int width_of(Canvas& c, const std::string& s, Face f);
int height_of(Face f);
std::string legend_for(Canvas& c, const std::string& s, double room);
Face fitting(Canvas& c, const std::string& s, Face most, double room);
Rect put(Canvas& c, const std::string& s, Face most, Color ink, double x, double y, Anchor a, double room = 1e9);

// ---------------------------------------------------------------------------------------------- materials
/// A small ARGB picture (0 = clear) drawn with one texture copy: the dithered materials.
struct Bmp {
    int w, h;
    std::vector<uint32_t> px;
    Bmp(int width, int height) : w(std::max(1, width)), h(std::max(1, height)), px(size_t(w) * size_t(h), 0) {}
    void set(int x, int y, Color c) {
        if (x >= 0 && y >= 0 && x < w && y < h) px[size_t(y) * size_t(w) + size_t(x)] = 0xff000000u | uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b;
    }
    bool at(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h && px[size_t(y) * size_t(w) + size_t(x)] != 0; }
};
void blit(Canvas& c, const Bmp& b, int x, int y);
void fill(Canvas& c, const Rect& r, Color ink);
void rim(Canvas& c, const Rect& r, Color ink);
/// A sprite from rows of colour codes ('.' clear; K black, W ink, S / M metal light / mid, D key, Y / O / o caution
/// ramp, G / g good, R / r warning, A / a / B accent, P planned, H shadow), its top-left pixel at (x, y).
void sprite(Canvas& c, const char* const* rows, int count, int x, int y);
template <int N>
void sprite(Canvas& c, const char* const (&rows)[N], int x, int y) {
    sprite(c, rows, N, x, y);
}
/// The background's stars over `area` (static art): three brightness steps at fixed places.
void starfield(Canvas& c, const Rect& area, uint32_t seed);
/// A menu window: banded gradient, black outline, two-pixel bevel lit from the upper left. No title.
void window(Canvas& c, const Rect& r);
/// A window's gold title and its rule; the rect the title's own band takes.
void window_title(Canvas& c, const Rect& r, const std::string& title);
/// A bevelled ramp pad (a key): raised with the light edge at the top left, or `pressed` (sunk: the ramp and the
/// bevel inverted).
void pad(Canvas& c, const Rect& r, const Ramp& rmp, bool pressed);
/// An inset dark well with its inner shadow.
void well(Canvas& c, const Rect& r);
/// A ramp-filled bar in `r` up to `fraction`, with its highlight line (`vertical`: filled from the foot).
void bar_fill(Canvas& c, const Rect& r, double fraction, const Ramp& rmp, bool vertical = false);
/// A faceted gem (`round`: an orb) of `radius` at (cx, cy), with a dithered glow ring when `glow`.
void gem(Canvas& c, int cx, int cy, int radius, const Ramp& rmp, bool glow, bool round = false);
/// The pointing glove cursor, its fingertip at (x, cy).
void glove(Canvas& c, int x, int cy);
/// A shaded arrow (1 up, 2 down, 3 left, 4 right) centred on (cx, cy), `size` pixels long.
void arrow(Canvas& c, int cx, int cy, int size, int dir, bool dark = false);
/// The padlock sprite centred on (cx, cy).
void padlock(Canvas& c, int cx, int cy);
/// Hazard stripes with a bevel and an outline over `r`.
void hazard(Canvas& c, const Rect& r);
/// A lit, dithered sphere of a body (synthetic continents, a terminator, a glint, an atmosphere's halo) turned
/// `spin` degrees. Cached by body, radius and whole degree of spin.
void globe(Canvas& c, double cx, double cy, double radius, const std::string& body, double spin);
/// A round dial's face (rim ramp, dark face, coloured scale band; cached by radius), and its needle with a shadow.
void dial_face(Canvas& c, int cx, int cy, int radius);
void dial_needle(Canvas& c, int cx, int cy, int radius, double fraction);
/// The NavBall's metal bezel around a disc of `radius` (art).
void bezel(Canvas& c, int cx, int cy, int radius, int width);
void navball_disc(Canvas& c, double cx, double cy, double radius, const Basis& axes);
void navball_symbol(Canvas& c, const std::string& kind, Color ink, float x, float y);
/// A key with its legend: unlit a raised key-ramp pad with a white legend; lit (`rmp`) a sunk pad in that ramp with
/// a dark legend one pixel down right. `mark`: 1 the caution mark, 2 the warning mark (blinks) before the legend.
void key(Canvas& c, const Rect& r, const std::string& legend, const Ramp* lit, double now = 0, int mark = 0, Face most = TALL);
/// The face menu_row() letters `legend` in over `r`: a list uses its rows' smallest as `most`.
Face menu_face(Canvas& c, const Rect& r, const std::string& legend);
/// A menu row: the gem bullet and the legend; `chosen` lays the highlight bar in `rmp` and the glove cursor.
void menu_row(Canvas& c, const Rect& r, const std::string& legend, bool art, const Ramp* chosen, double now, int most = TALL);

}  // namespace ksphmi::bit16
