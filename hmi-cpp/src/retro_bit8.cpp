// The pixel variants' materials and screens (retro_pixel.hpp): PixelPainter, the controls of the shared
// compositions in the skin's own idiom, and PixelSkin, its header, INSTRUMENTS, waiting, facility and editor screens.
// Everything here draws on the logical canvas in whole pixels; sizes are faces of the bitmap font, not text units.
#include "retro_pixel.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <stdexcept>

#include "audio.hpp"
#include "buildinfo.hpp"
#include "cautions.hpp"
#include "config.hpp"
#include "display.hpp"
#include "events.hpp"
#include "facilitytouch.hpp"
#include "scansatscene.hpp"
#include "fleet.hpp"
#include "fmt.hpp"
#include "gameskin.hpp"
#include "gauges.hpp"
#include "gputextures.hpp"
#include "log.hpp"
#include "mechjebpage.hpp"
#include "navball.hpp"
#include "resource_ui.hpp"
#include "scenes.hpp"
#include "shipreport.hpp"
#include "theme.hpp"
#include "tracking.hpp"

namespace ksphmi {

namespace {
// Meanings handed to the materials (never drawn as given: the materials pick the palette colour).
constexpr Color AMBER = theme::WARN, RED = theme::BAD;

std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
std::string number(double v, int dp = 0) { return std::isfinite(v) ? fmt::str("%.*f", dp, v) : "--"; }

// ---------------------------------------------------------------------------------------------- lettering
// Three rules for text that does not fit (owner, 2026-12-06):
//  * a key or lamp legend is never cut with dots: the tiny face, then two rows, then its short form
//    (pixel::short_legend), then (a legend the table does not know) whole characters without dots;
//  * free text (a part name, a contract title) is cut after a whole word, without dots, when a good part of it
//    stays and nothing with a figure is dropped;
//  * only a single long word is cut inside, and then it ends in "..".
// The faces by the size that selects them on this canvas (Canvas::bitmap_font): the tiny 3x5 face, and 5x7 at 1x,
// 2x and 3x.
enum Face { TINY, ONE, TWO, THREE };
float units_of(const Canvas& c, Face f) {
    switch (f) {
        case TINY: return 1.9f;
        case ONE: return float(std::max(2.2, 7.5 / c.u));
        case TWO: return float(17.5 / c.u);
        case THREE: break;
    }
    return float(27.5 / c.u);
}
Face face_of(const Canvas& c, float units) {
    const double px = units * c.u;
    return px < 7.0 || px <= 2.0 * c.u + .01 ? TINY : px >= 27.0 ? THREE : px >= 17.0 ? TWO : ONE;
}
int width_of(Canvas& c, const std::string& s, Face f) { return c.text_width(c.font(units_of(c, f)), s); }
int height_of(Face f) { return f == TINY ? 5 : 7 * int(f); }
/// A key legend for `room` pixels: as written when it fits in the tiny face, else its short form, else whole
/// characters of it (never dots).
std::string legend_for(Canvas& c, const std::string& s, double room) {
    if (width_of(c, s, TINY) <= room) return s;
    std::string t = pixel::short_legend(s);
    while (t.size() > 1 && width_of(c, t, TINY) > room) {
        t.pop_back();
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
    }
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}
/// The largest face, from `most` down, at which `s` is at most `room` wide (TINY when none is).
Face fitting(Canvas& c, const std::string& s, Face most, double room) {
    for (int f = most; f > TINY; --f)
        if (width_of(c, s, Face(f)) <= room) return Face(f);
    return TINY;
}
/// `s` at `most` or the next smaller face that fits `room`; at the tiny face it is shortened with "..".
Rect put(Canvas& c, const std::string& s, Face most, Color ink, double x, double y, Anchor a, double room = 1e9) {
    if (s.empty()) return Rect();
    const Face f = fitting(c, s, most, room);
    std::string shown = s;
    if (width_of(c, shown, f) > room) {
        // whole words first: cut after the last word that fits when at least two fifths of the text stay
        std::string words = s;
        while (!words.empty() && width_of(c, words, f) > room) {
            const size_t space = words.find_last_of(' ');
            words.resize(space == std::string::npos ? 0 : space);
            while (!words.empty() && words.back() == ' ') words.pop_back();
        }
        // ... and what is dropped holds no figure (a value is never shortened silently)
        const bool figures = s.find_first_of("0123456789", words.size()) != std::string::npos;
        if (!words.empty() && !figures && words.size() * 5 >= s.size() * 2) shown = words;
        else {
            if (width_of(c, "..", f) > room) return Rect();
            while (!shown.empty() && width_of(c, shown + "..", f) > room) {
                size_t end = shown.size() - 1;
                while (end > 0 && (static_cast<unsigned char>(shown[end]) & 0xc0) == 0x80) --end;
                shown.resize(end);
            }
            while (!shown.empty() && shown.back() == ' ') shown.pop_back();
            shown += "..";
        }
    }
    // whole pixels: a centred text of odd height sits on the pixel row, not between two
    const double ay = a == Anchor::Center || a == Anchor::MidLeft || a == Anchor::MidRight ? std::floor(y) + .5 : std::floor(y);
    return c.text(shown, units_of(c, f), ink, std::floor(x), ay, a);
}

void rim(Canvas& c, const Rect& r, Color ink) {
    if (r.w <= 0 || r.h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), 1, ink);
    c.fill_rect(float(r.x), float(r.bottom() - 1), float(r.w), 1, ink);
    c.fill_rect(float(r.x), float(r.y), 1, float(r.h), ink);
    c.fill_rect(float(r.right() - 1), float(r.y), 1, float(r.h), ink);
}
void fill(Canvas& c, const Rect& r, Color ink) {
    if (r.w <= 0 || r.h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), ink);
}

// Sprites of the controls (our own artwork).
const char* const CAUTION_MARK[5] = {"..#..", "..#..", ".###.", ".###.", "#####"};
const char* const WARNING_MARK[5] = {"#####", "#####", "#####", "#####", "#####"};
const char* const CHECK[5] = {"....#", "...##", "#.##.", "###..", ".#..."};
const char* const PADLOCK[7] = {".###.", "#...#", "#...#", "#####", "##.##", "##.##", "#####"};
const char* const BOLT[7] = {"..##.", ".##..", "####.", ".####", "..##.", ".##..", ".#..."};
const char* const DROP[7] = {"..#..", "..#..", ".###.", ".###.", "#####", "#####", ".###."};
const char* const CRATE[7] = {"#####", "#.#.#", "#####", "#.#.#", "#####", "#.#.#", "#####"};
// SAS modes in SAS_MODES_HMI order: HOLD, PRO, RET, N+, N-, R+, R-, TGT, ANTI, NODE.
const char* const MODE_ICONS[10][7] = {
    {"##...##", "#.....#", "...#...", "..###..", "...#...", "#.....#", "##...##"},
    {"..###..", ".#...#.", "#..#..#", "#.###.#", "#..#..#", ".#...#.", "..###.."},
    {"..###..", ".#...#.", "##.#.##", "#..#..#", "##.#.##", ".#...#.", "..###.."},
    {"...#...", "..#.#..", "..#.#..", ".#...#.", ".#.#.#.", "#.....#", "#######"},
    {"#######", "#.....#", ".#.#.#.", ".#...#.", "..#.#..", "..#.#..", "...#..."},
    {"#.....#", ".#####.", ".#...#.", ".#.#.#.", ".#...#.", ".#####.", "#.....#"},
    {"...#...", ".#####.", ".#...#.", "##...##", ".#...#.", ".#####.", "...#..."},
    {"...#...", "..###..", ".#...#.", "##.#.##", ".#...#.", "..###..", "...#..."},
    {"#.....#", ".#...#.", "..#.#..", "...#...", "..#.#..", ".#...#.", "#.....#"},
    {"#######", "#.....#", "#.###.#", "#.###.#", "#.###.#", "#.....#", "#######"},
};

/// The skin's materials for its own screens.
struct Mat {
    Canvas& c;
    const PixelStyle& S;
    double u, now;
    Mat(Canvas& canvas, const PixelStyle& style, double t = 0) : c(canvas), S(style), u(canvas.u), now(t) {}

    /// The palette colour of a meaning: AMBER the caution, RED the warning, anything else as given.
    Color ink_of(Color k) const { return k == AMBER ? S.caution : k == RED ? S.warning : k; }
    Rect text(const std::string& s, float size, Color ink, double x, double y, Anchor a, double room = 1e9) {
        return put(c, s, face_of(c, size), ink_of(ink), x, y, a, room);
    }
    Rect group_title(const Rect& r, const std::string& title) {
        return Rect(r.x + 4, r.y, std::min(r.w - 8, width_of(c, title, ONE) + 6), 8);
    }
    /// A dialog-box window with its amber title in the top rule.
    void group(const Rect& r, const std::string& title) {
        pixel::window(c, S, r, title);
        if (title.empty()) {
            c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, ""});
            return;
        }
        const Rect band = Rect::f(r.x, r.y, r.w, 3.4 * u);
        const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band, title});
        const double room = r.w - 14;
        const Face f = fitting(c, title, ONE, room);
        const int w = std::min(int(room), width_of(c, title, f));
        fill(c, Rect(r.x + 5, r.y, w + 4, 8), S.black);
        put(c, title, f, S.caution, r.x + 7, r.y + (f == TINY ? 1 : 0), Anchor::TopLeft, room);
    }
    /// A tile key (PixelPainter::tile's drawing).
    void tile(const Rect& r, const std::string& label, std::optional<Color> lit, bool caution = false, bool warning = false,
              Face most = ONE) {
        if (r.w < 3 || r.h < 3) return;
        if (lit) c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the lit face hides the unlit legend
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
        const bool blink_off = warning && std::fmod(now, 1.0) >= .5;
        fill(c, r, lit ? (blink_off ? S.black : S.ink) : S.dim);
        fill(c, r.inflate(-2, -2), lit ? *lit : S.key);
        if (lit && r.h >= 6) fill(c, Rect(r.x + 1, r.bottom() - 2, r.w - 2, 1), S.black);
        const Color ink = lit ? S.black : S.edge;
        std::string s = label;  // as written (text hooks and tests look it up); the faces fold it to capitals
        if (s.empty()) return;
        double room = r.w - 4;
        const int cy = r.y + (r.h - (lit ? 1 : 0)) / 2;
        Face f = r.h >= 9 ? fitting(c, s, r.h >= 18 ? most : std::min(most, ONE), room) : TINY;
        if (f == TINY) room = r.w - 2;  // the tiny face ends in its own blank column
        // two rows at 5x7 before one row at 3x5, when the legend has two words and the tile the height; two rows
        // at 3x5 before a short form
        const size_t space = s.find(' ');
        if (f == TINY && space != std::string::npos && s.find(' ', space + 1) == std::string::npos) {
            const std::string a = s.substr(0, space), b = s.substr(space + 1);
            if (r.h >= 20 && most >= ONE && width_of(c, a, ONE) <= room && width_of(c, b, ONE) <= room) {
                put(c, a, ONE, ink, r.centerx(), cy - 4, Anchor::Center, room);
                put(c, b, ONE, ink, r.centerx(), cy + 5, Anchor::Center, room);
                return;
            }
            if (r.h >= 15 && width_of(c, s, TINY) > room && width_of(c, a, TINY) <= room && width_of(c, b, TINY) <= room) {
                put(c, a, TINY, ink, r.centerx(), cy - 3, Anchor::Center, room);
                put(c, b, TINY, ink, r.centerx(), cy + 4, Anchor::Center, room);
                return;
            }
        }
        if (f == TINY) s = legend_for(c, s, room);
        const int tw = std::min(int(room), width_of(c, s, f));
        if ((caution || warning) && lit && tw + 14 <= room) {  // the non-hue mark (S-004)
            if (warning) pixel::sprite(c, WARNING_MARK, r.centerx() - tw / 2 - 4, cy + 1, S.black);
            else pixel::sprite(c, CAUTION_MARK, r.centerx() - tw / 2 - 4, cy + 1, S.black);
            put(c, s, f, ink, r.centerx() + 4, cy, Anchor::Center, room - 8);
            return;
        }
        put(c, s, f, ink, r.centerx(), cy, Anchor::Center, room);
    }
    void button(const Rect& r, const std::string& label, bool active, Color on, Face most = ONE) {
        const bool caution = on == AMBER, warning = on == RED;
        tile(r, label, active ? std::optional<Color>(ink_of(on)) : std::nullopt, caution, warning, most);
    }
    /// A boxed value cell: the grey caption top left, the value below it as a large number and a small unit.
    /// `most` and `caption`: the faces a row of cells shares (its smallest), so no cell letters larger than its
    /// neighbours.
    void metric(const Rect& r, const std::string& label, const std::string& value, Color ink, bool art, Face most = THREE,
                Face caption = ONE) {
        if (art) {
            rim(c, r, S.dim);
            const Rect title = Rect(r.x, r.y, r.w, 10);
            const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, title, title, label});
            put(c, label, caption, S.dim, r.x + 3, r.y + 2, Anchor::TopLeft, r.w - 6);
            return;
        }
        const bool caution = ink == AMBER, warning = ink == RED;
        double room = r.w - 6;
        const int cy = r.y + 10 + (r.h - 11) / 2;
        if (caution || warning) {
            if (warning) pixel::sprite(c, WARNING_MARK, r.right() - 6, r.y + 5, S.warning);
            else pixel::sprite(c, CAUTION_MARK, r.right() - 6, r.y + 5, S.caution);
        }
        value_text(value, std::min(most, r.h >= 27 ? TWO : ONE), ink_of(ink), r.x + 3, cy, room);
    }
    /// "2400.9 m/s" as a large number and a small unit, left-aligned at (x, cy): the number steps down a face,
    /// then loses its decimals, before anything is cut.
    /// The face value_text() letters the number of `value` in, from `most` down: a row of cells uses the smallest.
    Face value_face(const std::string& value, Face most, double room) {
        std::string num, unit;
        if (!split_number(value, num, unit) || unit.empty()) return std::max(ONE, fitting(c, value, most, room));
        unit = upper(unit);
        for (int f = most; f > ONE; --f)
            if (width_of(c, num, Face(f)) + 2 + width_of(c, unit, ONE) <= room) return Face(f);
        return ONE;
    }
    void value_text(const std::string& value, Face most, Color ink, double x, double cy, double room) {
        std::string num, unit;
        if (!split_number(value, num, unit) || unit.empty()) {
            put(c, value, most, ink, x, cy, Anchor::MidLeft, room);
            return;
        }
        unit = upper(unit);
        for (int pass = 0; pass < 2; ++pass) {
            for (int f = most; f >= ONE; --f) {
                const Face uf = f > ONE ? ONE : ONE;
                const int nw = width_of(c, num, Face(f)), uw = width_of(c, unit, uf);
                if (nw + 2 + uw > room) continue;
                put(c, num, Face(f), ink, x, cy, Anchor::MidLeft);
                // the unit sits on the number's baseline, a degree sign at its top
                const bool high = unit.rfind("\xC2\xB0", 0) == 0;
                put(c, unit, uf, S.dim, x + nw + 2, cy + (high ? -1 : 1) * (height_of(Face(f)) - 7) / 2.0, Anchor::MidLeft);
                return;
            }
            if (const auto dot = num.find('.'); dot != std::string::npos) num.resize(dot);
            else break;
        }
        put(c, value, ONE, ink, x, cy, Anchor::MidLeft, room);
    }
    void bar(const Rect& r, double fraction, Color ink, bool art = false) {
        pixel::meter(c, S, Rect(r.x, r.y, r.w, std::max(5, r.h)), fraction, ink_of(ink), art);
    }
    void rule(double x0, double x1, double y) { fill(c, Rect(int(x0), int(y), int(x1 - x0), 1), S.key); }
};

const Resource* resource(const Snapshot& s, const char* name) {
    if (s.systems)
        for (const auto& r : s.systems->resources)
            if (r.name == name) return &r;
    return nullptr;
}
const std::array<const char*, 6> resource_labels = {"ELECTRIC CHARGE", "LIQUID FUEL", "OXIDIZER",
                                                    "MONOPROPELLANT",  "SOLID FUEL",  "XENON GAS"};
std::vector<std::pair<std::string, std::string>> visible_resources(const Snapshot& s) {
    const auto names = hmi_resource_names(s), labels = hmi_resource_labels(s, resource_labels.data());
    std::vector<std::pair<std::string, std::string>> list;
    for (size_t i = 0; i < names.size(); ++i) {
        auto r = resource(s, names[i].c_str());
        if ((!s.systems || !s.systems->native_resources) && i >= 4 && (!r || r->capacity.value_or(0) <= 0)) continue;
        list.emplace_back(names[i], labels[i]);
    }
    if (list.size() > 6) {
        const auto page = page_slice(list.size(), 6, s.received);
        return {list.begin() + page.begin, list.begin() + page.end};
    }
    return list;
}
Rect ball_rect(const Canvas& c, const Rect& r) { return Rect(r.x, r.y, r.w, r.h - int(5 * c.u)); }
void mode_strip(Mat& p, const Rect& r, const std::string& mode) {
    static const char* labels[] = {"BUILD", "ACTIONS", "CREW & CARGO"};
    const int shown = mode == "actions" ? 1 : mode == "crew" || mode == "cargo" ? 2 : 0;
    for (int i = 0; i < 3; ++i)
        p.button(Rect::f(r.x + i * r.w / 3.0, r.y, r.w / 3.0 - .6 * p.u, r.h), labels[i], i == shown, p.S.accent);
}
struct OrbitScope {
    Display& d;
    bool titles, crt;
    decltype(Display::orbit_label) label;
    decltype(Display::orbit_body) body;
    Display::OrbitStyle style;
    Color well;
    explicit OrbitScope(Display& d)
        : d(d), titles(d.panel_titles), crt(d.orbit_crt), label(d.orbit_label), body(d.orbit_body), style(d.orbit_style),
          well(d.orbit_well) {}
    ~OrbitScope() {
        d.orbit_well = well;
        d.orbit_style = style;
        d.panel_titles = titles;
        d.orbit_crt = crt;
        d.orbit_label = std::move(label);
        d.orbit_body = std::move(body);
    }
};
}  // namespace

// ================================================================================================ the painter
Color PixelPainter::lamp_color(Lamp l) const {
    switch (l) {
        case Lamp::Green: return st_.good;
        case Lamp::White: return st_.accent;
        case Lamp::Amber: return st_.caution;
        case Lamp::Red: return st_.warning;
        case Lamp::Off: break;
    }
    return st_.key;
}

void PixelPainter::frame(Canvas& c, const Rect& r, const std::string& title) { Mat(c, st_, now_).group(r, title); }

void PixelPainter::text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a, double room) {
    if (s.empty()) return;
    put(c, s, face_of(c, readable_units(units)), color, x, y, a, room > 0 ? room : 1e9);
}

int PixelPainter::measure(Canvas& c, const std::string& s, float units) {
    return c.text_width(c.font(readable_units(units)), s);
}

float PixelPainter::lamp_units(Canvas& c, const Rect& r, const std::string& legend) {
    return exact_units(units_of(c, r.h >= 9 && width_of(c, legend, ONE) <= r.w - 4 ? ONE : TINY));
}

void PixelPainter::tile(Canvas& c, const Rect& r, const std::string& legend, std::optional<Color> lit_fill, bool mark,
                        bool warning) {
    // one size for a group of lamps (LegendGroup): never above what the group's longest legend takes
    const Face most = legend_units > 0 ? std::min(ONE, face_of(c, readable_units(legend_units))) : ONE;
    Mat(c, st_, now_).tile(r, legend, lit_fill, mark && !warning, warning, most);
}

void PixelPainter::lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    if (art) tile(c, r, legend, std::nullopt);
    else if (lit != Lamp::Off) tile(c, r, legend, lamp_color(lit), lit == Lamp::Amber || lit == Lamp::Red, lit == Lamp::Red);
}

// A switch is the word pair ON / OFF: the word that applies is shown by palette swap (a filled tile with black
// lettering), the other stays grey. Unknown: neither word is lit. No lever.
void PixelPainter::lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art) {
    const bool wide = r.w >= 40 && r.h < 19;  // side by side when the cell is low and wide
    const Face f = (wide ? r.w >= 44 : r.w >= 22) && r.h >= (wide ? 9 : 19) ? ONE : TINY;
    const int th = height_of(f) + 2, tw = width_of(c, "OFF", f) + 3;
    const Rect top = wide ? Rect(r.centerx() - tw - 1, r.centery() - th / 2, tw, th)
                          : Rect(r.centerx() - tw / 2, r.centery() - th, tw, th);
    const Rect low = wide ? Rect(r.centerx() + 1, top.y, tw, th) : Rect(top.x, top.bottom() + 1, tw, th);
    auto word = [&](const Rect& cell, const char* s, std::optional<Color> lit) {
        if (lit) fill(c, cell, *lit);
        put(c, s, f, lit ? st_.black : st_.dim, cell.centerx() + 1, cell.centery(), Anchor::Center);
    };
    if (art) {
        word(top, "ON", std::nullopt);
        word(low, "OFF", std::nullopt);
        return;
    }
    if (!on) return;
    if (*on) word(top, "ON", fitted ? st_.good : st_.dim);
    else word(low, "OFF", fitted ? st_.edge : st_.dim);
}

void PixelPainter::readout(Canvas& c, const Rect& r, const std::string&, const std::string& text, bool art) {
    if (art) {  // a black well with a rim
        fill(c, r, st_.edge);
        fill(c, r.inflate(-2, -2), st_.black);
        return;
    }
    put(c, text, r.h >= 18 ? TWO : ONE, st_.ink, r.right() - 3, r.centery(), Anchor::MidRight, r.w - 6);
}

void PixelPainter::keycap(Canvas& c, const Rect& r, const std::string& key) {
    if (c.main_of_two) return;  // D-007: nothing on the main screen of two displays is pressed (no key hints)
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, key});
    // a narrow keycap takes the caret notation ("^6" for Ctrl+6), never a cut word
    std::string shown = key;
    if (width_of(c, shown, TINY) > r.w - 2 && shown.rfind("Ctrl+", 0) == 0) shown = "^" + shown.substr(5);
    put(c, legend_for(c, shown, r.w - 2), TINY, st_.dim, r.centerx(), r.centery(), Anchor::Center, r.w - 2);
}

void PixelPainter::bar(Canvas& c, const Rect& r, double fraction, bool art) {
    pixel::meter(c, st_, r, fraction, st_.good, art);
}

// The guard is a striped LOCK tile over the key (guard_cover); lifted, the key shows inside an amber frame with the
// open padlock's bar above it.
void PixelPainter::guard(Canvas& c, const Rect& r, bool open) {
    if (open) {
        rim(c, r.inflate(2, 2), st_.caution);
        fill(c, Rect(r.x + 2, r.y - 3, r.w - 4, 1), st_.caution);
        return;
    }
    pixel::stripes(c, r, st_.caution, st_.black);
}

bool PixelPainter::guard_cover(Canvas& c, const Rect& r, const std::string& legend, Lamp lit) {
    pixel::stripes(c, r, st_.caution, st_.black);
    const int inset = std::max(3, std::min(6, std::min(r.w, r.h) / 5));
    const Rect plate = r.inflate(-inset, -inset);
    c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the closed cover hides the key's own legend
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, plate, {}, {}, legend});
    fill(c, plate, st_.black);
    fill(c, plate.inflate(-2, -2), lit != Lamp::Off ? lamp_color(lit) : st_.key);
    const Color ink = lit != Lamp::Off ? st_.black : st_.ink;
    const double room = plate.w - 3;
    const std::string word = legend_for(c, legend, room);
    const Face f = fitting(c, word, ONE, room);
    const Color mark = lit != Lamp::Off ? st_.black : st_.caution;
    const int lw = width_of(c, "LOCK", TINY);
    if (plate.h >= 22 && plate.w >= lw + 12) {  // the padlock and LOCK over the legend
        pixel::sprite(c, PADLOCK, plate.centerx() - lw / 2 - 3, plate.y + 7, mark);
        put(c, "LOCK", TINY, mark, plate.centerx() + 4, plate.y + 6, Anchor::Center);
        put(c, word, f, ink, plate.centerx() + 1, plate.y + 11 + (plate.h - 13) / 2, Anchor::Center, room);
    } else if (plate.h >= 20) {  // a narrow plate: the padlock alone
        pixel::sprite(c, PADLOCK, plate.centerx(), plate.y + 7, mark);
        put(c, word, f, ink, plate.centerx() + 1, plate.y + 11 + (plate.h - 13) / 2, Anchor::Center, room);
    } else
        put(c, word, f, ink, plate.centerx() + 1, plate.centery(), Anchor::Center, room);
    return true;
}

void PixelPainter::veil(Canvas& c, const Rect& r) {
    // A control that cannot act now: every other pixel black, so it reads one step darker without a blend.
    const Canvas::RetroRaw raw(c);
    for (int y = r.y; y < r.bottom(); y += 2)
        for (int x = r.x + ((y / 2) & 1); x < r.right(); x += 2) c.fill_rect(float(x), float(y), 1, 1, st_.black);
}

void PixelPainter::feedback(Canvas& c, const Rect& r, CockpitInput::Feedback f, double now) {
    if (f == CockpitInput::Feedback::None) return;
    if (f == CockpitInput::Feedback::Rejected) {
        if (std::fmod(now, .4) < .25) rim(c, r.inflate(2, 2), st_.caution), rim(c, r.inflate(4, 4), st_.caution);
        return;
    }
    rim(c, r.inflate(2, 2), st_.ink);
}

// A menu entry: the mode's icon and its legend on the window's black, no key around it; the chosen entry is shown
// by palette swap (a filled bar with black lettering) with the blinking arrow cursor at its left.
void PixelPainter::sas_mode(Canvas& c, const Rect& r, int index, const std::string& legend, Lamp lit, bool art) {
    if (!art && lit == Lamp::Off) return;
    const bool chosen = !art;
    if (chosen) c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    const Rect bar = Rect(r.x + 6, r.y + 1, r.w - 7, r.h - 2);
    if (chosen) {
        fill(c, r, st_.black);
        fill(c, bar, lamp_color(lit));
        pixel::cursor(c, st_, r.x + 3, r.centery(), now_, st_.ink);
    } else {  // the entry's own row: a dotted rule under it
        const Canvas::RetroRaw raw(c);
        for (int x = bar.x; x < bar.right(); x += 2) c.fill_rect(float(x), float(r.bottom() - 1), 1, 1, st_.key);
    }
    const Color ink = chosen ? st_.black : st_.edge;
    // the icon only where the legend keeps its 5x7 face beside it (a row never mixes faces for an icon's sake)
    const bool icon = index >= 0 && index < 10 && r.h >= 9 &&
                      (width_of(c, legend, ONE) + 13 <= bar.w ||
                       (width_of(c, legend, ONE) > bar.w - 2 && width_of(c, legend, TINY) + 13 <= bar.w));
    const double room = bar.w - (icon ? 11 : 2);
    const std::string word = legend_for(c, legend, room);
    const Face f = r.h >= 9 ? fitting(c, word, ONE, room) : TINY;
    const int tw = std::min(int(room), width_of(c, word, f)), total = tw + (icon ? 10 : 0);
    const int x = bar.centerx() - total / 2;
    if (icon) pixel::sprite(c, MODE_ICONS[index], 7, x + 4, r.centery() + 1, ink);
    put(c, word, f, ink, x + (icon ? 10 : 0), r.centery(), Anchor::MidLeft, room);
}

void PixelPainter::choice(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    sas_mode(c, r, -1, legend, lit, art);
}

// An action group is a numbered slot: an empty socket (a black tile with a grey rim and the number), filled with
// the lit colour and the word ON when the group is on.
void PixelPainter::group_key(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    if (!art && lit == Lamp::Off) return;
    if (!art) c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    fill(c, r, art ? st_.dim : st_.ink);
    fill(c, r.inflate(-2, -2), art ? st_.black : lamp_color(lit));
    if (art) {  // the socket's corner pins
        for (const auto& [dx, dy] : {std::pair{2, 2}, std::pair{r.w - 4, 2}, std::pair{2, r.h - 4}, std::pair{r.w - 4, r.h - 4}})
            fill(c, Rect(r.x + dx, r.y + dy, 2, 2), st_.key);
    }
    const bool word = !art && r.h >= 26 && r.w >= 12;
    const Face f = r.h >= 20 && width_of(c, legend, TWO) <= r.w - 4 ? TWO : ONE;
    put(c, legend, f, art ? st_.edge : st_.black, r.centerx() + 1, r.centery() - (word ? 3 : 0), Anchor::Center, r.w - 4);
    if (word) put(c, "ON", TINY, st_.black, r.centerx() + 1, r.bottom() - 6, Anchor::Center);
}

// MechJeb's menu column: a menu entry per module, the shown page chosen (palette swap and cursor); a working module
// carries a green block at its right edge (two blocks while it flies the ship). The touch screen's home list is a
// list window of menu entries (title over its one-line description, a dotted rule between entries); a working
// module has the blinking cursor at its left and RUNNING / FLYING at its right.
bool PixelPainter::module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                              const std::string& summary, bool home, bool shown, int run, bool art) {
    if (home) {
        const int tx = face.x + 12, ty = face.y + int(face.h * .36), sy = face.y + int(face.h * .72);
        const double room = face.w * .62;
        if (art) {
            if (title == MJ_MODULES[MJ_HOME_ORDER[0]].title) {  // the list's window, once: around every row
                const MechJebLayout l = mechjeb_layout(c, MjPage::Menu, -1, 0, true);
                int x0 = face.x, y0 = face.y, x1 = face.right(), y1 = face.bottom();
                for (const MjItem& item : l.items)
                    if (item.ctl.kind == MjControl::Module)
                        x0 = std::min(x0, item.face.x), y0 = std::min(y0, item.face.y), x1 = std::max(x1, item.face.right()),
                        y1 = std::max(y1, item.face.bottom());
                const Rect all(x0, y0, x1 - x0, y1 - y0);
                fill(c, all.inflate(4, 4), st_.ink);  // (inflate grows by half its argument a side)
                fill(c, all.inflate(2, 2), st_.black);
            }
            const Canvas::Owned own(c, {Canvas::LayoutBox::Key, face, {}, {}, title});
            {
                const Canvas::RetroRaw raw(c);
                for (int x = face.x + 3; x < face.right() - 3; x += 2) c.fill_rect(float(x), float(face.bottom() - 1), 1, 1, st_.key);
                c.fill_rect(float(face.x + 4), float(ty - 1), 3, 3, st_.dim);  // the entry's bullet
                c.fill_rect(float(face.x + 5), float(ty), 1, 1, st_.black);
            }
            put(c, title, ONE, st_.ink, tx, ty, Anchor::MidLeft, room);
            put(c, summary, ONE, st_.dim, tx, sy, Anchor::MidLeft, face.w - 16);
        } else if (run) {
            const Rect mark(face.x + 2, ty - 5, 9, 11);
            fill(c, mark, st_.black);
            c.layout_box({Canvas::LayoutBox::Cover, mark, {}, {}, ""});
            pixel::cursor(c, st_, face.x + 7, ty, now_, st_.good);
            put(c, run == 2 ? "FLYING" : "RUNNING", ONE, st_.good, face.right() - 4, ty, Anchor::MidRight, face.w * .3);
        }
        return true;
    }
    choice(c, face, legend, shown && !art ? Lamp::White : Lamp::Off, art);
    if (!art && run) {
        const int h = std::max(3, std::min(5, face.h - 4));
        for (int i = 0; i < run; ++i) {
            const Rect b = Rect(face.right() - 8 - i * 5, face.centery() - h / 2, 4, h);
            fill(c, b.inflate(1, 1), st_.black);
            fill(c, b, st_.good);
        }
    }
    return true;
}

// A finished contract's badge: a lit tile (palette swap), never a rounded lamp.
bool PixelPainter::badge(Canvas& c, const Rect& r, const std::string& word, Lamp lit) {
    fill(c, r, st_.ink);
    fill(c, r.inflate(-1, -1), lamp_color(lit));
    put(c, word, fitting(c, word, ONE, r.w - 4), st_.black, r.centerx() + 1, r.centery(), Anchor::Center, r.w - 4);
    return true;
}

// GLANCE's throttle: the block meter, whole in one pass.
bool PixelPainter::meter(Canvas& c, const Rect& r, double fraction) {
    pixel::meter(c, st_, r, fraction, st_.good, true);
    pixel::meter(c, st_, r, fraction, st_.good, false);
    return true;
}

// ---------------------------------------------------------------------------------------------- title screen
// The waiting screens as an 8-bit title screen in our own style (owner, 2026-12-06): a slow twinkling starfield, a
// planet horizon with a small rocket over it, and the status as a blinking prompt line. All live-pass sprites and
// single pixels (a few dozen stars), kept out of every text row.
namespace {
/// `count` stars at fixed places of `area`, each stepping key -> dim -> ink -> dim on its own phase (about 3 s a
/// cycle); every eighth one is a four-point star while it is brightest.
void title_stars(Canvas& c, const PixelStyle& st, const Rect& area, double now, int count, uint32_t seed) {
    if (area.w < 8 || area.h < 4) return;
    const Canvas::RetroRaw raw(c);
    uint32_t h = seed * 2654435761u + 0x9E3779B9u;
    auto next = [&h] {
        h ^= h << 13, h ^= h >> 17, h ^= h << 5;
        return h;
    };
    for (int i = 0; i < count; ++i) {
        const int x = area.x + 1 + int(next() % uint32_t(area.w - 2)), y = area.y + 1 + int(next() % uint32_t(area.h - 2));
        const int step = int(std::floor(now * 1.3 + (next() % 400) / 100.0)) & 3;
        const Color ink = step == 0 ? st.key : step == 2 ? st.ink : st.dim;
        c.fill_rect(float(x), float(y), 1, 1, ink);
        if (i % 8 == 0 && step == 2 && x > area.x + 1 && x < area.right() - 2 && y > area.y + 1 && y < area.bottom() - 2) {
            c.fill_rect(float(x - 1), float(y), 3, 1, ink);
            c.fill_rect(float(x), float(y - 1), 1, 3, ink);
        }
    }
}
/// A planet's limb along the foot of `area` (sea with land patches under a light rim) and a small rocket climbing
/// over it, its flame flickering between two frames.
void title_horizon(Canvas& c, const PixelStyle& st, const Rect& area, double now) {
    if (area.w < 30 || area.h < 24) return;
    {
        const Canvas::RetroRaw raw(c);
        const int sag = std::min(8, area.h / 4);  // how far the limb falls from its crest to the edges
        const double half = area.w / 2.0;
        for (int x = area.x; x < area.right(); ++x) {
            const double t = (x + .5 - area.centerx()) / half;
            const int top = area.bottom() - sag - 3 + int(std::lround(sag * t * t));
            const uint32_t n = uint32_t(x - area.x) * 2654435761u;
            const bool land = ((x - area.x) / 9 + (n >> 28) / 9) % 3 == 1;
            c.fill_rect(float(x), float(top), 1, 1, st.accent);
            if (area.bottom() - top - 1 > 0) c.fill_rect(float(x), float(top + 1), 1, float(area.bottom() - top - 1), land ? st.land : st.sea);
        }
    }
    static const char* const ROCKET[11] = {"...#...", "..###..", "..###..", ".#####.", ".#.#.#.", ".#####.",
                                           ".#####.", ".#####.", "#######", "##.#.##", "#..#..#"};
    static const char* const FLAME_A[4] = {".###.", ".###.", "..#..", "..#.."};
    static const char* const FLAME_B[3] = {".###.", "..#..", "....."};
    const int bob = std::fmod(now, 2.0) < 1.0 ? 0 : 1;
    const double rx = area.centerx() + area.w * .18, ry = area.bottom() - std::min(8, area.h / 4) - 16 - bob;
    pixel::sprite(c, ROCKET, rx, ry, st.ink);
    {
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(std::floor(rx)), float(std::floor(ry) - 1), 1, 1, st.warning);  // the porthole
    }
    if (std::fmod(now, .4) < .2) pixel::sprite(c, FLAME_A, rx, ry + 8, st.caution);
    else pixel::sprite(c, FLAME_B, rx, ry + 7, st.caution);
}
/// The prompt line: `text` shown for the first half of every second (1 Hz).
void title_prompt(Canvas& c, const std::string& text, Color ink, double cx, double y, double room, double now) {
    if (std::fmod(now, 1.0) < .5) put(c, text, ONE, ink, cx, y, Anchor::Center, room);
}
}  // namespace

// ================================================================================================ the skin
PixelSkin::PixelSkin(Display& display, RetroVariant variant)
    : d_(display), variant_(variant), st_(pixel_style(variant)), net_(display.config().krpc.address) {}
PixelSkin::~PixelSkin() { gpu::destroy(panel_); }

void PixelSkin::build(const Snapshot& s, const std::string& key) {
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, d_.w(), d_.h(), 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) throw std::runtime_error(SDL_GetError());
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
    if (!renderer) {
        SDL_FreeSurface(surface);
        throw std::runtime_error(SDL_GetError());
    }
    try {
        {
            Canvas art(renderer, d_.w(), d_.h(), false);
            art.same_screen_as(d_.canvas());
            if (!art.retro) art.retro = pixel_guard(variant_);
            paint(art, true, s, 0);
            art.flush();
        }
        SDL_RenderPresent(renderer);
        SDL_Texture* t = gpu::from_surface(d_.canvas().renderer(), surface);
        if (!t) throw std::runtime_error(SDL_GetError());
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
        gpu::destroy(panel_);
        panel_ = t;
        key_ = key;
        ++builds;
    } catch (...) {
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
        throw;
    }
    SDL_DestroyRenderer(renderer);
    SDL_FreeSurface(surface);
}

void PixelSkin::draw(const Snapshot& s, double now) {
    Canvas& c = d_.canvas();
    const bool guard_was = c.retro.has_value();
    if (!guard_was) c.retro = pixel_guard(variant_);
    now_ = now;
    const std::string size = std::to_string(c.w) + ":" + std::to_string(c.h);
    std::string key = size + ":" + std::to_string(int(s.state)) + ":" + s.scene;
    if (s.state == State::Flight) {
        key += ":" + s.game;
        if (s.eva()) key += eva_card_left(s) ? ":eva-left" : ":eva";
        for (const auto& item : visible_resources(s)) key += ":" + item.first;
    }
    if (s.ship) key += ":" + s.ship->editor_mode + ":" + std::to_string(d_.config().vab.destinations.size()) +
                       (Display::has_checklist(s) ? ":checks" : "");  // the PRE-LAUNCH CHECKS frame (plugin 0.19.40.0+)
    if (d_.cockpit_scene(s)) key = size + ":cockpit";
    if (touch_panel_shown(c, s)) key = size + ":" + touch_panel_key(s);
    if (d_.mechjeb_scene(s)) key = size + ":mechjeb:" + d_.mechjeb_key(s);
    if (d_.orbit_scene(s)) key = size + ":orbit";
    if (d_.contracts_scene(s)) key = size + ":contracts";
    if (d_.glance_scene(s)) key = size + ":glance";
    if (d_.docking_scene(s)) key = size + ":docking";
    if (d_.vessel_scene(s)) key = size + ":vessel" + (s.eva() ? ":eva" : "");
    if (d_.map_scene(s)) key = size + ":map";
    if (d_.cameras_scene(s)) key = size + ":cameras";
    if (d_.scansat_scene(s)) key = size + ":scansat";
    if (s.state == State::Flight) key += ":tabs" + std::to_string(c.scene_mask);  // SCANSAT's tab comes and goes
    if (tracking_shown(s)) key += ":fleet";
    if ((!panel_ || key != key_) && (now - failed_at_ >= 1.0 || now < failed_at_)) {
        try {
            build(s, key);
        } catch (const std::exception& e) {
            failed_at_ = now;
            if (key != failed_key_)
                log::warning("ksphmi.skin", std::string(retro_skin_name(variant_)) + " art not built (" + e.what() +
                                                "): plain background, retrying every second");
            failed_key_ = key;
            c.flush();
            gpu::destroy(panel_), panel_ = nullptr, key_.clear();
        }
    }
    if (panel_ && key == key_) {
        const Canvas::RetroTextures own(c);  // the cached art is in the palette
        c.image(panel_, 0, 0, float(c.w), float(c.h));
        if (!failed_key_.empty()) log::info("ksphmi.skin", "art built again"), failed_key_.clear();
    } else {
        c.clear(st_.black);
    }
    paint(c, false, s, now);
    PixelPainter painter(variant_, now);
    d_.contract_popup(c, painter, s, now);  // over any flight scene
    c.flush();
    if (!guard_was) c.retro.reset();
}

void PixelSkin::paint(Canvas& c, bool art, const Snapshot& s, double now) {
    if (art) c.clear(st_.black);
    PixelPainter painter(variant_, now);
    if (touch_panel_shown(c, s)) {  // the touch screen outside flight (facilitytouch.hpp)
        paint_touch_panel(c, art, s, TouchPanelView{d_.facility_input(), now, d_.config().vab.twr}, painter);
        if (!art && touch_panel_kind(s) == TouchPanel::Status) {  // the title screen (see title_stars)
            const TouchPanelLayout l = touch_panel_layout(c, TouchPanel::Status);
            const double u = c.u;
            const int top = l.info.y + 8, lamp = l.state_lamp.y - int(2 * u);
            title_stars(c, st_, Rect(l.info.x + 4, top, l.info.w - 8, lamp - top), now, 30, 5);
            // below the status lines (touch_status_lines: at most four rows, 5u apart from 28u under the lamp)
            const int free = int(l.state_lamp.y + (28 + 4 * 5 + 2) * u), bottom = l.info.bottom() - 4;
            if (bottom - free >= 40) {
                title_prompt(c, s.state == State::Connecting ? "SEARCHING FOR KSP" : "STANDING BY", st_.accent, l.info.centerx(),
                             free + 6, l.info.w - 4 * u, now);
                const Rect ground(l.info.x + 4, free + 14, l.info.w - 8, bottom - free - 14);
                title_stars(c, st_, Rect(ground.x, ground.y, ground.w, ground.h - 10), now, 24, 7);
                title_horizon(c, st_, ground, now);
            }
        }
        return;
    }
    if (!bare_flight(c, s)) header(c, art, s, now);
    if (d_.cockpit_scene(s)) {
        paint_cockpit(c, art, s, CockpitView{d_.cockpit_input(), now}, painter);
    } else if (d_.mechjeb_scene(s)) {
        paint_mechjeb(c, art, s, MechJebView{d_.mechjeb_input(), now}, painter);
    } else if (d_.orbit_scene(s)) {
        paint_orbit_scene(c, art, s, d_, painter, [&](const Rect& r) { orbit(c, r, s); });
    } else if (d_.vessel_scene(s)) {
        const VesselStyle style{st_.black, st_.ink, st_.key, st_.good, st_.dim, st_.ink};
        paint_vessel_scene(c, art, s, painter, d_.vessel_mode(), [&](const Rect& r) { d_.vessel_contents(r, s, style); },
                           d_.vessel_view_lamp(s));
    } else if (d_.map_scene(s)) {
        paint_map_scene(c, art, s, painter, &d_.map_control(), [&](const Rect& r) { return d_.map_view(r, s, now); });
    } else if (d_.docking_scene(s)) {
        paint_docking_scene(c, art, s, painter);
    } else if (d_.contracts_scene(s)) {
        paint_contracts_scene(c, art, s, painter, now, d_.contracts_page());
    } else if (d_.glance_scene(s)) {
        paint_glance_scene(c, art, s, painter, now);
    } else if (d_.cameras_scene(s)) {
        paint_cameras_scene(c, art, s, painter, art ? nullptr : d_.cameras(), now, [&](const Rect& r) { d_.camera_image(r); });
    } else if (d_.scansat_scene(s)) {
        paint_scansat_scene(c, art, s, painter, d_.scansat_view(s, now),
                            [&](int slot, const Rect& r, const ScansatMap& m) { d_.scansat_image(slot, r, m); });
    } else if (s.state == State::Flight)
        flight(c, art, s, now);
    else if (s.state == State::NoVessel && s.scene == "vab" && s.ship) {
        if (s.ship->editor_mode == "construction") construction(c, art, s);
        else editor(c, art, s);
    } else if (tracking_shown(s)) {
        paint_tracking_station(c, art, s, painter, now, (main_portrait(c) ? 12.4 : 7.0) * c.u);  // below a two-row header
    } else if (s.state == State::NoVessel && find_view(s.scene))
        facility(c, art, s);
    else
        waiting(c, art, s, now);
}

// The header is a score line: each of the four slots is a tiny grey label over its value (A the scene indicator on
// INSTRUMENTS, else VESSEL; B WHERE; C TIME; D LINK), as the touch screen's status bar.
void PixelSkin::header(Canvas& c, bool art, const Snapshot& s, double now) {
    Mat p(c, st_, now);
    const double u = c.u;
    const Rect r = Rect::f(.8 * u, .5 * u, c.w - 1.6 * u, 5.4 * u);
    const bool tall = main_portrait(c);
    const Rect r2 = Rect::f(.8 * u, 6.2 * u, c.w - 1.6 * u, game_header_bottom(c) - 6.2 * u);
    if (art) {
        fill(c, Rect(r.x, r.bottom(), r.w, 1), st_.dim);
        return;
    }
    const double name_room = tall ? 31.5 * u : c.w * .31, where_x = tall ? 36 * u : c.w * .34,
                 where_room = tall ? c.w - 37 * u : c.w * .29;
    const bool flight = s.state == State::Flight;
    const bool instruments = flight && d_.flight_scene() == FlightScene::Instruments && !c.main_of_two;
    const bool waiting = !flight && !s.ship && !find_view(s.scene);
    const std::string title = flight ? s.vessel : s.ship ? s.ship->name : find_view(s.scene) ? find_view(s.scene)->title : "";
    const bool two_rows = r.h >= 15;  // room for the label row
    const int label_y = r.y + 1, value_y = two_rows ? r.y + 7 + (r.h - 7) / 2 : r.centery();
    auto field = [&](const char* label, const std::string& value, Face most, Color ink, double x, double room, int cy) {
        if (two_rows) put(c, label, TINY, st_.dim, x, cy - (value_y - label_y), Anchor::TopLeft, room);
        put(c, value, two_rows ? std::min(most, r.h >= 22 ? TWO : ONE) : std::min(most, ONE), ink, x, cy, Anchor::MidLeft, room);
    };
    if (instruments)
        paint_scene_indicator(c, scene_indicator(c, retro_skin_name(variant_)),
                              SceneIndicatorStyle{st_.key, st_.key, st_.ink, st_.ink}, scene_indicator_label(c));
    else if (waiting)
        field("KSP KONTROLLER", "8-BIT", ONE, st_.caution, r.x + u, name_room, value_y);
    else
        field("VESSEL", title, ONE, st_.ink, r.x + u, name_room, value_y);  // 5x7 on every screen (the portrait has no room for 2x)
    const std::string where = flight     ? upper(s.body) + " \xC2\xB7 " + upper(fmt::situation(s.situation))
                              : s.ship   ? std::string(s.scene == "sph" ? "SPH" : "VAB") + " \xC2\xB7 " +
                                             editor_mode_label(s.ship->editor_mode)
                              : !waiting ? std::string("FACILITY")
                              : s.state == State::Connecting ? "LINK SEARCH" : "NOT IN FLIGHT";
    if (instruments) field("VESSEL", upper(title) + "  \xC2\xB7  " + where, ONE, st_.ink, where_x, where_room, value_y);
    else field("WHERE", where, ONE, st_.edge, where_x, where_room, value_y);
    if (std::isfinite(s.ut) && s.ut > 0 && !waiting) {
        const std::string clock = fmt::clock(s.ut, d_.config().format.day_hours);
        if (tall) {
            const int cy = r2.centery() + (two_rows ? 3 : 0);
            if (two_rows) put(c, "TIME", TINY, st_.dim, 1.8 * u, cy - 9, Anchor::TopLeft);
            put(c, clock, ONE, st_.ink, 1.8 * u, cy, Anchor::MidLeft, 40 * u);
        } else {
            if (two_rows) put(c, "TIME", TINY, st_.dim, c.w * .845, label_y, Anchor::TopRight);
            put(c, clock, ONE, st_.ink, c.w * .845, value_y, Anchor::MidRight, c.w * .2);
        }
    }
    const CautionFlags flags = caution_flags(s, now, caution_fuel(s, true));
    const Caution top = top_caution(flags);
    std::string status = flight ? "LIVE" : "CONNECTED";
    Color ink = st_.good;
    switch (top) {
        case Caution::NoLink: status = caution_legend(top, flags.link_lost), ink = flags.link_lost ? RED : AMBER; break;
        case Caution::NoData: status = link_status_text(LinkStatus::NoData, s, now), ink = AMBER; break;
        case Caution::PeSurf: status = "PE SURFACE", ink = RED; break;
        case Caution::PeAtmo: status = "PE ATMO", ink = AMBER; break;
        case Caution::LowPower: status = "LOW POWER", ink = AMBER; break;
        case Caution::LowFuel: status = "LOW FUEL", ink = AMBER; break;
        case Caution::Escape: status = "ESCAPE", ink = AMBER; break;
        case Caution::None: break;
    }
    status = caution_text(status, other_cautions(flags));
    p.button(tall ? Rect::f(c.w - 31.2 * u, r2.y + .5 * u, 30 * u, 4.3 * u) : Rect::f(c.w * .86, 1.0 * u, c.w * .13 - 1.2 * u, 4.3 * u),
             status, true, ink);
}

void PixelSkin::orbit_style(Canvas& c, const Snapshot& s) {
    d_.orbit_well = st_.black;  // pin label plates
    d_.panel_titles = false;
    d_.orbit_crt = false;
    Display::OrbitStyle style;
    style.target = st_.accent, style.encounter = st_.caution, style.planned = st_.planned;
    style.apsis = st_.good, style.target_apsis = st_.accent, style.nodes = st_.edge;
    style.approach_vessel = st_.ink, style.approach_target = st_.accent, style.satellite = st_.dim;
    d_.orbit_style = style;
    // the globe turns with the game clock (one turn in six hours), not with the frame time
    const double spin = std::isfinite(s.ut) ? std::fmod(s.ut / 60.0, 360.0) : 0.0;
    const std::string body = s.body;
    d_.orbit_body = [this, &c, spin, body](double x, double y, double radius) {
        pixel::globe(c, st_, x, y, radius, body, spin);
    };
    d_.orbit_label = [this, &c, body](const std::string& value, float size, Color ink, double x, double y, Anchor a) {
        if (value == body) return Rect();
        const float units = d_.orbit_detail ? size : 1.9f;  // the small panel: the tiny face
        // A run of chips that does not fit even at the tiny face loses its last ones, whole (never cut by the clip).
        if ((a == Anchor::MidLeft || a == Anchor::TopLeft) && x + c.text_width(c.font(units), value) > c.clip().right())
            return Rect(int(x), int(y), 0, 0);
        return c.text(value, units, ink, x, y, a);
    };
}

void PixelSkin::orbit(Canvas& c, const Rect& r, const Snapshot& s) {
    Mat p(c, st_);
    OrbitScope scope(d_);
    const DescentTitleScope title(d_, Rect::f(r.x, r.y + .2 * c.u, r.w - 1.2 * c.u, 3.4 * c.u), 3.4f, p.group_title(r, "ORBIT"));
    orbit_style(c, s);
    d_.orbit(Rect::f(r.x + .5 * c.u, r.y + 1.4 * c.u, r.w - c.u, r.h - 2.4 * c.u), s);
    p.text(s.body, VALUE_FLOOR, st_.dim, r.right() - 1.6 * c.u, r.y + 5.3 * c.u, Anchor::MidRight, r.w * .7);
}

void PixelSkin::flight(Canvas& c, bool art, const Snapshot& s, double now) {
    Mat p(c, st_, now);
    const double u = c.u, left = c.w * .48;
    const bool portrait = main_portrait(c);
    const InstrumentsPortrait tall = instruments_portrait(c, true);
    const Rect metrics = portrait ? tall.telemetry : Rect::f(1.1 * u, 7 * u, left - 1.1 * u, 22 * u);
    const double start = metrics.y;
    const double step = portrait ? (metrics.bottom() - start) / 2 : 10.7 * u;
    const double width = (metrics.w - 1.6 * u - 4 * .7 * u) / 5;
    struct Metric {
        const char* label;
        std::string value;
        Color ink;
    };
    const Color plain = st_.ink;
    const Metric data[] = {{"ALTITUDE", fmt::distance(s.altitude), plain},
                           {"ORBIT SPEED", fmt::speed(s.orbital_speed), plain},
                           {"APOAPSIS", s.eccentricity >= 1 ? "ESCAPE" : fmt::distance(s.apoapsis), plain},
                           {"PERIAPSIS", fmt::distance(s.periapsis),  // R-001c: amber in the air, red below
                            periapsis_level(s) == Level::Bad ? RED : periapsis_level(s) == Level::Warn ? AMBER : plain},
                           {"VERTICAL", fmt::speed(s.vertical_speed), plain},
                           {"SURF SPEED", fmt::speed(s.surface_speed), plain},
                           {"INCLINATION", number(s.inclination, 2) + "\xC2\xB0", plain},
                           {"ECCENTRICITY", number(s.eccentricity, 3), plain},
                           {"PERIOD", s.eccentricity >= 1 ? "--" : fmt::duration(s.period), plain},
                           {"SEMI-MAJOR", fmt::distance(s.semi_major_axis), plain}};
    Face common = TWO;  // one size for the ten figures
    if (!art)
        for (const Metric& m : data) common = std::min(common, p.value_face(m.value, TWO, width - 6));
    Face caption = ONE;  // and one for the ten captions
    for (const Metric& m : data) caption = std::min(caption, fitting(c, m.label, ONE, int(width) - 6));
    for (int i = 0; i < 10; ++i) {
        const Rect r =
            Rect::f(metrics.x + .8 * u + (i % 5) * (width + .7 * u), start + (i / 5) * step, width, step - .7 * u);
        if (!art && d_.on_tile_begin) d_.on_tile_begin(r);
        p.metric(r, data[i].label, data[i].value, data[i].ink, art, common, caption);
        if (!art && d_.on_tile_end) d_.on_tile_end(r);
    }
    const Rect res = portrait ? tall.resources : Rect::f(1.1 * u, 30 * u, left - 1.1 * u, 20 * u);
    if (art) p.group(res, "VESSEL RESOURCES");
    else d_.left_panel(res);
    const auto available = visible_resources(s);
    const int count = std::max(1, int(available.size()));
    const double rh = std::min(6.0 * u, (res.h - 4.7 * u) / count);
    if (!art && available.empty())
        p.text("NO RESOURCE DATA", 2.6f, st_.dim, res.centerx(), res.centery(), Anchor::Center, res.w - 3 * u);
    Face name_face = ONE;  // one size for the names
    for (const auto& item : available) name_face = std::min(name_face, fitting(c, upper(item.second), ONE, res.w * .34 - 5 * u));
    for (size_t i = 0; i < available.size(); ++i) {
        auto r = resource(s, available[i].first.c_str());
        const double y = res.y + 4.2 * u + i * rh;
        const int bh = std::clamp(int(rh * .5), 5, 9);
        const Rect bar = Rect(int(res.x + res.w * .34), int(y + rh * .5) - bh / 2, int(res.w * .37), bh);
        if (art) {
            // an icon sprite by the kind of resource, its name, the empty meter
            const std::string& name = available[i].first;
            const double ix = res.x + 2.2 * u, iy = y + rh * .5;
            if (name == "ElectricCharge") pixel::sprite(c, BOLT, ix, iy + 1, st_.caution);
            else if (name == "SolidFuel" || name == "Ore") pixel::sprite(c, CRATE, ix, iy + 1, st_.edge);
            else pixel::sprite(c, DROP, ix, iy + 1, st_.accent);
            put(c, upper(available[i].second), name_face, st_.ink, res.x + 4 * u, y + rh * .5, Anchor::MidLeft, res.w * .34 - 5 * u);
            p.bar(bar, 0, st_.good, true);
        } else {
            if (d_.on_gauge) d_.on_gauge(available[i].first, bar);
            const auto fraction = r ? r->fraction() : std::nullopt;
            std::string value = "UNKNOWN";
            Color ink = st_.dim;
            if (fraction) {
                ink = *fraction <= gauges::BAD_BELOW ? RED : *fraction <= gauges::WARN_BELOW ? AMBER : st_.good;
                p.bar(bar, *fraction, ink);
                value = number(*r->amount) + "/" + number(*r->capacity) + " " + number(*fraction * 100) + "%";
            } else if (r && r->capacity && *r->capacity == 0)
                value = "NOT INSTALLED";
            const double vx = bar.right() + 3;
            // R-005: LOW / CRIT repeat the colour in words, before the figures
            const char* tag = resource_tag(fraction);
            if (*tag) value = std::string(tag) + " " + value;
            put(c, value, TINY, p.ink_of(ink == st_.good ? st_.ink : ink), res.right() - 4, y + rh * .5, Anchor::MidRight, res.right() - 4 - vx);
        }
    }
    const bool kerbal_left = eva_card_left(s);
    if (kerbal_left) {
        const Rect ev = portrait ? Rect::f(tall.events.x, tall.events.y, tall.events.w, 11 * u)
                                 : Rect::f(1.1 * u, 51.5 * u, left - 1.1 * u, 11 * u);
        const Rect card = portrait ? span(Rect::f(ev.x, ev.bottom() + u, ev.w, u), tall.staging)
                                   : Rect::f(1.1 * u, 63.5 * u, left - 1.1 * u, 35 * u);
        events(c, art, ev, s);
        if (art) p.group(card, "KERBAL");
        else {
            d_.left_panel(ev), d_.left_panel(card);
            const VesselStyle style{st_.black, st_.ink, st_.key, st_.good, st_.dim, st_.ink};
            d_.vessel_contents(Rect::f(card.x + u, card.y + 5 * u, card.w - 2 * u, card.h - 6 * u), s, style);
        }
    } else if (s.game == "ksp2" || s.eva()) {
        const Rect ev = portrait ? span(tall.events, tall.staging) : Rect::f(1.1 * u, 51.5 * u, left - 1.1 * u, 47 * u);
        events(c, art, ev, s);
        if (!art) d_.left_panel(ev);
    } else {
        const Rect ev = portrait ? tall.events : Rect::f(1.1 * u, 51.5 * u, left - 1.1 * u, 23.5 * u);
        const Rect stages = portrait ? tall.staging : Rect::f(1.1 * u, 76.5 * u, left - 1.1 * u, 22 * u);
        events(c, art, ev, s);
        staging(c, art, stages, s);
        if (!art) d_.left_panel(ev), d_.left_panel(stages);
    }
    const auto layout = flight_layout(c, true);
    const Rect orbit_rect = !kerbal_left ? layout.orbit
                            : portrait   ? span(layout.orbit, layout.vessel)
                                         : Rect(layout.orbit.x, layout.orbit.y, layout.vessel.right() - layout.orbit.x,
                                                std::max(layout.orbit.h, layout.vessel.h));
    if (art) {
        p.group(orbit_rect, "ORBIT");
        if (!kerbal_left) p.group(layout.vessel, s.eva() ? "KERBAL" : "VESSEL");
        p.group(layout.navball, "NAVBALL");
    } else if (kerbal_left) {
        orbit(c, orbit_rect, s);
    } else {
        orbit(c, layout.orbit, s);
        const Rect inside =
            Rect::f(layout.vessel.x + u, layout.vessel.y + 8 * u, layout.vessel.w - 2 * u, layout.vessel.h - 9 * u);
        const VesselStyle style{st_.black, st_.ink, st_.key, st_.good, st_.dim, st_.ink};
        d_.vessel_contents(inside, s, style);
        const auto cells = Display::vessel_mode_cells(
            Rect::f(layout.vessel.x + u, layout.vessel.y + 4.5 * u, layout.vessel.w - 2 * u, 2.7 * u), .6 * u);
        // D5: no REAL view. WIRE FUEL HEAT STATE; REAL (a config or command) is drawn as, and lights, WIRE.
        const VesselMode mode = d_.vessel_mode() == VesselMode::Real ? VesselMode::Wire : d_.vessel_mode();
        for (int i = 1; i < VESSEL_MODES && !s.eva(); ++i)
            p.button(cells[size_t(i)], vessel_mode_name(static_cast<VesselMode>(i)), static_cast<int>(mode) == i, st_.accent);
    }
    const Rect ball = ball_rect(c, layout.navball);
    const auto globe = Navball::globe_geometry(c, ball, false, true);
    if (art) {  // the disc's two rims
        c.ring(float(globe.cx), float(globe.cy), float(globe.r + 4), 1, st_.ink);
        c.ring(float(globe.cx), float(globe.cy), float(globe.r + 2), 1, st_.dim);
    }
    const double side = std::max(7 * u, std::min(globe.cx - globe.r - 5.5 * u - layout.navball.x,
                                                 layout.navball.right() - globe.cx - globe.r - 5.5 * u));
    const char* labels[] = {"SPEED", "PITCH", "THROTTLE", "HEADING", "ROLL", "G-FORCE"};
    std::string readings[6];
    // One face for the six figures and one for their captions: the widest worst case decides (SPEED), so the face
    // does not change while flying.
    Face figures = int(8.5 * u) - 7 >= 27 ? TWO : ONE, captions = ONE;
    for (int i = 0; i < 6; ++i) {
        readings[i] = "--";
        if (s.nav) {
            const auto& n = *s.nav;
            if (i == 0) readings[i] = n.speed ? number(*n.speed, 1) + " m/s" : "--";
            if (i == 1) readings[i] = number(n.pitch, 1) + "\xC2\xB0";
            if (i == 2) readings[i] = number(n.throttle * 100) + "%";
            if (i == 3) readings[i] = number(n.heading, 1) + "\xC2\xB0";
            if (i == 4) readings[i] = number(n.roll, 1) + "\xC2\xB0";
            if (i == 5) readings[i] = number(n.g_force, 2) + " g";
        }
        captions = std::min(captions, fitting(c, labels[i], ONE, int(side) - 6));
    }
    figures = std::min(figures, p.value_face("8888.8 m/s", figures, int(side) - 6));
    for (int i = 0; i < 6; ++i) {
        if (i == 2 && s.eva()) continue;  // THROTTLE
        const double x = i < 3 ? layout.navball.x + 1.4 * u : layout.navball.right() - side - 1.4 * u;
        Rect r = Rect::f(x, layout.navball.y + (8.4 + (i % 3) * 10.6) * u, side, 8.5 * u);
        const std::string& value = readings[i];
        if (i == 2) {  // THROTTLE: its block meter along the cell's foot
            const Rect m = Rect(r.x + 2, r.bottom() - 8, r.w - 4, 6);
            if (art) p.bar(m, 0, st_.good, true);
            else if (s.nav) p.bar(m, s.nav->throttle, st_.good);
            r.h -= 7;
            if (art) {
                const Rect whole(r.x, r.y, r.w, r.h + 7);
                rim(c, whole, st_.dim);
            }
        }
        p.metric(r, labels[i], value, st_.ink, art, figures, captions);
    }
    if (!art) {
        const auto buttons = instrument_buttons(c, retro_skin_name(variant_), s.eva());
        for (int i = s.eva() ? 2 : 0; i < 5; ++i) {
            const char* modes[] = {"SAS", "RCS", "ORBIT", "SURFACE", "TARGET"};
            const Ctl ctl[] = {Ctl::Sas, Ctl::Rcs, Ctl::RefOrbit, Ctl::RefSurface, Ctl::RefTarget};
            bool on = s.nav && (i == 0   ? s.nav->sas
                                : i == 1 ? s.nav->rcs
                                         : s.nav->speed_mode == (i == 2 ? "orbit" : i == 3 ? "surface" : "target"));
            p.button(instrument_face(buttons, ctl[i]), modes[i], on, i < 2 ? st_.good : st_.accent);
            if (!on) p.button(instrument_face(buttons, ctl[i]), modes[i], false, st_.good);
        }
        const auto& modes = Navball::sas_modes();
        Face mode_face = ONE;  // one face for the ten SAS modes
        for (int i = 0; i < int(modes.size()); ++i) {
            const Rect f = instrument_face(buttons, ctl_at(Ctl::Mode0, i));
            mode_face = std::min(mode_face, f.h >= 9 ? fitting(c, upper(modes[i].second), ONE, f.w - 4) : TINY);
        }
        for (int i = 0; i < int(modes.size()) && !s.eva(); ++i) {
            const bool on = s.nav && s.nav->sas && s.nav->sas_mode == modes[i].first;
            p.button(instrument_face(buttons, ctl_at(Ctl::Mode0, i)), modes[i].second, on, st_.good, mode_face);
        }
        auto& n = d_.navball();
        const bool chrome = n.chrome;
        const GameIcons* icons = n.icons;
        n.chrome = false;
        n.icons = nullptr;  // D5: never the game's marker art
        Navball::Wire wire{st_.black, st_.sky_line, st_.ink, st_.ink, st_.ink, st_.ink, st_.planned, st_.good};
        const PixelStyle& st = st_;
        wire.disc = [&st](Canvas& cv, double cx, double cy, double r, const Basis& axes) {
            pixel::navball_disc(cv, st, cx, cy, r, axes);
        };
        wire.symbol = [&st](Canvas& cv, const std::string& kind, Color ink, float x, float y) {
            pixel::navball_symbol(cv, st, kind, kind == "level" ? st.caution : ink, x, y);
        };
        n.wire = wire;
        try {
            n.draw(c, ball, s.nav);
        } catch (...) {
            n.chrome = chrome, n.icons = icons;
            throw;
        }
        n.chrome = chrome, n.icons = icons;
        if (!s.nav) p.text("ATTITUDE UNAVAILABLE", 2.7f, AMBER, globe.cx, globe.cy, Anchor::Center, globe.r * 1.7);
    }
}

// NEXT EVENTS: what happens to the vessel next and when, soonest first.
void PixelSkin::events(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Mat p(c, st_);
    const double u = c.u;
    const double top = r.y + 5.6 * u, row = 4.0 * u;
    const int rows = std::max(1, int((r.bottom() - 1.2 * u - top) / row));
    if (art) {
        p.group(r, "NEXT EVENTS");
        for (int i = 1; i < rows; ++i) p.rule(r.x + u, r.right() - u, top + i * row);
        return;
    }
    const std::optional<double> warp = s.warp_rate ? s.warp_rate : s.cockpit ? s.cockpit->warp_rate : std::nullopt;
    if (warp && std::isfinite(*warp) && *warp > 1)
        p.text(fmt::str("WARP %.0fx", *warp), VALUE_FLOOR, AMBER, r.right() - u, r.y + 4.2 * u, Anchor::MidRight, r.w * .3);
    const std::vector<FlightEvent> list = flight_events(s);
    if (list.empty()) {
        p.text("NO UPCOMING EVENTS", 2.6f, st_.dim, r.centerx(), top + (rows / 2 + .5) * row, Anchor::Center, r.w - 2 * u);
        return;
    }
    const double label_w = r.w * .30, time_x = r.x + r.w * .58, detail_x = r.x + r.w * .61;
    for (int i = 0; i < rows && i < int(list.size()); ++i) {
        const FlightEvent& ev = list[size_t(i)];
        const double y = top + (i + .5) * row;
        const Color ink = ev.warning ? (ev.label == "SURFACE" ? RED : AMBER) : ev.planned ? st_.planned : st_.accent;
        p.text(ev.planned ? ev.label + " (PLAN)" : ev.label, 2.6f, ink, r.x + 1.2 * u, y, Anchor::MidLeft, label_w);
        p.text("T-" + fmt::mmss(ev.seconds), 2.6f, st_.ink, time_x, y, Anchor::MidRight, time_x - (r.x + 1.6 * u + label_w));
        p.text(ev.detail, 2.6f, st_.dim, detail_x, y, Anchor::MidLeft, r.right() - u - detail_x);
    }
}

// Left half: the stage that burns now, or the next one with delta-v. Right half: every other stage, one row each.
void PixelSkin::staging(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Mat p(c, st_);
    const double u = c.u, half = r.w * .5;
    const Rect cur = Rect::f(r.x + u, r.y + 4.4 * u, half - 1.6 * u, r.h - 5.2 * u);
    const Rect oth = Rect::f(r.x + half + .6 * u, cur.y, half - 1.6 * u, cur.h);
    const double cell_w = cur.w * .5, cell_top = cur.y + 3.6 * u, cell_h = cur.bottom() - cell_top;
    const char* cell_labels[] = {"DELTA-V", "BURN TIME"};
    const double columns[] = {.08, .27, .50, .82};
    const double rooms[] = {.14, .20, .24, .34};
    if (art) {
        p.group(r, "STAGING / READ ONLY");
        fill(c, Rect(int(r.x + half), cur.y, 1, cur.h), st_.key);
        for (int i = 0; i < 2; ++i)
            p.text(cell_labels[i], 2.6f, st_.dim, cur.x + i * cell_w, cell_top + 1.2 * u, Anchor::MidLeft, cell_w - u);
        const char* labels[] = {"STG", "PARTS", "DV M/S", "STATUS"};
        for (int i = 0; i < 4; ++i)
            p.text(labels[i], 1.9f, st_.dim, oth.x + oth.w * columns[i], oth.y + 1.2 * u, Anchor::Center, oth.w * rooms[i]);
        return;
    }
    const std::vector<Stage> none;
    const std::vector<Stage>& stages = s.systems ? s.systems->stages : none;
    const std::optional<int> current = s.systems ? s.systems->current_stage : std::nullopt;
    auto status = [&](const Stage& t) {
        return current && t.number == *current ? "ACTIVE" : current && t.number > *current ? "STAGED" : "PENDING";
    };
    auto opt = [](const std::optional<double>& v, auto format) -> std::string {
        return v && std::isfinite(*v) ? format(*v) : "--";
    };
    size_t burning = 0;
    for (size_t i = 0; i < stages.size(); ++i)
        if (stages[i].delta_v && *stages[i].delta_v > 0) {
            burning = i;
            break;
        }
    if (stages.empty()) {
        p.text("--", 2.6f, st_.dim, cur.x, cur.y + 1.2 * u, Anchor::MidLeft, cur.w);
    } else {
        const Stage& t = stages[burning];
        const bool active = current && t.number == *current;
        p.text(fmt::str("STAGE %d  %s", t.number, active ? "ACTIVE" : "NEXT BURN"), 2.6f, active ? st_.good : st_.ink, cur.x,
               cur.y + 1.2 * u, Anchor::MidLeft, cur.w);
        const std::string values[] = {opt(t.delta_v, [](double v) { return number(v) + " m/s"; }),
                                      opt(t.burn_time, [](double v) { return fmt::duration(v); })};
        for (int i = 0; i < 2; ++i)
            p.value_text(values[i], cell_h >= 30 ? TWO : ONE, values[i] == "--" ? st_.dim : st_.ink, cur.x + i * cell_w,
                         cell_top + std::min(cell_h * .6, 6.5 * u), cell_w - u);
    }
    if (stages.size() < 2) {
        p.text(stages.empty() ? "--" : "NO LATER STAGES", 2.6f, st_.dim, oth.centerx(), oth.centery() + u, Anchor::Center, oth.w - u);
        return;
    }
    for (size_t i = 0, row = 1; i < stages.size() && row <= 4; ++i) {
        if (i == burning) continue;
        const Stage& t = stages[i];
        const double y = oth.y + (1.2 + double(row++) * 3.4) * u;
        p.rule(oth.x, oth.right(), y + 1.6 * u);
        const std::string values[] = {std::to_string(t.number), t.parts ? std::to_string(*t.parts) : "--",
                                      opt(t.delta_v, [](double v) { return number(v); }), status(t)};
        const bool active = current && t.number == *current;
        for (int j = 0; j < 4; ++j)
            p.text(values[j], 2.6f, active ? st_.good : j == 3 ? st_.dim : st_.edge, oth.x + oth.w * columns[j], y, Anchor::Center,
                   oth.w * rooms[j]);
    }
}

// The waiting / link screens as a title screen: LINK STATUS, LINK SEARCH with the sprite globe and the sweep's
// satellite, CONNECTION, and a blinking prompt line.
void PixelSkin::waiting(Canvas& c, bool art, const Snapshot& s, double now) {
    Mat p(c, st_, now);
    const double u = c.u;
    const bool tall = main_portrait(c);
    const WaitingPortrait P = waiting_portrait(c);
    const Rect left = tall ? P.status : Rect::f(3 * u, 11 * u, c.w * .21 - 3 * u, 60 * u);
    const Rect middle = tall ? P.search : Rect::f(c.w * .23, 11 * u, c.w * .42, 60 * u);
    const Rect right = tall ? P.connection : Rect::f(c.w * .67, 11 * u, c.w * .30 - 2 * u, 60 * u);
    const double k = tall ? 1.4 : 1.0;
    const double cx = middle.centerx();
    const std::string hint = s.state == State::Connecting ? "Start KSP and the kRPC server (port 50000 on the PC's LAN address)"
                                                          : "Launch or switch to a vessel to see its orbit";
    const auto measure = [&](Face f) {
        return [&c, f](const std::string& text) { return double(width_of(c, text, f)); };
    };
    const auto hint_lines = wrap_words(hint, middle.w - 6 * u, measure(ONE));
    const double globe_r = 7 * k * u, track_r = 9.6 * k * u;
    const double block = 2 * track_r + 3 * u + hint_lines.size() * 10 + 2 * u + 2 * 8;
    const double globe_y = middle.y + 5 * u + std::max(2 * u, (middle.h - 6 * u - block) / 2) + track_r;
    if (art) {
        p.group(left, "LINK STATUS");
        p.group(middle, "LINK SEARCH");
        p.group(right, "CONNECTION");
        // a dish on its mast: the link's own sprite
        static const char* const DISH[9] = {"#.......#", "##.....##", ".##...##.", "..#####..", "....#....",
                                            "....#....", "....#....", "...###...", "..#####.."};
        pixel::sprite(c, DISH, left.centerx(), left.y + 16 * u, st_.edge, 2);
    } else {
        const double ang = waiting_sweep_angle(retro_skin_name(variant_), now);
        const std::string detail = shown_address(s.detail, {d_.config().krpc.address});
        // the title screen's sky: stars around the globe (above the hint's rows) and over the planet's limb at the
        // foot of LINK STATUS, where the rocket climbs
        const int sky_top = int(middle.y + 3 * u), sky_bottom = int(globe_y + track_r + 2 * u);
        title_stars(c, st_, Rect(middle.x + 4, sky_top, middle.w - 8, sky_bottom - sky_top), now, 36, 11);
        const int foot = int(left.y + 46 * u);
        if (left.bottom() - 4 - foot >= 24) {
            const Rect ground(left.x + 4, foot, left.w - 8, left.bottom() - 4 - foot);
            title_stars(c, st_, Rect(ground.x, ground.y, ground.w, ground.h - 10), now, 10, 23);
            title_horizon(c, st_, ground, now);
        }
        c.ring(float(cx), float(globe_y), float(track_r), 1, st_.key);
        pixel::globe(c, st_, cx, globe_y, globe_r, "Kerbin", std::fmod(now * 14.0, 360.0));
        const double dx = cx + track_r * std::cos(ang), dy = globe_y + track_r * std::sin(ang);
        static const char* const SAT[5] = {"#.#.#", ".###.", "#####", ".###.", "#.#.#"};
        pixel::sprite(c, SAT, dx, dy, st_.caution, 1, st_.black);
        double y = globe_y + track_r + 4.5 * u;
        for (const auto& line : hint_lines) {
            put(c, line, ONE, st_.ink, cx, y, Anchor::Center, middle.w - 3 * u);
            y += 10;
        }
        y += 2 * u;
        auto lines = wrap_words(detail, middle.w - 6 * u, measure(ONE));
        if (lines.size() > 4) lines.resize(4);
        for (const auto& line : lines) {
            put(c, line, ONE, st_.dim, cx, y, Anchor::Center, middle.w - 3 * u);
            y += 10;
        }
        const bool searching = s.state == State::Connecting;
        // the prompt line blinks (a title screen's), never the status word itself
        put(c, searching ? "WAITING FOR GAME" : "NOT IN FLIGHT", ONE, searching ? st_.caution : st_.ink, left.centerx(),
            left.y + 29 * u, Anchor::Center, left.w - 3 * u);
        title_prompt(c, searching ? "SEARCHING FOR KSP" : "STANDING BY", st_.accent, left.centerx(), left.y + 34 * u,
                     left.w - 3 * u, now);
        put(c, "NO FLIGHT DATA", ONE, st_.dim, left.centerx(), left.y + 42 * u, Anchor::Center, left.w - 3 * u);
        put(c, net_.line(), ONE, st_.dim, c.w / 2.0, tall ? P.net_y : 94 * u, Anchor::Center, c.w - 5 * u);
        put(c, std::string("KSP KONTROLLER HMI BUILD ") + build_id(), ONE, st_.dim, c.w / 2.0, tall ? P.build_y : 98 * u,
            Anchor::Center, c.w - 5 * u);
    }
    const std::string endpoint =
        shown_address(s.server.empty() ? d_.config().krpc.address : s.server, {d_.config().krpc.address});
    const char* labels[] = {"STATUS", "GAME PC", "SOURCE"};
    const LinkStatus link = link_status(s, now);
    const Level level = link_status_level(link);
    const std::string values[] = {link == LinkStatus::Searching || link == LinkStatus::LinkLost
                                      ? link_status_text(link, s, 0)
                                      : std::string("CONNECTED"),
                                  endpoint, upper(d_.config().source)};
    for (int i = 0; i < 3; ++i) {
        const Rect tile = Rect::f(right.x + u, right.y + (7 + i * 16) * u, right.w - 2 * u, 12 * u);
        p.metric(tile, labels[i], values[i], i == 0 ? (level == Level::Bad ? RED : level == Level::Warn ? AMBER : st_.good) : st_.ink,
                 art);
    }
}

void PixelSkin::facility(Canvas& c, bool art, const Snapshot& s) {
    Mat p(c, st_);
    const double u = c.u;
    const auto* view = find_view(s.scene);
    if (!view) return;
    const bool tall = main_portrait(c);
    const FacilityPortrait P = facility_portrait(c, 18 * u, 3 * u, (2 * 20 + 18) * u);
    const double half = (c.w - 7 * u) / 2;
    PixelPainter painter(variant_, now_);
    paint_program_strip(c, art, s, painter, tall ? P.strip : Rect::f(3 * u, 18 * u, c.w - 6 * u, 10 * u));
    paint_facility_data(c, art, s, painter, tall ? P.data : Rect::f(3 * u, 30 * u, half, 58 * u));
    if (art) {
        put(c, upper(view->title), TWO, st_.ink, 3 * u, 12 * u, Anchor::TopLeft, c.w - 6 * u);
        for (int i = 0; i < 3; ++i) {
            const Rect r = tall ? Rect::f(P.checklist.x, P.checklist.y + i * 20 * u, P.checklist.w, 18 * u)
                                : Rect::f(4 * u + half, (30 + i * 20) * u, half, 18 * u);
            p.group(r, upper(view->cards[i].label));
            // the step's number in a slot tile, as a menu's entry
            const Rect slot = Rect(int(r.x + 1.6 * u), int(r.y + 5.5 * u), 18, 20);
            fill(c, slot, st_.dim), fill(c, slot.inflate(-2, -2), st_.key);
            put(c, std::to_string(i + 1), TWO, st_.caution, slot.centerx() + 1, slot.centery(), Anchor::Center);
            put(c, upper(view->cards[i].heading), ONE, st_.ink, r.x + 8 * u, r.y + 6.5 * u, Anchor::TopLeft, r.w - 9 * u);
            put(c, upper(view->cards[i].hint), ONE, st_.dim, r.x + 8 * u, r.y + 12 * u, Anchor::TopLeft, r.w - 9 * u);
        }
        put(c, "SCENE CONTEXT LIVE / PREPARATION CHECKLIST", ONE, st_.dim, 3 * u, tall ? c.h - 4.4 * u : 92 * u, Anchor::TopLeft,
            c.w - 6 * u);
    }
}

void PixelSkin::editor(Canvas& c, bool art, const Snapshot& s) {
    if (!s.ship) return;
    Mat p(c, st_);
    const double u = c.u;
    const auto page = editor_page(*s.ship);
    const bool tall = main_portrait(c);
    const double gap = 1.2 * u, width = (c.w - 5 * u) / 4, my = tall ? 12.6 * u : 9 * u;
    for (int i = 0; i < 4 && i < int(page.metrics.size()); ++i)
        p.metric(Rect::f(2 * u + i * (width + gap * .333), my, width, 9 * u), page.metrics[i].first, page.metrics[i].second,
                 st_.ink, art);
    const double pw = tall ? c.w - 4 * u : (c.w - 5 * u) / 2, ph = tall ? (c.h - 25.5 * u - u) / 2 : 69 * u;
    auto table = [&](const std::vector<EditorRow>& rows, const std::string& title, int col) {
        const Rect r = tall ? Rect::f(2 * u, 23.5 * u + col * (ph + u), pw, ph) : Rect::f(2 * u + col * (pw + u), 20 * u, pw, 69 * u);
        if (art) {
            p.group(r, title);
            return;
        }
        if (d_.on_vab_panel) d_.on_vab_panel(title, r);
        const size_t per_page = size_t(std::clamp(int((r.h - 9.0 * u) / (7.1 * u)), 1, 8));
        const auto slice = page_slice(rows.size(), per_page, s.received);
        for (size_t i = slice.begin; i < slice.end; ++i) {
            const auto& row = rows[i];
            const double y = r.y + (6 + (i - slice.begin) * 7.1) * u;
            const bool selected =
                s.ship->editor_mode == "actions" && col == 0 && row.label == destination_label(s.ship->selected_group);
            // the selected row: the menu cursor at its left
            if (selected) pixel::cursor(c, st_, r.x + 2 + .4 * u, y + 4, std::fmod(now_, 1.0) < .6 ? 0 : .7, st_.caution);
            p.rule(r.x + u, r.right() - u, y + 6.2 * u);
            const Color ink = row.warning ? RED : selected ? st_.caution : st_.ink;
            p.text(row.label, 2.6f, ink, r.x + 1.6 * u, y, Anchor::TopLeft, r.w * .57);
            p.text(row.value, 2.6f, row.warning ? RED : row.value == "EMPTY" ? st_.dim : st_.good, r.right() - 1.3 * u, y,
                   Anchor::TopRight, r.w * .36);
            p.text(row.detail, 2.6f, st_.dim, r.x + 1.6 * u, y + 3.1 * u, Anchor::TopLeft, r.w - 2.9 * u);
        }
        p.text(fmt::str("PAGE %zu / %zu", slice.page + 1, slice.pages), 1.9f, st_.dim, r.x + u, r.bottom() - 2.5 * u,
               Anchor::TopLeft, r.w - 2 * u);
    };
    table(page.left, page.left_title, 0);
    table(page.right, page.right_title, 1);
    if (!art && !tall) mode_strip(p, Rect::f(2 * u, 92 * u, c.w - 4 * u, 5 * u), s.ship->editor_mode);
}

void PixelSkin::construction(Canvas& c, bool art, const Snapshot& s) {
    if (!s.ship) return;
    Mat p(c, st_);
    const double u = c.u;
    const auto& report = *s.ship;
    const auto mission = mission_delta_v(report, d_.config().vab.atmosphere_dv);
    const auto target = d_.vab_target(&report);
    const bool pending = report.delta_v_pending;
    const auto* dest = target.destination;
    const double margin = dest ? mission.total - dest->delta_v : 0;
    const char* labels[] = {"TOTAL DELTA-V", "MISSION DELTA-V", "TARGET", "MARGIN"};
    const std::string values[] = {pending ? "PENDING" : number(report.total_delta_v()) + " m/s",
                                  pending ? "PENDING" : number(mission.total) + " m/s",
                                  dest ? number(dest->delta_v) + " m/s" : "--",
                                  pending || !dest ? "--" : number(margin) + " m/s"};
    const bool tall = main_portrait(c);
    const double my = tall ? 12.6 * u : 9 * u, panels_y = tall ? 23.5 * u : 20 * u;
    for (int i = 0; i < 4; ++i) {
        const Rect r = Rect::f(2 * u + i * (c.w - 4 * u) / 4, my, (c.w - 4 * u) / 4 - u, 9 * u);
        p.metric(r, labels[i], values[i], pending ? AMBER : i == 3 && margin < 0 ? RED : st_.ink, art);
        if (!art && d_.on_vab_panel) d_.on_vab_panel(labels[i], r);
    }
    const double split = c.w * .53, foot = tall ? c.h - 5 * u : 89 * u;
    const Rect vehicle = tall ? Rect::f(2 * u, foot - 33 * u, c.w - 4 * u, 33 * u) : Rect::f(split, 53 * u, c.w - split - 2 * u, 36 * u);
    const Rect destinations = tall ? Rect::f(2 * u, vehicle.y - 2 * u - 27 * u, c.w - 4 * u, 27 * u)
                                   : Rect::f(split, 20 * u, c.w - split - 2 * u, 31 * u);
    // The pre-launch checklist (plugin 0.19.40.0+, docs/hmi.rst "Pre-launch checklist") takes the foot of the stage
    // table's room, which has slack: portrait above DESTINATIONS, landscape at the foot of the left column.
    const bool checks = Display::has_checklist(s);
    const double checks_h = !checks ? 0 : tall ? 24 * u : 21 * u;
    const Rect stages_room = tall ? Rect::f(2 * u, panels_y, c.w - 4 * u, destinations.y - 2 * u - panels_y)
                                  : Rect::f(2 * u, 20 * u, split - 3 * u, 69 * u);
    const Rect stages =
        checks ? Rect::f(stages_room.x, stages_room.y, stages_room.w, stages_room.h - checks_h - 2 * u) : stages_room;
    const Rect checklist = Rect::f(stages_room.x, stages_room.bottom() - checks_h, stages_room.w, checks_h);
    if (art) {
        p.group(stages, "STAGES / MISSION DELTA-V");
        if (checks) p.group(checklist, "PRE-LAUNCH CHECKS");
        p.group(destinations, "DESTINATIONS");
        p.group(vehicle, "VEHICLE");
        return;
    }
    if (d_.on_vab_panel) {
        d_.on_vab_panel("stages", stages);
        if (checks) d_.on_vab_panel("checks", checklist);
        d_.on_vab_panel("destinations", destinations);
        d_.on_vab_panel("vehicle", vehicle);
    }
    if (checks)
        d_.checklist_strip(c, s, Rect::f(checklist.x + 1.3 * u, checklist.y + 5 * u, checklist.w - 2.6 * u,
                                         checklist.h - 6.2 * u));
    if (pending)
        p.text(report.empty_craft() ? "EMPTY CRAFT" : "DELTA-V COMPUTING", 2.6f, AMBER, stages.centerx(), stages.y + 10 * u,
               Anchor::Center, stages.w - 3 * u);
    else {
        const double top = 8.5 * u, bottom = stages.h - 4 * u, room = bottom - top;
        const size_t fit = std::max<size_t>(1, static_cast<size_t>(room / (5.0 * u)));
        const size_t count = report.stages.size();
        const auto slice = page_slice(count, std::min(count ? count : 1, fit), s.received);
        const size_t shown = std::max<size_t>(1, std::min(count, fit));
        const double pitch = std::min((tall ? 8.0 : 13.5) * u, room / static_cast<double>(shown));
        const bool two_lines = pitch >= 18;
        const char* cols[] = {"STAGE", "DELTA-V", "TWR", "BURN"};
        for (int i = 0; i < 4; ++i)
            p.text(cols[i], 2.6f, st_.dim, stages.x + stages.w * (.11 + i * .25), stages.y + 5.4 * u, Anchor::Center, stages.w * .22);
        for (size_t i = slice.begin; i < slice.end; ++i) {
            const auto& st = report.stages[i];
            const double y = stages.y + top + (i - slice.begin) * pitch + 4;
            const Color twr = twr_level(report, i, d_.config().vab.twr) == TwrLevel::Bad    ? RED
                              : twr_level(report, i, d_.config().vab.twr) == TwrLevel::Warn ? AMBER
                                                                                            : st_.good;
            const std::string cells[] = {std::to_string(st.stage), number(st.delta_v), number(st.twr, 2), number(st.burn) + " s"};
            for (int j = 0; j < 4; ++j)
                p.text(cells[j], 2.6f, j == 2 ? twr : st_.ink, stages.x + stages.w * (.11 + j * .25), y, Anchor::Center,
                       stages.w * .22);
            const auto lines = stage_detail_lines(st);
            if (two_lines && !lines.empty()) p.text(lines.front(), 2.6f, st_.dim, stages.x + 2 * u, y + 7, Anchor::TopLeft, stages.w - 4 * u);
        }
        if (slice.pages > 1)
            p.text(fmt::str("STAGES PAGE %zu / %zu", slice.page + 1, slice.pages), 2.6f, st_.dim, stages.x + u,
                   stages.bottom() - 2.5 * u, Anchor::TopLeft, stages.w - 2 * u);
    }
    // DESTINATIONS: a reached destination is a lit tile (green, black legend, a check); one out of reach stays an
    // unlit key with its shortfall; the chosen target has the cursor.
    const auto& ds = d_.config().vab.destinations;
    const double cellw = (destinations.w - 2 * u) / 3;
    // Two rows a key: the name over its delta-v, with the shortfall (its own text, as Classic) or the check at the
    // right. One face for every name.
    Face dest_face = ONE;
    for (const auto& d : ds) dest_face = std::min(dest_face, fitting(c, destination_label(d.key), ONE, cellw - .7 * u - 6));
    for (size_t i = 0; i < ds.size(); ++i) {
        const auto& d = ds[i];
        const Rect r = Rect::f(destinations.x + u + (i % 3) * cellw, destinations.y + (5 + (i / 3) * 5.5) * u, cellw - .7 * u, 4.4 * u);
        const ReachMark mark = reach_mark(mission.total, d.delta_v, pending);
        const bool reach = !pending && mark.known && mark.reach;
        const std::string name = destination_label(d.key);  // as written: the faces fold it to capitals
        c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, name});
        fill(c, r, reach ? st_.ink : st_.dim);
        fill(c, r.inflate(-2, -2), reach ? st_.good : st_.key);
        const Color ink = reach ? st_.black : pending ? st_.dim : st_.edge;
        const bool rows = r.h >= 15;
        const Face nf = rows && r.h < 17 ? TINY : dest_face;
        const int top = r.y + (r.h - (height_of(nf) + 1 + 5)) / 2;
        if (rows) {
            put(c, legend_for(c, name, r.w - 6), nf, ink, r.x + 3, top, Anchor::TopLeft, r.w - 6);
            const int y2 = top + height_of(nf) + 1;
            put(c, number(d.delta_v), TINY, ink, r.x + 3, y2, Anchor::TopLeft, r.w * .5);
            if (reach) pixel::sprite(c, CHECK, r.right() - 7, y2 + 2, st_.black);
            else if (mark.known && !mark.reach) put(c, mark.shortfall, TINY, pending ? st_.dim : st_.warning, r.right() - 3, y2, Anchor::TopRight, r.w * .45);
        } else {  // a low key: the name, and the shortfall or the check
            const int side = reach ? 8 : mark.known && !mark.reach ? width_of(c, mark.shortfall, TINY) + 3 : 0;
            put(c, legend_for(c, name, r.w - 6 - side), TINY, ink, r.x + 3, r.centery(), Anchor::MidLeft, r.w - 6 - side);
            if (reach) pixel::sprite(c, CHECK, r.right() - 6, r.centery() + 1, st_.black);
            else if (side) put(c, mark.shortfall, TINY, pending ? st_.dim : st_.warning, r.right() - 3, r.centery(), Anchor::MidRight);
        }
        if (dest && dest->key == d.key) rim(c, r.inflate(4, 4), st_.caution);
    }
    auto v = [&](const std::optional<double>& x) { return x ? number(*x, 1) : "--"; };
    // the facility limits beside the figures ("18.4 t / 140.0 t", "42 / 255"); red when over (cost: the funds)
    auto lim = [&](const char* key) {
        const std::string l = limit_suffix(report, key);
        return l.empty() ? l : " " + l;
    };
    const char* limited[] = {"mass", "", "parts", "", "cost", ""};
    const std::pair<const char*, std::string> fields[] = {
        {"MASS", v(report.mass) + " t" + lim("mass")},
        {"DRY MASS", v(report.dry) + " t"},
        {"PARTS", (report.parts ? std::to_string(*report.parts) : "--") + lim("parts")},
        {"CREW / SEATS", (report.crew ? std::to_string(*report.crew) : "--") + " / " +
                             (report.seats ? std::to_string(*report.seats) : "--")},
        {"COST", report.cost ? program_value(*report.cost) : "--"},
        {"FUNDS", report.funds ? program_value(*report.funds) : "--"}};
    const double inset = tall ? 1.8 * u : u;
    for (int i = 0; i < 6; ++i) {
        const double x = vehicle.x + inset + (i % 2) * (vehicle.w - 2 * u) / 2, y = vehicle.y + (6 + (i / 2) * 9) * u;
        p.text(fields[i].first, 2.6f, st_.dim, x, y, Anchor::TopLeft, vehicle.w * .45);
        p.value_text(fields[i].second, TWO, *limited[i] && over_limit(report, limited[i]) ? RED : st_.ink, x, y + (tall ? 3.0 : 2.6) * u + 7, vehicle.w * .45);
    }
    p.text(mission_basis(report, mission), 2.6f, st_.dim, tall ? 3 * u : 2 * u, foot + u, Anchor::TopLeft, c.w - (tall ? 6 : 4) * u);
    if (!tall) mode_strip(p, Rect::f(2 * u, foot + 4 * u, c.w - 4 * u, 4.5 * u), "construction");
}

}  // namespace ksphmi
