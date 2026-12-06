// bit16 (retro_bit16.hpp): the palette and ramps, the ordered dither, the lettering helpers, the materials (windows,
// pads, wells, bars, gems, dials, lit spheres, sprites), Bit16Painter and the touch chrome. The skin's own screens
// are in retro_bit16_screens.cpp. Everything draws on the logical canvas in whole pixels.
#include "retro_bit16.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <map>

#include "controlstrip.hpp"
#include "gputextures.hpp"
#include "mechjebpage.hpp"
#include "retro_bit16_mat.hpp"
#include "theme.hpp"
#include "touchsheet.hpp"

namespace ksphmi {
namespace bit16 {

namespace {
constexpr double PI = 3.14159265358979;
const uint8_t BAYER4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

Ramp make(std::initializer_list<int> index) {
    Ramp r;
    for (const int i : index) r.step[r.n++] = PALETTE[i];
    return r;
}
uint32_t argb(Color c) { return 0xff000000u | uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b; }

// Synthetic continents (no game art): fractal value noise on the sphere's (longitude, latitude).
double hash2(int x, int y) {
    uint32_t n = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return double((n ^ (n >> 16)) & 0xffff) / 65535.0;
}
double value_noise(double x, double y) {
    const double xf = std::floor(x), yf = std::floor(y);
    const int xi = int(xf), yi = int(yf);
    double fx = x - xf, fy = y - yf;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    const double a = hash2(xi, yi), b = hash2(xi + 1, yi), c = hash2(xi, yi + 1), d = hash2(xi + 1, yi + 1);
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
}
double land(double lon, double lat, int seed) {
    double s = 0;
    static const double octave[4][2] = {{1, .55}, {2, .28}, {4, .12}, {8, .05}};
    for (const auto& o : octave) s += o[1] * value_noise(lon * 3 * o[0] + 11 + seed, lat * 3 * o[0] + 7 + seed * 3);
    return s;
}
/// atan2 by a polynomial (error under 0.01 degree): the NavBall's meridians without a library call per pixel.
double fast_atan2(double y, double x) {
    const double ax = std::fabs(x), ay = std::fabs(y);
    const double a = std::min(ax, ay) / (std::max(ax, ay) + 1e-30), s = a * a;
    double r = ((-0.0464964749 * s + 0.15931422) * s - 0.327622764) * s * a + a;
    if (ay > ax) r = PI / 2 - r;
    if (x < 0) r = PI - r;
    return y < 0 ? -r : r;
}
/// asin in degrees from a table (2049 entries, linear in between).
double asin_deg(double v) {
    static const std::array<float, 2050> table = [] {
        std::array<float, 2050> t{};
        for (int i = 0; i < 2050; ++i) t[size_t(i)] = float(std::asin(std::clamp(i / 1024.0 - 1.0, -1.0, 1.0)) * 180 / PI);
        return t;
    }();
    const double f = (std::clamp(v, -1.0, 1.0) + 1.0) * 1024.0;
    const int i = std::min(2047, int(f));
    return table[size_t(i)] + (table[size_t(i + 1)] - table[size_t(i)]) * (f - i);
}
}  // namespace

// ================================================================================================ palette
const Ramp& ramp(RampId id) {
    static const Ramp ramps[] = {
        make({5, 6, 7, 8, 9, 10}),      // Window
        make({16, 17, 18, 19}),         // Key
        make({21, 22, 23, 24, 25}),     // Sky
        make({26, 27, 28, 29, 30}),     // Ground
        make({31, 32, 33, 34, 35, 36}), // Sea
        make({37, 38, 39, 40, 41, 42}), // Land
        make({43, 44, 45, 46}),         // Good
        make({47, 48, 49, 50}),         // Caution
        make({51, 52, 53, 54}),         // Warning
        make({55, 56, 57, 58}),         // Accent
        make({61, 11, 12, 17, 19, 0}),  // Metal: ink, the bevel lights, two key steps, space
        make({60, 20, 17, 19}),         // Violet: planned, key light, two key steps
    };
    return ramps[size_t(id)];
}

Color shade(const Ramp& r, double t, int x, int y) {
    if (r.n <= 1) return r.step[0];
    t = std::clamp(t, 0.0, .9999) * (r.n - 1);
    const int i = int(t);
    // a plateau of the step itself at both ends of its span, the dither with the next step in between
    const double f = (t - i - .3) / .4;
    return f * 16 > BAYER4[y & 3][x & 3] + .5 ? r.step[std::min(i + 1, r.n - 1)] : r.step[i];
}

const Color* palette() { return PALETTE; }
int palette_size() { return COLORS; }

const PixelStyle& style() {
    static const PixelStyle st{3,          BLACK,       INK,         BEVEL_L1,    DIM,         PALETTE[18], PALETTE[44], PALETTE[48],
                               PALETTE[52], PALETTE[56], PALETTE[24], PALETTE[33], PALETTE[39], PALETTE[28], PALETTE[30], PLANNED,
                               PALETTE,    COLORS};
    return st;
}

Canvas::Retro guard() {
    Canvas::Retro g;
    g.bg = SPACE, g.faint = PALETTE[19], g.dim = DIM, g.ink = BEVEL_L1, g.value = INK, g.hot = PALETTE[48];
    g.flat = true, g.tall = true;
    g.shadow = SHADOW;  // emboss: set by a lit face for its own legend (key, menu_row)
    g.palette = PALETTE, g.colors = COLORS;
    g.globe = [](Canvas& c, double cx, double cy, double r, const std::string& body) { globe(c, cx, cy, r, body, 0); };
    return g;
}

const Ramp* ramp_of(Color role) {
    const PixelStyle& st = style();
    if (role == st.good) return &GOOD;
    if (role == st.caution || role == theme::WARN || role == GOLD) return &CAUTION;
    if (role == st.warning || role == theme::BAD) return &WARNING;
    if (role == st.accent) return &ACCENT;
    return nullptr;
}
const Ramp& lamp_ramp(Lamp l) {
    switch (l) {
        case Lamp::Green: return GOOD;
        case Lamp::White: return ACCENT;
        case Lamp::Amber: return CAUTION;
        case Lamp::Red: return WARNING;
        case Lamp::Off: break;
    }
    return KEY;
}

// ================================================================================================ lettering
float units_of(const Canvas& c, Face f) {
    static const double px[] = {5.5, 8.0, 11.0, 15.0, 22.0, 32.0};
    return float(px[f] / c.u);
}
Face face_of(const Canvas& c, float units) {
    const double px = units * c.u;
    return px < 7.0 ? TINY : px < 10.0 ? SMALL : px < 14.0 ? TALL : px < 20.0 ? WIDE : px < 30.0 ? BIG : GIANT;
}
Face caption_face(const Canvas& c, float units) {
    Face f = face_of(c, units);
    static const int advance[] = {4, 6, 7};
    if (units <= 2.01f)
        while (f > TINY && f <= TALL && advance[f] > 1.2 * c.u) f = Face(f - 1);
    return f;
}
int width_of(Canvas& c, const std::string& s, Face f) { return c.text_width(c.font(units_of(c, f)), s); }
int height_of(Face f) {
    static const int h[] = {5, 7, 10, 10, 20, 30};
    return h[f];
}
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
Face fitting(Canvas& c, const std::string& s, Face most, double room) {
    for (int f = most; f > TINY; --f)
        if (width_of(c, s, Face(f)) <= room) return Face(f);
    return TINY;
}
Rect put(Canvas& c, const std::string& s, Face most, Color ink, double x, double y, Anchor a, double room) {
    if (s.empty()) return Rect();
    const Face f = fitting(c, s, most, room);
    std::string shown = s;
    if (width_of(c, shown, f) > room) {
        std::string words = s;  // whole words first: cut after the last word that fits
        while (!words.empty() && width_of(c, words, f) > room) {
            const size_t space = words.find_last_of(' ');
            words.resize(space == std::string::npos ? 0 : space);
            while (!words.empty() && words.back() == ' ') words.pop_back();
        }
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
    // whole pixels; the tall face's capitals stand in the upper eight of its ten rows: a centred text sits one
    // dot lower, so its capitals are in the middle
    const bool mid = a == Anchor::Center || a == Anchor::MidLeft || a == Anchor::MidRight;
    const int drop = !mid ? 0 : f == TALL ? 1 : f == BIG ? 2 : f == GIANT ? 3 : 0;
    const double ay = mid ? std::floor(y) + .5 + drop : std::floor(y);
    return c.text(shown, units_of(c, f), ink, std::floor(x), ay, a);
}

// ================================================================================================ materials
void blit(Canvas& c, const Bmp& b, int x, int y) {
    const Rect clip = c.clip();
    if (x >= clip.right() || y >= clip.bottom() || x + b.w <= clip.x || y + b.h <= clip.y) return;
    c.flush();
    SDL_Texture* t = gpu::create(c.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, b.w, b.h);
    if (!t) return;
    SDL_UpdateTexture(t, nullptr, b.px.data(), b.w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeNearest);
    {
        const Canvas::RetroTextures own(c);  // made of palette colours
        c.image(t, float(x), float(y), float(b.w), float(b.h));
    }
    c.flush();
    SDL_RenderFlush(c.renderer());  // the copy is done before the texture goes
    gpu::destroy(t);
}

void fill(Canvas& c, const Rect& r, Color ink) {
    if (r.w <= 0 || r.h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), ink);
}
void rim(Canvas& c, const Rect& r, Color ink) {
    if (r.w <= 0 || r.h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), 1, ink);
    c.fill_rect(float(r.x), float(r.bottom() - 1), float(r.w), 1, ink);
    c.fill_rect(float(r.x), float(r.y), 1, float(r.h), ink);
    c.fill_rect(float(r.right() - 1), float(r.y), 1, float(r.h), ink);
}

void sprite(Canvas& c, const char* const* rows, int count, int x, int y) {
    auto ink = [](char ch) -> std::optional<Color> {
        switch (ch) {
            case 'K': return BLACK;
            case 'W': return INK;
            case 'S': return BEVEL_L1;
            case 'M': return BEVEL_L2;
            case 'D': return PALETTE[18];
            case 'Y': return PALETTE[47];
            case 'O': return PALETTE[48];
            case 'o': return PALETTE[49];
            case 'G': return PALETTE[44];
            case 'g': return PALETTE[45];
            case 'R': return PALETTE[52];
            case 'r': return PALETTE[53];
            case 'A': return PALETTE[55];
            case 'a': return PALETTE[56];
            case 'B': return PALETTE[57];
            case 'P': return PLANNED;
            case 'H': return SHADOW;
            default: break;
        }
        return std::nullopt;
    };
    const Canvas::RetroRaw raw(c);
    for (int r = 0; r < count; ++r)
        for (int k = 0; rows[r][k]; ++k) {
            const auto col = ink(rows[r][k]);
            if (!col) continue;
            int run = 1;
            while (rows[r][k + run] == rows[r][k]) ++run;
            c.fill_rect(float(x + k), float(y + r), float(run), 1, *col);
            k += run - 1;
        }
}

void starfield(Canvas& c, const Rect& area, uint32_t seed) {
    if (area.w < 4 || area.h < 4) return;
    const Canvas::RetroRaw raw(c);
    const int count = area.w * area.h / 170;
    for (int i = 0; i < count; ++i) {
        const int x = area.x + int(hash2(i, int(seed) + 1) * (area.w - 1)), y = area.y + int(hash2(i, int(seed) + 2) * (area.h - 1));
        const double b = hash2(i, int(seed) + 3);
        c.fill_rect(float(x), float(y), 1, 1, b < .7 ? PALETTE[19] : b < .93 ? PALETTE[16] : STAR_HI);
    }
}

void window(Canvas& c, const Rect& r) {
    if (r.w < 4 || r.h < 4) return;
    const Canvas::RetroRaw raw(c);
    for (int i = 0; i < WIN.n; ++i) {  // banded, never dithered: a band is a flat colour
        const int y0 = r.y + r.h * i / WIN.n, y1 = r.y + r.h * (i + 1) / WIN.n;
        if (y1 > y0) c.fill_rect(float(r.x), float(y0), float(r.w), float(y1 - y0), WIN.step[i]);
    }
    rim(c, r, BLACK);
    if (r.w < 10 || r.h < 10) {  // a small window: a one-pixel bevel
        c.fill_rect(float(r.x + 1), float(r.y + 1), float(r.w - 2), 1, BEVEL_L2);
        c.fill_rect(float(r.x + 1), float(r.y + 1), 1, float(r.h - 2), BEVEL_L2);
        return;
    }
    c.fill_rect(float(r.x + 1), float(r.y + 1), float(r.w - 2), 1, BEVEL_L1);
    c.fill_rect(float(r.x + 1), float(r.y + 1), 1, float(r.h - 2), BEVEL_L1);
    c.fill_rect(float(r.x + 2), float(r.y + 2), float(r.w - 4), 1, BEVEL_L2);
    c.fill_rect(float(r.x + 2), float(r.y + 2), 1, float(r.h - 4), BEVEL_L2);
    c.fill_rect(float(r.x + 2), float(r.bottom() - 2), float(r.w - 3), 1, BEVEL_D1);
    c.fill_rect(float(r.right() - 2), float(r.y + 2), 1, float(r.h - 3), BEVEL_D1);
    c.fill_rect(float(r.x + 3), float(r.bottom() - 3), float(r.w - 5), 1, BEVEL_D2);
    c.fill_rect(float(r.right() - 3), float(r.y + 3), 1, float(r.h - 5), BEVEL_D2);
}

void window_title(Canvas& c, const Rect& r, const std::string& title) {
    if (title.empty()) {
        c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, ""});
        return;
    }
    const int band_h = std::max(12, int(3.4 * c.u));
    const Rect band(r.x, r.y, r.w, band_h);
    const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band, title});
    const double room = r.w - 14;
    const Face f = fitting(c, title, band_h >= 14 ? TALL : SMALL, room);
    const int ty = r.y + (band_h >= 16 ? 4 : 3);
    put(c, title, f, GOLD, r.x + 7, ty, Anchor::TopLeft, room);
    fill(c, Rect(r.x + 6, std::min(r.y + band_h - 1, ty + (f == TALL ? 11 : 9)), r.w - 12, 1), RULE);
}

void pad(Canvas& c, const Rect& r, const Ramp& rmp, bool pressed) {
    if (r.w < 5 || r.h < 5) {
        fill(c, r, BLACK);
        fill(c, r.inflate(-2, -2), rmp.step[1]);
        return;
    }
    const bool plain = &rmp == &KEY;
    const Color hi = plain ? KEY_HI : rmp.step[0], lo = plain ? BEVEL_D1 : rmp.step[rmp.n - 1];
    Bmp b(r.w, r.h);
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) {
            const bool left = x == 0, right = x == b.w - 1, top = y == 0, bottom = y == b.h - 1;
            if ((left || right) && (top || bottom)) continue;  // the corner pixel stays clear: a rounded pad
            if (left || right || top || bottom) {
                b.set(x, y, BLACK);
                continue;
            }
            const bool tl = x == 1 || y == 1, br = x == b.w - 2 || y == b.h - 2;
            if (tl && br) b.set(x, y, rmp.step[1]);
            else if (tl) b.set(x, y, pressed ? lo : hi);
            else if (br) b.set(x, y, pressed ? hi : lo);
            else {
                double t = b.h > 5 ? double(y - 2) / (b.h - 5) : .5;
                if (pressed) t = 1 - t;
                b.set(x, y, shade(rmp, .12 + .76 * t, r.x + x, r.y + y));
            }
        }
    blit(c, b, r.x, r.y);
}

void well(Canvas& c, const Rect& r) {
    if (r.w < 3 || r.h < 3) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), WELL);
    c.fill_rect(float(r.x), float(r.y), float(r.w), 1, BLACK);  // the inner shadow: top and left
    c.fill_rect(float(r.x), float(r.y), 1, float(r.h), BLACK);
    if (r.h >= 8) c.fill_rect(float(r.x + 1), float(r.y + 1), float(r.w - 2), 1, BLACK);
    c.fill_rect(float(r.x + 1), float(r.bottom() - 1), float(r.w - 1), 1, BEVEL_L2);  // the lit lip: bottom and right
    c.fill_rect(float(r.right() - 1), float(r.y + 1), 1, float(r.h - 1), BEVEL_L2);
}

void bar_fill(Canvas& c, const Rect& r, double fraction, const Ramp& rmp, bool vertical) {
    const Rect in(r.x + 1, r.y + (r.h >= 8 ? 2 : 1), r.w - 2, r.h - (r.h >= 8 ? 3 : 2));
    fraction = std::clamp(fraction, 0.0, 1.0);
    const int len = int(std::lround((vertical ? in.h : in.w) * fraction));
    if (len <= 0 || in.w <= 0 || in.h <= 0) return;
    Bmp b(vertical ? in.w : len, vertical ? len : in.h);
    const int ox = in.x, oy = vertical ? in.bottom() - len : in.y;
    const int across = vertical ? b.w : b.h;
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) {
            const int k = vertical ? x : y;  // across the bar: light at the top (left), dark at the foot
            if (across >= 4 && k == 1) b.set(x, y, rmp.step[0]);  // the highlight line
            else b.set(x, y, shade(rmp, across > 1 ? .25 + .7 * k / (across - 1) : .4, ox + x, oy + y));
        }
    blit(c, b, ox, oy);
}

void gem(Canvas& c, int cx, int cy, int radius, const Ramp& rmp, bool glow, bool round) {
    const int rr = std::max(1, radius), m = rr + (glow ? 3 : 0);
    Bmp b(2 * m + 1, 2 * m + 1);
    auto inside = [&](int dx, int dy) {
        const int a = std::abs(dx), k = std::abs(dy);
        if (round) return dx * dx + dy * dy <= rr * rr + rr / 2;
        return a <= rr && k <= rr && 2 * (a + k) <= 3 * rr;
    };
    for (int dy = -m; dy <= m; ++dy)
        for (int dx = -m; dx <= m; ++dx) {
            const int x = dx + m, y = dy + m;
            if (!inside(dx, dy)) {
                const double q = std::sqrt(double(dx * dx + dy * dy));
                // the glow: a ring thinning outwards, every pixel a ramp colour or clear
                if (glow && q <= m + .3 && BAYER4[(cy + dy) & 3][(cx + dx) & 3] < 13 - 4 * (q - rr))
                    b.set(x, y, q < rr + 1.6 ? rmp.step[1] : rmp.step[std::min(2, rmp.n - 1)]);
                continue;
            }
            if (!inside(dx - 1, dy) || !inside(dx + 1, dy) || !inside(dx, dy - 1) || !inside(dx, dy + 1)) {
                b.set(x, y, BLACK);
                continue;
            }
            double t;
            if (round) {
                const double nx = double(dx) / rr, ny = double(dy) / rr, z = std::sqrt(std::max(0.0, 1 - nx * nx - ny * ny));
                t = 1 - std::max(0.0, -.5 * nx - .5 * ny + .7 * z);
            } else {
                t = .5 + (dx + dy) / (2.8 * rr);
                if (2 * (std::abs(dx) + std::abs(dy)) < rr) t -= .2;  // the table facet
            }
            b.set(x, y, shade(rmp, std::clamp(t, 0.0, 1.0), cx + dx, cy + dy));
        }
    if (rr >= 3) b.set(m - rr / 3 - (round ? 1 : 0), m - rr / 3 - (round ? 1 : 0), INK);  // the glint
    blit(c, b, cx - m, cy - m);
}

void glove(Canvas& c, int x, int cy) {
    // Our own pointing glove (11x9), the fingertip at the right.
    static const char* const GLOVE[9] = {"..KKKK.....", ".KWWWWKKKK.", "KWWWWWWWWWK", "KWWWWWSKKK.", "KWWWWWSK...",
                                         "KWWWWSSK...", ".KWWSSK....", ".KMMMMK....", "..KKKK....."};
    sprite(c, GLOVE, x - 10, cy - 4);
}

void arrow(Canvas& c, int cx, int cy, int size, int dir, bool dark) {
    // A fat arrow head on a short shaft, lit from the upper left: computed, never a font glyph.
    const int half = std::max(3, size / 2);
    Bmp b(2 * half + 3, 2 * half + 3);
    auto inside = [&](int u, int v) {  // u along the arrow (tip at +half), v across
        if (u < -half || u > half || std::abs(v) > half) return false;
        if (u >= 0) return std::abs(v) <= half - u;  // the head
        return std::abs(v) <= std::max(1, half / 2 - (half >= 6 ? 0 : 0));  // the shaft
    };
    auto shape = [&](int x, int y) {
        switch (dir) {
            case 1: return inside(-y, x);
            case 2: return inside(y, x);
            case 3: return inside(-x, y);
            default: return inside(x, y);
        }
    };
    const Color light = dark ? BLACK : INK, mid = dark ? SHADOW : BEVEL_L1, deep = dark ? PALETTE[14] : BEVEL_L2;
    for (int y = -half; y <= half + 1; ++y)
        for (int x = -half; x <= half + 1; ++x) {
            const int bx = x + half + 1, by = y + half + 1;
            if (shape(x, y)) {
                const bool edge_tl = !shape(x - 1, y) || !shape(x, y - 1), edge_br = !shape(x + 1, y) || !shape(x, y + 1);
                b.set(bx, by, edge_br && !edge_tl ? deep : edge_tl ? light : mid);
            } else if (shape(x - 1, y - 1) && !dark)
                b.set(bx, by, BLACK);  // the drop shadow
        }
    blit(c, b, cx - half - 1, cy - half - 1);
}

void padlock(Canvas& c, int cx, int cy) {
    static const char* const LOCK[9] = {"..KKKK..", ".KSSSSK.", ".KSKKSK.", ".KSKKMK.", "KKKKKKKK",
                                        "KYYYYYOK", "KYOKKOoK", "KOOOOOoK", "KKKKKKKK"};
    sprite(c, LOCK, cx - 4, cy - 4);
}

void hazard(Canvas& c, const Rect& r) {
    if (r.w < 3 || r.h < 3) return;
    Bmp b(r.w, r.h);
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) {
            const bool edge = x == 0 || y == 0 || x == b.w - 1 || y == b.h - 1;
            const bool stripe = (((r.x + x) + (r.y + y)) / 4) % 2 == 0;
            if (edge) b.set(x, y, BLACK);
            else if (x == 1 || y == 1) b.set(x, y, stripe ? CAUTION.step[0] : BEVEL_D2);  // the lit edge
            else if (x == b.w - 2 || y == b.h - 2) b.set(x, y, stripe ? CAUTION.step[3] : BLACK);
            else b.set(x, y, stripe ? shade(CAUTION, .3 + .4 * y / std::max(1, b.h - 1), r.x + x, r.y + y) : SHADOW);
        }
    blit(c, b, r.x, r.y);
}

namespace {
struct BodyTones {
    const Ramp* low;
    const Ramp* high;
    double level;
    int seed;
    bool air, glint;
};
BodyTones tones(const std::string& body) {
    std::string name;
    for (const char ch : body) name += char(std::tolower(static_cast<unsigned char>(ch)));
    int seed = 0;
    for (const char ch : name) seed = (seed * 31 + ch) & 0xff;
    const Ramp* sea = &ramp(RampId::Sea);
    const Ramp* lnd = &ramp(RampId::Land);
    const Ramp* gnd = &ramp(RampId::Ground);
    const Ramp* sky = &ramp(RampId::Sky);
    if (name == "kerbin" || name.empty()) return {sea, lnd, .52, 0, true, true};
    if (name == "laythe") return {sea, lnd, .68, seed, true, true};
    if (name == "sun" || name == "kerbol") return {&CAUTION, &CAUTION, 2, seed, false, false};
    if (name == "duna") return {gnd, &WARNING, .62, seed, true, false};
    if (name == "dres" || name == "moho") return {gnd, gnd, 2, seed, false, false};
    if (name == "eve") return {&ramp(RampId::Violet), &ACCENT, .66, seed, true, false};
    if (name == "jool") return {lnd, &GOOD, .5, seed, true, false};
    if (name == "minmus" || name == "vall" || name == "eeloo") return {sky, &ACCENT, .58, seed, false, true};
    return {&METAL, &METAL, 2, seed, false, false};  // Mun, Ike, Gilly, Tylo, Bop, Pol and anything unknown: grey
}
}  // namespace

void globe(Canvas& c, double cx, double cy, double radius, const std::string& body, double spin) {
    const int rr = int(radius + .5);
    if (rr < 1) return;
    const int xc = int(std::floor(cx)), yc = int(std::floor(cy));
    const Rect clip = c.clip();
    if (xc + rr + 4 < clip.x || xc - rr - 4 > clip.right() || yc + rr + 4 < clip.y || yc - rr - 4 > clip.bottom()) return;
    const BodyTones t = tones(body);
    if (rr < 3) {  // a dot
        fill(c, Rect(xc - rr, yc - rr, 2 * rr + 1, 2 * rr + 1), t.low->step[1]);
        return;
    }
    // The lit sphere is the same until the body turns a whole degree: a small cache of pictures.
    static std::map<std::string, Bmp> cache;
    const std::string key = body + ":" + std::to_string(rr) + ":" + std::to_string(int(std::floor(spin)));
    auto it = cache.find(key);
    const int halo = t.air && rr >= 8 ? 3 : 0, m = rr + halo;
    if (it == cache.end()) {
        if (cache.size() > 24) cache.clear();
        Bmp b(2 * m + 1, 2 * m + 1);
        const double turn = std::floor(spin) * PI / 180;
        for (int y = -m; y <= m; ++y)
            for (int x = -m; x <= m; ++x) {
                const int q2 = x * x + y * y;
                if (q2 > rr * rr) {
                    if (!halo) continue;
                    const double q = std::sqrt(double(q2)), k = (q - rr) / halo;  // 0 at the limb, 1 at the halo's edge
                    if (k <= 1 && BAYER4[y & 3][x & 3] < 14 - 13 * k && x + y < rr) b.set(x + m, y + m, shade(ACCENT, .45 + .5 * k, x, y));
                    continue;
                }
                const double nx = double(x) / rr, ny = double(y) / rr, z = std::sqrt(std::max(0.0, 1 - nx * nx - ny * ny));
                const double light = std::max(0.0, -.5 * nx - .5 * ny + .7 * z);
                const bool high = t.level < 1.5 &&
                                  land(std::atan2(nx, z) + .3 + turn, std::asin(std::clamp(ny, -1.0, 1.0)), t.seed) > t.level;
                b.set(x + m, y + m, shade(high ? *t.high : *t.low, .06 + .94 * (1 - light), x, y));
                if (t.glint && rr >= 10 && (nx + .42) * (nx + .42) + (ny + .42) * (ny + .42) < std::min(.0035, 7.0 / (double(rr) * rr))) b.set(x + m, y + m, INK);
            }
        it = cache.emplace(key, std::move(b)).first;
    }
    blit(c, it->second, xc - m, yc - m);
}

void dial_face(Canvas& c, int cx, int cy, int radius) {
    static std::map<int, Bmp> cache;
    const int R = std::max(6, radius);
    auto it = cache.find(R);
    if (it == cache.end()) {
        if (cache.size() > 16) cache.clear();
        Bmp b(2 * R + 1, 2 * R + 1);
        const Ramp& sea = ramp(RampId::Sea);
        for (int y = -R; y <= R; ++y)
            for (int x = -R; x <= R; ++x) {
                const double q = std::sqrt(double(x * x + y * y));
                if (q > R + .2) continue;
                if (q > R - .9 || (q > R - 4.1 && q <= R - 3.2)) b.set(x + R, y + R, BLACK);                // the outlines
                else if (q > R - 3.2) b.set(x + R, y + R, shade(METAL, .32 + (x + y) / (4.2 * R), x, y));  // the rim, lit upper left
                else {
                    b.set(x + R, y + R, shade(sea, .72 + .27 * q / R, x, y));  // the dark face
                    if (q > R - 8.2 && q <= R - 5.2) {  // the scale band: red, amber, green from the lower left round
                        double ang = std::atan2(double(-y), double(x)) * 180 / PI;
                        if (ang < -90) ang += 360;
                        const double t = (210 - ang) / 240;
                        if (t >= 0 && t <= 1 && std::fmod(t * 16 + .25, 1.0) < .62)
                            b.set(x + R, y + R, t < .15 ? WARNING.step[1] : t < .35 ? CAUTION.step[1] : GOOD.step[1]);
                    }
                }
            }
        it = cache.emplace(R, std::move(b)).first;
    }
    blit(c, it->second, cx - R, cy - R);
}

void dial_needle(Canvas& c, int cx, int cy, int radius, double fraction) {
    const int R = std::max(6, radius);
    const double a = (210 - 240 * std::clamp(fraction, 0.0, 1.0)) * PI / 180, len = R - 8.5;
    const Pt tip{float(cx + .5 + len * std::cos(a)), float(cy + .5 - len * std::sin(a))};
    const Canvas::RetroRaw raw(c);
    c.line(Pt{float(cx + 1.5), float(cy + 1.5)}, Pt{tip.x + 1, tip.y + 1}, 1, BLACK);  // the needle's shadow
    c.line(Pt{float(cx + .5), float(cy + .5)}, tip, 1, CAUTION.step[0]);
    c.fill_rect(float(cx - 1), float(cy - 1), 3, 3, BLACK);
    c.fill_rect(float(cx), float(cy), 1, 1, CAUTION.step[1]);
}

void bezel(Canvas& c, int cx, int cy, int radius, int width) {
    const int R = radius + width;
    Bmp b(2 * R + 1, 2 * R + 1);
    for (int y = -R; y <= R; ++y)
        for (int x = -R; x <= R; ++x) {
            const double q = std::sqrt(double(x * x + y * y));
            if (q > R + .2 || q <= radius - .5) continue;
            if (q > R - .9 || q <= radius + .6) b.set(x + R, y + R, BLACK);
            else b.set(x + R, y + R, shade(METAL, .34 + (x + y) / (4.4 * R), x, y));
        }
    blit(c, b, cx - R, cy - R);
}

void navball_pixels(int rr, const Basis& axes, uint32_t* out) {
    const Ramp& sky = ramp(RampId::Sky);
    const Ramp& gnd = ramp(RampId::Ground);
    const int side = 2 * rr + 1;
    const double deg = 57.3 / rr;  // a line is about one pixel wide at the centre
    const uint32_t white = argb(INK);
    for (int y = -rr; y <= rr; ++y)
        for (int x = -rr; x <= rr; ++x) {
            uint32_t& px = out[size_t(y + rr) * size_t(side) + size_t(x + rr)];
            px = 0;
            if (x * x + y * y > rr * rr) continue;
            // the screen point back onto the sphere: projected() is (v.right, -v.up, v.forward)
            const double sx = double(x) / rr, sy = double(y) / rr, sz = std::sqrt(std::max(0.0, 1 - sx * sx - sy * sy));
            const Vec3 g = axes.right * sx - axes.up * sy + axes.forward * sz;
            const double pitch = asin_deg(g.x);
            const bool up = pitch > 0;
            if (std::fabs(pitch) < deg * 1.1) {  // the horizon
                px = white;
                continue;
            }
            const double t = .1 + .9 * (1 - std::max(0.0, -.45 * sx - .55 * sy + .7 * sz));  // light from the upper left
            bool line = std::fabs(std::remainder(pitch, 10.0)) < deg * .55 && std::fabs(pitch) < 85;
            if (!line && std::fabs(pitch) < 80) {
                double heading = fast_atan2(g.z, g.y) * 180 / PI;
                line = std::fabs(std::remainder(heading, 30.0)) * std::sqrt(std::max(0.0, 1 - g.x * g.x)) < deg * .55;
            }
            // grid lines are the same ramp two steps darker
            px = argb(shade(up ? sky : gnd, line ? std::min(.999, t + .5) : t, x, y));
            if ((sx + .45) * (sx + .45) + (sy + .5) * (sy + .5) < std::min(.0016, 7.0 / (double(rr) * rr))) px = white;  // the specular glint
        }
}

void navball_disc(Canvas& c, double cx, double cy, double radius, const Basis& axes) {
    const int rr = int(radius);
    if (rr < 4) return;
    const int xc = int(std::floor(cx)), yc = int(std::floor(cy));
    Bmp b(2 * rr + 1, 2 * rr + 1);
    navball_pixels(rr, axes, b.px.data());
    blit(c, b, xc - rr, yc - rr);
    // N E S W on the horizon, upright, where they face the viewer
    static const char* const names[4] = {"N", "E", "S", "W"};
    auto on_text = std::move(c.on_text);
    auto on_layout = std::move(c.on_layout_text);
    auto* log = c.text_log;
    c.on_text = nullptr, c.on_layout_text = nullptr, c.text_log = nullptr;
    for (int i = 0; i < 4; ++i) {
        const Vec3 v = projected(ksphmi::globe(6, i * 90.0), axes);
        if (v.z < .35) continue;
        const int x = int(xc + v.x * rr), y = int(yc + v.y * rr);
        fill(c, Rect(x - 5, y - 6, 11, 13), BLACK);
        fill(c, Rect(x - 4, y - 5, 9, 11), SHADOW);
        c.text(names[i], units_of(c, TALL), GOLD, x + 1, y + 1, Anchor::Center);
    }
    c.on_text = std::move(on_text), c.on_layout_text = std::move(on_layout), c.text_log = log;
}

void navball_symbol(Canvas& c, const std::string& kind, Color ink, float x, float y) {
    // Our own marks, drawn as a filled badge with a dark core so they read on the dithered sphere: a ring with a
    // dot (prograde), with a cross (retrograde), triangles (normal / anti-normal), a ring with ticks (radial), a
    // target, a node box; the fixed boresight is a winged bar.
    static const char* const PRO[9] = {"...###...", "..#####..", ".##...##.", "##..#..##", "##.###.##", "##..#..##", ".##...##.", "..#####..", "...###..."};
    static const char* const RET[9] = {"...###...", "..#####..", ".###.###.", "##.#.#.##", "###...###", "##.#.#.##", ".###.###.", "..#####..", "...###..."};
    static const char* const NRM[9] = {"....#....", "...###...", "...#.#...", "..##.##..", "..#...#..", ".##.#.##.", ".#.....#.", "#########", "#########"};
    static const char* const ANT[9] = {"#########", "#########", ".#.....#.", ".##.#.##.", "..#...#..", "..##.##..", "...#.#...", "...###...", "....#...."};
    static const char* const RAD[9] = {"##.....##", "#######.#", ".##...##.", ".#..#..#.", ".#.###.#.", ".#..#..#.", ".##...##.", "#.#####.#", "##.....##"};
    static const char* const ARA[9] = {"....#....", "..#####..", ".##.#.##.", ".#.....#.", "###...###", ".#.....#.", ".##.#.##.", "..#####..", "....#...."};
    static const char* const TGT[9] = {"....#....", "...###...", "..#####..", ".###.###.", "###...###", ".###.###.", "..#####..", "...###...", "....#...."};
    static const char* const ATG[9] = {"##.....##", "###...###", ".###.###.", "..#####..", "...###...", "..#####..", ".###.###.", "###...###", "##.....##"};
    static const char* const NODE[9] = {"#########", "#########", "##.....##", "##.###.##", "##.###.##", "##.###.##", "##.....##", "#########", "#########"};
    static const char* const LEVEL[5] = {"#####.........#####", "######.......######", "....###.....###....", ".....####.####.....", ".......#####......."};
    const PixelStyle& st = style();
    if (kind == "level") {
        pixel::sprite(c, LEVEL, 5, x, y + 2, ink, 1, BLACK);
        fill(c, Rect(int(x) - 1, int(y) - 1, 3, 3), BLACK);
        fill(c, Rect(int(x), int(y), 1, 1), ink);
        return;
    }
    const char* const* rows = kind == "prograde"      ? PRO
                              : kind == "retrograde"  ? RET
                              : kind == "normal"      ? NRM
                              : kind == "anti_normal" ? ANT
                              : kind == "radial"      ? RAD
                              : kind == "anti_radial" ? ARA
                              : kind == "target"      ? TGT
                              : kind == "anti_target" ? ATG
                                                      : NODE;
    (void)st;
    pixel::sprite(c, rows, 9, x, y, ink, 1, BLACK);
}

void feed(const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh) {
    // D5: each pixel takes the ramp of its hue (grey, blue, green or brown) and the step of its brightness, with the
    // ordered dither between that step and the next one of the same ramp.
    const Ramp* const ramps[4] = {&METAL, &ramp(RampId::Sea), &ramp(RampId::Land), &ramp(RampId::Ground)};
    for (int y = 0; y < dh; ++y) {
        const int sy = std::min(sh - 1, y * sh / std::max(1, dh));
        for (int x = 0; x < dw; ++x) {
            const uint32_t p = src[size_t(sy) * size_t(sw) + size_t(std::min(sw - 1, x * sw / std::max(1, dw)))];
            const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            const int hi = std::max({r, g, b}), lo = std::min({r, g, b});
            const int l = (77 * r + 151 * g + 28 * b) >> 8;
            const int which = hi - lo < 36 ? 0 : b == hi ? 1 : g == hi ? 2 : 3;
            dst[size_t(y) * size_t(dw) + size_t(x)] = argb(shade(*ramps[which], 1.0 - l / 255.0, x, y));
        }
    }
}

// ---------------------------------------------------------------------------------------------- keys and rows
namespace {
const char* const CAUTION_MARK[7] = {"...K...", "..KKK..", "..K.K..", ".KK.KK.", ".KKKKK.", "KKK.KKK", "KKKKKKK"};
const char* const WARNING_MARK[7] = {"..KKK..", ".KKKKK.", "KKK.KKK", "KKK.KKK", "KKKKKKK", ".KK.KK.", "..KKK.."};
}  // namespace

namespace {
/// Dark lettering on a lit face: its light edge is the lightest step of that face's ramp, for this scope.
struct Emboss {
    Canvas& c;
    std::optional<Color> was;
    Emboss(Canvas& canvas, const Ramp* lit) : c(canvas), was(canvas.retro ? canvas.retro->emboss : std::nullopt) {
        if (c.retro && lit) c.retro->emboss = lit->step[1];
    }
    ~Emboss() {
        if (c.retro) c.retro->emboss = was;
    }
};
}  // namespace

void key(Canvas& c, const Rect& r, const std::string& legend, const Ramp* lit, double now, int mark, Face most) {
    const Emboss edge(c, lit);
    if (r.w < 3 || r.h < 3) return;
    if (lit) c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the lit face hides the unlit legend
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    pad(c, r, lit ? *lit : KEY, lit != nullptr);
    if (mark == 2 && std::fmod(now, 1.0) < .5) rim(c, r.inflate(-2, -2), INK);  // a warning's 1 Hz blink
    std::string s = legend;  // as written (text hooks and tests look it up)
    if (s.empty()) return;
    const Color ink = lit ? BLACK : INK;
    const int off = lit ? 1 : 0;  // a sunk pad: the legend moves with it
    double room = r.w - 6;
    const int cx = r.centerx() + off, cy = r.y + r.h / 2 + off;
    const Face top = r.h >= 14 ? std::min(most, TALL) : r.h >= 11 ? std::min(most, SMALL) : TINY;
    Face f = top == TINY ? TINY : fitting(c, s, top, room);
    if (f == TINY) room = r.w - 4;
    // Two rows, a word each, when the legend has two words and the pad the height: at a larger face than one row
    // takes, or (in the tiny face) when one row does not hold it.
    const size_t space = s.find(' ');
    if (f < top && space != std::string::npos && s.find(' ', space + 1) == std::string::npos) {
        const std::string a = s.substr(0, space), b = s.substr(space + 1);
        for (const Face two : {TALL, SMALL, TINY}) {
            if (two > top) continue;
            if (two < f || (two == f && width_of(c, s, f) <= room)) break;
            const int h = two == TALL ? 9 : height_of(two);
            if (r.h < 2 * h + 6 || width_of(c, a, two) > room || width_of(c, b, two) > room) continue;
            put(c, a, two, ink, cx, cy - h / 2 - 1, Anchor::Center, room);
            put(c, b, two, ink, cx, cy + h / 2 + 1, Anchor::Center, room);
            return;
        }
    }
    if (f == TINY) s = legend_for(c, s, room);
    const int tw = std::min(int(room), width_of(c, s, f));
    if (mark && lit && tw + 18 <= room) {  // the non-hue mark of a caution or a warning
        if (mark == 2) sprite(c, WARNING_MARK, cx - tw / 2 - 9, cy - 3);
        else sprite(c, CAUTION_MARK, cx - tw / 2 - 9, cy - 3);
        put(c, s, f, ink, cx + 5, cy, Anchor::Center, room - 10);
        return;
    }
    put(c, s, f, ink, cx, cy, Anchor::Center, room);
}

Face menu_face(Canvas& c, const Rect& r, const std::string& legend) {
    const bool cursor = r.w >= 34 && r.h >= 9;
    const int bh = std::min(r.h - 2, 18), bw = r.w - (cursor ? 9 : 1) - 1;
    const Face top = bh >= 12 ? TALL : bh >= 9 ? SMALL : TINY;
    return top == TINY ? TINY : fitting(c, legend, top, bw - 4);  // without the bullet: the row drops it first
}

void menu_row(Canvas& c, const Rect& r, const std::string& legend, bool art, const Ramp* chosen, double now, int most) {
    if (!art && !chosen) return;
    const Emboss edge(c, chosen);
    if (chosen) c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    const bool cursor = r.w >= 34 && r.h >= 9;
    const int lead = cursor ? 9 : 1;
    const int bh = std::min(r.h - 2, 18);
    const Rect barr(r.x + lead, r.centery() - bh / 2, r.w - lead - 1, bh);
    // The legend at the largest face that holds it (at most `most`); a narrow row gives up its gem bullet first.
    const Face top = std::min(Face(std::clamp(most, 0, int(TALL))), bh >= 12 ? TALL : bh >= 9 ? SMALL : TINY);
    bool bullet = cursor && barr.w >= 30;
    double room = barr.w - (bullet ? 12 : 4);
    std::string word = legend_for(c, legend, room);
    Face f = top == TINY ? TINY : fitting(c, word, top, room);
    if (bullet && (f < top || word != legend)) {
        bullet = false, room = barr.w - 4;
        word = legend_for(c, legend, room);
        f = top == TINY ? TINY : fitting(c, word, top, room);
    }
    const int tw = std::min(int(room), width_of(c, word, f)), total = tw + (bullet ? 9 : 0);
    const int x = barr.centerx() - total / 2, cy = r.centery();
    if (chosen) {
        // the highlight bar: a rounded, lit pill in the lamp's ramp, the glove pointing at it
        Bmp b(barr.w, barr.h);
        for (int y = 0; y < b.h; ++y)
            for (int px = 0; px < b.w; ++px) {
                const int ex = std::min(px, b.w - 1 - px), ey = std::min(y, b.h - 1 - y);
                if (ex + ey < 2) continue;  // rounded ends
                if (ex == 0 || ey == 0 || ex + ey == 2) b.set(px, y, BLACK);
                else if (ey == 1) b.set(px, y, y < b.h / 2 ? chosen->step[0] : chosen->step[chosen->n - 1]);
                else b.set(px, y, shade(*chosen, .15 + .6 * double(y) / std::max(1, b.h - 1), barr.x + px, barr.y + y));
            }
        blit(c, b, barr.x, barr.y);
        if (cursor) glove(c, r.x + 11 + (std::fmod(now, .8) < .4 ? 0 : 1), cy);
    } else if (art && barr.w > 8) {  // the row's own rule, under the legend
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(barr.x + 2), float(barr.bottom() - 1), float(barr.w - 4), 1, PALETTE[7]);
        c.fill_rect(float(barr.x + 2), float(barr.bottom()), float(barr.w - 4), 1, BEVEL_D2);
    }
    if (bullet) gem(c, x + 3, cy, 3, chosen ? *chosen : KEY, false);
    put(c, word, f, chosen ? BLACK : INK, x + (bullet ? 9 : 0), cy, Anchor::MidLeft, room);
}

}  // namespace bit16

using namespace bit16;

// ================================================================================================ the painter
Color Bit16Painter::lamp_color(Lamp l) const {
    switch (l) {
        case Lamp::Green: return st_.good;
        case Lamp::White: return st_.accent;
        case Lamp::Amber: return st_.caution;
        case Lamp::Red: return st_.warning;
        case Lamp::Off: break;
    }
    return st_.key;
}
Color Bit16Painter::well() const { return WELL; }
Color Bit16Painter::ribbon_fill() const { return WIN.step[4]; }

void Bit16Painter::frame(Canvas& c, const Rect& r, const std::string& title) {
    window(c, r);
    window_title(c, r, title);
}

void Bit16Painter::text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a, double room) {
    if (s.empty()) return;
    put(c, s, caption_face(c, readable_units(units)), color, x, y, a, room > 0 ? room : 1e9);
}

int Bit16Painter::measure(Canvas& c, const std::string& s, float units) {
    return width_of(c, s, caption_face(c, readable_units(units)));
}

float Bit16Painter::lamp_units(Canvas& c, const Rect& r, const std::string& legend) {
    const Face top = r.h >= 14 ? TALL : r.h >= 11 ? SMALL : TINY;
    return units_of(c, top == TINY ? TINY : fitting(c, legend, top, r.w - 6));
}

void Bit16Painter::lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    // one size for a group of lamps (LegendGroup): never above what the group's longest legend takes
    const Face most = legend_units > 0 ? std::min(TALL, face_of(c, legend_units)) : TALL;
    if (art) key(c, r, legend, nullptr, now_, 0, most);
    else if (lit != Lamp::Off) key(c, r, legend, &lamp_ramp(lit), now_, lit == Lamp::Red ? 2 : lit == Lamp::Amber ? 1 : 0, most);
}

// A switch is a slide switch: a dark track with a metal knob that runs to the right end and lights the track
// behind it when on, to the left end when off; the word under it says which. Unknown: the knob rests in the middle.
void Bit16Painter::lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art) {
    const int tw = std::clamp(r.w - 6, 14, 34), th = 8;
    const bool word = r.h >= 21;
    const Rect track(r.centerx() - tw / 2, r.centery() - (word ? 9 : th / 2), tw, th);
    if (art) {
        bit16::well(c, track);
        return;
    }
    const int kw = 9, kh = 12;
    const int kx = !on ? track.centerx() - kw / 2 : *on ? track.right() - kw : track.x;
    if (on && *on && fitted) bar_fill(c, Rect(track.x, track.y, track.w - kw + 2, track.h), 1.0, GOOD);
    const Rect knob(kx, track.centery() - kh / 2, kw, kh);
    pad(c, knob, on && fitted ? METAL : KEY, false);
    {
        const Canvas::RetroRaw raw(c);  // the knob's grip
        for (int i = 0; i < 2; ++i) c.fill_rect(float(knob.x + 3 + i * 2), float(knob.y + 3), 1, float(kh - 6), BEVEL_D2);
    }
    if (!on || !word) return;
    put(c, *on ? "ON" : "OFF", SMALL, !fitted ? DIM : *on ? st_.good : DIM, r.centerx() + 1, track.bottom() + 8, Anchor::Center);
}

void Bit16Painter::readout(Canvas& c, const Rect& r, const std::string&, const std::string& text, bool art) {
    if (art) {
        bit16::well(c, r);
        return;
    }
    put(c, text, r.h >= 26 ? BIG : r.h >= 18 ? WIDE : r.h >= 13 ? TALL : SMALL, st_.ink, r.right() - 4, r.centery() + 1, Anchor::MidRight,
        r.w - 7);
}

void Bit16Painter::keycap(Canvas& c, const Rect& r, const std::string& key) {
    if (c.main_of_two) return;  // D-007: nothing on the main screen of two displays is pressed (no key hints)
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, key});
    std::string shown = key;
    if (width_of(c, shown, TINY) > r.w - 2 && shown.rfind("Ctrl+", 0) == 0) shown = "^" + shown.substr(5);
    put(c, legend_for(c, shown, r.w - 2), TINY, st_.dim, r.centerx(), r.centery(), Anchor::Center, r.w - 2);
}

void Bit16Painter::bar(Canvas& c, const Rect& r, double fraction, bool art) {
    if (art) bit16::well(c, r);
    else bar_fill(c, r, fraction, GOOD);
}

// The guard is a bevelled hazard cover with a padlock (guard_cover); lifted, the key shows inside a gold frame.
void Bit16Painter::guard(Canvas& c, const Rect& r, bool open) {
    if (open) {
        rim(c, r.inflate(4, 4), BLACK);
        rim(c, r.inflate(2, 2), GOLD);
        return;
    }
    hazard(c, r);
}

bool Bit16Painter::guard_cover(Canvas& c, const Rect& r, const std::string& legend, Lamp lit) {
    hazard(c, r);
    const int inset = std::max(3, std::min(6, std::min(r.w, r.h) / 5));
    const Rect plate = r.inflate(-2 * inset, -2 * inset);
    c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the closed cover hides the key's own legend
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, plate, {}, {}, legend});
    pad(c, plate, lit != Lamp::Off ? lamp_ramp(lit) : ramp(RampId::Window), false);
    const Color ink = lit != Lamp::Off ? BLACK : INK;
    const double room = plate.w - 5;
    const std::string word = legend_for(c, legend, room);
    const Face f = fitting(c, word, plate.h >= 14 ? TALL : SMALL, room);
    if (plate.h >= 26) {  // the padlock over the legend
        padlock(c, plate.centerx(), plate.y + 8);
        put(c, word, f, ink, plate.centerx() + 1, plate.y + 14 + (plate.h - 16) / 2, Anchor::Center, room);
    } else if (plate.w >= width_of(c, word, f) + 16) {  // beside it
        padlock(c, plate.x + 7, plate.centery());
        put(c, word, f, ink, plate.centerx() + 5, plate.centery(), Anchor::Center, room - 10);
    } else
        put(c, word, f, ink, plate.centerx() + 1, plate.centery(), Anchor::Center, room);
    return true;
}

void Bit16Painter::veil(Canvas& c, const Rect& r) {
    // A control that cannot act now: every other pixel in the shadow colour (no blend), so it reads a step darker.
    const Canvas::RetroRaw raw(c);
    for (int y = r.y; y < r.bottom(); ++y)
        for (int x = r.x + ((y ^ r.x) & 1); x < r.right(); x += 2) c.fill_rect(float(x), float(y), 1, 1, SHADOW);
}

void Bit16Painter::feedback(Canvas& c, const Rect& r, CockpitInput::Feedback f, double now) {
    if (f == CockpitInput::Feedback::None) return;
    if (f == CockpitInput::Feedback::Rejected) {
        if (std::fmod(now, .4) < .25) rim(c, r.inflate(2, 2), st_.warning), rim(c, r.inflate(4, 4), WARNING.step[2]);
        return;
    }
    rim(c, r.inflate(2, 2), INK);
    rim(c, r.inflate(4, 4), ACCENT.step[1]);
}

void Bit16Painter::sas_mode(Canvas& c, const Rect& r, int index, const std::string& legend, Lamp lit, bool art) {
    menu_row(c, r, legend, art, !art && lit != Lamp::Off ? &lamp_ramp(lit) : nullptr, now_);
}

void Bit16Painter::choice(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    menu_row(c, r, legend, art, !art && lit != Lamp::Off ? &lamp_ramp(lit) : nullptr, now_);
}

// An action group is an item slot: an inset well holding a faceted gem with the group's number under it. The gem
// is dull while the group is off and lights in the lamp's ramp, with a dithered glow ring, when it is on.
void Bit16Painter::group_key(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    if (!art && lit == Lamp::Off) return;
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    const bool number_below = r.h >= 30;
    const int rad = std::clamp(std::min(r.w - 12, r.h - (number_below ? 20 : 8)) / 2, 2, 9);
    const int gx = number_below ? r.centerx() : r.x + rad + 5, gy = number_below ? r.y + (r.h - 12) / 2 : r.centery();
    if (art) {
        bit16::well(c, r);
        gem(c, gx, gy, rad, KEY, false);
        if (number_below) put(c, legend, TALL, INK, r.centerx() + 1, r.bottom() - 8, Anchor::Center, r.w - 4);
        else put(c, legend, fitting(c, legend, TALL, r.right() - gx - rad - 4), INK, r.right() - 4, r.centery(), Anchor::MidRight);
        return;
    }
    gem(c, gx, gy, rad, lamp_ramp(lit), true);
}

// MechJeb's lists: a menu row per module. The touch screen's home list is one menu window of rows (the module's
// name over its one-line description in lower case); a working module has a lit gem and the glove, and RUNNING or
// FLYING at its right.
bool Bit16Painter::module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                              const std::string& summary, bool home, bool shown, int run, bool art) {
    if (home) {
        const int tx = face.x + 14, ty = face.y + int(face.h * .34), sy = face.y + int(face.h * .72);
        const double room = face.w * .62;
        if (art) {
            if (title == MJ_MODULES[MJ_HOME_ORDER[0]].title) {  // the list's window, once: around every row
                const MechJebLayout l = mechjeb_layout(c, MjPage::Menu, -1, 0, true);
                int x0 = face.x, y0 = face.y, x1 = face.right(), y1 = face.bottom();
                for (const MjItem& item : l.items)
                    if (item.ctl.kind == MjControl::Module)
                        x0 = std::min(x0, item.face.x), y0 = std::min(y0, item.face.y), x1 = std::max(x1, item.face.right()),
                        y1 = std::max(y1, item.face.bottom());
                window(c, Rect(x0 - 3, y0 - 3, x1 - x0 + 6, y1 - y0 + 6));
            }
            const Canvas::Owned own(c, {Canvas::LayoutBox::Key, face, {}, {}, title});
            {
                const Canvas::RetroRaw raw(c);
                c.fill_rect(float(face.x + 4), float(face.bottom() - 1), float(face.w - 8), 1, PALETTE[14]);
            }
            gem(c, face.x + 7, ty, 3, KEY, false);
            put(c, title, TALL, INK, tx, ty, Anchor::MidLeft, room);
            put(c, summary, TALL, DIM, tx, sy, Anchor::MidLeft, face.w - 18);
        } else if (run) {
            const Rect mark(face.x + 1, ty - 6, 12, 13);
            c.layout_box({Canvas::LayoutBox::Cover, mark, {}, {}, ""});
            gem(c, face.x + 7, ty, 3, GOOD, true);
            put(c, run == 2 ? "FLYING" : "RUNNING", TALL, st_.good, face.right() - 5, ty, Anchor::MidRight, face.w * .3);
        }
        return true;
    }
    choice(c, face, legend, shown && !art ? Lamp::White : Lamp::Off, art);
    if (!art && run)
        for (int i = 0; i < run; ++i) gem(c, face.right() - 7 - i * 8, face.centery(), 3, GOOD, false);
    return true;
}

// A finished contract's badge: a lit pad.
bool Bit16Painter::badge(Canvas& c, const Rect& r, const std::string& word, Lamp lit) {
    pad(c, r, lamp_ramp(lit), true);
    put(c, word, fitting(c, word, r.h >= 14 ? TALL : SMALL, r.w - 6), BLACK, r.centerx() + 1, r.centery() + 1, Anchor::Center, r.w - 6);
    return true;
}

// GLANCE's throttle: the ramp bar, whole in one pass.
bool Bit16Painter::meter(Canvas& c, const Rect& r, double fraction) {
    bit16::well(c, r);
    bar_fill(c, r, fraction, GOOD);
    return true;
}

// ================================================================================================ touch chrome
namespace {
/// A box of the real layout on the overlay's logical canvas: its edges divided by the pixel size.
Rect logical(const Canvas& c, const Box& b) {
    const int s = std::max(1, c.pixels());
    const int x0 = b.x / s, y0 = b.y / s, x1 = (b.x + b.w) / s, y1 = (b.y + b.h) / s;
    return Rect(x0, y0, x1 - x0, y1 - y0);
}
void clear_overlay(Canvas& c) {
    c.set_blend(SDL_BLENDMODE_NONE);  // the overlay starts transparent: paint replaces, alpha included
    c.fill_rect(0, 0, float(c.w), float(c.h), {0, 0, 0, 0});
    c.set_blend(SDL_BLENDMODE_BLEND);
}
/// A dimmed area on the overlay: every other pixel in the space colour, the scene showing through the rest.
void dim_area(Canvas& c, const Rect& a) {
    const Canvas::RetroRaw raw(c);
    for (int y = a.y; y < a.bottom(); ++y)
        for (int x = a.x + ((y ^ a.x) & 1); x < a.right(); x += 2) c.fill_rect(float(x), float(y), 1, 1, SPACE);
}
/// The bar's own band: a dark strip of the window ramp with a lit top edge.
void band(Canvas& c, const Rect& r, bool rule_top) {
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), WIN.step[5]);
    c.fill_rect(float(r.x), float(r.y + r.h / 2), float(r.w), float(r.h - r.h / 2), PALETTE[3]);
    if (rule_top) {
        c.fill_rect(float(r.x), float(r.y), float(r.w), 1, BLACK);
        c.fill_rect(float(r.x), float(r.y + 1), float(r.w), 1, BEVEL_L2);
    } else {
        c.fill_rect(float(r.x), float(r.bottom() - 2), float(r.w), 1, BEVEL_L2);
        c.fill_rect(float(r.x), float(r.bottom() - 1), float(r.w), 1, BLACK);
    }
}

class Chrome final : public ChromePainter {
public:
    // The status bar is a party / status window: an orb lamp and the link word, the caution as a lit pad (or a
    // quiet NO CAUTION), the vessel's name and situation as written.
    void status(Canvas& c, const Box& bar_box, const Box&, const Box&, const Box&, const TouchStatus& ts, const ChromeStyle&) const override {
        if (bar_box.w <= 0 || bar_box.h <= 0) return;
        const PixelStyle& st = style();
        const Rect bar = logical(c, bar_box);
        band(c, bar, false);
        const int link_w = bar.w * 27 / 100, caution_w = bar.w * 33 / 100;
        const Rect link(bar.x + 2, bar.y, link_w - 3, bar.h - 2), caution(bar.x + link_w + 1, bar.y + 1, caution_w - 2, bar.h - 4),
            right(bar.x + link_w + caution_w + 3, bar.y, bar.w - link_w - caution_w - 6, bar.h - 2);
        const Ramp& lamp = ts.link_level == Level::Bad ? WARNING : ts.link_level == Level::Warn ? CAUTION : GOOD;
        const int orb = std::clamp(bar.h / 2 - 3, 2, 4);
        gem(c, link.x + orb + 2, link.centery(), orb, lamp, ts.link_level != Level::Bad, true);
        const std::string word = ts.source.empty() ? ts.link : ts.source + " " + ts.link;
        const Face top = bar.h >= 15 ? TALL : SMALL;
        put(c, legend_for(c, word, link.w - 2 * orb - 8), top, lamp.step[1], link.x + 2 * orb + 7, link.centery(), Anchor::MidLeft,
            link.w - 2 * orb - 8);
        if (!ts.caution.empty()) key(c, caution, ts.caution, ts.caution_red ? &WARNING : &CAUTION, 0, ts.caution_red ? 2 : 1, top);
        else put(c, "NO CAUTION", top, st.dim, caution.centerx(), caution.centery(), Anchor::Center, caution.w - 2);
        if (!ts.notice.empty()) key(c, Rect(right.x, bar.y + 1, right.w, bar.h - 4), ts.notice, ts.notice_bad ? &WARNING : &GOOD, 0, 0, top);
        else if (!ts.vessel.empty()) put(c, ts.vessel, top, st.ink, right.right() - 1, right.centery(), Anchor::MidRight, right.w - 2);
    }

    // The control strip: large bevelled pads; previous / next carry shaded arrow sprites, the shown touch scene's
    // pad is sunk and lit. The picker is a menu window of rows with the glove on the main screen's scene.
    void strip(Canvas& c, const ControlStrip& strip, const StripView& view, const ChromeStyle&) const override {
        clear_overlay(c);
        const Rect bar = logical(c, strip.strip());
        band(c, bar, true);
        using B = ControlStrip::Button;
        auto arrow_pad = [&](B which, int dir) {
            const Rect r = logical(c, strip.button(which));
            pad(c, r, KEY, false);
            arrow(c, r.centerx(), r.centery(), std::clamp(std::min(r.w, r.h) - 12, 7, 17), dir);
        };
        arrow_pad(B::Prev, 3);
        arrow_pad(B::Next, 4);
        key(c, logical(c, strip.button(B::Name)), strip_scene_title(view.main_scene), strip.picker_open() ? &ACCENT : nullptr);
        key(c, logical(c, strip.button(B::Cockpit)), "COCKPIT", view.touch_scene == FlightScene::Cockpit ? &ACCENT : nullptr);
        key(c, logical(c, strip.button(B::MechJeb)), "MECHJEB", view.touch_scene == FlightScene::MechJeb ? &ACCENT : nullptr);
        if (!strip.picker_open()) return;
        const Rect area = logical(c, strip.picker());
        dim_area(c, area);
        c.layout_box({Canvas::LayoutBox::Cover, area, {}, {}, ""});
        const auto& rows = strip.rows();
        const auto& scenes = strip.scenes();
        if (!rows.empty()) {
            const Rect first = logical(c, rows.front()), last = logical(c, rows.back());
            window(c, Rect(first.x - 3, first.y - 3, first.w + 6, last.bottom() - first.y + 6));
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            const Rect r = logical(c, rows[i]);
            const bool current = scenes[i] == view.main_scene;
            menu_row(c, r, strip_scene_title(scenes[i]), true, nullptr, 0);
            if (current) menu_row(c, r, strip_scene_title(scenes[i]), false, &ACCENT, 0);
        }
    }

    // The MAIN SCREEN sheet: a dialog window with a gold title; its keys are pads, its arrows shaded sprites.
    void sheet(Canvas& c, const TouchSheet& sheet, const ChromeStyle&) const override {
        if (!sheet.is_open()) return;
        const PixelStyle& st = style();
        const Rect a = logical(c, sheet.area()), p = logical(c, sheet.panel());
        if (p.y > a.y) dim_area(c, Rect(a.x, a.y, a.w, p.y - a.y));
        c.layout_box({Canvas::LayoutBox::Cover, a, {}, {}, ""});
        const Rect t = logical(c, sheet.title());
        window(c, p);
        {
            const Rect band_r(p.x, p.y, p.w, t.bottom() - p.y);
            const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, p, band_r, band_r, sheet.title_text()});
            put(c, sheet.title_text(), t.h >= 14 ? TALL : SMALL, GOLD, t.x + 5, t.centery() + 1, Anchor::MidLeft, t.w - 10);
            fill(c, Rect(p.x + 5, t.bottom() - 1, p.w - 10, 1), RULE);
        }
        for (const SheetButton& b : sheet.buttons()) {
            const Rect r = logical(c, b.r);
            if (b.arrow) {
                const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, b.label});
                pad(c, r, b.lit ? ACCENT : KEY, b.lit);
                arrow(c, r.centerx(), r.centery(), std::clamp(std::min(r.w, r.h) - 12, 7, 15), b.arrow >= 1 && b.arrow <= 3 ? b.arrow : 4, b.lit);
            } else {
                key(c, r, b.label, b.lit ? &ACCENT : nullptr);
                if (b.dim && !b.lit) {  // a key that cannot act now: veiled
                    const Canvas::RetroRaw raw(c);
                    for (int y = r.y + 1; y < r.bottom() - 1; ++y)
                        for (int x = r.x + 1 + ((y ^ r.x) & 1); x < r.right() - 1; x += 2) c.fill_rect(float(x), float(y), 1, 1, PALETTE[9]);
                }
            }
        }
        if (!sheet.notice().empty()) {
            const Rect n = logical(c, sheet.notice_box());
            put(c, sheet.notice(), TALL, st.edge, n.centerx(), n.centery(), Anchor::Center, n.w - 4);
        }
    }
};
}  // namespace

namespace bit16 {
const ChromePainter* chrome() {
    static const Chrome instance;
    return &instance;
}
}  // namespace bit16

}  // namespace ksphmi
