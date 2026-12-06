// ksptui sub-cell graphics and tier conversion (tui_gfx.hpp).
#include "tui_gfx.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace ksphmi::tui {

namespace {
constexpr char32_t EIGHTHS_H[] = U" ▏▎▍▌▋▊▉█";
constexpr char32_t EIGHTHS_V[] = U" ▁▂▃▄▅▆▇█";
constexpr int BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

int distance2(Rgb a, Rgb b) {
    const int dr = a.r - b.r, dg = a.g - b.g, db = a.b - b.b;
    return dr * dr * 3 + dg * dg * 4 + db * db * 2;
}

bool is_braille(char32_t c) { return c >= 0x2800 && c <= 0x28FF; }
}  // namespace

const std::array<Rgb, 16>& vga16() {
    static const std::array<Rgb, 16> pal = {
        Rgb{0, 0, 0},     Rgb{170, 0, 0},    Rgb{0, 170, 0},    Rgb{170, 85, 0},   Rgb{0, 0, 170},   Rgb{170, 0, 170},
        Rgb{0, 170, 170}, Rgb{170, 170, 170}, Rgb{85, 85, 85},  Rgb{255, 85, 85},  Rgb{85, 255, 85}, Rgb{255, 255, 85},
        Rgb{85, 85, 255}, Rgb{255, 85, 255}, Rgb{85, 255, 255}, Rgb{255, 255, 255}};
    return pal;
}

Rgb xterm_colour(int i) {
    if (i < 16) return vga16()[size_t(std::max(0, i))];
    if (i < 232) {
        static const int lv[] = {0, 95, 135, 175, 215, 255};
        const int k = i - 16;
        return {lv[k / 36], lv[k / 6 % 6], lv[k % 6]};
    }
    const int g = 8 + 10 * (std::min(i, 255) - 232);
    return {g, g, g};
}

int nearest_xterm(Rgb c) {
    int best = 16, bd = 1 << 30;
    for (int i = 16; i < 256; ++i) {
        const int d = distance2(c, xterm_colour(i));
        if (d < bd) bd = d, best = i;
    }
    return best;
}

int nearest_vga(Rgb c, int count) {
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < std::min(count, 16); ++i) {
        const int d = distance2(c, vga16()[size_t(i)]);
        if (d < bd) bd = d, best = i;
    }
    return best;
}

Rgb dither(Rgb c, int x, int y, double amplitude) {
    const double th = (BAYER[((y % 4) + 4) % 4][((x % 4) + 4) % 4] / 16.0 - 0.5) * amplitude;
    auto ch = [th](int v) { return std::max(0, std::min(255, int(v + th))); };
    return {ch(c.r), ch(c.g), ch(c.b)};
}

void halfblocks(Buffer& b, int x, int y, const Image& img) {
    for (int r = 0; r < img.h; r += 2) {
        for (int c = 0; c < img.w; ++c) {
            const bool top = img.has(c, r), bottom = img.has(c, r + 1);
            if (!top && !bottom) continue;
            if (!top)
                b.put(x + c, y + r / 2, U'▄', img.get(c, r + 1));
            else if (!bottom)
                b.put(x + c, y + r / 2, U'▀', img.get(c, r));
            else if (img.get(c, r) == img.get(c, r + 1))  // both halves on: a background-coloured space, no seams
                b.put(x + c, y + r / 2, U' ', img.get(c, r), img.get(c, r));
            else
                b.put(x + c, y + r / 2, U'▀', img.get(c, r), img.get(c, r + 1));
        }
    }
}

void hbar(Buffer& b, Tier tier, int x, int y, int w, double frac, Rgb fg, Rgb track) {
    if (!std::isfinite(frac)) frac = 0;
    frac = std::max(0.0, std::min(1.0, frac));
    if (tier == Tier::T0) {
        const int units = int(std::lround(frac * w));
        for (int i = 0; i < w; ++i) b.put(x + i, y, i < units ? U' ' : U'.', fg, std::nullopt, i < units ? REVERSE : 0);
        return;
    }
    if (tier == Tier::T1) {  // colour only as foreground: the fill is reverse video, the track a dot on the default
        const int units = int(std::lround(frac * w * 2));
        for (int i = 0; i < w; ++i) {
            const int u = std::max(0, std::min(2, units - i * 2));
            if (u == 2) b.put(x + i, y, U' ', fg, fg);
            else if (u == 1) b.put(x + i, y, U'▌', fg, b.bg());
            else b.put(x + i, y, U'·', track, b.bg());
        }
        return;
    }
    const int steps = 8;
    const int units = int(std::lround(frac * w * steps));
    for (int i = 0; i < w; ++i) {
        const int u = std::max(0, std::min(steps, units - i * steps));
        if (u == steps)
            b.put(x + i, y, U' ', fg, fg);  // a background-coloured space: no glyph seams
        else if (u == 0)
            b.put(x + i, y, U' ', fg, track);
        else
            b.put(x + i, y, tier == Tier::T1 ? U'▌' : EIGHTHS_H[u], fg, track);
    }
}

void spark(Buffer& b, Tier tier, int x, int y, const std::vector<double>& values, Rgb fg) {
    if (values.empty()) return;
    const auto [lo_it, hi_it] = std::minmax_element(values.begin(), values.end());
    const double lo = *lo_it, hi = *hi_it;
    for (size_t i = 0; i < values.size(); ++i) {
        const double v = values[i];
        const int k = std::max(1, std::min(8, 1 + int((v - lo) / std::max(1e-9, hi - lo) * 7.999)));
        char32_t ch = EIGHTHS_V[k];
        if (tier == Tier::T1) ch = k <= 3 ? U'_' : k <= 6 ? U'▄' : U'█';
        if (tier == Tier::T0) ch = k <= 2 ? U'_' : k <= 4 ? U'.' : k <= 6 ? U'-' : U'^';
        b.put(x + int(i), y, ch, fg);
    }
}

void Braille::dot(double px, double py, Rgb colour) {
    if (!std::isfinite(px) || !std::isfinite(py)) return;
    const int x = int(std::lround(px)), y = int(std::lround(py));
    if (x < 0 || y < 0 || x >= width() || y >= height()) return;
    static const uint8_t bits[4][2] = {{0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80}};
    Dots& d = dots_[{x / 2, y / 4}];
    if (!d.bits) d.colour = colour;
    d.bits |= bits[y % 4][x % 2];
}

void Braille::line(double x0, double y0, double x1, double y1, Rgb colour, int dash) {
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return;
    const int n = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
    if (n > 4000) return;  // far outside the plot: nothing useful to draw
    for (int i = 0; i <= n; ++i) {
        if (dash > 0 && (i / dash) % 2) continue;
        const double t = double(i) / n;
        dot(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, colour);
    }
}

void Braille::blit(Buffer& b, Tier tier, int x, int y) const {
    for (const auto& [cell, d] : dots_) {
        const int cx = x + cell.first, cy = y + cell.second;
        if (!b.inside(cx, cy) || b.at(cx, cy).ch != U' ') continue;
        char32_t ch = char32_t(0x2800 + d.bits);
        int n = 0;
        for (int k = 0; k < 8; ++k) n += (d.bits >> k) & 1;
        if (tier == Tier::T1) ch = n <= 2 ? U'·' : n <= 4 ? U'∙' : U'■';
        if (tier == Tier::T0) ch = n <= 4 ? U'.' : U':';
        b.put(cx, cy, ch, d.colour);
    }
}

// ------------------------------------------------------------------------------------------------- big digits
namespace {
const std::vector<std::string>* glyph(char c) {
    static const std::unordered_map<char, std::vector<std::string>> font = {
        {'0', {"###", "# #", "# #", "# #", "###"}}, {'1', {" # ", "## ", " # ", " # ", "###"}},
        {'2', {"###", "  #", "###", "#  ", "###"}}, {'3', {"###", "  #", " ##", "  #", "###"}},
        {'4', {"# #", "# #", "###", "  #", "  #"}}, {'5', {"###", "#  ", "###", "  #", "###"}},
        {'6', {"###", "#  ", "###", "# #", "###"}}, {'7', {"###", "  #", " # ", " # ", " # "}},
        {'8', {"###", "# #", "###", "# #", "###"}}, {'9', {"###", "# #", "###", "  #", "###"}},
        {'+', {"   ", " # ", "###", " # ", "   "}}, {'-', {"   ", "   ", "###", "   ", "   "}},
        {' ', {"   ", "   ", "   ", "   ", "   "}}, {',', {"  ", "  ", "  ", " #", "# "}},
        {'.', {"  ", "  ", "  ", "  ", "# "}},      {':', {"  ", "# ", "  ", "# ", "  "}}};
    auto it = font.find(c);
    return it == font.end() ? nullptr : &it->second;
}

/// The 3-row font: seven segments in heavy box drawing, which joins without gaps between rows in every terminal
/// (half blocks do not: Terminal.app leaves a seam above the upper half). T0 maps it to the DEC line set.
const std::array<std::u32string, 3>* segments(char c) {
    static const std::unordered_map<char, std::array<std::u32string, 3>> font = {
        {'0', {U"┏━┓", U"┃ ┃", U"┗━┛"}}, {'1', {U"  ╻", U"  ┃", U"  ╹"}}, {'2', {U"━━┓", U"┏━┛", U"┗━━"}},
        {'3', {U"━━┓", U" ━┫", U"━━┛"}}, {'4', {U"╻ ╻", U"┗━┫", U"  ╹"}}, {'5', {U"┏━━", U"┗━┓", U"━━┛"}},
        {'6', {U"┏━━", U"┣━┓", U"┗━┛"}}, {'7', {U"━━┓", U"  ┃", U"  ╹"}}, {'8', {U"┏━┓", U"┣━┫", U"┗━┛"}},
        {'9', {U"┏━┓", U"┗━┫", U"━━┛"}}, {'+', {U"   ", U"━╋━", U"   "}}, {'-', {U"   ", U"━━━", U"   "}},
        {' ', {U"   ", U"   ", U"   "}}, {'.', {U" ", U" ", U"╻"}},       {',', {U" ", U" ", U"┃"}},
        {':', {U" ", U"╹", U"╻"}}};
    auto it = font.find(c);
    return it == font.end() ? nullptr : &it->second;
}
}  // namespace

int big_width(const std::string& text, int scale) {
    int w = 0, n = 0;
    for (char c : text) {
        if (scale != 2) {
            const auto* g = segments(c);
            if (!g) continue;
            w += int((*g)[0].size());
        } else {
            const auto* g = glyph(c);
            if (!g) continue;
            w += int((*g)[0].size()) * 2;
        }
        ++n;
    }
    return n ? w + n - 1 : 0;
}

int big_text(Buffer& b, Tier tier, int x, int y, const std::string& text, Rgb fg, int scale) {
    const int end = x + big_width(text, scale);
    if (scale != 2) {  // bold: the bright form of the value colour on 16 colours and the VT100
        for (char c : text) {
            const auto* g = segments(c);
            if (!g) continue;
            for (int r = 0; r < 3; ++r)
                for (size_t col = 0; col < (*g)[size_t(r)].size(); ++col)
                    if ((*g)[size_t(r)][col] != U' ') b.put(x + int(col), y + r, (*g)[size_t(r)][col], fg, std::nullopt, BOLD);
            x += int((*g)[0].size()) + 1;
        }
        return end;
    }
    for (char c : text) {
        const auto* g = glyph(c);
        if (!g) continue;
        const int cols = int((*g)[0].size());
        {
            for (int r = 0; r < 5; ++r)
                for (int col = 0; col < cols; ++col)
                    if ((*g)[size_t(r)][size_t(col)] == '#') {
                        for (int k = 0; k < 2; ++k) {
                            if (tier == Tier::T0)
                                b.put(x + col * 2 + k, y + r, U' ', fg, std::nullopt, REVERSE);
                            else
                                b.put(x + col * 2 + k, y + r, U' ', fg, fg);
                        }
                    }
            x += cols * 2 + 1;
        }
    }
    return end;
}

// ------------------------------------------------------------------------------------------------- tiers
namespace {
const std::unordered_map<char32_t, char>& dec_line() {
    static const std::unordered_map<char32_t, char> m = {
        {U'┌', 'l'}, {U'┐', 'k'}, {U'└', 'm'}, {U'┘', 'j'}, {U'├', 't'}, {U'┤', 'u'}, {U'┬', 'w'}, {U'┴', 'v'},
        {U'┼', 'n'}, {U'─', 'q'}, {U'│', 'x'}, {U'╭', 'l'}, {U'╮', 'k'}, {U'╰', 'm'}, {U'╯', 'j'}, {U'┏', 'l'},
        {U'┓', 'k'}, {U'┗', 'm'}, {U'┛', 'j'}, {U'━', 'q'}, {U'┃', 'x'}, {U'╔', 'l'}, {U'╗', 'k'}, {U'╚', 'm'},
        {U'╝', 'j'}, {U'═', 'q'}, {U'║', 'x'}, {U'┣', 't'}, {U'┫', 'u'}, {U'╋', 'n'}, {U'╻', 'x'}, {U'╹', 'x'}, {U'░', 'a'}, {U'▒', 'a'}, {U'▓', 'a'}, {U'°', 'f'}, {U'·', '~'},
        {U'◆', '`'}};
    return m;
}

const std::unordered_map<char32_t, char>& ascii_map() {
    static const std::unordered_map<char32_t, char> m = {
        {U'▏', ' '}, {U'▎', ' '}, {U'▍', '|'}, {U'▌', '|'}, {U'▋', '|'}, {U'▊', '#'}, {U'▉', '#'}, {U'█', '#'},
        {U'▀', '"'}, {U'▄', '_'}, {U'▁', '_'}, {U'▂', '_'}, {U'▃', '.'}, {U'▅', '-'}, {U'▆', '-'}, {U'▇', '^'},
        {U'•', '*'}, {U'●', '*'}, {U'▸', '>'}, {U'▶', '>'}, {U'◂', '<'}, {U'◀', '<'}, {U'▲', '^'}, {U'▼', 'v'},
        {U'×', 'x'}, {U'…', '~'}, {U'↑', '^'}, {U'↓', 'v'}, {U'■', '#'}, {U'□', 'o'}, {U'∙', '.'}, {U'Δ', 'd'},
        {U'±', '+'}, {U'—', '-'}, {U'–', '-'}, {U'⌖', '+'}, {U'◇', 'o'}, {U'◎', '@'}, {U'○', 'o'}, {U'★', '*'},
        {U'›', '>'}, {U'√', '$'}, {U'←', '<'}, {U'→', '>'}, {U'↖', '\\'}, {U'↘', '\\'}, {U'↗', '/'}, {U'↙', '/'},
        {U'²', '2'}};
    return m;
}
}  // namespace

char32_t dec_to_unicode(char32_t letter) {
    switch (letter) {
        case 'l': return U'┌';
        case 'k': return U'┐';
        case 'm': return U'└';
        case 'j': return U'┘';
        case 't': return U'├';
        case 'u': return U'┤';
        case 'w': return U'┬';
        case 'v': return U'┴';
        case 'n': return U'┼';
        case 'q': return U'─';
        case 'x': return U'│';
        case 'a': return U'▒';
        case 'f': return U'°';
        case '~': return U'·';
        case '`': return U'◆';
        default: return letter;
    }
}

void tint(Buffer& b, Rgb bg, Rgb hi) {
    auto level = [&](Rgb v) {
        const double l = std::min(1.0, luminance(v) / 235.0);
        return Rgb{int(bg.r + (hi.r - bg.r) * l), int(bg.g + (hi.g - bg.g) * l), int(bg.b + (hi.b - bg.b) * l)};
    };
    for (int y = 0; y < b.height(); ++y)
        for (int x = 0; x < b.width(); ++x) {
            Cell& c = b.at(x, y);
            c.fg = level(c.fg);
            c.bg = level(c.bg);
        }
}

namespace {

/// 16 colours: the user's palette decides what the 16 indexes look like, so only pairs that stay readable under any
/// palette are used (docs/tui.rst "Tiers"). Text and lines are a colour or the default foreground on the default
/// background; filled areas (title bar, selection, bar fills, big digits) are reverse video; dim is dropped. Only
/// half-block pictures (the NavBall) keep a coloured background, and never the same index as their foreground.
bool neutral(Rgb c) { return std::max({c.r, c.g, c.b}) - std::min({c.r, c.g, c.b}) < 48; }

/// The nearest chromatic entry (never black, white or grey, which a palette may make the background).
int chromatic(Rgb c) {
    int best = 1, bd = 1 << 30;
    for (int i : {1, 2, 3, 4, 5, 6, 9, 10, 11, 12, 13, 14}) {
        const int d = distance2(c, vga16()[size_t(i)]);
        if (d < bd) bd = d, best = i;
    }
    return best;
}

void safe16(const Buffer& b, Cell& c, int x, int y) {
    // The scene's own background (tinted a little in the mono themes); a panel highlight is further away.
    auto plain = [&](Rgb v) { return distance2(v, b.bg()) < 1200; };
    uint8_t attr = c.attr & (BOLD | UNDERLINE | REVERSE);
    auto ink = [&](Rgb v) {  // a foreground: the default for greys, else a chromatic index
        if (neutral(v)) {
            attr |= DEFFG;
            return b.fg();
        }
        return vga16()[size_t(chromatic(v))];
    };
    const bool picture = (c.ch == U'▀' || c.ch == U'▄') && c.fg != c.bg && !plain(c.bg);
    if (picture) {  // ordered dither per pixel
        const int f = nearest_vga(dither(c.fg, x, 2 * y), 16), g = nearest_vga(dither(c.bg, x, 2 * y + 1), 8);
        c.attr = attr;
        if (f == g) {  // both halves the same index: a reverse-video block
            c.ch = U' ';
            c.fg = vga16()[size_t(f)];
            c.bg = b.bg();
            c.attr |= REVERSE | DEFBG;
        } else {
            c.fg = vga16()[size_t(f)], c.bg = vga16()[size_t(g)];
        }
        return;
    }
    if (plain(c.bg)) {  // ink on the default background
        c.fg = ink(c.fg);
    } else if (c.ch == U' ' && c.fg == c.bg) {  // a solid fill: reverse video of its colour
        c.fg = ink(c.bg);
        attr |= REVERSE;
    } else if (luminance(c.bg) < 100) {  // a dark highlight (title bar, selection): reverse video of the defaults
        c.fg = b.fg();
        attr |= REVERSE | DEFFG;
    } else {  // text on a bright fill (a caution): reverse video of the fill colour
        c.fg = ink(c.bg);
        attr |= REVERSE;
    }
    c.bg = b.bg();
    c.attr = attr | DEFBG;
}

}  // namespace

void convert(Buffer& b, Tier tier) {
    if (tier == Tier::T3) return;
    for (int y = 0; y < b.height(); ++y) {
        for (int x = 0; x < b.width(); ++x) {
            Cell& c = b.at(x, y);
            if (tier == Tier::T2) {
                c.fg = xterm_colour(nearest_xterm(c.fg));
                c.bg = xterm_colour(nearest_xterm(c.bg));
                continue;
            }
            if (tier == Tier::T1) {
                if (is_braille(c.ch)) {
                    int n = 0;
                    for (int k = 0; k < 8; ++k) n += int((c.ch - 0x2800) >> k) & 1;
                    c.ch = n <= 2 ? U'·' : n <= 4 ? U'∙' : U'■';
                }
                switch (c.ch) {
                    case U'▏': case U'▎': c.ch = U' '; break;
                    case U'▍': case U'▋': c.ch = U'▌'; break;
                    case U'▊': case U'▉': c.ch = U'█'; break;
                    case U'▁': case U'▂': c.ch = U'_'; break;
                    case U'▃': case U'▅': c.ch = U'▄'; break;
                    case U'▆': case U'▇': c.ch = U'█'; break;
                    case U'╭': c.ch = U'┌'; break;
                    case U'╮': c.ch = U'┐'; break;
                    case U'╰': c.ch = U'└'; break;
                    case U'╯': c.ch = U'┘'; break;
                    // seven-segment digits: the console font has only light lines
                    case U'┏': c.ch = U'┌'; break;
                    case U'┓': c.ch = U'┐'; break;
                    case U'┗': c.ch = U'└'; break;
                    case U'┛': c.ch = U'┘'; break;
                    case U'┣': c.ch = U'├'; break;
                    case U'┫': c.ch = U'┤'; break;
                    case U'╋': c.ch = U'┼'; break;
                    case U'━': c.ch = U'─'; break;
                    case U'┃': case U'╻': case U'╹': c.ch = U'│'; break;
                    default: break;
                }
                safe16(b, c, x, y);
                continue;
            }
            // T0: VT100. Monochrome, ASCII and the DEC line set; bright text is bold, light backgrounds reverse.
            uint8_t attr = c.attr & (BOLD | UNDERLINE | REVERSE);
            if (is_braille(c.ch)) c.ch = U'.';
            auto dec = dec_line().find(c.ch);
            if (dec != dec_line().end()) {
                c.ch = char32_t(dec->second);
                attr |= DECGFX;
            } else if (c.ch > 126) {
                auto a = ascii_map().find(c.ch);
                c.ch = a == ascii_map().end() ? U'?' : char32_t(a->second);
            }
            if (luminance(c.fg) > 200) attr |= BOLD;
            if (luminance(c.bg) >= 100 && !(c.attr & REVERSE)) attr |= REVERSE;
            c.attr = attr;
            c.fg = b.fg();
            c.bg = b.bg();
        }
    }
}

}  // namespace ksphmi::tui
