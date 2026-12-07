// ksptui phase 3 (docs/tui.rst "Pictures"): the CAMERAS scene's frames on a terminal. Pixel protocols where the
// terminal has one (the kitty graphics protocol: kitty, Ghostty, WezTerm, Konsole; sixel: iTerm2, foot, WezTerm,
// xterm -ti vt340, Windows Terminal 1.22), else characters: half blocks (two pixels a cell) or, where half blocks
// leave seams (Terminal.app), one background-coloured cell a pixel. Plain logic: no terminal needed (tests).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "tui_gfx.hpp"

namespace ksphmi::tui {

/// How pictures are drawn. Auto resolves to one of the others from the terminal's answers (resolve_pictures).
enum class Pictures { Auto, Off, Cells, Half, Kitty, Sixel };
/// "auto", "off", "cells", "half", "kitty", "sixel".
const char* pictures_name(Pictures p);
/// The names above; nullopt otherwise.
std::optional<Pictures> parse_pictures(const std::string& text);

/// What the terminal said about graphics (the probe's answers).
struct GraphicsCaps {
    bool kitty = false;        ///< it answered the kitty graphics query with OK
    bool sixel = false;        ///< DA1 lists attribute 4 (sixel graphics)
    int cell_w = 0, cell_h = 0;  ///< pixels a cell (CSI 16 t answer), 0 when unknown
    bool multiplexer = false;  ///< tmux / screen: pixel protocols do not pass through
    bool apple_terminal = false;  ///< Terminal.app: half blocks leave seams, so one cell a pixel
};

/// The kitty graphics query (a 1 x 1 image that is never stored) with the id the answer names.
std::string kitty_query();
/// Apply one terminal answer (InputEvent::Reply text): the kitty graphics OK ("ESC _ G i=31 ; OK ESC \"), DA1's
/// attribute list (4 = sixel) and the cell size ("ESC [ 6 ; h ; w t").
void apply_graphics_reply(GraphicsCaps& caps, const std::string& reply);
/// The mode `wanted` turns into for a terminal at `tier`: Auto picks kitty, then sixel, then cells (Terminal.app) or
/// half blocks; a forced pixel protocol stays; T0 shows no picture (Off).
Pictures resolve_pictures(Pictures wanted, Tier tier, const GraphicsCaps& caps);

/// ARGB8888 `src` (sw x sh, top row first) to dw x dh RGB by box averaging (each output pixel the mean of the source
/// pixels it covers), fully opaque.
Image scale_picture(const std::vector<uint32_t>& src, int sw, int sh, int dw, int dh);
/// The same as packed RGB bytes (the pixel protocols).
std::vector<uint8_t> scale_rgb(const std::vector<uint32_t>& src, int sw, int sh, int dw, int dh);

/// A picture `cols` x `rows` cells at (x, y) from a frame: half blocks (2 pixels a cell vertically) or `cells` (one
/// background-coloured space a pixel, gapless in every terminal).
void draw_picture(Buffer& b, int x, int y, int cols, int rows, const std::vector<uint32_t>& argb, int w, int h,
                  bool cells);

/// The kitty graphics protocol: transmit and show RGB `rgb` (w x h) as image `id`, scaled by the terminal to `cols`
/// x `rows` cells at the cursor, which does not move (C=1); zlib-compressed (o=z) where the build has zlib, base64 in
/// chunks of at most 4096 bytes. Replies are suppressed (q=2).
std::string kitty_image(const std::vector<uint8_t>& rgb, int w, int h, int cols, int rows, int id);
/// Delete image `id` and free its data.
std::string kitty_delete(int id);

/// A sixel image (DCS q ... ST) of RGB `rgb` (w x h): the 6 x 6 x 6 colour cube (216 registers), run-length coded.
std::string sixel_image(const std::vector<uint8_t>& rgb, int w, int h);

/// The picture's pixel size for a pixel protocol in a `cols` x `rows` area: the cell size when known (else 7 x 14),
/// at most `max_w` wide, the frame's aspect kept; sixel heights are whole bands of 6.
std::pair<int, int> picture_pixels(int cols, int rows, const GraphicsCaps& caps, int frame_w, int frame_h, int max_w,
                                   bool sixel);

}  // namespace ksphmi::tui
