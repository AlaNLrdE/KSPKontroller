// ksptui cell grid and VT encoder (tui_cells.hpp).
#include "tui_cells.hpp"

#include <algorithm>
#include <cstdio>

#include "tui_gfx.hpp"

namespace ksphmi::tui {

double luminance(Rgb c) { return 0.3 * c.r + 0.59 * c.g + 0.11 * c.b; }

const char* tier_name(Tier t) {
    switch (t) {
        case Tier::T0: return "t0";
        case Tier::T1: return "t1";
        case Tier::T2: return "t2";
        case Tier::T3: return "t3";
    }
    return "t3";
}

const char* tier_label(Tier t) {
    switch (t) {
        case Tier::T0: return "VT100";
        case Tier::T1: return "16 colours";
        case Tier::T2: return "256 colours";
        case Tier::T3: return "truecolor";
    }
    return "truecolor";
}

std::optional<Tier> parse_tier(const std::string& text) {
    std::string t;
    for (char c : text) t += char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    if (t == "t0" || t == "0" || t == "vt100") return Tier::T0;
    if (t == "t1" || t == "1" || t == "16") return Tier::T1;
    if (t == "t2" || t == "2" || t == "256") return Tier::T2;
    if (t == "t3" || t == "3" || t == "truecolor" || t == "24bit") return Tier::T3;
    return std::nullopt;
}

std::u32string utf8_decode(const std::string& s) {
    std::u32string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (n < 0 || i + size_t(n) >= s.size() + (n == 0 ? 1 : 0)) {  // a bad lead byte or a cut sequence
            out += U'�';
            ++i;
            continue;
        }
        char32_t cp = n == 0 ? c : n == 1 ? (c & 0x1F) : n == 2 ? (c & 0x0F) : (c & 0x07);
        bool ok = true;
        for (int k = 1; k <= n; ++k) {
            const unsigned char d = static_cast<unsigned char>(s[i + size_t(k)]);
            if ((d >> 6) != 2) {
                ok = false;
                break;
            }
            cp = cp << 6 | (d & 0x3F);
        }
        if (!ok) {
            out += U'�';
            ++i;
            continue;
        }
        out += cp;
        i += size_t(n) + 1;
    }
    return out;
}

void utf8_append(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += char(c);
    } else if (c < 0x800) {
        out += char(0xC0 | (c >> 6));
        out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += char(0xE0 | (c >> 12));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    } else {
        out += char(0xF0 | (c >> 18));
        out += char(0x80 | ((c >> 12) & 0x3F));
        out += char(0x80 | ((c >> 6) & 0x3F));
        out += char(0x80 | (c & 0x3F));
    }
}

int text_width(const std::string& text) { return int(utf8_decode(text).size()); }

Buffer::Buffer(int w, int h, Rgb fg, Rgb bg)
    : w_(std::max(0, w)), h_(std::max(0, h)), fg_(fg), bg_(bg),
      cells_(size_t(w_) * size_t(h_), Cell{U' ', fg, bg, 0}), modes_(size_t(h_), LineMode::Normal) {}

void Buffer::put(int x, int y, char32_t ch, std::optional<Rgb> fg, std::optional<Rgb> bg, uint8_t attr) {
    if (!inside(x, y)) return;
    Cell& c = at(x, y);
    // Names come from the game (a downloaded craft too): a control character must never reach the terminal.
    if (ch < 0x20 || (ch >= 0x7F && ch < 0xA0)) ch = U'?';
    c.ch = ch;
    if (fg) c.fg = *fg;
    if (bg) c.bg = *bg;
    c.attr = attr;
}

int Buffer::text(int x, int y, const std::string& s, std::optional<Rgb> fg, std::optional<Rgb> bg, uint8_t attr) {
    for (char32_t ch : utf8_decode(s)) put(x++, y, ch, fg, bg, attr);
    return x;
}

int Buffer::text_right(int right, int y, const std::string& s, std::optional<Rgb> fg, std::optional<Rgb> bg,
                       uint8_t attr) {
    const int x = right - text_width(s);
    text(x, y, s, fg, bg, attr);
    return x;
}

void Buffer::fill(int x, int y, int w, int h, Rgb bg, char32_t ch, std::optional<Rgb> fg) {
    for (int yy = y; yy < y + h; ++yy)
        for (int xx = x; xx < x + w; ++xx) put(xx, yy, ch, fg, bg);
}

void Buffer::box(int x, int y, int w, int h, BoxStyle style, Rgb fg, const std::string& title,
                 std::optional<Rgb> title_fg) {
    static const char32_t* const sets[] = {U"┌┐└┘─│", U"┏┓┗┛━┃", U"╔╗╚╝═║", U"╭╮╰╯─│"};
    const char32_t* s = sets[int(style)];
    if (w < 2 || h < 2) return;
    put(x, y, s[0], fg);
    put(x + w - 1, y, s[1], fg);
    put(x, y + h - 1, s[2], fg);
    put(x + w - 1, y + h - 1, s[3], fg);
    for (int i = 1; i < w - 1; ++i) put(x + i, y, s[4], fg), put(x + i, y + h - 1, s[4], fg);
    for (int j = 1; j < h - 1; ++j) put(x, y + j, s[5], fg), put(x + w - 1, y + j, s[5], fg);
    if (!title.empty()) text(x + 2, y, " " + title + " ", title_fg ? *title_fg : fg, std::nullopt, BOLD);
}

std::string Buffer::row(int y) const {
    std::string out;
    for (int x = 0; x < w_; ++x) {
        const Cell& c = at(x, y);
        utf8_append(out, c.attr & DECGFX ? dec_to_unicode(c.ch) : c.ch);
    }
    return out;
}

std::string Buffer::text_dump() const {
    std::string out;
    for (int y = 0; y < h_; ++y) {
        if (modes_[size_t(y)] != LineMode::Normal) out += modes_[size_t(y)] == LineMode::DoubleTop ? "#3" : "#4";
        out += row(y);
        out += '\n';
    }
    return out;
}

std::string Buffer::attr_dump() const {
    static const char digits[] = "0123456789abcdefghijklmnopqrstuv";
    std::string out;
    for (int y = 0; y < h_; ++y) {
        for (int x = 0; x < w_; ++x) out += digits[at(x, y).attr & 31];
        out += '\n';
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------- encoder

int Encoder::xterm_index(Rgb c) {
    auto it = xterm_cache_.find(c.packed());
    if (it != xterm_cache_.end()) return it->second;
    const int i = nearest_xterm(c);
    xterm_cache_.emplace(c.packed(), i);
    return i;
}

std::string Encoder::pen(const Cell& c) {
    std::string s = "\x1b[0";
    if (c.attr & BOLD) s += ";1";
    if (c.attr & DIM) s += ";2";
    if (c.attr & UNDERLINE) s += ";4";
    if (c.attr & REVERSE) s += ";7";
    char buf[64];
    switch (tier_) {
        case Tier::T3:
            std::snprintf(buf, sizeof buf, ";38;2;%d;%d;%d;48;2;%d;%d;%d", c.fg.r, c.fg.g, c.fg.b, c.bg.r, c.bg.g,
                          c.bg.b);
            s += buf;
            break;
        case Tier::T2:
            std::snprintf(buf, sizeof buf, ";38;5;%d;48;5;%d", xterm_index(c.fg), xterm_index(c.bg));
            s += buf;
            break;
        case Tier::T1: {
            const int f = nearest_vga(c.fg, 16), b = nearest_vga(c.bg, 8);
            std::snprintf(buf, sizeof buf, ";%d;%d", (c.attr & DEFFG) ? 39 : f < 8 ? 30 + f : 90 + f - 8,
                          (c.attr & DEFBG) ? 49 : 40 + b);
            s += buf;
            break;
        }
        case Tier::T0: break;
    }
    return s + "m";
}

std::string Encoder::frame(const Buffer& next) {
    std::string out;
    if (sync_) out += "\x1b[?2026h";
    const bool full = !valid_ || front_.width() != next.width() || front_.height() != next.height();
    if (full) out += "\x1b[0m\x1b(B\x1b[H\x1b[2J";
    int cx = -1, cy = -1;
    std::optional<Cell> current;  // the pen in use (character ignored); unknown at the start of a frame
    bool dec = false;
    auto move = [&](int x, int y) {
        if (cy == y && cx == x) return;
        char buf[32];
        if (cy == y && x > cx && x - cx <= 4)
            std::snprintf(buf, sizeof buf, "\x1b[%dC", x - cx);
        else
            std::snprintf(buf, sizeof buf, "\x1b[%d;%dH", y + 1, x + 1);
        out += buf;
        cx = x, cy = y;
    };
    for (int y = 0; y < next.height(); ++y) {
        const LineMode mode = next.line_mode(y);
        const LineMode old = full ? LineMode::Normal : front_.line_mode(y);
        bool whole = full || mode != old;
        const int cols = mode == LineMode::Normal ? next.width() : next.width() / 2;
        if (!whole && mode != LineMode::Normal)
            for (int x = 0; x < cols && !whole; ++x) whole = next.at(x, y) != front_.at(x, y);
        if (mode != old || (full && (mode != LineMode::Normal || ever_double_))) {
            move(0, y);
            out += mode == LineMode::DoubleTop ? "\x1b#3" : mode == LineMode::DoubleBottom ? "\x1b#4" : "\x1b#5";
        }
        if (mode != LineMode::Normal) ever_double_ = true;
        for (int x = 0; x < cols; ++x) {
            const Cell& c = next.at(x, y);
            if (!whole && c == front_.at(x, y)) continue;
            move(x, y);
            if (!current || current->fg != c.fg || current->bg != c.bg || (current->attr & ~DECGFX) != (c.attr & ~DECGFX)) {
                if (tier_ != Tier::T0 || !current || (current->attr & ~DECGFX) != (c.attr & ~DECGFX)) out += pen(c);
                current = c;
            }
            const bool want_dec = c.attr & DECGFX;
            if (want_dec != dec) {
                out += want_dec ? "\x1b(0" : "\x1b(B";
                dec = want_dec;
            }
            utf8_append(out, c.ch);
            ++cx;
            if (cx >= next.width()) cx = -1, cy = -1;  // pending wrap: the next cell always gets an explicit move
        }
    }
    if (dec) out += "\x1b(B";
    out += "\x1b[0m";
    if (sync_) out += "\x1b[?2026l";
    front_ = next;
    valid_ = true;
    return out;
}

}  // namespace ksphmi::tui
