#include "retroskin.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>

#include "audio.hpp"
#include "buildinfo.hpp"
#include "cautions.hpp"
#include "config.hpp"
#include "display.hpp"
#include "events.hpp"
#include "facilitytouch.hpp"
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
#include "steampunk.hpp"
#include "theme.hpp"
#include "tracking.hpp"

namespace ksphmi {

std::optional<RetroVariant> retro_variant(const std::string& skin) {
    if (skin == "terminal") return RetroVariant::Terminal;
    return std::nullopt;  // "bit8" and "bit16" are reserved (Ctrl+Shift+2 / 3)
}

const char* retro_skin_name(RetroVariant v) {
    switch (v) {
        case RetroVariant::Terminal: break;
    }
    return "terminal";
}

const RetroPalette& retro_palette(RetroVariant v) {
    // BG #010602, FAINT #0E3A1A, DIM #259040, INK #40DC60, VALUE #96FFA0, HOT #DCFFD7; stale ink = DIM
    static const RetroPalette terminal{{1, 6, 2}, {14, 58, 26}, {37, 144, 64}, {64, 220, 96}, {150, 255, 160}, {220, 255, 215}, {37, 144, 64}};
    (void)v;
    return terminal;
}

std::optional<Canvas::Retro> retro_guard(const std::string& skin) {
    const auto v = retro_variant(skin);
    if (!v || *v != RetroVariant::Terminal) return std::nullopt;
    const RetroPalette& p = retro_palette(*v);
    Canvas::Retro g;
    g.bg = p.bg, g.faint = p.faint, g.dim = p.dim, g.ink = p.ink, g.value = p.value, g.hot = p.hot;
    return g;
}

std::string retro_font(RetroVariant v) {
    (void)v;
    if (const char* env = std::getenv("KSPHMI_RETRO_FONT"); env && *env) return env;
    const std::string dir = find_app_dir() + "/assets/fonts/";
    // terminal.ttf: a face someone dropped in (with its licence text beside it); then the bundled faces
    for (const char* name : {"terminal.ttf", "IBMPlexMono-SemiBold.ttf", "ChakraPetch-SemiBold.ttf"}) {
        if (std::FILE* f = std::fopen((dir + name).c_str(), "rb")) {
            std::fclose(f);
            return dir + name;
        }
    }
    return dir + "ChakraPetch-SemiBold.ttf";
}

void retro_wire_globe(Canvas& c, double cx, double cy, double radius, double spin, double tilt, Color rim, Color net,
                      Color bg) {
    if (radius < 2) return;
    c.circle(float(cx), float(cy), float(radius), bg);  // clears the disc: nothing is filled
    const double ct = std::cos(radians(tilt)), st = std::sin(radians(tilt));
    const float thin = std::max(1.0f, float(.08 * c.u));
    std::vector<Pt> seg;
    auto flush = [&] {
        if (seg.size() > 1) c.polyline(seg, false, thin, net);
        seg.clear();
    };
    auto add = [&](double lat, double lon) {
        const double cl = std::cos(radians(lat)), x = cl * std::sin(radians(lon + spin)), y = std::sin(radians(lat)),
                     z = cl * std::cos(radians(lon + spin));
        const double y2 = y * ct - z * st, z2 = y * st + z * ct;
        if (z2 < 0) return flush();
        seg.push_back({float(cx + x * radius), float(cy - y2 * radius)});
    };
    const int step = radius > 12 * c.u ? 4 : 8;
    if (radius >= 1.2 * c.u) {
        for (int lat = -60; lat <= 60; lat += 30) {
            for (int lon = 0; lon <= 360; lon += step) add(lat, lon);
            flush();
        }
        for (int lon = 0; lon < 360; lon += 30) {
            for (int lat = -90; lat <= 90; lat += step) add(lat, lon);
            flush();
        }
    }
    c.ring(float(cx), float(cy), float(radius), std::max(1.0f, float(.16 * c.u)), rim);
}

namespace retro_glyphs {
namespace {
// Original artwork for this project (2026-12-06): 5x7 dot patterns drawn by hand from the plain shapes of the
// katakana syllabary, the digits and eight symbols. Not taken from any font, ROM or film.
const uint8_t GLYPHS[][H] = {
    {0x1f, 0x01, 0x05, 0x06, 0x04, 0x04, 0x08},  // A
    {0x01, 0x02, 0x04, 0x0c, 0x14, 0x04, 0x04},  // I
    {0x04, 0x1f, 0x11, 0x01, 0x02, 0x04, 0x08},  // U
    {0x00, 0x1f, 0x04, 0x04, 0x04, 0x1f, 0x00},  // E
    {0x02, 0x1f, 0x02, 0x06, 0x0a, 0x12, 0x06},  // O
    {0x04, 0x1f, 0x05, 0x05, 0x05, 0x09, 0x12},  // KA
    {0x04, 0x1f, 0x04, 0x1f, 0x04, 0x04, 0x04},  // KI
    {0x07, 0x09, 0x11, 0x01, 0x02, 0x04, 0x08},  // KU
    {0x08, 0x0f, 0x12, 0x02, 0x02, 0x04, 0x08},  // KE
    {0x00, 0x1f, 0x01, 0x01, 0x01, 0x1f, 0x00},  // KO
    {0x0a, 0x1f, 0x0a, 0x0a, 0x02, 0x04, 0x08},  // SA
    {0x08, 0x05, 0x09, 0x05, 0x01, 0x02, 0x1c},  // SHI
    {0x1f, 0x01, 0x02, 0x04, 0x0a, 0x11, 0x00},  // SU
    {0x08, 0x1f, 0x09, 0x0a, 0x08, 0x08, 0x07},  // SE
    {0x11, 0x11, 0x09, 0x01, 0x02, 0x04, 0x08},  // SO
    {0x07, 0x09, 0x15, 0x03, 0x02, 0x04, 0x08},  // TA
    {0x03, 0x1c, 0x04, 0x1f, 0x04, 0x04, 0x08},  // CHI
    {0x15, 0x15, 0x15, 0x01, 0x02, 0x04, 0x08},  // TSU
    {0x0e, 0x00, 0x1f, 0x04, 0x04, 0x04, 0x08},  // TE
    {0x08, 0x08, 0x08, 0x0c, 0x0a, 0x08, 0x08},  // TO
    {0x04, 0x04, 0x1f, 0x04, 0x04, 0x08, 0x10},  // NA
    {0x00, 0x0e, 0x00, 0x00, 0x00, 0x1f, 0x00},  // NI
    {0x1f, 0x01, 0x0a, 0x04, 0x0a, 0x10, 0x00},  // NU
    {0x04, 0x1f, 0x02, 0x04, 0x0e, 0x15, 0x04},  // NE
    {0x01, 0x01, 0x02, 0x02, 0x04, 0x08, 0x10},  // NO
    {0x00, 0x0a, 0x0a, 0x09, 0x11, 0x11, 0x00},  // HA
    {0x10, 0x12, 0x1c, 0x10, 0x10, 0x10, 0x0f},  // HI
    {0x1f, 0x01, 0x01, 0x02, 0x02, 0x04, 0x08},  // FU
    {0x00, 0x08, 0x14, 0x02, 0x01, 0x00, 0x00},  // HE
    {0x04, 0x1f, 0x04, 0x15, 0x15, 0x04, 0x04},  // HO
    {0x1f, 0x01, 0x02, 0x0a, 0x04, 0x02, 0x00},  // MA
    {0x0e, 0x01, 0x0c, 0x02, 0x1c, 0x03, 0x00},  // MI
    {0x04, 0x04, 0x08, 0x08, 0x12, 0x1f, 0x01},  // MU
    {0x01, 0x01, 0x0a, 0x04, 0x0a, 0x10, 0x00},  // ME
    {0x0e, 0x04, 0x1f, 0x04, 0x04, 0x04, 0x03},  // MO
    {0x08, 0x1f, 0x09, 0x0a, 0x04, 0x04, 0x04},  // YA
    {0x00, 0x0e, 0x02, 0x02, 0x02, 0x1f, 0x00},  // YU
    {0x1f, 0x01, 0x01, 0x0f, 0x01, 0x01, 0x1f},  // YO
    {0x0e, 0x00, 0x1f, 0x01, 0x02, 0x04, 0x08},  // RA
    {0x12, 0x12, 0x12, 0x12, 0x02, 0x04, 0x08},  // RI
    {0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0b, 0x12},  // RU
    {0x10, 0x10, 0x10, 0x10, 0x11, 0x12, 0x1c},  // RE
    {0x00, 0x1f, 0x11, 0x11, 0x11, 0x1f, 0x00},  // RO
    {0x1f, 0x11, 0x11, 0x01, 0x02, 0x04, 0x08},  // WA
    {0x1f, 0x01, 0x1f, 0x01, 0x02, 0x04, 0x08},  // WO
    {0x10, 0x09, 0x01, 0x01, 0x02, 0x04, 0x18},  // N
    {0x0e, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0e},  // 0
    {0x04, 0x0c, 0x04, 0x04, 0x04, 0x04, 0x0e},  // 1
    {0x0e, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1f},  // 2
    {0x1e, 0x01, 0x01, 0x0e, 0x01, 0x01, 0x1e},  // 3
    {0x02, 0x06, 0x0a, 0x12, 0x1f, 0x02, 0x02},  // 4
    {0x1f, 0x10, 0x1e, 0x01, 0x01, 0x11, 0x0e},  // 5
    {0x0e, 0x10, 0x10, 0x1e, 0x11, 0x11, 0x0e},  // 6
    {0x1f, 0x01, 0x02, 0x04, 0x04, 0x04, 0x04},  // 7
    {0x0e, 0x11, 0x11, 0x0e, 0x11, 0x11, 0x0e},  // 8
    {0x0e, 0x11, 0x11, 0x0f, 0x01, 0x01, 0x0e},  // 9
    {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00},  // colon
    {0x00, 0x04, 0x04, 0x1f, 0x04, 0x04, 0x00},  // plus
    {0x00, 0x00, 0x1f, 0x00, 0x1f, 0x00, 0x00},  // equal
    {0x00, 0x15, 0x0e, 0x1f, 0x0e, 0x15, 0x00},  // star
    {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02},  // less
    {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08},  // more
    {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},  // bar
    {0x00, 0x00, 0x00, 0x1f, 0x00, 0x00, 0x00},  // dash
};
constexpr int KATAKANA = 46;
}  // namespace
int count() { return int(sizeof(GLYPHS) / sizeof(GLYPHS[0])); }
int katakana() { return KATAKANA; }
uint8_t row(int i, int y) { return i >= 0 && i < count() && y >= 0 && y < H ? GLYPHS[i][y] : 0; }
}  // namespace retro_glyphs

namespace {
// Terminal's semantic inks for the screens below. WARN / BAD are only handed over as meanings: the materials turn
// them into the HOT step with a double border, the outlined mark and (warnings) the 1 Hz blink; the Canvas guard
// would map them to HOT anyway.
constexpr Color WHITE{64, 220, 96}, GREEN{220, 255, 215}, CYAN{150, 255, 160}, AMBER = theme::WARN, RED = theme::BAD;

uint32_t mix32(uint32_t x) {
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
    return x;
}
std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
std::string number(double v, int dp = 0) { return std::isfinite(v) ? fmt::str("%.*f", dp, v) : "--"; }

void outline(Canvas& c, const Rect& r, float t, Color ink) {
    if (r.w <= 0 || r.h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(r.x), float(r.y), float(r.w), t, ink);
    c.fill_rect(float(r.x), float(r.bottom()) - t, float(r.w), t, ink);
    c.fill_rect(float(r.x), float(r.y), t, float(r.h), ink);
    c.fill_rect(float(r.right()) - t, float(r.y), t, float(r.h), ink);
}

/// Terminal's materials: lettering and strokes only.
struct Mat {
    Canvas& c;
    const RetroPalette& P;
    double u;
    double now = 0;
    bool cover = false;  ///< live text on a background cover (code rain behind it)
    Color bg, well, rail, muted, green, accent;
    Mat(Canvas& canvas, const RetroPalette& pal, double t = 0, bool covered = false)
        : c(canvas), P(pal), u(canvas.u), now(t), cover(covered), bg(pal.bg), well(pal.bg), rail(pal.faint), muted(pal.dim),
          green(pal.value), accent(pal.ink) {}
    float thin() const { return std::max(1.0f, float(int(.08 * u + .5))); }
    float bold() const { return std::max(2.0f, float(int(.22 * u + .5))); }
    int width(const std::string& s, float size) { return c.text_width(c.font(size), s); }

    /// Capitals, fitted into `room`: shrunk, then (rarely) shortened with "...".
    Rect text(const std::string& raw, float size, Color ink, double x, double y, Anchor anchor, double room) {
        std::string value = raw;  // the canvas letters it in capitals (Canvas::retro)
        if (value.empty()) return Rect();
        const Canvas::NoTracking untracked(c);
        const int w = width(value, size);
        float fitted = size * float(std::min(1.0, std::max(1.0, room) / std::max(1, w)));
        for (const float least = fitted * .8f; fitted > least && width(value, fitted) > room;) fitted -= .05f;
        if (width(value, fitted) > room) {
            const std::string suffix = "...";
            if (width(suffix, fitted) > room) return Rect();
            while (!value.empty() && width(value + suffix, fitted) > room) {
                size_t end = value.size() - 1;
                while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) --end;
                value.resize(end);
            }
            value += suffix;
        }
        if (cover) {
            Rect at;
            {
                const Canvas::Measure measuring(c);
                at = c.text(value, fitted, ink, x, y, anchor);
            }
            const Rect plate = at.inflate(.9 * u, .3 * u);
            c.fill_rect(float(plate.x), float(plate.y), float(plate.w), float(plate.h), P.bg);
        }
        return c.text(value, fitted, ink, x, y, anchor);
    }
    /// A thin box (FAINT when `inset`, else DIM).
    void box(const Rect& r, bool inset = false) { outline(c, r, thin(), inset ? P.faint : P.dim); }

    static constexpr double TITLE_Y = 1.7;  ///< the top rule, in u below the frame's top: the title is centred on it
    Rect group_title(const Rect& r, const std::string& title) {
        const double w = std::min(double(width(upper(title), 2.6f)) + 3.2 * u, r.w - 4.0 * u);
        return Rect::f(r.x + 2.0 * u, r.y + (TITLE_Y - 1.3) * u, w, 2.6 * u);
    }
    /// A frame: a thin DIM box with heavier INK corner ticks, its title cutting the top rule as "[ TITLE ]" (the
    /// brackets are strokes, the title its plain text).
    void group(const Rect& r, const std::string& title) {
        const double top = title.empty() ? r.y : r.y + TITLE_Y * u;
        const Rect line = Rect::f(r.x, top, r.w, r.bottom() - top);
        outline(c, line, thin(), P.dim);
        const float k = bold(), len = float(1.5 * u);
        {
            const Canvas::RetroRaw raw(c);
            for (int corner = 0; corner < 4; ++corner) {
                const bool right = corner & 1, low = corner & 2;
                const float x = right ? float(line.right()) : float(line.x), y = low ? float(line.bottom()) : float(line.y);
                c.fill_rect(right ? x - len : x, low ? y - k : y, len, k, P.ink);
                c.fill_rect(right ? x - k : x, low ? y - len : y, k, len, P.ink);
            }
        }
        if (title.empty()) {
            c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, ""});
            return;
        }
        const Rect band = Rect::f(r.x, r.y, r.w, 3.4 * u);
        const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band, title});
        const double room = r.w - 7.6 * u, x = r.x + 3.8 * u;
        Rect at;
        {
            const Canvas::Measure measuring(c);
            at = text(title, 2.6f, P.ink, x, top, Anchor::MidLeft, room);
        }
        const double x0 = at.x - 1.9 * u, x1 = at.right() + 1.9 * u, half = 1.05 * u;
        c.fill_rect(float(x0), float(top - 1.3 * u), float(x1 - x0), float(2.6 * u), P.bg);  // the title cuts the rule
        const float w = std::max(1.0f, float(.14 * u));
        for (int side = 0; side < 2; ++side) {  // "[" and "]"
            const float bx = float(side ? x1 - .7 * u : x0 + .7 * u), dir = side ? -1.0f : 1.0f;
            c.polyline({{bx + dir * float(.5 * u), float(top - half)}, {bx, float(top - half)}, {bx, float(top + half)},
                        {bx + dir * float(.5 * u), float(top + half)}}, false, w, P.ink);
        }
        text(title, 2.6f, P.ink, x, top, Anchor::MidLeft, room);
    }
    /// The size button() letters `label` at in `r`.
    float button_units(const Rect& r, const std::string& label, float cap = 0) {
        float size = std::min(3.0f, float(r.h / u * .62));
        if (cap > 0) size = std::min(size, cap);
        const double room = r.w - 1.0 * u;
        const std::string s = upper(label);
        const Canvas::NoTracking untracked(c);
        float fitted = size * float(std::min(1.0, std::max(1.0, room) / std::max(1, width(s, size))));
        for (const float least = fitted * .8f; fitted > least && width(s, fitted) > room;) fitted -= .05f;
        return fitted;
    }
    /// A lamp or key. Unlit: a FAINT rim and a DIM legend. Lit: a double HOT border and the HOT legend between
    /// "> <" marks when they fit. `on` WARN: a caution (the outlined triangle); BAD: a warning (the outlined square,
    /// the inner border blinking at 1 Hz).
    void lamp(const Rect& r, const std::string& label, bool active, Color on, float size) {
        if (r.w <= 0 || r.h <= 0) return;
        if (!active) {
            const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
            outline(c, r, thin(), P.faint);
            text(label, size, P.dim, r.centerx(), r.centery(), Anchor::Center, r.w - 1.0 * u);
            return;
        }
        const bool caution = on == AMBER, warning = on == RED;
        c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), P.bg);
        c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the lit face hides the unlit legend
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
        const float w = std::max(1.0f, float(int(.16 * u + .5)));
        outline(c, r, w, P.hot);
        const double inset = w + std::max(2.0, std::min(.3 * u, r.h * .08));
        if (!(warning && std::fmod(now, 1.0) >= .5) && r.h > 4 * inset && r.w > 4 * inset)
            outline(c, r.inflate(-2 * inset, -2 * inset), thin(), P.hot);
        const double room = r.w - 2 * inset - .6 * u;
        const std::string s = upper(label);
        const Canvas::NoTracking untracked(c);
        const double tw = std::min(room, double(width(s, size)));
        const double mark = std::min(1.3 * u, r.h * .4);
        if ((caution || warning) && !s.empty() && tw + 2 * (mark + .6 * u) <= room) {
            theme::caution_mark(c, r.centerx() - tw / 2 - mark - .5 * u, r.centery(), mark, warning, P.hot);
        } else if (!caution && !warning && !s.empty() && tw + 3.4 * u <= room) {  // "> LEGEND <" as strokes
            const float k = float(std::min(.55 * u, r.h * .16)), sw = std::max(1.0f, float(.14 * u));
            for (int side = 0; side < 2; ++side) {
                const float dir = side ? -1.0f : 1.0f;
                const float x = float(r.centerx() + (side ? 1 : -1) * (tw / 2 + 1.2 * u)), y = float(r.centery());
                c.polyline({{x - dir * k * .5f, y - k}, {x + dir * k * .5f, y}, {x - dir * k * .5f, y + k}}, false, sw, P.hot);
            }
        }
        text(label, size, P.hot, r.centerx(), r.centery(), Anchor::Center, room);
    }
    void button(const Rect& r, const std::string& label, bool active, Color on = GREEN, bool filled = false, float cap = 0) {
        (void)filled;
        lamp(r, label, active, on, button_units(r, label, cap));
    }
    void indicator(const Rect& r, const std::string& label, bool active, Color on = GREEN, float cap = 0) {
        lamp(r, label, active, on, button_units(r, label, cap));
    }
    void control(const Rect& r, const std::string& label, bool active, Color on = GREEN, bool filled = false) {
        button(r, label, active, on, filled);
    }
    /// A readout tile: the DIM caption top left over an L-shaped rule, the value below it; a caution or warning
    /// value is HOT inside a double border with its outlined mark (the warning's inner border blinks at 1 Hz).
    void metric(const Rect& r, const std::string& label, const std::string& value, Color ink, bool art,
                bool unit_split = true, bool tile = false) {
        (void)unit_split, (void)tile;
        const Rect title = Rect::f(r.x, r.y, r.w, 3.0 * u);
        if (art) {
            const Canvas::RetroRaw raw(c);
            c.fill_rect(float(r.x), float(r.y), thin(), float(r.h), P.dim);
            c.fill_rect(float(r.x), float(r.bottom()) - thin(), float(r.w), thin(), P.dim);
            const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, title, title, label});
            text(label, 2.4f, P.dim, r.x + 1.0 * u, r.y + 1.6 * u, Anchor::MidLeft, r.w - 1.6 * u);
            return;
        }
        const bool caution = ink == AMBER, warning = ink == RED;
        double right = r.w - 1.6 * u;
        if (caution || warning) {
            outline(c, r, std::max(1.0f, float(int(.16 * u + .5))), P.hot);
            const double inset = .45 * u;
            if (!(warning && std::fmod(now, 1.0) >= .5)) outline(c, r.inflate(-2 * inset, -2 * inset), thin(), P.hot);
            const double mark = 1.5 * u;
            theme::caution_mark(c, r.right() - mark - 1.0 * u, r.y + (r.h + 3.0 * u) / 2, mark, warning, P.hot);
            right -= mark + 1.0 * u;
        }
        number(value, r.h >= 9.5 * u ? 5.0f : 4.2f, caution || warning ? P.hot : ink, r.x + 1.0 * u, r.y + (r.h + 3.0 * u) / 2,
               right);
    }
    /// A live number in a fixed field, left-aligned, never shortened with "...": sized for the widest value the
    /// field can show, floored at 2.8u; then it loses its decimals, then its unit goes on a second line.
    void number(const std::string& raw, float size, Color ink, double x, double cy, double room) {
        const std::string value = raw;
        std::string unit;
        if (const auto sp = value.find_last_of(' '); sp != std::string::npos) {
            const std::string tail = value.substr(sp + 1);
            if (!tail.empty() && tail.find_first_of("0123456789") == std::string::npos) unit = tail;
        }
        const Canvas::NoTracking untracked(c);
        const std::string widest = "-8888.8" + (unit.empty() ? std::string() : " " + unit);
        const float floor_units = 2.8f;
        float units = size;
        while (units > floor_units && width(widest, units) > room) units = std::max(floor_units, units - .05f);
        std::string shown = value;
        while (units > floor_units && width(shown, units) > room) units = std::max(floor_units, units - .05f);
        if (width(shown, units) > room) {  // drop the decimals of every number in it
            std::string whole;
            for (size_t i = 0; i < shown.size(); ++i) {
                if (shown[i] == '.' && i + 1 < shown.size() && std::isdigit(static_cast<unsigned char>(shown[i + 1]))) {
                    while (i + 1 < shown.size() && std::isdigit(static_cast<unsigned char>(shown[i + 1]))) ++i;
                    continue;
                }
                whole += shown[i];
            }
            shown = whole;
        }
        if (width(shown, units) > room && !unit.empty()) {
            const std::string figures = shown.substr(0, shown.size() - unit.size() - 1);
            text(figures, units, ink, x, cy - 1.0 * u, Anchor::MidLeft, room);
            text(unit, 2.3f, ink, x, cy + .45 * units * u + .4 * u, Anchor::MidLeft, room);
            return;
        }
        text(shown, units, ink, x, cy, Anchor::MidLeft, room);
    }
    /// A bar as lettering, "[||||....]": the brackets and a dot per cell are art, a stroke per filled cell is live.
    void bar(const Rect& r, double fraction, Color ink, bool art = false) {
        if (r.w < 4 * u || r.h <= 0) return;
        const double bw = .7 * u, inner = r.w - 2 * bw;
        const int n = std::clamp(int(inner / (.95 * u)), 6, 48);
        const double cell = inner / n, cy = r.centery(), half = std::min(r.h * .42, 1.5 * u);
        if (art) {
            const float w = std::max(1.0f, float(.16 * u));
            for (int side = 0; side < 2; ++side) {
                const float x = float(side ? r.right() - .2 * u : r.x + .2 * u), dir = side ? -1.0f : 1.0f;
                c.polyline({{x + dir * float(.5 * u), float(cy - half)}, {x, float(cy - half)}, {x, float(cy + half)},
                            {x + dir * float(.5 * u), float(cy + half)}}, false, w, P.ink);
            }
            const float d = std::max(2.0f, float(.2 * u));
            const Canvas::RetroRaw raw(c);
            for (int i = 0; i < n; ++i)
                c.fill_rect(float(r.x + bw + (i + .5) * cell - d / 2), float(cy + half - d), d, d, P.dim);
            return;
        }
        const int lit = int(std::lround(std::clamp(fraction, 0.0, 1.0) * n));
        const float w = std::max(2.0f, float(.22 * u));
        const Color stroke = ink == AMBER || ink == RED ? P.hot : ink;
        const Canvas::RetroRaw raw(c);
        for (int i = 0; i < lit; ++i) {
            const double x = r.x + bw + (i + .5) * cell;
            c.fill_rect(float(x - cell * .45), float(cy - half), float(cell * .9), float(2 * half), P.bg);
            c.fill_rect(float(x - w / 2), float(cy - half), w, float(2 * half), stroke);
        }
    }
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
        p.control(Rect::f(r.x + i * r.w / 3.0, r.y, r.w / 3.0 - .6 * p.u, r.h), labels[i], i == shown, GREEN);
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
/// The waiting / link screens (LINK SEARCH, LINK LOST, NOT IN FLIGHT, the simulator's search): the code rain's.
bool rain_screen(const Snapshot& s) { return shows_waiting_screen(s) && !tracking_shown(s); }
}  // namespace

// ============================================================================================ the shared painter
void RetroPainter::frame(Canvas& c, const Rect& r, const std::string& title) { Mat(c, pal_, now_).group(r, title); }

void RetroPainter::text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a, double room) {
    if (s.empty()) return;
    Mat(c, pal_, now_, cover_text).text(s, readable_units(units), color, x, y, a, room > 0 ? room : 1e9);
}

int RetroPainter::measure(Canvas& c, const std::string& s, float units) {
    const Canvas::NoTracking untracked(c);
    return c.text_width(c.font(readable_units(units)), upper(s));
}

float RetroPainter::lamp_units(Canvas& c, const Rect& r, const std::string& legend) {
    float base = std::min(legend_base > 0 ? legend_base : 1.9f, float(r.h / c.u * .44));
    return fitted_units(*this, c, legend, base, r.w - 1.0 * c.u);
}

void RetroPainter::lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    Mat m(c, pal_, now_);
    float units = lamp_units(c, r, legend);
    if (legend_units > 0) units = std::min(units, legend_units);
    const float size = readable_units(units);
    if (art) m.lamp(r, legend, false, GREEN, size);
    else if (lit != Lamp::Off) m.lamp(r, legend, true, lit == Lamp::Amber ? AMBER : lit == Lamp::Red ? RED : GREEN, size);
}

void RetroPainter::lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art) {
    const double u = c.u;
    const Mat m(c, pal_, now_);
    const Rect track = Rect::f(r.centerx() - 1.1 * u, r.y + .5 * u, 2.2 * u, r.h - 1.0 * u);
    if (art) {
        outline(c, track, m.thin(), pal_.dim);
        return;
    }
    if (!on) return;  // unknown: no knob, never a guessed position
    const double ky = *on ? track.y + .7 * u : track.bottom() - .7 * u, rx = 1.8 * u, ry = .95 * u;
    std::vector<Pt> ring;
    for (int i = 0; i < 20; ++i)
        ring.push_back({float(track.centerx() + rx * std::cos(2 * M_PI * i / 20)), float(ky + ry * std::sin(2 * M_PI * i / 20))});
    c.polygon(ring, pal_.bg, false);
    c.polyline(ring, true, *on && fitted ? std::max(2.0f, float(.2 * u)) : m.thin() + 1,
               !fitted ? pal_.dim : *on ? pal_.hot : pal_.ink);
}

void RetroPainter::readout(Canvas& c, const Rect& r, const std::string&, const std::string& text, bool art) {
    if (art) {  // an underline with a short rise at its left end
        const Mat m(c, pal_, now_);
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(r.x), float(r.bottom()) - m.thin(), float(r.w), m.thin(), pal_.dim);
        c.fill_rect(float(r.x), float(r.bottom() - .9 * c.u), m.thin(), float(.9 * c.u), pal_.dim);
        return;
    }
    this->text(c, text, float(r.h / c.u * .6), pal_.value, r.right() - .8 * c.u, r.centery(), Anchor::MidRight, r.w - 1.6 * c.u);
}

void RetroPainter::keycap(Canvas& c, const Rect& r, const std::string& key) {
    if (c.main_of_two) return;  // D-007: nothing on the main screen of two displays is pressed (no key hints)
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, key});
    outline(c, r, Mat(c, pal_).thin(), pal_.faint);
    text(c, key, float(r.h / c.u * .55), pal_.dim, r.centerx(), r.centery(), Anchor::Center, r.w - .6 * c.u);
}

void RetroPainter::bar(Canvas& c, const Rect& r, double fraction, bool art) { Mat(c, pal_, now_).bar(r, fraction, pal_.value, art); }

void RetroPainter::guard(Canvas& c, const Rect& r, bool open) {
    const double u = c.u;
    const Mat m(c, pal_, now_);
    if (open) {  // raised: its frame and hinge stay visible round the button
        outline(c, r.inflate(.6 * u, .6 * u), std::max(2.0f, float(.2 * u)), pal_.value);
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(r.x - .3 * u), float(r.y - .9 * u), float(r.w + .6 * u), std::max(2.0f, float(.2 * u)), pal_.value);
        return;
    }
    // Closed: a hatched rim of ticks between two thin boxes.
    const double band = std::min(1.2 * u, std::min(r.w, r.h) * .2);
    outline(c, r, m.thin(), pal_.ink);
    outline(c, r.inflate(-2 * band, -2 * band), m.thin(), pal_.ink);
    const double step = 1.5 * u;
    const float w = m.thin();
    for (double x = r.x + band * .5; x + band < r.right(); x += step) {
        c.line({float(x), float(r.y + band)}, {float(x + band), float(r.y)}, w, pal_.ink);
        c.line({float(x), float(r.bottom())}, {float(x + band), float(r.bottom() - band)}, w, pal_.ink);
    }
    for (double y = r.y + band + step * .5; y + band < r.bottom() - band; y += step) {
        c.line({float(r.x), float(y + band)}, {float(r.x + band), float(y)}, w, pal_.ink);
        c.line({float(r.right() - band), float(y + band)}, {float(r.right()), float(y)}, w, pal_.ink);
    }
}

void RetroPainter::veil(Canvas& c, const Rect& r) {
    // A control that cannot act now: a sparse FAINT hatch across it (no grey film: nothing is filled).
    const double u = c.u, step = 1.8 * u;
    const Rect previous = c.clip();
    c.set_clip(previous.w > 0 ? r.clip(previous) : r);
    for (double x = r.x - r.h; x < r.right(); x += step)
        c.line({float(x), float(r.bottom())}, {float(x + r.h), float(r.y)}, 1.0f, pal_.faint);
    c.set_clip(previous);
}

void RetroPainter::feedback(Canvas& c, const Rect& r, CockpitInput::Feedback f, double now) {
    if (f == CockpitInput::Feedback::None) return;
    const double u = c.u;
    if (f == CockpitInput::Feedback::Rejected) {
        if (std::fmod(now, .4) < .25) outline(c, r.inflate(.7 * u, .7 * u), std::max(2.0f, float(.32 * u)), pal_.hot);
        return;
    }
    outline(c, r.inflate(.5 * u, .5 * u), std::max(2.0f, float(.2 * u)), pal_.value);
}

// ============================================================================================ the skin
RetroSkin::RetroSkin(Display& display, RetroVariant variant)
    : d_(display), variant_(variant), pal_(retro_palette(variant)), net_(display.config().krpc.address) {}
RetroSkin::~RetroSkin() {
    gpu::destroy(panel_);
    gpu::destroy(overlay_);
    gpu::destroy(atlas_);
}

// Glow (D2), baked once into the cached art: the art's brightness at half resolution, box-blurred twice, added
// back at about a third. Never run per frame.
void RetroSkin::bake_glow(SDL_Surface* surface) const {
    const int w = surface->w, h = surface->h, hw = w / 2, hh = h / 2;
    if (hw < 8 || hh < 8) return;
    std::vector<uint16_t> a(size_t(hw) * hh), b(a.size());
    auto* px = static_cast<uint32_t*>(surface->pixels);
    const int pitch = surface->pitch / 4;
    for (int y = 0; y < hh; ++y)
        for (int x = 0; x < hw; ++x) {
            const uint32_t* p = px + size_t(2 * y) * pitch + 2 * x;
            const int g = int((p[0] >> 8) & 255) + int((p[1] >> 8) & 255) + int((p[pitch] >> 8) & 255) +
                          int((p[pitch + 1] >> 8) & 255);
            a[size_t(y) * hw + x] = uint16_t(std::max(0, g / 4 - pal_.bg.g));
        }
    const int radius = std::max(1, int(.3 * d_.canvas().u / 2 + .5));
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < hh; ++y) {  // rows: a -> b
            int sum = 0;
            const uint16_t* row = &a[size_t(y) * hw];
            for (int x = -radius; x <= radius; ++x) sum += row[std::clamp(x, 0, hw - 1)];
            for (int x = 0; x < hw; ++x) {
                b[size_t(y) * hw + x] = uint16_t(sum / (2 * radius + 1));
                sum += row[std::min(hw - 1, x + radius + 1)] - row[std::max(0, x - radius)];
            }
        }
        for (int x = 0; x < hw; ++x) {  // columns: b -> a
            int sum = 0;
            for (int y = -radius; y <= radius; ++y) sum += b[size_t(std::clamp(y, 0, hh - 1)) * hw + x];
            for (int y = 0; y < hh; ++y) {
                a[size_t(y) * hw + x] = uint16_t(sum / (2 * radius + 1));
                sum += b[size_t(std::min(hh - 1, y + radius + 1)) * hw + x] - b[size_t(std::max(0, y - radius)) * hw + x];
            }
        }
    }
    for (int y = 0; y < 2 * hh; ++y)
        for (int x = 0; x < 2 * hw; ++x) {
            const int glow = a[size_t(y / 2) * hw + x / 2] * 2 / 5;
            if (!glow) continue;
            uint32_t& p = px[size_t(y) * pitch + x];
            const int r = int((p >> 16) & 255), g = int((p >> 8) & 255), bl = int(p & 255);
            // the INK step's own proportions (64 : 220 : 96), so the glow keeps the hue
            const int nr = std::min(255, r + glow * 64 / 220), ng = std::min(255, g + glow), nb = std::min(255, bl + glow * 96 / 220);
            p = (p & 0xff000000u) | uint32_t(std::min(nr, ng)) << 16 | uint32_t(ng) << 8 | uint32_t(std::min(nb, ng));
        }
}

void RetroSkin::build(const Snapshot& s, const std::string& key) {
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, d_.w(), d_.h(), 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) throw std::runtime_error(SDL_GetError());
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
    if (!renderer) {
        SDL_FreeSurface(surface);
        throw std::runtime_error(SDL_GetError());
    }
    try {
        std::vector<Canvas::TextRun> lettered;
        std::vector<Run> runs;
        {
            Canvas art(renderer, d_.w(), d_.h(), false, retro_font(variant_));
            art.same_screen_as(d_.canvas());
            if (!art.retro) art.retro = retro_guard(retro_skin_name(variant_));
            if (art.retro) art.retro->halo = false;
            art.track_caps = false;
            art.text_runs = &lettered;
            std::vector<Rect> keys;  // every key's and lamp's face: nothing lettered on one ever flickers
            const auto report = art.on_box;
            art.on_box = [&](const Canvas::LayoutBox& b) {
                if (b.kind == Canvas::LayoutBox::Key) keys.push_back(b.r);
                if (report) report(b);
            };
            paint(art, true, s, 0);
            art.on_box = report;
            art.text_runs = nullptr;
            art.flush();
            // The lettering glyph flicker may touch: captions, titles and static labels in plain capitals. Never a
            // key's or lamp's legend, a text with a figure in it, or a guarded action's word.
            for (const auto& t : lettered) {
                if (t.key || t.text.size() < 3 || t.r.w <= 0 || t.r.h <= 0) continue;
                bool plain = true;
                int letters = 0;
                for (const char ch : t.text) {
                    const auto uc = static_cast<unsigned char>(ch);
                    if (uc >= 0x80 || std::isdigit(uc)) plain = false;
                    if (ch >= 'A' && ch <= 'Z') ++letters;
                }
                if (!plain || letters < 3) continue;
                bool guarded = false;
                for (const Rect& k : keys) guarded = guarded || k.collides(t.r);
                size_t at = 0;
                while (at < t.text.size()) {
                    size_t end = t.text.find_first_of(" /", at);
                    if (end == std::string::npos) end = t.text.size();
                    const std::string word = t.text.substr(at, end - at);
                    for (const char* g : {"ABORT", "ARM", "ARMED", "CUT", "LOAD", "STAGE", "QUICK", "SAVE"})
                        if (word == g) guarded = true;
                    at = end + 1;
                }
                if (guarded) continue;
                Run run{t.text, t.face, t.r, t.px, t.ink, {}};
                Font& f = art.font_px(t.px);
                for (size_t i = 0; i <= t.text.size(); ++i) run.edge.push_back(art.text_width(f, t.text.substr(0, i)));
                runs.push_back(std::move(run));
            }
        }
        SDL_RenderPresent(renderer);
        if (crt) bake_glow(surface);
        SDL_Texture* t = gpu::from_surface(d_.canvas().renderer(), surface);
        if (!t) throw std::runtime_error(SDL_GetError());
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
        gpu::destroy(panel_);
        panel_ = t;
        key_ = key;
        runs_ = std::move(runs);
        art_text_.clear();
        for (const auto& l : lettered) art_text_.push_back(l.r);
        ++builds;
    } catch (...) {
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
        throw;
    }
    SDL_DestroyRenderer(renderer);
    SDL_FreeSurface(surface);
}

void RetroSkin::draw(const Snapshot& s, double now) {
    Canvas& c = d_.canvas();
    TypefaceScope face(c, retro_font(variant_));
    const Canvas::NoTracking untracked(c);  // one monospaced face: no extra tracking
    const bool guard_was = c.retro.has_value();
    if (!guard_was) {
        c.retro = retro_guard(retro_skin_name(variant_));
        if (c.retro) c.retro->halo = crt;
    }
    now_ = now;
    rain_cells_ = 0;
    const std::string size = std::to_string(c.w) + ":" + std::to_string(c.h);
    std::string key = size + ":" + std::to_string(int(s.state)) + ":" + s.scene;
    if (s.state == State::Flight) {
        key += ":" + s.game;
        if (s.eva()) key += eva_card_left(s) ? ":eva-left" : ":eva";
        for (const auto& item : visible_resources(s)) key += ":" + item.first;
    }
    if (s.ship) key += ":" + s.ship->editor_mode + ":" + std::to_string(d_.config().vab.destinations.size());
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
    if (tracking_shown(s)) key += ":fleet";
    key += crt ? ":crt" : ":flat";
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
            runs_.clear(), art_text_.clear();
        }
    }
    if (panel_ && key == key_) {
        const Canvas::RetroTextures ramp(c);  // the cached art is in the ramp
        c.image(panel_, 0, 0, float(c.w), float(c.h));
        if (!failed_key_.empty()) log::info("ksphmi.skin", "art built again"), failed_key_.clear();
        if (flicker) draw_flicker(c, now);  // under everything live: a popup or a lit lamp covers it
    } else {
        c.clear(pal_.bg);
    }
    paint(c, false, s, now);
    RetroPainter painter(variant_, now);
    d_.contract_popup(c, painter, s, now);  // over any flight scene
    c.flush();
    if (!guard_was) c.retro.reset();  // Display keeps it (and its halo) for its tags and NavBall-only frames
}

void RetroSkin::paint(Canvas& c, bool art, const Snapshot& s, double now) {
    if (art) c.clear(pal_.bg);
    RetroPainter painter(variant_, now);
    // A raining screen: where this frame letters its live texts is where the next frame's rain keeps out (the texts
    // hold their places), so no glyph is cut by a text's background cover.
    struct LiveLog {
        Canvas& c;
        std::vector<Rect>& kept;
        std::vector<Rect> seen;
        bool on;
        LiveLog(Canvas& canvas, std::vector<Rect>& keep, bool enable) : c(canvas), kept(keep), on(enable && !canvas.text_log) {
            if (on) c.text_log = &seen;
        }
        ~LiveLog() {
            if (!on) return;
            c.text_log = nullptr;
            kept.swap(seen);
        }
    } live(c, live_text_, !art && rain_screen(s));
    if (!art && !rain_screen(s)) live_text_.clear();
    if (touch_panel_shown(c, s)) {  // the touch screen outside flight (facilitytouch.hpp)
        if (!art && rain_screen(s)) {
            rain(c, now);
            painter.cover_text = true;
        }
        paint_touch_panel(c, art, s, TouchPanelView{d_.facility_input(), now}, painter);
        return;
    }
    if (!art && rain_screen(s) && !bare_flight(c, s)) rain(c, now);  // behind the header's and the panels' live texts
    if (!bare_flight(c, s)) header(c, art, s, now);
    if (d_.cockpit_scene(s)) {
        paint_cockpit(c, art, s, CockpitView{d_.cockpit_input(), now}, painter);
    } else if (d_.mechjeb_scene(s)) {
        paint_mechjeb(c, art, s, MechJebView{d_.mechjeb_input(), now}, painter);
    } else if (d_.orbit_scene(s)) {
        paint_orbit_scene(c, art, s, d_, painter, [&](const Rect& r) { orbit(c, r, s); });
    } else if (d_.vessel_scene(s)) {
        const VesselStyle style{pal_.bg, pal_.ink, pal_.faint, pal_.value, pal_.dim, pal_.ink};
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

void RetroSkin::header(Canvas& c, bool art, const Snapshot& s, double now) {
    const bool rainy = !art && rain_screen(s);
    Mat p(c, pal_, now, rainy);
    const double u = c.u;
    const Rect r = Rect::f(.8 * u, .5 * u, c.w - 1.6 * u, 5.4 * u);
    // The main screen's portrait canvas (two displays) is too narrow for one row: slots A and B in the first row, C
    // and D in a second one (r2) below it.
    const bool tall = main_portrait(c);
    const Rect r2 = Rect::f(.8 * u, 6.2 * u, c.w - 1.6 * u, game_header_bottom(c) - 6.2 * u);
    if (art) {  // the header is one rule under its row, no box
        const Canvas::RetroRaw raw(c);
        c.fill_rect(float(r.x), float(r.bottom()), float(r.w), p.thin(), pal_.dim);
        return;
    }
    const double name_room = tall ? 31.5 * u : c.w * .31, where_x = tall ? 36 * u : c.w * .34,
                 where_room = tall ? c.w - 37 * u : c.w * .29;
    // The same four header slots as every skin. A: the scene indicator on INSTRUMENTS, else the vessel (ship,
    // building) name; B: body / situation; C: the game clock; D: the status lamp. The product label while waiting.
    const bool flight = s.state == State::Flight;
    const bool instruments = flight && d_.flight_scene() == FlightScene::Instruments && !c.main_of_two;
    const bool waiting = !flight && !s.ship && !find_view(s.scene);
    const std::string title = flight ? s.vessel : s.ship ? s.ship->name : find_view(s.scene) ? find_view(s.scene)->title : "";
    if (instruments)
        paint_scene_indicator(c, scene_indicator(c, retro_skin_name(variant_)),
                              SceneIndicatorStyle{pal_.bg, pal_.bg, pal_.value, pal_.ink}, scene_indicator_label(c));
    else if (waiting)
        p.text("KSP KONTROLLER / TERMINAL", 2.8f, pal_.ink, r.x + u, r.centery(), Anchor::MidLeft, name_room);
    else
        p.text(title, 3.4f, pal_.value, r.x + u, r.centery(), Anchor::MidLeft, name_room);
    const std::string where = flight     ? upper(s.body) + " \xC2\xB7 " + upper(fmt::situation(s.situation))
                              : s.ship   ? std::string(s.scene == "sph" ? "SPH" : "VAB") + " \xC2\xB7 " +
                                             editor_mode_label(s.ship->editor_mode)
                              : !waiting ? std::string("FACILITY")
                              : s.state == State::Connecting ? "LINK SEARCH" : "NOT IN FLIGHT";
    if (instruments) {
        const std::string name = upper(title);
        const double room = where_room, name_w = std::min(room * .55, double(c.text_width(c.font(2.6f), name)));
        p.text(name, 2.6f, pal_.value, where_x, r.centery(), Anchor::MidLeft, name_w);
        p.text(where, 2.6f, p.muted, where_x + name_w + 1.5 * u, r.centery(), Anchor::MidLeft, room - name_w - 1.5 * u);
    } else
        p.text(where, 2.6f, p.muted, where_x, r.centery(), Anchor::MidLeft, where_room);
    if (std::isfinite(s.ut) && s.ut > 0 && !waiting)
        p.text(fmt::clock(s.ut, d_.config().format.day_hours), 2.6f, pal_.value, tall ? 1.8 * u : c.w * .845,
               tall ? r2.centery() : r.centery(), tall ? Anchor::MidLeft : Anchor::MidRight, tall ? 40 * u : c.w * .2);
    // The shared caution order (cautions.hpp) and link vocabulary (R-007). One hue: a caution is the HOT lamp with
    // the outlined triangle, a warning the outlined square and a blinking inner border.
    const CautionFlags flags = caution_flags(s, now, caution_fuel(s, true));
    const Caution top = top_caution(flags);
    std::string status = flight ? "LIVE" : "CONNECTED";
    Color ink = GREEN;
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
    p.cover = false;  // the lamp clears its own face
    p.button(tall ? Rect::f(c.w - 31.2 * u, r2.y + .5 * u, 30 * u, 4.3 * u) : Rect::f(c.w * .86, 1.0 * u, c.w * .13 - 1.2 * u, 4.3 * u),
             status, true, ink, true);
}

void RetroSkin::orbit_style(Canvas& c, const Snapshot& s) {
    d_.orbit_well = pal_.bg;  // pin label plates
    d_.panel_titles = false;
    d_.orbit_crt = false;
    // One hue: the target and its marks one step under the vessel's, the planned orbit dashed in VALUE.
    Display::OrbitStyle style;
    style.target = pal_.dim, style.encounter = pal_.value, style.planned = pal_.value;
    style.apsis = pal_.ink, style.target_apsis = pal_.dim, style.nodes = pal_.ink;
    style.approach_vessel = pal_.value, style.approach_target = pal_.dim, style.satellite = pal_.dim;
    d_.orbit_style = style;
    // the globe turns with the game clock (one turn in six hours), not with the frame time
    const double spin = std::isfinite(s.ut) ? std::fmod(s.ut / 60.0, 360.0) : 0.0;
    d_.orbit_body = [this, &c, spin](double x, double y, double radius) {
        retro_wire_globe(c, x, y, radius, spin, 18, pal_.ink, pal_.dim, pal_.bg);
    };
    d_.orbit_label = [this, &c, &s](const std::string& value, float size, Color ink, double x, double y, Anchor a) {
        if (value == s.body) return Rect();
        const Canvas::NoTracking untracked(c);
        return c.text(value, d_.orbit_detail ? size : std::min(VALUE_FLOOR, size), ink, x, y, a);
    };
}

// The waiting / link screens: LINK STATUS, LINK SEARCH and CONNECTION as GameSkin lays them out, a wire globe with
// the sweep's dot in LINK SEARCH, the code rain behind everything (drawn by paint() before the header).
void RetroSkin::waiting(Canvas& c, bool art, const Snapshot& s, double now) {
    Mat p(c, pal_, now, !art);
    const double u = c.u;
    const bool tall = main_portrait(c);
    const WaitingPortrait P = waiting_portrait(c);
    const Rect left = tall ? P.status : Rect::f(3 * u, 11 * u, c.w * .21 - 3 * u, 60 * u);
    const Rect middle = tall ? P.search : Rect::f(c.w * .23, 11 * u, c.w * .42, 60 * u);
    const Rect right = tall ? P.connection : Rect::f(c.w * .67, 11 * u, c.w * .30 - 2 * u, 60 * u);
    const double t = tall ? 1.25 : 1.0, k = tall ? 1.4 : 1.0;
    const double cx = middle.centerx();
    const std::string hint = s.state == State::Connecting ? "Start KSP and the kRPC server (port 50000 on the PC's LAN address)"
                                                          : "Launch or switch to a vessel to see its orbit";
    const auto measure = [&](float units) {
        return [&c, units](const std::string& text) { return double(c.text_width(c.font(units), upper(text))); };
    };
    const Canvas::NoTracking untracked(c);
    const auto hint_lines = wrap_words(hint, middle.w - 6 * u, measure(float(2.6 * t)));
    const double globe_r = 7 * k * u, track_r = 9.6 * k * u;
    const double block = 2 * track_r + 3 * u + hint_lines.size() * 4 * t * u + 2 * u + 2 * 3.4 * t * u;
    const double globe_y = middle.y + 5 * u + std::max(2 * u, (middle.h - 6 * u - block) / 2) + track_r;
    if (art) {
        p.group(left, "LINK STATUS");
        p.group(middle, "LINK SEARCH");
        p.group(right, "CONNECTION");
        c.ring(float(left.centerx()), float(left.y + 16 * u), float(4 * u), float(.2 * u), pal_.ink);
        c.line({float(left.centerx() - 2 * u), float(left.y + 18 * u)},
               {float(left.centerx() + 2 * u), float(left.y + 14 * u)}, float(.2 * u), pal_.ink);
    } else {
        const double ang = waiting_sweep_angle(retro_skin_name(variant_), now);
        const std::string detail = shown_address(s.detail, {d_.config().krpc.address});
        // the globe clears its own disc and the sweep's track: the rain stays outside
        c.circle(float(cx), float(globe_y), float(track_r + 1.2 * u), pal_.bg);
        c.layout_box({Canvas::LayoutBox::Cover, Rect::f(cx - track_r - 1.2 * u, globe_y - track_r - 1.2 * u,
                                                        2 * track_r + 2.4 * u, 2 * track_r + 2.4 * u), {}, {}, ""});
        if (c.text_log) c.text_log->push_back(Rect::f(cx - track_r - u, globe_y - track_r - u, 2 * track_r + 2 * u, 2 * track_r + 2 * u));
        c.ring(float(cx), float(globe_y), float(track_r), 1, pal_.faint);
        retro_wire_globe(c, cx, globe_y, globe_r, std::fmod(now * 14.0, 360.0), 20, pal_.ink, pal_.dim, pal_.bg);
        const double dx = cx + track_r * std::cos(ang), dy = globe_y + track_r * std::sin(ang);
        c.circle(float(dx), float(dy), float(.9 * u), pal_.bg);
        c.ring(float(dx), float(dy), float(.7 * u), std::max(2.0f, float(.2 * u)), pal_.hot);
        const double room = middle.w - 6 * u;
        double y = globe_y + track_r + 4.5 * u;
        for (const auto& line : hint_lines) {
            p.text(line, float(2.6 * t), pal_.ink, cx, y, Anchor::Center, middle.w - 3 * u);
            y += 4 * t * u;
        }
        y += 2 * u;
        auto lines = wrap_words(detail, room, measure(float(2.2 * t)));
        if (lines.size() > 4) lines.resize(4);
        for (const auto& line : lines) {
            p.text(line, float(2.2 * t), p.muted, cx, y, Anchor::Center, middle.w - 3 * u);
            y += 3.4 * t * u;
        }
        // Searching is a caution in the shared vocabulary (R-007): the HOT step; NOT IN FLIGHT a plain fact.
        p.text(s.state == State::Connecting ? "WAITING FOR GAME" : "NOT IN FLIGHT", 3.8f,
               s.state == State::Connecting ? pal_.hot : pal_.ink, left.centerx(), left.y + 29 * u, Anchor::Center,
               left.w - 3 * u);
        p.text("NO FLIGHT DATA", tall ? 2.8f : 2.5f, p.muted, left.centerx(), left.y + 42 * u, Anchor::Center, left.w - 3 * u);
        p.text(net_.line(), tall ? 2.6f : 2.0f, p.muted, c.w / 2.0, tall ? P.net_y : 94 * u, Anchor::Center, c.w - 5 * u);
        p.text(std::string("KSP KONTROLLER HMI BUILD ") + build_id(), tall ? 2.6f : 1.8f, p.muted, c.w / 2.0,
               tall ? P.build_y : 98 * u, Anchor::Center, c.w - 5 * u);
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
        if (!art) {  // the tile's live half is cleared whole: its value, mark and double border sit on background
            const Rect live = Rect::f(tile.x + p.thin(), tile.y + 3.0 * u, tile.w - p.thin(), tile.h - 3.0 * u - p.thin());
            c.fill_rect(float(live.x), float(live.y), float(live.w), float(live.h), pal_.bg);
            c.layout_box({Canvas::LayoutBox::Cover, live, {}, {}, ""});
            if (c.text_log) c.text_log->push_back(tile);
        }
        p.cover = false;
        p.metric(tile, labels[i], values[i],
                 i == 0 ? (level == Level::Bad ? RED : level == Level::Warn ? AMBER : p.green) : pal_.value, art, i != 0);
        p.cover = !art;
    }
}

// ---------------------------------------------------------------------------------------------- code rain
// The glyph atlas: count() glyphs across, five rows (hot, value, ink, dim, faint), `scale` px a dot, transparent
// between the dots. Built once per scale; the rain blits cells from it 1:1.
SDL_Texture* RetroSkin::glyph_atlas(Canvas& c, int scale) {
    if (atlas_ && atlas_scale_ == scale) return atlas_;
    gpu::destroy(atlas_), atlas_ = nullptr;
    const int n = retro_glyphs::count(), gw = retro_glyphs::W * scale, gh = retro_glyphs::H * scale;
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, n * gw, 5 * gh, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) return nullptr;
    SDL_FillRect(surface, nullptr, 0);
    const Color steps[] = {pal_.hot, pal_.value, pal_.ink, pal_.dim, pal_.faint};
    for (int step = 0; step < 5; ++step) {
        const uint32_t ink = 0xff000000u | uint32_t(steps[step].r) << 16 | uint32_t(steps[step].g) << 8 | steps[step].b;
        for (int g = 0; g < n; ++g)
            for (int y = 0; y < retro_glyphs::H; ++y)
                for (int x = 0; x < retro_glyphs::W; ++x) {
                    if (!(retro_glyphs::row(g, y) & (0x10 >> x))) continue;
                    SDL_Rect dot{g * gw + x * scale, step * gh + y * scale, scale, scale};
                    SDL_FillRect(surface, &dot, ink);
                }
    }
    atlas_ = gpu::from_surface(c.renderer(), surface);
    SDL_FreeSurface(surface);
    if (atlas_) {
        SDL_SetTextureBlendMode(atlas_, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(atlas_, SDL_ScaleModeNearest);
    }
    atlas_scale_ = scale;
    return atlas_;
}

// Falling columns of our own glyphs, a function of `now` only: each column has its own speed, tail length and
// phase; the head is HOT, the tail fades VALUE, INK, DIM, FAINT; one cell in six changes its glyph a few times a
// second. Cells that would touch the cached art's lettering are skipped; live texts are drawn after it on
// background covers. At most RAIN_CELL_CAP cells are lit.
void RetroSkin::rain(Canvas& c, double now) {
    rain_cells_ = 0;
    const int scale = std::max(2, int(.32 * c.u + .5));
    SDL_Texture* atlas = glyph_atlas(c, scale);
    if (!atlas) return;
    const int gw = retro_glyphs::W * scale, gh = retro_glyphs::H * scale, cw = gw + scale, ch = gh + 2 * scale;
    const int cols = c.w / cw, rows = c.h / ch, x0 = (c.w - cols * cw) / 2 + scale / 2;
    if (cols <= 0 || rows <= 0) return;
    const int kana = retro_glyphs::katakana(), all = retro_glyphs::count();
    const Canvas::RetroTextures ramp(c);  // the atlas is in the ramp
    const int margin = scale, keep = int(1.0 * c.u);
    for (int col = 0; col < cols && rain_cells_ < RAIN_CELL_CAP; ++col) {
        const uint32_t h = mix32(uint32_t(col) * 2654435761u + 77u);
        if (h % 10 >= 7) continue;  // three columns in ten stay dark
        const double speed = 5.0 + double((h >> 4) % 90) / 10.0;  // rows a second
        const int length = 6 + int((h >> 12) % 13);
        const int cycle = rows + length + 4 + int((h >> 18) % 24);
        const double travelled = now * speed + double((h >> 24) % 97);
        const long long lap = static_cast<long long>(std::floor(travelled / cycle));
        const int head = int(travelled - double(lap) * cycle);
        for (int d = 0; d < length && rain_cells_ < RAIN_CELL_CAP; ++d) {
            const int row = head - d;
            if (row < 0 || row >= rows) continue;
            const Rect cell(x0 + col * cw, row * ch + scale, gw, gh);
            bool blocked = false;
            for (const auto* list : {&art_text_, &live_text_})
                for (const Rect& t : *list)
                    if (cell.x < t.right() + keep && cell.right() > t.x - keep && cell.y < t.bottom() + margin &&
                        cell.bottom() > t.y - margin) {
                        blocked = true;
                        break;
                    }
            if (blocked) continue;
            uint32_t g = mix32(uint32_t(col) * 7919u + uint32_t(row) * 104729u + uint32_t(lap) * 31u);
            if (g % 6 == 0)  // this cell mutates about three times a second
                g = mix32(g + uint32_t(static_cast<long long>(std::floor(now * 3.0 + double(g % 7) / 7.0))));
            const int glyph = (g >> 8) % 8 == 0 ? kana + int((g >> 12) % uint32_t(all - kana)) : int((g >> 12) % uint32_t(kana));
            const int step = d == 0 ? 0 : d <= 2 ? 1 : d < length * 45 / 100 ? 2 : d < length * 75 / 100 ? 3 : 4;
            c.blit(atlas, Rect(glyph * gw, step * gh, gw, gh), cell);
            ++rain_cells_;
        }
    }
}

// ---------------------------------------------------------------------------------------------- glyph flicker
namespace {
constexpr double FLICKER_PERIOD[] = {.37, .53, .71};
struct FlickerSlot {
    bool on = false;
    uint32_t pick = 0;
};
FlickerSlot flicker_slot(int slot, double now) {
    const double period = FLICKER_PERIOD[slot];
    const double turns = now / period;
    const long long index = static_cast<long long>(std::floor(turns));
    const uint32_t h = mix32(uint32_t(index) * 2246822519u + uint32_t(slot) * 3266489917u + 1u);
    if (h % 100 >= 55) return {};
    const double length = .08 + double((h >> 8) & 255) / 255.0 * .07;  // 80 to 150 ms
    const double start = double((h >> 16) & 255) / 255.0 * (period - length);
    const double at = (turns - double(index)) * period;
    if (at < start || at >= start + length) return {};
    return {true, mix32(h ^ 0x9e3779b9u)};
}
}  // namespace

uint64_t RetroSkin::flicker_stamp(double now) const {
    if (!flicker || runs_.empty()) return 0;
    uint64_t stamp = 0;
    for (int slot = 0; slot < 3; ++slot)
        if (const FlickerSlot f = flicker_slot(slot, now); f.on) stamp = stamp * 1000003u + f.pick + 1;
    return stamp;
}

std::vector<FlickerCell> RetroSkin::flicker_cells(double now) const {
    std::vector<FlickerCell> cells;
    if (!flicker || runs_.empty()) return cells;
    for (int slot = 0; slot < 3; ++slot) {
        const FlickerSlot f = flicker_slot(slot, now);
        if (!f.on) continue;
        const Run& run = runs_[f.pick % runs_.size()];
        std::vector<size_t> letters;
        for (size_t i = 0; i < run.text.size(); ++i)
            if (run.text[i] >= 'A' && run.text[i] <= 'Z') letters.push_back(i);
        if (letters.empty()) continue;
        const size_t index = letters[(f.pick >> 10) % letters.size()];
        FlickerCell cell;
        cell.cell = Rect(run.r.x + run.edge[index], run.r.y, run.edge[index + 1] - run.edge[index], run.r.h);
        cell.run = run.text;
        cell.index = index;
        cell.glyph = int((f.pick >> 20) % uint32_t(retro_glyphs::katakana()));
        cell.ink = run.ink;
        bool taken = false;  // two slots never share a letter
        for (const auto& other : cells) taken = taken || (other.cell.x == cell.cell.x && other.cell.y == cell.cell.y);
        if (!taken && cell.cell.w > 0) cells.push_back(std::move(cell));
    }
    return cells;
}

// The swapped glyph takes exactly the letter's cell: the cell is cleared in the background colour and the 5x7
// glyph drawn in it in whole pixels, in the letter's ink. No text is measured or moved.
void RetroSkin::draw_flicker(Canvas& c, double now) {
    const auto cells = flicker_cells(now);
    if (cells.empty()) return;
    const Canvas::RetroRaw raw(c);
    for (const auto& f : cells) {
        const Rect& r = f.cell;
        c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), pal_.bg);
        const int scale = std::max(1, std::min((r.w - 1) / retro_glyphs::W, int(r.h * .72) / retro_glyphs::H));
        const int gw = retro_glyphs::W * scale, gh = retro_glyphs::H * scale;
        const int x0 = r.x + (r.w - gw) / 2, y0 = r.y + (r.h - gh) / 2;
        for (int y = 0; y < retro_glyphs::H; ++y) {
            const uint8_t bits = retro_glyphs::row(f.glyph, y);
            for (int x = 0; x < retro_glyphs::W; ++x)
                if (bits & (0x10 >> x))
                    c.fill_rect(float(x0 + x * scale), float(y0 + y * scale), float(scale), float(scale), f.ink);
        }
    }
}

// ---------------------------------------------------------------------------------------------- CRT overlay
// Scanlines and vignette (D2) as ONE static texture per screen size, blended over the finished frame: every third
// row (more on a dense panel) darkened, the corners darkened towards the edge. Black with alpha: it adds no hue.
void RetroSkin::overlay(Canvas& c, const Rect& area) {
    if (!crt || area.w <= 0 || area.h <= 0) return;
    if (!overlay_ || overlay_w_ != c.w || overlay_h_ != c.h) {
        gpu::destroy(overlay_), overlay_ = nullptr;
        SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, c.w, c.h, 32, SDL_PIXELFORMAT_ARGB8888);
        if (!surface) return;
        const int period = std::max(3, int(.22 * c.u + .5));
        auto* px = static_cast<uint32_t*>(surface->pixels);
        const int pitch = surface->pitch / 4;
        for (int y = 0; y < c.h; ++y) {
            const double ny = (y + .5) / c.h * 2 - 1;
            const int line = y % period == period - 1 ? 46 : 0;
            for (int x = 0; x < c.w; ++x) {
                const double nx = (x + .5) / c.w * 2 - 1;
                const double edge = std::max(0.0, (nx * nx + ny * ny) / 2 - .35) / .65;  // 0 in the middle, 1 in a corner
                const int alpha = std::min(150, line + int(90 * edge * edge));
                px[size_t(y) * pitch + x] = uint32_t(alpha) << 24;
            }
        }
        overlay_ = gpu::from_surface(c.renderer(), surface);
        SDL_FreeSurface(surface);
        if (!overlay_) return;
        SDL_SetTextureBlendMode(overlay_, SDL_BLENDMODE_BLEND);
        overlay_w_ = c.w, overlay_h_ = c.h;
    }
    const Rect on = area.clip(Rect(0, 0, c.w, c.h));
    if (on.w <= 0 || on.h <= 0) return;
    const Canvas::RetroTextures ramp(c);
    c.blit(overlay_, on, on);
}

void RetroSkin::flight(Canvas& c, bool art, const Snapshot& s, double) {
    Mat p(c, pal_);
    const double u = c.u, left = c.w * .48;
    // The main screen's portrait canvas (two displays): the panels of instruments_portrait(), the same contents.
    const bool portrait = main_portrait(c);
    const InstrumentsPortrait tall = instruments_portrait(c, true);
    const Rect metrics = portrait ? tall.telemetry : Rect::f(1.1 * u, 7 * u, left - 1.1 * u, 22 * u);
    const double start = metrics.y;  // the tiles have no title row
    const double step = portrait ? (metrics.bottom() - start) / 2 : 10.7 * u;
    const double width = (metrics.w - 1.6 * u - 4 * .7 * u) / 5;
    struct Metric {
        const char* label;
        std::string value;
        Color ink;
    };
    const Metric data[] = {{"ALTITUDE", fmt::distance(s.altitude), p.green},
                           {"ORBIT SPEED", fmt::speed(s.orbital_speed), p.green},
                           {"APOAPSIS", s.eccentricity >= 1 ? "ESCAPE" : fmt::distance(s.apoapsis), p.green},
                           {"PERIAPSIS", fmt::distance(s.periapsis),  // R-001c: amber in the air, red below
                            periapsis_level(s) == Level::Bad    ? RED
                            : periapsis_level(s) == Level::Warn ? AMBER
                                                                : p.green},
                           {"VERTICAL", fmt::speed(s.vertical_speed), p.green},
                           {"SURF SPEED", fmt::speed(s.surface_speed), p.green},
                           {"INCLINATION", number(s.inclination, 2) + "\xC2\xB0", p.green},
                           {"ECCENTRICITY", number(s.eccentricity, 3), p.green},
                           {"PERIOD", s.eccentricity >= 1 ? "--" : fmt::duration(s.period), p.green},
                           {"SEMI-MAJOR", fmt::distance(s.semi_major_axis), p.green}};
    for (int i = 0; i < 10; ++i) {
        const Rect r =
            Rect::f(metrics.x + .8 * u + (i % 5) * (width + .7 * u), start + (i / 5) * step, width, step - .7 * u);
        if (!art && d_.on_tile_begin) d_.on_tile_begin(r);
        const bool caution = data[i].ink == RED || data[i].ink == AMBER;  // KSP2 keeps white for plain values
        p.metric(r, data[i].label, data[i].value, caution ? data[i].ink : p.green, art, true, true);
        if (!art && d_.on_tile_end) d_.on_tile_end(r);
    }
    const Rect res = portrait ? tall.resources : Rect::f(1.1 * u, 30 * u, left - 1.1 * u, 20 * u);
    if (art) p.group(res, "VESSEL RESOURCES");
    else d_.left_panel(res);
    const auto available = visible_resources(s);
    const int count = std::max(1, int(available.size()));
    // K1-14, K2-24: a row is at most 6u tall (one EVA PROPELLANT bar filled the whole panel), its bar centred on
    // the row like its name and value.
    const double rh = std::min(6.0 * u, (res.h - 4.7 * u) / count);
    if (!art && available.empty())
        p.text("NO RESOURCE DATA", 2.0f, p.muted, res.centerx(), res.centery(), Anchor::Center, res.w - 3 * u);
    for (size_t i = 0; i < available.size(); ++i) {
        auto r = resource(s, available[i].first.c_str());
        const double y = res.y + 4.2 * u + i * rh;
        const Rect bar = Rect::f(res.x + res.w * .32, y + rh * .26, res.w * .39, rh * .48);
        if (art) {
            p.text(available[i].second, 2.7f, WHITE, res.x + 4 * u, y + rh * .5, Anchor::MidLeft, res.w * .32 - 5 * u);
            p.bar(bar, 0, p.green, true);
        } else {
            if (d_.on_gauge) d_.on_gauge(available[i].first, bar);
            const auto fraction = r ? r->fraction() : std::nullopt;
            std::string value = "UNKNOWN";
            Color ink = p.muted;
            if (fraction) {
                ink = *fraction <= gauges::BAD_BELOW ? RED : *fraction <= gauges::WARN_BELOW ? AMBER : p.green;
                p.bar(bar, *fraction, ink);
                value = number(*r->amount) + " / " + number(*r->capacity) + "  " + number(*fraction * 100) + "%";
            } else if (r && r->capacity && *r->capacity == 0)
                value = "NOT INSTALLED";
            p.text(value, 2.4f, ink, res.right() - u, y + rh * .5, Anchor::MidRight, res.w * .26);
            // R-005: LOW / CRIT repeat the colour in words, in the bar's empty end (the fill stops at 25 %).
            if (const char* tag = resource_tag(fraction); *tag)
                p.text(tag, std::min(VALUE_FLOOR, float(bar.h / u * .95)), ink, bar.right() - .7 * u, bar.centery(),
                       Anchor::MidRight, bar.w * .6);
        }
    }
    // KSP 2 Redux sends no stage data and a kerbal on EVA has no stages: NEXT EVENTS takes the staging panel's place
    // instead of an empty table.
    // S-022: a kerbal on EVA with nothing coming up: NEXT EVENTS collapses to its title and one line, the KERBAL card
    // takes the freed left column and ORBIT the whole right-column row.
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
            const VesselStyle style{p.well, WHITE, {38, 45, 52}, p.green, p.muted, WHITE};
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
    // S-022: with the KERBAL card on the left, ORBIT spans the ORBIT | VESSEL row.
    const Rect orbit_rect = !kerbal_left ? layout.orbit
                            : portrait   ? span(layout.orbit, layout.vessel)  // the whole right column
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
        const VesselStyle style{p.well, WHITE, {38, 45, 52}, p.green, p.muted, WHITE};
        d_.vessel_contents(inside, s, style);
        const auto cells = Display::vessel_mode_cells(
            Rect::f(layout.vessel.x + u, layout.vessel.y + 4.5 * u, layout.vessel.w - 2 * u, 2.7 * u), .6 * u);
        for (int i = 0; i < VESSEL_MODES && !s.eva(); ++i)  // a kerbal has no drawing to switch
            p.control(cells[size_t(i)], vessel_mode_name(static_cast<VesselMode>(i)),
                      static_cast<int>(d_.vessel_mode()) == i, p.green);
    }
    const Rect ball = ball_rect(c, layout.navball);
    const auto globe = Navball::globe_geometry(c, ball, false, true);
    if (art) {  // the globe's outer rims (the globe's own rim is live)
        c.ring(float(globe.cx), float(globe.cy), float(globe.r + 1.6 * u), std::max(1.0f, float(.08 * u)), pal_.dim);
        c.ring(float(globe.cx), float(globe.cy), float(globe.r + .9 * u), std::max(1.0f, float(.08 * u)), pal_.faint);
    }
    const double side = std::max(7 * u, std::min(globe.cx - globe.r - 5.5 * u - layout.navball.x,
                                                 layout.navball.right() - globe.cx - globe.r - 5.5 * u));
    const char* labels[] = {"SPEED", "PITCH", "THROTTLE", "HEADING", "ROLL", "G-FORCE"};
    for (int i = 0; i < 6; ++i) {
        if (i == 2 && s.eva()) continue;  // THROTTLE
        const double x = i < 3 ? layout.navball.x + 1.4 * u : layout.navball.right() - side - 1.4 * u;
        Rect r = Rect::f(x, layout.navball.y + (8.4 + (i % 3) * 10.6) * u, side, 8.5 * u);
        std::string value = "--";
        if (s.nav) {
            const auto& n = *s.nav;
            if (i == 0) value = n.speed ? number(*n.speed, 1) + " m/s" : "--";
            if (i == 1) value = number(n.pitch, 1) + "\xC2\xB0";
            if (i == 2) value = number(n.throttle * 100) + "%";
            if (i == 3) value = number(n.heading, 1) + "\xC2\xB0";
            if (i == 4) value = number(n.roll, 1) + "\xC2\xB0";
            if (i == 5) value = number(n.g_force, 2) + " g";
        }
        p.metric(r, labels[i], value, p.green, art);
    }
    // S-011: no NODE DELTA-V / TIME TO NODE / BURN TIME windows: NEXT EVENTS shows the node (R-017); their band
    // went to the SAS / reference and SAS mode rows (instrument_buttons, about 5u each).
    if (!art) {
        // Clickable as COCKPIT's controls (R-010): instrument_buttons() places them, lit from the game's state only.
        const auto buttons = instrument_buttons(c, retro_skin_name(variant_), s.eva());
        for (int i = s.eva() ? 2 : 0; i < 5; ++i) {  // a kerbal on EVA has no SAS or RCS, only the speed modes
            const char* modes[] = {"SAS", "RCS", "ORBIT", "SURFACE", "TARGET"};
            const Ctl ctl[] = {Ctl::Sas, Ctl::Rcs, Ctl::RefOrbit, Ctl::RefSurface, Ctl::RefTarget};
            bool on = s.nav && (i == 0   ? s.nav->sas
                                : i == 1 ? s.nav->rcs
                                         : s.nav->speed_mode == (i == 2   ? "orbit"
                                                                 : i == 3 ? "surface"
                                                                          : "target"));
            p.control(instrument_face(buttons, ctl[i]), modes[i], on, p.green, i < 2);
        }
        const auto& modes = Navball::sas_modes();
        for (int i = 0; i < int(modes.size()) && !s.eva(); ++i)
            p.control(instrument_face(buttons, ctl_at(Ctl::Mode0, i)), modes[i].second,
                     s.nav && s.nav->sas && s.nav->sas_mode == modes[i].first, p.green);
        auto& n = d_.navball();
        const bool chrome = n.chrome;
        n.chrome = false;
        n.wire = Navball::Wire{pal_.bg, pal_.dim, pal_.ink, pal_.hot, pal_.ink, pal_.value, pal_.value, pal_.hot};
        try {
            n.draw(c, ball, s.nav);
        } catch (...) {
            n.chrome = chrome;
            throw;
        }
        n.chrome = chrome;
        if (!s.nav) p.text("ATTITUDE UNAVAILABLE", 2.7f, AMBER, globe.cx, globe.cy, Anchor::Center, globe.r * 1.7);
    }
}
void RetroSkin::orbit(Canvas& c, const Rect& r, const Snapshot& s) {
    Mat p(c, pal_);
    OrbitScope scope(d_);
    const DescentTitleScope title(d_, Rect::f(r.x, r.y + .2 * c.u, r.w - 1.2 * c.u, 3.4 * c.u), 3.4f, p.group_title(r, "ORBIT"));
    orbit_style(c, s);
    d_.orbit(Rect::f(r.x + .5 * c.u, r.y + 1.4 * c.u, r.w - c.u, r.h - 2.4 * c.u), s);
    p.text(s.body, VALUE_FLOOR, p.muted, r.right() - 1.6 * c.u, r.y + 5.3 * c.u, Anchor::MidRight, r.w * .7);
}
// NEXT EVENTS: what happens to the vessel next and when (apsides, node, atmosphere, surface, SOI, closest
// approach), soonest first. Replaced the altitude/speed history (user, 2026-12-01): the plot repeated the
// metric tiles and the ORBIT view, while no Stock screen showed the countdowns.
void RetroSkin::events(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Mat p(c, pal_);
    const double u = c.u;
    const double top = r.y + 5.6 * u, row = 4.0 * u;
    const int rows = std::max(1, int((r.bottom() - 1.2 * u - top) / row));
    if (art) {
        p.group(r, "NEXT EVENTS");
        for (int i = 1; i < rows; ++i) {
            const float y = float(top + i * row);
            c.line({float(r.x + u), y}, {float(r.right() - u), y}, 1, p.rail);
        }
        return;
    }
    const std::optional<double> warp = s.warp_rate ? s.warp_rate : s.cockpit ? s.cockpit->warp_rate : std::nullopt;
    if (warp && std::isfinite(*warp) && *warp > 1)
        p.text(fmt::str("WARP %.0fx", *warp), VALUE_FLOOR, AMBER, r.right() - u, r.y + 4.6 * u, Anchor::MidRight, r.w * .3);
    const std::vector<FlightEvent> list = flight_events(s);
    if (list.empty()) {
        // In the middle row, between two rails, never across one.
        p.text("NO UPCOMING EVENTS", 2.4f, p.muted, r.centerx(), top + (rows / 2 + .5) * row, Anchor::Center, r.w - 2 * u);
        return;
    }
    const double label_w = r.w * .30, time_x = r.x + r.w * .58, detail_x = r.x + r.w * .61;
    for (int i = 0; i < rows && i < int(list.size()); ++i) {
        const FlightEvent& ev = list[size_t(i)];
        const double y = top + (i + .5) * row;
        const Color ink = ev.warning ? (ev.label == "SURFACE" ? RED : AMBER) : ev.planned ? CYAN : WHITE;
        p.text(ev.planned ? ev.label + " (PLAN)" : ev.label, 2.4f, ink, r.x + 1.2 * u, y, Anchor::MidLeft, label_w);
        p.text("T-" + fmt::mmss(ev.seconds), 2.6f, p.green, time_x, y, Anchor::MidRight,
               time_x - (r.x + 1.6 * u + label_w));
        p.text(ev.detail, 2.2f, p.muted, detail_x, y, Anchor::MidLeft, r.right() - u - detail_x);
    }
}
// Left half: the stage that burns now in detail, or the next one with delta-v when the active stage has no engines
// (a decoupler stage). Right half: every other stage, one row each.
void RetroSkin::staging(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Mat p(c, pal_);
    const double u = c.u, half = r.w * .5;
    const Rect cur = Rect::f(r.x + u, r.y + 4.4 * u, half - 1.6 * u, r.h - 5.2 * u);
    const Rect oth = Rect::f(r.x + half + .6 * u, cur.y, half - 1.6 * u, cur.h);
    // S-032: the left half keeps the stage, its delta-v and burn time at VALUE 3.4u; TWR, ISP, thrust and mass moved
    // to VESSEL > VESSEL DATA > STAGE n.
    const double cell_w = cur.w * .5, cell_top = cur.y + 3.6 * u, cell_h = cur.bottom() - cell_top;
    const char* cell_labels[] = {"DELTA-V", "BURN TIME"};
    const double columns[] = {.10, .33, .60, .88};
    if (art) {
        p.group(r, "STAGING / READ ONLY");
        c.line({float(r.x + half), float(cur.y)}, {float(r.x + half), float(cur.bottom())}, 1, p.rail);
        for (int i = 0; i < 2; ++i)
            p.text(cell_labels[i], 2.2f, p.muted, cur.x + i * cell_w, cell_top + 1.2 * u, Anchor::MidLeft, cell_w - u);
        const char* labels[] = {"STG", "PARTS", "DELTA-V", "STATUS"};
        for (int i = 0; i < 4; ++i)
            p.text(labels[i], 1.6f, p.muted, oth.x + oth.w * columns[i], oth.y + 1.2 * u, Anchor::Center, oth.w * .24);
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
        p.text("--", 2.6f, p.muted, cur.x, cur.y + 1.2 * u, Anchor::MidLeft, cur.w);
    } else {
        const Stage& t = stages[burning];
        const bool active = current && t.number == *current;
        p.text(fmt::str("STAGE %d  %s", t.number, active ? "ACTIVE" : "NEXT BURN"), 2.4f, active ? p.green : WHITE, cur.x,
               cur.y + 1.2 * u, Anchor::MidLeft, cur.w);
        const std::string values[] = {opt(t.delta_v, [](double v) { return number(v) + " m/s"; }),
                                      opt(t.burn_time, [](double v) { return fmt::duration(v); })};
        for (int i = 0; i < 2; ++i)
            p.text(values[i], 3.4f, values[i] == "--" ? p.muted : p.green, cur.x + i * cell_w,
                   cell_top + std::min(cell_h * .55, 5.2 * u), Anchor::MidLeft, cell_w - u);
    }
    if (stages.size() < 2) {
        p.text(stages.empty() ? "--" : "NO LATER STAGES", 2.0f, p.muted, oth.centerx(), oth.centery() + u,
               Anchor::Center, oth.w - u);
        return;
    }
    for (size_t i = 0, row = 1; i < stages.size() && row <= 4; ++i) {
        if (i == burning) continue;
        const Stage& t = stages[i];
        const double y = oth.y + (1.2 + double(row++) * 3.4) * u;
        c.line({float(oth.x), float(y + 1.6 * u)}, {float(oth.right()), float(y + 1.6 * u)}, 1, p.rail);
        const std::string values[] = {std::to_string(t.number), t.parts ? std::to_string(*t.parts) : "--",
                                      opt(t.delta_v, [](double v) { return number(v); }), status(t)};
        const bool active = current && t.number == *current;
        for (int j = 0; j < 4; ++j)  // the stage table at LABEL 2.6u (S-032)
            p.text(values[j], 2.6f, active ? p.green : p.muted, oth.x + oth.w * columns[j], y, Anchor::Center, oth.w * .24);
    }
}
void RetroSkin::facility(Canvas& c, bool art, const Snapshot& s) {
    Mat p(c, pal_);
    const double u = c.u;
    const auto* view = find_view(s.scene);
    if (!view) return;
    // S-029: the SPACE PROGRAM strip under the title; below it the building's own data on the left and the checklist
    // cards compacted to the right half.
    // The main screen's portrait canvas (two displays): strip, data and checklist each across the width.
    const bool tall = main_portrait(c);
    const FacilityPortrait P = facility_portrait(c, 18 * u, 3 * u, (2 * 20 + 18) * u);
    const double half = (c.w - 7 * u) / 2;
    RetroPainter painter(variant_, now_);
    paint_program_strip(c, art, s, painter, tall ? P.strip : Rect::f(3 * u, 18 * u, c.w - 6 * u, 10 * u));
    paint_facility_data(c, art, s, painter, tall ? P.data : Rect::f(3 * u, 30 * u, half, 58 * u));
    if (art) {
        p.text(upper(view->title), 4.5f, WHITE, 3 * u, 12 * u, Anchor::TopLeft, c.w - 6 * u);
        for (int i = 0; i < 3; ++i) {
            const Rect r = tall ? Rect::f(P.checklist.x, P.checklist.y + i * 20 * u, P.checklist.w, 18 * u)
                                : Rect::f(4 * u + half, (30 + i * 20) * u, half, 18 * u);
            p.group(r, upper(view->cards[i].label));
            p.text(std::to_string(i + 1), 4.0f, p.green, r.x + 3 * u, r.y + 9 * u, Anchor::Center, 5 * u);
            p.text(view->cards[i].heading, 3.4f, WHITE, r.x + 8 * u, r.y + 6.5 * u, Anchor::TopLeft, r.w - 11 * u);
            p.text(view->cards[i].hint, 2.5f, p.muted, r.x + 8 * u, r.y + 12 * u, Anchor::TopLeft, r.w - 11 * u);
        }
        p.text("SCENE CONTEXT LIVE / PREPARATION CHECKLIST", 2.0f, p.muted, 3 * u, tall ? c.h - 4.4 * u : 92 * u,
               Anchor::TopLeft, c.w - 6 * u);
    }
}
void RetroSkin::editor(Canvas& c, bool art, const Snapshot& s) {
    if (!s.ship) return;
    Mat p(c, pal_);
    const double u = c.u;
    const auto page = editor_page(*s.ship);
    // The main screen's portrait canvas (two displays): below the two-row header, the two tables stacked, each
    // across the width.
    const bool tall = main_portrait(c);
    const double gap = 1.2 * u, width = (c.w - 5 * u) / 4, my = tall ? 12.6 * u : 9 * u;
    for (int i = 0; i < 4 && i < int(page.metrics.size()); ++i)
        p.metric(Rect::f(2 * u + i * (width + gap * .333), my, width, 9 * u), page.metrics[i].first,
                 page.metrics[i].second, p.green, art);
    // No BUILD / ACTIONS / CREW & CARGO strip in portrait: the touch screen's editor panel has those keys (user,
    // 2026-12-05); the tables take its room.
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
            if (selected)
                c.rounded_rect(Rect::f(r.x + .7 * u, y - .5 * u, r.w - 1.4 * u, 6.5 * u), float(.3 * u),
                               pal_.faint);
            c.line({float(r.x + u), float(y + 6.2 * u)}, {float(r.right() - u), float(y + 6.2 * u)}, 1, p.rail);
            const Color ink = row.warning ? RED : WHITE;
            p.text(row.label, 2.3f, ink, r.x + 1.3 * u, y, Anchor::TopLeft, r.w * .57);
            p.text(row.value, 2.2f,
                   row.warning            ? RED
                   : row.value == "EMPTY" ? p.muted
                                          : p.green,
                   r.right() - 1.3 * u, y, Anchor::TopRight, r.w * .38);
            p.text(row.detail, 1.7f, p.muted, r.x + 1.3 * u, y + 3.1 * u, Anchor::TopLeft, r.w - 2.6 * u);
        }
        p.text(fmt::str("PAGE %zu / %zu", slice.page + 1, slice.pages), 1.5f, p.muted, r.x + u, r.bottom() - 2.5 * u,
               Anchor::TopLeft, r.w - 2 * u);
    };
    table(page.left, page.left_title, 0);
    table(page.right, page.right_title, 1);
    if (!art && !tall) mode_strip(p, Rect::f(2 * u, 92 * u, c.w - 4 * u, 5 * u), s.ship->editor_mode);
}
void RetroSkin::construction(Canvas& c, bool art, const Snapshot& s) {
    if (!s.ship) return;
    Mat p(c, pal_);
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
    // The main screen's portrait canvas (two displays): below the two-row header, STAGES across the width on top,
    // DESTINATIONS and VEHICLE across the width below it, the basis line and the mode strip along the foot.
    const bool tall = main_portrait(c);
    const double my = tall ? 12.6 * u : 9 * u, panels_y = tall ? 23.5 * u : 20 * u;
    for (int i = 0; i < 4; ++i) {
        const Rect r = Rect::f(2 * u + i * (c.w - 4 * u) / 4, my, (c.w - 4 * u) / 4 - u, 9 * u);
        p.metric(r, labels[i], values[i], pending ? AMBER : i == 3 && margin < 0 ? RED : p.green, art);
        if (!art && d_.on_vab_panel) d_.on_vab_panel(labels[i], r);
    }
    // Portrait: no mode strip along the foot (the touch screen has the page keys), only the basis line.
    const double split = c.w * .53, foot = tall ? c.h - 5 * u : 89 * u;  // where the panels end
    const Rect vehicle = tall ? Rect::f(2 * u, foot - 33 * u, c.w - 4 * u, 33 * u) : Rect::f(split, 53 * u, c.w - split - 2 * u, 36 * u);
    const Rect destinations = tall ? Rect::f(2 * u, vehicle.y - 2 * u - 27 * u, c.w - 4 * u, 27 * u)
                                   : Rect::f(split, 20 * u, c.w - split - 2 * u, 31 * u);
    const Rect stages = tall ? Rect::f(2 * u, panels_y, c.w - 4 * u, destinations.y - 2 * u - panels_y)
                             : Rect::f(2 * u, 20 * u, split - 3 * u, 69 * u);
    if (art) {
        p.group(stages, "STAGES / MISSION DELTA-V");
        p.group(destinations, "DESTINATIONS");
        p.group(vehicle, "VEHICLE");
    } else {
        if (d_.on_vab_panel) {
            d_.on_vab_panel("stages", stages);
            d_.on_vab_panel("destinations", destinations);
            d_.on_vab_panel("vehicle", vehicle);
        }
        if (pending)
            p.text(report.empty_craft() ? "EMPTY CRAFT" : "DELTA-V COMPUTING", 2.5f, AMBER, stages.centerx(),
                   stages.y + 10 * u, Anchor::Center, stages.w - 3 * u);
        else {
            // Rows share the panel's height: as many stages as fit at 5u or more each (a 13.5u row showed 4 of an
            // 11-stage ship per page with most of the panel empty; user, 2026-11-16). Pages only when even that
            // is too few. Text shrinks with the row so number and part lines never overlap.
            const double top = 8.5 * u, bottom = stages.h - 4 * u, room = bottom - top;
            const size_t fit = std::max<size_t>(1, static_cast<size_t>(room / (5.0 * u)));
            const size_t count = report.stages.size();
            const auto slice = page_slice(count, std::min(count ? count : 1, fit), s.received);
            const size_t shown = std::max<size_t>(1, std::min(count, fit));  // same row height on every page
            // Portrait (K1-24, K2-32): rows at most 8u apart under the captions, their values at 3.2u (two stages sat ~210 px apart),
            // captions and part lines at 2.3u (~10-12 px caps on the 1680x2520 panel).
            const double pitch = std::min((tall ? 8.0 : 13.5) * u, room / static_cast<double>(shown));
            const float big = static_cast<float>(std::min(tall ? 3.2 : 2.7, .48 * pitch / u));
            const float small = static_cast<float>(std::min(tall ? 2.3 : 1.8, .32 * pitch / u));
            const char* cols[] = {"STAGE", "DELTA-V", "TWR", "BURN"};
            for (int i = 0; i < 4; ++i)
                p.text(cols[i], tall ? 2.3f : 1.6f, p.muted, stages.x + stages.w * (.11 + i * .25), stages.y + 5.4 * u,
                       Anchor::Center, stages.w * .22);
            for (size_t i = slice.begin; i < slice.end; ++i) {
                const auto& st = report.stages[i];
                const double y = stages.y + top + (i - slice.begin) * pitch + big * u * .5;
                const Color twr = twr_level(report, i, d_.config().vab.twr) == TwrLevel::Bad    ? RED
                                  : twr_level(report, i, d_.config().vab.twr) == TwrLevel::Warn ? AMBER
                                                                                                : p.green;
                const std::string cells[] = {std::to_string(st.stage), number(st.delta_v), number(st.twr, 2),
                                             number(st.burn) + " s"};
                for (int j = 0; j < 4; ++j)
                    p.text(cells[j], big, j == 2 ? twr : p.green, stages.x + stages.w * (.11 + j * .25), y,
                           Anchor::Center, stages.w * .22);
                const auto lines = stage_detail_lines(st);
                if (!lines.empty())
                    p.text(lines.front(), small, p.muted, stages.x + u, y + big * u * .62, Anchor::TopLeft, stages.w - 2 * u);
            }
            if (slice.pages > 1)
                p.text(fmt::str("STAGES PAGE %zu / %zu", slice.page + 1, slice.pages), tall ? 2.2f : 1.5f, p.muted, stages.x + u,
                       stages.bottom() - 2.5 * u, Anchor::TopLeft, stages.w - 2 * u);
        }
        const auto& ds = d_.config().vab.destinations;
        const double cellw = (destinations.w - 2 * u) / 3;
        for (size_t i = 0; i < ds.size(); ++i) {
            const auto& d = ds[i];
            const Rect r = Rect::f(destinations.x + u + (i % 3) * cellw, destinations.y + (5 + (i / 3) * 5.5) * u,
                                   cellw - .7 * u, 4.4 * u);
            const Color on = pending ? p.muted : mission.total >= d.delta_v ? p.green : RED;
            // R-005: the legend ends with the shortfall ("DUNA ORBIT 5090  -20") or, reached, a check mark in the
            // legend's ink; sized to fit the button whole (never "...").
            const ReachMark mark = reach_mark(mission.total, d.delta_v, pending);
            const std::string legend = destination_label(d.key) + " " + number(d.delta_v) +
                                       (mark.known && !mark.reach ? "  " + mark.shortfall : "");
            p.button(r, "", !pending, on);
            const Color ink = !pending ? on : p.muted;
            float size = std::min(3.0f, float(r.h / u * .68));
            const float check_h = float(std::max(.7 * size, 1.2) * u);
            const double check_room = mark.reach ? Canvas::check_mark_width(check_h) + .5 * u : 0;
            const double room = r.w - .7 * u - check_room;
            size *= float(std::min(1.0, room / std::max(1, c.text_width(c.font(size), legend))));
            while (size > .5f && c.text_width(c.font(size), legend) > room) size -= .05f;
            const double tw = c.text_width(c.font(size), legend), x = r.centerx() - (tw + check_room) / 2;
            p.text(legend, size, ink, x, r.centery(), Anchor::MidLeft, room);
            if (mark.reach) c.check_mark(float(x + tw + .5 * u), float(r.centery()), check_h, ink);
            if (dest && dest->key == d.key) {
                const Rect outline = r.inflate(.35 * u, .35 * u);
                c.polyline({{float(outline.x), float(outline.y)},
                            {float(outline.right()), float(outline.y)},
                            {float(outline.right()), float(outline.bottom())},
                            {float(outline.x), float(outline.bottom())}},
                           true, 1, WHITE);
            }
        }
        auto v = [&](const std::optional<double>& x) { return x ? number(*x, 1) : "--"; };
        const std::pair<const char*, std::string> fields[] = {
            {"MASS", v(report.mass) + " t"},
            {"DRY MASS", v(report.dry) + " t"},
            {"PARTS", report.parts ? std::to_string(*report.parts) : "--"},
            {"CREW / SEATS", (report.crew ? std::to_string(*report.crew) : "--") + " / " +
                                 (report.seats ? std::to_string(*report.seats) : "--")},
            // K1-24: money with thousands separators, as the SPACE PROGRAM strip writes FUNDS ("2,087,801")
            {"COST", report.cost ? program_value(*report.cost) : "--"},
            {"FUNDS", report.funds ? program_value(*report.funds) : "--"}};
        // Portrait (K1-24, K2-33): captions at 2.3u, 1.8u in from the frame (they sat flush with it at 1.7u).
        const double inset = tall ? 1.8 * u : u;
        for (int i = 0; i < 6; ++i) {
            const double x = vehicle.x + inset + (i % 2) * (vehicle.w - 2 * u) / 2, y = vehicle.y + (6 + (i / 2) * 9) * u;
            p.text(fields[i].first, tall ? 2.3f : 1.7f, p.muted, x, y, Anchor::TopLeft, vehicle.w * .45);
            p.text(fields[i].second, 3.1f, p.green, x, y + (tall ? 3.2 : 2.8) * u, Anchor::TopLeft, vehicle.w * .45);
        }
        // the basis line: portrait letters it at 2.2u, in line with the panels' contents (K1-24, K2-33)
        p.text(mission_basis(report, mission), tall ? 2.2f : 1.35f, p.muted, tall ? 3 * u : 2 * u, foot + u,
               Anchor::TopLeft, c.w - (tall ? 6 : 4) * u);
        if (!tall) mode_strip(p, Rect::f(2 * u, foot + 4 * u, c.w - 4 * u, 4.5 * u), "construction");
    }
}
}  // namespace ksphmi
