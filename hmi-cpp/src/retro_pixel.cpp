// The pixel variants' shared helpers (retro_pixel.hpp): palette and Canvas guard, sprites, the two-tone globe and
// NavBall disc, the camera dither, block meters, windows, and the touch chrome. The screens are in retro_bit8.cpp.
#include "retro_pixel.hpp"

#include <algorithm>
#include <cmath>
#include <map>

#include "retro_bit16.hpp"
#include "theme.hpp"

namespace ksphmi {

namespace {
// bit8's fifteen colours (approved design). Nothing else ever reaches the screen in that skin.
constexpr Color B8_BLACK{0, 0, 0}, B8_INK{252, 252, 252}, B8_EDGE{188, 188, 188}, B8_DIM{124, 124, 124},
    B8_KEY{32, 40, 72}, B8_GOOD{88, 216, 84}, B8_CAUTION{248, 184, 0}, B8_WARNING{228, 52, 24}, B8_ACCENT{60, 188, 252},
    B8_SKY_LINE{0, 112, 236}, B8_SEA{0, 88, 248}, B8_LAND{0, 168, 68}, B8_GROUND{172, 100, 24},
    B8_GROUND_LINE{124, 60, 0}, B8_PLANNED{184, 148, 252};
const Color B8_PALETTE[15] = {B8_BLACK, B8_INK, B8_EDGE, B8_DIM, B8_KEY, B8_GOOD, B8_CAUTION, B8_WARNING, B8_ACCENT,
                              B8_SKY_LINE, B8_SEA, B8_LAND, B8_GROUND, B8_GROUND_LINE, B8_PLANNED};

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

/// A body's two tones and how much of it is the second one. Kerbin is sea and land; the others take two palette
/// colours that tell them apart (never their game textures).
struct BodyTones {
    Color low, high;
    double level;
    int seed;
};
BodyTones tones(const PixelStyle& st, const std::string& body) {
    std::string name;
    for (const char ch : body) name += char(std::tolower(static_cast<unsigned char>(ch)));
    int seed = 0;
    for (const char ch : name) seed = (seed * 31 + ch) & 0xff;
    if (name == "kerbin" || name.empty()) return {st.sea, st.land, .52, 0};
    if (name == "laythe") return {st.sea, st.land, .68, seed};
    if (name == "sun" || name == "kerbol") return {st.caution, st.ink, .62, seed};
    if (name == "duna" || name == "dres" || name == "moho") return {st.ground, st.ground_line, .5, seed};
    if (name == "eve") return {st.planned, st.sky_line, .55, seed};
    if (name == "jool") return {st.land, st.good, .5, seed};
    if (name == "minmus" || name == "vall" || name == "eeloo") return {st.edge, st.accent, .58, seed};
    return {st.dim, st.edge, .5, seed};  // Mun, Ike, Gilly, Tylo, Bop, Pol and anything unknown: grey
}

const uint8_t BAYER4[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
}  // namespace

const PixelStyle& pixel_style(RetroVariant v) {
    if (v == RetroVariant::Bit16) return bit16::style();
    static const PixelStyle bit8{4,        B8_BLACK,   B8_INK,      B8_EDGE, B8_DIM,  B8_KEY,    B8_GOOD,
                                 B8_CAUTION, B8_WARNING, B8_ACCENT, B8_SKY_LINE, B8_SEA, B8_LAND, B8_GROUND,
                                 B8_GROUND_LINE, B8_PLANNED, B8_PALETTE, 15};
    return bit8;
}

int pixel_scale_of(const std::string& skin) {
    const auto v = retro_variant(skin);
    return v && is_pixel_variant(*v) ? pixel_style(*v).scale : 1;
}

int pixel_scale_of(const std::string& skin, int w, int h) {
    int scale = pixel_scale_of(skin);
    // The layouts need room: a landscape screen at least PIXEL_MIN_LANDSCAPE_H logical pixels high, a portrait one at
    // least PIXEL_MIN_PORTRAIT_W wide. A smaller screen takes a smaller pixel (never under 2: still a pixel look).
    while (scale > 2 && (w > h ? h / scale < PIXEL_MIN_LANDSCAPE_H : w / scale < PIXEL_MIN_PORTRAIT_W)) --scale;
    return scale;
}

Canvas::Retro pixel_guard(RetroVariant v) {
    const PixelStyle& st = pixel_style(v);
    if (v == RetroVariant::Bit16) return bit16::guard();
    Canvas::Retro g;
    g.bg = st.black, g.faint = st.key, g.dim = st.dim, g.ink = st.edge, g.value = st.ink, g.hot = st.caution;
    g.flat = true;
    g.palette = st.palette, g.colors = st.colors;
    g.globe = [&st](Canvas& c, double cx, double cy, double r, const std::string& body) {
        pixel::globe(c, st, cx, cy, r, body, 0);
    };
    return g;
}

namespace pixel {

void sprite(Canvas& c, const char* const* rows, int count, double cx, double cy, Color ink, int scale,
            std::optional<Color> outline) {
    if (count <= 0) return;
    int width = 0;
    for (int r = 0; r < count; ++r) width = std::max(width, int(std::string(rows[r]).size()));
    const int x0 = int(std::floor(cx)) - width * scale / 2, y0 = int(std::floor(cy)) - count * scale / 2;
    const Canvas::RetroRaw raw(c);
    for (int pass = outline ? 0 : 1; pass < 2; ++pass)
        for (int r = 0; r < count; ++r)
            for (int k = 0; rows[r][k]; ++k) {
                if (rows[r][k] != '#' && rows[r][k] != '1') continue;
                int run = 1;  // a run of dots is one rect
                while (rows[r][k + run] == '#' || rows[r][k + run] == '1') ++run;
                if (pass == 0)
                    c.fill_rect(float(x0 + k * scale - 1), float(y0 + r * scale - 1), float(run * scale + 2), float(scale + 2), *outline);
                else
                    c.fill_rect(float(x0 + k * scale), float(y0 + r * scale), float(run * scale), float(scale), ink);
                k += run - 1;
            }
}

void globe(Canvas& c, const PixelStyle& st, double cx, double cy, double radius, const std::string& body, double spin) {
    const int rr = int(radius + .5);
    if (rr < 1) return;
    const int xc = int(std::floor(cx)), yc = int(std::floor(cy));
    if (xc + rr < c.clip().x || xc - rr > c.clip().right() || yc + rr < c.clip().y || yc - rr > c.clip().bottom()) return;
    const BodyTones t = tones(st, body);
    const Canvas::RetroRaw raw(c);
    if (rr < 3) {  // a dot
        c.fill_rect(float(xc - rr), float(yc - rr), float(2 * rr + 1), float(2 * rr + 1), t.low);
        return;
    }
    const double turn = spin * 3.14159265358979 / 180;
    for (int y = -rr; y <= rr; ++y) {
        int run_x = 0;
        bool open = false;
        Color run{};
        auto close = [&](int end) {
            if (open) c.fill_rect(float(xc + run_x), float(yc + y), float(end - run_x), 1, run);
            open = false;
        };
        for (int x = -rr; x <= rr + 1; ++x) {
            bool in = x <= rr && x * x + y * y <= rr * rr;
            Color k{};
            if (in) {
                const double nx = double(x) / rr, ny = double(y) / rr, z = std::sqrt(std::max(0.0, 1 - nx * nx - ny * ny));
                k = land(std::atan2(nx, z) + .3 + turn, std::asin(std::clamp(ny, -1.0, 1.0)), t.seed) > t.level ? t.high : t.low;
                const double night = nx * .6 + ny * .5 - z * .2;  // one darker step, a checker at the terminator
                if (night > .7 || (night > .55 && ((x + y) & 1))) k = st.black;
                if (x * x + y * y > (rr - 1) * (rr - 1) && k == st.black) k = st.key;  // the night limb stays visible
            }
            if (in && open && k == run) continue;
            close(x);
            if (in) open = true, run = k, run_x = x;
        }
    }
}

void navball_disc(Canvas& c, const PixelStyle& st, double cx, double cy, double radius, const Basis& axes) {
    const int rr = int(radius);
    if (rr < 4) return;
    const int xc = int(std::floor(cx)), yc = int(std::floor(cy));
    const Canvas::RetroRaw raw(c);
    for (int y = -rr; y <= rr; ++y) {
        int run_x = 0;
        bool open = false;
        Color run{};
        auto close = [&](int end) {
            if (open) c.fill_rect(float(xc + run_x), float(yc + y), float(end - run_x), 1, run);
            open = false;
        };
        for (int x = -rr; x <= rr + 1; ++x) {
            const bool in = x <= rr && x * x + y * y <= rr * rr;
            Color k{};
            if (in) {
                // the screen point back onto the sphere: projected() is (v.right, -v.up, v.forward)
                const double sx = double(x) / rr, sy = double(y) / rr, sz = std::sqrt(std::max(0.0, 1 - sx * sx - sy * sy));
                const Vec3 g = axes.right * sx - axes.up * sy + axes.forward * sz;
                const double pitch = std::asin(std::clamp(g.x, -1.0, 1.0)) * 180 / 3.14159265358979;
                double heading = std::atan2(g.z, g.y) * 180 / 3.14159265358979;
                if (heading < 0) heading += 360;
                const bool sky = pitch > 0;
                k = sky ? st.accent : st.ground;
                // line widths in degrees follow the pixel size, so a line is about one pixel wide at the centre
                const double deg = 57.3 / rr;
                const double p10 = std::fabs(std::remainder(pitch, 10.0)), h30 = std::fabs(std::remainder(heading, 30.0));
                if (std::fabs(pitch) < deg * 1.1) k = st.ink;
                else if (p10 < deg * .55 && std::fabs(pitch) < 85) k = sky ? st.sky_line : st.ground_line;
                else if (h30 * std::cos(pitch * 3.14159265358979 / 180) < deg * .55 && std::fabs(pitch) < 80)
                    k = sky ? st.sky_line : st.ground_line;
            }
            if (in && open && k == run) continue;
            close(x);
            if (in) open = true, run = k, run_x = x;
        }
    }
    // N E S W on the horizon, upright, where they face the viewer
    static const char* const names[4] = {"N", "E", "S", "W"};
    auto on_text = std::move(c.on_text);
    auto on_layout = std::move(c.on_layout_text);
    auto* log = c.text_log;
    c.on_text = nullptr, c.on_layout_text = nullptr, c.text_log = nullptr;
    for (int i = 0; i < 4; ++i) {
        const Vec3 v = projected(ksphmi::globe(6, i * 90.0), axes);
        if (v.z < .35) continue;
        const double x = xc + v.x * rr, y = yc + v.y * rr;
        c.fill_rect(float(int(x) - 4), float(int(y) - 5), 9, 11, st.black);
        c.text(names[i], 2.6f, st.ink, x + 1, y + 1, Anchor::Center);
    }
    c.on_text = std::move(on_text), c.on_layout_text = std::move(on_layout), c.text_log = log;
}

void navball_symbol(Canvas& c, const PixelStyle& st, const std::string& kind, Color ink, float x, float y) {
    // Our own 7x7 marks, two pixels a dot with a black outline: a ring with a dot (prograde), with a cross
    // (retrograde), triangles (normal / anti-normal), a ring with ticks in / out (radial), a target, a node box.
    static const char* const PRO[7] = {"..###..", ".#...#.", "#..#..#", "#.###.#", "#..#..#", ".#...#.", "..###.."};
    static const char* const RET[7] = {"..###..", ".#...#.", "##.#.##", "#..#..#", "##.#.##", ".#...#.", "..###.."};
    static const char* const NRM[7] = {"...#...", "..#.#..", "..#.#..", ".#...#.", ".#.#.#.", "#.....#", "#######"};
    static const char* const ANT[7] = {"#######", "#.....#", ".#.#.#.", ".#...#.", "..#.#..", "..#.#..", "...#..."};
    static const char* const RAD[7] = {"#.....#", ".#####.", ".#...#.", ".#.#.#.", ".#...#.", ".#####.", "#.....#"};
    static const char* const ARA[7] = {"...#...", ".#####.", ".#...#.", "##...##", ".#...#.", ".#####.", "...#..."};
    static const char* const TGT[7] = {"...#...", "..###..", ".#...#.", "##.#.##", ".#...#.", "..###..", "...#..."};
    static const char* const ATG[7] = {"#.....#", ".#...#.", "..#.#..", "...#...", "..#.#..", ".#...#.", "#.....#"};
    static const char* const NODE[7] = {"#######", "#.....#", "#.###.#", "#.###.#", "#.###.#", "#.....#", "#######"};
    static const char* const LEVEL[4] = {"###.......###", "..##.....##..", "...##...##...", "....#####...."};
    if (kind == "level") {
        sprite(c, LEVEL, 4, x, y + 2, ink, 2, st.black);
        c.fill_rect(x - 1, y - 1, 2, 2, ink);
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
    sprite(c, rows, 7, x, y, ink, 2, st.black);
}

void feed(const PixelStyle& st, const uint32_t* src, int sw, int sh, uint32_t* dst, int dw, int dh) {
    // black, land green, good green, white: four steps from dark to light, an ordered dither between neighbours
    const uint32_t steps[4] = {argb(st.black), argb(st.land), argb(st.good), argb(st.ink)};
    for (int y = 0; y < dh; ++y) {
        const int sy = std::min(sh - 1, y * sh / std::max(1, dh));
        for (int x = 0; x < dw; ++x) {
            const uint32_t p = src[size_t(sy) * size_t(sw) + size_t(std::min(sw - 1, x * sw / std::max(1, dw)))];
            const unsigned l = (77 * ((p >> 16) & 255) + 151 * ((p >> 8) & 255) + 28 * (p & 255)) >> 8;  // 0..255
            const unsigned scaled = l * 3;                       // 0..765: three intervals of 255
            unsigned step = scaled / 255, rest = scaled % 255;   // rest 0..254 within the interval
            if (step >= 3) step = 3, rest = 0;
            if (step < 3 && rest > unsigned(BAYER4[y & 3][x & 3]) * 16 + 8) ++step;
            dst[size_t(y) * size_t(dw) + size_t(x)] = steps[step];
        }
    }
}

void meter(Canvas& c, const PixelStyle& st, const Rect& r, double fraction, Color ink, bool art, bool vertical) {
    if (r.w < 6 || r.h < 5) return;
    const Canvas::RetroRaw raw(c);
    const int length = (vertical ? r.h : r.w) - 4, across = (vertical ? r.w : r.h) - 4;
    const int pitch = vertical ? 3 : 4, block = pitch - 1, n = std::max(1, (length + 1) / pitch);
    if (art) {
        c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), st.ink);
        c.fill_rect(float(r.x + 1), float(r.y + 1), float(r.w - 2), float(r.h - 2), st.black);
    }
    const int lit = int(std::lround(std::clamp(fraction, 0.0, 1.0) * n));
    for (int i = art ? 0 : 0; i < (art ? n : lit); ++i) {
        const Color k = art ? st.key : ink;
        if (vertical) c.fill_rect(float(r.x + 2), float(r.bottom() - 2 - block - i * pitch), float(across), float(block), k);
        else c.fill_rect(float(r.x + 2 + i * pitch), float(r.y + 2), float(block), float(across), k);
    }
}

void stripes(Canvas& c, const Rect& r, Color a, Color b) {
    if (r.w <= 0 || r.h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), b);
    for (int y = 0; y < r.h; ++y) {
        // (x + y) / 3 even: colour a. Runs of three, shifted one pixel a row.
        int x = -((r.y + y) % 6);
        for (; x < r.w; x += 6) {
            const int x0 = std::max(0, x), x1 = std::min(r.w, x + 3);
            if (x1 > x0) c.fill_rect(float(r.x + x0), float(r.y + y), float(x1 - x0), 1, a);
        }
    }
}

void window(Canvas& c, const PixelStyle& st, const Rect& r, const std::string& title) {
    if (r.w < 8 || r.h < 8) return;
    const Canvas::RetroRaw raw(c);
    // the rules sit three pixels below the frame's top, so the title is centred on the white rule
    const int top = title.empty() ? r.y : r.y + 3;
    auto rule = [&](int x, int y, int w, int h, Color k) {
        c.fill_rect(float(x + 1), float(y), float(w - 2), 1, k);
        c.fill_rect(float(x + 1), float(y + h - 1), float(w - 2), 1, k);
        c.fill_rect(float(x), float(y + 1), 1, float(h - 2), k);
        c.fill_rect(float(x + w - 1), float(y + 1), 1, float(h - 2), k);
    };
    rule(r.x, top, r.w, r.bottom() - top, st.ink);                // notched corners: the corner pixel stays clear
    rule(r.x + 2, top + 2, r.w - 4, r.bottom() - top - 4, st.dim);
}

void cursor(Canvas& c, const PixelStyle& st, double x, double cy, double now, Color ink) {
    (void)st;
    if (std::fmod(now, 1.0) >= .6) return;
    static const char* const ARROW[7] = {"#...", "##..", "###.", "####", "###.", "##..", "#..."};
    sprite(c, ARROW, 7, x - 2, cy + 1, ink);
}

std::string short_legend(const std::string& s) {
    static const std::pair<const char*, const char*> TABLE[] = {
        {"STOWED", "STOW"},       {"ANTENNA", "ANT"},        {"RADIATORS", "RAD"},     {"RADIATOR", "RAD"},     {"CARGO BAY", "BAY"},
        {"INTAKES", "INTK"},      {"DEPLOYED", "DEPL"},      {"DEPLOY", "DEPL"},       {"REACTION WHEELS", "WHEELS"},
        {"INSTRUMENTS", "INST"},  {"CONTRACTS", "CNTR"},     {"MAP VIEW", "MAP"},      {"MECHJEB", "MJ"},
        {"COCKPIT", "CKPT"},      {"DOCKING", "DOCK"},       {"CAMERAS", "CAM"},       {"VESSEL", "VSL"},
        {"SURFACE", "SURF"},      {"TARGET", "TGT"},         {"QUICK SAVE", "QSAVE"},  {"QUICK LOAD", "QLOAD"},
        {"RETROGRADE", "RETRO"},  {"PROGRADE", "PRO"},       {"MANEUVER", "MNVR"},     {"PARACHUTES", "CHUTES"},
        {"DISENGAGE", "DISENG"},  {"ENGAGE", "ENG"},         {"EXECUTE", "EXEC"},      {"TOO FAST", "FAST"},
        {"LANDING GEAR", "GEAR"}, {"SOLAR PANELS", "SOLAR"}, {"NEXT PAGE", "NEXT"},    {"PREVIOUS", "PREV"},
        {"FOLLOW GAME", "FOLLOW"}, {"SPACE CENTER", "KSC"},  {"TRACKING STATION", "TRACKING"},
    };
    std::string key = s;
    for (char& ch : key) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    for (const auto& [full, brief] : TABLE)
        if (key == full) return brief;
    return s;
}

}  // namespace pixel

// ================================================================================================ touch chrome
namespace {
/// A box of the real layout on the overlay's logical canvas: its edges divided by the pixel size.
Rect logical(const Canvas& c, const Box& b) {
    const int s = std::max(1, c.pixels());
    const int x0 = b.x / s, y0 = b.y / s, x1 = (b.x + b.w) / s, y1 = (b.y + b.h) / s;
    return Rect(x0, y0, x1 - x0, y1 - y0);
}
/// Centred text at 5x7 (2x when `big` and it fits), or the tiny face, or shortened.
void fit(Canvas& c, const std::string& s, const Rect& r, Color ink, bool big = false, bool left = false) {
    if (s.empty() || r.w <= 4) return;
    std::string t = s;
    float units = 0;
    const float one = float(std::max(8.0, 2.0 * c.u + .5));  // above the tiny face's floor on this canvas
    for (int pass = 0; pass < 2; ++pass) {  // as written, then its short form (pixel::short_legend)
        bool fits = false;
        for (const float px : {big ? 17.5f : 0.0f, one, 5.0f}) {
            if (px <= 0) continue;
            units = float(px / c.u);
            if ((fits = c.text_width(c.font(units), t) <= r.w - 2 && c.font(units).height() <= r.h)) break;
        }
        if (fits || pass) break;
        t = pixel::short_legend(s);
        if (t == s) break;
    }
    while (t.size() > 1 && c.text_width(c.font(units), t) > r.w - 2) {
        t.pop_back();
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
    }
    if (left) c.text(t, units, ink, r.x + 1, r.y + r.h / 2.0 + .5, Anchor::MidLeft);
    else c.text(t, units, ink, r.x + r.w / 2.0 + .5, r.y + r.h / 2.0 + .5, Anchor::Center);
}
void chrome_key(Canvas& c, const PixelStyle& st, const Rect& r, bool lit) {
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), lit ? st.ink : st.dim);
    c.fill_rect(float(r.x + 1), float(r.y + 1), float(r.w - 2), float(r.h - 2), lit ? st.accent : st.key);
    if (lit) c.fill_rect(float(r.x + 1), float(r.bottom() - 2), float(r.w - 2), 1, st.black);
}
void clear_overlay(Canvas& c) {
    c.set_blend(SDL_BLENDMODE_NONE);  // the overlay starts transparent: paint replaces, alpha included
    c.fill_rect(0, 0, float(c.w), float(c.h), {0, 0, 0, 0});
    c.set_blend(SDL_BLENDMODE_BLEND);
}
/// A dimmed area on the overlay: every other pixel black (a checker), the scene showing through the rest.
void dim_area(Canvas& c, const PixelStyle& st, const Rect& a) {
    const Canvas::RetroRaw raw(c);
    for (int y = a.y; y < a.bottom(); ++y)
        for (int x = a.x + ((y ^ a.x) & 1); x < a.right(); x += 2) c.fill_rect(float(x), float(y), 1, 1, st.black);
}
// Chunky arrows: the previous / next keys of the strip and the sheet's arrow pad.
const char* const ARROW_LEFT[9] = {"....#....", "...##....", "..#######", ".########", "#########",
                                   ".########", "..#######", "...##....", "....#...."};
const char* const ARROW_RIGHT[9] = {"....#....", "....##...", "#######..", "########.", "#########",
                                    "########.", "#######..", "....##...", "....#...."};
const char* const ARROW_UP[9] = {"....#....", "...###...", "..#####..", ".#######.", "#########",
                                 "..#####..", "..#####..", "..#####..", "..#####.."};
const char* const ARROW_DOWN[9] = {"..#####..", "..#####..", "..#####..", "..#####..", "#########",
                                   ".#######.", "..#####..", "...###...", "....#...."};
}  // namespace

void paint_pixel_strip(Canvas& c, const ControlStrip& strip, const StripView& view, RetroVariant v) {
    const PixelStyle& st = pixel_style(v);
    clear_overlay(c);
    const Rect bar = logical(c, strip.strip());
    {
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), st.black);
        c.fill_rect(float(bar.x), float(bar.y), float(bar.w), 1, st.dim);
    }
    using B = ControlStrip::Button;
    auto arrow = [&](B which, const char* const (&rows)[9]) {
        const Rect r = logical(c, strip.button(which));
        chrome_key(c, st, r, false);
        pixel::sprite(c, rows, 9, r.centerx() + 1, r.centery() + 1, st.ink, r.h >= 24 && r.w >= 24 ? 2 : 1);
    };
    arrow(B::Prev, ARROW_LEFT);
    arrow(B::Next, ARROW_RIGHT);
    const Rect name = logical(c, strip.button(B::Name));
    chrome_key(c, st, name, strip.picker_open());
    fit(c, strip_scene_title(view.main_scene), Rect(name.x + 2, name.y, name.w - 4, name.h),
        strip.picker_open() ? st.black : st.ink);
    const bool on_cockpit = view.touch_scene == FlightScene::Cockpit, on_mechjeb = view.touch_scene == FlightScene::MechJeb;
    const Rect cockpit = logical(c, strip.button(B::Cockpit)), mechjeb = logical(c, strip.button(B::MechJeb));
    chrome_key(c, st, cockpit, on_cockpit);
    fit(c, "COCKPIT", Rect(cockpit.x + 2, cockpit.y, cockpit.w - 4, cockpit.h), on_cockpit ? st.black : st.ink);
    chrome_key(c, st, mechjeb, on_mechjeb);
    fit(c, "MECHJEB", Rect(mechjeb.x + 2, mechjeb.y, mechjeb.w - 4, mechjeb.h), on_mechjeb ? st.black : st.ink);
    if (!strip.picker_open()) return;
    // The picker: a menu of the main screen's scenes over the dimmed touch scene, the cursor on the shown one.
    const Rect area = logical(c, strip.picker());
    dim_area(c, st, area);
    c.layout_box({Canvas::LayoutBox::Cover, area, {}, {}, ""});
    const auto& rows = strip.rows();
    const auto& scenes = strip.scenes();
    for (size_t i = 0; i < rows.size(); ++i) {
        Rect r = logical(c, rows[i]);
        r = Rect(r.x, r.y + 1, r.w, r.h - 2);
        const bool current = scenes[i] == view.main_scene;
        chrome_key(c, st, r, current);
        fit(c, strip_scene_title(scenes[i]), Rect(r.x + 10, r.y, r.w - 20, r.h), current ? st.black : st.ink);
        if (current) {
            static const char* const ARROW[7] = {"#...", "##..", "###.", "####", "###.", "##..", "#..."};
            pixel::sprite(c, ARROW, 7, r.x + 6, r.centery() + 1, st.black);
        }
    }
}

void paint_pixel_status(Canvas& c, const Box& bar_box, const TouchStatus& ts, RetroVariant v) {
    if (bar_box.w <= 0 || bar_box.h <= 0) return;
    const PixelStyle& st = pixel_style(v);
    const Rect bar = logical(c, bar_box);
    {
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), st.black);
        c.fill_rect(float(bar.x), float(bar.bottom() - 1), float(bar.w), 1, st.dim);
    }
    // A score line: three fields, each a tiny label over its value. LINK, CAUTION, VESSEL (or the notice).
    const int link_w = bar.w * 27 / 100, caution_w = bar.w * 33 / 100;
    const Rect link(bar.x + 2, bar.y, link_w - 3, bar.h - 1), caution(bar.x + link_w + 1, bar.y, caution_w - 2, bar.h - 1),
        right(bar.x + link_w + caution_w + 1, bar.y, bar.w - link_w - caution_w - 3, bar.h - 1);
    const bool two_rows = bar.h >= 15;
    auto field = [&](const Rect& r, const std::string& label, const std::string& value, Color ink, std::optional<Color> fill) {
        const Rect lab(r.x, r.y + 1, r.w, 5), val = two_rows ? Rect(r.x, r.y + 6, r.w, r.h - 6) : r;
        if (fill) {
            const Canvas::RetroRaw raw(c);
            c.fill_rect(float(val.x), float(val.y), float(val.w), float(val.h), *fill);
        }
        if (two_rows) c.text(label, float(5.0 / c.u), st.dim, lab.x + 1, lab.y, Anchor::TopLeft);
        fit(c, value, Rect(val.x + (fill ? 1 : 0), val.y, val.w - (fill ? 2 : 0), val.h), ink, false, true);
    };
    const Color link_ink = ts.link_level == Level::Bad ? st.warning : ts.link_level == Level::Warn ? st.caution : st.good;
    field(link, ts.source.empty() ? "LINK" : ts.source, ts.link, link_ink, std::nullopt);
    if (!ts.caution.empty()) field(caution, ts.caution_red ? "WARNING" : "CAUTION", ts.caution, st.black, ts.caution_red ? st.warning : st.caution);
    else field(caution, "CAUTION", "NONE", st.dim, std::nullopt);
    if (!ts.notice.empty()) field(right, "CONTRACT", ts.notice, st.black, ts.notice_bad ? st.warning : st.good);
    else if (!ts.vessel.empty()) field(right, "VESSEL", ts.vessel, st.ink, std::nullopt);
}

void paint_pixel_sheet(Canvas& c, const TouchSheet& sheet, RetroVariant v) {
    if (!sheet.is_open()) return;
    const PixelStyle& st = pixel_style(v);
    const Rect a = logical(c, sheet.area()), p = logical(c, sheet.panel());
    if (p.y > a.y) dim_area(c, st, Rect(a.x, a.y, a.w, p.y - a.y));
    {
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(p.x), float(p.y), float(p.w), float(p.h), st.black);
    }
    c.layout_box({Canvas::LayoutBox::Cover, a, {}, {}, ""});
    const Rect t = logical(c, sheet.title());
    {
        Canvas::Owned own(c, {Canvas::LayoutBox::Frame, p, Rect(p.x, p.y, p.w, t.bottom() - p.y), Rect(p.x, p.y, p.w, t.bottom() - p.y),
                              sheet.title_text()});
        pixel::window(c, st, Rect(p.x + 1, p.y + 1, p.w - 2, p.h - 2), "");
        fit(c, sheet.title_text(), Rect(t.x + 4, t.y + 2, t.w - 8, t.h - 2), st.caution, false, true);
    }
    for (const SheetButton& b : sheet.buttons()) {
        const Rect r = logical(c, b.r);
        Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, b.label});
        chrome_key(c, st, r, b.lit);
        const Color ink = b.lit ? st.black : b.dim ? st.dim : st.ink;
        if (b.arrow) {
            const int scale = r.h >= 24 && r.w >= 24 ? 2 : 1;
            switch (b.arrow) {
                case 1: pixel::sprite(c, ARROW_UP, 9, r.centerx() + 1, r.centery() + 1, ink, scale); break;
                case 2: pixel::sprite(c, ARROW_DOWN, 9, r.centerx() + 1, r.centery() + 1, ink, scale); break;
                case 3: pixel::sprite(c, ARROW_LEFT, 9, r.centerx() + 1, r.centery() + 1, ink, scale); break;
                default: pixel::sprite(c, ARROW_RIGHT, 9, r.centerx() + 1, r.centery() + 1, ink, scale); break;
            }
        } else
            fit(c, b.label, Rect(r.x + 2, r.y, r.w - 4, r.h), ink);
    }
    if (!sheet.notice().empty()) fit(c, sheet.notice(), logical(c, sheet.notice_box()), st.edge);
}

namespace {
/// ChromeStyle::painter of a pixel variant: the three painters above behind the shared chrome's hook.
class PixelChrome final : public ChromePainter {
public:
    explicit PixelChrome(RetroVariant v) : v_(v) {}
    void status(Canvas& c, const Box& bar, const Box&, const Box&, const Box&, const TouchStatus& st,
                const ChromeStyle&) const override {
        paint_pixel_status(c, bar, st, v_);
    }
    void strip(Canvas& c, const ControlStrip& strip, const StripView& view, const ChromeStyle&) const override {
        paint_pixel_strip(c, strip, view, v_);
    }
    void sheet(Canvas& c, const TouchSheet& sheet, const ChromeStyle&) const override { paint_pixel_sheet(c, sheet, v_); }

private:
    RetroVariant v_;
};
}  // namespace

const ChromePainter* pixel_chrome(RetroVariant v) {
    static const PixelChrome bit8(RetroVariant::Bit8);
    if (v == RetroVariant::Bit16) return bit16::chrome();
    return is_pixel_variant(v) ? &bit8 : nullptr;
}

}  // namespace ksphmi
