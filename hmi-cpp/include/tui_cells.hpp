// ksptui, the terminal HMI (docs/tui.rst): the character-cell screen and the VT encoder.
//
// Scenes draw into a Buffer of cells (code point, 24-bit colours, attributes). The Encoder compares it with what the
// terminal shows and writes only the changed cells, with cursor moves and SGR changes merged, as one string per frame.
// Everything here is plain logic: no terminal is needed (tests render scenes into buffers).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ksphmi::tui {

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
    constexpr Rgb() = default;
    constexpr Rgb(int r_, int g_, int b_) : r(uint8_t(r_)), g(uint8_t(g_)), b(uint8_t(b_)) {}
    bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
    bool operator!=(const Rgb& o) const { return !(*this == o); }
    uint32_t packed() const { return uint32_t(r) << 16 | uint32_t(g) << 8 | b; }
};

/// Perceived brightness 0..255 (0.3 R + 0.59 G + 0.11 B).
double luminance(Rgb c);

/// Cell attributes. DECGFX: the character is a letter of the DEC Special Graphics set (ESC ( 0), the VT100's lines.
/// DEFFG / DEFBG (16 colours only): the terminal's own default foreground / background (SGR 39 / 49), so the user's
/// palette can never make text the same colour as its background.
enum Attr : uint8_t { BOLD = 1, DIM = 2, REVERSE = 4, UNDERLINE = 8, DECGFX = 16, DEFFG = 32, DEFBG = 64 };

/// What the terminal can show (docs/tui.rst "Tiers"); pixel pictures are a separate choice (tui_pixels.hpp).
enum class Tier { T0, T1, T2, T3 };
/// "t0".."t3".
const char* tier_name(Tier t);
/// "VT100", "16 colours", "256 colours", "truecolor".
const char* tier_label(Tier t);
/// "t0".."t3" (also "0".."3", "vt100", "16", "256", "truecolor"); nullopt otherwise.
std::optional<Tier> parse_tier(const std::string& text);

struct Cell {
    char32_t ch = U' ';
    Rgb fg, bg;
    uint8_t attr = 0;
    bool operator==(const Cell& o) const { return ch == o.ch && fg == o.fg && bg == o.bg && attr == o.attr; }
    bool operator!=(const Cell& o) const { return !(*this == o); }
};

/// DECDHL: a row drawn double height and double width (ESC # 3 top half, ESC # 4 bottom half); only the first
/// width / 2 cells of such a row are shown.
enum class LineMode : uint8_t { Normal, DoubleTop, DoubleBottom };

enum class BoxStyle { Light, Heavy, Double, Round };

/// UTF-8 to code points (invalid bytes become U+FFFD) and back.
std::u32string utf8_decode(const std::string& text);
void utf8_append(std::string& out, char32_t c);
/// Columns a UTF-8 text takes (one per code point: ksptui only draws single-width characters).
int text_width(const std::string& text);

class Buffer {
public:
    Buffer() = default;
    Buffer(int w, int h, Rgb fg, Rgb bg);
    int width() const { return w_; }
    int height() const { return h_; }
    Rgb fg() const { return fg_; }
    Rgb bg() const { return bg_; }
    bool inside(int x, int y) const { return x >= 0 && y >= 0 && x < w_ && y < h_; }
    Cell& at(int x, int y) { return cells_[size_t(y) * size_t(w_) + size_t(x)]; }
    const Cell& at(int x, int y) const { return cells_[size_t(y) * size_t(w_) + size_t(x)]; }
    /// One cell; an empty colour keeps the cell's colour. Outside the buffer: nothing.
    void put(int x, int y, char32_t ch, std::optional<Rgb> fg = {}, std::optional<Rgb> bg = {}, uint8_t attr = 0);
    /// A text from (x, y); returns the column after it.
    int text(int x, int y, const std::string& s, std::optional<Rgb> fg = {}, std::optional<Rgb> bg = {},
             uint8_t attr = 0);
    /// A text that ends just before column `right`; returns its first column.
    int text_right(int right, int y, const std::string& s, std::optional<Rgb> fg = {}, std::optional<Rgb> bg = {},
                   uint8_t attr = 0);
    void fill(int x, int y, int w, int h, Rgb bg, char32_t ch = U' ', std::optional<Rgb> fg = {});
    /// A frame with an optional title on its top edge (" TITLE ", bold).
    void box(int x, int y, int w, int h, BoxStyle style, Rgb fg, const std::string& title = "",
             std::optional<Rgb> title_fg = {});
    LineMode line_mode(int y) const { return modes_[size_t(y)]; }
    void set_line_mode(int y, LineMode m) {
        if (y >= 0 && y < h_) modes_[size_t(y)] = m;
    }
    /// The characters of a row as UTF-8 (DEC graphics as their Unicode line), trailing spaces kept.
    std::string row(int y) const;
    /// Every row, one per line (tests, --dump).
    std::string text_dump() const;
    /// One character per cell: the attribute bits as a base-32 digit ("0" = none), one row per line (tests).
    std::string attr_dump() const;

private:
    int w_ = 0, h_ = 0;
    Rgb fg_, bg_;
    std::vector<Cell> cells_;
    std::vector<LineMode> modes_;
};

/// Turns buffers into VT output for one tier: only the cells that changed since the last frame (all of them after
/// a size change or invalidate()), cursor moves and colours merged, wrapped in synchronized output (mode 2026) when
/// the terminal answered for it.
class Encoder {
public:
    explicit Encoder(Tier tier = Tier::T3, bool sync = false) : tier_(tier), sync_(sync) {}
    std::string frame(const Buffer& next);
    void invalidate() { valid_ = false; }
    Tier tier() const { return tier_; }
    void set_tier(Tier t) {
        tier_ = t;
        valid_ = false;
    }

private:
    std::string pen(const Cell& c);
    int xterm_index(Rgb c);
    Tier tier_;
    bool sync_;
    bool valid_ = false, ever_double_ = false;
    Buffer front_;
    std::unordered_map<uint32_t, int> xterm_cache_;
};

}  // namespace ksphmi::tui
