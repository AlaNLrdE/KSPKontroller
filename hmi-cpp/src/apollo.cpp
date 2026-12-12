#include "buildinfo.hpp"
#include "apollo.hpp"
#include "gputextures.hpp"
#include "audio.hpp"
#include "cockpit.hpp"
#include "facilitytouch.hpp"
#include "mechjebpage.hpp"
#include "resource_ui.hpp"

#include <algorithm>
#include <tuple>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <memory>

#include "display.hpp"
#include "flightdeck.hpp"
#include "fmt.hpp"
#include "log.hpp"
#include "cautions.hpp"
#include "gauges.hpp"
#include "navball.hpp"
#include "orbitart.hpp"
#include "contractscene.hpp"
#include "scansatscene.hpp"
#include "dockingscene.hpp"
#include "events.hpp"
#include "orbitscene.hpp"
#include "scenes.hpp"
#include "segments.hpp"
#include "steamdials.hpp"
#include "steampunk.hpp"
#include "tracking.hpp"
#include "theme.hpp"

namespace ksphmi {

namespace {

// ------------------------------------------------------------------------------------------- palette
// Shared instrument geometry, with a scoped palette for each independently cached skin.
struct InstrumentPalette {
    Color GREY_TOP{134, 137, 138}, GREY_BOTTOM{112, 115, 116};
    Color INK{240, 240, 232}, SHADOW{54, 56, 57}, DIM_INK{196, 198, 192};
    Color PLATE{20, 21, 22}, BEZEL{48, 50, 52}, BEZEL_HI{92, 95, 97}, WELL{6, 8, 9};
    // LAMP_LEGEND #B4B6AE: unlit legends 5.3:1 on LAMP_OFF (R-041, style review S-009 / S-020; was #7A7C76, 2.5:1).
    Color LAMP_OFF{60, 62, 61}, LAMP_LEGEND{180, 182, 174}, LAMP_TEXT{34, 26, 16};
    Color L_WHITE{240, 236, 214}, L_GREEN{124, 232, 120}, L_AMBER{255, 178, 42}, L_RED{246, 66, 48};
    Color POINTER{246, 244, 232};
};
thread_local InstrumentPalette palette;
thread_local bool brass = false;
thread_local SteampunkArt* steam_art = nullptr;
struct ArtScope {
    SteampunkArt* previous = steam_art;
    explicit ArtScope(SteampunkArt* art) { steam_art = art; }
    ~ArtScope() { steam_art = previous; }
};
struct PaletteScope {
    InstrumentPalette previous = palette;
    bool previous_brass = brass;
    explicit PaletteScope(bool steam) {
        brass = steam;
        palette = InstrumentPalette{};
        if (steam) {
            palette.GREY_TOP = {9, 22, 25};
            palette.GREY_BOTTOM = {5, 13, 16};
            palette.INK = {237, 218, 174};
            palette.DIM_INK = {194, 172, 126};
            palette.SHADOW = {7, 8, 8};
            palette.PLATE = {18, 20, 20};
            palette.BEZEL = {112, 78, 34};
            palette.BEZEL_HI = {220, 176, 92};
            palette.WELL = {9, 13, 14};
            palette.POINTER = {255, 202, 94};
            palette.LAMP_OFF = {42, 39, 29};
            palette.LAMP_LEGEND = {164, 148, 112};
        } else {
            palette.GREY_TOP = {195, 197, 191};
            palette.GREY_BOTTOM = {177, 180, 175};
            palette.INK = {26, 29, 27};
            palette.DIM_INK = {65, 70, 64};
            palette.SHADOW = {206, 208, 200};
            palette.PLATE = {188, 191, 185};
        }
    }
    ~PaletteScope() {
        palette = previous;
        brass = previous_brass;
    }
};

float rnd(double v) { return static_cast<float>(std::lround(v)); }

Color mix(Color a, Color b, double t) {
    return Color{uint8_t(std::lround(a.r + (b.r - a.r) * t)), uint8_t(std::lround(a.g + (b.g - a.g) * t)),
                 uint8_t(std::lround(a.b + (b.b - a.b) * t)), 255};
}

std::string upper(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

// UTF-8 code points as separate strings (letter-spaced text is drawn one character at a time).
std::vector<std::string> chars(const std::string& s) {
    std::vector<std::string> out;
    for (size_t i = 0; i < s.size();) {
        size_t n = 1;
        unsigned char b = static_cast<unsigned char>(s[i]);
        if (b >= 0xF0)
            n = 4;
        else if (b >= 0xE0)
            n = 3;
        else if (b >= 0xC0)
            n = 2;
        out.push_back(s.substr(i, n));
        i += n;
    }
    return out;
}

constexpr float TRACK = .12f;  // letter spacing of the painted labels, in font heights

// Style review S-007 (owner Q6): Cinzel has no lower case ("30.00 MM" read as millimetres, "37M 17S" as megametres),
// so steampunk letters only words in it; every word holding a figure, and every SI unit, is set in Crimson Pro, in
// its own case. Crimson's capitals are 0.40 of the size against Cinzel's ~0.48: figures are drawn 1.2x larger.
constexpr float FIGURE_SCALE = 1.2f;
bool unit_word(const std::string& w) {
    static const char* const units[] = {"m", "km", "Mm", "Gm", "m/s", "m/s²", "t", "kg", "s", "ms", "min", "h", "d",
                                        "kN", "kPa", "atm", "K", "°", "%", "g", "mm", "kn"};
    for (const char* unit : units)
        if (w == unit) return true;
    return false;
}
// S-025 (owner Q6): Cinzel is for headings and labels of a few words; a sentence or a name (any lower-case letter,
// or more than four words) is set entirely in Crimson Pro, in its own case, with a tight letter spacing.
bool steam_sentence(const std::vector<std::string>& cs) {
    int words = cs.empty() ? 0 : 1;
    for (size_t i = 0; i < cs.size(); ++i) {
        if (cs[i].size() == 1 && std::islower(static_cast<unsigned char>(cs[i][0]))) return true;
        if (cs[i] == " " && i + 1 < cs.size() && cs[i + 1] != " ") ++words;
    }
    return words > 4;
}
constexpr float SENTENCE_TRACK = .02f;

// Per character of `cs`: whether its word (between spaces) is a figure word in steampunk (no one else uses this).
std::vector<bool> figure_chars(const std::vector<std::string>& cs) {
    if (steam_sentence(cs)) return std::vector<bool>(cs.size(), true);
    std::vector<bool> out(cs.size(), false);
    for (size_t i = 0; i < cs.size();) {
        size_t j = i;
        std::string word;
        bool digit = false;
        while (j < cs.size() && cs[j] != " ") {
            word += cs[j];
            digit = digit || (cs[j].size() == 1 && std::isdigit(static_cast<unsigned char>(cs[j][0])));
            ++j;
        }
        if (digit || unit_word(word))
            for (size_t k = i; k < j; ++k) out[k] = true;
        i = j + 1;
    }
    return out;
}

int spaced_width(Canvas& c, const std::string& s, float units, float track = TRACK) {
    std::unique_ptr<TypefaceScope> face;
    if (brass) face = std::make_unique<TypefaceScope>(c, steam_font(true));
    Font& f = c.font(units);
    auto cs = chars(s);
    const std::vector<bool> figure = brass ? figure_chars(cs) : std::vector<bool>(cs.size(), false);
    Font* fig = nullptr;
    if (std::find(figure.begin(), figure.end(), true) != figure.end()) {
        TypefaceScope crimson(c, steam_font(false));
        fig = &c.font(units * FIGURE_SCALE);
    }
    int w = 0;
    for (size_t i = 0; i < cs.size(); ++i) w += c.text_width(figure[i] ? *fig : f, cs[i]);
    if (brass && steam_sentence(cs)) track = std::min(track, SENTENCE_TRACK);
    return w + static_cast<int>(std::lround(track * f.height() * .6)) * std::max(0, int(cs.size()) - 1);
}

// Painted (silk-screened) label: wide letter spacing and a one-pixel shadow cut into the panel.
Rect label(Canvas& c, const std::string& s, float units, double x, double y, Anchor a = Anchor::TopLeft,
           Color color = palette.INK, bool shadow = true, float track = TRACK) {
    std::unique_ptr<TypefaceScope> face;
    if (brass) face = std::make_unique<TypefaceScope>(c, steam_font(true));
    Font& f = c.font(units);
    if (brass && steam_sentence(chars(s))) track = std::min(track, SENTENCE_TRACK);
    const int tw = spaced_width(c, s, units, track), th = f.height();
    const int sp = static_cast<int>(std::lround(track * th * .6));
    int ix = static_cast<int>(x), iy = static_cast<int>(y);
    Rect r(ix, iy, tw, th);
    switch (a) {
        case Anchor::TopLeft:
            break;
        case Anchor::TopRight:
            r.x = ix - tw;
            break;
        case Anchor::Center:
            r.x = ix - tw / 2, r.y = iy - th / 2;
            break;
        case Anchor::MidTop:
            r.x = ix - tw / 2;
            break;
        case Anchor::MidLeft:
            r.y = iy - th / 2;
            break;
        case Anchor::MidRight:
            r.x = ix - tw, r.y = iy - th / 2;
            break;
    }
    const int off = std::max(1, static_cast<int>(.07 * c.u));
    const auto cs = chars(s);
    const std::vector<bool> figure = brass ? figure_chars(cs) : std::vector<bool>(cs.size(), false);
    Font* fig = nullptr;
    int lift = 0;  // Crimson's baseline onto Cinzel's
    if (std::find(figure.begin(), figure.end(), true) != figure.end()) {
        TypefaceScope crimson(c, steam_font(false));
        fig = &c.font(units * FIGURE_SCALE);
        lift = TTF_FontAscent(f.ttf()) - TTF_FontAscent(fig->ttf());
    }
    for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
        int pen = r.x + (pass ? 0 : off);
        for (size_t i = 0; i < cs.size(); ++i) {
            const std::string& ch = cs[i];
            if (figure[i]) {
                TypefaceScope crimson(c, steam_font(false));
                c.text(ch, units * FIGURE_SCALE, pass ? color : palette.SHADOW, pen, r.y + lift + (pass ? 0 : off));
                pen += c.text_width(*fig, ch) + sp;
                continue;
            }
            if (ch != " ") c.text(ch, units, pass ? color : palette.SHADOW, pen, r.y + (pass ? 0 : off));
            pen += c.text_width(f, ch) + sp;
        }
    }
    return r;
}

// Largest size (in 0.05 unit steps, at most `units`) at which every text fits in `room` pixels.
float fit(Canvas& c, const std::vector<std::string>& texts, float units, double room) {
    int widest = 1;
    for (const auto& t : texts) widest = std::max(widest, spaced_width(c, t, units));
    return static_cast<float>(std::floor(units * std::min(1.0, room / widest) * 20) / 20);
}

// An engraved chamfered name plate over a pipe rail; its centre stays clear of adjacent instrument labels.
void steam_title(Canvas& c, const Rect& r, const std::string& title, float size = 1.7f) {
    if (title.empty()) return;
    const double u = c.u;
    const float units = fit(c, {title}, size, r.w - 2.5 * u);
    const double width = spaced_width(c, title, units) + 2.2 * u, x = r.centerx() - width / 2, y = r.y - .25 * u,
                 h = (2.1 + (size - 1.7) * 1.2) * u;
    const Rect plate_box = Rect::f(x, y, width, h);
    Canvas::Owned own(c, {Canvas::LayoutBox::Frame, Rect(), plate_box, plate_box.inflate(.4 * u, .4 * u), title});
    auto plate = [&](double inset, Color color) {
        const double xx = x + inset, yy = y + inset, ww = width - 2 * inset, hh = h - 2 * inset, cut = .65 * u;
        c.polygon({{float(xx + cut), float(yy)},
                   {float(xx + ww - cut), float(yy)},
                   {float(xx + ww), float(yy + hh / 2)},
                   {float(xx + ww - cut), float(yy + hh)},
                   {float(xx + cut), float(yy + hh)},
                   {float(xx), float(yy + hh / 2)}},
                  color);
    };
    plate(0, Color{160, 113, 52});
    plate(.15 * u, Color{8, 19, 21});
    label(c, title, units, r.centerx(), y + h / 2, Anchor::Center, palette.INK, false, .07f);
}

// Where bezel() puts its title (Steampunk: the whole name plate), measured as bezel() does: the DESCENT chips in the
// ORBIT title row start right of it.
Rect bezel_title_extent(Canvas& c, const Rect& r, const std::string& title) {
    if (title.empty()) return Rect();
    const double u = c.u;
    if (brass) {  // steam_art is set only while the art is built; brass holds in both passes
        const float units = fit(c, {title}, 1.7f, r.w - 2.5 * u);
        const double width = spaced_width(c, title, units) + 2.2 * u;
        return Rect::f(r.centerx() - width / 2, r.y - .25 * u, width, 2.1 * u);
    }
    const double h = c.font(1.7f).height();
    return Rect::f(r.x + 2.6 * u, r.y + 1.3 * u - h / 2, spaced_width(c, title, 1.7f), h);
}

// A slotted screw head.
void screw(Canvas& c, double x, double y, double r, double angle) {
    c.circle(float(x), float(y), float(r * 1.25), Color{86, 88, 89});
    c.circle(float(x), float(y), float(r), Color{60, 62, 63});
    c.circle(float(x - .1 * r), float(y - .1 * r), float(r * .82),
             (brass ? Color{222, 180, 96} : Color{150, 153, 154}));
    c.circle(float(x + .08 * r), float(y + .08 * r), float(r * .6),
             (brass ? Color{157, 112, 49} : Color{128, 131, 132}));
    double dx = std::cos(angle) * r * .8, dy = std::sin(angle) * r * .8;
    c.line({float(x - dx), float(y - dy)}, {float(x + dx), float(y + dy)}, std::max(1.5f, float(.22 * r)),
           Color{44, 46, 47});
}

// A groove across the panel: dark cut with a light lower lip.
void groove(Canvas& c, double x0, double x1, double y) {
    float t = std::max(1.0f, rnd(.12 * c.u));
    c.fill_rect(float(x0), float(y), float(x1 - x0), t, Color{66, 68, 69});
    c.fill_rect(float(x0), float(y + t), float(x1 - x0), t, Color{168, 171, 171});
}

// White group line around related instruments, broken at the top for its title (painted Apollo panel markings).
void frame(Canvas& c, const Rect& r, const std::string& title) {
    const double u = c.u;
    if (steam_art) {
        steam_art->panel(r, 2.0 * u);
        if (brass) {
            c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, title});
            steam_title(c, r, title);
        } else {  // S-017: one Apollo title size, 2.6u INK with +0.06 em, as INSTRUMENTS' panels
            const float units = title.empty() ? 2.6f : fit(c, {title}, 2.6f, r.w - 5 * u);
            const Rect band = title.empty() ? Rect()
                                            : Rect::f(r.x + 1.5 * u, r.y + .2 * u, spaced_width(c, title, units, .06f) + 2 * u, 3 * u);
            Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band.inflate(0, 1.0 * u), title});
            if (!title.empty())
                label(c, title, units, r.x + 2.5 * u, r.y + 1.7 * u, Anchor::MidLeft, palette.INK, true, .06f);
        }
        return;
    }
    const float t = std::max(2.0f, rnd(.17 * u));
    const float units = 1.7f;
    int tw = title.empty() ? 0 : spaced_width(c, title, units);
    float gap_l = float(r.x + 1.4 * u), gap_r = title.empty() ? gap_l : float(gap_l + tw + 1.2 * u);
    const double title_h = c.font(units).height();
    const Rect band = title.empty() ? Rect() : Rect::f(gap_l, r.y - title_h / 2, gap_r - gap_l, title_h);
    Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band.inflate(.6 * u, .4 * u), title});
    auto line = [&](float x, float y, float w, float h) {
        c.fill_rect(x + 1, y + 1, w, h, palette.SHADOW);
        c.fill_rect(x, y, w, h, palette.INK);
    };
    line(float(r.x), float(r.y), gap_l - r.x, t);
    line(gap_r, float(r.y), float(r.right()) - gap_r, t);
    line(float(r.x), float(r.bottom() - t), float(r.w), t);
    line(float(r.x), float(r.y), t, float(r.h));
    line(float(r.right() - t), float(r.y), t, float(r.h));
    if (!title.empty()) label(c, title, units, gap_l + .6 * u, r.y + t / 2.0, Anchor::MidLeft);
}

// Raised dark bezel around a display (ORBIT, NavBall, scope): screws in the corners, title on the top band.
// Returns the well inside it.
Rect bezel(Canvas& c, const Rect& r, const std::string& title, bool art) {
    const double u = c.u;
    const double top = title.empty() ? 1.1 * u : 2.6 * u, side = 1.1 * u;
    Rect well = Rect::f(r.x + side, r.y + top, r.w - 2 * side, r.h - top - side);
    if (!art) return well;
    const Rect band = title.empty() ? Rect() : Rect::f(r.x, r.y, r.w, top);
    Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, brass ? Rect() : band, brass ? Rect() : band, title});
    if (steam_art) {
        steam_art->panel(r, 2 * u);
        if (brass)
            steam_title(c, r, title);
        else if (!title.empty())
            label(c, title, 1.7f, r.x + 2.6 * u, r.y + 1.3 * u, Anchor::MidLeft);
        return well;
    }
    c.rounded_rect(r.inflate(.5 * u, .5 * u), rnd(1.3 * u), Color{82, 84, 85});  // shadow of the recess
    c.rounded_rect(r, rnd(1.1 * u), palette.BEZEL);
    c.fill_rect(float(r.x + 1.1 * u), float(r.y + .15 * u), float(r.w - 2.2 * u), std::max(1.0f, rnd(.15 * u)),
                palette.BEZEL_HI);
    c.rounded_rect(well.inflate(.5 * u, .5 * u), rnd(.7 * u), Color{24, 25, 26});
    c.rounded_rect(well, rnd(.5 * u), palette.WELL);
    const double sr = .5 * u, in = .62 * u + sr * .3;
    screw(c, r.x + in, r.y + in, sr, .6);
    screw(c, r.right() - in, r.y + in, sr, 2.1);
    screw(c, r.x + in, r.bottom() - in, sr, 1.2);
    screw(c, r.right() - in, r.bottom() - in, sr, .2);
    if (!title.empty()) label(c, title, 1.7f, r.x + 2.6 * u, r.y + top / 2 - .05 * u, Anchor::MidLeft);
    return well;
}

// The check mark beside a lamp legend of `units` (R-005): at least the legend's cap height and 1.2u.
double lamp_check_height(Canvas& c, float units) { return std::max(.8 * units, 1.2) * c.u; }
double lamp_check_room(Canvas& c, float units) {
    return Canvas::check_mark_width(float(lamp_check_height(c, units))) + .5 * c.u;
}

// A Steampunk bulb lamp's bulb: its radius, centre x and where its legend starts. The bulb's brass rim (1.18 radius)
// stays inside the lamp with 0.3u to spare, and a thumb-sized touch key does not grow a dinner plate (visual QA
// 2026-12-05: the rim crossed the touch panel's group border). The legend starts 0.45u clear of the rim (visual QA
// 2026-12-06 SP-29: it started on the rim). With a `legend` of `units`: when it would be lettered below the census
// floor (BRASS_LEGEND_FLOOR) beside a full-size bulb, the bulb gives up room first, down to 0.6 of its size (SP-01,
// SP-02: STOWED, RADIATOR, CARGO BAY were 7 px on the touch panel, worse with the Mac's glyph widths).
struct Bulb {
    double radius, cx, text_x;
};
constexpr float BRASS_LEGEND_FLOOR = 1.95f;
// Set while a cockpit painter letters a group of lamps at one size (CockpitPainter::sizing_legend): the bulb is
// sized for the group's longest legend, so the group keeps one bulb size and one legend column.
thread_local const std::string* bulb_sizing = nullptr;
Bulb brass_bulb(Canvas& c, const Rect& r, const std::string& legend = "", float units = 0, double reserve = 0) {
    const double u = c.u, full = std::min({r.h * .34, r.w * .16, 3.2 * u});
    auto room = [&](double radius) { return r.w - .95 * u - 2.36 * radius - reserve; };  // text_x .. right - .2u
    double radius = full;
    if (!legend.empty() && units > 0) {
        const std::string& sized = bulb_sizing && !bulb_sizing->empty() ? *bulb_sizing : legend;
        const double need = spaced_width(c, sized, std::min(units, BRASS_LEGEND_FLOOR), .03f);
        if (room(full) < need) radius = std::max(full * .6, (r.w - .95 * u - reserve - need) / 2.36);
    }
    const double cx = r.x + radius * 1.18 + .3 * u;
    return {radius, cx, cx + radius * 1.18 + .45 * u};
}

// A Steampunk bulb at (cx, cy): brass rim (1.18 radius), glass lit in `lit` or dark.
void brass_bulb_at(Canvas& c, double cx, double cy, double radius, const Color* lit) {
    const Color glow = lit ? *lit : Color{53, 36, 15};
    c.circle(float(cx), float(cy), float(radius * 1.18), Color{31, 20, 10});
    c.circle(float(cx), float(cy), float(radius * 1.04), Color{173, 113, 43});
    c.circle(float(cx), float(cy), float(radius * .88), Color{60, 39, 13});
    for (int i = 0; i < 7; ++i)
        c.circle(float(cx - radius * .04 * i), float(cy - radius * .04 * i), float(radius * (.78 - i * .07)),
                 mix(glow, Color{9, 8, 4}, .40 - i * .05));
    c.circle(float(cx - radius * .24), float(cy - radius * .27), float(radius * .15),
             lit ? Color{255, 231, 164} : Color{104, 77, 37});
}

// Square backlit annunciator. Art: housing and the unlit legend; live: the lit face over it. `check`: a check mark
// follows the legend in the legend's ink (a reachable VAB destination, R-005).
void lamp(Canvas& c, const Rect& r, const std::string& legend, float units, bool art, const Color* lit,
          bool check = false) {
    const double u = c.u;
    Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    const float rad = rnd(.35 * u);
    Rect face = r.inflate(-.5 * u, -.5 * u);
    if (brass && r.w <= r.h * 1.2 && legend.size() == 1) {
        // S-021: a square one-character key (MechJeb's - / +) is one large jewel, its legend on the glass; within the
        // narrower side of a tall key (the touch screen's action groups).
        const double radius = std::min(r.h, r.w) * .42, cx = r.centerx(), cy = r.centery();
        if (art || lit) {
            c.circle(float(cx), float(cy), float(radius * 1.1), Color{31, 20, 10});
            c.circle(float(cx), float(cy), float(radius), Color{173, 113, 43});
            c.circle(float(cx), float(cy), float(radius * .84), lit ? mix(*lit, Color{9, 8, 4}, .3) : Color{42, 39, 29});
            label(c, legend, std::max(units, float(radius * 1.5 / u)), cx, cy, Anchor::Center, Color{244, 227, 188},
                  false, 0);
        }
        return;
    }
    if (brass) {
        const double reserve = check ? lamp_check_room(c, units) : 0;
        const Bulb bulb = brass_bulb(c, r, legend, units, reserve);
        const double radius = bulb.radius, cx = bulb.cx, cy = r.centery();
        if (art || lit) {
            brass_bulb_at(c, cx, cy, radius, lit);
            const double x = bulb.text_x;
            const double room = r.right() - x - .2 * u - reserve;
            const float fu = fit(c, {legend}, units, room);
            const Color ink = lit ? palette.INK : palette.DIM_INK;
            label(c, legend, fu, x, cy, Anchor::MidLeft, ink, false, .03f);
            if (check)
                c.check_mark(float(x + spaced_width(c, legend, fu, .03f) + .5 * u), float(cy),
                             float(lamp_check_height(c, fu)), ink);
        }
        return;
    }
    auto legend_at = [&](Color ink) {
        if (!check) {
            label(c, legend, units, face.centerx(), face.centery(), Anchor::Center, ink, false, .06f);
            return;
        }
        const double h = lamp_check_height(c, units), tw = spaced_width(c, legend, units, .06f);
        const double x = face.centerx() - (tw + lamp_check_room(c, units)) / 2;
        label(c, legend, units, x, face.centery(), Anchor::MidLeft, ink, false, .06f);
        c.check_mark(float(x + tw + .5 * u), float(face.centery()), float(h), ink);
    };
    if (art) {
        if (steam_art)
            steam_art->panel(r, .75 * u);
        else {
            c.rounded_rect(r.inflate(.3 * u, .3 * u), rad + 2, Color{86, 88, 89});
            c.rounded_rect(r, rad, Color{30, 31, 32});
        }
        c.rounded_rect(face, rad * .6f, palette.LAMP_OFF);
        c.fill_rect(float(face.x + 2), float(face.y + 1), float(face.w - 4), std::max(1.0f, rnd(.12 * u)),
                    Color{78, 80, 79});
        legend_at(palette.LAMP_LEGEND);
        return;
    }
    if (!lit) return;
    c.layout_box({Canvas::LayoutBox::Cover, face, {}, {}, ""});  // the lit face over the art's unlit legend
    c.rounded_rect(face, rad * .6f, mix(*lit, Color{0, 0, 0}, .18));
    c.rounded_rect(face.inflate(-.35 * u, -.35 * u), rad * .5f, *lit);
    c.rounded_rect(face.inflate(-.35 * u, -1.1 * u), rad * .5f, mix(*lit, Color{255, 255, 255}, .25));
    legend_at(palette.LAMP_TEXT);
}

void instrument_window(Canvas& c, float x, float y, const seg::Layout& l) {
    if (!brass) {
        seg::window(c, x, y, l);
        return;
    }
    Rect r = Rect::f(x, y, l.w, l.h);
    if (steam_art) {
        steam_art->panel(r, .8 * c.u);
        return;
    }
    c.rounded_rect(r.inflate(2, 2), 3, palette.BEZEL_HI);
    c.rounded_rect(r, 2, palette.WELL);
}

void instrument_digits(Canvas& c, float x, float y, const seg::Layout& l, const std::string& text, Color on) {
    if (!brass) {
        seg::draw(c, x, y, l, text, on);
        return;
    }
    const Color ink = on == seg::GREEN ? palette.INK : on;
    float units = float(l.digit_h / c.u);
    const int width = c.text_width(c.font(units), text);
    units *= std::min(1.0f, (l.w - 2 * l.pad_x) / std::max(1, width));
    c.text(text, units, ink, x + l.w - l.pad_x, y + l.h / 2, Anchor::MidRight);
}

// -------------------------------------------------------------------------------------- readouts
struct Reading {
    std::string text, unit;
};

Reading split(const std::string& s) {
    size_t sp = s.rfind(' ');
    if (sp == std::string::npos) return {s, ""};
    return {s.substr(0, sp), s.substr(sp + 1)};
}

// A countdown or a period on a fixed HHH:MM:SS window; past 999 hours it switches to days (D:H:M).
Reading hms(double s, int day_hours) {
    if (!std::isfinite(s)) return {"--:--:--", "H:M:S"};
    const char* sign = s < 0 ? "-" : "";
    long long t = std::llround(std::min(std::fabs(s), 1e12));
    long long h = t / 3600, m = t / 60 % 60, sec = t % 60;
    if (h < 1000) return {fmt::str("%s%lld:%02lld:%02lld", sign, h, m, sec), "H:M:S"};
    long long day = static_cast<long long>(day_hours) * 3600, d = std::min(t / day, 999LL);
    return {fmt::str("%s%lld:%02lld:%02lld", sign, d, t % day / 3600, m), "D:H:M"};
}

Color seg_color(Color theme_color) {
    if (theme_color == theme::WARN) return seg::AMBER;
    if (theme_color == theme::BAD) return seg::RED;
    return seg::GREEN;
}

std::string amount_text(double v) { return fmt::str(std::fabs(v) >= 100 ? "%.0f" : "%.1f", v); }

constexpr const char* METER_LABELS[6] = {"ELEC", "LIQ FUEL", "OXIDIZER", "MONOPROP", "SOLID", "XENON"};
constexpr int R_LIVE = 0, R_UNKNOWN = 1, R_ABSENT = 2;

const Resource* find_resource(const Snapshot& s, const char* name) {
    if (!s.systems) return nullptr;
    const Resource* found = nullptr;
    for (const auto& r : s.systems->resources)
        if (r.name == name) found = &r;
    return found;
}

int resource_state(const Resource& r) {
    if (r.fraction()) return R_LIVE;
    return r.capacity && *r.capacity == 0 ? R_ABSENT : R_UNKNOWN;
}

// Base panel texture written straight into the surface: vertical light falloff, horizontal brushing, fine grain.
void brushed(SDL_Surface* s) {
    uint32_t seed = 0x2545F491u;
    auto next = [&] {
        seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
        return seed;
    };
    for (int y = 0; y < s->h; ++y) {
        double t = double(y) / std::max(1, s->h - 1);
        Color base = mix(palette.GREY_TOP, palette.GREY_BOTTOM, t);
        int row = int(next() % 5) - 2;  // brushing: each row a little lighter or darker
        auto* px = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(s->pixels) + y * s->pitch);
        for (int x = 0; x < s->w; ++x) {
            int n = row + int(next() % 5) - 2;
            auto ch = [&](int v) { return uint32_t(std::clamp(v + n, 0, 255)); };
            px[x] = 0xFF000000u | ch(base.r) << 16 | ch(base.g) << 8 | ch(base.b);
        }
    }
}

// --------------------------------------------------------------------------------------- geometry
struct TileGeo {
    seg::Layout main, time;
    float mx, my, tx, ty;
};

TileGeo tile_geo(Canvas& c, const Rect& r, const std::string& pattern, bool timed) {
    const double u = c.u;
    TileGeo g;
    g.main = seg::layout(pattern, rnd(3.2 * u));
    g.mx = float(r.x + .7 * u), g.my = float(r.bottom() - g.main.h - .3 * u);
    if (timed) {
        double room = r.right() - .7 * u - (g.mx + g.main.w + 4.3 * u);
        float dh = rnd(1.55 * u);
        g.time = seg::layout("888:88:88", dh);
        if (g.time.w > room) g.time = seg::layout("888:88:88", std::max(4.0f, std::floor(float(dh * room / g.time.w))));
        g.tx = float(r.right() - .7 * u - g.time.w), g.ty = float(r.bottom() - .3 * u - g.time.h);
    }
    return g;
}

void tile(Canvas& c, bool art, Display& d, const Rect& r, const char* name, const std::string& pattern,
          const Reading& value, Color color, const Reading* time = nullptr, const char* time_label = nullptr,
          const SteamDial* dial = nullptr) {
    const double u = c.u;
    if (brass) {
        if (dial) {
            const SteamDialGeometry g = steam_dial_geometry(c, r);
            if (art) {
                if (steam_art) steam_art->dial(g.cx, g.cy, g.r);
                steam_dial_scale(c, g, *dial);
                steam_title(c, r, name, 2.0f);  // S-014: the dial's cartouche at 2.0u
                if (steam_art) steam_art->panel(g.reading, .7 * u);
                return;
            }
            if (d.on_tile_begin) d.on_tile_begin(r);
            steam_dial_needle(c, g, *dial);
            const std::string text = value.text + (value.unit.empty() ? "" : " " + value.unit);
            const float maximum = 3.8f;  // S-014: VALUE tier in Crimson Pro (cap ~1.5u)
            const float units =
                maximum *
                float(std::min(1.0, (g.reading.w - 1.2 * u) / std::max(1, c.text_width(c.font(maximum), text))));
            const bool limit =
                std::isfinite(dial->value) && (dial->value < dial->minimum || dial->value > dial->maximum);
            c.text(text, units,
                   color == theme::BAD    ? palette.L_RED
                   : color == theme::WARN ? palette.L_AMBER
                   : limit                ? seg::AMBER
                                          : palette.INK,
                   g.reading.centerx(), g.reading.centery(), Anchor::Center);
            if (d.on_tile_end) d.on_tile_end(r);
            return;
        }
        if (art) {
            if (steam_art) steam_art->panel(r, 1.6 * u);
            label(c, name, fit(c, {name}, 2.0f, r.w - 2.8 * u), r.centerx(), r.y + 2.0 * u, Anchor::Center);
            return;
        }
        if (d.on_tile_begin) d.on_tile_begin(r);
        std::string text = value.text + (value.unit.empty() ? "" : " " + value.unit);
        const float max_units = time ? 3.8f : 4.4f;
        float units = max_units;
        const int width = c.text_width(c.font(units), text);
        units *= std::min(1.0, (r.w - 4 * u) / std::max(1, width));
        c.text(text, units,
               color == theme::BAD    ? seg::RED
               : color == theme::WARN ? seg::AMBER
                                      : palette.INK,
               r.centerx(), time ? r.y + 3.8 * u : r.y + r.h * .58, Anchor::Center);
        if (time && !time->text.empty()) {
            const std::string caption = std::string(time_label) + " " + time->text;
            // R-006: "TIME TO AP 12m 17s" carries a value: the 2.2u floor (fit() may only shrink it if it cannot fit).
            label(c, caption, fit(c, {caption}, VALUE_FLOOR, r.w - 2 * u), r.centerx(), r.bottom() - 1.4 * u,
                  Anchor::Center, palette.DIM_INK, false, .03f);
        }
        if (d.on_tile_end) d.on_tile_end(r);
        return;
    }
    TileGeo g = tile_geo(c, r, pattern, time != nullptr);
    if (art) {
        label(c, name, 1.7f, r.x + .7 * u, r.y + .3 * u);
        instrument_window(c, g.mx, g.my, g.main);
        if (time) {
            instrument_window(c, g.tx, g.ty, g.time);
            // the unit (H:M:S or D:H:M) changes and is drawn live to the right of this caption
            double unit_w = spaced_width(c, "D:H:M", 1.3f, .08f) + .8 * u;
            label(c, time_label, 1.3f, g.tx + g.time.w - unit_w, r.y + .45 * u, Anchor::TopRight, palette.DIM_INK, true,
                  .08f);
        }
        return;
    }
    if (d.on_tile_begin) d.on_tile_begin(r);
    instrument_digits(c, g.mx, g.my, g.main, value.text, seg_color(color));
    if (!value.unit.empty()) label(c, value.unit, 2.0f, g.mx + g.main.w + .8 * u, g.my + g.main.h / 2, Anchor::MidLeft);
    if (time) {
        instrument_digits(c, g.tx, g.ty, g.time, time->text, seg::GREEN);
        label(c, time->unit, 1.3f, g.tx + g.time.w, r.y + .45 * u, Anchor::TopRight, palette.INK, true, .08f);
    }
    if (d.on_tile_end) d.on_tile_end(r);
}

// Header: name plate (left), universal time (middle), caution and warning lamps (right).
constexpr int LAMP_COLS = 5;
// In the VAB the link lamps, the stage TWR lamps and five pre-launch checks (phase 2): each check lamp lights amber
// for a warning and red for a failure; it stays dark while the check passes or is not known (an older plugin).
constexpr const char* VAB_LAMPS[2][LAMP_COLS] = {{"UPLINK", "NO DATA", "NO LINK", "NO CONTROL", "NO POWER"},
                                                 {"LAUNCH TWR", "UPPER TWR", "NO CHUTE", "STAGING", "LIMITS"}};
// The checklist item behind each check lamp, by its place in VAB_LAMPS.
struct CheckLamp {
    int row, col;
    const char* key;
};
constexpr CheckLamp CHECK_LAMPS[] = {
    {0, 3, "control"}, {0, 4, "power"}, {1, 2, "chute"}, {1, 3, "staging"}, {1, 4, "limits"}};
CheckLevel check_level(const std::vector<ChecklistItem>& items, const char* key) {
    for (const auto& item : items)
        if (item.key == key) return item.level;
    return CheckLevel::Unknown;
}
constexpr const char* LAMPS[2][LAMP_COLS] = {{"UPLINK", "NO DATA", "NO LINK", "SAS", "RCS"},
                                             {"PE ATMO", "PE SURF", "LOW PWR", "LOW FUEL", "ESCAPE"}};

struct HeaderGeo {
    Rect plate;
    float ut_x, ut_y;
    seg::Layout ut;
    Rect lamps[2][LAMP_COLS];
    float lamp_units;
};

HeaderGeo header_geo(Canvas& c, bool vab) {
    const double u = c.u, w = c.w;
    HeaderGeo g;
    // The main screen's portrait canvas (two displays): a narrower plate, so the clock and the lamps keep their size.
    const double plate_right = main_portrait(c) ? 32.0 * u : w * .44 - .7 * u;
    g.plate = Rect::f(2.5 * u, 1.4 * u, plate_right - 2.5 * u, 8.2 * u);
    g.ut = seg::layout("88 888 88:88:88", rnd(3.0 * u));
    g.ut_x = float(plate_right + 2.3 * u), g.ut_y = float(3.4 * u);
    const double lw = 7.6 * u, lh = 3.6 * u, gap = .6 * u;
    const double x0 = w - 2.5 * u - (LAMP_COLS * lw + (LAMP_COLS - 1) * gap);
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < LAMP_COLS; ++col)
            g.lamps[row][col] = Rect::f(x0 + col * (lw + gap), 1.5 * u + row * (lh + gap), lw, lh);
    std::vector<std::string> legends;
    for (const auto& row : vab ? VAB_LAMPS : LAMPS)  // each table fits on its own: flight is unchanged
        for (const char* l : row) legends.push_back(l);
    g.lamp_units = fit(c, legends, 1.5f, lw - 1.6 * u);
    return g;
}

// The unlit cells of each group of the UT window, for the YR / DAY / HR / MIN / SEC captions.
std::vector<std::pair<float, float>> groups(const seg::Layout& l) {
    std::vector<std::pair<float, float>> out;
    float start = -1, end = 0;
    for (const auto& cell : l.cells) {
        if (cell.kind == '8') {
            if (start < 0) start = cell.x;
            end = cell.x + cell.w;
        } else if (start >= 0) {
            out.push_back({start, end}), start = -1;
        }
    }
    if (start >= 0) out.push_back({start, end});
    return out;
}

// ------------------------------------------------------------------------------------------- cockpit panel
void panel_frame(Canvas& c, const Rect& r, const std::string& title) { frame(c, r, title); }
// The size a steampunk bulb lamp letters `legend` at: beside its bulb, inside `r` (lamp() below).
float brass_lamp_units(Canvas& c, const Rect& r, const std::string& legend, float units) {
    const double u = c.u;
    const Bulb bulb = brass_bulb(c, r, legend, units);
    return fit(c, {legend}, units, r.right() - bulb.text_x - .2 * u);
}

// S-009: a steampunk ribbon tab: a cream legend #F4E3BC on the dark brass (7.8:1), no bulb, so the legend gets the
// whole tab; the shown tab is a cream plate with a dark legend #1A1208. Art draws the unlit tab, live the shown one.
double steam_tab_room(Canvas& c, const Rect& r) { return r.w - 1.2 * c.u; }
void steam_tab(Canvas& c, const Rect& r, const std::string& legend, float units, bool art, bool shown) {
    Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    if (!art && !shown) return;
    if (shown) c.rounded_rect(r, float(.5 * c.u), Color{240, 226, 190});
    label(c, legend, units, r.centerx(), r.centery(), Anchor::Center, shown ? Color{26, 18, 8} : Color{244, 227, 188},
          false, .03f);
}

void panel_lamp(Canvas& c, const Rect& r, const std::string& legend, float units, bool art, const Color* lit) {
    lamp(c, r, legend, units, art, lit);
}

/// The cockpit panel in this skin's materials: white group lines (brass plates in steampunk), backlit lamp
/// tiles, segment windows and a metal bat toggle on a hex nut.
class InstrumentCockpitPainter : public CockpitPainter {
    static constexpr float SPLIT_SWITCH_BELOW = 1.6f;

public:
    Color ink() const override { return palette.INK; }
    Color dim_ink() const override { return palette.DIM_INK; }
    Color lit_ink() const override { return palette.LAMP_TEXT; }
    Color unlit_ink() const override { return brass ? palette.DIM_INK : palette.LAMP_LEGEND; }
    /// Steampunk lamps are bulbs beside a painted legend: a symbol on the panel stays in the panel's ink.
    Color face_ink(Lamp lit) const override {
        if (brass) return lit != Lamp::Off ? palette.INK : palette.DIM_INK;
        return CockpitPainter::face_ink(lit);
    }
    bool bulb_lamps() const override { return brass && !ribbon; }
    /// The tallest legend for a lamp of height h: half of it on a lamp face; a Steampunk legend beside its bulb
    /// (no face around it) up to 0.8 of it, so the stacked chute lamps (SP-01) keep a readable legend.
    float height_share() const { return brass && !ribbon ? .8f : .5f; }
    /// Steampunk: when the switch's legend beside a bulb would be lettered below 1.6u (the touch panel's narrow
    /// SYSTEMS cells: RADIATOR, CARGO BAY at 7 px, SP-02), the legend takes the cell's whole width on the lamp row and
    /// the bulb moves to the lever row's top-left corner, clear of the lever and its nut.
    void switch_lamp(Canvas& c, const Rect& face, const Rect& lamp_rect, const Rect& lever_rect,
                     const std::string& legend, Lamp lit, bool art) override {
        const double u = c.u;
        const std::string& sized = sizing_legend.empty() ? legend : sizing_legend;
        if (!brass || lamp_units(c, lamp_rect, sized) >= SPLIT_SWITCH_BELOW) {
            lamp(c, lamp_rect, legend, lit, art);
            return;
        }
        const Color color = lamp_color(lit);
        const Color* glow = lit == Lamp::Off ? nullptr : &color;
        if (!art && !glow) return;  // the art shows the unlit switch
        Canvas::Owned own(c, {Canvas::LayoutBox::Key, lamp_rect, {}, {}, legend});
        const double room = face.w - .8 * u;
        const float units = std::max(.8f, std::min(float(lamp_rect.h / u * .8), fit(c, {sized}, readable_units(1.6f), room)));
        label(c, legend, fit(c, {legend}, units, room), face.centerx(), lamp_rect.centery(), Anchor::Center,
              glow ? palette.INK : palette.DIM_INK, false, .03f);
        const double radius = std::min({lamp_rect.h * .3, face.w * .085, 1.6 * u});
        brass_bulb_at(c, face.x + .3 * u + radius * 1.18, lever_rect.y + .2 * u + radius * 1.18, radius, glow);
    }
    Color well() const override { return palette.WELL; }
    Color key_fill() const override { return palette.BEZEL; }
    Color key_ink() const override { return brass ? palette.INK : Color{232, 232, 222}; }
    Color lamp_color(Lamp l) const override {
        switch (l) {
            case Lamp::Green: return palette.L_GREEN;
            case Lamp::White: return palette.L_WHITE;
            case Lamp::Amber: return palette.L_AMBER;
            case Lamp::Red: return palette.L_RED;
            default: return palette.LAMP_OFF;
        }
    }
    void frame(Canvas& c, const Rect& r, const std::string& title) override {
        // S-015: Steampunk's pipe rails sit 0.6u outside the group, so the scenes' content (laid out ~0.8-1.2u inside
        // it) keeps a clear zone of about 1.2u from the rails instead of touching them.
        const int out = brass ? int(std::lround(.6 * c.u)) : 0;
        if (!out || !steam_art) {
            panel_frame(c, r, title);
            return;
        }
        steam_art->panel(r.inflate(2 * out, 2 * out), 2.0 * c.u);
        c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, title});
        steam_title(c, Rect(r.x, r.y - out / 2, r.w, r.h), title);  // the cartouche stays on the rail, inside the group
    }
    int measure(Canvas& c, const std::string& s, float units) override {
        return spaced_width(c, s, readable_units(units), .06f);
    }
    void text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a,
              double room) override {
        if (s.empty()) return;
        float size = room > 0 ? std::max(.8f, std::min(units, fit(c, {s}, units, room))) : units;
        std::string shown = s;
        if (room > 0) {  // the letter-spaced width as label() draws it must fit, on every rasteriser
            while (size > .8f && measure(c, shown, size) > room) size -= .05f;
            shown = shorten_to(*this, c, shown, size, room);
        }
        label(c, shown, readable_units(size), x, y, a, color, false, .06f);
    }
    struct Sizing {  // brass_bulb() sizes the bulb for sizing_legend while a group is lettered at one size
        const std::string* keep = bulb_sizing;
        explicit Sizing(const std::string& legend) { bulb_sizing = &legend; }
        ~Sizing() { bulb_sizing = keep; }
    };
    void lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override {
        const double u = c.u;
        const Sizing sizing(sizing_legend);
        // Legends as readable as the scenes' text (readable_units), never taller than the lamp or wider than its face.
        const float base = legend_base > 0 ? legend_base : readable_units(1.6f);
        float units = std::min(float(r.h / u * height_share()), fit(c, {legend.empty() ? " " : legend}, base, r.w - 1.8 * u));
        if (legend_units > 0) units = std::min(units, legend_units);
        const Color color = lamp_color(lit);
        if (brass && ribbon) {  // S-009: steampunk tabs, cream legends on the dark brass; the shown tab a cream plate
            steam_tab(c, r, legend, std::max(.8f, units), art, lit != Lamp::Off);
            return;
        }
        panel_lamp(c, r, legend, std::max(.8f, units), art, lit == Lamp::Off ? nullptr : &color);
    }
    float lamp_units(Canvas& c, const Rect& r, const std::string& legend) override {
        const Sizing sizing(sizing_legend);
        const float units = std::max(.8f, std::min(float(r.h / c.u * height_share()), fit(c, {legend.empty() ? " " : legend}, readable_units(1.6f), r.w - 1.8 * c.u)));
        if (!brass) return units;
        if (ribbon) return fit(c, {legend}, readable_units(1.6f), steam_tab_room(c, r));
        return brass_lamp_units(c, r, legend, units);
    }
    Color ribbon_fill() const override { return brass ? Color{90, 61, 23} : key_fill(); }  // S-009: #5A3D17
    void readout(Canvas& c, const Rect& r, const std::string& pattern, const std::string& text, bool art) override {
        seg::Layout l = seg::layout(pattern, rnd(r.h * .6));
        if (l.w > r.w) l = seg::layout(pattern, rnd(r.h * .6 * r.w / l.w));
        const float x = float(r.right() - l.w), y = float(r.centery() - l.h / 2);
        if (art) instrument_window(c, x, y, l);
        else if (!text.empty()) instrument_digits(c, x, y, l, text, seg::GREEN);
    }
    void lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art) override {
        const double u = c.u, cx = r.centerx(), cy = r.centery(), nut = std::min(r.w, r.h) * .26;
        if (art) {  // hex nut on a round plate
            c.circle(float(cx), float(cy), float(nut * 1.45), mix(palette.BEZEL, Color{0, 0, 0}, .2));
            c.circle(float(cx), float(cy), float(nut * 1.3), palette.BEZEL_HI);
            std::vector<Pt> hex;
            for (int i = 0; i < 6; ++i)
                hex.push_back({float(cx + nut * std::cos(i * PI / 3)), float(cy + nut * std::sin(i * PI / 3))});
            c.polygon(hex, brass ? Color{196, 150, 72} : Color{168, 171, 172});
            c.circle(float(cx), float(cy), float(nut * .55), brass ? Color{120, 84, 36} : Color{92, 95, 97});
            return;
        }
        if (!on) return;  // unknown: no lever drawn rather than a guessed position
        const double tip = cy + (*on ? -1 : 1) * r.h * .42;
        const Color metal = !fitted ? Color{118, 120, 120} : brass ? Color{236, 196, 112} : Color{238, 238, 230};
        c.line({float(cx), float(cy)}, {float(cx), float(tip)}, float(std::max(3.0, .8 * u)), Color{40, 42, 44});
        c.line({float(cx), float(cy)}, {float(cx), float(tip)}, float(std::max(2.0, .6 * u)), metal);
        c.circle(float(cx), float(tip), float(std::max(3.0, .75 * u)), metal);
    }
    void keycap(Canvas& c, const Rect& r, const std::string& key) override {
        if (c.main_of_two) return;  // D-007: no key hints on the main screen of two displays
        Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, key});
        c.rounded_rect(r, rnd(.35 * c.u), key_fill());
        text(c, key, float(r.h / c.u * .55), key_ink(), r.centerx(), r.centery(), Anchor::Center, r.w - .6 * c.u);
    }
    CockpitPainter& data_module(Canvas& c, const Rect& r, bool art) override;
};

/// Apollo's ORBIT DATA column: lettering on the charcoal module (#0D1010) the art pass lays inside its frame.
class CrtDataPainter : public InstrumentCockpitPainter {
public:
    Color ink() const override { return Color{235, 236, 224}; }      // #EBECE0, 16:1 on the module
    Color dim_ink() const override { return Color{150, 162, 148}; }  // section captions
    Color value_ink() const override { return Color{155, 242, 139}; }  // #9BF28B phosphor green
    Color plan_ink() const override { return Color{246, 190, 62}; }    // #F6BE3E amber
    bool in_data_module() const override { return true; }
};

/// S-019: Apollo's data columns (DOCKING, VESSEL DATA, CAMERAS facts, MAP CAMERA) sit on the same charcoal module as
/// ORBIT DATA (cached with the scene art), lettered by CrtDataPainter. Steampunk keeps its plate.
CockpitPainter& InstrumentCockpitPainter::data_module(Canvas& c, const Rect& r, bool art) {
    if (brass) return *this;
    if (art) c.rounded_rect(r, float(.6 * c.u), Color{13, 16, 16});
    static thread_local CrtDataPainter crt;
    return crt;
}

}  // namespace

// ============================================================================================ skin
ApolloSkin::ApolloSkin(Display& display, const Config& cfg, bool steampunk)
    : d_(display),
      steampunk_(steampunk),
      day_hours_(cfg.format.day_hours),
      server_text_(fmt::str("kRPC server: %s:%d", cfg.krpc.address.c_str(), cfg.krpc.rpc_port)),
      net_(cfg.krpc.address) {
    orbit_art_ = std::make_unique<OrbitArt>();
    if (!steampunk_) flight_deck_ = std::make_unique<FlightDeck>(display);
}

ApolloSkin::~ApolloSkin() {
    if (panel_) gpu::destroy(panel_);
}

namespace {
constexpr int STAGE_ROWS = 4;
// R-016: how many STAGING rows have a stage (frames and jewels are drawn only for these) and which one is the
// current stage (lit jewel, ACTIVE); -1 when none of them is.
std::pair<int, int> stage_rows(const Snapshot& s) {
    const auto& data = s.systems;
    if (!data) return {0, -1};
    const int n = static_cast<int>(std::min<size_t>(data->stages.size(), STAGE_ROWS));
    int active = -1;
    for (int i = 0; i < n && data->current_stage; ++i)
        if (data->stages[i].number == *data->current_stage) {
            active = i;
            break;
        }
    return {n, active};
}
}  // namespace

ApolloSkin::Key ApolloSkin::key_for(const Snapshot& s) const {
    Key k;
    k.w = d_.w(), k.h = d_.h();
    k.scenes = d_.canvas().scene_mask;
    if (touch_panel_shown(d_.canvas(), s)) {
        k.screen = TOUCH_PANEL, k.scene = touch_panel_key(s);
    } else if (d_.cockpit_scene(s)) {
        k.screen = COCKPIT;  // the panel art depends on the screen size only
    } else if (d_.mechjeb_scene(s)) {
        k.screen = MECHJEB, k.scene = d_.mechjeb_key(s);  // the page and the ascent path's rows
    } else if (d_.orbit_scene(s)) {
        k.screen = ORBIT;
    } else if (d_.contracts_scene(s)) {
        k.screen = CONTRACTS;
    } else if (d_.glance_scene(s)) {
        k.screen = GLANCE_SCENE;
    } else if (d_.docking_scene(s)) {
        k.screen = DOCKING_SCENE;
    } else if (d_.vessel_scene(s)) {
        k.screen = VESSEL_SCENE, k.scene = s.eva() ? "eva" : "";
    } else if (d_.map_scene(s)) {
        k.screen = MAP_SCENE;
    } else if (d_.cameras_scene(s)) {
        k.screen = CAMERAS_SCENE;
    } else if (d_.scansat_scene(s)) {
        k.screen = SCANSAT_SCENE;
    } else if (s.state == State::Flight) {
        k.screen = FLIGHT;
        // no staging, throttle, node or SAS art for a kerbal; S-022: its card on the left under a collapsed NEXT EVENTS
        if (s.eva()) k.scene = eva_card_left(s) ? "eva-left" : "eva";
        else std::tie(k.stage_rows, k.stage_active) = stage_rows(s);
        const auto resource_names = hmi_resource_names(s);
        k.resource_names = resource_names;
        for (int i = 0; i < static_cast<int>(resource_names.size()); ++i) {
            const Resource* r = find_resource(s, resource_names[i].c_str());
            if (r && (i < 4 || r->capacity.value_or(0) > 0)) k.resources.push_back(i * 4 + resource_state(*r));
        }
        if (!s.systems) k.resources.push_back(-1);
    } else if (s.state == State::NoVessel && s.scene == "vab" && s.ship) {
        // the art depends on the size, the [vab] config and the highlighted destination (engraved), never on the rest
        k.screen = VAB;
        const TargetChoice t = d_.vab_target(s.ship.get());
        if (t.destination) k.scene = t.destination->key + (t.from_app ? "@app" : "@config");
        k.scene += "@" + s.ship->editor_mode;
        if (Display::has_checklist(s)) k.scene += "@checks";  // the PRE-LAUNCH CHECKS frame and the lamps' legends
        // The engraved destination legends carry the reachability cue (R-005): rebuild when one changes.
        const MissionDeltaV mission = mission_delta_v(*s.ship, d_.config().vab.atmosphere_dv);
        for (const auto& d : d_.config().vab.destinations) {
            const ReachMark m = reach_mark(mission.total, d.delta_v, s.ship->delta_v_pending);
            k.scene += m.known ? (m.reach ? "@+" : "@" + m.shortfall) : "@?";
        }
    } else if (s.state == State::NoVessel && find_view(s.scene)) {
        k.screen = FACILITY, k.scene = s.scene + (tracking_shown(s) ? ":fleet" : "");
    } else {
        k.screen = s.state == State::NoVessel ? NO_VESSEL : WAITING;
        // with or without the game's planet (WaitingGlobe): the dial's art; the sentences decide the frame's layout
        if (!WaitingGlobe::shown(s)) k.scene = "text";
        else k.scene = "globe";
        if (s.state == State::Connecting && s.link_lost) k.scene += ":lost";  // AP-16: the engraved legend
    }
    return k;
}

void ApolloSkin::build(const Key& key, const Snapshot& s) {
    if (panel_) gpu::destroy(panel_), panel_ = nullptr;
    key_ = key;
    ++builds;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, key.w, key.h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return;
    brushed(surface);
    if (SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface)) {
        {
            Canvas art(renderer, key.w, key.h, false, steampunk_ ? steam_font(false) : flight_deck_font());
            art.same_screen_as(d_.canvas());
            std::unique_ptr<SteampunkArt> decoration;
            if (steampunk_ || key.screen != FLIGHT) decoration = std::make_unique<SteampunkArt>(art, !steampunk_);
            ArtScope artwork(decoration.get());
            if ((steampunk_ || key.screen != FLIGHT) && !bare_flight(art, s)) header(art, true, s, 0, key.screen);
            if (key.screen == TOUCH_PANEL)
                touch_panel(art, true, s, 0);
            else if (key.screen == FLIGHT)
                flight(art, true, s);
            else if (key.screen == COCKPIT)
                cockpit(art, true, s, 0);
            else if (key.screen == MECHJEB)
                mechjeb(art, true, s, 0);
            else if (key.screen == ORBIT)
                orbit_scene(art, true, s);
            else if (key.screen == CONTRACTS)
                contracts(art, true, s, 0);
            else if (key.screen == GLANCE_SCENE)
                glance(art, true, s, 0);
            else if (key.screen == DOCKING_SCENE)
                docking(art, true, s);
            else if (key.screen == VESSEL_SCENE)
                vessel_scene(art, true, s);
            else if (key.screen == MAP_SCENE)
                map_scene(art, true, s, 0);
            else if (key.screen == CAMERAS_SCENE)
                cameras_scene(art, true, s, 0);
            else if (key.screen == SCANSAT_SCENE)
                scansat_scene(art, true, s, 0);
            else if (key.screen == FACILITY)
                facility(art, true, s);
            else if (key.screen == VAB)
                vab(art, true, s);
            else
                waiting(art, true, s, 0, key.screen == NO_VESSEL);
            art.flush();
        }
        SDL_RenderPresent(renderer);
        SDL_DestroyRenderer(renderer);
        panel_ = gpu::from_surface(d_.canvas().renderer(), surface);
        if (panel_) SDL_SetTextureBlendMode(panel_, SDL_BLENDMODE_NONE);
    }
    SDL_FreeSurface(surface);
}

void ApolloSkin::cockpit(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_cockpit(c, art, s, CockpitView{d_.cockpit_input(), now}, painter);
}

void ApolloSkin::touch_panel(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_touch_panel(c, art, s, TouchPanelView{d_.facility_input(), now, d_.config().vab.twr}, painter);
}

void ApolloSkin::mechjeb(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_mechjeb(c, art, s, MechJebView{d_.mechjeb_input(), now}, painter);
}

void ApolloSkin::orbit_scene(Canvas& c, bool art, const Snapshot& s) {
    const double u = c.u;
    InstrumentCockpitPainter plate;
    CrtDataPainter crt;
    // Apollo: the data column's lettering is drawn live on a charcoal module laid by the art pass.
    CockpitPainter& painter = flight_deck_ && !art ? static_cast<CockpitPainter&>(crt) : plate;
    paint_orbit_scene(c, art, s, d_, painter, [&](const Rect& r) {
        const Rect inner = flight_deck_ ? Rect::f(r.x + 1.5 * u, r.y + 4.0 * u, r.w - 3 * u, r.h - 5.5 * u)
                                        : Rect::f(r.x + u, r.y + 4.0 * u, r.w - 2 * u, r.h - 5.0 * u);
        // Apollo's ORBIT is green phosphor CRT everywhere (the INSTRUMENTS panel and this scene); Steampunk paints
        // its planet materials.
        if (flight_deck_) flight_deck_->orbit_scene_view(c, inner, s);
        else orbit_view(c, inner, s);
    });
    if (art && flight_deck_) {
        const OrbitSceneLayout l = orbit_scene_layout(c);
        c.rounded_rect(Rect::f(l.data.x + .8 * u, l.data.y + 4.0 * u, l.data.w - 1.6 * u, l.side.y - 1.0 * u - (l.data.y + 4.0 * u)),
                       float(.6 * u), Color{13, 16, 16});
    }
}

void ApolloSkin::glance(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_glance_scene(c, art, s, painter, now);
}

void ApolloSkin::contracts(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_contracts_scene(c, art, s, painter, now, d_.contracts_page());
}

void ApolloSkin::docking(Canvas& c, bool art, const Snapshot& s) {
    InstrumentCockpitPainter painter;
    paint_docking_scene(c, art, s, painter);
}

void ApolloSkin::vessel_scene(Canvas& c, bool art, const Snapshot& s) {
    InstrumentCockpitPainter painter;
    paint_vessel_scene(c, art, s, painter, d_.vessel_mode(), [&](const Rect& r) {
        d_.vessel_contents(r, s, VesselStyle{palette.WELL, Color{120, 126, 122}, Color{34, 38, 36}, palette.L_GREEN,
                                             Color{20, 20, 20}, Color{176, 182, 176}});  // light lettering on the well
    }, d_.vessel_view_lamp(s));
}

void ApolloSkin::map_scene(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_map_scene(c, art, s, painter, &d_.map_control(), [&](const Rect& r) { return d_.map_view(r, s, now); });
}

void ApolloSkin::cameras_scene(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_cameras_scene(c, art, s, painter, art ? nullptr : d_.cameras(), now, [&](const Rect& r) { d_.camera_image(r); });
}

void ApolloSkin::scansat_scene(Canvas& c, bool art, const Snapshot& s, double now) {
    InstrumentCockpitPainter painter;
    paint_scansat_scene(c, art, s, painter, d_.scansat_view(s, now),
                        [&](int slot, const Rect& r, const ScansatMap& m) { d_.scansat_image(slot, r, m); });
}

void ApolloSkin::draw(const Snapshot& s, double now) {
    PaletteScope scope(steampunk_);
    Canvas& c = d_.canvas();
    std::unique_ptr<TypefaceScope> face;
    face = std::make_unique<TypefaceScope>(c, steampunk_ ? steam_font(false) : flight_deck_font());
    render_now_ = now;
    Key key = key_for(s);
    if ((!panel_ || !(key == key_)) && (now - failed_at_ >= 1.0 || now < failed_at_)) {
        build(key, s);  // the previous panel is gone either way: never the last screen's art under this one
        if (!panel_) {
            if (!failed_) log::warning("ksphmi.skin", std::string("panel art not uploaded (") + SDL_GetError() +
                                                                "): plain background, retrying every second");
            failed_at_ = now, failed_ = true;
        } else if (failed_) {
            log::info("ksphmi.skin", "panel art uploaded again");
            failed_at_ = -1e9, failed_ = false;
        }
    }
    if (panel_)
        c.image(panel_, 0, 0, float(c.w), float(c.h));
    else
        c.clear(palette.GREY_BOTTOM);
    if (flight_deck_) flight_deck_->on_lamp = on_lamp;
    if ((steampunk_ || key.screen != FLIGHT) && !bare_flight(c, s)) header(c, false, s, now, key.screen);
    if (key.screen == TOUCH_PANEL) {  // the touch screen outside flight: no popup over its keys
        touch_panel(c, false, s, now);
        c.flush();
        return;
    }
    if (key.screen == FLIGHT)
        flight(c, false, s);
    else if (key.screen == COCKPIT)
        cockpit(c, false, s, now);
    else if (key.screen == MECHJEB)
        mechjeb(c, false, s, now);
    else if (key.screen == ORBIT)
        orbit_scene(c, false, s);
    else if (key.screen == CONTRACTS)
        contracts(c, false, s, now);
    else if (key.screen == GLANCE_SCENE)
        glance(c, false, s, now);
    else if (key.screen == DOCKING_SCENE)
        docking(c, false, s);
    else if (key.screen == VESSEL_SCENE)
        vessel_scene(c, false, s);
    else if (key.screen == MAP_SCENE)
        map_scene(c, false, s, now);
    else if (key.screen == CAMERAS_SCENE)
        cameras_scene(c, false, s, now);
    else if (key.screen == SCANSAT_SCENE)
        scansat_scene(c, false, s, now);
    else if (key.screen == FACILITY)
        facility(c, false, s);
    else if (key.screen == VAB)
        vab(c, false, s);
    else
        waiting(c, false, s, now, key.screen == NO_VESSEL);
    InstrumentCockpitPainter painter;
    d_.contract_popup(c, painter, s, now);  // over any flight scene
    c.flush();
}

Rect ApolloSkin::badge_slot(Canvas& c, bool flight) const {
    const double u = c.u;
    if (steampunk_) {
        if (!main_portrait(c)) return {};
        // The lamp band (6.7u..11.7u): two lamps from 2u, two ending 2.4u from the right edge (header() status()).
        const double left = (2.0 + 16.6 + 15.5 + 1.5) * u, right = c.w - (35.0 + 1.5) * u;
        return Rect::f(left, 6.7 * u, right - left, 5.0 * u);
    }
    const HeaderGeo g = header_geo(c, false);
    const double left = (flight ? g.ut_x + g.ut.w : g.plate.right()) + 1.5 * u, right = g.lamps[0][0].x - 1.5 * u;
    return Rect::f(left, g.lamps[0][0].y, right - left, g.lamps[0][0].h);
}

Rect ApolloSkin::change_slot(Canvas& c) const {
    const double u = c.u;
    if (steampunk_) {
        if (main_portrait(c)) return badge_slot(c, false);
        // Landscape: the band between the header's plates and lamps (to 6.3u) and the DELTA-V group's plaque (11.4u).
        return Rect::f(2.5 * u, 6.7 * u, c.w - 5.0 * u, 4.0 * u);
    }
    const HeaderGeo g = header_geo(c, true);
    const double left = g.plate.right() + 1.5 * u, right = g.lamps[0][0].x - 1.5 * u;
    return Rect::f(left, g.lamps[0][0].y, right - left, g.lamps[1][0].bottom() - g.lamps[0][0].y);
}

void ApolloSkin::header(Canvas& c, bool art, const Snapshot& s, double now, int screen) {
    const double u = c.u;
    if (brass) {
        // The main screen's portrait canvas (two displays): name and clock plates across the first row, the four
        // status lamps in the band below, two at either end (no scene indicator there: the touch screen picks the scene).
        const bool tall = main_portrait(c);
        const Rect nameplate = Rect::f(1.2 * u, .8 * u, tall ? 54.8 * u : c.w * .35 - 1.2 * u, 5.5 * u);
        const Rect clockplate = tall ? Rect::f(57.2 * u, .8 * u, c.w - 58.4 * u, 5.5 * u) : Rect::f(c.w * .36, .8 * u, c.w * .23, 5.5 * u);
        const char* legends[] = {"UPLINK", "SAS", "RCS", "CAUTION"};
        auto status = [&](int i) {
            if (tall) return Rect::f((i < 2 ? 2.0 : c.w / u - 35.0) * u + (i % 2) * 16.6 * u, 6.7 * u, 15.5 * u, 5.0 * u);
            return Rect::f(c.w * .60 + i * c.w * .10, .9 * u, c.w * .10 - 1.2 * u, 5.2 * u);
        };
        if (art) {
            if (steam_art) {
                steam_art->panel(nameplate, 1.4 * u);
                steam_art->panel(clockplate, 1.4 * u);
            }
            // SP-07 (visual QA 2026-12-06): Steampunk's caption at 1.5u (9 px capitals at 1.25u on the main screen)
            label(c, "UNIVERSAL TIME", brass ? 1.5f : 1.25f, clockplate.centerx(), clockplate.y + (brass ? 1.4 : 1.25) * u,
                  Anchor::Center, palette.DIM_INK, false, .04f);
            for (int i = 0; i < 4; ++i)
                if (!((i == 1 || i == 2) && screen == FLIGHT && s.eva()))  // a kerbal on EVA has no SAS or RCS
                    lamp(c, status(i), i == 3 ? "" : legends[i], 1.8f, true, nullptr);
            // SP-03 (visual QA 2026-12-06): no Apollo aluminium groove under Steampunk's brass header: it crossed the
            // whole width as a stray grey rule, in the margins outside the brass frames too.
            if (!brass) groove(c, 0, c.w, (tall ? 12.1 : 7.0) * u);
            return;
        }
        std::string title = "KSP KONTROLLER", subtitle = "FLIGHT DATA DISPLAY";
        if ((screen == FLIGHT || screen == COCKPIT || screen == MECHJEB || screen == ORBIT || screen == CONTRACTS || screen == GLANCE_SCENE || screen == VESSEL_SCENE || screen == MAP_SCENE || screen == CAMERAS_SCENE || screen == DOCKING_SCENE || screen == SCANSAT_SCENE)) {
            title = upper(s.vessel.empty() ? "Unnamed vessel" : s.vessel);
            subtitle = upper(s.body) + " / " + upper(fmt::situation(s.situation));
        } else if (screen == VAB && s.ship) {
            title = upper(s.ship->name);
            subtitle = (s.scene == "sph" ? "SPH / " : "VAB / ") + editor_mode_label(s.ship->editor_mode);
        } else if (screen == FACILITY)
            subtitle = upper(find_view(s.scene)->subtitle);
        // S-015: title 3.0u and situation 2.2u on one baseline, centred in the plate (the situation sat on its rail).
        {
            const double room = nameplate.w - 3 * u;
            const float sub_units = fit(c, {subtitle}, 2.2f, room * .45);
            const double sub_w = spaced_width(c, subtitle, sub_units, .06f);
            const float title_units = fit(c, {title}, 3.0f, room - sub_w - 1.6 * u);
            int title_ascent = 0, sub_ascent = 0, title_h = 0;
            {
                TypefaceScope cinzel(c, steam_font(true));
                title_ascent = TTF_FontAscent(c.font(title_units).ttf()), title_h = c.font(title_units).height();
                sub_ascent = TTF_FontAscent(c.font(sub_units).ttf());
            }
            const double top = nameplate.centery() - title_h / 2.0;
            const Rect t = label(c, title, title_units, nameplate.x + 1.5 * u, top, Anchor::TopLeft, palette.INK, false,
                                 .06f);
            label(c, subtitle, sub_units, t.right() + 1.6 * u, top + title_ascent - sub_ascent, Anchor::TopLeft,
                  palette.DIM_INK, false, .06f);
        }
        // SP-19 / SIM-07 (visual QA 2026-12-06): outside flight the game's clock comes with the fleet report (the SPACE
        // PROGRAM panel's DATE); "--" only when neither is known.
        const bool flying = screen == FLIGHT || screen == COCKPIT || screen == MECHJEB || screen == ORBIT || screen == CONTRACTS || screen == GLANCE_SCENE || screen == VESSEL_SCENE || screen == MAP_SCENE || screen == CAMERAS_SCENE || screen == DOCKING_SCENE || screen == SCANSAT_SCENE;
        const std::string clock = flying ? fmt::clock(s.ut, day_hours_)
                                  : s.fleet && std::isfinite(s.fleet->ut) && s.fleet->ut > 0 ? fmt::clock(s.fleet->ut, day_hours_)
                                                                                             : "--";
        c.text(clock, 2.8f, palette.INK, clockplate.centerx(),
               clockplate.y + 3.6 * u, Anchor::Center);
        const bool is_stale = stale(s, now), flight = s.state == State::Flight;
        struct Alert {
            std::string legend;
            bool active;
            Color color = palette.L_AMBER;
        };
        std::vector<Alert> alerts;
        if (screen == VAB) {
            // SEARCHING amber, LINK LOST red (R-007).
            alerts = {{caution_legend(Caution::NoLink, s.link_lost), s.state == State::Connecting,
                       s.link_lost ? palette.L_RED : palette.L_AMBER},
                      {"NO DATA", is_stale}};
            const auto limits = d_.config().vab.twr;
            const auto launch =
                s.ship && s.ship->editor_mode == "construction" ? launch_twr_level(*s.ship, limits) : TwrLevel::None;
            const auto upper =
                s.ship && s.ship->editor_mode == "construction" ? upper_twr_level(*s.ship, limits) : TwrLevel::None;
            alerts.push_back({"LAUNCH TWR", launch == TwrLevel::Bad || launch == TwrLevel::Warn,
                              launch == TwrLevel::Bad ? palette.L_RED : palette.L_AMBER});
            alerts.push_back({"UPPER TWR", upper == TwrLevel::Bad || upper == TwrLevel::Warn,
                              upper == TwrLevel::Bad ? palette.L_RED : palette.L_AMBER});
            const auto items = s.ship && s.ship->editor_mode == "construction" && Display::has_checklist(s)
                                   ? preflight_checklist(*s.ship, limits)
                                   : std::vector<ChecklistItem>{};
            for (const CheckLamp& l : CHECK_LAMPS) {  // the checks after the TWR lamps, as on the Apollo panel
                const CheckLevel level = check_level(items, l.key);
                alerts.push_back({VAB_LAMPS[l.row][l.col], level == CheckLevel::Warn || level == CheckLevel::Bad,
                                  level == CheckLevel::Bad ? palette.L_RED : palette.L_AMBER});
            }
            // A failed check names the jewel before a warning (the link lamps stay first: they are red or amber too).
            std::stable_partition(alerts.begin() + 2, alerts.end(),
                                  [&](const Alert& a) { return a.active && a.color == palette.L_RED; });
        } else {
            // The shared order (cautions.hpp): PE SURF red, the rest amber; periapsis cautions off on the ground.
            const CautionFlags flags =
                caution_flags(s, now, flight ? resource_fraction(s, "LiquidFuel") : std::nullopt);
            for (Caution k : CAUTION_ORDER)
                alerts.push_back({caution_legend(k, flags.link_lost), flags.active(k),
                                  caution_red(k, flags.link_lost) ? palette.L_RED : palette.L_AMBER});
        }
        // UPLINK, SAS and RCS light green (R-003, owner 2026-12-05): amber and red belong to the caution jewel.
        const bool on[] = {s.state != State::Connecting && !is_stale, flight && s.nav && s.nav->sas,
                           flight && s.nav && s.nav->rcs};
        for (int i = 0; i < 3; ++i) {
            if (i > 0 && screen == FLIGHT && s.eva()) continue;
            if (on[i]) lamp(c, status(i), legends[i], 1.8f, false, &palette.L_GREEN);
            if (on_lamp) on_lamp(legends[i], on[i] ? &palette.L_GREEN : nullptr);
        }
        bool displayed = false;
        int others = -1;  // the active alerts the jewel's legend does not name: "NO DATA +3"
        for (const auto& alert : alerts) others += alert.active;
        for (const auto& alert : alerts) {
            if (on_lamp) on_lamp(alert.legend, alert.active ? &alert.color : nullptr);
            if (alert.active && !displayed) {
                lamp(c, status(3), caution_text(alert.legend, others), 1.8f, false, &alert.color);
                displayed = true;
            }
        }
        if (!displayed) lamp(c, status(3), legends[3], 1.8f, true, nullptr);
        return;
    }
    const HeaderGeo g = header_geo(c, screen == VAB);
    const Rect& p = g.plate;
    if (art) {
        c.rounded_rect(p.inflate(.4 * u, .4 * u), rnd(.7 * u), Color{84, 86, 87});
        c.rounded_rect(p, rnd(.5 * u), palette.PLATE);
        c.fill_rect(float(p.x + .6 * u), float(p.y + .12 * u), float(p.w - 1.2 * u), std::max(1.0f, rnd(.1 * u)),
                    Color{60, 62, 64});
        const double sr = .38 * u;
        screw(c, p.x + .9 * u, p.y + .9 * u, sr, .4), screw(c, p.right() - .9 * u, p.y + .9 * u, sr, 1.9);
        screw(c, p.x + .9 * u, p.bottom() - .9 * u, sr, 2.7),
            screw(c, p.right() - .9 * u, p.bottom() - .9 * u, sr, 1.1);
        if (steam_art) steam_art->panel(p, 1.7 * u);
        if ((screen == FLIGHT || screen == COCKPIT || screen == MECHJEB || screen == ORBIT || screen == CONTRACTS || screen == GLANCE_SCENE || screen == VESSEL_SCENE || screen == MAP_SCENE || screen == CAMERAS_SCENE || screen == DOCKING_SCENE || screen == SCANSAT_SCENE)) {
            label(c, "UNIVERSAL TIME", 1.5f, g.ut_x, 1.1 * u);
            instrument_window(c, g.ut_x, g.ut_y, g.ut);
            static const char* names[] = {"YR", "DAY", "HR", "MIN", "SEC"};
            auto gs = groups(g.ut);
            for (size_t i = 0; i < gs.size() && i < 5; ++i)
                label(c, names[i], 1.2f, g.ut_x + g.ut.pad_x + (gs[i].first + gs[i].second) / 2,
                      g.ut_y + g.ut.h + .25 * u, Anchor::MidTop, palette.DIM_INK, true, .06f);
        }
        for (int row = 0; row < 2; ++row)
            for (int col = 0; col < LAMP_COLS; ++col)
                lamp(c, g.lamps[row][col], (screen == VAB ? VAB_LAMPS : LAMPS)[row][col], g.lamp_units, true, nullptr);
        groove(c, 0, c.w, 10.9 * u);
        return;
    }
    // name plate: engraved white on black, uppercase
    const double room = p.w - 3.6 * u;
    std::string title, line2;
    if ((screen == FLIGHT || screen == COCKPIT || screen == MECHJEB || screen == ORBIT || screen == CONTRACTS || screen == GLANCE_SCENE || screen == VESSEL_SCENE || screen == MAP_SCENE || screen == CAMERAS_SCENE || screen == DOCKING_SCENE || screen == SCANSAT_SCENE)) {
        title = upper(s.vessel.empty() ? "Unnamed vessel" : s.vessel);
        line2 = upper(s.body) + "   \xC2\xB7   " + upper(fmt::situation(s.situation));
    } else if (screen == VAB && s.ship) {
        title = upper(s.ship->name.empty() ? "Untitled ship" : s.ship->name);
        line2 = std::string(s.scene == "sph" ? "SPH" : "VAB") + "   \xC2\xB7   " + editor_mode_label(s.ship->editor_mode);
    } else if (screen == FACILITY) {
        title = "KSP KONTROLLER", line2 = upper(find_view(s.scene)->subtitle);
    } else {
        title = "KSP KONTROLLER", line2 = "FLIGHT DATA DISPLAY";
    }
    float tu = fit(c, {title}, 3.6f, room), lu = fit(c, {line2}, 2.1f, room);
    label(c, title, std::max(tu, 2.0f), p.x + 1.8 * u, p.y + 1.1 * u, Anchor::TopLeft, palette.INK, false);
    label(c, line2, std::max(lu, 1.4f), p.x + 1.8 * u, p.y + 5.3 * u, Anchor::TopLeft, palette.DIM_INK, false);
    if ((screen == FLIGHT || screen == COCKPIT || screen == MECHJEB || screen == ORBIT || screen == CONTRACTS || screen == GLANCE_SCENE || screen == VESSEL_SCENE || screen == MAP_SCENE || screen == CAMERAS_SCENE || screen == DOCKING_SCENE || screen == SCANSAT_SCENE)) {
        std::string clock = fmt::clock(s.ut, day_hours_);
        clock.erase(std::remove_if(clock.begin(), clock.end(), [](char ch) { return ch == 'Y' || ch == 'D'; }),
                    clock.end());
        instrument_digits(c, g.ut_x, g.ut_y, g.ut, clock, seg::GREEN);
    }
    // lamps
    const bool is_stale = stale(s, now), flight_now = s.state == State::Flight;
    const auto& legends = screen == VAB ? VAB_LAMPS : LAMPS;
    auto show = [&](int row, int col, bool on, Color color) {
        if (on_lamp) on_lamp(legends[row][col], on ? &color : nullptr);
        if (on) lamp(c, g.lamps[row][col], legends[row][col], g.lamp_units, false, &color);
    };
    show(0, 0, s.state != State::Connecting && !is_stale, palette.L_GREEN);
    show(0, 1, is_stale, palette.L_AMBER);
    show(0, 2, s.state == State::Connecting, s.link_lost ? palette.L_RED : palette.L_AMBER);  // red = LINK LOST (R-007)
    if (screen == VAB) {  // no flight annunciators in the editor
        const TwrLimits& limits = d_.config().vab.twr;
        auto twr_lamp = [&](int col, TwrLevel level) {
            show(1, col, level == TwrLevel::Warn || level == TwrLevel::Bad,
                 level == TwrLevel::Bad ? palette.L_RED : palette.L_AMBER);
        };
        twr_lamp(0,
                 s.ship && s.ship->editor_mode == "construction" ? launch_twr_level(*s.ship, limits) : TwrLevel::None);
        twr_lamp(1,
                 s.ship && s.ship->editor_mode == "construction" ? upper_twr_level(*s.ship, limits) : TwrLevel::None);
        const auto items = s.ship && s.ship->editor_mode == "construction" && Display::has_checklist(s)
                               ? preflight_checklist(*s.ship, limits)
                               : std::vector<ChecklistItem>{};
        for (const CheckLamp& l : CHECK_LAMPS) {
            const CheckLevel level = check_level(items, l.key);
            show(l.row, l.col, level == CheckLevel::Warn || level == CheckLevel::Bad,
                 level == CheckLevel::Bad ? palette.L_RED : palette.L_AMBER);
        }
        return;
    }
    show(0, 3, flight_now && s.nav && s.nav->sas, palette.L_WHITE);
    show(0, 4, flight_now && s.nav && s.nav->rcs, palette.L_WHITE);
    const bool orbit = flight_now && !s.on_ground();
    show(1, 0, orbit && s.periapsis >= 0 && s.periapsis < s.atmosphere_depth, palette.L_AMBER);
    show(1, 1, orbit && s.periapsis < 0, palette.L_RED);
    auto low = [&](int col, const char* name) {
        const Resource* r = flight_now ? find_resource(s, name) : nullptr;
        std::optional<double> f;
        if (r) f = r->fraction();
        if (f && *f <= gauges::WARN_BELOW)
            show(1, col, true, *f <= gauges::BAD_BELOW ? palette.L_RED : palette.L_AMBER);
    };
    low(2, "ElectricCharge");
    low(3, "LiquidFuel");
    show(1, 4, flight_now && s.eccentricity >= 1, palette.L_WHITE);
}

void ApolloSkin::flight(Canvas& c, bool art, const Snapshot& s) {
    if (flight_deck_) {
        flight_deck_->draw(c, art, s, art ? 0 : render_now_);
        return;
    }
    const double u = c.u;
    if (art)  // steampunk: the scene indicator in the band above ORBIT / VESSEL (cached with the panel)
        paint_scene_indicator(c, scene_indicator(c, "steampunk"),
                              {palette.WELL, palette.BEZEL, palette.INK, palette.INK}, scene_indicator_label(c));
    const double top = 8 * u, bottom = c.h - 2.5 * u;
    const double left_w = c.w * 0.44;
    const double x0 = 2.5 * u;
    const double metric_gap = .8 * u;
    const double col_w = (left_w - x0 - metric_gap) / 2;
    const double big_h = 7 * u, row_h = 7 * u;
    const std::string DIST = "8888888";
    if (art && !brass)
        frame(c, Rect::f(x0 - .8 * u, top - .9 * u, left_w - x0 + 1.3 * u, 5 * row_h + 4 * metric_gap + 1.6 * u),
              "ORBITAL PARAMETERS");

    if (brass) {
        // The approved concept's compact two-row instrument bank leaves room for horizontal resources and history.
        // The main screen's portrait canvas (two displays): the panels of instruments_portrait(), the same contents.
        const bool tall = main_portrait(c);
        const InstrumentsPortrait P = instruments_portrait(c, false);
        const double gap = .8 * u, bank_x = tall ? P.telemetry.x : x0, bank_y = tall ? P.telemetry.y : top;
        const double width = ((tall ? P.telemetry.right() : left_w) - bank_x - 4 * gap) / 5;
        // SP-04 (visual QA 2026-12-06): on the portrait canvas the lower row's plaques sat on the frame's bottom pipe;
        // the rows give up 0.9u for a margin above it.
        const double height = tall ? (P.telemetry.h - gap - .9 * u) / 2 : 17.5 * u;
        const auto dials = steam_dials(s);
        if (art && steam_art)
            steam_art->panel(tall ? P.telemetry.inflate(1.0 * u, 1.2 * u) : Rect::f(2 * u, 7.4 * u, left_w - 1.7 * u, 37.6 * u),
                             2.2 * u);
        const std::pair<const char*, Reading> metrics[] = {
            {"ALTITUDE", split(fmt::distance(s.altitude))},
            {"ORBIT SPEED", split(fmt::speed(s.orbital_speed))},
            {"APOAPSIS", s.eccentricity >= 1 ? Reading{"ESCAPE", ""} : split(fmt::distance(s.apoapsis))},
            {"PERIAPSIS", split(fmt::distance(s.periapsis))},
            {"VERTICAL", split(fmt::speed(s.vertical_speed))},
            {"SURF SPEED", split(fmt::speed(s.surface_speed))},
            {"INCLINATION", split(fmt::degrees(s.inclination))},
            {"ECCENTRICITY", {fmt::str("%.4f", s.eccentricity), ""}},
            {"PERIOD", {s.eccentricity >= 1 ? "--" : hms(s.period, day_hours_).text, ""}},
            {"SEMI-MAJOR", split(fmt::distance(s.semi_major_axis))}};
        for (int i = 0; i < 10; ++i)
            tile(c, art, d_, Rect::f(bank_x + (i % 5) * (width + gap), bank_y + (i / 5) * (height + gap), width, height),
                 metrics[i].first, "8888888", metrics[i].second,
                 i != 3                                  ? theme::VALUE
                 : periapsis_level(s) == Level::Bad  ? theme::BAD  // R-001c: below the surface
                 : periapsis_level(s) == Level::Warn ? theme::WARN  // in the atmosphere
                                                     : theme::VALUE,
                 nullptr, nullptr, &dials[i]);
        // S-022: a kerbal on EVA with nothing coming up: RESOURCES fits its one bar, NEXT EVENTS collapses to its
        // title and one line, and the KERBAL card takes the freed space below it (ORBIT takes the card's place).
        const bool kerbal_left = eva_card_left(s);
        const Rect res = tall ? (kerbal_left ? Rect::f(P.resources.x, P.resources.y, P.resources.w, 10 * u) : P.resources)
                              : Rect::f(x0, 46 * u, left_w - x0, kerbal_left ? 10 * u : 18 * u);
        resources(c, art, res, s);
        if (!art) d_.left_panel(res);
        if (kerbal_left) {
            const Rect hist = tall ? Rect::f(res.x, res.bottom() + 1.6 * u, res.w, 8 * u) : Rect::f(x0, 57.6 * u, left_w - x0, 8 * u);
            const Rect card = tall ? span(Rect::f(res.x, hist.bottom() + 1.6 * u, res.w, u), P.staging)
                                   : Rect::f(x0, 67.2 * u, left_w - x0, bottom - 67.2 * u);
            events(c, art, hist, s);
            vessel(c, art, card, s);
            if (!art) d_.left_panel(hist), d_.left_panel(card);
        } else if (s.eva()) {  // a kerbal has no stages: NEXT EVENTS takes the staging panel's place
            const Rect hist = tall ? span(P.events, P.staging) : Rect::f(x0, 65.6 * u, left_w - x0, bottom - 65.6 * u);
            events(c, art, hist, s);
            if (!art) d_.left_panel(hist);
        } else {
            const Rect hist = tall ? P.events : Rect::f(x0, 65.6 * u, left_w - x0, 14.8 * u);
            const Rect stages = tall ? P.staging : Rect::f(x0, 82 * u, left_w - x0, bottom - 82 * u);
            events(c, art, hist, s);
            staging(c, art, stages, s);
            if (!art) d_.left_panel(hist), d_.left_panel(stages);
        }
    } else {
        const bool hyperbolic = s.eccentricity >= 1;
        Color pe_color = s.periapsis < 0 ? theme::BAD : s.periapsis < s.atmosphere_depth ? theme::WARN : theme::ACCENT;
        Reading ap = hyperbolic ? Reading{"ESCAPE", ""} : split(fmt::distance(s.apoapsis));
        Reading t_ap = hyperbolic ? Reading{"", "H:M:S"} : hms(s.time_to_apoapsis, day_hours_);
        Reading t_pe = hms(s.time_to_periapsis, day_hours_);
        tile(c, art, d_, Rect::f(x0, top, col_w, big_h), "APOAPSIS", "888888", ap, theme::GOOD, &t_ap, "TIME TO AP");
        tile(c, art, d_, Rect::f(x0 + col_w + metric_gap, top, col_w, big_h), "PERIAPSIS", "888888",
             split(fmt::distance(s.periapsis)), pe_color, &t_pe, "TIME TO PE");

        std::string inc = fmt::degrees(s.inclination);
        if (inc.size() > 2 && inc.compare(inc.size() - 2, 2, "\xC2\xB0") == 0) inc.resize(inc.size() - 2);
        struct Row {
            const char* la;
            std::string pa;
            Reading va;
            Color ca;
            const char* lb;
            std::string pb;
            Reading vb;
            Color cb;
        };
        const Row rows[] = {
            {"ALTITUDE", DIST, split(fmt::distance(s.altitude)), theme::VALUE, "VERTICAL SPEED", DIST,
             split(fmt::speed(s.vertical_speed)), s.vertical_speed >= 0 ? theme::GOOD : theme::WARN},
            {"ORBITAL SPEED", DIST, split(fmt::speed(s.orbital_speed)), theme::VALUE, "SURFACE SPEED", DIST,
             split(fmt::speed(s.surface_speed)), theme::VALUE},
            {"INCLINATION", DIST, Reading{inc, "DEG"}, theme::VALUE, "ECCENTRICITY", DIST,
             Reading{fmt::str("%.4f", s.eccentricity), ""}, theme::VALUE},
            {"PERIOD", "888:88:88", hyperbolic ? Reading{"--:--:--", "H:M:S"} : hms(s.period, day_hours_), theme::VALUE,
             "SEMI-MAJOR AXIS", DIST, split(fmt::distance(s.semi_major_axis)), theme::VALUE},
        };
        double y = top + big_h + metric_gap;
        for (const Row& row : rows) {
            tile(c, art, d_, Rect::f(x0, y, col_w, row_h), row.la, row.pa, row.va, row.ca);
            tile(c, art, d_, Rect::f(x0 + col_w + metric_gap, y, col_w, row_h), row.lb, row.pb, row.vb, row.cb);
            y += row_h + metric_gap;
        }
        if (s.eva()) {
            resources(c, art, Rect::f(x0, 54 * u, left_w - x0, bottom - 54 * u), s);
        } else {
            resources(c, art, Rect::f(x0, 54 * u, left_w - x0, 25 * u), s);
            staging(c, art, Rect::f(x0, 80.6 * u, left_w - x0, bottom - 80.6 * u), s);
        }
    }
    FlightLayout layout = flight_layout(c);
    const bool card_moved = brass && eva_card_left(s);  // S-022: ORBIT spans the ORBIT | KERBAL row
    if (card_moved && main_portrait(c)) layout.orbit = span(layout.orbit, layout.vessel);  // the whole right column
    else if (card_moved) layout.orbit.w = layout.vessel.right() - layout.orbit.x;
    const Rect& orbit = layout.orbit;
    Rect orbit_well = bezel(c, orbit, "ORBIT", art);
    if (!card_moved) vessel(c, art, layout.vessel, s);
    navball(c, art, layout.navball, s);
    // Steampunk (visual QA 2026-12-06 SP-08, T-02): the pipe rail holds only the name plate. INERTIAL sits at the
    // left of the well's top band (the plot starts 5u below the well's top; the body's name is at its right), and the
    // DESCENT chips take the rest of the band up to the right third: on the rail they straddled the pipe, and at
    // 1260x840 with wider glyphs (the Mac) the IMPACT countdown found no room right of the plate.
    const float inertial_units = brass ? 1.6f : 1.3f;
    const double inertial_w = spaced_width(c, "INERTIAL", inertial_units, .08f);
    if (art) {
        if (brass)
            label(c, "INERTIAL", inertial_units, orbit_well.x + 1.2 * u, orbit_well.y + 1.9 * u, Anchor::MidLeft,
                  palette.DIM_INK, true, .08f);
        else
            label(c, "INERTIAL", inertial_units, orbit.right() - 2.6 * u, orbit.y + 1.3 * u, Anchor::MidRight,
                  palette.DIM_INK, true, .08f);
        return;
    }
    // 2.6u here, starting right of the centred ORBIT plate and shrinking to the room left (it read "OI" under the
    // chips at 2520x1680 and vanished at 1024x768, 2026-12-05).
    // The chips end left of the art's INERTIAL tag (visual QA 2026-12-05: IMPACT ran over it in Steampunk).
    const double inertial = inertial_w + 3.6 * u;
    const double row_x = orbit_well.x + inertial_w + 3.0 * u;
    const Rect row = brass ? Rect::f(row_x, orbit_well.y + .3 * u, orbit_well.x + orbit_well.w * .68 - row_x, 3.2 * u)
                           : Rect::f(orbit.x, orbit.y + .3 * u, orbit.w - inertial, 2.0 * u);
    const DescentTitleScope title(d_, row, 2.6f, brass ? Rect() : bezel_title_extent(c, orbit, "ORBIT"));
    orbit_view(c, orbit_well, s);
}

void ApolloSkin::orbit_view(Canvas& c, const Rect& orbit_well, const Snapshot& s) {
    const double u = c.u;
    // The textured planet belongs to Steampunk; projection and live orbital state stay shared.
    struct RestoreOrbit {
        Display& d;
        bool titles, crt;
        std::function<Rect(const std::string&, float, Color, double, double, Anchor)> label;
        std::function<void(double, double, double)> body;
        Color well;
        ~RestoreOrbit() {
            d.orbit_well = well;
            d.panel_titles = titles;
            d.orbit_crt = crt;
            d.orbit_label = std::move(label);
            d.orbit_body = std::move(body);
        }
    } restore{d_, d_.panel_titles, d_.orbit_crt, d_.orbit_label, d_.orbit_body, d_.orbit_well};
    d_.orbit_well = palette.WELL;
    d_.orbit_body = [&](double x, double y, double radius) { orbit_art_->body(c, s.body, x, y, radius, false); };
    d_.panel_titles = false;
    d_.orbit_crt = false;
    d_.orbit_label = [&c, &s](const std::string& t, float units, Color color, double x, double y, Anchor a) {
        if (t == s.body) return Rect();
        if (brass && (color == theme::MUTED || color == theme::LABEL)) color = palette.DIM_INK;  // S-003: grey 2.5:1 -> 8.8:1
        // R-006: value labels (distances, T- times) arrive at VALUE_FLOOR and keep it, drawn plain like the tiles'
        // readouts ("132.3 km") so they take exactly the room Display::pin_value measured; captions stay engraved.
        if (units >= VALUE_FLOOR) return c.text(t, units, color, x, y, a);
        // Names upper case; figures and units keep their SI case (S-007).
        const bool figures = std::any_of(t.begin(), t.end(), [](char ch) { return std::isdigit(static_cast<unsigned char>(ch)); });
        return label(c, t.size() > 2 && !figures ? upper(t) : t, units * .8f, x, y, a, color, false, .08f);
    };
    d_.orbit(orbit_well, s);
    label(c, upper(s.body), 1.6f, orbit_well.right() - u, orbit_well.y + 1.5 * u, Anchor::MidRight, palette.INK, false);
}

void ApolloSkin::vessel(Canvas& c, bool art, const Rect& rect, const Snapshot& s) {
    const double u = c.u;
    const Rect well = bezel(c, rect, s.eva() ? "KERBAL" : "VESSEL", art);
    if (s.eva()) {  // the kerbal card: no vessel drawing, so no mode switch
        if (!art)
            d_.vessel_contents(well, s, VesselStyle{palette.WELL, Color{120, 126, 122}, Color{34, 38, 36}, palette.L_GREEN,
                                                    Color{20, 20, 20}, palette.DIM_INK});
        return;
    }
    // SP-07: the mode tabs read about 8 px on the main portrait canvas: taller tabs, legends from 1.6u there.
    const bool tall = main_portrait(c);
    const double bh = (tall ? 2.8 : 2.3) * u, by = well.y + 1.0 * u;
    const auto cells = Display::vessel_mode_cells(Rect::f(well.x + 1.0 * u, by, well.w - 2.0 * u, bh), .5 * u);
    const float units = fit(c, {"FUEL", "HEAT", "STATE"}, tall ? 1.6f : 1.2f, cells[0].w - 1.0 * u);
    for (int i = 0; i < VESSEL_MODES; ++i) {
        const bool on = static_cast<int>(d_.vessel_mode()) == i;
        lamp(c, cells[size_t(i)], vessel_mode_name(static_cast<VesselMode>(i)), units, art,
             art || !on ? nullptr : &palette.L_WHITE);
    }
    if (art) return;
    const double top = by + bh + .8 * u;
    d_.vessel_contents(Rect::f(well.x, top, well.w, well.bottom() - top), s,
                       VesselStyle{palette.WELL, Color{120, 126, 122}, Color{34, 38, 36}, palette.L_GREEN,
                                   Color{20, 20, 20}, palette.DIM_INK});
}

namespace {
// Metal disc lit from above (the NavBall's round bezel), drawn row by row into the cached panel.
void metal_disc(Canvas& c, double cx, double cy, double radius) {
    int rr = static_cast<int>(radius);
    for (int dy = -rr; dy <= rr; ++dy) {
        double t = (dy + radius) / (2 * radius);
        double v = t < .45 ? 150 - 70 * t / .45 : 80 + 70 * (t - .45) / .55;  // light top, dark middle, lighter bottom
        double half = std::sqrt(std::max(radius * radius - double(dy) * dy, 0.0));
        uint8_t l = uint8_t(std::clamp(std::lround(v), 0L, 255L));
        c.fill_rect(float(cx - half), float(cy + dy), float(2 * half), 1.0f,
                    (brass ? Color{uint8_t(std::min(255, int(l * 1.5))), l, uint8_t(l * .48)}
                           : Color{l, uint8_t(l + 2), uint8_t(l + 3)}));
    }
}

// A captioned readout: painted caption, then the window below it. Returns the window's top left.
struct Readout {
    float x, y;
    seg::Layout l;
};
Readout readout(Canvas& c, bool art, double x, double y, double room, const char* caption, const std::string& pattern,
                double max_h, bool right = false) {
    const double u = c.u;
    seg::Layout probe = seg::layout(pattern, 100);
    float dh = std::max(4.0f, std::floor(float(std::min(max_h, 100 * room / probe.w))));
    Readout r{0, float(y + 2.0 * u), seg::layout(pattern, dh)};
    r.x = float(right ? x + room - r.l.w : x);
    if (art) {
        label(c, caption, 1.35f, right ? x + room : x, y, right ? Anchor::TopRight : Anchor::TopLeft, palette.INK, true,
              .08f);
        instrument_window(c, r.x, r.y, r.l);
    }
    return r;
}
}  // namespace

void ApolloSkin::navball(Canvas& c, bool art, const Rect& rect, const Snapshot& s) {
    const double u = c.u;
    if (art && brass) frame(c, rect, "NAVBALL");
    const Navball::Globe g = Navball::globe_geometry(c, rect);
    const double ring = g.r + 4.0 * u;
    // readout columns either side of the bezel
    const double lx = rect.x + 1.6 * u, lw = g.cx - ring - 1.2 * u - lx;
    const double rx = g.cx + ring + 1.2 * u, rw = rect.right() - 1.6 * u - rx;
    // Five rows down to the BURN readout; they close up on a shorter panel so the last one (about 6.2u tall)
    // stays above the SAS MODE caption and lamps at the bottom.
    const double last = std::min(36.0 * u, rect.h - 5.9 * u - 1.8 * u - .6 * u - 6.2 * u);
    const double k = (last - 3.3 * u) / (32.7 * u);
    // S-011: NODE DV, BURN, TIME TO NODE and BURN START IN repeated NEXT EVENTS ("MANEUVER T-9:39 dv 114.4 m/s
    // burn 8s", R-017): they are gone, and the six readouts left spread over the column at VALUE size (3.4u
    // capitals in Crimson Pro: 4.0u digits).
    (void)k;
    const double span = last - 3.3 * u;
    const double rows[3] = {rect.y + 3.3 * u, rect.y + 3.3 * u + span * .48, rect.y + 3.3 * u + span * .92};
    const double digits = 4.0 * u;
    const Readout speed = readout(c, art, lx, rows[0] + 3.4 * u, lw, "SPEED  m/s", "8888888", digits);
    const Readout pitch = readout(c, art, lx, rows[1], lw, "PITCH  DEG", "88888", digits);
    // A kerbal on EVA has no throttle, no maneuver node and no SAS: those windows and lamps are left out.
    const bool eva = s.eva(), craft_art = art && !eva;
    const Readout thr = readout(c, craft_art, lx, rows[2], lw, "THROTTLE  %", "888", digits);
    const Readout hdg = readout(c, art, rx, rows[0], rw, "HEADING  DEG", "888", digits, true);
    const Readout roll = readout(c, art, rx, rows[1], rw, "ROLL  DEG", "88888", digits, true);
    const Readout gee = readout(c, art, rx, rows[2], rw, "G-FORCE", "888", digits, true);
    // speed reference lamps above the speed window
    static const char* const MODES[3][2] = {{"orbit", "ORBIT"}, {"surface", "SURF"}, {"target", "TGT"}};
    const double mw = (lw - 2 * .5 * u) / 3, mh = 2.3 * u;
    // SP-07 (visual QA 2026-12-06): on the main portrait canvas the jewels' legends and the two captions read about
    // 8 px; they start larger there (still fitted to their lamps).
    const bool tall_main = main_portrait(c);
    const float mode_units = fit(c, {"ORBIT", "SURF", "TGT"}, tall_main ? 1.6f : 1.2f, mw - 1.2 * u);
    // Steampunk's SPEED REF and SAS MODE jewels are clickable as COCKPIT's buttons (R-010): instrument_buttons()
    // places them (this code serves Steampunk only; Apollo draws FlightDeck).
    const auto buttons = instrument_buttons(c, "steampunk", false);
    auto mode_rect = [&](int i) { return instrument_face(buttons, ctl_at(Ctl::RefOrbit, i)); };
    (void)mh;
    // SAS mode lamps along the bottom
    const auto& sas = Navball::sas_modes();
    auto sas_rect = [&](int i) { return instrument_face(buttons, ctl_at(Ctl::Mode0, i)); };
    const double sw = sas_rect(0).w, sx = sas_rect(0).x, sy = sas_rect(0).y;
    std::vector<std::string> legends;
    for (const auto& m : sas) legends.push_back(m.second);
    const float sas_units = fit(c, legends, tall_main ? 1.7f : 1.35f, sw - 1.3 * u);
    if (art) {
        if (!brass) frame(c, rect, "NAVBALL  \xC2\xB7  FLIGHT DIRECTOR ATTITUDE INDICATOR");
        if (steam_art)
            steam_art->bezel(g.cx, g.cy, ring, g.r + .2 * u);
        else {
            c.circle(float(g.cx), float(g.cy), float(ring + .5 * u), Color{84, 86, 87});
            metal_disc(c, g.cx, g.cy, ring);
            c.ring(float(g.cx), float(g.cy), float(ring), std::max(1.0f, rnd(.12 * u)), Color{52, 54, 55});
            c.circle(float(g.cx), float(g.cy), float(g.r + 3.0 * u), Color{30, 31, 32});
            c.circle(float(g.cx), float(g.cy), float(g.r + 2.7 * u), palette.WELL);
            for (int k = 0; k < 4; ++k) {
                double a = PI / 4 + k * PI / 2;
                screw(c, g.cx + (ring - .9 * u) * std::cos(a), g.cy + (ring - .9 * u) * std::sin(a), .5 * u, a * 1.7);
            }
        }
        label(c, "SPEED REF", tall_main ? 1.5f : 1.15f, lx, rows[0] - (tall_main ? 1.9 : 1.6) * u, Anchor::TopLeft,
              palette.DIM_INK, true, .08f);
        for (int i = 0; i < 3; ++i) lamp(c, mode_rect(i), MODES[i][1], mode_units, true, nullptr);
        if (eva) return;
        label(c, "SAS MODE", tall_main ? 1.5f : 1.15f, sx, sy - (tall_main ? 2.2 : 1.8) * u, Anchor::TopLeft,
              palette.DIM_INK, true, .08f);
        for (int i = 0; i < 10; ++i) lamp(c, sas_rect(i), sas[i].second, sas_units, true, nullptr);
        return;
    }
    Navball& ball = d_.navball();
    ball.chrome = false;
    ball.draw(c, rect, s.nav);
    ball.chrome = true;
    if (!s.nav) {
        label(c, "ATTITUDE UNAVAILABLE", 2.0f, g.cx, g.cy, Anchor::Center, palette.INK, false);
        return;
    }
    const Navigation& n = *s.nav;
    for (int i = 0; i < 3; ++i)
        if (n.speed_mode == MODES[i][0]) lamp(c, mode_rect(i), MODES[i][1], mode_units, false, &palette.L_WHITE);
    for (int i = 0; i < 10; ++i)
        if (n.sas && n.sas_mode == sas[i].first)
            lamp(c, sas_rect(i), sas[i].second, sas_units, false, &palette.L_GREEN);
    instrument_digits(c, speed.x, speed.y, speed.l, n.speed ? fmt::str("%.1f", *n.speed) : "--", seg::GREEN);
    instrument_digits(c, pitch.x, pitch.y, pitch.l, fmt::str("%.1f", n.pitch), seg::GREEN);
    instrument_digits(c, roll.x, roll.y, roll.l, fmt::str("%.1f", n.roll), seg::GREEN);
    long long heading = ((std::llround(n.heading) % 360) + 360) % 360;
    instrument_digits(c, hdg.x, hdg.y, hdg.l, fmt::str("%03lld", heading), seg::GREEN);
    if (!eva)
        instrument_digits(c, thr.x, thr.y, thr.l, std::to_string(std::llround(std::clamp(n.throttle, 0.0, 1.0) * 100)),
                          seg::GREEN);
    Color g_color = n.g_force < 5 ? seg::GREEN : n.g_force < 10 ? seg::AMBER : seg::RED;
    instrument_digits(c, gee.x, gee.y, gee.l, fmt::str("%.1f", n.g_force), g_color);
}

// NEXT EVENTS (R-017, owner 2026-12-05, extending the 2026-12-01 KSP skins' decision): what happens next and when,
// from flight_events() like the KSP skins, in place of the altitude / speed history. Steampunk letters the event
// names in Cinzel (the plates' engraving) and the T- times in Crimson Pro figures, 3.1u; rails are cached art.
void ApolloSkin::events(Canvas& c, bool art, const Rect& rect, const Snapshot& s) {
    const double u = c.u, top = rect.y + 3.4 * u, row = 3.4 * u;
    const int rows = std::max(1, int((rect.bottom() - 1.0 * u - top) / row));
    if (art) {
        frame(c, rect, "NEXT EVENTS");
        for (int i = 1; i < rows; ++i) {
            const float y = float(top + i * row);
            c.line({float(rect.x + 1.5 * u), y}, {float(rect.right() - 1.5 * u), y}, 1, Color{53, 49, 39});
        }
        return;
    }
    const std::vector<FlightEvent> list = flight_events(s);
    if (list.empty()) {
        label(c, "NO UPCOMING EVENTS", 2.4f, rect.centerx(), top + (rows / 2 + .5) * row, Anchor::Center,
              palette.DIM_INK, false);
        return;
    }
    const double name_x = rect.x + 1.8 * u, name_w = rect.w * .34, time_x = rect.x + rect.w * .62,
                 detail_x = time_x + 1.6 * u;
    for (int i = 0; i < rows && i < int(list.size()); ++i) {
        const FlightEvent& ev = list[size_t(i)];
        const double y = top + (i + .5) * row;
        const Color ink = ev.warning ? (ev.label == "SURFACE" ? theme::BAD : theme::WARN)
                          : ev.planned ? theme::CYAN : palette.INK;
        const std::string name = ev.planned ? ev.label + " (PLAN)" : ev.label;
        label(c, name, fit(c, {name}, 2.4f, name_w), name_x, y, Anchor::MidLeft, ink, false);
        const std::string t = "T-" + fmt::mmss(ev.seconds);  // "T-9:39", one countdown style everywhere (S-008)
        float units = 3.1f;
        const double room = time_x - (name_x + name_w + u);
        units *= float(std::min(1.0, room / std::max(1, c.text_width(c.font(units), t))));
        c.text(t, units, palette.INK, time_x, y, Anchor::MidRight);
        // The detail only where it fits whole at 2.2u (the owner's floor for value text).
        if (!ev.detail.empty() && c.text_width(c.font(2.2f), ev.detail) <= rect.right() - 1.5 * u - detail_x)
            c.text(ev.detail, 2.2f, palette.DIM_INK, detail_x, y, Anchor::MidLeft);
    }
}

void ApolloSkin::resources(Canvas& c, bool art, const Rect& rect, const Snapshot& s) {
    const double u = c.u;
    if (art) frame(c, rect, "RESOURCES  \xC2\xB7  VESSEL TOTALS");
    if (!s.systems) {
        if (!art)
            label(c, "RESOURCE DATA UNAVAILABLE", 2.0f, rect.centerx(), rect.centery(), Anchor::Center,
                  palette.DIM_INK);
        return;
    }
    std::vector<std::pair<int, const Resource*>> visible;
    const auto resource_names = hmi_resource_names(s);
    const auto resource_labels = hmi_resource_labels(s, METER_LABELS);
    for (int i = 0; i < static_cast<int>(resource_names.size()); ++i) {
        const Resource* r = find_resource(s, resource_names[i].c_str());
        if (r && (i < 4 || r->capacity.value_or(0) > 0)) visible.emplace_back(i, r);
    }
    if (visible.empty()) return;
    const int n = static_cast<int>(visible.size());
    if (brass) {
        const double row_h = (rect.h - 5.0 * u) / n;
        for (int i = 0; i < n; ++i) {
            const Resource& r = *visible[i].second;
            const double y = rect.y + 3.8 * u + i * row_h;
            const Rect tube = Rect::f(rect.x + .28 * rect.w, y, rect.w * .45, std::min(3.0 * u, row_h * .82));
            const double cap = std::min(tube.w / 3.0, double(tube.h));
            const Rect gauge =
                Rect::f(tube.x + cap + .1 * u, tube.y + tube.h * .31, tube.w - 2 * cap - .2 * u, tube.h * .42);
            if (art) {
                label(c, resource_labels[visible[i].first], fit(c, {resource_labels[visible[i].first]}, 2.0f, rect.w * .24),
                      rect.x + 2 * u, gauge.centery(), Anchor::MidLeft);
                if (steam_art) steam_art->sight_tube(tube);
            } else {
                if (d_.on_gauge) d_.on_gauge(resource_labels[visible[i].first], gauge);
                const auto fraction = r.fraction();
                if (fraction) {
                    const Color amber = *fraction <= gauges::BAD_BELOW ? seg::RED : seg::AMBER;
                    // Layered opaque strips suggest backlit amber glass without per-frame alpha blending.
                    c.fill_rect(float(gauge.x), float(gauge.y), float(gauge.w * *fraction), float(gauge.h),
                                mix(amber, palette.WELL, .35));
                    c.fill_rect(float(gauge.x), float(gauge.y + gauge.h * .15), float(gauge.w * *fraction),
                                float(gauge.h * .25), amber);
                }
                const std::string value = fraction
                                              ? fmt::str("%.0f / %.0f  %.0f%%", *r.amount, *r.capacity, *fraction * 100)
                                          : r.capacity && *r.capacity == 0 ? "ABSENT"
                                                                           : "UNKNOWN";
                const float units =
                    2.25f * float(std::min(1.0, (rect.w * .25) / std::max(1, c.text_width(c.font(2.25f), value))));
                const Level level = resource_level(fraction);  // R-020: the readout takes the threshold colour
                c.text(value, units,
                       level == Level::Bad    ? palette.L_RED
                       : level == Level::Warn ? palette.L_AMBER
                                              : palette.INK,
                       rect.right() - 2 * u, gauge.centery(), Anchor::MidRight);
                // R-005: LOW / CRIT repeat the colour in words, over the sight tube's empty end (fill <= 25 %).
                if (const char* tag = resource_tag(fraction); *tag)
                    c.text(tag, std::min(VALUE_FLOOR, float(tube.h / u * .8)),
                           level == Level::Bad ? palette.L_RED : palette.L_AMBER, gauge.right() - .4 * u,
                           gauge.centery(), Anchor::MidRight);
            }
        }
        return;
    }
    const double cw = (rect.w - 2 * u) / n;
    std::vector<std::string> names;
    for (auto& v : visible) names.push_back(resource_labels[v.first]);
    const float lu = fit(c, names, 1.7f, cw - 1.2 * u);
    const seg::Layout pct = seg::layout("888", rnd(2.2 * u)), amount = seg::layout("888888", rnd(1.35 * u));
    for (int i = 0; i < n; ++i) {
        const Resource& r = *visible[i].second;
        const int state = resource_state(r);
        const double mx = rect.x + u + (i + .5) * cw;
        const double mw = std::min(3.4 * u, cw * .32), my0 = rect.y + 4.4 * u, my1 = rect.y + 16.6 * u;
        Rect meter = Rect::f(mx + .9 * u - mw / 2, my0, mw, my1 - my0);
        const double scale_h = meter.h - 1.0 * u, base = meter.bottom() - .5 * u;  // 0 % .. 100 % inside the window
        auto level_y = [&](double f) { return base - f * scale_h; };
        const float px = float(mx - pct.w / 2), py = float(rect.y + 17.3 * u);
        const float ax = float(mx - amount.w / 2), ay = float(py + pct.h + .35 * u);
        if (art) {
            label(c, resource_labels[visible[i].first], lu, mx, rect.y + 1.8 * u, Anchor::MidTop);
            c.rounded_rect(meter.inflate(.7 * u, .7 * u), rnd(.4 * u), Color{40, 42, 44});
            c.rounded_rect(meter.inflate(.3 * u, .3 * u), rnd(.3 * u), Color{22, 23, 24});
            c.rect(meter, palette.WELL);
            // red and amber zones along the left edge of the window
            float zx = float(meter.x + 1), zw = float(std::max(2.0, .35 * u));
            c.fill_rect(zx, float(level_y(gauges::BAD_BELOW)), zw, float(gauges::BAD_BELOW * scale_h),
                        Color{210, 40, 32});
            c.fill_rect(zx, float(level_y(gauges::WARN_BELOW)), zw,
                        float((gauges::WARN_BELOW - gauges::BAD_BELOW) * scale_h), Color{230, 150, 24});
            // scale on the panel, left of the window
            for (int k = 0; k <= 10; ++k) {
                double len = k % 5 == 0 ? .9 * u : .5 * u, yy = level_y(k / 10.0);
                float t = std::max(1.5f, rnd((k % 5 == 0 ? .18 : .11) * u));
                c.fill_rect(float(meter.x - .75 * u - len), float(yy - t / 2), float(len), t, palette.INK);
            }
            for (int k : {0, 50, 100})
                label(c, std::to_string(k), 1.15f, meter.x - 2.0 * u, level_y(k / 100.0), Anchor::MidRight, palette.INK,
                      true, .04f);
            instrument_window(c, px, py, pct);
            label(c, "%", 1.4f, px + pct.w + .4 * u, py + pct.h / 2, Anchor::MidLeft);
            instrument_window(c, ax, ay, amount);
            if (state == R_ABSENT) {  // barber pole: not installed
                c.set_clip(meter);
                float stripe = float(.9 * u);
                for (double sy = meter.y - meter.w; sy < meter.bottom() + meter.w; sy += 2 * stripe)
                    c.polygon({{float(meter.x), float(sy)},
                               {float(meter.right()), float(sy - meter.w)},
                               {float(meter.right()), float(sy - meter.w + stripe)},
                               {float(meter.x), float(sy + stripe)}},
                              Color{226, 226, 218}, false);
                c.set_clip(Rect(0, 0, c.w, c.h));
            }
            continue;
        }
        if (d_.on_gauge) d_.on_gauge(resource_labels[visible[i].first], meter);
        auto f = r.fraction();
        if (f) {
            Color col = *f <= gauges::BAD_BELOW ? seg::RED : *f <= gauges::WARN_BELOW ? seg::AMBER : seg::GREEN;
            double ly = level_y(*f);
            c.fill_rect(float(meter.x + .5 * u), float(ly), float(meter.w - .5 * u), float(base - ly),
                        mix(brass && col == seg::GREEN ? seg::AMBER : col, palette.WELL, .72));
            // pointer: a bar across the window and a wedge pointing at the scale
            float t = std::max(2.0f, rnd(.28 * u));
            c.fill_rect(float(meter.x + .5 * u), float(ly - t / 2), float(meter.w - .5 * u), t, palette.POINTER);
            float wx = float(meter.right() + .25 * u), ww = float(1.1 * u);
            c.polygon({{wx, float(ly)}, {wx + ww, float(ly - .6 * u)}, {wx + ww, float(ly + .6 * u)}}, palette.POINTER);
            instrument_digits(c, px, py, pct, std::to_string(std::lround(100 * *f)), col);
            instrument_digits(c, ax, ay, amount, amount_text(*r.amount), seg::GREEN);
        } else if (state == R_UNKNOWN) {
            instrument_digits(c, px, py, pct, "---", seg::AMBER);
            instrument_digits(c, ax, ay, amount, "------", seg::AMBER);
        }
    }
}

void ApolloSkin::staging(Canvas& c, bool art, const Rect& rect, const Snapshot& s) {
    const double u = c.u;
    // SP-06 (visual QA 2026-12-06): Steampunk's column headers go below its centred STAGING plate (DELTA-V ran into
    // it), at 1.5u (SP-07), and the rows follow them down.
    const double head_y = rect.y + (brass ? 2.5 : 1.6) * u;
    const float head_units = brass ? 1.5f : 1.3f;
    const double row0 = rect.y + (brass ? 4.7 : 3.9) * u, pitch = brass ? 2.8 * u : 3.15 * u;
    const float dh = rnd(1.9 * u);
    const seg::Layout stage = seg::layout("88", dh), parts = seg::layout("888", dh), dv = seg::layout("888888", dh);
    const double lamp_x = rect.x + 1.4 * u, lamp_w = 7.0 * u;
    const double sx = lamp_x + lamp_w + 2.0 * u, ppx = sx + stage.w + 4.0 * u, dx = ppx + parts.w + 4.0 * u;
    const seg::Layout current = seg::layout("88", rnd(4.6 * u));
    const float cx = float(rect.right() - 2.4 * u - current.w), cy = float(row0 + .4 * u);
    const auto& data = s.systems;
    if (art) {
        frame(c, rect, "STAGING");
        label(c, "STAGE", head_units, sx, head_y, Anchor::TopLeft, palette.DIM_INK, true, .08f);
        label(c, "PARTS", head_units, ppx, head_y, Anchor::TopLeft, palette.DIM_INK, true, .08f);
        label(c, "DELTA-V  m/s", head_units, dx, head_y, Anchor::TopLeft, palette.DIM_INK, true, .08f);
        label(c, "CURRENT", 1.5f, cx + current.w / 2, cy + current.h + .5 * u, Anchor::MidTop);
        instrument_window(c, cx, cy, current);
        // R-016: a row per stage only (none beyond the last one), ACTIVE on the current stage and PENDING on the
        // others; the cache key (Key::stage_rows, stage_active) follows both.
        const auto [rows, active_row] = stage_rows(s);
        for (int i = 0; i < rows; ++i) {
            double y = row0 + i * pitch;
            lamp(c, Rect::f(lamp_x, y + (stage.h - 2.7 * u) / 2, lamp_w, 2.7 * u), i == active_row ? "ACTIVE" : "PENDING",
                 brass ? 1.5f : 1.15f, true, nullptr);  // SP-07: Steampunk's legends at 1.5u
            instrument_window(c, float(sx), float(y), stage);
            instrument_window(c, float(ppx), float(y), parts);
            instrument_window(c, float(dx), float(y), dv);
        }
        return;
    }
    if (data && data->current_stage)
        instrument_digits(c, cx, cy, current, std::to_string(*data->current_stage), seg::GREEN);
    else
        instrument_digits(c, cx, cy, current, "--", seg::AMBER);
    if (!data || data->stages.empty()) {
        label(c, (!data || data->native_resources) ? "STAGE DATA UNAVAILABLE" : "NO PENDING STAGES", 1.6f,
              (dx + dv.w + cx) / 2, row0 + 1.5 * pitch, Anchor::Center, palette.DIM_INK);
        return;
    }
    for (size_t index = 0; index < data->stages.size() && index < STAGE_ROWS; ++index) {
        const Stage& st = data->stages[index];
        double y = row0 + index * pitch;
        bool active = data->current_stage && st.number == *data->current_stage;
        Color lit = palette.L_GREEN;
        if (active)
            lamp(c, Rect::f(lamp_x, y + (stage.h - 2.7 * u) / 2, lamp_w, 2.7 * u), "ACTIVE", brass ? 1.5f : 1.15f, false, &lit);
        instrument_digits(c, float(sx), float(y), stage, fmt::str("%02d", st.number), seg::GREEN);
        instrument_digits(c, float(ppx), float(y), parts, st.parts ? std::to_string(*st.parts) : "--", seg::GREEN);
        instrument_digits(c, float(dx), float(y), dv, st.delta_v ? fmt::str("%.0f", *st.delta_v) : "--", seg::GREEN);
    }
}

void ApolloSkin::editor(Canvas& c, bool art, const Snapshot& s) {
    const ShipReport& report = *s.ship;
    const EditorPage page = editor_page(report);
    const double u = c.u, gap = 1.6 * u, x = 2.5 * u, width = c.w - 5 * u;
    const double metric_w = (width - 3 * gap) / 4;
    for (size_t i = 0; i < page.metrics.size(); ++i)
        tile(c, art, d_, Rect::f(x + i * (metric_w + gap), 13 * u, metric_w, 7 * u), page.metrics[i].first.c_str(),
             "888888", {page.metrics[i].second, ""}, theme::VALUE);
    // The main screen's portrait canvas (two displays): the two tables stacked, each across the width.
    const bool tall = main_portrait(c);
    const double panel_w = tall ? width : (width - gap) / 2, panel_h = tall ? (c.h - 29.5 * u - gap) / 2 : 70 * u;
    auto table = [&](double px, const std::string& title, const std::vector<EditorRow>& rows, int index) {
        const Rect box = tall ? Rect::f(x, 23 * u + index * (panel_h + gap), panel_w, panel_h) : Rect::f(px, 23 * u, panel_w, 70 * u);
        if (art) {
            frame(c, box, title.c_str());
            return;
        }
        if (d_.on_vab_panel) d_.on_vab_panel(title, box);
        const double left = box.x + 1.3 * u, right = box.right() - 1.3 * u, room = right - left;
        const size_t per_page = size_t(std::clamp(int((box.h - 7.2 * u) / (6 * u)), 1, 10));
        const PageSlice slice = page_slice(rows.size(), per_page, s.received);
        for (size_t i = slice.begin; i < slice.end; ++i) {
            const auto& row = rows[i];
            const double y = box.y + 4.2 * u + (i - slice.begin) * 6 * u;  // below the 2.6u frame title (S-017)
            const double label_room = row.value.empty() ? room : room * .52;
            label(c, row.label, std::min(2.0f, fit(c, {row.label}, 2.0f, label_room)), left, y, Anchor::TopLeft,
                  row.warning ? palette.L_AMBER : palette.INK, false);
            if (!row.value.empty())
                label(c, row.value, std::min(2.0f, fit(c, {row.value}, 2.0f, room * .45)), right, y, Anchor::TopRight,
                      row.warning ? palette.L_AMBER : palette.INK, false);
            if (!row.detail.empty())
                label(c, row.detail, std::min(1.65f, fit(c, {row.detail}, 1.65f, room)), left, y + 2.6 * u,
                      Anchor::TopLeft, palette.DIM_INK, false);
        }
        label(c, fmt::str("PAGE %zu / %zu%s", slice.page + 1, slice.pages, slice.pages > 1 ? "  /  AUTO 8s" : ""), 1.5,
              left, box.bottom() - 3 * u, Anchor::TopLeft, palette.DIM_INK, false);
    };
    table(x, page.left_title, page.left, 0);
    table(x + panel_w + gap, page.right_title, page.right, 1);
    if (!art)
        label(c, "EDITOR SYNC  /  SAS NEXT  /  RCS PREVIOUS", 1.7, x, tall ? c.h - 4.0 * u : 96 * u, Anchor::TopLeft,
              palette.DIM_INK, false);
}

void ApolloSkin::vab(Canvas& c, bool art, const Snapshot& s) {
    if (s.ship && s.ship->editor_mode != "construction") {
        editor(c, art, s);
        return;
    }
    const double u = c.u;
    const ShipReport* r = s.ship.get();
    if (!art && !r) return;
    // The main screen's portrait canvas (two displays): the DELTA-V group across the width on top, DESTINATIONS and
    // VEHICLE across the width below it (the same contents; the stage rows closer together).
    const bool tall = main_portrait(c);
    const double metric_gap = .8 * u, row_h = 7 * u, title_room = brass ? 0 : 1.0 * u;
    const double dest_rows = std::max(1, (MAX_DESTINATIONS + 2) / 3), dest_h = 2.3 * u + title_room + dest_rows * 4.9 * u + 5.0 * u;
    const double right_h = dest_h + 2.2 * u + 4 * row_h + 3 * metric_gap + 1.8 * u + 3.4 * u;  // + the footer line
    const double top = 13 * u, bottom = tall ? c.h - 2.5 * u - right_h - 2.4 * u : c.h - 2.5 * u;
    // Phase 2: the pre-launch checks under the stage table (one row of chips in portrait, two in landscape).
    const bool has_checks = Display::has_checklist(s);
    const double checks_h = tall ? 12.5 * u : 17 * u, checks_gap = 2.4 * u;
    const double dv_bottom = has_checks ? bottom - checks_h - checks_gap : bottom;
    const double left_w = tall ? c.w - 2.5 * u : c.w * 0.44, x0 = 2.5 * u;
    const double col_w = (left_w - x0 - metric_gap) / 2;
    const double x1 = tall ? x0 : left_w + 2.4 * u, right_r = c.w - 2.5 * u, rw = right_r - x1;
    const double rtop = tall ? bottom + 2.4 * u : top;  // the right-hand groups' top
    const TargetChoice choice = d_.vab_target(r);
    const Destination* target = choice.destination;
    const auto& dests = d_.config().vab.destinations;
    const bool pending = r && r->delta_v_pending;
    // TOTAL is KSP's own figure (the app's situation); the mission delta-v judges target, margin and destinations
    const double total = r ? r->total_delta_v() : 0;
    const MissionDeltaV mission = r ? mission_delta_v(*r, d_.config().vab.atmosphere_dv) : MissionDeltaV{};
    const double mtotal = mission.total;
    auto clamp_dv = [](double v) {
        return std::isfinite(v) ? fmt::str("%.0f", std::min(std::fabs(v), 99999.0)) : "-----";
    };

    // ---- DELTA-V group: totals, target and margin
    const Rect dv_frame = Rect::f(x0 - .8 * u, top - .9 * u, left_w - x0 + 1.3 * u, dv_bottom - top + .9 * u);
    if (art) {
        frame(c, dv_frame, "");
        if (brass) steam_title(c, Rect(dv_frame.x, dv_frame.y - rnd(u), dv_frame.w, dv_frame.h), "DELTA-V");
    } else if (d_.on_vab_panel)
        d_.on_vab_panel("delta-v", dv_frame);
    Color total_color = theme::VALUE;
    if (!pending && target) total_color = mtotal >= target->delta_v ? theme::GOOD : theme::BAD;
    const std::string target_name = target ? "TARGET " + destination_label(target->key) : "NO TARGET";
    tile(c, art, d_, Rect::f(x0, top, col_w, row_h), "TOTAL \xCE\x94V", "888888",
         {pending ? "-----" : clamp_dv(total), "m/s"}, pending ? theme::WARN : theme::VALUE);
    tile(c, art, d_, Rect::f(x0 + col_w + metric_gap, top, col_w, row_h), "MISSION \xCE\x94V", "888888",
         {pending ? "-----" : clamp_dv(mtotal), "m/s"}, pending ? theme::WARN : theme::VALUE);  // R-038: plain
    const double y2 = top + row_h + metric_gap;
    tile(c, art, d_, Rect::f(x0, y2, col_w, row_h), target_name.c_str(), "888888",
         {target ? clamp_dv(target->delta_v) : "-----", "m/s"}, target ? theme::VALUE : theme::WARN);
    std::string margin = "-----";
    if (!pending && target) margin = (mtotal < target->delta_v ? "-" : "") + clamp_dv(mtotal - target->delta_v);
    tile(c, art, d_, Rect::f(x0 + col_w + metric_gap, y2, col_w, row_h), "MARGIN", "888888", {margin, "m/s"},
         pending || !target ? theme::WARN : total_color);

    // ---- stage stack: one band per stage across the well, the target as a pointer; the calc lamp beside it
    const double sy = y2 + row_h + 2.6 * u;
    const Rect calc = Rect::f(left_w - 9.6 * u, sy - .2 * u, 9.6 * u, 3.6 * u);
    const Rect well = Rect::f(x0, sy, calc.x - 1.2 * u - x0, 3.2 * u);
    if (art) {
        label(c, "STAGE STACK", 1.3f, x0 + .3 * u, sy - 1.9 * u, Anchor::TopLeft, palette.DIM_INK, true, .08f);
        c.rounded_rect(well.inflate(.35 * u, .35 * u), rnd(.4 * u), Color{30, 31, 32});
        c.rect(well, palette.WELL);
        lamp(c, calc, "\xCE\x94V CALC", 1.3f, true, nullptr);
    } else {
        if (pending && !r->empty_craft()) {
            Color amber = palette.L_AMBER;
            lamp(c, calc, "\xCE\x94V CALC", 1.3f, false, &amber);
        }
        // the bands are each stage's share of the mission delta-v, so the target pointer compares like with like
        const double scale = std::max({mtotal, target ? target->delta_v : 0.0, 1.0}) * 1.08;
        if (!pending && mtotal > 0) {
            const Color bands[] = {seg::GREEN, seg::AMBER, Color{120, 200, 255}, palette.L_WHITE, Color{230, 140, 230}};
            double x = well.x;
            int index = 0;
            for (double share : mission.per_stage) {
                if (share <= 0) continue;
                const double w = well.w * share / scale;
                c.fill_rect(float(x), float(well.y + .4 * u), float(std::max(1.0, w - .25 * u)), float(well.h - .8 * u),
                            mix(bands[index++ % 5], palette.WELL, .25));
                x += w;
            }
        }
        if (target) {
            const float tx = float(well.x + well.w * target->delta_v / scale), t = std::max(2.0f, rnd(.25 * u));
            c.fill_rect(tx - t / 2, float(well.y - .5 * u), t, float(well.h + u), palette.POINTER);
        }
    }

    // ---- stage table: fixed rows of segment windows (static art), lit per stage
    const double ty = sy + well.h + 2.0 * u;
    const float dh = rnd(2.0 * u);
    const seg::Layout stage = seg::layout("88", dh), dv = seg::layout("88888", dh), twr = seg::layout("8888", dh),
                      burn = seg::layout("8888", dh);
    const double gap = 1.3 * u;
    const double cx_stage = x0 + .6 * u, cx_dv = cx_stage + stage.w + gap, cx_vac = cx_dv + dv.w + gap,
                 cx_twr = cx_vac + dv.w + gap, cx_burn = cx_twr + twr.w + gap, cx_ev = cx_burn + burn.w + gap;
    constexpr int ROWS = 4;  // metric windows plus two full-width lines of named staging components
    const double ev_room = left_w - .6 * u - cx_ev, row0 = ty + 2.2 * u;
    const double pitch = std::max(dv.h + .8 * u, (dv_bottom - 1.5 * u - row0) / (ROWS + 1));
    if (art) {
        const char* heads[] = {"STG", "\xCE\x94V m/s", "VAC m/s", "TWR", "BURN s", "FIRES"};
        const double xs[] = {cx_stage, cx_dv, cx_vac, cx_twr, cx_burn, cx_ev};
        for (int i = 0; i < 6; ++i) label(c, heads[i], 1.2f, xs[i], ty, Anchor::TopLeft, palette.DIM_INK, true, .06f);
        for (int i = 0; i < ROWS; ++i) {
            const float y = float(row0 + i * pitch);
            instrument_window(c, float(cx_stage), y, stage);
            instrument_window(c, float(cx_dv), y, dv);
            instrument_window(c, float(cx_vac), y, dv);
            instrument_window(c, float(cx_twr), y, twr);
            instrument_window(c, float(cx_burn), y, burn);
        }
    }
    if (!art) {
        if (pending) {  // a plate over the empty stage rows, so the state cannot be missed
            const bool empty = r->empty_craft();
            const std::string head = empty ? "EMPTY CRAFT" : "CALCULATING \xCE\x94V",
                              note =
                                  empty ? "ADD PARTS TO SEE THE DELTA-V REPORT" : "KSP IS COMPUTING THE STAGE DELTA-V";
            const Rect plate = Rect::f(x0, row0 + .5 * pitch, left_w - x0 - .6 * u, 3 * pitch);
            const float edge = std::max(2.0f, rnd(.2 * u));
            c.rounded_rect(plate, rnd(.6 * u), empty ? palette.DIM_INK : palette.L_AMBER);
            c.rounded_rect(plate.inflate(-edge, -edge), rnd(.5 * u), (brass ? Color{24, 25, 26} : palette.PLATE));
            label(c, head, std::min(3.2f, fit(c, {head}, 3.2f, plate.w - 2 * u)), plate.centerx(), plate.y + .9 * pitch,
                  Anchor::Center, empty ? palette.INK : palette.L_AMBER, false);
            label(c, note, std::min(1.7f, fit(c, {note}, 1.7f, plate.w - 2 * u)), plate.centerx(),
                  plate.y + 2.1 * pitch, Anchor::Center, empty ? palette.DIM_INK : palette.INK, false);
        } else if (r->stages.empty()) {
            label(c, "NO STAGES", 1.7f, (x0 + left_w) / 2, row0 + ROWS * pitch + .6 * u, Anchor::MidTop,
                  palette.DIM_INK, false);
        }
        const PageSlice stages = page_slice(r->stages.size(), ROWS, s.received);
        for (size_t i = stages.begin; !pending && i < stages.end; ++i) {
            const StageReport& st = r->stages[i];
            const float y = float(row0 + (i - stages.begin) * pitch);
            const TwrLevel level = twr_level(*r, static_cast<size_t>(i), d_.config().vab.twr);
            const Color twr_color = level == TwrLevel::Bad    ? seg::RED
                                    : level == TwrLevel::Warn ? seg::AMBER
                                                              : seg::GREEN;
            instrument_digits(c, float(cx_stage), y, stage, fmt::str("%02d", std::min(st.stage, 99)), seg::GREEN);
            instrument_digits(c, float(cx_dv), y, dv, clamp_dv(st.delta_v), seg::GREEN);
            instrument_digits(c, float(cx_vac), y, dv, clamp_dv(st.delta_v_vac), seg::GREEN);
            instrument_digits(c, float(cx_twr), y, twr,
                              std::isfinite(st.twr) ? fmt::str("%.2f", std::min(st.twr, 99.99)) : "----", twr_color);
            instrument_digits(c, float(cx_burn), y, burn,
                              std::isfinite(st.burn) ? fmt::str("%.0f", std::min(st.burn, 9999.0)) : "----",
                              seg::GREEN);
            const std::string ev = events_text(st);
            if (!ev.empty() && ev_room > u)
                label(c, ev, std::min(1.4f, fit(c, {ev}, 1.4f, ev_room)), cx_ev, y + dv.h / 2, Anchor::MidLeft,
                      palette.INK, true, .06f);
            const auto details = stage_detail_lines(st);
            const PageSlice parts = page_slice(details.size(), 2, s.received / stages.pages);
            const double room = left_w - x0 - .6 * u;
            for (size_t j = parts.begin; j < parts.end; ++j)
                label(c, details[j], std::min(1.35f, fit(c, {details[j]}, 1.35f, room)), x0,
                      y + (3.5 + 1.8 * (j - parts.begin)) * u, Anchor::TopLeft, palette.INK, false);
        }
        if (!pending)
            label(c, fmt::str("STAGES PAGE %zu / %zu  /  AUTO 8s", stages.page + 1, stages.pages), 1.5f, cx_stage,
                  row0 + ROWS * pitch + .6 * u, Anchor::TopLeft, palette.DIM_INK);
    }

    // ---- DESTINATIONS: lamps, green reachable, red not; the configured target outlined
    constexpr int COLS = 3;
    const int n = std::min(static_cast<int>(dests.size()), MAX_DESTINATIONS);
    const double lamp_gap = .9 * u, lamp_w = (rw - 2.4 * u - (COLS - 1) * lamp_gap) / COLS, lamp_h = 4.0 * u;
    // Apollo's frame title is 2.6u since S-017: the lamps start 1u lower to clear it (Steampunk's sits on the rail).
    const double dest_top = rtop + 1.4 * u + title_room;
    const double notes_y = dest_top + dest_rows * (lamp_h + lamp_gap) + .2 * u;  // two live lines under the lamps
    // SP-22 (visual QA 2026-12-06): Steampunk's pipe frame is thicker than Apollo's line: 1u more under the notes.
    const Rect dest_frame = Rect::f(x1 - .8 * u, rtop - .9 * u, rw + 1.3 * u,
                                    2.3 * u + title_room + dest_rows * (lamp_h + lamp_gap) + (brass ? 6.0 : 5.0) * u);
    // R-005: out of reach the legend ends with the shortfall ("DUNA ORBIT 5090  -20"), reached it ends with a
    // check mark; both in the art (the key carries them) and on the lit face, beside the approved green / red.
    std::vector<std::string> legends;
    std::vector<bool> checks;
    float legend_units = 1.4f;
    for (int i = 0; i < n; ++i) {
        const ReachMark m = reach_mark(mtotal, dests[i].delta_v, pending || !r);
        legends.push_back(destination_label(dests[i].key) + "  " + fmt::str("%.0f", dests[i].delta_v) +
                          (m.known && !m.reach ? "  " + m.shortfall : ""));
        checks.push_back(m.known && m.reach);
        const double room = lamp_w - 1.8 * u - (checks.back() ? lamp_check_room(c, 1.4f) : 0);
        legend_units = std::min(legend_units, fit(c, {legends.back()}, 1.4f, room));
    }
    auto lamp_rect = [&](int i) {
        return Rect::f(x1 + .4 * u + (i % COLS) * (lamp_w + lamp_gap), dest_top + (i / COLS) * (lamp_h + lamp_gap),
                       lamp_w, lamp_h);
    };
    // S-027 (Apollo): live legends over cached lamps, up to 2.6u: a check / cross glyph (R-005), the name at the left
    // and the requirement at the right; the target lamp shows its MARGIN, an unreachable one its shortfall. Lit text
    // #221A10 (11.2:1 on green, 4.7:1 on red). One size for every lamp: the largest at which all of them fit.
    struct DestText {
        std::string name, need;
        int mark = 0;  // 0 none (pending), 1 check, -1 cross
    };
    std::vector<DestText> dest_text;
    float dest_units = 2.6f;
    if (!brass) {
        for (int i = 0; i < n; ++i) {
            const ReachMark m = reach_mark(mtotal, dests[i].delta_v, pending || !r);
            DestText t{destination_label(dests[i].key), fmt::str("%.0f", dests[i].delta_v), m.known ? (m.reach ? 1 : -1) : 0};
            if (target && dests[i].key == target->key && m.known) t.need += "  MARGIN " + margin;
            else if (m.known && !m.reach) t.need += "  " + m.shortfall;
            dest_text.push_back(t);
        }
        const double face_h = lamp_h - 1.2 * u;
        dest_units = std::min(2.6f, float(face_h / u * .82));
        for (const DestText& t : dest_text) {
            const double room = lamp_w - 2.0 * u - 2.4 * u;  // the face's sides and the glyph
            while (dest_units > 1.0f && c.text_width(c.font(dest_units), t.name) + 1.2 * u +
                                            c.text_width(c.font(dest_units), t.need) > room)
                dest_units -= .05f;
        }
    }
    auto dest_legend = [&](int i, Color ink) {
        const Rect lr = lamp_rect(i), face = lr.inflate(-2 * u, -1.2 * u);
        const DestText& t = dest_text[size_t(i)];
        const double gh = std::min(face.h * .8, 1.6 * u), gx = face.x, cy = face.centery();
        if (t.mark > 0) c.check_mark(float(gx), float(cy), float(gh), ink);
        else if (t.mark < 0) {  // a cross: two thick strokes (convex quads)
            const float w = float(std::max(1.5, .28 * u)), h = float(gh / 2);
            c.line({float(gx), float(cy - h)}, {float(gx + 2 * h), float(cy + h)}, w, ink);
            c.line({float(gx), float(cy + h)}, {float(gx + 2 * h), float(cy - h)}, w, ink);
        }
        const double x = gx + 2.4 * u;
        c.text(t.name, dest_units, ink, x, cy, Anchor::MidLeft);
        c.text(t.need, dest_units, ink, face.right(), cy, Anchor::MidRight);
    };
    if (art) {
        frame(c, dest_frame, "DESTINATIONS");
        if (n == 0)
            label(c, "NO DESTINATIONS IN CONFIG.TOML", 1.5f, dest_frame.centerx(), dest_frame.centery(),
                  Anchor::Center);
        for (int i = 0; i < n; ++i) {
            const Rect lr = lamp_rect(i);
            if (target && dests[i].key == target->key) {
                if (brass) {
                    const Bulb bulb = brass_bulb(c, lr, legends[i], legend_units,
                                                 checks[i] ? lamp_check_room(c, legend_units) : 0);
                    c.ring(float(bulb.cx), float(lr.centery()), float(bulb.radius * 1.4),
                           std::max(1.0f, float(.15 * u)), palette.INK);
                } else
                    c.rounded_rect(lr.inflate(.75 * u, .75 * u), rnd(.6 * u), palette.INK);
            }
            if (brass) lamp(c, lr, legends[i], legend_units, true, nullptr, checks[i]);
            else lamp(c, lr, "", legend_units, true, nullptr, false);  // the legend is live (S-027)
        }
    } else {
        if (d_.on_vab_panel) d_.on_vab_panel("destinations", dest_frame);
        for (int i = 0; i < n && !pending; ++i) {
            Color lit = mtotal >= dests[i].delta_v ? palette.L_GREEN : palette.L_RED;
            if (brass) lamp(c, lamp_rect(i), legends[i], legend_units, false, &lit, checks[i]);
            else {
                lamp(c, lamp_rect(i), "", legend_units, false, &lit, false);
                dest_legend(i, Color{34, 26, 16});  // #221A10
            }
        }
        if (!brass && (pending || !r))
            for (int i = 0; i < n; ++i) dest_legend(i, palette.LAMP_LEGEND);
        const double room = rw - (brass ? 2.4 : .8) * u;  // SP-22: clear of the pipe frame's corner ornament
        const std::string basis = "MISSION \xCE\x94V " + (pending ? std::string("-----") : clamp_dv(mtotal)) +
                                  " m/s  \xC2\xB7  " + mission_basis(*r, mission);
        label(c, basis, std::min(1.4f, fit(c, {basis}, 1.4f, room)), x1 + .4 * u, notes_y, Anchor::TopLeft,
              mission.kerbin_asl ? palette.INK : palette.L_AMBER, false);
        const std::string why =
            target ? "TARGET " + destination_label(target->key) +
                         (choice.from_app ? "  \xC2\xB7  FROM KSP \xCE\x94V APP" : "  \xC2\xB7  FROM CONFIG")
                   : std::string("NO TARGET  \xC2\xB7  SET [VAB] TARGET IN CONFIG.TOML");
        label(c, why, std::min(1.4f, fit(c, {why}, 1.4f, room)), x1 + .4 * u, notes_y + 2.2 * u, Anchor::TopLeft,
              palette.DIM_INK, false);
    }

    // ---- PRE-LAUNCH CHECKS: KSP's own editor checks and the facility limits, one lamp chip each
    if (has_checks) {
        const Rect checks_frame =
            Rect::f(x0 - .8 * u, dv_bottom + checks_gap - .9 * u, left_w - x0 + 1.3 * u, checks_h + .9 * u);
        if (art) {
            frame(c, checks_frame, "");
            if (brass)
                steam_title(c, Rect(checks_frame.x, checks_frame.y - rnd(u), checks_frame.w, checks_frame.h),
                            "PRE-LAUNCH CHECKS");
            else
                label(c, "PRE-LAUNCH CHECKS", 1.3f, x0 + .3 * u, checks_frame.y + 1.0 * u, Anchor::TopLeft,
                      palette.DIM_INK, true, .08f);
        } else {
            if (d_.on_vab_panel) d_.on_vab_panel("checks", checks_frame);
            const auto items = preflight_checklist(*r, d_.config().vab.twr);
            const std::string summary = checklist_summary(items);
            const double room = checks_frame.w * (brass ? .3 : .5);
            label(c, summary, std::min(1.5f, fit(c, {summary}, 1.5f, room)), checks_frame.right() - 1.3 * u,
                  checks_frame.y + (brass ? 1.6 : 1.0) * u, Anchor::TopRight, d_.check_ink(checklist_worst(items)),
                  true, .06f);
            const double cy = checks_frame.y + (brass ? 3.4 : 3.2) * u;
            d_.checklist_strip(c, s, Rect::f(x0, cy, left_w - x0 - .4 * u, checks_frame.bottom() - .9 * u - cy), true);
        }
    }

    // ---- VEHICLE: segment readouts
    const double vy = dest_frame.bottom() + 2.2 * u;
    const double vcol = (rw - metric_gap) / 2;
    const Rect veh_frame = Rect::f(x1 - .8 * u, vy - .9 * u, rw + 1.3 * u, 4 * row_h + 3 * metric_gap + 1.8 * u);
    if (art) {
        frame(c, veh_frame, "");
        // Reserve the gap above the cards for the group plaque; their rails must not cover its lettering.
        if (brass) steam_title(c, Rect(veh_frame.x, veh_frame.y - rnd(u), veh_frame.w, veh_frame.h), "VEHICLE");
    } else if (d_.on_vab_panel)
        d_.on_vab_panel("vehicle", veh_frame);
    auto mass_text = [](const std::optional<double>& v) {
        if (!v) return std::string("-----");
        return fmt::str(*v >= 1000 ? "%.0f" : *v >= 100 ? "%.1f" : "%.2f", std::min(*v, 999999.0));
    };
    auto whole = [](const std::optional<double>& v) {
        return v ? fmt::str("%.0f", std::min(std::fabs(*v), 99999999.0)) : "-------";
    };
    auto count = [](const std::optional<int>& v, int width) {
        return v ? fmt::str("%*d", width, *v) : std::string(width, '-');
    };
    const Color funds_color =
        r && r->funds && r->cost ? (*r->funds >= *r->cost ? theme::GOOD : theme::BAD) : theme::VALUE;
    auto over = [&](const char* key) { return r && over_limit(*r, key); };  // phase 2: past the facility limit
    std::string size = "---- ----";
    if (r && r->height && r->width)
        size = fmt::str("%5.1f %5.1f", std::min(*r->height, 999.9), std::min(*r->width, 999.9));
    struct T {
        const char* name;
        const char* pattern;
        Reading value;
        Color color;
    };
    const T tiles[8] = {
        {"MASS", "888888", {r ? mass_text(r->mass) : "", "t"}, over("mass") ? theme::BAD : theme::VALUE},
        {"DRY MASS", "888888", {r ? mass_text(r->dry) : "", "t"}, theme::VALUE},
        {"COST", "88888888", {r ? whole(r->cost) : "", ""}, over("cost") ? theme::BAD : theme::VALUE},
        {"FUNDS", "88888888", {r ? whole(r->funds) : "", ""}, funds_color},
        {"PARTS", "8888", {r ? count(r->parts, 4) : "", ""}, over("parts") ? theme::BAD : theme::VALUE},
        {"CREW  SEATS", "88 88", {r ? count(r->crew, 2) + " " + count(r->seats, 2) : "", ""}, theme::VALUE},
        {"HEIGHT  WIDTH", "8888 8888", {size, "m"}, over("height") || over("width") ? theme::BAD : theme::VALUE},
        {"ENGINES", "888", {r ? count(r->engines, 3) : "", ""}, theme::VALUE},
    };
    // The facility limit beside MASS, COST, PARTS and HEIGHT (live: the limits arrive with the report).
    const char* limit_keys[8] = {"mass", nullptr, "cost", nullptr, "parts", nullptr, "height", nullptr};
    for (int i = 0; i < 8; ++i) {
        const Rect tr =
            Rect::f(x1 + (i % 2) * (vcol + metric_gap), vy + (i / 2) * (row_h + metric_gap), vcol, row_h);
        tile(c, art, d_, tr, tiles[i].name, tiles[i].pattern, tiles[i].value, tiles[i].color);
        if (art || !r || !limit_keys[i]) continue;
        std::string limit = limit_suffix(*r, limit_keys[i]);
        if (i == 6 && !limit.empty()) {  // HEIGHT  WIDTH: both limits
            const std::string w = limit_suffix(*r, "width");
            if (!w.empty()) limit += "  " + w;
        }
        if (limit.empty()) continue;
        const Color ink = tiles[i].color == theme::BAD ? palette.L_RED : palette.DIM_INK;
        if (brass)  // right of the centred value, clear of the frame's lower rail
            label(c, limit, std::min(1.4f, fit(c, {limit}, 1.4f, tr.w * .22)), tr.right() - 1.8 * u, tr.y + tr.h * .6,
                  Anchor::MidRight, ink, false);
        else
            label(c, limit, std::min(1.3f, fit(c, {limit}, 1.3f, tr.w * .45)), tr.right() - .7 * u, tr.y + .45 * u,
                  Anchor::TopRight, ink, true, .06f);
    }
    if (!art)
        label(c, fmt::str("SAS NEXT / RCS PREVIOUS  \xC2\xB7  REVISION %u", r->revision), 1.5f, x1,
              veh_frame.bottom() + 1.4 * u, Anchor::TopLeft, palette.DIM_INK);
}

void ApolloSkin::facility(Canvas& c, bool art, const Snapshot& s) {
    const double u = c.u;
    if (tracking_shown(s)) {
        InstrumentCockpitPainter painter;
        paint_tracking_station(c, art, s, painter, render_now_, 12.0 * u);
        return;
    }
    const View* view = find_view(s.scene);
    if (!view) return;
    // S-029: the SPACE PROGRAM strip (live values) under the title; below it the building's own data (live) on the
    // left and the checklist compacted to the right half (static, in the cached panel).
    // The main screen's portrait canvas (two displays): strip, data and checklist each across the width.
    const bool tall = main_portrait(c);
    const FacilityPortrait P = facility_portrait(c, 19.5 * u, 3 * u, (3.5 + 2 * 16.6 + 14.6 + 2.7) * u);
    const double half = (c.w - 7 * u) / 2;
    const Rect checklist = tall ? P.checklist : Rect::f(4 * u + half, 31.5 * u, half, 54 * u);
    {
        InstrumentCockpitPainter painter;
        paint_program_strip(c, art, s, painter, tall ? P.strip : Rect::f(3 * u, 19.5 * u, c.w - 6 * u, 10 * u));
        paint_facility_data(c, art, s, painter, tall ? P.data : Rect::f(3 * u, 31.5 * u, half, 54 * u));
    }
    if (!art) return;
    label(c, upper(view->title), 5.0f, 4 * u, 12.5 * u);
    frame(c, checklist, "PREPARATION CHECKLIST");
    for (int index = 0; index < 3; ++index) {
        const Card& card = view->cards[index];
        Rect plate = Rect::f(checklist.x + 2 * u, checklist.y + (3.5 + index * 16.6) * u, checklist.w - 4 * u, 14.6 * u);
        if (steam_art)
            steam_art->panel(plate, 1.8 * u);
        else {
            c.rounded_rect(plate.inflate(.4 * u, .4 * u), rnd(.7 * u), Color{84, 86, 87});
            c.rounded_rect(plate, rnd(.5 * u), palette.PLATE);
            const double sr = .38 * u;
            screw(c, plate.x + .9 * u, plate.y + .9 * u, sr, .4),
                screw(c, plate.right() - .9 * u, plate.y + .9 * u, sr, 1.9);
            screw(c, plate.x + .9 * u, plate.bottom() - .9 * u, sr, 2.7);
            screw(c, plate.right() - .9 * u, plate.bottom() - .9 * u, sr, 1.1);
        }
        Rect num = Rect::f(plate.x + 2.4 * u, plate.y + 3 * u, 8 * u, 10 * u);
        lamp(c, num, std::to_string(index + 1), 4.0f, true, nullptr);
        if (!brass)
            label(c, std::to_string(index + 1), 4.0f, num.centerx(), num.centery(), Anchor::Center,
                  Color{230, 234, 223}, false);
        double tx = num.right() + 3 * u, room = plate.right() - 2.4 * u - tx;
        label(c, upper(card.label), 1.8f, tx, plate.y + 2.2 * u, Anchor::TopLeft,
              brass ? palette.L_AMBER : Color{128, 72, 12}, false);
        label(c, card.heading, fit(c, {card.heading}, 3.6f, room), tx, plate.y + 5.3 * u, Anchor::TopLeft, palette.INK,
              false, .04f);
        c.text(card.hint,
               std::min(2.6f, static_cast<float>(
                                  2.6 * std::min(1.0, room / std::max(1, c.text_width(c.font(2.6f), card.hint))))),
               palette.DIM_INK, tx, plate.y + 10.6 * u);
    }
    label(c, "SCENE CONTEXT LIVE  \xC2\xB7  FLIGHT TELEMETRY RESUMES WHEN YOU LAUNCH", 1.7f, 4 * u,
          tall ? c.h - 4.0 * u : 87.5 * u);
}

void ApolloSkin::waiting(Canvas& c, bool art, const Snapshot& s, double now, bool no_vessel) {
    const double u = c.u;
    // The main screen's portrait canvas (two displays): the TELEMETRY LINK frame down to the build line, the dial
    // 1.75 times larger, the annunciator under it and the sentences wrapped to the width at their landscape sizes.
    const bool tall = main_portrait(c);
    const double k = tall ? 1.75 : 1.0;
    const double cx = c.w / 2.0, sy = (tall ? 56 : 34) * u, sr = 18 * k * u;
    const Rect link_frame = Rect::f(3 * u, 13 * u, c.w - 6 * u, tall ? c.h - 30 * u : 72 * u);
    Rect annunciator = tall ? Rect::f(cx - 30 * u, 102 * u, 60 * u, 8 * u) : Rect::f(cx - 24 * u, 57 * u, 48 * u, 7.5 * u);
    // AP-16 (visual QA 2026-12-06): a lost link says so in red, as the touch screen and the header lamp do.
    const bool lost = !no_vessel && s.state == State::Connecting && s.link_lost;
    const char* legend = no_vessel ? "NOT IN FLIGHT" : lost ? "LINK LOST" : "WAITING FOR KSP";
    // AP-18: the port the HMI really asks (the simulator's 50010 here, not the game's default 50000).
    int port = d_.config().krpc.rpc_port;
    if (const size_t colon = s.server.rfind(':'); colon != std::string::npos) {
        const int p = std::atoi(s.server.c_str() + colon + 1);
        if (p > 0 && p < 65536) port = p;
    }
    std::string hint = no_vessel ? "Launch or switch to a vessel to see its orbit"
                       : !s.source_label.empty()
                           ? fmt::str("Start kspsim, the simulator (kRPC port %d)", port)
                           : fmt::str("Start KSP and the kRPC server (port %d on the PC's LAN address)", port);
    const std::string shown = brass ? hint : upper(hint);  // S-025: steampunk sets a sentence in Crimson Pro, as written
    if (brass) {  // W-05 / SP-25 (visual QA 2026-12-06): the bulb and its legend as one group, centred on the screen
        for (int pass = 0; pass < 2; ++pass) {  // the bulb follows the lamp's width: settle it once more
            const Bulb bulb = brass_bulb(c, annunciator, legend, 3.0f);
            const double text = spaced_width(c, legend, 3.0f, .03f);
            const double width = bulb.text_x - annunciator.x + text + .2 * u + 2;
            annunciator.x = int(std::lround(cx - width / 2)), annunciator.w = int(std::ceil(width));
        }
    }
    // The dial holds a planet only from the game's own look of Kerbin in the look cache (user, 2026-12-05), never the
    // stock illustration: without it the dial goes and the annunciator and sentences fill the TELEMETRY LINK frame,
    // centred in it (the 1 Hz annunciator tells a frozen screen).
    const bool globe = WaitingGlobe::shown(s);
    std::vector<std::string> hint_lines, detail_lines;
    double text_y = 0;
    if (!globe) {
        const std::string detail =
            s.detail.empty() ? "" : shown_address(s.detail, {d_.config().krpc.address}).substr(0, 220);
        const auto spaced = [&](const std::string& t) { return double(spaced_width(c, t, 2.2f)); };
        const auto plain = [&](const std::string& t) { return double(c.text_width(c.font(2.4f), t)); };
        hint_lines = wrap_words(shown, link_frame.w - 10 * u, spaced);
        if (!detail.empty()) detail_lines = wrap_words(detail, link_frame.w - 10 * u, plain);
        const double block = annunciator.h + 5 * u + hint_lines.size() * 3.6 * u + 1.4 * u + 2 * 3.6 * u;  // room for a two-line detail (the art keeps its place)
        const double top = link_frame.y + 5 * u, bottom = link_frame.bottom() - 2 * u;
        annunciator.y = int(std::lround(top + std::max(0.0, (bottom - top - block) / 2)));
        text_y = annunciator.bottom() + 5 * u;
    }
    if (art) {
        frame(c, link_frame, "TELEMETRY LINK");
        if (globe) {
            c.circle(float(cx), float(sy), float(sr + 1.6 * u), Color{82, 84, 85});
            c.circle(float(cx), float(sy), float(sr + 1.2 * u), palette.BEZEL);
            c.arc(float(cx), float(sy), float(sr + 1.1 * u), 40 * PI / 180, 140 * PI / 180, std::max(1.0f, rnd(.2 * u)),
                  palette.BEZEL_HI);
            c.circle(float(cx), float(sy), float(sr), palette.WELL);
            for (int i = 0; i < 4; ++i) {
                double a = PI / 4 + i * PI / 2;
                screw(c, cx + (sr + 3.2 * u) * std::cos(a), sy + (sr + 3.2 * u) * std::sin(a), .55 * u, a);
            }
            if (steam_art) steam_art->bezel(cx, sy, sr + 1.2 * u, sr - u);
            // This is a labelled link-search illustration, never an orbit from unavailable telemetry.
            const Color grid = brass ? Color{53, 88, 84} : Color{22, 83, 37};
            c.ring(float(cx), float(sy), float(11 * k * u), std::max(1.0f, rnd(.2 * u)), grid);
            c.line({float(cx - sr + 2 * u), float(sy)}, {float(cx + sr - 2 * u), float(sy)}, 1, grid);
            // W-01 (visual QA 2026-12-06): the vertical hair stops above the caption (it ran through it), which is
            // lettered at 1.5u (it was 1.1u, about 10 px of capitals on the main screen).
            const Rect caption = label(c, "LINK SEARCH / ILLUSTRATION", 1.5f, cx, sy + 14 * k * u, Anchor::Center,
                                       brass ? palette.DIM_INK : Color{93, 191, 114}, false);
            c.line({float(cx), float(sy - sr + 2 * u)}, {float(cx), float(std::min(sy + sr - 2 * u, caption.y - 1.2 * u))},
                   1, grid);
        }
        lamp(c, annunciator, legend, 3.0f, true, nullptr);
        return;
    }
    if (globe) {
        waiting_globe_.draw(c, s, cx, sy, 6 * k * u, !brass);
        const double ang = waiting_sweep_angle(brass ? "steampunk" : "apollo", now);  // the radar ping follows it
        const Color scan = brass ? palette.L_AMBER : Color{114, 246, 145};
        c.circle(float(cx + 11 * k * u * std::cos(ang)), float(sy + 11 * k * u * std::sin(ang)), float(.6 * k * u), scan);
        // W-02 (visual QA 2026-12-06): no CRT glass here: its square of scan lines showed inside the round scope.
    }
    // the annunciator blinks at 1 Hz, as a master caution
    if (waiting_lamp_lit(now)) {  // the lamp click follows it
        Color lit = no_vessel ? palette.L_WHITE : lost ? palette.L_RED : palette.L_AMBER;
        lamp(c, annunciator, legend, 3.0f, false, &lit);
    }
    if (!globe) {
        double y = text_y;
        for (const auto& line : hint_lines) label(c, line, 2.2f, cx, y, Anchor::MidTop), y += 3.6 * u;
        y += 1.4 * u;
        for (const auto& line : detail_lines) c.text(line, 2.4f, palette.DIM_INK, cx, y, Anchor::MidTop), y += 3.6 * u;
    } else {
        const std::string detail =
            s.detail.empty() ? "" : shown_address(s.detail, {d_.config().krpc.address}).substr(0, 110);
        if (!tall) {
            label(c, shown, fit(c, {shown}, 2.2f, c.w - 10 * u), cx, 67 * u, Anchor::MidTop);
            if (!detail.empty()) c.text(detail, 2.4f, palette.DIM_INK, cx, 72 * u, Anchor::MidTop);
        } else {
            double y = annunciator.bottom() + 4 * u;
            const auto spaced = [&](const std::string& t) { return double(spaced_width(c, t, 2.2f)); };
            for (const auto& line : wrap_words(shown, c.w - 14 * u, spaced)) {
                label(c, line, 2.2f, cx, y, Anchor::MidTop);
                y += 3.6 * u;
            }
            y += 1.4 * u;
            const auto plain = [&](const std::string& t) { return double(c.text_width(c.font(2.4f), t)); };
            for (const auto& line : wrap_words(detail, c.w - 14 * u, plain)) {
                c.text(line, 2.4f, palette.DIM_INK, cx, y, Anchor::MidTop);
                y += 3.6 * u;
            }
        }
    }
    c.text(std::string("KSP KONTROLLER HMI BUILD ") + build_id(), 2.2f, palette.DIM_INK, cx, c.h - 13 * u, Anchor::MidTop);
    c.text(net_.line(), 2.8f, palette.INK, cx, c.h - 9.5 * u, Anchor::MidTop);
    c.text(shown_address(s.server.empty() ? server_text_ : s.server, {d_.config().krpc.address}), 2.4f, palette.DIM_INK, cx, c.h - 5 * u, Anchor::MidTop);
}

}  // namespace ksphmi
