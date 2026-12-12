#include "buildinfo.hpp"
#include "cautions.hpp"
#include "gameskin.hpp"
#include "gputextures.hpp"
#include "scansatscene.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "audio.hpp"
#include "cockpit.hpp"
#include "facilitytouch.hpp"
#include "mechjebpage.hpp"
#include "config.hpp"
#include "display.hpp"
#include "events.hpp"
#include "fleet.hpp"
#include "fmt.hpp"
#include "log.hpp"
#include "gauges.hpp"
#include "navball.hpp"
#include "theme.hpp"
#include "resource_ui.hpp"
#include "scenes.hpp"
#include "shipreport.hpp"
#include "steampunk.hpp"
#include "tracking.hpp"

namespace ksphmi {
std::string game_skin_font(bool redux) {
    return find_app_dir() + "/assets/fonts/" + (redux ? "ChakraPetch-SemiBold.ttf" : "RobotoCondensed-SemiBold.ttf");
}
double game_header_bottom(const Canvas& c) { return 11.6 * c.u; }
WaitingPortrait waiting_portrait(const Canvas& c) {
    const double u = c.u, m = 1.4 * u, gap = 1.0 * u, top = 12.4 * u;  // instruments_portrait()'s margins
    WaitingPortrait p;
    p.search = Rect::f(m, top, c.w - 2 * m, 68 * u);
    const double half = (c.w - 2 * m - gap) / 2, y = p.search.bottom() + gap;
    p.status = Rect::f(m, y, half, 60 * u);
    p.connection = Rect::f(m + half + gap, y, c.w - 2 * m - half - gap, 60 * u);
    // under the title bar (4.1u) the bezel's 1.5u and the 1.2-scaled 24u dial; its caption 5u below the bezel
    p.dial_y = p.search.y + 5.6 * u + 25.5 * u;
    p.caption_y = p.dial_y + 25.5 * u + 4.5 * u;
    p.detail_y = p.status.bottom() + 4 * u;
    p.net_y = c.h - 7.5 * u;
    p.build_y = c.h - 3.3 * u;
    return p;
}
namespace {
constexpr Color WHITE{231, 235, 239}, GREEN{143, 232, 29}, CYAN{54, 221, 237}, AMBER{248, 199, 47}, RED{248, 85, 67};
std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
std::string number(double v, int dp = 0) { return std::isfinite(v) ? fmt::str("%.*f", dp, v) : "--"; }
Color blend(Color a, Color b, double t) {
    return {uint8_t(a.r * (1 - t) + b.r * t), uint8_t(a.g * (1 - t) + b.g * t), uint8_t(a.b * (1 - t) + b.b * t)};
}
struct Paint {
    Canvas& c;
    bool redux;
    double u;
    Color bg, well, rail, muted, green, accent;
    Paint(Canvas& c, bool r)
        : c(c),
          redux(r),
          u(c.u),
          bg(r ? Color{10, 14, 23} : Color{41, 44, 48}),
          well(r ? Color{14, 19, 29} : Color{26, 29, 30}),
          rail(r ? Color{117, 128, 157} : Color{116, 121, 127}),
          muted(r ? Color{162, 172, 199} : Color{182, 190, 193}),
          green(r ? Color{76, 248, 53} : GREEN),
          accent(r ? Color{66, 73, 155} : Color{47, 87, 100}) {}
    void text(const std::string& s, float size, Color ink, double x, double y, Anchor anchor, double room) {
        // Capitals' tracking (S-008) gives way before any letter does.
        std::optional<Canvas::NoTracking> untracked;
        if (c.text_width(c.font(size * .85f), s) > room) untracked.emplace(c);
        const int width = c.text_width(c.font(size), s);
        float fitted = size * float(std::min(1.0, std::max(1.0, room) / std::max(1, width)));
        // Glyph sizes are whole pixels: the proportional size can still overflow by a pixel or two, which used to
        // end in "..." (KSP2's "COCKPIT PAN..."). Step down a little before shortening anything.
        for (const float least = fitted * .85f; fitted > least && c.text_width(c.font(fitted), s) > room;) fitted -= .05f;
        Font& font = c.font(fitted);
        std::string value = s;
        if (c.text_width(font, value) > room) {
            const std::string suffix = "...";
            if (c.text_width(font, suffix) > room) return;
            while (!value.empty() && c.text_width(font, value + suffix) > room) {
                size_t end = value.size() - 1;
                while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) --end;
                value.resize(end);
            }
            value += suffix;
        }
        c.text(value, fitted, ink, x, y, anchor);
    }
    void gradient(const Rect& r, Color top, Color bottom) {
        for (int y = 0; y < r.h; ++y)
            c.fill_rect(float(r.x), float(r.y + y), float(r.w), 1,
                        blend(top, bottom, double(y) / std::max(1, r.h - 1)));
    }
    void box(const Rect& r, bool inset = false) {
        const float rad = float((redux ? .4 : .7) * u);
        if (!redux) {
            c.rounded_rect(r, rad, {9, 12, 16});
            c.rounded_rect(r.inflate(-.2 * u, -.2 * u), std::max(1.0f, rad - 1), {160, 166, 173});
            c.rounded_rect(r.inflate(-.45 * u, -.45 * u), std::max(1.0f, rad - 2), {72, 77, 85});
            c.rounded_rect(r.inflate(-.75 * u, -.75 * u), std::max(1.0f, rad - 3), well);
        } else {
            c.rounded_rect(r, rad, rail);
            c.rounded_rect(r.inflate(-.22 * u, -.22 * u), std::max(1.0f, rad - 1), well);
        }
        if (!redux) {
            const Color light = inset ? Color{16, 18, 20} : Color{162, 168, 174};
            c.line({float(r.x + .4 * u), float(r.y + .25 * u)}, {float(r.right() - .4 * u), float(r.y + .25 * u)}, 1,
                   light);
            c.line({float(r.x + .3 * u), float(r.bottom() - .25 * u)},
                   {float(r.right() - .3 * u), float(r.bottom() - .25 * u)}, 1, {10, 12, 15});
        }
    }
    /// Where group() letters `title` (its widest: group() may only shrink it).
    Rect group_title(const Rect& r, const std::string& title) {
        const double w = std::min(double(c.text_width(c.font(3.0f), title)), r.w - 2.3 * u);
        return Rect::f(r.x + 1.15 * u, r.y + .7 * u, w, 2.6 * u);
    }
    void group(const Rect& r, const std::string& title) {
        box(r);
        if (title.empty()) {  // no title, no bar: GLANCE's caution read across an empty bar (visual QA 2026-12-05)
            c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, ""});
            return;
        }
        const Rect bar = Rect::f(r.x + .7 * u, r.y + .7 * u, r.w - 1.4 * u, 3.4 * u);
        gradient(bar, redux ? Color{68, 76, 164} : Color{91, 96, 104}, redux ? Color{44, 49, 116} : Color{67, 72, 79});
        // The accent tab holds the title as text() letters it (3.0u, tracked capitals) clear of its 1.5u slant: it
        // was sized for 2.25u, so OPERATIONS / SPACE PROGRAM ran past the slant onto the grey bar (visual QA 2026-12-05).
        const double tab = std::min(r.w * .82, std::max(12 * u, double(c.text_width(c.font(3.0f), title)) + 2.9 * u));
        // KSP1: the title must stay on its slanted accent tab (its lower edge, 1.5u shorter, minus a margin).
        Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, bar, redux ? bar : Rect::f(bar.x, bar.y, tab - 1.0 * u, bar.h), title});
        if (!redux) {
            const double w = tab;
            c.polygon({{float(bar.x), float(bar.y)},
                       {float(bar.x + w), float(bar.y)},
                       {float(bar.x + w - 1.5 * u), float(bar.bottom())},
                       {float(bar.x), float(bar.bottom())}},
                      accent);
        }
        text(title, 3.0f, WHITE, r.x + 1.15 * u, r.y + 2.0 * u, Anchor::MidLeft, redux ? r.w - 2.3 * u : tab - 2.6 * u);
    }
    /// The size button() letters `label` at in `r` (S-009), as text() fits it.
    float button_units(const Rect& r, const std::string& label) {
        const float size = std::min(3.0f, float(r.h / u * .68));
        const double room = r.w - .7 * u;
        float fitted = size * float(std::min(1.0, std::max(1.0, room) / std::max(1, c.text_width(c.font(size), label))));
        for (const float least = fitted * .85f; fitted > least && c.text_width(c.font(fitted), label) > room;) fitted -= .05f;
        return fitted;
    }
    void button(const Rect& r, const std::string& label, bool active, Color on = GREEN, bool filled = false,
                float cap = 0) {
        Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
        c.rounded_rect(r, float(.5 * u), active ? on : rail);
        const Rect inside = r.inflate(-.22 * u, -.22 * u);
        if (redux)
            c.rounded_rect(inside, float(.3 * u), active && filled ? on : well);
        else {
            c.rounded_rect(inside, float(.3 * u), active ? on : Color{59, 64, 70});
            c.line({float(inside.x + .3 * u), float(inside.y + .3 * u)},
                   {float(inside.right() - .3 * u), float(inside.y + .3 * u)}, 1,
                   active ? Color{201, 255, 119} : Color{137, 143, 152});
        }
        const float size = std::min(3.0f, float(r.h / u * .68));
        text(label, cap > 0 ? std::min(size, cap) : size, active ? (redux && !filled ? on : Color{12, 25, 11}) : muted,
             r.centerx(), r.centery(), Anchor::Center, r.w - .7 * u);
    }
    /// D-007: a control on the main screen of two displays (no touch) as a status lamp, not a button: no raised rail,
    /// face or highlight line; unlit a recessed well in a faint rim with the muted legend, lit a flat face in `on`.
    void indicator(const Rect& r, const std::string& label, bool active, Color on = GREEN, float cap = 0) {
        if (active) c.rounded_rect(r, float(.5 * u), on);
        else {
            c.rounded_rect(r, float(.5 * u), blend(well, rail, .25));
            c.rounded_rect(r.inflate(-.15 * u, -.15 * u), float(.4 * u), blend(well, Color{0, 0, 0}, .35));
        }
        const float size = std::min(3.0f, float(r.h / u * .68));
        text(label, cap > 0 ? std::min(size, cap) : size, active ? Color{12, 25, 11} : muted, r.centerx(), r.centery(),
             Anchor::Center, r.w - .7 * u);
    }
    /// button() on one screen, indicator() on the main screen of two displays (D-007).
    void control(const Rect& r, const std::string& label, bool active, Color on = GREEN, bool filled = false) {
        if (c.main_of_two) indicator(r, label, active, on);
        else button(r, label, active, on, filled);
    }
    /// `unit_split`: KSP2 draws a short last word ("120 km") as a small cyan unit; off for words ("LINK LOST").
    /// `tile`: a flight telemetry tile, whose unitless values ("2.50°", "0.111") match the split values' size and line.
    void metric(const Rect& r, const std::string& label, const std::string& value, Color ink, bool art,
                bool unit_split = true, bool tile = false) {
        if (art) {
            box(r, true);
            Rect title = Rect::f(r.x + .3 * u, r.y + .3 * u, r.w - .6 * u, 2.7 * u);
            Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, title, title, label});
            gradient(title, redux ? Color{68, 76, 164} : Color{84, 89, 96},
                     redux ? Color{45, 51, 119} : Color{60, 65, 70});
            text(label, 2.7f, WHITE, r.centerx(), r.y + 1.85 * u, Anchor::Center, r.w - 1.0 * u);
        } else {
            if (ink == AMBER || ink == RED) {  // S-004: the title tab fills with the state colour, plus its mark
                const Rect title = Rect::f(r.x + .3 * u, r.y + .3 * u, r.w - .6 * u, 2.7 * u);
                c.fill_rect(float(title.x), float(title.y), float(title.w), float(title.h), ink);
                c.layout_box({Canvas::LayoutBox::Cover, title, {}, {}, ""});  // over the art's own title
                theme::caution_mark(c, title.x + .5 * u, title.centery(), 1.4 * u, ink == RED, theme::BAND_INK);
                // K1-33: centred like the other chips' titles while the mark keeps clear of it, else beside it
                const double half = c.text_width(c.font(2.7f), label) / 2.0, mark_right = title.x + 2.4 * u;
                const bool centred = r.centerx() - half >= mark_right + .5 * u;
                text(label, 2.7f, theme::BAND_INK, centred ? r.centerx() : r.centerx() + .9 * u, r.y + 1.85 * u,
                     Anchor::Center, r.w - 3.8 * u);
            }
            const auto split = value.find_last_of(' ');
            if (unit_split && redux && r.h >= 9.5 * u && split != std::string::npos && value.size() - split <= 5) {
                number(value.substr(0, split), 5.4f, ink, r.centerx(), r.y + 5.9 * u, r.w - 1.2 * u);
                text(value.substr(split + 1), 2.3f, CYAN, r.centerx(), r.bottom() - 1.2 * u, Anchor::Center, r.w - u);
            } else if (tile && redux && r.h >= 9.5 * u)  // K2-05: "2.50°", "0.111" on the same line and size
                number(value, 5.4f, ink, r.centerx(), r.y + 5.9 * u, r.w - 1.2 * u);
            else
                number(value, 4.5f, ink, r.centerx(), r.y + (r.h + 3.1 * u) / 2, r.w - 1.2 * u);
        }
    }
    /// A live number in a fixed field, never shortened with "...": its size is set by the widest value the field
    /// can show ("-9999.9" and the value's unit), so it holds still as digits change, floored at 2.8u; a value still
    /// too wide shrinks to that floor, then loses its decimals, then puts its unit on a second line at 2.3u.
    void number(const std::string& value, float size, Color ink, double cx, double cy, double room) {
        std::string unit;
        if (const auto sp = value.find_last_of(' '); sp != std::string::npos) {
            const std::string tail = value.substr(sp + 1);
            if (!tail.empty() && tail.find_first_of("0123456789") == std::string::npos) unit = tail;
        }
        const std::string widest = "-8888.8" + (unit.empty() ? std::string() : " " + unit);
        const float floor_units = 2.8f;
        auto width = [&](const std::string& t, float units) { return c.text_width(c.font(units), t); };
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
            c.text(figures, units, ink, cx, cy - 1.0 * u, Anchor::Center);
            c.text(unit, 2.3f, ink, cx, cy + .45 * units * u + .4 * u, Anchor::Center);
            return;
        }
        c.text(shown, units, ink, cx, cy, Anchor::Center);
    }
    void bar(const Rect& r, double fraction, Color ink) {
        c.rounded_rect(r, float(.25 * u), rail);
        c.rounded_rect(r.inflate(-.2 * u, -.2 * u), float(.2 * u), {10, 14, 18});
        Rect fill = Rect::f(r.x + .2 * u, r.y + .2 * u, std::max(0.0, r.w - .4 * u) * std::clamp(fraction, 0.0, 1.0),
                            r.h - .4 * u);
        if (fill.w > 0) {
            if (redux)
                c.rect(fill, ink);
            else
                gradient(fill, blend(ink, WHITE, .35), blend(ink, {8, 15, 8}, .2));
        }
    }
};
void resource_icon(Canvas& c, const std::string& name, double x, double y, double u) {
    if (name == "ElectricCharge") {
        c.polygon({{float(x + .5 * u), float(y - 1.2 * u)},
                   {float(x - .8 * u), float(y + .2 * u)},
                   {float(x + .05 * u), float(y + .2 * u)}},
                  AMBER);
        c.polygon({{float(x - .5 * u), float(y + 1.2 * u)},
                   {float(x + .8 * u), float(y - .2 * u)},
                   {float(x - .05 * u), float(y - .2 * u)}},
                  AMBER);
    } else if (name == "Oxidizer") {
        c.circle(float(x), float(y + .4 * u), float(.65 * u), WHITE);
        c.polygon({{float(x), float(y - 1.2 * u)},
                   {float(x - .6 * u), float(y + .3 * u)},
                   {float(x + .6 * u), float(y + .3 * u)}},
                  WHITE);
    } else if (name == "MonoPropellant") {
        for (int i = 0; i < 3; ++i)
            c.circle(float(x + (i - 1) * .7 * u), float(y + (i % 2 ? -.4 : .4) * u), float(.42 * u), WHITE);
    } else {
        c.rounded_rect(Rect::f(x - .65 * u, y - 1.0 * u, 1.3 * u, 2 * u), float(.2 * u), WHITE);
        c.rect(Rect::f(x - .4 * u, y - .65 * u, .8 * u, .5 * u), {28, 33, 38});
        c.polyline({{float(x + .65 * u), float(y - .3 * u)},
                    {float(x + 1.1 * u), float(y)},
                    {float(x + 1.1 * u), float(y + .7 * u)}},
                   false, float(.2 * u), WHITE);
    }
}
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
void bezel(Canvas& c, bool redux, double cx, double cy, double outer, double inner) {
    const std::string path = find_app_dir() + "/assets/" + (redux ? "ksp2" : "ksp1") + "/navball-bezel.bmp";
    SDL_Surface* surface = SDL_LoadBMP(path.c_str());
    if (!surface) throw std::runtime_error("game instrument art " + path + ": " + SDL_GetError());
    SDL_Texture* t = gpu::from_surface(c.renderer(), surface);
    SDL_FreeSurface(surface);
    if (!t) throw std::runtime_error(SDL_GetError());
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    constexpr int count = 160;
    std::vector<SDL_Vertex> vertices;
    std::vector<int> indices;
    for (int i = 0; i <= count; ++i) {
        const double a = i * 2 * PI / count, dx = std::cos(a), dy = std::sin(a);
        for (int k = 0; k < 2; ++k) {
            const double r = k ? inner : outer, uv = k ? .40 : .485;
            vertices.push_back({{float(cx + r * dx), float(cy + r * dy)},
                                {255, 255, 255, 255},
                                {float(.5 + uv * dx), float(.5 + uv * dy)}});
        }
        if (i < count) {
            const int j = i * 2;
            for (int index : {j, j + 2, j + 1, j + 1, j + 2, j + 3}) indices.push_back(index);
        }
    }
    c.triangles(t, vertices.data(), int(vertices.size()), indices.data(), int(indices.size()));
    c.flush();
    SDL_RenderFlush(c.renderer());
    gpu::destroy(t);
}
Rect ball_rect(const Canvas& c, const Rect& r) { return Rect(r.x, r.y, r.w, r.h - int(5 * c.u)); }
std::string context(const Snapshot& s) {
    if (s.state == State::Flight) return upper(s.body) + " / " + upper(fmt::situation(s.situation));
    if (s.state == State::NoVessel && s.ship) return (s.scene == "sph" ? "SPH / " : "VAB / ") + editor_mode_label(s.ship->editor_mode);
    if (s.state == State::NoVessel)
        if (const auto* v = find_view(s.scene)) return upper(v->title);
    return s.state == State::Connecting ? "LINK SEARCH" : "NOT IN FLIGHT";
}
void mode_strip(Paint& p, const Rect& r, const std::string& mode) {
    // S-030: three editor pages; CREW & CARGO lit on either of KSP's two screens.
    static const char* labels[] = {"BUILD", "ACTIONS", "CREW & CARGO"};
    const int shown = mode == "actions" ? 1 : mode == "crew" || mode == "cargo" ? 2 : 0;
    for (int i = 0; i < 3; ++i)
        p.control(Rect::f(r.x + i * r.w / 3.0, r.y, r.w / 3.0 - .6 * p.u, r.h), labels[i], i == shown, p.green);  // D-007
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

/// The cockpit panel with the game's own boxes, title bars, buttons and bars (KSP 1 stock grey, KSP 2 indigo).
class GameCockpitPainter : public CockpitPainter {
public:
    GameCockpitPainter(Canvas& c, bool redux) : p_(c, redux) {}
    Color ink() const override { return WHITE; }
    Color dim_ink() const override { return p_.muted; }
    Color well() const override { return p_.well; }
    Color key_fill() const override { return p_.redux ? Color{30, 36, 62} : Color{59, 64, 70}; }
    Color key_ink() const override { return Color{214, 220, 228}; }
    Color unlit_ink() const override { return p_.muted; }
    Color plan_ink() const override { return CYAN; }  // as the NEXT EVENTS "(PLAN)" rows (S-005)
    void readout(Canvas& c, const Rect& r, const std::string& pattern, const std::string& text, bool art) override {
        if (art) p_.box(r, true);
        else CockpitPainter::readout(c, r, pattern, text, art);
    }
    Color lamp_color(Lamp l) const override {
        switch (l) {
            case Lamp::Green: return p_.green;
            case Lamp::White: return p_.redux ? CYAN : WHITE;
            case Lamp::Amber: return AMBER;
            case Lamp::Red: return RED;
            default: return p_.rail;
        }
    }
    void frame(Canvas&, const Rect& r, const std::string& title) override { p_.group(r, title); }
    void text(Canvas&, const std::string& s, float units, Color color, double x, double y, Anchor a, double room) override {
        p_.text(s, readable_units(units), color, x, y, a, room > 0 ? room : 1e9);
    }
    void lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) override {
        if (c.main_of_two) {  // D-007: a status lamp on the main screen of two displays
            if (art) p_.indicator(r, legend, false, GREEN, legend_units);
            else if (lit != Lamp::Off) p_.indicator(r, legend, true, lamp_color(lit), legend_units);
            return;
        }
        if (art) p_.button(r, legend, false, GREEN, false, legend_units);
        else if (lit != Lamp::Off) p_.button(r, legend, true, lamp_color(lit), true, legend_units);
    }
    float lamp_units(Canvas&, const Rect& r, const std::string& legend) override { return p_.button_units(r, legend); }
    Color lit_ink() const override { return Color{12, 25, 11}; }
    void bar(Canvas& c, const Rect& r, double fraction, bool art) override {
        if (art) p_.bar(r, 0, p_.green);
        else if (fraction > 0) p_.bar(r, fraction, p_.green);
        (void)c;
    }

private:
    mutable Paint p_;
};
}  // namespace
GameSkin::GameSkin(Display& d, bool redux) : d_(d), redux_(redux), net_(d.config().krpc.address) {}
GameSkin::~GameSkin() { gpu::destroy(panel_); }
void GameSkin::build(const Snapshot& s, const std::string& key) {
    SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, d_.w(), d_.h(), 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface) throw std::runtime_error(SDL_GetError());
    SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(surface);
    if (!renderer) {
        SDL_FreeSurface(surface);
        throw std::runtime_error(SDL_GetError());
    }
    try {
        {
            Canvas art(renderer, d_.w(), d_.h(), false, game_skin_font(redux_));
            art.same_screen_as(d_.canvas());
            paint(art, true, s, 0);
            art.flush();
        }
        SDL_RenderPresent(renderer);
        SDL_Texture* t = gpu::from_surface(d_.canvas().renderer(), surface);
        if (!t) throw std::runtime_error(SDL_GetError());
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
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
void GameSkin::draw(const Snapshot& s, double now) {
    Canvas& c = d_.canvas();
    TypefaceScope face(c, game_skin_font(redux_));
    std::string key =
        std::to_string(c.w) + ":" + std::to_string(c.h) + ":" + std::to_string(int(s.state)) + ":" + s.scene;
    if (s.state == State::Flight) {
        key += ":" + s.game;  // KSP 2 has no staging panel
        if (s.eva()) key += eva_card_left(s) ? ":eva-left" : ":eva";  // nor a kerbal on EVA (no throttle, node, SAS)
        for (const auto& item : visible_resources(s)) key += ":" + item.first;
    }
    if (s.ship) key += ":" + s.ship->editor_mode + ":" + std::to_string(d_.config().vab.destinations.size()) +
                       (Display::has_checklist(s) ? ":checks" : "");  // the PRE-LAUNCH CHECKS frame (plugin 0.19.40.0+)
    if (d_.cockpit_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":cockpit";
    if (touch_panel_shown(c, s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":" + touch_panel_key(s);
    if (d_.mechjeb_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":mechjeb:" + d_.mechjeb_key(s);
    if (d_.orbit_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":orbit";
    if (d_.contracts_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":contracts";
    if (d_.glance_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":glance";
    if (d_.docking_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":docking";
    if (d_.vessel_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":vessel" + (s.eva() ? ":eva" : "");
    if (d_.map_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":map";
    if (d_.cameras_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":cameras";
    if (d_.scansat_scene(s)) key = std::to_string(c.w) + ":" + std::to_string(c.h) + ":scansat";
    if (s.state == State::Flight) key += ":tabs" + std::to_string(c.scene_mask);  // SCANSAT's tab comes and goes
    if (tracking_shown(s)) key += ":fleet";
    if (s.state != State::Flight && !s.ship && !find_view(s.scene) && !tracking_shown(s))
        key += WaitingGlobe::shown(s) ? ":globe" : ":text";  // the waiting screen's dial only with the game's planet
    if ((!panel_ || key != key_) && (now - failed_at_ >= 1.0 || now < failed_at_)) {
        try {
            build(s, key);
        } catch (const std::exception& e) {
            // Most likely the GPU could not allocate the screen-sized texture: never keep the previous screen's art
            // under this one; a plain background now, and another try in a second.
            failed_at_ = now;
            if (key != failed_key_)
                log::warning("ksphmi.skin", std::string(redux_ ? "ksp2" : "ksp1") + " art not built (" + e.what() +
                                                "): plain background, retrying every second");
            failed_key_ = key;
            c.flush();
            gpu::destroy(panel_), panel_ = nullptr, key_.clear();
        }
    }
    if (panel_ && key == key_) {
        c.image(panel_, 0, 0, float(c.w), float(c.h));
        if (!failed_key_.empty()) log::info("ksphmi.skin", "art built again"), failed_key_.clear();
    } else {
        c.clear(Color{18, 20, 24});
    }
    paint(c, false, s, now);
    GameCockpitPainter painter(c, redux_);
    d_.contract_popup(c, painter, s, now);  // over any flight scene
    c.flush();
}
void GameSkin::paint(Canvas& c, bool art, const Snapshot& s, double now) {
    if (art) c.clear(Paint(c, redux_).bg);
    if (touch_panel_shown(c, s)) {  // the touch screen outside flight (facilitytouch.hpp)
        GameCockpitPainter painter(c, redux_);
        paint_touch_panel(c, art, s, TouchPanelView{d_.facility_input(), now, d_.config().vab.twr}, painter);
        return;
    }
    if (!bare_flight(c, s)) header(c, art, s, now);
    if (d_.cockpit_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_cockpit(c, art, s, CockpitView{d_.cockpit_input(), now}, painter);
    } else if (d_.mechjeb_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_mechjeb(c, art, s, MechJebView{d_.mechjeb_input(), now}, painter);
    } else if (d_.orbit_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_orbit_scene(c, art, s, d_, painter, [&](const Rect& r) { orbit(c, r, s); });
    } else if (d_.vessel_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        Paint p(c, redux_);
        const VesselStyle style{p.well, WHITE, {38, 45, 52}, p.green, p.muted, WHITE};
        paint_vessel_scene(c, art, s, painter, d_.vessel_mode(), [&](const Rect& r) { d_.vessel_contents(r, s, style); }, d_.vessel_view_lamp(s));
    } else if (d_.map_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_map_scene(c, art, s, painter, &d_.map_control(), [&](const Rect& r) { return d_.map_view(r, s, now); });
    } else if (d_.docking_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_docking_scene(c, art, s, painter);
    } else if (d_.contracts_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_contracts_scene(c, art, s, painter, now, d_.contracts_page());
    } else if (d_.glance_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_glance_scene(c, art, s, painter, now);
    } else if (d_.cameras_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_cameras_scene(c, art, s, painter, art ? nullptr : d_.cameras(), now, [&](const Rect& r) { d_.camera_image(r); });
    } else if (d_.scansat_scene(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_scansat_scene(c, art, s, painter, d_.scansat_view(s, now),
                            [&](int slot, const Rect& r, const ScansatMap& m) { d_.scansat_image(slot, r, m); });
    } else if (s.state == State::Flight)
        flight(c, art, s, now);
    else if (s.state == State::NoVessel && s.scene == "vab" && s.ship) {
        if (s.ship->editor_mode == "construction")
            construction(c, art, s);
        else
            editor(c, art, s);
    } else if (tracking_shown(s)) {
        GameCockpitPainter painter(c, redux_);
        paint_tracking_station(c, art, s, painter, now, (main_portrait(c) ? 12.4 : 7.0) * c.u);  // below a two-row header
    } else if (s.state == State::NoVessel && find_view(s.scene))
        facility(c, art, s);
    else
        waiting(c, art, s, now);
}
void GameSkin::header(Canvas& c, bool art, const Snapshot& s, double now) {
    Paint p(c, redux_);
    const double u = c.u;
    const Rect r = Rect::f(.8 * u, .5 * u, c.w - 1.6 * u, 5.4 * u);
    // The main screen's portrait canvas (two displays) is too narrow for one row: slots A and B in the first row, C and
    // D in a second one (r2) below it.
    const bool tall = main_portrait(c);
    const Rect r2 = Rect::f(.8 * u, 6.2 * u, c.w - 1.6 * u, game_header_bottom(c) - 6.2 * u);
    // K1-02, K2-27 (visual QA 2026-12-06): the second row's left cell holds slot C (KSP 1's odometer in flight, the
    // game clock); without a value its frame read as a missing one, so the row's frame then only holds the status
    // button. Drawn live, as the clock comes and goes within one art.
    if (art) {
        p.box(r);
        return;
    }
    const bool in_flight = s.state == State::Flight, no_game = !in_flight && !s.ship && !find_view(s.scene);
    const bool slot_c = (!redux_ && in_flight) || (std::isfinite(s.ut) && s.ut > 0 && !no_game);
    if (tall) p.box(slot_c ? r2 : Rect::f(c.w - 32 * u, r2.y, 31.2 * u, r2.h));
    // K2-38: a long name ("RESEARCH & DEVELOPMENT") stays 4.5u clear of slot B in portrait.
    const double name_room = tall ? 31.5 * u : c.w * .31, where_x = tall ? 36 * u : c.w * .34,
                 where_room = tall ? c.w - 37 * u : c.w * .29;
    // S-010: the same four header slots as every skin. A: the scene indicator on INSTRUMENTS, else the vessel (ship,
    // building) name 3.4u; B: body / situation 2.6u (on INSTRUMENTS the vessel name leads it); C: KSP 1's altitude
    // odometer in flight, else the game clock 2.6u; D: the status button. The product label only while waiting.
    const bool flight = s.state == State::Flight;
    // The main screen of two displays has no scene indicator (the touch screen picks its scene): INSTRUMENTS letters
    // the vessel name in slot A as the other scenes do.
    const bool instruments = flight && d_.flight_scene() == FlightScene::Instruments && !c.main_of_two;
    const bool waiting = !flight && !s.ship && !find_view(s.scene);
    const Color name_ink = redux_ ? WHITE : AMBER;
    const std::string title = flight ? s.vessel : s.ship ? s.ship->name : find_view(s.scene) ? find_view(s.scene)->title : "";
    if (instruments)  // no ribbon here: the scene indicator instead
        paint_scene_indicator(c, scene_indicator(c, redux_ ? "ksp2" : "ksp1"),
                              redux_ ? SceneIndicatorStyle{Color{20, 22, 44}, Color{62, 66, 156}, WHITE, WHITE}
                                     : SceneIndicatorStyle{Color{24, 28, 30}, Color{70, 78, 84}, WHITE, WHITE},
                              scene_indicator_label(c));
    else if (waiting)
        p.text(redux_ ? "KSP KONTROLLER / REDUX" : "KSP KONTROLLER / STOCK", 2.8f, WHITE, r.x + u, r.centery(),
               Anchor::MidLeft, name_room);
    else
        p.text(upper(title), 3.4f, name_ink, r.x + u, r.centery(), Anchor::MidLeft, name_room);
    const std::string where = flight     ? upper(s.body) + " \xC2\xB7 " + upper(fmt::situation(s.situation))
                              : s.ship   ? std::string(s.scene == "sph" ? "SPH" : "VAB") + " \xC2\xB7 " +
                                             editor_mode_label(s.ship->editor_mode)  // K1-23, K2-34
                              : !waiting ? std::string("FACILITY")
                              : s.state == State::Connecting ? "LINK SEARCH" : "NOT IN FLIGHT";
    if (instruments) {
        const std::string name = upper(title);
        const double room = where_room, name_w = std::min(room * .55, double(c.text_width(c.font(2.6f), name)));
        p.text(name, 2.6f, name_ink, where_x, r.centery(), Anchor::MidLeft, name_w);
        p.text(where, 2.6f, p.muted, where_x + name_w + 1.5 * u, r.centery(), Anchor::MidLeft, room - name_w - 1.5 * u);
    } else
        p.text(where, 2.6f, p.muted, where_x, r.centery(), Anchor::MidLeft, where_room);
    if (!redux_ && flight) {
        const Rect odo = tall ? Rect::f(1.3 * u, r2.y + .6 * u, 40 * u, 4.1 * u) : Rect::f(c.w * .64, 1.1 * u, c.w * .20, 4.1 * u);
        p.box(odo, true);
        // 7 cells: the unit steps up (km, Mm, Gm) instead of pinning at 9999999 m (high orbits, SOI changes).
        const fmt::Odometer reading = fmt::odometer(s.altitude, 7);
        const std::string& value = reading.digits;
        const double cw = (odo.w - 3 * u) / 7;
        for (int i = 0; i < 7; ++i) {
            const Rect cell = Rect::f(odo.x + .5 * u + i * cw, odo.y + .4 * u, cw - .2 * u, odo.h - .8 * u);
            p.gradient(cell, {219, 224, 223}, {147, 157, 162});
            p.text(value.substr(i, 1), 3.8f, {12, 17, 20}, cell.centerx(), cell.centery(), Anchor::Center,
                   cell.w - .2 * u);
            c.line({float(cell.x), float(cell.centery())}, {float(cell.right()), float(cell.centery())}, 1,
                   {95, 107, 112});
        }
        p.text(reading.unit, 2.2f, AMBER, odo.right() - u, odo.centery(), Anchor::Center, 1.7 * u);
    } else if (std::isfinite(s.ut) && s.ut > 0 && !waiting)
        p.text(fmt::clock(s.ut, d_.config().format.day_hours), 2.6f, WHITE, tall ? 1.8 * u : c.w * .845,
               tall ? r2.centery() : r.centery(), tall ? Anchor::MidLeft : Anchor::MidRight, tall ? 40 * u : c.w * .2);
    // The shared caution order (cautions.hpp) in this skin's words, PE SURFACE red, with the count of the other
    // active cautions. LOW FUEL here is the lowest of KSP's native propellants (or LiquidFuel).
    const CautionFlags flags = caution_flags(s, now, caution_fuel(s, true));
    const Caution top = top_caution(flags);
    // The shared link vocabulary (R-007): SEARCHING amber, LINK LOST red, NO DATA 10s amber, LIVE green in flight,
    // CONNECTED green outside flight.
    std::string status = flight ? "LIVE" : "CONNECTED";
    Color ink = p.green;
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
             status, true, ink, true);
}
void GameSkin::flight(Canvas& c, bool art, const Snapshot& s, double) {
    Paint p(c, redux_);
    const double u = c.u, left = c.w * .48;
    // The main screen's portrait canvas (two displays): the panels of instruments_portrait(), the same contents.
    const bool portrait = main_portrait(c);
    const InstrumentsPortrait tall = instruments_portrait(c, true);
    const Rect metrics = portrait ? tall.telemetry : Rect::f(1.1 * u, 7 * u, left - 1.1 * u, 22 * u);
    if (art && !redux_) p.group(metrics, "FLIGHT TELEMETRY");
    if (!art && !redux_) d_.left_panel(metrics);  // KSP2's metric tiles have no title row
    const double start = redux_ ? metrics.y : metrics.y + 4.2 * u;
    const double step = portrait ? (metrics.bottom() - start) / 2 : redux_ ? 10.7 * u : 8.5 * u;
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
        p.metric(r, data[i].label, data[i].value, redux_ && !caution ? WHITE : data[i].ink, art, true, true);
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
            resource_icon(c, available[i].first, res.x + 2 * u, y + rh * .5, std::min(u, rh * .28));
            p.text(available[i].second, 2.7f, WHITE, res.x + 4 * u, y + rh * .5, Anchor::MidLeft, res.w * .32 - 5 * u);
            p.box(bar, true);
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
    const auto globe = Navball::globe_geometry(c, ball, false, redux_);
    if (art) bezel(c, redux_, globe.cx, globe.cy, globe.r + 2.3 * u, globe.r + .1 * u);
    const double side = std::max(7 * u, std::min(globe.cx - globe.r - 5.5 * u - layout.navball.x,
                                                 layout.navball.right() - globe.cx - globe.r - 5.5 * u));
    if (!redux_) {
        const double radius = globe.r + 3.7 * u;
        if (art) {
            if (!s.eva())  // the throttle scale: a kerbal on EVA has no throttle
                c.arc(float(globe.cx), float(globe.cy), float(radius), radians(130), radians(230), float(.7 * u),
                      {94, 103, 111});
            c.arc(float(globe.cx), float(globe.cy), float(radius), radians(-50), radians(50), float(.7 * u),
                  {94, 103, 111});
            for (int i = 0; i <= 5; ++i)
                for (int side : {-1, 1}) {
                    if (side < 0 && s.eva()) continue;
                    const double a = radians(side < 0 ? 130 + i * 20 : -50 + i * 20);
                    c.line({float(globe.cx + std::cos(a) * radius), float(globe.cy + std::sin(a) * radius)},
                           {float(globe.cx + std::cos(a) * (radius + u * .6)),
                            float(globe.cy + std::sin(a) * (radius + u * .6))},
                           1, WHITE);
                }
        } else if (s.nav) {
            if (std::isfinite(s.nav->throttle) && !s.nav->eva)
                c.arc(float(globe.cx), float(globe.cy), float(radius), radians(130),
                      radians(130 + 100 * std::clamp(s.nav->throttle, 0.0, 1.0)), float(.7 * u), p.green);
            if (std::isfinite(s.nav->g_force))
                c.arc(float(globe.cx), float(globe.cy), float(radius), radians(-50),
                      radians(-50 + 100 * std::clamp(s.nav->g_force / 15.0, 0.0, 1.0)), float(.7 * u),
                      s.nav->g_force >= 10  ? RED
                      : s.nav->g_force >= 5 ? AMBER
                                            : p.green);
        }
    }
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
        const auto buttons = instrument_buttons(c, redux_ ? "ksp2" : "ksp1", s.eva());
        for (int i = s.eva() ? 2 : 0; i < 5; ++i) {  // a kerbal on EVA has no SAS or RCS, only the speed modes
            const char* modes[] = {"SAS", "RCS", "ORBIT", "SURFACE", "TARGET"};
            const Ctl ctl[] = {Ctl::Sas, Ctl::Rcs, Ctl::RefOrbit, Ctl::RefSurface, Ctl::RefTarget};
            bool on = s.nav && (i == 0   ? s.nav->sas
                                : i == 1 ? s.nav->rcs
                                         : s.nav->speed_mode == (i == 2   ? "orbit"
                                                                 : i == 3 ? "surface"
                                                                          : "target"));
            p.control(instrument_face(buttons, ctl[i]), modes[i], on, i >= 2 && !redux_ ? CYAN : p.green, i < 2);
        }
        const auto& modes = Navball::sas_modes();
        for (int i = 0; i < int(modes.size()) && !s.eva(); ++i)
            p.control(instrument_face(buttons, ctl_at(Ctl::Mode0, i)), modes[i].second,
                     s.nav && s.nav->sas && s.nav->sas_mode == modes[i].first, p.green);
        auto& n = d_.navball();
        const bool chrome = n.chrome;
        n.chrome = false;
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
void GameSkin::orbit(Canvas& c, const Rect& r, const Snapshot& s) {
    Paint p(c, redux_);
    OrbitScope scope(d_);
    const DescentTitleScope title(d_, Rect::f(r.x, r.y + .7 * c.u, r.w - 1.2 * c.u, 3.4 * c.u), 3.4f,
                                  p.group_title(r, "ORBIT"));
    d_.orbit_well = p.well;  // pin label plates
    d_.panel_titles = false;
    d_.orbit_crt = false;
    // The map view's colours (KSP 1 captures, 2026-12-01): magenta target orbit and mark, encounter patches in warm
    // yellow, olive apsis pins (teal for the target's), green AN/DN, orange / magenta closest approach hourglasses.
    Display::OrbitStyle style;
    style.target = Color{214, 70, 190}, style.encounter = Color{255, 200, 72};
    style.planned = theme::MANEUVER;  // KSP's own orange post-burn patch (S-005 changes Classic / Steampunk only)
    d_.orbit_style = style;
    d_.orbit_body = [&](double x, double y, double radius) { orbit_art_.body(c, s.body, x, y, radius, false); };
    d_.orbit_label = [&](const std::string& value, float size, Color ink, double x, double y, Anchor a) {
        if (value == s.body) return Rect();
        if (ink == theme::MUTED) ink = Color{124, 134, 160};  // S-003: #7C86A0 caption, 5.1:1 on KSP2's well, 4.7:1 on KSP1's
        // R-006: the inset's values arrive at the floor; the ORBIT scene keeps its larger plot sizes (S-016).
        return c.text(value, d_.orbit_detail ? size : std::min(VALUE_FLOOR, size), ink, x, y, a);
    };
    d_.orbit(Rect::f(r.x + .5 * c.u, r.y, r.w - c.u, r.h - 1.0 * c.u), s);
    p.text(s.body, VALUE_FLOOR, redux_ ? CYAN : AMBER, r.right() - c.u, r.y + 5.3 * c.u, Anchor::MidRight, r.w * .7);
}
// NEXT EVENTS: what happens to the vessel next and when (apsides, node, atmosphere, surface, SOI, closest
// approach), soonest first. Replaced the altitude/speed history (user, 2026-12-01): the plot repeated the
// metric tiles and the ORBIT view, while no Stock screen showed the countdowns.
void GameSkin::events(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Paint p(c, redux_);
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
void GameSkin::staging(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Paint p(c, redux_);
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
void GameSkin::waiting(Canvas& c, bool art, const Snapshot& s, double now) {
    Paint p(c, redux_);
    const double u = c.u;
    // S-028: no outer TELEMETRY LINK band around the three panels (three nested title bands said nothing more):
    // the panels move up 6u.
    // The main screen's portrait canvas (two displays): LINK SEARCH across the width under the header, LINK STATUS
    // and CONNECTION side by side below it (the same 60u panels), the detail, network and build lines at the foot.
    const bool tall = main_portrait(c);
    // Visual QA 2026-12-06 (W-04, K1-01, K2-01): in portrait the panels start below the header's second row (12.4u,
    // as instruments_portrait()) with the flight panels' 1.4u margins, never on the status strip's frame.
    const WaitingPortrait P = waiting_portrait(c);
    const Rect outer = Rect::f(2 * u, 10 * u, c.w - 4 * u, 70 * u);  // where the address line is centred
    const Rect left = tall ? P.status : Rect::f(3 * u, 11 * u, c.w * .21 - 3 * u, 60 * u);
    const Rect middle = tall ? P.search : Rect::f(c.w * .23, 11 * u, c.w * .42, 60 * u);
    const Rect right = tall ? P.connection : Rect::f(c.w * .67, 11 * u, c.w * .30 - 2 * u, 60 * u);
    const double radius = tall ? 24 * u : std::min(middle.w * .39, 20 * u), k = tall ? 1.2 : 1.0;  // k: the drawing's scale
    // Portrait: the dial under the title bar, its caption below the bezel (W-01: the crosshair ran through it).
    const double cx = middle.centerx(), cy = tall ? P.dial_y : middle.y + middle.h * .51;
    // t: portrait letters the hint and the details larger on the 1680x2520 panel (K1-03, K2-44: ~11-13 px caps)
    const double t = tall ? 1.25 : 1.0;
    // The dial holds a planet only from the game's own look of Kerbin in the look cache (user, 2026-12-05), never the
    // stock illustration: without it LINK SEARCH holds a small scan ring, the hint and the link details instead.
    const bool globe = WaitingGlobe::shown(s);
    const std::string hint = s.state == State::Connecting ? "Start KSP and the kRPC server (port 50000 on the PC's LAN address)"
                                                          : "Launch or switch to a vessel to see its orbit";
    const auto measure = [&](float units) {
        return [&c, units](const std::string& t) { return double(c.text_width(c.font(units), t)); };
    };
    const auto hint_lines = wrap_words(hint, middle.w - 6 * u, measure(float(2.6 * t)));
    // The scan ring, the hint and the details centred in LINK SEARCH (room for two detail lines: the ring's track is
    // in the cached art).
    const double scan_y =
        middle.y + 4 * u +
        std::max(4 * u, (middle.h - 4 * u - (13 * u + hint_lines.size() * 4 * t * u + 2 * u + 2 * 3.4 * t * u)) / 2) + 3.5 * u;
    if (art) {
        p.group(left, "LINK STATUS");
        p.group(middle, "LINK SEARCH");
        p.group(right, "CONNECTION");
        // Neutral connection glyphs; status and endpoint remain live data.
        c.ring(float(left.centerx()), float(left.y + 16 * u), float(4 * u), float(.25 * u), WHITE);
        c.line({float(left.centerx() - 2 * u), float(left.y + 18 * u)},
               {float(left.centerx() + 2 * u), float(left.y + 14 * u)}, float(.6 * u), WHITE);
    }
    if (art && globe) {
        c.circle(float(cx), float(cy), float(radius), p.well);
        bezel(c, redux_, cx, cy, radius + 1.5 * u, radius);
        c.ring(float(cx), float(cy), float(12 * k * u), 1, p.rail);
        c.line({float(cx - radius + u), float(cy)}, {float(cx + radius - u), float(cy)}, 1, p.rail);
        // W-01: the caption never sits on the vertical crosshair. Portrait: below the bezel at 2.6u; landscape: in
        // the dial at 1.6u with a gap in the crosshair round it.
        const std::string caption = "LINK SEARCH / ILLUSTRATION";
        const float cap_units = tall ? 2.6f : 1.6f;
        const double cap_y = tall ? P.caption_y : cy + 15 * k * u, cap_h = c.font(cap_units).height();
        if (tall)
            c.line({float(cx), float(cy - radius + u)}, {float(cx), float(cy + radius - u)}, 1, p.rail);
        else {
            c.line({float(cx), float(cy - radius + u)}, {float(cx), float(cap_y - cap_h / 2 - .4 * u)}, 1, p.rail);
            if (cap_y + cap_h / 2 + .4 * u < cy + radius - u)
                c.line({float(cx), float(cap_y + cap_h / 2 + .4 * u)}, {float(cx), float(cy + radius - u)}, 1, p.rail);
        }
        p.text(caption, cap_units, p.muted, cx, cap_y, Anchor::Center, middle.w - 3 * u);
    } else if (art) {
        // the scan ring's track (its dot is live)
        c.ring(float(cx), float(scan_y), float(3.5 * u), float(std::max(1.0, .2 * u)), p.rail);
    } else {
        const double ang = waiting_sweep_angle(redux_ ? "ksp2" : "ksp1", now);  // the radar ping follows it
        const Color dot = s.state == State::Connecting ? AMBER : p.green;
        const std::string detail = shown_address(s.detail, {d_.config().krpc.address});
        if (globe) {
            waiting_globe_.draw(c, s, cx, cy, 8 * k * u, false);
            c.circle(float(cx + 12 * k * u * std::cos(ang)), float(cy + 12 * k * u * std::sin(ang)), float(.5 * k * u), dot);
        } else {
            c.circle(float(cx + 3.5 * u * std::cos(ang)), float(scan_y + 3.5 * u * std::sin(ang)), float(.7 * u), dot);
            const double room = middle.w - 6 * u;
            double y = scan_y + 9.5 * u;
            for (const auto& line : hint_lines) {
                p.text(line, float(2.6 * t), WHITE, cx, y, Anchor::Center, middle.w - 3 * u);
                y += 4 * t * u;
            }
            y += 2 * u;
            auto lines = wrap_words(detail, room, measure(float(2.2 * t)));
            if (lines.size() > 4) lines.resize(4);
            for (const auto& line : lines) {
                p.text(line, float(2.2 * t), p.muted, cx, y, Anchor::Center, middle.w - 3 * u);
                y += 3.4 * t * u;
            }
        }
        // S-028: green is kept for CONNECTED (R-007); NOT IN FLIGHT is a plain fact in white.
        p.text(s.state == State::Connecting ? "WAITING FOR GAME" : "NOT IN FLIGHT", 3.8f,
               s.state == State::Connecting ? AMBER : WHITE, left.centerx(), left.y + 29 * u, Anchor::Center,
               left.w - 3 * u);
        p.text("NO FLIGHT DATA", tall ? 2.8f : 2.5f, p.muted, left.centerx(), left.y + 42 * u, Anchor::Center, left.w - 3 * u);
        if (!globe) {
            // the details are in LINK SEARCH
        } else if (!tall) {
            p.text(detail, 2.2f, p.muted, outer.centerx(), 75 * u, Anchor::Center, outer.w - 6 * u);
        } else {
            double y = P.detail_y;
            for (const auto& line : wrap_words(detail, c.w - 10 * u, measure(float(2.2 * t)))) {
                p.text(line, float(2.2 * t), p.muted, c.w / 2.0, y, Anchor::Center, c.w - 6 * u);
                y += 3.4 * t * u;
            }
        }
        // The network and build lines keep their place above the foot; portrait letters them larger (K1-03, K2-44).
        p.text(net_.line(), tall ? 2.6f : 2.0f, p.muted, c.w / 2.0, tall ? P.net_y : 94 * u, Anchor::Center, c.w - 5 * u);
        p.text(std::string("KSP KONTROLLER HMI BUILD ") + build_id(), tall ? 2.6f : 1.8f, p.muted, c.w / 2.0,
               tall ? P.build_y : 98 * u, Anchor::Center, c.w - 5 * u);
    }
    const std::string endpoint =
        shown_address(s.server.empty() ? d_.config().krpc.address : s.server, {d_.config().krpc.address});
    const char* labels[] = {"STATUS", "GAME PC", "SOURCE"};
    // The shared link vocabulary (R-007): SEARCHING amber, LINK LOST red, CONNECTED green.
    const LinkStatus link = link_status(s, now);
    const Level level = link_status_level(link);
    const std::string values[] = {link == LinkStatus::Searching || link == LinkStatus::LinkLost
                                      ? link_status_text(link, s, 0)
                                      : std::string("CONNECTED"),
                                  endpoint, upper(d_.config().source)};
    for (int i = 0; i < 3; ++i)
        p.metric(Rect::f(right.x + u, right.y + (7 + i * 16) * u, right.w - 2 * u, 12 * u), labels[i], values[i],
                 i == 0 ? (level == Level::Bad ? RED : level == Level::Warn ? AMBER : p.green) : WHITE, art, i != 0);
}
void GameSkin::facility(Canvas& c, bool art, const Snapshot& s) {
    Paint p(c, redux_);
    const double u = c.u;
    const auto* view = find_view(s.scene);
    if (!view) return;
    // S-029: the SPACE PROGRAM strip under the title; below it the building's own data on the left and the checklist
    // cards compacted to the right half.
    // The main screen's portrait canvas (two displays): strip, data and checklist each across the width.
    const bool tall = main_portrait(c);
    const FacilityPortrait P = facility_portrait(c, 18 * u, 3 * u, (2 * 20 + 18) * u);
    const double half = (c.w - 7 * u) / 2;
    GameCockpitPainter painter(c, redux_);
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
void GameSkin::editor(Canvas& c, bool art, const Snapshot& s) {
    if (!s.ship) return;
    Paint p(c, redux_);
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
                               redux_ ? Color{25, 64, 37} : Color{35, 75, 96});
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
void GameSkin::construction(Canvas& c, bool art, const Snapshot& s) {
    if (!s.ship) return;
    Paint p(c, redux_);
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
    // The pre-launch checklist (plugin 0.19.40.0+, docs/hmi.rst "Pre-launch checklist") takes the foot of the stage
    // table's room, which has slack: portrait above DESTINATIONS, landscape at the foot of the left column.
    const bool checks = Display::has_checklist(s);
    const double checks_h = !checks ? 0 : tall ? 24 * u : 21 * u;
    const Rect stages_room = tall ? Rect::f(2 * u, panels_y, c.w - 4 * u, destinations.y - 2 * u - panels_y)
                                  : Rect::f(2 * u, 20 * u, split - 3 * u, 69 * u);
    const Rect stages = checks ? Rect::f(stages_room.x, stages_room.y, stages_room.w, stages_room.h - checks_h - 2 * u) : stages_room;
    const Rect checklist = Rect::f(stages_room.x, stages_room.bottom() - checks_h, stages_room.w, checks_h);
    if (art) {
        p.group(stages, "STAGES / MISSION DELTA-V");
        if (checks) p.group(checklist, "PRE-LAUNCH CHECKS");
        p.group(destinations, "DESTINATIONS");
        p.group(vehicle, "VEHICLE");
    } else {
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
            const Color ink = !pending ? (redux_ ? on : Color{12, 25, 11}) : p.muted;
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
            // K1-24: money with thousands separators, as the SPACE PROGRAM strip writes FUNDS ("2,087,801")
            {"COST", report.cost ? program_value(*report.cost) : "--"},
            {"FUNDS", report.funds ? program_value(*report.funds) : "--"}};
        // Portrait (K1-24, K2-33): captions at 2.3u, 1.8u in from the frame (they sat flush with it at 1.7u).
        const double inset = tall ? 1.8 * u : u;
        for (int i = 0; i < 6; ++i) {
            const double x = vehicle.x + inset + (i % 2) * (vehicle.w - 2 * u) / 2, y = vehicle.y + (6 + (i / 2) * 9) * u;
            p.text(fields[i].first, tall ? 2.3f : 1.7f, p.muted, x, y, Anchor::TopLeft, vehicle.w * .45);
            p.text(fields[i].second, 3.1f, *limited[i] && over_limit(report, limited[i]) ? RED : p.green, x,
                   y + (tall ? 3.2 : 2.8) * u, Anchor::TopLeft, vehicle.w * .45);
        }
        // the basis line: portrait letters it at 2.2u, in line with the panels' contents (K1-24, K2-33)
        p.text(mission_basis(report, mission), tall ? 2.2f : 1.35f, p.muted, tall ? 3 * u : 2 * u, foot + u,
               Anchor::TopLeft, c.w - (tall ? 6 : 4) * u);
        if (!tall) mode_strip(p, Rect::f(2 * u, foot + 4 * u, c.w - 4 * u, 4.5 * u), "construction");
    }
}
}  // namespace ksphmi
