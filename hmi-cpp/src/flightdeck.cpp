#include "flightdeck.hpp"
#include "cockpit.hpp"
#include "gputextures.hpp"
#include "apollo.hpp"
#include "config.hpp"
#include "display.hpp"
#include "fmt.hpp"
#include "cautions.hpp"
#include "events.hpp"
#include "theme.hpp"
#include "gauges.hpp"
#include "navball.hpp"
#include "resource_ui.hpp"
#include "segments.hpp"
#include "steampunk.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <utility>

namespace ksphmi {
std::string flight_deck_font() {
    static const std::string path = find_app_dir() + "/assets/fonts/BarlowCondensed-SemiBold.ttf";
    return path;
}
namespace {
constexpr Color BLACK{13, 16, 16}, WHITE{235, 236, 224}, INK{22, 24, 23}, GREEN{155, 242, 139}, DIM{119, 143, 117};
constexpr Color AMBER{246, 190, 62}, RED{246, 78, 58}, GRID{40, 51, 43};
SDL_Texture* load(Canvas& c, const char* name) {
    const std::string path = find_app_dir() + "/assets/apollo/" + name;
    SDL_Surface* s = SDL_LoadBMP(path.c_str());
    if (!s) throw std::runtime_error("Apollo asset " + path + ": " + SDL_GetError());
    SDL_Texture* t = gpu::from_surface(c.renderer(), s);
    SDL_FreeSurface(s);
    if (!t) throw std::runtime_error(SDL_GetError());
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
    return t;
}
void sliced(Canvas& c, SDL_Texture* t, const Rect& r, double corner) {
    int w, h;
    SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
    const int a = int(w * .125), b = int(h * .125);
    const int d = std::max(1, int(std::min({corner, r.w / 2.0, r.h / 2.0})));
    const int sx[] = {0, a, w - a, w}, sy[] = {0, b, h - b, h};
    const int dx[] = {r.x, r.x + d, r.right() - d, r.right()}, dy[] = {r.y, r.y + d, r.bottom() - d, r.bottom()};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x)
            c.blit(t, Rect(sx[x], sy[y], sx[x + 1] - sx[x], sy[y + 1] - sy[y]),
                   Rect(dx[x], dy[y], dx[x + 1] - dx[x], dy[y + 1] - dy[y]));
}
struct Art {
    Canvas& c;
    SDL_Texture *panel = nullptr, *module = nullptr, *ring = nullptr;
    explicit Art(Canvas& c) : c(c) {
        try {
            panel = load(c, "panel.bmp");
            module = load(c, "module.bmp");
            ring = load(c, "navball-bezel.bmp");
        } catch (...) {
            gpu::destroy(panel);
            gpu::destroy(module);
            gpu::destroy(ring);
            throw;
        }
    }
    Art(const Art&) = delete;
    Art& operator=(const Art&) = delete;
    ~Art() {
        c.flush();
        gpu::destroy(panel);
        gpu::destroy(module);
        gpu::destroy(ring);
    }
};
void text(Canvas& c, const std::string& s, float units, Color ink, double x, double y, Anchor anchor, double room) {
    const int width = c.text_width(c.font(units), s);
    units *= float(std::min(1.0, room / std::max(1, width)));
    // Capitals' tracking (S-008) and pixel sizes are not linear in the size: step down until it really fits.
    while (units > .8f && c.text_width(c.font(units), s) > room) units -= .05f;
    c.text(s, units, ink, x, y, anchor);
}
void group(Canvas& c, Art& a, const Rect& r, const char* title, bool dark = false) {
    sliced(c, dark ? a.module : a.panel, r, 2.4 * c.u);
    const Rect band = Rect::f(r.x, r.y, r.w, 3.6 * c.u);
    Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, *title ? band : Rect(), band, title});
    text(c, title, 3.2f, dark ? WHITE : INK, r.x + 2 * c.u, r.y + 1.8 * c.u, Anchor::MidLeft, r.w - 4 * c.u);
}
void glass(Canvas& c, const Rect& r) {
    c.rounded_rect(r.inflate(.25 * c.u, .25 * c.u), float(.5 * c.u), Color{75, 79, 73});
    c.rounded_rect(r, float(.3 * c.u), BLACK);
    c.fill_rect(float(r.x + .4 * c.u), float(r.y + .18 * c.u), float(r.w - .8 * c.u), float(.12 * c.u),
                Color{34, 47, 37});
}
std::string capitals(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
std::string number(double x, int decimals = 0) { return std::isfinite(x) ? fmt::str("%.*f", decimals, x) : "--"; }
// R-018: a distance in km with one decimal (the window's decimal point segment), stepping to Mm and Gm when the
// value passes 99,999.9 of a unit, like the KSP odometer. Returns the digits and the unit.
std::pair<std::string, std::string> distance_km(double m) {
    if (!std::isfinite(m)) return {"--", "km"};
    static const char* const units[] = {"km", "Mm", "Gm"};
    double v = m / 1e3;
    size_t unit = 0;
    while (std::fabs(std::round(v * 10) / 10) > 99999.9 && unit + 1 < std::size(units)) v /= 1e3, ++unit;
    std::string text = fmt::str("%.1f", v);
    if (text == "-0.0") text = "0.0";
    return {text, units[unit]};
}
void value(Canvas& c, const Rect& r, const std::string& s, const std::string& unit = "", Color color = GREEN) {
    const double u = c.u, unit_room = unit.empty() ? 0 : std::min(3.2 * u, r.w * .25);
    const double room = r.w - .8 * u - unit_room;
    std::string pattern;
    bool numeric = true;
    for (char ch : s) {
        if (ch == '.') continue;
        if (ch == ':')
            pattern += ':';
        else if (ch == ' ')
            pattern += ' ';
        else {
            pattern += '8';
            if (!(ch >= '0' && ch <= '9') && ch != '-' && ch != '+') numeric = false;
        }
    }
    if (pattern.empty()) pattern = "88";
    seg::Layout probe = seg::layout(pattern, 100);
    const float height = float(std::max(3.0, std::min((r.h - .7 * u) / 1.5, room * 100 / probe.w)));
    if (numeric) {
        seg::Layout l = seg::layout(pattern, height);
        seg::draw(c, float(r.x + .3 * u + (room - l.w) / 2), float(r.centery() - l.h / 2), l, s, color);
    } else
        text(c, s, 3, color, r.x + room / 2, r.centery(), Anchor::Center, room);
    if (!unit.empty()) text(c, unit, 1.9f, color, r.right() - .4 * u, r.centery(), Anchor::MidRight, unit_room);
}
void annulus(Canvas& c, SDL_Texture* t, double cx, double cy, double outer, double inner) {
    std::vector<SDL_Vertex> vertices;
    std::vector<int> indices;
    constexpr int n = 160;
    for (int i = 0; i <= n; ++i) {
        const double a = 2 * PI * i / n, x = std::cos(a), y = std::sin(a);
        for (int k = 0; k < 2; ++k) {
            const double r = k ? inner : outer, uv = k ? .347 : .486;
            vertices.push_back({{float(cx + r * x), float(cy + r * y)},
                                {255, 255, 255, 255},
                                {float(.5 + uv * x), float(.5 + uv * y)}});
        }
        if (i < n) {
            const int j = 2 * i;
            for (int v : {j, j + 2, j + 1, j + 1, j + 2, j + 3}) indices.push_back(v);
        }
    }
    c.triangles(t, vertices.data(), int(vertices.size()), indices.data(), int(indices.size()));
}
const Resource* resource(const Snapshot& s, const char* name) {
    if (s.systems)
        for (const auto& r : s.systems->resources)
            if (r.name == name) return &r;
    return nullptr;
}
void annunciator(Canvas& c, const Rect& r, const char* label, bool art, bool on, Color lit = GREEN) {
    if (art) glass(c, r);
    if (art || on) {
        const Rect face = r.inflate(-.5 * c.u, -.5 * c.u);
        Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
        if (on) {
            c.layout_box({Canvas::LayoutBox::Cover, face, {}, {}, ""});  // the lit face over the art's legend
            c.rounded_rect(face, float(.25 * c.u), lit);
            c.fill_rect(float(face.x + .2 * c.u), float(face.y + .2 * c.u), float(face.w - .4 * c.u), float(.25 * c.u),
                        WHITE);
        }
        // AP-03 / AP-20 (visual QA 2026-12-06): 1.8u read about 10 px on the main portrait canvas; the legend takes
        // 60 % of the lamp's height (up to the LABEL tier), still shrunk to the face's width.
        const float units = float(std::clamp(r.h / c.u * .6, 1.8, double(type_ramp::LABEL.size)));
        text(c, label, units, on ? INK : DIM, r.centerx(), r.centery(), Anchor::Center, r.w - 1.2 * c.u);
    }
}
}  // namespace
FlightDeck::~FlightDeck() = default;

void FlightDeck::draw(Canvas& c, bool art, const Snapshot& s, double now) {
    TypefaceScope font(c, flight_deck_font());
    const double u = c.u, w = c.w, left = w * .5 - 1.5 * u;
    std::unique_ptr<Art> assets;
    if (art) {
        assets = std::make_unique<Art>(c);
        sliced(c, assets->panel, Rect(0, 0, c.w, c.h), 2 * u);
    }
    // Slim continuous flight-deck header. On the main screen's portrait canvas (two displays) it takes two rows: the
    // vessel and body / situation windows (no scene indicator there), then the clock window and the four lamps.
    const bool tall = main_portrait(c);
    const InstrumentsPortrait P = instruments_portrait(c, true);
    const Rect header = Rect::f(.5 * u, .5 * u, w - u, tall ? 11.0 * u : 5.4 * u);
    // The main screen of two displays has no scene indicator (the touch screen picks its scene): the vessel window
    // starts at the left edge and takes most of the room it leaves, its name lettered from the left.
    const bool no_indicator = tall && c.main_of_two;
    const double vessel_x = no_indicator ? 1.2 : 35, vessel_w = no_indicator ? 52 : 36;
    const Rect vessel_glass = tall ? Rect::f(vessel_x * u, 1.3 * u, vessel_w * u, 3.5 * u) : Rect::f(w * .20, 1.3 * u, w * .23, 3.5 * u);
    const Rect body_glass = tall ? Rect::f((vessel_x + vessel_w + 1) * u, 1.3 * u, w - (vessel_x + vessel_w + 2.2) * u, 3.5 * u)
                                 : Rect::f(w * .44, 1.3 * u, w * .17, 3.5 * u);
    const Rect clock_glass = tall ? Rect::f(1.2 * u, 6.8 * u, 33 * u, 3.5 * u) : Rect::f(w * .62, 1.3 * u, w * .16, 3.5 * u);
    if (art) {
        sliced(c, assets->panel, header, 1.5 * u);
        // INSTRUMENTS has no ribbon: the name plate carries the scene indicator (scene_indicator(), user-facing
        // name INSTRUMENTS) instead of the skin's name.
        paint_scene_indicator(c, scene_indicator(c, "apollo"), {Color{13, 16, 16}, Color{48, 52, 52}, WHITE, GREEN},
                              scene_indicator_label(c));
        glass(c, vessel_glass);
        glass(c, body_glass);
        glass(c, clock_glass);
    } else {
        if (no_indicator)
            text(c, capitals(s.vessel), 2.6f, GREEN, vessel_glass.x + u, vessel_glass.centery() + .05 * u, Anchor::MidLeft,
                 vessel_glass.w - 2 * u);
        else
            text(c, capitals(s.vessel), 2.6f, GREEN, vessel_glass.centerx(), vessel_glass.centery() + .05 * u,
                 Anchor::Center, vessel_glass.w - 2 * u);
        text(c, capitals(s.body + " / " + fmt::situation(s.situation)), 2.4f, GREEN, body_glass.centerx(),
             body_glass.centery() + .05 * u, Anchor::Center, body_glass.w - 2 * u);
        text(c, fmt::clock(s.ut, d_.config().format.day_hours), 2.4f, GREEN, clock_glass.centerx(),
             clock_glass.centery() + .05 * u, Anchor::Center, clock_glass.w - 2 * u);
    }
    // The fourth lamp shows the top caution of the shared order (cautions.hpp), red for PE SURF, with the count of
    // the other active ones ("NO DATA +3"); unlit it reads CAUTION. The deck is drawn only in flight, so NO LINK
    // (State::Connecting) never reaches it: the waiting screen covers that state.
    const char* lamps[] = {"UPLINK", "SAS", "RCS", "CAUTION"};
    const CautionFlags flags = caution_flags(s, now, resource_fraction(s, "LiquidFuel"));
    const Caution top = top_caution(flags);
    const std::string caution =
        top == Caution::None ? std::string("CAUTION")
                             : caution_text(caution_legend(top, flags.link_lost), other_cautions(flags));
    const bool lit[] = {!stale(s, now), s.nav && s.nav->sas, s.nav && s.nav->rcs, top != Caution::None};
    for (int i = 0; i < 4; ++i) {
        if ((i == 1 || i == 2) && s.eva()) continue;  // a kerbal on EVA has no SAS or RCS
        const double lx = tall ? 36 * u : w * .79, lw = tall ? (w - 37.2 * u) / 4 : w * .205 / 4;
        const Rect r = Rect::f(lx + i * lw, tall ? 6.7 * u : 1.2 * u, lw - .55 * u, 3.7 * u);
        annunciator(c, r, i == 3 && !art ? caution.c_str() : lamps[i], art, art ? false : lit[i],
                    i < 3 ? GREEN : caution_red(top, flags.link_lost) ? RED : AMBER);
        if (!art && on_lamp && i < 3) on_lamp(lamps[i], lit[i] ? &GREEN : nullptr);
    }
    if (!art && on_lamp)
        for (Caution k : CAUTION_ORDER)
            on_lamp(caution_legend(k, flags.link_lost),
                    flags.active(k) ? caution_red(k, flags.link_lost) ? &RED : &AMBER : nullptr);
    const double gap = .8 * u, tw = ((tall ? P.telemetry.right() : left) - 1.4 * u - 4 * gap) / 5;
    const double th = tall ? (P.telemetry.h - gap) / 2 : 12.4 * u, ty = tall ? P.telemetry.y : 7 * u;
    struct Metric {
        const char* label;
        std::string digits, unit;
    };
    const Metric metrics[] = {
        {"ALTITUDE", distance_km(s.altitude).first, distance_km(s.altitude).second},
        {"ORBIT SPEED", number(s.orbital_speed, 1), "m/s"},
        {"APOAPSIS", s.eccentricity >= 1 ? "ESCAPE" : distance_km(s.apoapsis).first,
         s.eccentricity >= 1 ? "" : distance_km(s.apoapsis).second},
        {"PERIAPSIS", distance_km(s.periapsis).first, distance_km(s.periapsis).second},
        {"VERTICAL", number(s.vertical_speed, 1), "m/s"},
        {"SURF SPEED", number(s.surface_speed, 1), "m/s"},
        {"INCLINATION", number(s.inclination, 2), "deg"},
        {"ECCENTRICITY", number(s.eccentricity, 4), ""},
        {"PERIOD", s.eccentricity >= 1 ? "--" : fmt::duration(s.period, d_.config().format.day_hours), ""},
        {"SEMI-MAJOR", distance_km(s.semi_major_axis).first, distance_km(s.semi_major_axis).second}};
    for (int i = 0; i < 10; ++i) {
        const Rect r = Rect::f(1.4 * u + (i % 5) * (tw + gap), ty + (i / 5) * (th + gap), tw, th);
        const Rect read = Rect::f(r.x + .8 * u, tall ? r.bottom() - 5.6 * u : r.y + 6 * u, r.w - 1.6 * u, 5 * u);
        if (art) {
            sliced(c, assets->module, r, 1.7 * u);
            text(c, metrics[i].label, 3.0f, WHITE, r.centerx(), r.y + 2.6 * u, Anchor::Center, r.w - 2 * u);
            glass(c, read);
        } else {
            if (d_.on_tile_begin) d_.on_tile_begin(r);
            const Level pe = i == 3 ? periapsis_level(s) : Level::Normal;  // R-001c: in the air amber, below red
            value(c, read, metrics[i].digits, metrics[i].unit,
                  pe == Level::Bad ? seg::RED : pe == Level::Warn ? seg::AMBER : GREEN);
            if (d_.on_tile_end) d_.on_tile_end(r);
        }
    }
    const Rect res = tall ? P.resources : Rect::f(1.4 * u, 34 * u, left - 1.4 * u, 22 * u);
    if (art) group(c, *assets, res, "RESOURCES");
    else d_.left_panel(res);
    const char* names[] = {"LiquidFuel", "Oxidizer", "ElectricCharge", "MonoPropellant", "SolidFuel", "XenonGas"};
    const char* labels[] = {"LIQUID FUEL", "OXIDIZER", "ELECTRIC CHARGE", "MONOPROPELLANT", "SOLID FUEL", "XENON GAS"};
    // The four KSP 1 slots, then solid fuel and xenon when fitted; or the game's own names when the source sends
    // them (KSP 2 Redux, a kerbal's EVA Propellant): only what the vessel has.
    std::vector<std::pair<std::string, std::string>> rows;
    if (s.systems && s.systems->native_resources) {
        const auto native = hmi_resource_names(s), native_labels = hmi_resource_labels(s, labels);
        for (size_t i = 0; i < native.size() && i < 6; ++i) rows.emplace_back(native[i], native_labels[i]);
    } else {
        for (int i = 0; i < 6; ++i) {
            auto r = resource(s, names[i]);
            if (i < 4 || (r && r->capacity.value_or(0) > 0)) rows.emplace_back(names[i], labels[i]);
        }
        const auto all = hmi_resource_names(s);  // then LqdMethane and other propellants the vessel holds
        for (size_t i = RESOURCE_NAMES.size(); i < all.size() && rows.size() < 6; ++i)
            rows.emplace_back(all[i], hmi_resource_label(all[i]));
    }
    const double row = (res.h - 5 * u) / std::max<size_t>(4, rows.size());
    for (size_t index = 0; index < rows.size(); ++index) {
        auto r = resource(s, rows[index].first.c_str());
        const char* label = rows[index].second.c_str();
        const double y = res.y + 4.6 * u + index * row;
        const Rect bar = Rect::f(res.x + res.w * .26, y, res.w * .43, 2.3 * u);
        if (art) {
            text(c, label, 2.4f, INK, res.x + 1.8 * u, bar.centery(), Anchor::MidLeft, res.w * .23);
            glass(c, bar);
            glass(c, Rect::f(res.x + res.w * .72, y, res.w * .26, 2.3 * u));
            for (int j = 0; j <= 4; ++j)
                c.line({float(bar.x + j * bar.w / 4.0), float(bar.y - .5 * u)},
                       {float(bar.x + j * bar.w / 4.0), float(bar.y - .15 * u)}, 1, INK);
        } else {
            if (d_.on_gauge) d_.on_gauge(label, bar);
            const auto fraction = r ? r->fraction() : std::nullopt;
            const Color color = !fraction                          ? AMBER
                                : *fraction < gauges::BAD_BELOW    ? RED
                                : *fraction < gauges::WARN_BELOW ? AMBER
                                                                 : GREEN;
            if (fraction) {
                c.fill_rect(float(bar.x + .4 * u), float(bar.y + .4 * u), float((bar.w - .8 * u) * *fraction),
                            float(bar.h - .8 * u), color);
                c.fill_rect(float(bar.x + .4 * u), float(bar.y + .4 * u), float((bar.w - .8 * u) * *fraction),
                            float(.3 * u), WHITE);
            }
            const std::string amount = fraction
                                           ? fmt::str("%.0f / %.0f (%.0f%%)", *r->amount, *r->capacity, 100 * *fraction)
                                       : r && r->capacity && *r->capacity == 0 ? "ABSENT"
                                                                               : "UNKNOWN";
            // R-020: the readout takes its bar's colour (amber when the amount is unknown or absent).
            text(c, amount, 2.35f, color, res.right() - 1.5 * u, bar.centery(), Anchor::MidRight, res.w * .27);
            // R-005: LOW / CRIT repeat the colour in words, in the bar's empty end (the fill stops at 25 %).
            if (const char* tag = resource_tag(fraction); *tag)
                text(c, tag, VALUE_FLOOR, color, bar.right() - .8 * u, bar.centery(), Anchor::MidRight, bar.w * .6);
        }
    }
    // NEXT EVENTS (R-017); a kerbal on EVA has no stages: it takes the staging panel's place. S-022: with nothing
    // coming up it collapses to its title and one line, the KERBAL card takes the freed space below it and ORBIT
    // the whole ORBIT | KERBAL row.
    const bool kerbal_left = eva_card_left(s);
    const Rect hist = tall ? (kerbal_left ? Rect::f(P.events.x, P.events.y, P.events.w, 11 * u)
                              : s.eva()   ? span(P.events, P.staging)
                                          : P.events)
                           : Rect::f(1.4 * u, 57.3 * u, left - 1.4 * u,
                                     kerbal_left ? 11 * u : s.eva() ? c.h - 58.7 * u : 24 * u);
    const Rect card = tall ? span(Rect::f(hist.x, hist.bottom() + 1.3 * u, hist.w, u), P.staging)
                           : Rect::f(1.4 * u, hist.bottom() + 1.3 * u, left - 1.4 * u, c.h - 1.4 * u - hist.bottom() - 1.3 * u);
    if (art) {
        group(c, *assets, hist, "NEXT EVENTS");
        glass(c, Rect::f(hist.x + 1.5 * u, hist.y + 4 * u, hist.w - 3 * u, hist.h - 5.2 * u));
    }
    events(c, art, hist, s);
    const Rect stages = tall ? P.staging : Rect::f(1.4 * u, 82.6 * u, left - 1.4 * u, c.h - 84 * u);
    if (!art) {
        d_.left_panel(hist);
        if (!s.eva()) d_.left_panel(stages);
    }
    if (s.eva()) {
    } else if (art) {
        group(c, *assets, stages, "STAGING");
        glass(c, Rect::f(stages.x + 1.5 * u, stages.y + 3.5 * u, stages.w - 3 * u, stages.h - 4.5 * u));
        const char* headers[] = {"STAGE", "PARTS", "DELTA-V (m/s)", "STATUS"};
        for (int i = 0; i < 4; ++i)
            text(c, headers[i], 2.3f, WHITE, stages.x + (i + .5) * stages.w / 4, stages.y + 4.7 * u, Anchor::Center,
                 stages.w / 4 - 2 * u);
    } else if (s.systems) {
        const auto& data = *s.systems;
        for (size_t i = 0; i < data.stages.size() && i < 4; ++i) {
            const auto& st = data.stages[i];
            const bool active = data.current_stage && *data.current_stage == st.number;
            const double y = stages.y + 7 * u + i * 2.2 * u;
            const std::string cells[] = {std::to_string(st.number), st.parts ? std::to_string(*st.parts) : "--",
                                         st.delta_v ? number(*st.delta_v) : "--", active ? "ACTIVE" : "PENDING"};
            for (int j = 0; j < 4; ++j)
                text(c, cells[j], 2.7f, active ? GREEN : WHITE, stages.x + (j + .5) * stages.w / 4, y, Anchor::Center,
                     stages.w / 4 - 2 * u);
        }
    }
    auto layout = flight_layout(c, true);
    if (kerbal_left) {  // S-022: ORBIT spans the row, the card moved to the left column
        layout.orbit = tall ? span(layout.orbit, layout.vessel) : Rect(layout.orbit.x, layout.orbit.y,
                                                                         layout.vessel.right() - layout.orbit.x, layout.orbit.h);
        layout.vessel = card;
        if (!art) d_.left_panel(card);
    }
    if (art) {
        group(c, *assets, layout.orbit, "ORBIT");
        sliced(c, assets->module,
               Rect::f(layout.orbit.x + 1.1 * u, layout.orbit.y + 4 * u, layout.orbit.w - 2.2 * u,
                       layout.orbit.h - 5.1 * u),
               1.5 * u);
        group(c, *assets, layout.vessel, s.eva() ? "KERBAL" : "VESSEL");
        sliced(c, assets->module,
               Rect::f(layout.vessel.x + 1.1 * u, layout.vessel.y + 4 * u, layout.vessel.w - 2.2 * u,
                       layout.vessel.h - 5.1 * u),
               1.5 * u);
        group(c, *assets, layout.navball, "");
    } else
        orbit(c, layout.orbit, s);
    // Live vessel silhouette and tank indicators; geometry comes from KSP, never from the texture asset.
    const Rect v = layout.vessel;
    // A kerbal's card takes the whole well: it has none of the four tanks the indicators show.
    const Rect shape = Rect::f(v.x + 2 * u, v.y + 5 * u, s.eva() ? v.w - 4 * u : v.w * .48 - 2 * u, v.h - 7 * u);
    if (!art) {
        d_.vessel_contents(shape, s, VesselStyle{BLACK, WHITE, Color{35, 46, 37}, GREEN, BLACK, WHITE});
        // AP-01 / AP-03 (visual QA 2026-12-06): the four rows share the module's height (it starts 4u down and ends
        // 1.1u above the frame) with a 0.8u margin, so the last bar stays on the black screen; the labels take what a
        // row leaves above its bar (1.45u read ~10 px on the main portrait canvas), up to the CAPTION floor.
        const double top = v.y + 5.2 * u, bottom = v.bottom() - 1.9 * u;
        const double row = std::min(5.5 * u, (bottom - top) / 4), bar_h = std::min(1.5 * u, row * .22);
        const float label_units = main_portrait(c) ? float(std::clamp((row - bar_h - .9 * u) / (1.15 * u), 1.45, double(VALUE_FLOOR)))
                                                   : 1.45f;  // landscape: as before
        const double pct_w = c.text_width(c.font(VALUE_FLOOR), "100%");
        for (int i = 0; i < 4 && !s.eva(); ++i) {
            auto r = resource(s, names[i]);
            const auto f = r ? r->fraction() : std::nullopt;
            const double y = top + i * row + (row - bar_h - .3 * u) / 2;
            // the label keeps clear of the percentage at the row's right end
            text(c, labels[i], label_units, WHITE, v.x + v.w * .52, y, Anchor::MidLeft,
                 std::min(v.w * .43, v.right() - 2 * u - pct_w - .8 * u - (v.x + v.w * .52)));
            const Rect bar = Rect::f(v.x + v.w * .52, top + (i + 1) * row - bar_h - .3 * u, v.w * .41, bar_h);
            c.rounded_rect(bar, 2, Color{42, 48, 43});
            if (f) c.fill_rect(float(bar.x), float(bar.y), float(bar.w * *f), float(bar.h), GREEN);
            text(c, f ? fmt::str("%.0f%%", 100 * *f) : "--", VALUE_FLOOR, GREEN, v.right() - 2 * u, y, Anchor::MidRight,
                 v.w * .17);
        }
    }
    // NavBall B: steel/black annulus, six recessed side instruments, mode lamps below. The rows share the height above
    // the lamps. Style review S-011: the maneuver node pair (NODE DV, TIME TO NODE) is gone: NEXT EVENTS shows it
    // ("MANEUVER T-9:39 dv 114.4 m/s burn 8s", R-017); the six left take the height.
    const Rect nav = layout.navball;
    const auto g = Navball::globe_geometry(c, nav, false, true);
    const double outer = g.r + 3.1 * u, side = std::max(5 * u, (nav.w - 2 * outer - 5 * u) / 2), lx = nav.x + 1.6 * u,
                 rx = nav.right() - side - 1.6 * u;
    const char* read_labels[] = {"SPEED", "HEADING", "PITCH", "NODE DV", "ROLL", "THROTTLE", "G-FORCE", "TIME TO NODE"};
    const double rows_top = nav.y + 5 * u, rows_bottom = nav.bottom() - 8.5 * u;
    const double pitch = (rows_bottom - rows_top) / 3, read_h = std::min(10.3 * u, pitch - 1.2 * u);
    for (int i = 0; i < 8; ++i) {
        if (i == 3 || i == 7) continue;  // S-011: the node pair
        if (i == 5 && s.eva()) continue;  // throttle: a kerbal on EVA has none
        const int j = i % 4;
        const double x = i < 4 ? lx : rx;
        const Rect r = Rect::f(x, rows_top + j * pitch, side, read_h);
        const Rect window = Rect::f(r.x + .8 * u, r.y + 3.6 * u, r.w - 1.6 * u, r.h - 4.3 * u);
        if (art) {
            sliced(c, assets->module, r, 1.3 * u);
            text(c, read_labels[i], 2.8f, WHITE, r.centerx(), r.y + 1.7 * u, Anchor::Center, r.w - 2 * u);
            glass(c, window);
        } else {
            std::string n = "--", unit;
            if (s.nav) {
                const auto& t = *s.nav;
                if (i == 0) {
                    n = t.speed ? number(*t.speed, 1) : "--";
                    unit = "m/s";
                }
                if (i == 1) {
                    n = number(t.heading, 1);
                    unit = "deg";
                }
                if (i == 2) {
                    n = number(t.pitch, 1);
                    unit = "deg";
                }
                if (i == 4) {
                    n = number(t.roll, 1);
                    unit = "deg";
                }
                if (i == 5) {
                    n = number(t.throttle * 100);
                    unit = "%";
                }
                if (i == 6) {
                    n = number(t.g_force, 2);
                    unit = "g";
                }
            }
            value(c, window, n, unit);
        }
    }
    if (art) {
        annulus(c, assets->ring, g.cx, g.cy, outer, g.r + .2 * u);
        const double r = outer + .25 * u;
        for (int i = 0; i < 4; ++i) {
            const double a = i * PI / 2, dx = std::cos(a), dy = std::sin(a), tx = -dy, ty = dx;
            c.polygon({{float(g.cx + dx * (r - 1.5 * u)), float(g.cy + dy * (r - 1.5 * u))},
                       {float(g.cx + dx * r + tx * .6 * u), float(g.cy + dy * r + ty * .6 * u)},
                       {float(g.cx + dx * r - tx * .6 * u), float(g.cy + dy * r - ty * .6 * u)}},
                      WHITE);
        }
    } else {
        auto& ball = d_.navball();
        ball.chrome = false;
        ball.draw(c, nav, s.nav);
        ball.chrome = true;
    }
    if (s.eva()) return;  // no SAS on EVA
    const auto& modes = Navball::sas_modes();
    // Clickable as COCKPIT's SAS mode buttons (R-010): instrument_buttons() places them.
    const auto buttons = instrument_buttons(c, "apollo", false);
    const double y = instrument_face(buttons, Ctl::Mode0).y;
    if (art) text(c, "SAS MODE", VALUE_FLOOR, INK, nav.x + 2 * u, y - 1.7 * u, Anchor::MidLeft, nav.w * .2);  // AP-03
    for (int i = 0; i < 10; ++i) {
        const Rect r = instrument_face(buttons, ctl_at(Ctl::Mode0, i));
        annunciator(c, r, modes[i].second, art, !art && s.nav && s.nav->sas && s.nav->sas_mode == modes[i].first);
    }
}

void FlightDeck::orbit(Canvas& c, const Rect& rect, const Snapshot& s) {
    const double u = c.u;
    // Restore hooks even if invalid telemetry or an SDL allocation throws. Shared orbital physics is unchanged.
    struct Restore {
        Display& d;
        bool titles, crt;
        std::function<Rect(const std::string&, float, Color, double, double, Anchor)> label;
        std::function<void(double, double, double)> body;
        Color well;
        ~Restore() {
            d.orbit_well = well;
            d.panel_titles = titles;
            d.orbit_crt = crt;
            d.orbit_label = std::move(label);
            d.orbit_body = std::move(body);
        }
    } restore{d_, d_.panel_titles, d_.orbit_crt, d_.orbit_label, d_.orbit_body, d_.orbit_well};
    const Rect screen = Rect::f(rect.x + 1.5 * u, rect.y + 4.5 * u, rect.w - 3 * u, rect.h - 6 * u);
    c.rounded_rect(screen, float(.5 * u), Color{0, 8, 3});
    d_.orbit_well = Color{0, 8, 3};  // the CRT screen: pin label plates
    d_.panel_titles = false;
    d_.orbit_crt = true;
    d_.orbit_body = [&](double x, double y, double r) { orbit_art_.body(c, s.body, x, y, r, true); };
    d_.orbit_label = [&](const std::string& label, float units, Color color, double x, double y, Anchor anchor) {
        if (label == s.body) return Rect();
        // R-006: value labels (pin distances, T- times) arrive at VALUE_FLOOR; captions keep the CRT's 1.8u.
        const float size = std::max(1.8f, std::min(VALUE_FLOOR, units));
        c.text(label, size, Color{9, 63, 25}, x + 1, y + 1, anchor);
        return c.text(label, size, color, x, y, anchor);
    };
    {
        const Rect plate = Rect::f(rect.x + 2 * u, rect.y + .2 * u, std::min(double(c.text_width(c.font(3.2f), "ORBIT")), rect.w - 4 * u),
                                   3.2 * u);  // where group() letters the panel's title
        const DescentTitleScope title(d_, Rect::f(rect.x, rect.y + .1 * u, rect.w - 2.2 * u, 3.4 * u), 3.4f, plate);
        d_.orbit(Rect::f(rect.x + 1.2 * u, rect.y, rect.w - 2.4 * u, rect.h - 2 * u), s);
    }
    text(c, s.body, 2.2f, Color{105, 241, 142}, rect.right() - 2.5 * u, rect.y + 6.5 * u, Anchor::MidRight,
         rect.w * .5);
    const std::string pe = "Pe " + fmt::distance(s.periapsis);
    const std::string ap = s.eccentricity >= 1 ? "ESCAPE" : "Ap " + fmt::distance(s.apoapsis);
    if (!d_.last_descent || d_.orbit_system)  // the DESCENT view's badge sits there
        text(c, ap, VALUE_FLOOR, Color{105, 241, 142}, rect.x + 2.8 * u, rect.y + 6.5 * u, Anchor::MidLeft, rect.w * .48);
    text(c, pe, VALUE_FLOOR, Color{105, 241, 142}, rect.right() - 2.5 * u, rect.bottom() - 2.8 * u, Anchor::MidRight,
         rect.w * .48);
    text(c,
         "a " + fmt::distance(s.semi_major_axis) + "  e " + number(s.eccentricity, 4) + "  i " +
             number(s.inclination, 2) + " deg",
         VALUE_FLOOR, Color{105, 241, 142}, rect.x + 2.8 * u, rect.bottom() - 2.8 * u, Anchor::MidLeft, rect.w * .62);
    orbit_art_.glass(c, screen);
}
void FlightDeck::orbit_scene_view(Canvas& c, const Rect& view, const Snapshot& s) {
    const double u = c.u;
    struct Restore {
        Display& d;
        bool titles, crt;
        std::function<Rect(const std::string&, float, Color, double, double, Anchor)> label;
        std::function<void(double, double, double)> body;
        Color well;
        ~Restore() {
            d.orbit_well = well;
            d.panel_titles = titles;
            d.orbit_crt = crt;
            d.orbit_label = std::move(label);
            d.orbit_body = std::move(body);
        }
    } restore{d_, d_.panel_titles, d_.orbit_crt, d_.orbit_label, d_.orbit_body, d_.orbit_well};
    c.rounded_rect(view, float(.5 * u), Color{7, 10, 9});  // #070A09 CRT well
    d_.orbit_well = Color{7, 10, 9};
    d_.panel_titles = false;
    d_.orbit_crt = true;
    d_.orbit_body = [&](double x, double y, double r) { scene_art_.body(c, s.body, x, y, r, true); };
    d_.orbit_label = [&](const std::string& label, float units, Color color, double x, double y, Anchor anchor) {
        if (label == s.body) return Rect();
        const float size = std::max(1.8f, units);
        c.text(label, size, Color{9, 63, 25}, x + 1, y + 1, anchor);
        return c.text(label, size, color, x, y, anchor);
    };
    d_.orbit(view, s);
    text(c, s.body, 2.4f, Color{105, 241, 142}, view.right() - 1.5 * u, view.y + 2.0 * u, Anchor::MidRight, view.w * .4);
    scene_art_.glass(c, view);  // the scanline mask, baked once at the scene's size
}

namespace {
constexpr const char* EVENT_PATTERN = "888:88:88";
/// A NEXT EVENTS countdown for the seven-segment window: m:ss below one hour, h:mm:ss from one hour (fmt::mmss,
/// the owner's countdown rule of 2026-12-05), or D:HH:MM past 999 hours (`days` set then).
std::string event_clock(double seconds, int day_hours, bool& days) {
    const long long t = std::llround(std::min(std::max(0.0, seconds), 1e15));
    days = t / 3600 > 999;
    if (!days) return fmt::mmss(double(t));
    const long long day = std::max(1, day_hours) * 3600LL;
    return fmt::str("%lld:%02lld:%02lld", std::min(999LL, t / day), t % day / 3600, t % 3600 / 60);
}
}  // namespace

// NEXT EVENTS (R-017, owner 2026-12-05, extending the 2026-12-01 KSP skins' decision): flight_events() as the KSP
// skins list them, in the glass well: names in the panel's legend lettering, "T-" and a seven-segment countdown
// (3u digits; windows and ghost segments are cached art), the detail where it fits at 2.2u.
void FlightDeck::events(Canvas& c, bool art, const Rect& rect, const Snapshot& s) {
    const double u = c.u;
    const Rect well = Rect::f(rect.x + 1.5 * u, rect.y + 4 * u, rect.w - 3 * u, rect.h - 5.2 * u);
    // Rows at least 5.4u apart (a 3u-digit window is about 4.4u tall), spread over the well's height.
    const double top = well.y + .3 * u, avail = well.bottom() - .3 * u - top;
    const int rows = std::max(1, int(avail / (5.4 * u)));
    const double row = avail / rows;
    const seg::Layout l = seg::layout(EVENT_PATTERN, float(3.0 * u));
    const double name_x = well.x + 1.2 * u, name_w = well.w * .30, t_x = name_x + name_w + .8 * u,
                 win_x = t_x + 3.2 * u, detail_x = win_x + l.w + 1.4 * u;
    // S-022: a collapsed list (a kerbal on EVA, nothing coming up) has one line and no countdown windows.
    const bool collapsed = eva_card_left(s);
    if (art) {
        for (int i = 0; i < rows && !collapsed; ++i) {
            const double y = top + (i + .5) * row;
            if (i) c.line({float(well.x + u), float(top + i * row)}, {float(well.right() - u), float(top + i * row)}, 1, GRID);
            text(c, "T-", 2.4f, DIM, t_x, y, Anchor::MidLeft, 3 * u);
            seg::window(c, float(win_x), float(y - l.h / 2), l);
        }
        return;
    }
    const std::vector<FlightEvent> list = flight_events(s);
    if (list.empty()) {
        text(c, "NO UPCOMING EVENTS", 2.6f, WHITE, name_x, top + .5 * row, Anchor::MidLeft,
             collapsed ? well.w - 2.4 * u : name_w + 3 * u);
        return;
    }
    const int day_hours = d_.config().format.day_hours;
    for (int i = 0; i < rows && i < int(list.size()); ++i) {
        const FlightEvent& ev = list[size_t(i)];
        const double y = top + (i + .5) * row;
        const Color ink = ev.warning ? (ev.label == "SURFACE" ? RED : AMBER) : ev.planned ? theme::CYAN : WHITE;
        text(c, ev.planned ? ev.label + " (PLAN)" : ev.label, 2.6f, ink, name_x, y, Anchor::MidLeft, name_w);
        bool days = false;
        seg::draw(c, float(win_x), float(y - l.h / 2), l, event_clock(ev.seconds, day_hours, days),
                  ev.warning ? (ev.label == "SURFACE" ? seg::RED : seg::AMBER) : seg::GREEN);
        double dx = detail_x;
        if (days) {
            text(c, "D:H:M", 2.2f, DIM, dx, y, Anchor::MidLeft, 8 * u);
            dx += c.text_width(c.font(2.2f), "D:H:M") + 1.2 * u;
        }
        if (!ev.detail.empty() && c.text_width(c.font(2.2f), ev.detail) <= well.right() - u - dx)
            c.text(ev.detail, 2.2f, DIM, dx, y, Anchor::MidLeft);
    }
}
}  // namespace ksphmi
