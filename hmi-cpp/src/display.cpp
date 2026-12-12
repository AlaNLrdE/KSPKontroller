#include "cautions.hpp"
#include "buildinfo.hpp"
#include "display.hpp"
#include "gputextures.hpp"

#include "audio.hpp"
#include "cockpit.hpp"
#include "facilitytouch.hpp"
#include "mechjebpage.hpp"
#include "gameskin.hpp"
#include "retro_bit16.hpp"
#include "retro_pixel.hpp"
#include "retroskin.hpp"
#include "orbitart.hpp"
#include "resource_ui.hpp"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstddef>
#include <initializer_list>

#include "apollo.hpp"
#include "glyphs.hpp"
#include "tracking.hpp"
#include "fmt.hpp"
#include "gauges.hpp"
#include "log.hpp"
#include "scenes.hpp"
#include "vesselscene.hpp"
#include "orbitscene.hpp"
#include "mapscene.hpp"
#include "dockingscene.hpp"
#include "contractscene.hpp"
#include "scansatscene.hpp"
#include "events.hpp"
#include "camerascene.hpp"
#include "theme.hpp"
#include "steampunk.hpp"
#include "touchstatus.hpp"

namespace ksphmi {

using namespace theme;

namespace {
long long py_round(double v) { return fmt::round_half_even(v); }
float rnd(double v) { return static_cast<float>(py_round(v)); }

// At most n bytes, never cutting a UTF-8 sequence in half (Python slices characters; close enough on screen).
// Compact KSP units for the dial captions: whole units from 100 up, one decimal below.
std::string amount_text(double v) { return fmt::str(std::fabs(v) >= 100 ? "%.0f" : "%.1f", v); }

// Text sizes (units) below each dial: label, amount and the gap between them.
constexpr float GAUGE_LABEL = 2.2f, GAUGE_AMOUNT = VALUE_FLOOR, GAUGE_GAP = .3f;  // R-006: amounts are values

// Ring between two radii and two fractions of the dial, as convex quads (Canvas::polygon wants convex shapes).
void dial_sector(Canvas& c, double cx, double cy, double r_out, double r_in, double f0, double f1, Color color,
                 double step_degrees = 4.0) {
    auto pts = gauges::sector(cx, cy, r_out, r_in, f0, f1, step_degrees);
    const size_t n = pts.size();
    for (size_t i = 0; i + 1 < n / 2; ++i) {
        auto a = pts[i], b = pts[i + 1], d = pts[n - 2 - i], e = pts[n - 1 - i];
        c.polygon({{float(a.first), float(a.second)}, {float(b.first), float(b.second)},
                   {float(d.first), float(d.second)}, {float(e.first), float(e.second)}}, color, false);
    }
}

constexpr int GAUGE_LIVE = 0, GAUGE_UNKNOWN = 1, GAUGE_ABSENT = 2;  // dial face states (index of the face colours)
constexpr Color DIGITS{236, 236, 226};  // light digits of the windows

Color mix(Color a, Color b, double t) {
    return Color{uint8_t(std::lround(a.r + (b.r - a.r) * t)), uint8_t(std::lround(a.g + (b.g - a.g) * t)),
                 uint8_t(std::lround(a.b + (b.b - a.b) * t))};
}

// A disc shaded top to bottom through grey stops {position 0..1, level 0..255}, slightly cool so it reads as
// polished steel. Drawn once into cached faces.
void gradient_disc(Canvas& c, double cx, double cy, double radius, std::initializer_list<std::pair<double, double>> stops) {
    const std::vector<std::pair<double, double>> s(stops);
    int rr = static_cast<int>(radius);
    for (int dy = -rr; dy <= rr; ++dy) {
        double t = (dy + radius) / (2 * radius), v = s.back().second;
        for (size_t i = 0; i + 1 < s.size(); ++i)
            if (t <= s[i + 1].first) {
                v = s[i].second + (s[i + 1].second - s[i].second) * (t - s[i].first) / std::max(s[i + 1].first - s[i].first, 1e-9);
                break;
            }
        double half = std::sqrt(std::max(radius * radius - double(dy) * dy, 0.0));
        auto level = [&](double k) { return uint8_t(std::clamp(std::lround(v - k), 0L, 255L)); };
        c.fill_rect(float(cx - half), float(cy + dy), float(2 * half), 1.0f, Color{level(4), level(6), level(10)});
    }
}

// Centred text of about `px` pixels on a face canvas (whose unit is 1 % of its own height).
void face_text(Canvas& f, const std::string& s, double px, Color color, double x, double y) {
    f.text(s, static_cast<float>((std::round(px) + .5) / f.u), color, x, y, Anchor::Center);
}

// A small symbol per resource, drawn with primitives into a cached face; `s` is its height, `face` the colour
// behind it (for cut-outs).
void gauge_icon(Canvas& f, const std::string& name, double x, double y, double s, Color color, Color face) {
    auto P = [&](double px, double py) { return Pt{float(x + px * s), float(y + py * s)}; };
    auto tri = [&](Pt a, Pt b, Pt c) { f.polygon({a, b, c}, color, false); };
    float line = std::max(2.0f, rnd(.09 * s));
    if (name == "ElectricCharge") {  // lightning bolt, split into convex pieces
        Pt a = P(.10, -.52), b = P(-.30, .06), c = P(-.02, .06), d = P(-.14, .52), e = P(.30, -.10), g = P(.02, -.10),
           h = P(.16, -.52);
        tri(a, b, c), tri(a, c, g), tri(a, g, h), tri(c, d, e), tri(c, e, g);
    } else if (name == "LiquidFuel") {  // fuel pump with its hose and nozzle
        f.rounded_rect(Rect::f(x - .36 * s, y - .46 * s, .46 * s, .92 * s), rnd(.06 * s), color);
        f.fill_rect(float(x - .27 * s), float(y - .36 * s), float(.28 * s), float(.24 * s), face);
        f.polyline({P(.08, -.30), P(.24, -.18), P(.24, .26), P(.34, .26), P(.34, -.28)}, false, line, color);
        tri(P(.28, -.32), P(.42, -.40), P(.42, -.24));
    } else if (name == "Oxidizer") {  // droplet marked O2
        f.circle(float(x), float(y + .14 * s), float(.34 * s), color);
        tri(P(0, -.52), P(-.30, -.02), P(.30, -.02));
        face_text(f, "O", .52 * s, face, x - .06 * s, y + .14 * s);
        face_text(f, "2", .30 * s, face, x + .15 * s, y + .26 * s);
    } else if (name == "MonoPropellant") {  // RCS tank marked MP
        f.rounded_rect(Rect::f(x - .50 * s, y - .38 * s, s, .76 * s), rnd(.36 * s), color);
        face_text(f, "MP", .56 * s, face, x, y + .02 * s);
    } else if (name == "SolidFuel") {  // solid booster: nose cone, casing, fins and nozzle
        tri(P(0, -.56), P(-.15, -.30), P(.15, -.30));
        f.fill_rect(float(x - .15 * s), float(y - .30 * s), float(.30 * s), float(.66 * s), color);
        tri(P(-.15, .10), P(-.30, .38), P(-.15, .34));
        tri(P(.15, .10), P(.30, .38), P(.15, .34));
        f.polygon({P(-.08, .36), P(.08, .36), P(.13, .52), P(-.13, .52)}, color, false);
        f.line(P(-.15, -.08), P(.15, -.08), line, face);
    } else if (name == "XenonGas") {  // element symbol in a ring
        f.ring(float(x), float(y), float(.44 * s), line, color);
        face_text(f, "Xe", .56 * s, color, x, y + .02 * s);
    }
}

std::string clip_utf8(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t end = n;
    while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
    return s.substr(0, end);
}
}  // namespace

Display::Display(const Config& cfg, Canvas& canvas)
    : c_(canvas),
      day_hours_(cfg.format.day_hours),
      server_text_(fmt::str("kRPC server: %s:%d", cfg.krpc.address.c_str(), cfg.krpc.rpc_port)),
      net_(cfg.krpc.address),
      cfg_(cfg),
      config_skin_(known_skin(cfg.display.skin) || cfg.display.skin == "auto" ? cfg.display.skin : "auto"),
      skin_(config_skin_ == "auto" ? auto_skin("") : config_skin_) {
    add_hidden_name(cfg.krpc.address);  // the touch panel of every skin hides it too (visual QA CL-13 / SIM-05)
    orbit_art_ = std::make_unique<OrbitArt>();
    target_art_ = std::make_unique<OrbitArt>();
    if (const char* file = std::getenv("KSPHMI_GAME_ART"); file && *file) {  // --demo / screenshots: a synthetic atlas
        std::string why;
        game_art_ = fixed_game_art_ = load_game_art_file(file, &why);
        log::info("ksphmi.display", game_art_ ? std::string("game art from ") + file : "KSPHMI_GAME_ART " + std::string(file) + ": " + why);
    }
    crt_effects_ = cfg.display.crt_effects, glyph_flicker_ = cfg.display.glyph_flicker;
    if (!known_skin(cfg.display.skin) && cfg.display.skin != "auto")
        log::warning("ksphmi.display", "unknown skin '" + cfg.display.skin + "', using auto");
    log::info("ksphmi.display", "skin: " + skin_ + (config_skin_ == "auto" ? " (auto until a game answers)" : " (config)"));
}

bool Display::known_skin(const std::string& name) { return name == "classic" || name == "apollo" || name == "steampunk" || name == "ksp1" || name == "ksp2" || name == "terminal" || name == "bit8" || name == "bit16"; }

void Display::set_skin(const std::string& name, const char* why) {
    if (!known_skin(name) || name == skin_) return;
    log::info("ksphmi.display", "skin: " + name + " (" + why + ", was " + skin_ + ")");
    skin_ = name;
}

/// ORBIT's central body on screen: true scale, but never a dot. Around the Sun an orbit of tens of Gm made Kerbol
/// 2-3 px (user, 2026-11-16), so the disc gets at least 2.4u, capped at 45 % of the periapsis on screen so it never
/// covers the orbit it is the focus of.
double shown_body_radius(double true_px, double periapsis_px, double u) {
    double floor = 2.4 * u;
    if (std::isfinite(periapsis_px) && periapsis_px > 0) floor = std::min(floor, .45 * periapsis_px);
    return std::max({2.0, true_px, floor});
}

bool has_main_portrait_screen(const Snapshot& s) { return s.state != State::Flight; }

std::vector<std::string> wrap_words(const std::string& text, double room,
                                    const std::function<double(const std::string&)>& width) {
    std::vector<std::string> lines;
    std::string line;
    for (size_t i = 0; i <= text.size();) {
        size_t sp = text.find(' ', i);
        if (sp == std::string::npos) sp = text.size();
        const std::string word = text.substr(i, sp - i);
        i = sp + 1;
        if (word.empty()) continue;
        const std::string wider = line.empty() ? word : line + " " + word;
        if (line.empty() || width(wider) <= room) line = wider;
        else lines.push_back(line), line = word;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

InstrumentsPortrait instruments_portrait(const Canvas& c, bool flight_deck) {
    const double u = c.u, W = c.w, H = c.h, gap = 1.0 * u;
    // Below the header: Classic's rule sits at 11u, Steampunk's plates end at 6.3u with its indicator band below them,
    // and Apollo / KSP1 / KSP2 letter their header in two rows on the narrow canvas (portrait_header()).
    const double m = flight_deck ? 1.4 * u : 2.0 * u, top = 12.4 * u, bottom = H - 1.4 * u;
    const double tiles = (flight_deck ? 22.0 : 24.0) * u, ball = (flight_deck ? 61.0 : 57.0) * u;
    InstrumentsPortrait p;
    p.band = Rect::f(m, 6.6 * u, W - 2 * m, top - 7.2 * u);
    p.telemetry = Rect::f(m, top, W - 2 * m, tiles);
    p.navball = Rect::f(m, p.telemetry.bottom() + gap, W - 2 * m, ball);
    const double y = p.navball.bottom() + gap, h = bottom - y;
    const double right_w = 41.5 * u, right_x = W - m - right_w, left_w = right_x - gap - m;
    // ORBIT takes 62 % of the right column; the left column's panels share their height 35 / 33 / 32.
    p.orbit = Rect::f(right_x, y, right_w, h * .62 - gap / 2);
    p.vessel = Rect::f(right_x, p.orbit.bottom() + gap, right_w, bottom - p.orbit.bottom() - gap);
    const double free = h - 2 * gap;
    p.resources = Rect::f(m, y, left_w, free * .35);
    p.events = Rect::f(m, p.resources.bottom() + gap, left_w, free * .33);
    p.staging = Rect::f(m, p.events.bottom() + gap, left_w, bottom - p.events.bottom() - gap);
    return p;
}

FlightLayout flight_layout(const Canvas& c, bool flight_deck) {
    if (main_portrait(c)) {
        const InstrumentsPortrait p = instruments_portrait(c, flight_deck);
        return FlightLayout{p.orbit, p.vessel, p.navball};
    }
    if (flight_deck) {
        const double u = c.u, gap = .9 * u, x = c.w * .5, width = c.w - x - 1.4 * u;
        const double vessel = width * .43;
        return FlightLayout{Rect::f(x, 7*u, width-vessel-gap, 33*u),
                            Rect::f(x+width-vessel, 7*u, vessel, 33*u),
                            Rect::f(x, 41*u, width, c.h-42.4*u)};
    }
    const double u = c.u;
    const double top = 13 * u, bottom = c.h - 2.5 * u, gap = 1.6 * u, left_w = c.w * 0.44;
    const double right_x = left_w + gap, right_w = c.w - left_w - gap - 2.5 * u;
    // 34u keeps all five NavBall readout rows above the SAS MODE lamps; VESSEL 30u wide suits a rocket's side view
    const double row_h = 34 * u, vessel_w = 30 * u;
    FlightLayout l;
    l.orbit = Rect::f(right_x, top, right_w - vessel_w - gap, row_h);
    l.vessel = Rect::f(right_x + right_w - vessel_w, top, vessel_w, row_h);
    l.navball = Rect::f(right_x, top + row_h + gap, right_w, bottom - top - row_h - gap);
    return l;
}

SceneIndicator scene_indicator(const Canvas& c, const std::string& skin) {
    if (c.main_of_two) return {};  // two displays: the touch screen picks the main screen's scene (no arrows, no name)
    const double u = c.u, W = c.w;
    Rect box;
    if (skin == "apollo" && main_portrait(c)) box = Rect::f(1.2 * u, 1.0 * u, 33 * u, 4.4 * u);  // row 1, left
    else if (skin == "apollo") box = Rect::f(1.2 * u, 1.0 * u, W * .19 - 1.6 * u, 4.4 * u);  // the header's name plate
    else if (skin == "ksp1" || skin == "ksp2" || is_retro_skin(skin)) box = Rect::f(1.3 * u, 1.0 * u, std::min(W * .32 - 1.3 * u, 33 * u), 4.3 * u);
    else if (skin == "steampunk" && main_portrait(c)) {  // portrait: centred in the band above the tiles
        const Rect band = instruments_portrait(c, false).band;
        box = Rect::f(band.centerx() - 17 * u, band.centery() - 2.2 * u, 34 * u, 4.4 * u);
    } else if (skin == "steampunk") {
        const FlightLayout l = flight_layout(c);  // the free band between the header and ORBIT / VESSEL
        const double w = std::min(32 * u, double(l.vessel.right() - l.orbit.x));
        box = Rect::f((l.orbit.x + l.vessel.right()) / 2 - w / 2, l.orbit.y - 5.4 * u, w, 4.4 * u);
    } else box = Rect::f(W / 2 - 17 * u, 3.0 * u, 34 * u, 4.6 * u);  // classic: the header's free centre
    // A pixel skin letters the name in its 5x7 face whatever u is: the box is at least the two arrows and the longest
    // label ("INSTRUMENTS 10/10", 6 px a character; 7 in bit16's tall face) wide.
    if (pixel_scale_of(skin) > 1)
        box.w = std::max(box.w, std::min(int(W * .45), int(2 * box.h + 1.6 * u) + 17 * (skin == "bit16" ? 7 : 6)));
    SceneIndicator si;
    si.box = box;
    const double a = std::min(double(box.h), box.w / 4.0);
    si.prev = Rect::f(box.x, box.y, a, box.h);
    si.next = Rect::f(box.right() - a, box.y, a, box.h);
    return si;
}

std::optional<int> scene_indicator_hit(const SceneIndicator& si, double u, int x, int y) {
    auto in = [&](const Rect& r) {
        const double m = .4 * u;
        return r.w > 0 && x >= r.x - m && x < r.right() + m && y >= r.y - m && y < r.bottom() + m;
    };
    if (in(si.prev)) return -1;
    if (in(si.next)) return 1;
    return std::nullopt;
}

std::vector<InstrumentButton> instrument_buttons(const Canvas& c, const std::string& skin, bool eva) {
    const double u = c.u;
    std::vector<InstrumentButton> out;
    // hx / hy: the whole margin added around a face (half on each side), its share of the gaps between buttons.
    auto add = [&](Ctl ctl, const Rect& face, double hx, double hy) { out.push_back({ctl, face, face.inflate(hx, hy)}); };
    if (skin == "ksp1" || skin == "ksp2" || is_retro_skin(skin)) {
        const Rect nav = flight_layout(c, true).navball;
        // SAS RCS ORBIT SURFACE TARGET, then the ten SAS modes: two rows about 5u tall (R-010, style review S-011:
        // they take the band of the node windows NEXT EVENTS made redundant). A kerbal on EVA has no SAS or RCS: the
        // three speed modes, centred.
        const Ctl row[5] = {Ctl::Sas, Ctl::Rcs, Ctl::RefOrbit, Ctl::RefSurface, Ctl::RefTarget};
        for (int i = eva ? 2 : 0; i < 5; ++i) {
            const int column = eva ? i - 1 : i;
            add(row[i], Rect::f(nav.x + u + column * (nav.w - 2 * u) / 5, nav.bottom() - 11.4 * u, (nav.w - 2 * u) / 5 - .6 * u, 5.0 * u),
                .6 * u, .7 * u);
        }
        for (int i = 0; i < 10 && !eva; ++i)
            add(ctl_at(Ctl::Mode0, i),
                Rect::f(nav.x + u + i * (nav.w - 2 * u) / 10, nav.bottom() - 5.7 * u, (nav.w - 2 * u) / 10 - .5 * u, 4.8 * u),
                .5 * u, .7 * u);
    } else if (skin == "apollo") {
        const Rect nav = flight_layout(c, true).navball;
        const double mw = (nav.w - 4 * u) / 10;
        for (int i = 0; i < 10 && !eva; ++i)
            add(ctl_at(Ctl::Mode0, i), Rect::f(nav.x + 2 * u + i * mw, nav.bottom() - 5 * u, mw - .4 * u, 3.3 * u), .4 * u, .8 * u);
    } else if (skin == "steampunk") {
        const Rect rect = flight_layout(c).navball;
        // SPEED REF jewels in the left readout column, above the SPEED window (ApolloSkin::navball)
        const Navball::Globe g = Navball::globe_geometry(c, rect);
        const double lx = rect.x + 1.6 * u, lw = g.cx - (g.r + 4.0 * u) - 1.2 * u - lx, mw = (lw - 2 * .5 * u) / 3;
        for (int i = 0; i < 3; ++i)
            add(ctl_at(Ctl::RefOrbit, i), Rect::f(lx + i * (mw + .5 * u), rect.y + 3.6 * u, mw, 2.3 * u), .5 * u, .6 * u);
        // SAS MODE jewels along the bottom
        const double gap = .5 * u, sw = std::min(7.0 * u, (rect.w - 3.2 * u - 9 * gap) / 10);
        const double sx = rect.centerx() - (10 * sw + 9 * gap) / 2;
        for (int i = 0; i < 10 && !eva; ++i)
            add(ctl_at(Ctl::Mode0, i), Rect::f(sx + i * (sw + gap), rect.bottom() - 5.9 * u, sw, 3.3 * u), gap, 1.0 * u);
    } else {  // classic
        const Rect rect = flight_layout(c).navball;
        for (int i = 0; i < 10 && !eva; ++i) add(ctl_at(Ctl::Mode0, i), Navball::sas_gadget(c, rect, i), .4 * u, 1.0 * u);
    }
    return out;
}

Rect instrument_face(const std::vector<InstrumentButton>& buttons, Ctl ctl) {
    for (const auto& b : buttons)
        if (b.ctl == ctl) return b.face;
    return Rect();
}

std::string scene_indicator_label(const Canvas& c) {
    int n = 0, at = 0;
    for (int i = 0; i < FLIGHT_SCENES; ++i) {
        if (!shows_scene(c, static_cast<FlightScene>(i))) continue;
        ++n;
        if (static_cast<FlightScene>(i) == FlightScene::Instruments) at = n;
    }
    return std::string(ctl_legend(Ctl::TabInstruments)) + fmt::str(" %d/%d", std::max(1, at), std::max(1, n));
}

void paint_scene_indicator(Canvas& c, const SceneIndicator& si, const SceneIndicatorStyle& st, const std::string& name) {
    if (si.box.w <= 0) return;  // none on this screen (the main screen of two displays)
    const double u = c.u;
    c.rounded_rect(si.box, float(.6 * u), st.fill);
    for (int side = 0; side < 2; ++side) {
        const Rect face = (side ? si.next : si.prev).inflate(-.35 * u, -.35 * u);
        c.rounded_rect(face, float(.45 * u), st.arrow_fill);
        const double cx = face.centerx(), cy = face.centery(), hw = face.h * .22, hh = face.h * .28;
        const float dir = side ? 1.0f : -1.0f;
        c.polygon({{float(cx + dir * hw), float(cy)}, {float(cx - dir * hw), float(cy - hh)}, {float(cx - dir * hw), float(cy + hh)}},
                  st.arrow_ink, false);
    }
    const double room = si.next.x - si.prev.right() - 1.2 * u;
    float units = SCENE_INDICATOR_UNITS;
    while (units > 2.6f && c.text_width(c.font(units), name) > room) units -= .05f;
    c.text(name, units, st.ink, si.box.centerx(), si.box.centery(), Anchor::Center);
}

namespace {

/// Blue (cold) to green, yellow, orange and red at the part's maximum temperature.
// Largest size (0.05 unit steps, at most `units`, at least `least`) at which `s` fits in `room` pixels.
float fit_units(Canvas& c, const std::string& s, float units, double room, float least = 1.2f) {
    float size = units;
    while (size > least && c.text_width(c.font(size), s) > room) size = std::max(least, size - .05f);
    return size;
}

std::string upper_text(std::string text) {
    for (char& ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return text;
}

Color heat_color(int percent) {  // the same black-body ramp as VESSEL's HEAT mode (S-024)
    const Rgb c = vv_heat_color(std::clamp(percent, 0, 100) * 10);
    return Color{c.r, c.g, c.b};
}

/// `c` lit like a vertical cylinder at `t` across it (-1 left edge, +1 right edge): light from the upper left, a
/// highlight a third of the way in, dark edges. `dim` darkens the whole part (depth).
Color cylinder_shade(Color c, double t, double dim) {
    t = std::clamp(t, -1.0, 1.0);
    const double n = std::sqrt(std::max(0.0, 1 - t * t));
    double f = .38 + .78 * std::max(0.0, -.42 * t + .91 * n);
    f *= dim;
    const double spec = .38 * std::exp(-std::pow((t + .38) / .2, 2)) * dim;
    auto ch = [&](uint8_t v) { return uint8_t(std::clamp(v * f + 255 * spec, 0.0, 255.0)); };
    return Color{ch(c.r), ch(c.g), ch(c.b), c.a};
}

}  // namespace

void Display::shaded(const std::vector<Point2>& polygon, Color base, double dim) {
    if (polygon.size() < 3) return;
    double l = 1e18, r = -1e18;
    for (const Point2& q : polygon) l = std::min(l, q.first), r = std::max(r, q.first);
    const double w = r - l;
    if (w < 1.5) {  // a sliver: one colour
        std::vector<Pt> pts;
        for (const Point2& q : polygon) pts.push_back(Pt{float(q.first), float(q.second)});
        c_.polygon(pts, cylinder_shade(base, 0, dim));
        return;
    }
    // Vertical strips, each coloured at its points, so the shade runs smoothly across the part.
    const int strips = std::clamp(int(w / 4), 2, 12);
    for (int i = 0; i < strips; ++i) {
        const auto strip = clip_between_x(polygon, l + w * i / strips, l + w * (i + 1) / strips);
        if (strip.empty()) continue;
        std::vector<Pt> pts;
        std::vector<Color> colors;
        for (const Point2& q : strip) {
            pts.push_back(Pt{float(q.first), float(q.second)});
            colors.push_back(cylinder_shade(base, (q.first - l) / w * 2 - 1, dim));
        }
        c_.gradient_polygon(pts, colors);
    }
}

void Display::vessel(const Rect& rect, const Snapshot& s) {
    const double u = c_.u;
    panel(c_, rect);
    c_.text(s.eva() ? "KERBAL" : "VESSEL", 2.6, LABEL, rect.x + 1.8 * u, rect.y + 1.8 * u);
    if (s.eva()) {  // no side view, so no FUEL / HEAT switch
        vessel_contents(Rect::f(rect.x + 1.2 * u, rect.y + 5 * u, rect.w - 2.4 * u, rect.h - 6.2 * u), s,
                        VesselStyle{PANEL, MUTED, GRID, GOOD, BG, LABEL});
        return;
    }
    // REAL / WIRE / FUEL / HEAT / STATE: a row of buttons under the title, the chosen one lit (status lamps on the
    // main screen of two displays, D-007).
    const auto cells = vessel_mode_cells(Rect::f(rect.x + 1.2 * u, rect.y + 4.6 * u, rect.w - 2.4 * u, 2.3 * u), .5 * u);
    for (int i = 0; i < VESSEL_MODES; ++i) {
        const bool on = static_cast<int>(vessel_mode_) == i;
        const Rect& r = cells[size_t(i)];
        // D-007: on the main screen of two displays (no touch) the unlit modes are dark lamps, not raised buttons
        c_.rounded_rect(r, float(.3 * u), on ? Color{34, 60, 44} : c_.main_of_two ? BG : Color{36, 44, 58});
        // CL-10: 1.2u read ~9 px on the main portrait canvas; there the legends take what their cell allows.
        const std::string name = vessel_mode_name(static_cast<VesselMode>(i));
        const float units = main_portrait(c_) ? fit_units(c_, name, 1.7f, r.w - .6 * u, 1.2f) : 1.2f;
        c_.text(name, units, on ? GOOD : LABEL, r.centerx(), r.centery(), Anchor::Center);
    }
    vessel_contents(Rect::f(rect.x + 1.2 * u, rect.y + 7.5 * u, rect.w - 2.4 * u, rect.h - 8.7 * u), s,
                    VesselStyle{PANEL, MUTED, GRID, GOOD, BG, LABEL});
}

std::array<Rect, VESSEL_MODES> Display::vessel_mode_cells(const Rect& r, double gap) {
    std::array<Rect, VESSEL_MODES> cells;
    const double w = (r.w - gap * (VESSEL_MODES - 1)) / VESSEL_MODES;
    for (int i = 0; i < VESSEL_MODES; ++i) cells[size_t(i)] = Rect::f(r.x + i * (w + gap), r.y, w, r.h);
    return cells;
}

std::optional<bool> Display::vessel_view_lamp(const Snapshot& s) const {
    // REAL is always the model and WIRE always lines: the switch is for the data modes only, dark otherwise.
    if (c_.retro || vessel_mode_plain(vessel_mode_) || !model_allowed_ || !s.vessel_model || !s.vessel_wire || s.vessel_model->revision() != s.vessel_wire->revision)
        return std::nullopt;
    return model_chosen_;
}

static_assert(sizeof(ModelVertex) == sizeof(SDL_Vertex) && offsetof(ModelVertex, r) == offsetof(SDL_Vertex, color) &&
                  offsetof(ModelVertex, u) == offsetof(SDL_Vertex, tex_coord),
              "ModelVertex must match SDL_Vertex");

bool Display::model_ready(const std::shared_ptr<const VesselModel>& model) {
    if (model_built_ == model) return !model_failed_ && model_atlas_;
    model_built_ = model;
    model_failed_ = false;
    c_.flush();  // the batch may still use the previous atlas
    if (model_atlas_) gpu::destroy(model_atlas_), model_atlas_ = nullptr;
    const double t0 = monotonic();
    SDL_RendererInfo info{};
    int max_side = 2048;
    if (SDL_GetRendererInfo(c_.renderer(), &info) == 0 && info.max_texture_width > 0)
        max_side = std::min({4096, info.max_texture_width, info.max_texture_height > 0 ? info.max_texture_height : 4096});
    auto g = std::make_shared<ModelGeometry>(build_model_geometry(*model, max_side));
    const int size = g->atlas_size;
    model_atlas_ = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, size, size);
    if (!model_atlas_ || SDL_UpdateTexture(model_atlas_, nullptr, g->atlas.data(), size * 4) != 0) {
        log::warning("ksphmi.display", fmt::str("vessel 3D: atlas %dx%d upload failed (%s): wireframe instead", size, size, SDL_GetError()));
        if (model_atlas_) gpu::destroy(model_atlas_), model_atlas_ = nullptr;
        model_failed_ = true;
        model_geometry_.reset();
        return false;
    }
    SDL_SetTextureBlendMode(model_atlas_, SDL_BLENDMODE_NONE);
    SDL_SetTextureScaleMode(model_atlas_, SDL_ScaleModeLinear);
    if (!model_zbuffer_) {  // the depth-buffered rasterizer samples the atlas on the CPU; the painter's does not
        g->atlas.clear();
        g->atlas.shrink_to_fit();
    }
    model_geometry_ = g;  // a render still running keeps the previous one alive
    model_wire_ = nullptr;  // project again
    model_shown_ = false;
    log::info("ksphmi.display", fmt::str("vessel 3D: %zu vertices, %zu triangles, atlas %dx%d (%zu textures, %d px cells), built in %.1f ms",
                                  g->pos.size(), g->tris.size() / 3, size, size, g->textures, g->atlas_cell, (monotonic() - t0) * 1000));
    return true;
}

void Display::draw_model(const Rect& plot, const VesselWire& wire, double spin, double pulse, double marker) {
    model_target_used_ = true;
    const ModelGeometry& geometry = *model_geometry_;
    // The model goes into a plot-sized texture at VESSEL_MODEL_HZ: tens of thousands of triangles are projected and
    // drawn 15 times a second, and every frame in between copies one texture (on the Pi a 51 000 triangle vessel
    // submitted every frame cost 10 ms of draw and 5 ms of present, 2026-12-04).
    // Depth-buffered (default, docs/hmi.rst "VESSEL 3D model"): projected and rasterized with a z-buffer on the CPU by
    // model_renderer_'s thread, then only the changed rectangle is uploaded into a streaming texture. The painter's
    // fallback ([display] vessel_depth = "painter", or no streaming texture) submits sorted triangles into a target
    // texture: wrong wherever a part encloses another (interstages, fairings, engine mounts: black triangles).
    const bool zbuffer = model_zbuffer_ && !geometry.atlas.empty() && !model_stream_failed_;
    if (model_target_ && model_target_stream_ != zbuffer) c_.flush(), gpu::destroy(model_target_), model_target_ = nullptr;
    if (!(zbuffer ? model_stream_failed_ : model_target_failed_) && (!model_target_ || model_tw_ != plot.w || model_th_ != plot.h)) {
        c_.flush();  // the batch may still use the old target
        if (model_target_) gpu::destroy(model_target_), model_target_ = nullptr;
        model_target_ = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888,
                                    zbuffer ? SDL_TEXTUREACCESS_STREAMING : SDL_TEXTUREACCESS_TARGET, plot.w, plot.h);
        model_target_stream_ = zbuffer;
        if (model_target_) {
            SDL_SetTextureBlendMode(model_target_, SDL_BLENDMODE_NONE);  // opaque: the plot's own black is inside it
        } else if (zbuffer) {
            log::warning("ksphmi.display", fmt::str("vessel 3D: no %dx%d streaming texture (%s): painter's sort instead",
                                                    plot.w, plot.h, SDL_GetError()));
            model_stream_failed_ = true;
        } else {
            log::warning("ksphmi.display", fmt::str("vessel 3D: no %dx%d target texture (%s): the model is drawn every frame",
                                                    plot.w, plot.h, SDL_GetError()));
            model_target_failed_ = true;
        }
        model_tw_ = plot.w, model_th_ = plot.h;
        model_wire_ = nullptr;  // render it again
        model_shown_ = false;
    }
    if (zbuffer && model_target_) {
        draw_model_depth_buffered(plot, wire, spin, pulse, marker);
    } else {
        const bool changed = model_wire_ != &wire || model_mode_ != vessel_mode_ || !(model_plot_ == plot) ||
                             (spin_hold_ && spin != model_spin_);
        const bool due = changed || model_wire_ == nullptr || now_ - model_at_ >= 1.0 / VESSEL_MODEL_HZ || now_ < model_at_;
        if (due) {
            const double t0 = monotonic();
            // Projected in the texture's own pixels when there is one; the overlay is in screen pixels.
            const Rect into = model_target_ ? Rect(0, 0, plot.w, plot.h) : plot;
            const WireProjection proj = fit_vessel_wire(wire, into.x, into.y, into.w, into.h, spin);
            project_model(geometry, wire, vessel_mode_, proj, model_frame_);
            WireProjection screen = proj;
            screen.ox += plot.x - into.x, screen.oy += plot.y - into.y;
            model_overlay_ = vessel_overlay(wire, screen, pulse, marker);
            ++model_projections_;
            model_wire_ = &wire, model_mode_ = vessel_mode_, model_plot_ = plot, model_at_ = now_, model_spin_ = spin;
            const double t1 = monotonic();
            ++model_stats_.renders;
            model_stats_.project_ms += (t1 - t0) * 1000;
            if (model_target_) {
                SDL_Texture* previous = SDL_GetRenderTarget(c_.renderer());
                const Rect keep = c_.clip();
                c_.set_clip(Rect(0, 0, c_.w, c_.h));
                c_.set_target(model_target_);
                SDL_SetRenderDrawColor(c_.renderer(), 0, 0, 0, 255);
                SDL_RenderClear(c_.renderer());  // a clear never blends: no draw blend mode to set (or leak)
                if (!model_frame_.indices.empty())
                    SDL_RenderGeometry(c_.renderer(), model_atlas_, reinterpret_cast<const SDL_Vertex*>(model_frame_.verts.data()),
                                       int(model_frame_.verts.size()), model_frame_.indices.data(), int(model_frame_.indices.size()));
                c_.set_target(previous);
                c_.set_clip(keep);
                model_stats_.render_ms += (monotonic() - t1) * 1000;
            }
        }
        c_.flush();
        if (model_target_) {
            c_.image(model_target_, float(plot.x), float(plot.y), float(plot.w), float(plot.h));
        } else if (!model_frame_.indices.empty()) {
            SDL_RenderGeometry(c_.renderer(), model_atlas_, reinterpret_cast<const SDL_Vertex*>(model_frame_.verts.data()),
                               int(model_frame_.verts.size()), model_frame_.indices.data(), int(model_frame_.indices.size()));
        }
    }
    for (const WireSegment& l : model_overlay_.lines) {
        const Color c{uint8_t(l.argb >> 16), uint8_t(l.argb >> 8), uint8_t(l.argb), 255};
        if (l.black_box)
            c_.fill_rect(float(l.a.first), float(l.a.second), float(l.b.first - l.a.first), float(l.b.second - l.a.second), c);
        else
            c_.line(Pt{float(l.a.first), float(l.a.second)}, Pt{float(l.b.first), float(l.b.second)}, std::max(1.0f, float(c_.u * .12)), c);
    }
}

void Display::draw_model_depth_buffered(const Rect& plot, const VesselWire& wire, double spin, double pulse, double marker) {
    // What the shown image depends on besides the spin: a new mode, plot or held angle is rendered at once on this
    // thread (one slow frame on a button press); the spin, new fuel states and the like go through the render thread,
    // whose result is shown one render later.
    const bool now = !model_shown_ || model_mode_ != vessel_mode_ || !(model_plot_ == plot) || (spin_hold_ && spin != model_spin_);
    const bool due = now || model_wire_ != &wire || now_ - model_at_ >= 1.0 / VESSEL_MODEL_HZ || now_ < model_at_;
    auto job = [&] {
        ModelRenderer::Job j;
        j.geometry = model_geometry_;
        j.tint = model_part_tints(wire, vessel_mode_);
        j.proj = fit_vessel_wire(wire, 0, 0, plot.w, plot.h, spin);
        j.w = plot.w, j.h = plot.h;
        model_wire_ = &wire, model_mode_ = vessel_mode_, model_plot_ = plot, model_at_ = now_, model_spin_ = spin;
        return j;
    };
    if (now) model_renderer_->render_now(job());
    else if (due && model_renderer_->idle()) model_renderer_->start(job());
    if (model_renderer_->ready()) {  // upload the finished render: the rectangle it changed
        const double t0 = monotonic();
        ModelRaster& r = model_renderer_->raster();
        const ModelRaster::Box d = r.dirty;
        if (!d.empty() && r.w == plot.w && r.h == plot.h) {
            c_.flush();  // the batch may still copy the texture's previous contents
            const SDL_Rect rect{d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0};
            SDL_UpdateTexture(model_target_, &rect, r.color.data() + size_t(d.y0) * size_t(r.w) + size_t(d.x0), r.w * 4);
        }
        r.dirty = {};
        WireProjection screen = model_renderer_->job().proj;
        screen.ox += plot.x, screen.oy += plot.y;
        model_overlay_ = vessel_overlay(wire, screen, pulse, marker);
        ++model_projections_;
        ++model_stats_.renders;
        model_stats_.project_ms += model_renderer_->ms();  // the render thread's projection and z-buffer
        model_stats_.render_ms += (monotonic() - t0) * 1000;  // this thread's upload
        model_renderer_->take();
        model_shown_ = true;
    }
    c_.flush();
    c_.image(model_target_, float(plot.x), float(plot.y), float(plot.w), float(plot.h));
}

void Display::vessel_wire(const Rect& area, const VesselWire& wire, const std::shared_ptr<const VesselModel>& model) {
    const double u = c_.u;
    c_.fill_rect(float(area.x), float(area.y), float(area.w), float(area.h), Color{0, 0, 0});  // Vessel Viewer's black
    const double legend_h = 4.0 * u;
    Rect plot = Rect::f(area.x + .4 * u, area.y + .4 * u, area.w - .8 * u, area.h - legend_h - .6 * u);
    const bool offer_3d = model_allowed_ && !c_.retro && model && model->revision() == wire.revision;  // one-hue skins: wire only
    // The caption line (3D / WIRE, or why REAL shows the wireframe) gets its own row above the drawing: the craft was
    // drawn over "NO 3D VIEW HERE: WIREFRAME" (visual QA 2026-12-05).
    const bool will_3d = vessel_mode_ == VesselMode::Real || (vessel_mode_ != VesselMode::Wire && model_chosen_);
    const bool caption = (offer_3d && !vessel_mode_plain(vessel_mode_)) ||
                         (vessel_mode_ == VesselMode::Real && !(offer_3d && will_3d && model_ready(model)));
    // The main portrait canvas letters the caption at the VALUE_FLOOR size (visual QA CL-10, K1-29, K2-04, SP-07:
    // ~9 px there), and its row is always kept clear: the mini panel's craft covered "WIREFRAME" (AP-02).
    const float caption_units = main_portrait(c_) ? VALUE_FLOOR : 1.4f;
    const double caption_row = caption_units * u + .6 * u;
    const double caption_y = plot.y + .1 * u;
    if (caption && plot.h > 3 * caption_row) plot.y += int(caption_row), plot.h -= int(caption_row);
    model_drawn_ = false;
    if (plot.w > 4 && plot.h > 4) {
        vessel_spinning_ = !spin_hold_;
        const double spin = spin_hold_ ? *spin_hold_ : std::fmod(now_ * VESSEL_SPIN_DEG_PER_S, 360.0);
        const double pulse = spin_hold_ ? .25 : now_ / VESSEL_PULSE_SECONDS;  // a held frame holds the pulse
        const double marker = std::clamp(std::min(plot.w, plot.h) * .022, 2.0, std::max(2.0, .75 * u));
        // REAL is the 3D model whatever the 3D switch says, WIRE always the wireframe, the data modes follow the switch
        // (Ctrl+7, numpad Enter, the VESSEL scene's 3D button).
        const bool want_3d = vessel_mode_ == VesselMode::Real || (vessel_mode_ != VesselMode::Wire && model_chosen_);
        if (offer_3d && want_3d && model_ready(model)) {
            draw_model(plot, wire, spin, pulse, marker);
            model_drawn_ = true;
        } else {
            const bool changed = wire_drawn_ != &wire || wire_mode_ != vessel_mode_ || plot.w != wire_raster_.width() ||
                                 plot.h != wire_raster_.height() || (spin_hold_ && spin != wire_spin_) ||
                                 wire_retro_ != c_.retro.has_value();
            if (changed || now_ - wire_at_ >= 1.0 / VESSEL_WIRE_HZ || now_ < wire_at_) {
                if (plot.w != wire_raster_.width() || plot.h != wire_raster_.height()) wire_raster_.resize(plot.w, plot.h);
                wire_lines_ = draw_vessel_wire(wire_raster_, wire, vessel_mode_, spin, pulse, marker);
                ++wire_rasters_;
                wire_drawn_ = &wire, wire_mode_ = vessel_mode_, wire_at_ = now_, wire_spin_ = spin;
                wire_retro_ = c_.retro.has_value();
                c_.flush();  // the batch may still hold last frame's copy of the texture
                if (!wire_texture_ || wire_tw_ != plot.w || wire_th_ != plot.h) {
                    if (wire_texture_) gpu::destroy(wire_texture_);
                    wire_texture_ = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                                      plot.w, plot.h);
                    if (wire_texture_) SDL_SetTextureBlendMode(wire_texture_, SDL_BLENDMODE_NONE);
                    wire_tw_ = plot.w, wire_th_ = plot.h;
                }
                if (wire_texture_ && c_.retro) {  // the raster's colours carry data: onto the ramp by brightness
                    retro_pixels_.assign(wire_raster_.pixels(), wire_raster_.pixels() + size_t(plot.w) * size_t(plot.h));
                    retro_quantise(retro_pixels_.data(), retro_pixels_.size(), *c_.retro);
                    SDL_UpdateTexture(wire_texture_, nullptr, retro_pixels_.data(), plot.w * 4);
                } else if (wire_texture_)
                    SDL_UpdateTexture(wire_texture_, nullptr, wire_raster_.pixels(), plot.w * 4);
            }
            if (wire_texture_) {
                const Canvas::RetroTextures ramp(c_);  // quantised above in a one-hue skin
                c_.image(wire_texture_, float(plot.x), float(plot.y), float(plot.w), float(plot.h));
            }
        }
        if (offer_3d && !vessel_mode_plain(vessel_mode_)) {  // which view a data mode shows, when there is a choice
            const std::string tag = model_drawn_ ? "3D" : "WIRE";
            c_.text(tag, caption_units, Color{150, 156, 162}, plot.x + .6 * u, caption_y);
        } else if (vessel_mode_ == VesselMode::Real && !model_drawn_ && !(c_.retro && c_.retro->flat)) {  // REAL without a model: the wireframe, and why
            const std::string note = model_allowed_ ? "NO 3D MODEL YET: WIREFRAME" : "NO 3D VIEW HERE: WIREFRAME";
            c_.text(note, fit_units(c_, note, caption_units, plot.w - 1.2 * u, .8f), Color{150, 156, 162}, plot.x + .6 * u, caption_y);
        }
    }
    // The legend of the chosen mode: Vessel Viewer's own colours, light lettering on the black well.
    const Color ink{196, 200, 204}, dim{120, 126, 132};
    const double ly = area.bottom() - legend_h + .2 * u, lx = area.x + 1.2 * u, lr = area.right() - 1.2 * u;
    const double bar_h = 1.0 * u, label_y = ly + bar_h + .35 * u;
    auto swatch = [&](double x, Rgb rgb, const std::string& name, double cell) {
        const double sw = std::min(1.6 * u, cell * .25);
        c_.fill_rect(float(x), float(ly), float(sw), float(bar_h), Color{rgb.r, rgb.g, rgb.b});
        c_.text(name, fit_units(c_, name, VALUE_FLOOR, cell - sw - .8 * u, .9f), ink, x + sw + .4 * u, ly + bar_h / 2, Anchor::MidLeft);
    };
    auto gradient_bar = [&](double x0, double x1, const std::function<Rgb(double)>& color) {
        const int steps = 32;
        const double step = (x1 - x0) / steps;
        for (int i = 0; i < steps; ++i) {
            const Rgb c = color(i / double(steps - 1));
            c_.fill_rect(float(x0 + i * step), float(ly), float(step + 1), float(bar_h), Color{c.r, c.g, c.b});
        }
    };
    switch (vessel_mode_) {
        case VesselMode::Real:
        case VesselMode::Wire: break;  // the vessel's own look: nothing to explain
        case VesselMode::Fuel: {
            const double split = lx + (lr - lx) * .26;
            swatch(lx, vv_fuel_color(-1), "NONE", split - lx);
            gradient_bar(split, lr, [](double f) { return vv_fraction_color(f); });
            const float units = fit_units(c_, "EMPTY  RESOURCES  FULL", VALUE_FLOOR, lr - split);  // S-024: 2.2u
            c_.text("EMPTY", units, dim, split, label_y);
            c_.text("RESOURCES", units, ink, (split + lr) / 2, label_y, Anchor::MidTop);
            c_.text("FULL", units, dim, lr, label_y, Anchor::TopRight);
            break;
        }
        case VesselMode::Heat: {
            gradient_bar(lx, lr, [](double f) { return vv_heat_color(int(std::lround(f * 1000))); });
            const float units = fit_units(c_, "100  % OF MAX TEMP  100", VALUE_FLOOR, lr - lx);
            c_.text("0", units, dim, lx, label_y);
            c_.text("% OF MAX TEMP", units, ink, (lx + lr) / 2, label_y, Anchor::MidTop);
            c_.text("100", units, dim, lr, label_y, Anchor::TopRight);
            break;
        }
        case VesselMode::State: {
            static const char* const names[] = {"ROOT", "ACTIVE", "IDLE", "OFF", "DEAD"};
            const Rgb colors[] = {vv_state_color(true, 'i'), vv_state_color(false, 'a'), vv_state_color(false, 'i'),
                                  vv_state_color(false, 'd'), vv_state_color(false, 'x')};
            const double cell = (lr - lx) / 5;
            for (int i = 0; i < 5; ++i) swatch(lx + i * cell, colors[i], names[i], cell);
            break;
        }
    }
}

void Display::kerbal_card(const Rect& area, const Snapshot& s, const VesselStyle& style) {
    // A kerbal on EVA has no parts to draw: who it is instead (name, trait, experience level), with a helmet badge.
    // S-022: a card too short for the stacked layout (about 30u: the card moved under a collapsed NEXT EVENTS) puts
    // the badge on the left and the lines beside it.
    const double u = c_.u;
    const bool beside = area.h < 30 * u && area.w > 1.5 * area.h;
    const double badge = beside ? std::min(area.h * .30, area.w * .12) : std::min(area.w * .16, area.h * .17);
    const double cx = beside ? area.x + 2 * u + badge * 1.1 : area.centerx(), by = beside ? area.centery() : area.y + area.h * .26;
    const float line = std::max(1.0f, float(.25 * u));
    c_.circle(float(cx), float(by), float(badge), style.empty);
    c_.ring(float(cx), float(by), float(badge), line, style.outline);
    const Rect visor = Rect::f(cx - badge * .62, by - badge * .38, badge * 1.24, badge * .78);
    c_.rounded_rect(visor, float(badge * .3), style.fuel);
    const Rect glass = visor.inflate(-std::max(2.0, badge * .1), -std::max(2.0, badge * .1));
    c_.rounded_rect(glass, float(badge * .22), style.background);
    // K1-13 / K2-26 / SP-17 (visual QA 2026-12-06): the empty visor read as a missing picture. A kerbal's face behind
    // the glass: green skin, two round eyes and a grin, drawn from shapes (no game art).
    {
        const Rect face = glass.inflate(-std::max(1.0, badge * .05), -std::max(1.0, badge * .05));
        c_.rounded_rect(face, float(badge * .2), Color{118, 186, 74});
        const double ex = face.w * .2, ey = face.y + face.h * .4, er = std::max(1.5, face.h * .17);
        for (double sx : {-1.0, 1.0}) {
            c_.circle(float(face.centerx() + sx * ex), float(ey), float(er), Color{244, 244, 236});
            c_.circle(float(face.centerx() + sx * ex + er * .25), float(ey + er * .1), float(er * .45), Color{16, 18, 16});
        }
        std::vector<Pt> grin;
        const double gw = face.w * .26, gy = face.y + face.h * .7, gh = face.h * .12;
        for (int i = 0; i <= 12; ++i) {
            const double t = i / 12.0 * 2 - 1;  // -1..1 across the mouth
            grin.push_back(Pt{float(face.centerx() + t * gw), float(gy + (1 - t * t) * gh)});
        }
        c_.polyline(grin, false, std::max(1.0f, float(badge * .05)), Color{30, 52, 22});
    }
    // The lines: centred under the badge, or left-aligned beside it and centred on it vertically (measured first).
    const double tx = beside ? cx + badge + 3 * u : cx, room = beside ? area.right() - u - tx : area.w - 2 * u;
    const Anchor anchor = beside ? Anchor::TopLeft : Anchor::MidTop;
    const std::string name = upper_text(s.vessel.empty() ? "Kerbal" : s.vessel);
    const std::string trait = s.kerbal ? upper_text(s.kerbal->trait) : "";
    const int level = s.kerbal && s.kerbal->level ? std::clamp(*s.kerbal->level, 0, 5) : -1;
    const double d = std::min(1.0 * u, (beside ? room * 2 : room) / 14), step = 3.2 * d;
    auto lines = [&](double y, bool draw) {
        // S-022: the name at CRITICAL 4.6u, the trait 2.6u, the level 2.2u (each only shrinks to fit the card).
        y = c_.text(name, fit_units(c_, name, 4.6f, room), style.text, tx, y, anchor).bottom() + .6 * u;
        if (!trait.empty()) y = c_.text(trait, fit_units(c_, trait, 2.6f, room), style.fuel, tx, y, anchor).bottom() + .9 * u;
        if (level >= 0) {  // five diamonds, the level's lit (KSP's stars)
            const double x0 = beside ? tx + d : cx - 2 * step;
            for (int i = 0; i < 5 && draw; ++i) {
                const float x = float(x0 + i * step), yy = float(y + d);
                const std::vector<Pt> diamond = {{x, float(yy - d)}, {float(x + d), yy}, {x, float(yy + d)}, {float(x - d), yy}};
                c_.polygon(diamond, i < level ? style.fuel : style.empty);
                c_.polyline(diamond, true, std::max(1.0f, float(.12 * u)), style.outline);
            }
            y += 2 * d + .5 * u;
            y = c_.text(fmt::str("LEVEL %d", level), VALUE_FLOOR, style.text, tx, y, anchor).bottom();
        }
        return y;
    };
    double top = by + badge + 1.4 * u;
    if (beside) {
        double height;
        {
            Canvas::Measure measure(c_);
            height = lines(0, false);
        }
        top = by - height / 2;
    }
    lines(top, true);
}

void Display::vessel_contents(const Rect& area, const Snapshot& s, const VesselStyle& style) {
    const double u = c_.u;
    const Rect previous_clip = c_.clip();
    c_.set_clip(previous_clip.clip(area));
    if (s.eva()) {
        kerbal_card(area, s, style);
        c_.set_clip(previous_clip);
        return;
    }
    if (s.vessel_wire) {
        vessel_wire(area, *s.vessel_wire, s.vessel_model);
        c_.set_clip(previous_clip);
        return;
    }
    if (vessel_mode_ == VesselMode::State) {
        // The older side view has fuel and heat only: say so instead of repeating FUEL (user, 2026-12-04).
        c_.text("STATE VIEW NEEDS KSPSERIALIO 0.19.11",
                1.6, style.text, area.centerx(), area.centery() - 1.2 * u, Anchor::Center);
        c_.text("INSTALL THE NEW PLUGIN IN GAMEDATA", 1.2, style.text, area.centerx(), area.centery() + 1.4 * u, Anchor::Center);
        c_.set_clip(previous_clip);
        return;
    }
    const bool heat = vessel_mode_ == VesselMode::Heat;  // the side view has fuel and heat only
    const double legend_h = 3.4 * u;
    const Rect plot = Rect::f(area.x + .6 * u, area.y + .6 * u, area.w - 1.2 * u, area.h - legend_h - 1.2 * u);
    const VesselView* view = s.vessel_view.get();
    // Derived materials: bare metal between the well and the outline colour, tank walls a little darker, edges
    // halfway to the background, so every skin's palette (the green CRT too) keeps its own hue.
    const Color metal = mix(style.empty, style.outline, .42), tank = mix(style.empty, style.outline, .22);
    const Color edge = mix(style.outline, style.background, .5), grid = mix(style.background, style.outline, .09);
    if (!view || view->parts.empty()) {
        c_.text("NO VESSEL DATA", 1.5, style.text, plot.centerx(), plot.centery(), Anchor::Center);
    } else {
        double x0 = 1e18, x1 = -1e18, y0 = 1e18, y1 = -1e18, d0 = 1e18, d1 = -1e18;
        for (const VesselPart& p : view->parts) {
            for (const Point2& q : p.hull)
                x0 = std::min(x0, q.first), x1 = std::max(x1, q.first), y0 = std::min(y0, q.second), y1 = std::max(y1, q.second);
            d0 = std::min(d0, p.depth), d1 = std::max(d1, p.depth);
        }
        const double inner_w = plot.w - 1.0 * u, inner_h = plot.h - 2.6 * u;  // room for the scale bar
        const double scale = std::min(inner_w / std::max(x1 - x0, .01), inner_h / std::max(y1 - y0, .01));
        const double cx = plot.x + plot.w / 2.0, cy = plot.y + inner_h / 2.0 + .3 * u, mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
        // A faint grid every `step` metres (1, 2, 5, 10, ...) and a scale bar of one step.
        const double target = 4.5 * u / scale;  // metres between lines, about 4.5u apart
        double step = 0.5;
        for (double decade = .1; step < target && decade < 1e5; decade *= 10)
            for (double k : {1.0, 2.0, 5.0})
                if (step < target) step = k * decade;
        const double pitch = step * scale;
        if (pitch >= 6) {
            const float gw = std::max(1.0f, float(.08 * u));
            for (double gx = cx - std::floor((cx - plot.x) / pitch) * pitch; gx <= plot.right(); gx += pitch)
                c_.line({float(gx), float(plot.y)}, {float(gx), float(plot.bottom())}, gw, grid);
            for (double gy = cy - std::floor((cy - plot.y) / pitch) * pitch; gy <= plot.bottom(); gy += pitch)
                c_.line({float(plot.x), float(gy)}, {float(plot.right()), float(gy)}, gw, grid);
            const float sx = float(plot.x + .8 * u), sy = float(plot.bottom() - .9 * u), lw2 = std::max(1.0f, float(.14 * u));
            c_.line({sx, sy}, {float(sx + pitch), sy}, lw2, style.text);
            c_.line({sx, sy - float(.4 * u)}, {sx, sy + float(.4 * u)}, lw2, style.text);
            c_.line({float(sx + pitch), sy - float(.4 * u)}, {float(sx + pitch), sy + float(.4 * u)}, lw2, style.text);
            c_.text(fmt::str("%g m", step), 1.1, style.text, sx + pitch + .6 * u, sy, Anchor::MidLeft);
        }
        const float lw = std::max(1.0f, float(.1 * u));
        for (size_t index : vessel_draw_order(*view)) {
            const VesselPart& part = view->parts[index];
            std::vector<Point2> screen;
            std::vector<Pt> pts;
            for (const Point2& q : part.hull) {
                screen.push_back({cx + (q.first - mx) * scale, cy - (q.second - my) * scale});
                pts.push_back(Pt{float(screen.back().first), float(screen.back().second)});
            }
            // Farther parts (radial ones behind the stack) a little darker: depth without a 3D model.
            const double far = d1 - d0 > 1e-3 ? (part.depth - d0) / (d1 - d0) : 0;
            const double dim = 1 - .28 * far;
            if (heat) {
                shaded(screen, heat_color(part.heat), dim);
                if (part.heat >= 85) c_.polyline(pts, true, float(.35 * u), Color{255, 80, 40, 150});  // glowing hot
                c_.polyline(pts, true, lw, style.heat_outline);
                continue;
            }
            shaded(screen, part.fuel >= 0 ? tank : metal, dim);
            if (part.fuel > 0) {
                double top = 1e18, bottom = -1e18;
                for (const Point2& q : screen) top = std::min(top, q.second), bottom = std::max(bottom, q.second);
                const double level = bottom - (bottom - top) * part.fuel / 100.0;
                const auto fill = clip_below(screen, level);
                if (fill.size() >= 3) {
                    shaded(fill, style.fuel, dim);
                    double l = 1e18, r = -1e18;  // the surface: a bright line across the tank at the level
                    for (const Point2& q : fill)
                        if (std::fabs(q.second - level) < .5) l = std::min(l, q.first), r = std::max(r, q.first);
                    if (part.fuel < 100 && r > l)
                        c_.line({float(l), float(level)}, {float(r), float(level)}, std::max(1.0f, float(.14 * u)),
                                mix(style.fuel, Color{255, 255, 255}, .55));
                }
            }
            c_.polyline(pts, true, lw, edge);
        }
    }
    // legend: swatches drawn like the parts
    const double ly = area.bottom() - legend_h + .4 * u, lx = area.x + 1.5 * u, lr = area.right() - 1.5 * u;
    const double bar_h = 1.0 * u;
    if (heat) {
        const int steps = 40;
        const double step = (lr - lx) / steps;
        for (int i = 0; i < steps; ++i)
            c_.fill_rect(float(lx + i * step), float(ly), float(step + 1), float(bar_h), heat_color(i * 100 / (steps - 1)));
        c_.text("0", 1.1, style.text, lx, ly + bar_h + .3 * u);
        c_.text("% OF MAX TEMP", 1.1, style.text, (lx + lr) / 2, ly + bar_h + .3 * u, Anchor::MidTop);
        c_.text("100", 1.1, style.text, lr, ly + bar_h + .3 * u, Anchor::TopRight);
    } else {
        static const char* const names[] = {"FUEL", "EMPTY", "NO TANK"};
        const Color colors[] = {style.fuel, tank, metal};
        const double cell = (lr - lx) / 3, sw = std::min(2.4 * u, cell * .3);
        for (int i = 0; i < 3; ++i) {
            const double x = lx + i * cell;
            shaded({{x, ly}, {x + sw, ly}, {x + sw, ly + bar_h * 1.3}, {x, ly + bar_h * 1.3}}, colors[i], 1);
            c_.text(names[i], 1.1, style.text, x + sw + .5 * u, ly + bar_h * .65, Anchor::MidLeft);
        }
    }
    c_.set_clip(previous_clip);
}

void Display::choose_skin(const std::string& name) {
    if (name.empty() || known_skin(name)) choice_.press(name);
}

Rect Display::orbit_text(const std::string& s, float units, Color color, double x, double y, Anchor a) {
    color = orbit_ink(color);
    if (orbit_label) return orbit_label(s, units, color, x, y, a);
    return c_.text(s, units, color, x, y, a);
}

Display::~Display() {
    for (auto& [key, texture] : gauge_faces_) gpu::destroy(texture);
    if (descent_map_) gpu::destroy(descent_map_);
    if (wire_texture_) gpu::destroy(wire_texture_);
    if (camera_texture_) gpu::destroy(camera_texture_);
    for (SDL_Texture* t : scansat_texture_)
        if (t) gpu::destroy(t);
    if (model_atlas_) gpu::destroy(model_atlas_);
    if (model_target_) gpu::destroy(model_target_);
    free_layer();
}

void Display::free_layer() {
    if (layer_) gpu::destroy(layer_), layer_ = nullptr;
    if (under_) gpu::destroy(under_), under_ = nullptr;
    under_w_ = under_h_ = 0;
    layer_valid_ = false;
}

bool Display::set_layer_cache(bool on) {
    layer_cache_ = on && SDL_RenderTargetSupported(c_.renderer());
    if (!layer_cache_) free_layer();
    return layer_cache_;
}

void Display::release_unused() {
    // Per-scene GPU textures go with their scene: MAP VIEW's sphere caches (up to a view-sized target per body) and
    // the VESSEL 3D render target are made again, once, when the scene is shown again.
    if (!map_drawn_ && map_renderer_) c_.flush(), map_renderer_.reset();
    if (!model_target_used_ && model_target_) {
        c_.flush();
        gpu::destroy(model_target_), model_target_ = nullptr;
        model_tw_ = model_th_ = 0;
        model_wire_ = nullptr;  // render it again
        model_shown_ = false;
    }
    if (!camera_drawn_ && camera_texture_) {
        c_.flush();
        gpu::destroy(camera_texture_), camera_texture_ = nullptr;
        camera_tw_ = camera_th_ = 0;
        camera_uploaded_ = nullptr;
    }
    if (!scansat_drawn_ && (scansat_texture_[0] || scansat_texture_[1])) {
        c_.flush();
        for (size_t i = 0; i < scansat_texture_.size(); ++i) {
            if (scansat_texture_[i]) gpu::destroy(scansat_texture_[i]), scansat_texture_[i] = nullptr;
            scansat_tw_[i] = scansat_th_[i] = 0, scansat_uploaded_[i].clear();
        }
    }
    map_drawn_ = model_target_used_ = camera_drawn_ = scansat_drawn_ = false;
}

void Display::draw(const Snapshot& snap, double now) {
    now_ = now;
    release_unused();
    vessel_spinning_ = false;
    // The source's art is kept while a sample lacks it, but never shown for another source: a switch between the
    // game and the simulator drops it, and the screens draw the bundled illustrations until the new source sends its
    // own (user, 2026-12-04: the simulator's Kerbin stayed on the game's LINK SEARCH screen).
    if (held_art_.take(snap.source_label, snap.body_looks, snap.body_details, snap.body_reliefs, snap.game_art)) {
        log::info("ksphmi.display", "body looks and game art dropped: the source is now " +
                                         (snap.source_label.empty() ? std::string("the game") : snap.source_label));
        OrbitArt::set_looks(nullptr), OrbitArt::set_details(nullptr), OrbitArt::set_reliefs(nullptr);
        game_art_ = fixed_game_art_;
    }
    if (snap.body_looks) OrbitArt::set_looks(snap.body_looks);
    if (snap.body_details) OrbitArt::set_details(snap.body_details);
    if (snap.body_reliefs) OrbitArt::set_reliefs(snap.body_reliefs);
    // A pixel skin (retro_pixel.hpp) draws the whole frame on a logical canvas: chosen before the layer, which has
    // the canvas's size. The frame is copied to the screen once, at the end (present_pixels).
    resolve_skin(snap);
    if (const int px = pixel_scale_of(skin_, c_.real_w(), c_.real_h()); px != c_.pixels()) {
        c_.flush();
        free_layer();
        if (!c_.set_pixels(px)) {
            log::warning("ksphmi.display", "skin " + skin_ + ": no logical render target (" + SDL_GetError() + "), showing terminal");
            pixels_failed_ = true;
            resolve_skin(snap);
        }
    }
    if (c_.pixels() > 1) c_.set_target(nullptr);
    layer_valid_ = false;
    if (layer_cache_ && !layer_) {
        layer_ = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, c_.w, c_.h);
        if (layer_) {
            SDL_SetTextureBlendMode(layer_, SDL_BLENDMODE_NONE);
        } else {
            log::warning("ksphmi.display", std::string("layer cache off: ") + SDL_GetError());
            layer_cache_ = false;
        }
    }
    if (!layer_cache_) {
        draw_screen(snap, now);
        c_.present_pixels();
        return;
    }
    // Everything goes into the layer; the NavBall reports its globe square just before drawing the globe, so
    // the pixels under it (panel, apollo bezel well) can be put back before each NavBall-only frame.
    c_.set_target(layer_);
    navball_.before_globe = [this](const Rect& square) { capture_under_globe(square); };
    draw_screen(snap, now);
    navball_.before_globe = nullptr;
    c_.set_target(nullptr);
    c_.blit(layer_, Rect(0, 0, c_.w, c_.h), Rect(0, 0, c_.w, c_.h));
    c_.flush();
    c_.present_pixels();
}

void Display::capture_under_globe(const Rect& square) {
    const Rect s = Rect(0, 0, c_.w, c_.h).clip(square);
    if (s.w <= 0 || s.h <= 0) return;
    if (!under_ || under_w_ != s.w || under_h_ != s.h) {
        if (under_) gpu::destroy(under_);
        under_ = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, s.w, s.h);
        under_w_ = under_ ? s.w : 0, under_h_ = under_ ? s.h : 0;
        if (!under_) return;
        SDL_SetTextureBlendMode(under_, SDL_BLENDMODE_NONE);
    }
    c_.set_target(under_);
    c_.blit(layer_, s, Rect(0, 0, s.w, s.h));
    c_.set_target(layer_);
    under_rect_ = s;
    layer_valid_ = true;
}

bool Display::animate() {
    if (!layer_cache_ || !layer_valid_ || popup_rect_.w > 0) return false;
    if (c_.pixels() > 1) c_.set_target(nullptr);  // the logical canvas again (present_pixels left the screen selected)
    c_.blit(layer_, Rect(0, 0, c_.w, c_.h), Rect(0, 0, c_.w, c_.h));
    c_.blit(under_, Rect(0, 0, under_rect_.w, under_rect_.h), under_rect_);
    const Rect keep = c_.clip();
    c_.set_clip(under_rect_);
    if (retro_ && is_retro_skin(skin_)) {  // the wire globe letters its pitch numbers in the skin's face
        const TypefaceScope face(c_, retro_font(retro_->variant()));
        const Canvas::NoTracking untracked(c_);
        navball_.redraw(c_);
        retro_->overlay(c_, under_rect_);
    } else
        navball_.redraw(c_);
    c_.set_clip(keep);
    c_.flush();
    c_.present_pixels();
    return true;
}

void Display::draw_screen(const Snapshot& snap, double now) {
    draw_scene(snap, now);
    source_badge_rect_ = Rect();
    if (!snap.source_label.empty() && !bare_flight(c_, snap)) {  // touch screen in flight: in its status bar
        source_badge(snap.source_label, snap.state == State::Flight);
        c_.flush();
    }
    ship_change_readout(snap);  // after the badge: it takes the free side of it
    c_.flush();
    if (retro_ && is_retro_skin(skin_)) {  // the CRT overlay, last (scanlines and vignette, one static texture)
        retro_->overlay(c_, Rect(0, 0, c_.w, c_.h));
        c_.flush();
    }
}

uint64_t Display::flicker_stamp(double now) const {
    return retro_ && is_retro_skin(skin_) && glyph_flicker_ ? retro_->flicker_stamp(now) : 0;
}

void Display::source_badge(const std::string& label, bool flight) {
    const double u = c_.u;
    // Visual QA AP-17 / SP-26 (2026-12-06): the badge is lettered in the skin's own face (it was the plain sans in
    // every skin) and sits in a free part of the skin's header instead of across its plates.
    const std::string face = skin_typeface(skin_);
    std::optional<TypefaceScope> typeface;
    if (!face.empty()) typeface.emplace(c_, face);
    float units = 2.6f;
    Rect slot;
    if (skin_ == "apollo" && apollo_) slot = apollo_->badge_slot(c_, flight);
    if (skin_ == "steampunk" && steampunk_) slot = steampunk_->badge_slot(c_, flight);
    const double pad = 1.4 * u;
    if (slot.w > 0) units = std::min(units, float(slot.h * .62 / u));
    Font& f = c_.font(units, true);
    const double w = c_.text_width(f, label) + 2 * pad, h = slot.w > 0 ? slot.h : f.height() + 0.6 * u;
    // KSP1 / KSP2 on the main screen's portrait canvas: slot B fills the middle of the first header row, so the badge
    // sits in the second row's free middle (between KSP 1's odometer / the clock and the status button).
    const bool game = skin_ == "ksp1" || skin_ == "ksp2" || is_retro_skin(skin_), second_row = main_portrait(c_) && game;
    double x = second_row ? 58 * u : c_.w / 2.0, y = second_row ? 8.9 * u - h / 2 : 1.0 * u;
    // Visual QA 2026-12-05: at the top centre the badge sat on KSP1 / KSP2's header bar border and on Steampunk's
    // UNIVERSAL TIME plate. Landscape: KSP1 / KSP2 centre it in the bar between the scene name and the status
    // button, Steampunk at the free right end of its name plate.
    if (!main_portrait(c_) && game) x = c_.w * .62, y = 3.5 * u - h / 2;
    if (!main_portrait(c_) && skin_ == "steampunk") x = c_.w * .35 - 1.2 * u - w / 2 - u, y = 3.55 * u - h / 2;
    if (slot.w > 0) x = slot.centerx(), y = slot.y;
    const Rect box = Rect::f(x - w / 2, y, w, h);
    source_badge_rect_ = box.inflate(0.5 * u, 0.5 * u);
    c_.rounded_rect(box.inflate(0.5 * u, 0.5 * u), static_cast<float>(0.9 * u), Color{30, 18, 0, 255});
    c_.layout_box({Canvas::LayoutBox::Cover, box.inflate(u, u), {}, {}, ""});
    c_.rounded_rect(box, static_cast<float>(0.8 * u), Color{255, 176, 40, 255});
    c_.text(label, units, Color{20, 14, 0, 255}, x, box.centery(), Anchor::Center);
}

namespace {
/// The change readout's colours in each skin: its box, the LAST EDIT tag, the labels, and the values by tone.
struct ChangeInks {
    Color fill, border, tag, tag_ink, label, value, better, worse, bad;
};
ChangeInks change_inks(const std::string& skin) {
    using namespace theme;
    if (skin == "ksp2") return {{14, 19, 29}, {85, 94, 118}, {52, 59, 134}, WHITE, {150, 158, 176}, {233, 238, 240},
                                {80, 240, 70}, {255, 186, 72}, {246, 66, 48}};
    if (skin == "ksp1") return {{24, 28, 30}, {70, 78, 84}, {70, 78, 84}, WHITE, {150, 158, 164}, WHITE,
                                {170, 235, 40}, {255, 186, 72}, {246, 66, 48}};
    // Apollo: a dark display window in the light panel, as its segment windows; Steampunk: a dark brass plate
    if (skin == "apollo") return {{18, 22, 18}, {74, 80, 74}, {58, 64, 58}, {224, 230, 218}, {150, 170, 150},
                                  {214, 236, 214}, {110, 255, 130}, {255, 178, 42}, {246, 66, 48}};
    if (skin == "steampunk") return {{26, 17, 10}, {176, 120, 60}, {118, 78, 36}, {244, 227, 188}, {194, 172, 126},
                                     {244, 227, 188}, {130, 220, 110}, {255, 178, 42}, {240, 84, 60}};
    if (const auto v = retro_variant(skin)) {  // one hue (terminal) or a few flat colours: the brightest step is "hot"
        const RetroPalette& p = retro_palette(*v);
        const bool pixel = *v != RetroVariant::Terminal;
        return {p.bg, p.dim, pixel ? p.faint : p.dim, p.value, p.dim, p.ink, p.value, p.hot, p.hot};
    }
    return {PANEL, GRID, ACCENT, BG, LABEL, VALUE, GOOD, WARN, BAD};
}
}  // namespace

void Display::ship_change_readout(const Snapshot& snap) {
    if (bare_flight(c_, snap) || snap.state != State::NoVessel || snap.scene != "vab" || !snap.ship || !snap.ship_change ||
        snap.ship->delta_v_pending)
        return;
    const std::vector<ChangeItem> items = change_items(*snap.ship_change, cfg_.vab.atmosphere_dv, cfg_.vab.twr);
    if (items.empty()) return;
    const double u = c_.u, W = c_.w;
    const bool tall = main_portrait(c_), game = skin_ == "ksp1" || skin_ == "ksp2" || is_retro_skin(skin_);
    const std::string face = skin_typeface(skin_);
    std::optional<TypefaceScope> typeface;
    if (!face.empty()) typeface.emplace(c_, face);
    // The slot: a free part of the skin's header (Apollo / Steampunk: ApolloSkin::change_slot). Landscape KSP and retro
    // skins have one header row: the readout covers slot B (VAB / CONSTRUCTION) and the clock for its 10 seconds.
    enum class Align { Left, Centre, Right } align = Align::Centre;
    Rect slot;
    if ((skin_ == "apollo" || skin_ == "steampunk") && (skin_ == "apollo" ? apollo_ : steampunk_)) {
        slot = (skin_ == "apollo" ? apollo_ : steampunk_)->change_slot(c_);
    } else if (game && tall) {  // the second header row, from the game clock (slot C) to the status button
        double left = 1.3 * u;
        if (std::isfinite(snap.ut) && snap.ut > 0)
            left = 1.8 * u + std::min(40 * u, double(c_.text_width(c_.font(2.6f), fmt::clock(snap.ut, day_hours_)))) + 2 * u;
        slot = Rect::f(left, 6.5 * u, W - 32.6 * u - left, 4.8 * u), align = Align::Left;
    } else if (game) {
        slot = Rect::f(W * .34 - .6 * u, .9 * u, W * .855 - W * .34, 4.6 * u), align = Align::Left;
    } else {  // classic: the subtitle row, right of VEHICLE ASSEMBLY / CONSTRUCTION, above the rule at 11u
        const std::string sub = std::string("VEHICLE ASSEMBLY") + "  \xC2\xB7  " + editor_mode_label(snap.ship->editor_mode);
        const double left = 2.5 * u + c_.text_width(c_.font(3.0f), sub) + 3 * u;
        slot = Rect::f(left, 6.3 * u, W - 2.5 * u - left, 4.4 * u), align = Align::Right;
    }
    // The SIMULATOR badge keeps its place: the readout takes the wider side of it.
    if (source_badge_rect_.w > 0 && slot.collides(source_badge_rect_)) {
        const double l = source_badge_rect_.x - u - slot.x, r = slot.right() - source_badge_rect_.right() - u;
        slot = l >= r ? Rect::f(slot.x, slot.y, l, slot.h) : Rect::f(source_badge_rect_.right() + u, slot.y, r, slot.h);
    }
    if (slot.w <= 0 || slot.h <= 0) return;

    // Fit: the full labels from 2.6u down to 2.2u, then the short ones ("DELTA-V", "TWR") down to 1.95u (the smallest
    // the screens letter), on as many lines as the slot's height holds; then figures drop from the end (parts first).
    const ChangeInks ink = change_inks(skin_);
    const double pad = .9 * u, pad_v = .6 * u, gap = 1.6 * u, inner = .7 * u;
    struct Fit {
        float units = 0;
        bool brief = false;
        size_t count = 0;
        std::vector<std::vector<size_t>> lines;  // item indices per line; the tag opens line 0
        double width = 0, line_h = 0;
    };
    auto tag_of = [](bool brief) { return std::string(brief ? "EDIT" : "LAST EDIT"); };
    auto measure = [&](float units, bool brief, size_t count, Fit& out) {
        Font& f = c_.font(units);
        const double line_h = f.height() + .4 * u;
        const int max_lines = int((slot.h - 2 * pad_v + .4 * u) / line_h + 1e-6);
        const double room = slot.w - 2 * pad;
        auto item_w = [&](size_t i) {
            return c_.text_width(f, brief ? items[i].brief : items[i].label) + inner + c_.text_width(f, items[i].value);
        };
        std::vector<std::vector<size_t>> lines(1);
        double x = c_.text_width(f, tag_of(brief)) + 1.6 * inner, widest = x;
        for (size_t i = 0; i < count; ++i) {
            const double w = item_w(i);
            if (x + gap + w > room) lines.emplace_back(), x = -gap;  // the next line
            if (x + gap + w > room) return false;
            lines.back().push_back(i), x += gap + w, widest = std::max(widest, x);
        }
        if (int(lines.size()) > max_lines) return false;
        out = Fit{units, brief, count, lines, widest, line_h};
        return true;
    };
    Fit fit;
    bool found = false;
    for (size_t count = items.size(); count > 0 && !found; --count)
        for (bool brief : {false, true})
            for (float units = 2.6f; units >= (brief ? 1.949f : 2.199f) && !found; units -= .05f)
                found = measure(units, brief, count, fit);
    if (!found) return;

    const double box_w = fit.width + 2 * pad, box_h = fit.lines.size() * fit.line_h + 2 * pad_v - .4 * u;
    const double x = align == Align::Left ? slot.x : align == Align::Right ? slot.right() - box_w : slot.centerx() - box_w / 2;
    // Landscape KSP and retro skins: the box takes all of slots B and C, so no part of what it covers shows around it.
    const Rect box = game && !tall ? slot : Rect::f(x, slot.centery() - box_h / 2, box_w, box_h);
    if (on_ship_change) on_ship_change(slot, box);
    c_.layout_box({Canvas::LayoutBox::Cover, box, {}, {}, ""});
    c_.rounded_rect(box, float(.6 * u), ink.border);
    const float edge = std::max(1.0f, float(int(.18 * u)));
    c_.rounded_rect(box.inflate(-int(edge), -int(edge)), float(.5 * u), ink.fill);
    Font& f = c_.font(fit.units);
    double y = box.centery() - (fit.lines.size() - 1) * fit.line_h / 2;
    const std::string tag = tag_of(fit.brief);
    const double tag_w = c_.text_width(f, tag) + 1.6 * inner - inner * .6;
    c_.rounded_rect(Rect::f(box.x + pad - .6 * inner, y - fit.line_h / 2 + .15 * u, tag_w, fit.line_h - .3 * u), float(.3 * u), ink.tag);
    c_.text(tag, fit.units, ink.tag_ink, box.x + pad + .2 * inner, y, Anchor::MidLeft);
    for (size_t line = 0; line < fit.lines.size(); ++line, y += fit.line_h) {
        double cx = box.x + pad + (line == 0 ? c_.text_width(f, tag) + 1.6 * inner : -gap);
        for (size_t i : fit.lines[line]) {
            const ChangeItem& item = items[i];
            const Color value = item.tone == ChangeTone::Better ? ink.better
                                : item.tone == ChangeTone::Worse ? ink.worse
                                : item.tone == ChangeTone::Bad   ? ink.bad
                                                                 : ink.value;
            cx += gap;
            const std::string& label = fit.brief ? item.brief : item.label;
            c_.text(label, fit.units, ink.label, cx, y, Anchor::MidLeft);
            cx += c_.text_width(f, label) + inner;
            c_.text(item.value, fit.units, value, cx, y, Anchor::MidLeft);
            cx += c_.text_width(f, item.value);
        }
    }
}

bool Display::has_checklist(const Snapshot& s) {
    return s.ship && (s.ship->has_checks || s.ship->has_limits);
}

Color Display::check_ink(CheckLevel level) const {
    const ChangeInks ink = change_inks(skin_);
    return level == CheckLevel::Bad ? ink.bad : level == CheckLevel::Warn ? ink.worse : level == CheckLevel::Ok ? ink.better : ink.label;
}

namespace {
/// `s` at `units` (shrinking to `least`), shortened with ".." when even that is too wide for `room`.
std::pair<float, std::string> fit_line(Canvas& c, std::string s, float units, float least, double room) {
    while (units > least && c.text_width(c.font(units), s) > room) units -= .05f;
    while (s.size() > 1 && c.text_width(c.font(units), s) > room) {
        s.pop_back();
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();  // whole UTF-8
        while (!s.empty() && s.back() == ' ') s.pop_back();
        if (c.text_width(c.font(units), s + "..") <= room) return {units, s + ".."};
    }
    return {units, s};
}
}  // namespace

void Display::checklist_strip(Canvas& c, const Snapshot& snap, const Rect& area, bool compact) {
    if (!has_checklist(snap) || area.w <= 0 || area.h <= 0) return;
    const std::vector<ChecklistItem> items = preflight_checklist(*snap.ship, cfg_.vab.twr);
    if (items.empty()) return;
    const ChangeInks ink = change_inks(skin_);
    const double u = c.u, gap = .8 * u;
    double top = area.y;
    if (!compact) {  // the summary: "ALL CLEAR" / "2 WARNINGS  1 FAIL" in the worst level's colour
        const auto [units, text] = fit_line(c, checklist_summary(items), std::min(2.6f, float(area.h * .16 / u)), 1.6f, area.w);
        c.text(text, units, check_ink(checklist_worst(items)), area.x, top, Anchor::TopLeft);
        top += c.font(units).height() + .6 * u;
    }
    const Rect chips = Rect::f(area.x, top, area.w, area.bottom() - top);
    if (chips.h < 2 * u) return;
    // As many rows as give the largest lettering (each chip has two lines: the label, then OK or the reason).
    const int n = static_cast<int>(items.size());
    int best_rows = 1;
    float best_units = 0;
    for (int rows = 1; rows <= std::min(n, 4); ++rows) {
        const int cols = (n + rows - 1) / rows;
        const double cw = (chips.w - (cols - 1) * gap) / cols, ch = (chips.h - (rows - 1) * gap) / rows;
        float units = float(std::min(2.6, ch / u * .3));
        for (const ChecklistItem& it : items)  // the label must fit whole; the reason may shrink further or shorten
            while (units > 1.2f && c.text_width(c.font(units), it.label) > cw - 2.2 * u) units -= .05f;
        if (units > best_units + .01f) best_units = units, best_rows = rows;
    }
    const int rows = best_rows, cols = (n + rows - 1) / rows;
    const double cw = (chips.w - (cols - 1) * gap) / cols, ch = (chips.h - (rows - 1) * gap) / rows;
    const float units = best_units, edge = std::max(1.0f, float(int(.18 * u)));
    for (int i = 0; i < n; ++i) {
        const ChecklistItem& it = items[static_cast<size_t>(i)];
        const Rect r = Rect::f(chips.x + (i % cols) * (cw + gap), chips.y + (i / cols) * (ch + gap), cw, ch);
        const Color level = check_ink(it.level);
        Canvas::Owned owned(c, {Canvas::LayoutBox::Key, r, {}, {}, it.label});
        c.rounded_rect(r, float(.5 * u), it.level == CheckLevel::Ok || it.level == CheckLevel::Unknown ? ink.border : level);
        c.rounded_rect(r.inflate(-int(edge), -int(edge)), float(.4 * u), ink.fill);
        c.fill_rect(float(r.x + edge + .3 * u), float(r.y + .25 * ch), float(.5 * u), float(.5 * ch), level);  // the lamp
        const double tx = r.x + 1.4 * u, room = r.right() - .6 * u - tx;
        const double lh = c.font(units).height();
        const double y0 = r.centery() - lh - .1 * u, y1 = r.centery() + .1 * u;
        c.text(it.label, units, ink.label, tx, y0, Anchor::TopLeft);
        const std::string state = it.level == CheckLevel::Ok        ? std::string("OK")
                                  : it.level == CheckLevel::Unknown ? std::string("--")
                                  : !it.reason.empty()              ? it.reason
                                  : it.level == CheckLevel::Bad     ? std::string("FAIL")
                                                                    : std::string("WARN");
        const auto [su, st] = fit_line(c, state, units, std::max(1.2f, units * .7f), room);
        c.text(st, su, level, tx, y1, Anchor::TopLeft);
    }
}

namespace {
/// Each skin's dim value colour for stale telemetry (review R-004).
Color stale_ink_of(const std::string& skin) {
    if (skin == "apollo") return Color{119, 143, 117};     // #778F75
    if (skin == "steampunk") return Color{194, 172, 126};  // #C2AC7E
    if (skin == "ksp1") return Color{182, 190, 193};       // #B6BEC1
    if (skin == "ksp2") return Color{162, 172, 199};       // #A2ACC7
    if (const auto v = retro_variant(skin)) return retro_palette(*v).stale;  // terminal: the DIM step
    return Color{122, 140, 164};                           // classic #7A8CA4
}
}  // namespace

void Display::resolve_skin(const Snapshot& snap) {
    choice_.see_context(snap.skin);  // a changed context skin field releases the key's choice (SkinChoice)
    if (!choice_.key.empty()) set_skin(choice_.key, "keyboard");
    else if (known_skin(snap.skin)) set_skin(snap.skin, "context");
    else if (config_skin_ == "auto") set_skin(auto_skin(snap.game), snap.game.empty() ? "auto" : "auto, game");
    else set_skin(config_skin_, "config");
    if (pixels_failed_ && pixel_scale_of(skin_) > 1) set_skin("terminal", "no logical render target");
}

void Display::draw_scene(const Snapshot& snap, double now) {
    // Stale flight data (no sample for more than 3 s): every live value in the skin's dim value colour, the NavBall
    // frozen with a dim boresight, and a STALE tag on each panel. Cached art is drawn on its own canvases: untouched.
    // A keyboard choice wins; then the simulator's context reply; otherwise the [display] setting, where "auto"
    // follows the game that answers (ksp1 for KSP 1 over kRPC, ksp2 for KSP2 Redux; user 2026-11-16). Each skin keeps
    // its own caches (built lazily, released with the Display), so switching back and forth costs nothing after
    // the first.
    resolve_skin(snap);
    // A one-hue retro skin: the guard stays on the canvas while that skin is shown (also for Display::animate() and
    // the tags and badges drawn after the skin), and comes off with any other skin.
    c_.retro = retro_guard(skin_);
    if (c_.retro) c_.retro->halo = crt_effects_ && !c_.retro->flat;
    else navball_.wire.reset();
    const bool old = snap.state == State::Flight && stale(snap, now);
    struct Restore {
        Canvas& c;
        ~Restore() { c.stale_ink.reset(); }
    } restore{c_};
    // The NavBall keeps its state between frames: Display::animate() redraws it outside draw_scene().
    navball_.stale = old ? std::optional<Color>(stale_ink_of(skin_)) : std::nullopt;
    if (old) c_.stale_ink = stale_ink_of(skin_);
    live_text_.clear();
    if (old) c_.text_log = &live_text_;
    try {
        draw_skin(snap, now);
    } catch (...) {
        c_.text_log = nullptr;
        throw;
    }
    c_.text_log = nullptr;
    if (!old) return;
    c_.stale_ink.reset();
    stale_tags(snap, now);
    c_.flush();
}

void Display::stale_tags(const Snapshot& snap, double now) {
    const double u = c_.u;
    std::vector<Rect> panels;
    if (cockpit_shown_) {
        const CockpitLayout l = cockpit_layout(c_);
        panels = {l.attitude, l.staging, l.recovery, l.systems, l.groups, l.strip};
    } else if (mechjeb_shown_) {
        const MjPage page = mechjeb_input_ ? mechjeb_input_->page() : MjPage::Ascent;
        for (const auto& g : mechjeb_layout(c_, page, mechjeb_path_, mechjeb_input_ ? mechjeb_input_->sheet() : 0,
                                            mechjeb_input_ && mechjeb_input_->home()).groups)
            panels.push_back(g.rect);
    } else if (orbit_scene_shown_) {
        const OrbitSceneLayout l = orbit_scene_layout(c_);
        panels = {l.view, l.data};
    } else if (map_shown_) {
        const MapSceneLayout l = map_scene_layout(c_);
        panels = {l.view, l.data};
    } else if (vessel_scene_shown_) {
        const VesselSceneLayout l = vessel_scene_layout(c_);
        panels = {l.view, l.data};
    } else if (docking_shown_) {
        panels = {docking_scene_layout(c_).view};
    } else if (contracts_shown_) {
        const ContractsSceneLayout l = contracts_scene_layout(c_);
        panels = {l.summary, l.list};
    } else if (glance_shown_) {
        const GlanceSceneLayout l = glance_scene_layout(c_);
        panels = {l.event, l.height, l.apsis[0], l.apsis[1], l.apsis[2]};
    } else if (cameras_shown_) {
        const CamerasSceneLayout l = cameras_scene_layout(c_);
        panels = {l.view, l.side};
    } else if (scansat_shown_) {
        panels = {scansat_scene_layout(c_).map};  // on the picture: the frames' title rows hold live text
    } else {
        FlightLayout l = flight_layout(c_, skin_ == "apollo" || skin_ == "ksp1" || skin_ == "ksp2" || is_retro_skin(skin_));
        if (skin_ != "classic" && eva_card_left(snap)) {  // S-022: ORBIT spans the row, the card is a left panel
            l.orbit.w = l.vessel.right() - l.orbit.x;
            l.vessel = Rect();
        }
        panels = {l.orbit, l.vessel, l.navball};
        panels.insert(panels.end(), left_panels_.begin(), left_panels_.end());
    }
    const std::string tag = fmt::str("STALE %ds", static_cast<int>(now - snap.received));
    Font& f = c_.font(STALE_TAG_UNITS, true);
    const int w = c_.text_width(f, tag);
    const double h = f.height() + .5 * u;
    for (const Rect& r : panels) {
        if (r.w <= 0) continue;
        Rect box = Rect::f(r.right() - 1.0 * u - w - 1.4 * u, r.y + .4 * u, w + 1.4 * u, h);
        if (skin_ == "steampunk") {
            // Steampunk centres a title plaque on each frame's top edge (up to about 7u either side, 1.3u down): in a
            // frame too narrow for the tag beside it (VESSEL, MAP CAMERA), the tag goes to the bottom right corner, or
            // just below the plaque at the top right when live text is there (buttons there are art: tried last).
            const Rect plaque = Rect::f(r.centerx() - 7 * u, r.y - 2 * u, 14 * u, 3.3 * u);
            auto clear = [&](const Rect& b) {
                if (b.collides(plaque)) return false;
                for (const Rect& t : live_text_)
                    if (b.collides(t)) return false;
                return true;
            };
            const Rect below = box.move(0, int(1.4 * u)), corner = Rect::f(box.x, r.bottom() - .8 * u - h, box.w, box.h);
            if (!clear(box)) box = clear(corner) ? corner : below;
        }
        if (descent_chip_.w > 0 && box.collides(descent_chip_))  // DESCENT's BURN / IMPACT chip keeps its place
            box = Rect::f(descent_chip_.x - .8 * u - box.w, box.y, box.w, box.h);
        c_.rounded_rect(box, float(.4 * u), Color{38, 26, 4});
        c_.text(tag, STALE_TAG_UNITS, WARN, box.centerx(), box.centery(), Anchor::Center);
    }
}

void Display::draw_skin(const Snapshot& snap, double now) {
    popup_rect_ = Rect();
    left_panels_.clear();
    descent_chip_ = descent_chip_keepout_ = Rect();
    cockpit_shown_ = cockpit_scene(snap);
    mechjeb_shown_ = mechjeb_scene(snap);
    orbit_scene_shown_ = orbit_scene(snap);
    instruments_shown_ = snap.state == State::Flight && flight_scene_ == FlightScene::Instruments;
    instruments_eva_ = snap.eva();
    contracts_shown_ = contracts_scene(snap);
    glance_shown_ = glance_scene(snap);
    docking_shown_ = docking_scene(snap);
    vessel_scene_shown_ = vessel_scene(snap);
    map_shown_ = map_scene(snap);
    cameras_shown_ = cameras_scene(snap);
    scansat_shown_ = scansat_scene(snap);
    mechjeb_path_ = mechjeb_path(snap);
    navball_.flight_deck = skin_ == "apollo" || skin_ == "ksp2" || is_retro_skin(skin_);
    if (snap.game_art) game_art_ = snap.game_art;  // kept while a sample lacks it (dropped on a source switch: draw())
    icons_.set(c_, game_art_);
    navball_.icons = game_icons();
    if (skin_ == "ksp1" || skin_ == "ksp2") {
        auto& skin=skin_=="ksp2"?ksp2_:ksp1_;
        if(!skin)skin=std::make_unique<GameSkin>(*this,skin_=="ksp2");
        skin->draw(snap,now);return;
    }
    if (const auto variant = retro_variant(skin_)) {
        if (!retro_ || retro_->variant() != *variant) retro_ = std::make_unique<RetroSkin>(*this, *variant);
        retro_->crt = crt_effects_;
        retro_->flicker = glyph_flicker_;
        retro_->draw(snap, now);
        return;
    }
    if (skin_ == "steampunk") {
        if (!steampunk_) steampunk_ = std::make_unique<ApolloSkin>(*this, cfg_, true);
        steampunk_->draw(snap, now);
        return;
    }
    if (skin_ == "apollo") {
        if (!apollo_) apollo_ = std::make_unique<ApolloSkin>(*this, cfg_);
        apollo_->draw(snap, now);
        return;
    }
    c_.clear(BG);
    if (touch_panel_shown(c_, snap)) {  // the touch screen outside flight: its own panel, no popup over it
        ClassicCockpitPainter painter;
        paint_touch_panel(c_, true, snap, TouchPanelView{facility_input_, now, cfg_.vab.twr}, painter);
        paint_touch_panel(c_, false, snap, TouchPanelView{facility_input_, now, cfg_.vab.twr}, painter);
        c_.flush();
        return;
    }
    if (!bare_flight(c_, snap)) header(snap, now);
    if (cockpit_shown_) cockpit(snap, now);
    else if (mechjeb_shown_) mechjeb(snap, now);
    else if (orbit_scene_shown_) orbit_scene_classic(snap);
    else if (contracts_shown_) contracts_classic(snap, now);
    else if (glance_shown_) glance_classic(snap, now);
    else if (docking_shown_) docking_classic(snap);
    else if (vessel_scene_shown_) vessel_scene_classic(snap);
    else if (map_shown_) map_scene_classic(snap, now);
    else if (cameras_shown_) cameras_classic(snap, now);
    else if (scansat_shown_) scansat_classic(snap, now);
    else if (snap.state == State::Flight) {
        flight(snap);
        paint_scene_indicator(c_, scene_indicator(c_, "classic"), {Color{26, 30, 34}, Color{48, 56, 66}, ACCENT, VALUE},
                              scene_indicator_label(c_));
    } else if (tracking_shown(snap)) {
        ClassicCockpitPainter painter;
        paint_tracking_station(c_, true, snap, painter, now, 12.0 * c_.u);
        paint_tracking_station(c_, false, snap, painter, now, 12.0 * c_.u);
    } else if (snap.state == State::NoVessel && find_view(snap.scene)) facility(snap);
    else waiting(snap, now);
    ClassicCockpitPainter painter;
    contract_popup(c_, painter, snap, now);
    c_.flush();
}

void Display::contract_popup(Canvas& c, CockpitPainter& p, const Snapshot& s, double now) {
    // D-003: the touch screen of two displays never shows (nor queues) popups: they would cover its controls and
    // take their presses. The main screen shows them; the touch status bar repeats the current one as a line.
    if (c.touch_panel) return;
    popups_.feed(s.contract_events.get(), now);
    // R-013: queued popups wait while the throttle is open or a node is less than 60 s away.
    const ContractEvent* e = popups_.current(now, s.state == State::Flight && contract_popups_held(s));
    if (!e || s.state != State::Flight) return;
    popup_rect_ = paint_contract_popup(c, p, *e, popups_.age(now), popups_.waiting(), popup_flight_deck());
}

bool Display::popup_flight_deck() const { return skin_ == "apollo" || skin_ == "ksp1" || skin_ == "ksp2" || is_retro_skin(skin_); }

bool Display::popup_hit(int x, int y) const {
    const Rect& r = popup_rect_;
    return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom();
}

std::optional<Ctl> Display::cockpit_hit(int x, int y) const {
    if (!cockpit_shown_) return std::nullopt;
    return ksphmi::cockpit_hit(cockpit_layout(c_), x, y);
}

void Display::cockpit(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    const CockpitView view{cockpit_input_, now};
    paint_cockpit(c_, true, s, view, painter);
    paint_cockpit(c_, false, s, view, painter);
}

std::optional<MjControl> Display::mechjeb_hit(int x, int y) const {
    if (!mechjeb_shown_) return std::nullopt;
    const MjPage page = mechjeb_input_ ? mechjeb_input_->page() : MjPage::Ascent;
    const bool pad = mechjeb_input_ && mechjeb_input_->keypad().is_open();
    const int sheet = mechjeb_input_ ? mechjeb_input_->sheet() : 0;
    const bool home = mechjeb_input_ && mechjeb_input_->home();
    return ksphmi::mechjeb_hit(mechjeb_layout(c_, page, mechjeb_path_, sheet, home), pad, keypad_layout(c_), x, y);
}

void Display::mechjeb(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    const MechJebView view{mechjeb_input_, now};
    paint_mechjeb(c_, true, s, view, painter);
    paint_mechjeb(c_, false, s, view, painter);
}

std::optional<int> Display::scene_step_hit(int x, int y) const {
    if (!instruments_shown_) return std::nullopt;
    return scene_indicator_hit(scene_indicator(c_, skin_), c_.u, x, y);
}

std::optional<FlightScene> Display::ribbon_tab_hit(int x, int y) const {
    const bool ribbon = cockpit_shown_ || mechjeb_shown_ || orbit_scene_shown_ || docking_shown_ || vessel_scene_shown_ ||
                        contracts_shown_ || map_shown_ || cameras_shown_ || glance_shown_ || scansat_shown_;
    if (!ribbon) return std::nullopt;
    if (mechjeb_shown_ && mechjeb_input_ && mechjeb_input_->keypad().is_open()) return std::nullopt;  // modal keypad
    const auto hits = ribbon_tab_hits(c_, skin_);
    for (int i = 0; i < FLIGHT_SCENES; ++i) {
        const Rect& r = hits[size_t(i)];
        if (x >= r.x && x < r.right() && y >= r.y && y < r.bottom()) return static_cast<FlightScene>(i);
    }
    return std::nullopt;
}

std::optional<Ctl> Display::instruments_hit(int x, int y) const {
    // D-007: the main screen of two displays shows these rows as status lamps; the touch screen works them.
    if (!instruments_shown_ || c_.main_of_two) return std::nullopt;
    for (const auto& b : instrument_buttons(c_, skin_, instruments_eva_))
        if (x >= b.hit.x && x < b.hit.right() && y >= b.hit.y && y < b.hit.bottom()) return b.ctl;
    return std::nullopt;
}

std::optional<OrbitHit> Display::orbit_hit(int x, int y) const {
    if (!orbit_scene_shown_ || c_.main_of_two) return std::nullopt;  // D-007: lamps there (the sheet works them)
    return orbit_scene_hit(orbit_scene_layout(c_), x, y);
}

void Display::orbit_scene_classic(const Snapshot& s) {
    ClassicCockpitPainter painter;
    auto draw = [&](const Rect& r) {
        const bool titles = panel_titles;
        panel_titles = false;  // the painter drew the frame and its title
        orbit(Rect::f(r.x, r.y + 2.0 * c_.u, r.w, r.h - 2.0 * c_.u), s);
        panel_titles = titles;
    };
    paint_orbit_scene(c_, true, s, *this, painter, draw);
    paint_orbit_scene(c_, false, s, *this, painter, draw);
}

std::optional<VesselHit> Display::vessel_hit(int x, int y) const {
    if (!vessel_scene_shown_ || c_.main_of_two) return std::nullopt;  // D-007
    return vessel_scene_hit(vessel_scene_layout(c_), x, y);
}

void Display::vessel_scene_classic(const Snapshot& s) {
    ClassicCockpitPainter painter;
    auto draw = [&](const Rect& r) { vessel_contents(r, s, VesselStyle{PANEL, MUTED, GRID, GOOD, BG, LABEL}); };
    paint_vessel_scene(c_, true, s, painter, vessel_mode_, draw, vessel_view_lamp(s));
    paint_vessel_scene(c_, false, s, painter, vessel_mode_, draw, vessel_view_lamp(s));
}

std::optional<MapHit> Display::map_hit(int x, int y) const {
    if (!map_shown_) return std::nullopt;
    const auto hit = map_scene_hit(map_scene_layout(c_), x, y);
    // D-007: on the main screen of two displays only the view itself (a drag) answers, not its lamps
    if (hit && c_.main_of_two && hit->kind != MapHit::View) return std::nullopt;
    return hit;
}

MapFrameInfo Display::map_view(const Rect& area, const Snapshot& s, double now) {
    map_drawn_ = true;
    if (!map_renderer_) map_renderer_ = std::make_unique<MapRenderer>();
    map_renderer_->icons = game_icons();
    last_map_ = map_renderer_->draw(c_, area, s, map_control(), now);
    return last_map_;
}

void Display::map_scene_classic(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    auto draw = [&](const Rect& r) { return map_view(r, s, now); };
    paint_map_scene(c_, true, s, painter, &map_control(), draw);
    paint_map_scene(c_, false, s, painter, &map_control(), draw);
}

std::optional<CamerasHit> Display::cameras_hit(int x, int y) const {
    if (!cameras_shown_ || c_.main_of_two) return std::nullopt;  // D-007
    return cameras_scene_hit(cameras_scene_layout(c_), cameras_.get(), x, y);
}

void Display::camera_image(const Rect& viewport) {
    const std::shared_ptr<const CameraFrame> f = cameras_ ? cameras_->frame : nullptr;
    if (!f || f->w <= 0 || f->h <= 0 || f->pixels.size() != size_t(f->w) * size_t(f->h)) return;
    camera_drawn_ = true;
    // A pixel skin: the feed is reduced at the size it is shown at (one texel a logical pixel), not at its own.
    const bool flat = c_.retro && c_.retro->flat;
    const Rect r = letterbox(viewport, double(f->w) / f->h);
    if (flat && (r.w <= 0 || r.h <= 0)) return;
    const int tw = flat ? r.w : f->w, th = flat ? r.h : f->h;
    if (!camera_texture_ || camera_tw_ != tw || camera_th_ != th) {
        if (now_ - camera_failed_at_ < 1.0 && now_ >= camera_failed_at_) return;  // a failed GPU allocation: once a second
        c_.flush();
        if (camera_texture_) gpu::destroy(camera_texture_);
        camera_texture_ = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
        camera_tw_ = tw, camera_th_ = th, camera_uploaded_ = nullptr;
        if (!camera_texture_) {
            log::warning("ksphmi.display", fmt::str("camera texture %dx%d not created: ", f->w, f->h) + SDL_GetError());
            camera_failed_at_ = now_, camera_tw_ = camera_th_ = 0;
            return;
        }
        SDL_SetTextureBlendMode(camera_texture_, SDL_BLENDMODE_NONE);
        SDL_SetTextureScaleMode(camera_texture_, SDL_ScaleModeLinear);
    }
    if (camera_uploaded_ != f || camera_retro_ != c_.retro.has_value()) {
        c_.flush();  // the batch may still hold a copy of the previous frame
        camera_retro_ = c_.retro.has_value();
        if (flat) {  // four grey-green steps with an ordered dither (retro_pixel.hpp)
            retro_pixels_.resize(size_t(tw) * size_t(th));
            if (retro_variant(skin_) == RetroVariant::Bit16)  // D5: the feed on the skin's ramps, ordered dither
                bit16::feed(f->pixels.data(), f->w, f->h, retro_pixels_.data(), tw, th);
            else
                pixel::feed(pixel_style(retro_variant(skin_).value_or(RetroVariant::Bit8)), f->pixels.data(), f->w, f->h,
                            retro_pixels_.data(), tw, th);
            SDL_UpdateTexture(camera_texture_, nullptr, retro_pixels_.data(), tw * 4);
        } else if (camera_retro_) {  // a one-hue skin: a one-bit ordered dither of the feed, INK on the background
            retro_pixels_.resize(f->pixels.size());
            retro_dither(f->pixels.data(), retro_pixels_.data(), f->w, f->h, c_.retro->ink, c_.retro->bg);
            SDL_UpdateTexture(camera_texture_, nullptr, retro_pixels_.data(), f->w * 4);
        } else
            SDL_UpdateTexture(camera_texture_, nullptr, f->pixels.data(), f->w * 4);
        SDL_SetTextureScaleMode(camera_texture_, camera_retro_ ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
        camera_uploaded_ = f;
        ++camera_uploads_;
    }
    const Canvas::RetroTextures ramp(c_);  // dithered above in a one-hue skin
    c_.image(camera_texture_, float(r.x), float(r.y), float(r.w), float(r.h));
}

void Display::cameras_classic(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    auto image = [&](const Rect& r) { camera_image(r); };
    paint_cameras_scene(c_, true, s, painter, cameras_.get(), now, image);
    paint_cameras_scene(c_, false, s, painter, cameras_.get(), now, image);
}

std::optional<DockingHit> Display::docking_hit(int x, int y) const {
    if (!docking_shown_ || c_.main_of_two) return std::nullopt;  // D-007
    return docking_scene_hit(docking_scene_layout(c_), x, y);
}

void Display::docking_classic(const Snapshot& s) {
    ClassicCockpitPainter painter;
    paint_docking_scene(c_, true, s, painter);
    paint_docking_scene(c_, false, s, painter);
}

std::optional<ContractsHit> Display::contracts_hit(int x, int y) const {
    if (!contracts_shown_ || c_.main_of_two) return std::nullopt;  // D-007
    return contracts_scene_hit(contracts_scene_layout(c_), x, y);
}

std::optional<GlanceHit> Display::glance_hit(int x, int y) const {
    if (!glance_shown_ || c_.main_of_two) return std::nullopt;  // D-007
    return glance_scene_hit(glance_scene_layout(c_), x, y);
}

void Display::glance_classic(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    paint_glance_scene(c_, true, s, painter, now);
    paint_glance_scene(c_, false, s, painter, now);
}

std::optional<ScansatHit> Display::scansat_hit(int x, int y) const {
    if (!scansat_shown_ || c_.main_of_two) return std::nullopt;  // D-007
    const auto rows = scansat_report_ && scansat_report_->ok() ? scansat_poi_rows(*scansat_report_, scansat_radius_)
                                                              : std::vector<ScansatPoiRow>{};
    return scansat_scene_hit(scansat_scene_layout(c_), scansat_map_.get(), scansat_control().projection, rows, x, y);
}

ScansatView Display::scansat_view(const Snapshot& s, double now) {
    ScansatControl& control = scansat_control();
    if (s.scansat && s.scansat->ok()) control.note(*s.scansat);
    control.hear(s.scansat_reply, now);
    scansat_report_ = s.scansat, scansat_map_ = s.scansat_map, scansat_radius_ = s.body_radius;
    ScansatView v;
    v.control = &control, v.now = now;
    if (const auto a = control.answer(now)) v.flash = scansat_reply_text(a->command, a->reply);
    return v;
}

void Display::scansat_image(int slot, const Rect& r, const ScansatMap& map) {
    const size_t i = slot == 1 ? 1 : 0;
    if (map.width <= 0 || map.height <= 0 || map.argb.size() != size_t(map.width) * size_t(map.height) || r.w <= 0 ||
        r.h <= 0)
        return;
    scansat_drawn_ = true;
    SDL_Texture*& t = scansat_texture_[i];
    if (!t || scansat_tw_[i] != map.width || scansat_th_[i] != map.height) {
        c_.flush();
        if (t) gpu::destroy(t);
        t = gpu::create(c_.renderer(), SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, map.width, map.height);
        scansat_tw_[i] = map.width, scansat_th_[i] = map.height, scansat_uploaded_[i].clear();
        if (!t) {
            log::warning("ksphmi.display", fmt::str("SCANsat texture %dx%d not created: ", map.width, map.height) + SDL_GetError());
            scansat_tw_[i] = scansat_th_[i] = 0;
            return;
        }
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_NONE);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    }
    const std::string key = map.request + "|" + map.hash;
    if (scansat_uploaded_[i] != key) {
        c_.flush();  // the batch may still hold a copy of the previous picture
        SDL_UpdateTexture(t, nullptr, map.argb.data(), map.width * 4);
        scansat_uploaded_[i] = key;
    }
    const Canvas::RetroTextures ramp(c_);  // SCANsat's own colours in every skin, as the game shows them
    c_.image(t, float(r.x), float(r.y), float(r.w), float(r.h));
}

void Display::scansat_classic(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    const ScansatView view = scansat_view(s, now);
    auto image = [&](int slot, const Rect& r, const ScansatMap& m) { scansat_image(slot, r, m); };
    paint_scansat_scene(c_, true, s, painter, view, image);
    paint_scansat_scene(c_, false, s, painter, view, image);
}

void Display::contracts_classic(const Snapshot& s, double now) {
    ClassicCockpitPainter painter;
    paint_contracts_scene(c_, true, s, painter, now, contracts_page_);
    paint_contracts_scene(c_, false, s, painter, now, contracts_page_);
}

std::string Display::mechjeb_key(const Snapshot& s) const {
    const MjPage page = mechjeb_input_ && mechjeb_input_->page() != MjPage::Menu ? mechjeb_input_->page() : MjPage::Ascent;
    const int path = page == MjPage::Ascent ? mechjeb_path(s) : -1;
    // the art holds the page, its path's rows and the sheet's groups (PAGE n/m)
    const bool home = mechjeb_input_ && mechjeb_input_->home();
    const int sheet = mechjeb_layout(c_, page, path, mechjeb_input_ ? mechjeb_input_->sheet() : 0, home).sheet;
    return std::string(home ? "home" : mj_page_name(page)) + ":" + std::to_string(path) + ":" + std::to_string(sheet);
}

void Display::header(const Snapshot& snap, double now) {
    const double u = c_.u;
    const double top = 1.5 * u;
    const int w = c_.w;
    if (snap.state == State::Flight) {
        const std::string name = snap.vessel.empty() ? "Unnamed vessel" : snap.vessel;
        // On INSTRUMENTS the scene indicator takes the header's centre: the name shrinks before reaching it (none on
        // the main screen of two displays: the name takes the room it has on the other scenes).
        const SceneIndicator si = scene_indicator(c_, "classic");
        const double room = flight_scene_ == FlightScene::Instruments && si.box.w > 0 ? si.box.x - 4.0 * u : w - 30 * u;
        c_.text(name, fit_units(c_, name, 5.2f, room, 3.0f), VALUE, 2.5 * u, top);
        c_.text(snap.body + "  \xC2\xB7  " + fmt::situation(snap.situation), 3.0, LABEL, 2.5 * u, top + 5.4 * u);
        c_.text(fmt::clock(snap.ut, day_hours_), 3.4, LABEL, w - 2.5 * u, top + 5.0 * u, Anchor::TopRight);
    } else if (snap.state == State::NoVessel && snap.scene == "vab" && snap.ship) {
        const std::string name = snap.ship->name.empty() ? "Untitled ship" : snap.ship->name;
        c_.text(clip_utf8(name, 60), 5.2, VALUE, 2.5 * u, top);
        c_.text(std::string(snap.scene == "sph" ? "SPACEPLANE HANGAR" : "VEHICLE ASSEMBLY") + "  \xC2\xB7  " + editor_mode_label(snap.ship->editor_mode), 3.0, LABEL, 2.5 * u, top + 5.4 * u);
    } else if (snap.state == State::NoVessel && find_view(snap.scene)) {
        c_.text("KSP KONTROLLER", 5.2, VALUE, 2.5 * u, top);
        c_.text(find_view(snap.scene)->subtitle, 3.0, LABEL, 2.5 * u, top + 5.4 * u);
    } else if (!tracking_shown(snap)) {
        // The waiting screens carry the facility screens' title too (visual QA CL-20: the header was empty).
        const bool sim = !snap.source_label.empty();
        const char* sub = snap.state == State::NoVessel ? "NOT IN FLIGHT"
                          : snap.link_lost              ? "LINK LOST"
                          : sim                         ? "LINK SEARCH  \xC2\xB7  SIMULATOR"
                                                        : "LINK SEARCH";
        c_.text("KSP KONTROLLER", 5.2, VALUE, 2.5 * u, top);
        c_.text(sub, 3.0, LABEL, 2.5 * u, top + 5.4 * u);
    }
    // One link vocabulary in every skin (R-007): SEARCHING amber, LINK LOST red, NO DATA 10s amber, LIVE / CONNECTED.
    const LinkStatus link = link_status(snap, now);
    const Level level = link_status_level(link);
    std::string status = link_status_text(link, snap, now);
    Color color = level == Level::Bad ? BAD : level == Level::Warn ? WARN : GOOD;
    if (link == LinkStatus::NoData) {
        const CautionFlags flags = caution_flags(snap, now, resource_fraction(snap, "LiquidFuel"));
        status = caution_text(status, other_cautions(flags));
    } else if (link == LinkStatus::Live) {
        // The top caution of the shared order replaces LIVE (owner, 2026-12-05), PE SURF red, with the count of the
        // other active ones; the tiles keep their own colours and notes.
        const CautionFlags flags = caution_flags(snap, now, resource_fraction(snap, "LiquidFuel"));
        const Caution top = top_caution(flags);
        if (top != Caution::None)
            status = caution_text(caution_legend(top), other_cautions(flags)), color = caution_red(top) ? BAD : WARN;
    }
    Rect r = c_.text(status, 3.4, color, w - 2.5 * u, top + 0.6 * u, Anchor::TopRight);
    c_.circle(static_cast<float>(r.x - 1.6 * u), static_cast<float>(r.centery()), static_cast<float>(0.9 * u), color);
    c_.line({static_cast<float>(2.5 * u), static_cast<float>(11 * u)}, {static_cast<float>(w - 2.5 * u), static_cast<float>(11 * u)},
            std::max(1.0f, static_cast<float>(static_cast<int>(0.2 * u))), GRID);
}

void Display::waiting(const Snapshot& snap, double now) {
    const double u = c_.u;
    // The main screen's portrait canvas (two displays): a larger illustration under the header and the sentences
    // wrapped to the width, the same type sizes as the landscape screen.
    const bool tall = main_portrait(c_);
    const double cx = c_.w / 2.0;
    bool no_vessel = snap.state == State::NoVessel;
    const bool sim = !snap.source_label.empty();
    const std::string headline = no_vessel ? "Not in flight" : sim ? "Waiting for the simulator" : "Waiting for KSP";
    const std::string hint = no_vessel ? "Launch or switch to a vessel to see its orbit"
                             : sim     ? "This screen follows kspsim on this Pi (kRPC 50010): GAME / SIMULATOR on its page :8090"
                                       : "Start KSP and the kRPC server (port 50000 on the PC's LAN address)";
    const double ang = waiting_sweep_angle("classic", now);  // the radar ping follows it
    const float thin = std::max(1.0f, static_cast<float>(static_cast<int>(0.25 * u)));
    // The planet only from the game's own look of Kerbin in the look cache (user, 2026-12-05): never the stock
    // illustration. Without it the text takes the illustration's place.
    if (!WaitingGlobe::shown(snap)) {
        const std::string detail =
            snap.detail.empty() ? "" : clip_utf8(shown_address(snap.detail, {config().krpc.address}), 220);
        const auto measure = [&](float units) {
            return [this, units](const std::string& t) { return double(c_.text_width(c_.font(units), t)); };
        };
        const auto hint_lines = wrap_words(hint, c_.w - 8 * u, measure(3.4f));
        const auto detail_lines = detail.empty() ? std::vector<std::string>{} : wrap_words(detail, c_.w - 8 * u, measure(2.8f));
        const double scan = 2.6 * u;  // a small scan ring with its dot, so a frozen screen is easy to tell
        const double block = 2 * scan + 2.5 * u + 10 * u + hint_lines.size() * 4.8 * u + 1.6 * u + detail_lines.size() * 4.0 * u;
        const double top = 12 * u, bottom = c_.h - 14.5 * u;
        double y = top + std::max(0.0, (bottom - top - block) / 2);
        c_.ring(static_cast<float>(cx), static_cast<float>(y + scan), static_cast<float>(scan), thin, GRID);
        c_.circle(static_cast<float>(cx + scan * std::cos(ang)), static_cast<float>(y + scan + scan * std::sin(ang)),
                  static_cast<float>(.8 * u), ACCENT);
        y += 2 * scan + 2.5 * u;
        c_.text(headline, 8, VALUE, cx, y, Anchor::MidTop);
        y += 10 * u;
        for (const auto& line : hint_lines) c_.text(line, 3.4, LABEL, cx, y, Anchor::MidTop), y += 4.8 * u;
        y += 1.6 * u;
        for (const auto& line : detail_lines) c_.text(line, 2.8, MUTED, cx, y, Anchor::MidTop), y += 4.0 * u;
    } else {
        const double cy = tall ? 70 * u : c_.h * 0.5;
        const double k = tall ? 1.8 : 1.0, oy = cy - (tall ? 24 : 12) * u;  // the illustration's scale and centre
        // A small moon circling the planet, so a frozen screen is easy to tell from a waiting one.
        waiting_globe_.draw(c_, snap, cx, oy, 6 * k * u, false);
        c_.ring(static_cast<float>(cx), static_cast<float>(oy), static_cast<float>(11 * k * u), thin, GRID);
        c_.circle(static_cast<float>(cx + 11 * k * u * std::cos(ang)), static_cast<float>(oy + 11 * k * u * std::sin(ang)),
                  static_cast<float>(1.2 * (tall ? 1.4 : 1.0) * u), ACCENT);
        // The caption every skin's waiting screen carries (R-035): 2.2u LABEL #7A8CA4, its top 2u below the orbit ring
        // (ring bottom at cy - 1u), clear of the moon's 1.2u dot and above the 8u headline at cy + 4u.
        c_.text("LINK SEARCH / ILLUSTRATION", 2.2, LABEL, cx, cy + 1 * u, Anchor::MidTop);
        c_.text(headline, 8, VALUE, cx, cy + 4 * u, Anchor::MidTop);
        const std::string detail =
            snap.detail.empty() ? "" : clip_utf8(shown_address(snap.detail, {config().krpc.address}), 110);
        if (!tall) {
            c_.text(hint, 3.4, LABEL, cx, cy + 13 * u, Anchor::MidTop);
            if (!detail.empty()) c_.text(detail, 2.8, MUTED, cx, cy + 19 * u, Anchor::MidTop);
        } else {
            double y = cy + 14 * u;
            auto block = [&](const std::string& text, float units, Color color, double step) {
                const auto measure = [&](const std::string& t) { return double(c_.text_width(c_.font(units), t)); };
                for (const auto& line : wrap_words(text, c_.w - 8 * u, measure)) {
                    c_.text(line, units, color, cx, y, Anchor::MidTop);
                    y += step * u;
                }
            };
            block(hint, 3.4f, LABEL, 4.8);
            y += 1.6 * u;
            if (!detail.empty()) block(detail, 2.8f, MUTED, 4.0);
        }
    }
    // Where to find this display (SSH, deploys) and where it looks for the game.
    c_.text(std::string("KSP KONTROLLER HMI build ") + build_id(), 2.6, MUTED, cx, c_.h - 13.5 * u, Anchor::MidTop);
    c_.text(net_.line(), 3.4, VALUE, cx, c_.h - 9.5 * u, Anchor::MidTop);
    c_.text(shown_address(snap.server.empty() ? server_text_ : snap.server, {config().krpc.address}), 3.0, LABEL, cx, c_.h - 5 * u, Anchor::MidTop);
}

// ------------------------------------------------------------------------------------------- VAB ship report
namespace {
std::string dv_text(double v) { return std::isfinite(v) ? fmt::str("%.0f m/s", v) : "--"; }

// Stage colours of the stacked bar, cycled from the launch stage up.
constexpr Color STAGE_COLORS[] = {{70, 200, 255}, {96, 222, 140}, {255, 186, 72}, {200, 140, 255}, {255, 120, 160}};

void outline(Canvas& c, const Rect& r, float t, Color color) {
    c.fill_rect(float(r.x), float(r.y), float(r.w), t, color);
    c.fill_rect(float(r.x), float(r.bottom() - t), float(r.w), t, color);
    c.fill_rect(float(r.x), float(r.y), t, float(r.h), color);
    c.fill_rect(float(r.right() - t), float(r.y), t, float(r.h), color);
}
}  // namespace

TargetChoice Display::vab_target(const ShipReport* report) const {
    return choose_target(report, cfg_.vab.destinations, cfg_.vab.target);
}

void Display::editor_report(const Snapshot& snap) {
    const EditorPage page = editor_page(*snap.ship);
    const double u = c_.u, gap = 1.6 * u, x = 2.5 * u, width = c_.w - 5 * u;
    const double metric_w = (width - 3 * gap) / 4;
    for (size_t i = 0; i < page.metrics.size(); ++i)
        tile(Rect::f(x + i * (metric_w + gap), 13 * u, metric_w, 7 * u),
             page.metrics[i].first, page.metrics[i].second, VALUE);
    // The main screen's portrait canvas (two displays): the two tables stacked, each across the width.
    const bool tall = main_portrait(c_);
    const double panel_w = tall ? width : (width - gap) / 2, panel_h = tall ? (c_.h - 28.5 * u - gap) / 2 : 72 * u;
    auto table = [&](double px, const std::string& title, const std::vector<EditorRow>& rows, int index) {
        const Rect box = tall ? Rect::f(x, 22 * u + index * (panel_h + gap), panel_w, panel_h) : Rect::f(px, 22 * u, panel_w, 72 * u);
        panel(c_, box);
        if (on_vab_panel) on_vab_panel(title, box);
        const double left = box.x + 1.3 * u, right = box.right() - 1.3 * u, room = right - left;
        c_.text(title, fit_units(c_, title, 2.3f, room), LABEL, left, box.y + u);
        const size_t per_page = size_t(std::clamp(int((box.h - 9.3 * u) / (6 * u)), 1, 10));
        const PageSlice slice = page_slice(rows.size(), per_page, snap.received);
        for (size_t i = slice.begin; i < slice.end; ++i) {
            const auto& row = rows[i];
            const double y = box.y + 5.3 * u + (i - slice.begin) * 6 * u;
            const double label_room = row.value.empty() ? room : room * .52;
            c_.text(row.label, fit_units(c_, row.label, 2.1f, label_room), row.warning ? WARN : VALUE, left, y);
            if (!row.value.empty())
                c_.text(row.value, fit_units(c_, row.value, 2.1f, room * .45), row.warning ? WARN : ACCENT, right, y, Anchor::TopRight);
            if (!row.detail.empty()) c_.text(row.detail, fit_units(c_, row.detail, 1.8f, room), LABEL, left, y + 2.6 * u);
            c_.line({float(left), float(y + 5.1 * u)}, {float(right), float(y + 5.1 * u)}, 1, GRID);
        }
        c_.text(fmt::str("PAGE %zu / %zu%s", slice.page + 1, slice.pages, slice.pages > 1 ? "  /  AUTO 8s" : ""),
                1.8, MUTED, left, box.bottom() - 3.2 * u);
    };
    table(x, page.left_title, page.left, 0);
    table(x + panel_w + gap, page.right_title, page.right, 1);
    c_.text("EDITOR SYNC  /  SAS NEXT  /  RCS PREVIOUS", 1.9, MUTED, x, tall ? c_.h - 4.0 * u : 96 * u);
}

void Display::vab_report(const Snapshot& snap) {
    if (snap.ship->editor_mode != "construction") { editor_report(snap); return; }
    const ShipReport& r = *snap.ship;
    const double u = c_.u;
    // The main screen's portrait canvas (two displays): the delta-v panel across the width on top, DESTINATIONS and
    // VEHICLE across the width below it (the same contents; the stage table pages more often).
    const bool tall = main_portrait(c_);
    const double x0 = 2.5 * u, gap = 1.6 * u, top = 13 * u, foot = c_.h - 2.5 * u;
    // Portrait with the pre-launch checklist: destination rows and vehicle tiles a little closer, so the stage table
    // keeps two stages a page above the checks (the checks' one row of chips takes 15.6u).
    const bool tight = tall && has_checklist(snap);
    const double dpitch = (tight ? 4.0 : 4.4) * u, th = (tight ? 6.6 : 7) * u;
    const double right_h = 7.4 * u + 6 * dpitch + gap + 3.4 * u + 4 * (th + .8 * u) + 3.0 * u;  // DESTINATIONS + VEHICLE
    const double bottom = tall ? foot - right_h - gap : foot;
    const double left_r = tall ? c_.w - 2.5 * u : c_.w * 0.44, x1 = tall ? x0 : left_r + gap, right_r = c_.w - 2.5 * u;
    const double right_top = tall ? bottom + gap : top;
    const float line = std::max(1.0f, static_cast<float>(static_cast<int>(0.2 * u)));
    const bool pending = r.delta_v_pending;
    // KSP's own totals (the app's situation) for comparison with the game; the mission delta-v judges destinations
    const double total = r.total_delta_v(), vac = r.total_delta_v_vac();
    const MissionDeltaV mission = mission_delta_v(r, cfg_.vab.atmosphere_dv);
    const double mtotal = mission.total;
    const TargetChoice choice = vab_target(&r);
    const Destination* target = choice.destination;

    // ---- left: delta-v; the pre-launch checklist (plugin 0.19.40.0+) under it, from the stage table's room
    const bool checks = has_checklist(snap);
    // portrait: one row of chips with the summary on the title line, so the stage table keeps two stages a page
    const double checks_h = !checks ? 0 : tall ? 14 * u : 20 * u;
    const Rect dvp = Rect::f(x0, top, left_r - x0, bottom - top - (checks ? checks_h + gap : 0));
    if (on_vab_panel) on_vab_panel("delta-v", dvp);
    panel(c_, dvp);
    if (checks) {
        const Rect cp = Rect::f(x0, dvp.bottom() + gap, left_r - x0, checks_h);
        if (on_vab_panel) on_vab_panel("checks", cp);
        panel(c_, cp);
        c_.text("PRE-LAUNCH CHECKS", 2.4, LABEL, cp.x + 1.3 * u, cp.y + u);
        if (tall) {
            const auto items = preflight_checklist(r, cfg_.vab.twr);
            c_.text(checklist_summary(items), 2.2, check_ink(checklist_worst(items)), cp.right() - 1.3 * u, cp.y + 1.1 * u,
                    Anchor::TopRight);
        }
        checklist_strip(c_, snap, Rect::f(cp.x + 1.3 * u, cp.y + 4.4 * u, cp.w - 2.6 * u, cp.h - 5.6 * u), tall);
    }
    const double px = dvp.x + 1.3 * u, pr = dvp.right() - 1.3 * u, pw = pr - px;
    c_.text("\xCE\x94v TOTAL", 2.4, LABEL, px, dvp.y + u);
    const std::string sit = r.situation_label();
    c_.text(sit, fit_units(c_, sit, 1.9f, pw * .55), MUTED, pr, dvp.y + 1.2 * u, Anchor::TopRight);
    Color total_color = VALUE;  // the mission delta-v against the target
    if (!pending && target) total_color = mtotal >= target->delta_v ? GOOD : BAD;
    c_.text(pending ? "--" : dv_text(total), 8, pending ? WARN : VALUE, px, dvp.y + 4.2 * u);
    c_.text(pending ? "vacuum --" : "vacuum " + dv_text(vac), 2.4, LABEL, px, dvp.y + 14 * u);
    const std::string mission_text = pending ? "MISSION \xCE\x94v --" : "MISSION \xCE\x94v " + dv_text(mtotal);
    // R-038: MISSION is a requirement, not a warning: the normal value colour; only the margin is red / green.
    c_.text(mission_text, fit_units(c_, mission_text, 2.4f, pw * .5), VALUE, pr, dvp.y + 14 * u, Anchor::TopRight);
    if (target) {
        const std::string want = "TARGET  " + destination_label(target->key) + "  " + dv_text(target->delta_v) +
                                 (choice.from_app ? "  \xC2\xB7 from KSP \xCE\x94v app" : "  \xC2\xB7 from config");
        c_.text(want, fit_units(c_, want, 2.1f, pw * .62), LABEL, px, dvp.y + 18.2 * u);
        if (!pending) {
            const double margin = mtotal - target->delta_v;
            const std::string m = margin >= 0 ? fmt::str("+%.0f m/s spare", margin) : fmt::str("%.0f m/s short", margin);
            c_.text(m, fit_units(c_, m, 2.6f, pw * .36), margin >= 0 ? GOOD : BAD, pr, dvp.y + 17.9 * u, Anchor::TopRight);
        }
    } else {
        c_.text("No target: set [vab] target in config.toml", 2.0, MUTED, px, dvp.y + 18.2 * u);
    }
    // mission delta-v against the target: a bar with the target as a tick
    const Rect bar = Rect::f(px, dvp.y + 22.4 * u, pw, 2.0 * u);
    c_.rect(bar, GRID);
    const double scale = std::max({mtotal, target ? target->delta_v : 0.0, 1.0}) * 1.08;
    if (!pending && mtotal > 0)
        c_.fill_rect(float(bar.x), float(bar.y), float(bar.w * std::min(1.0, mtotal / scale)), float(bar.h), total_color);
    if (target) {
        const float tx = float(bar.x + bar.w * target->delta_v / scale);
        c_.fill_rect(tx - line, float(bar.y - .6 * u), 2 * line, float(bar.h + 1.2 * u), VALUE);
    }

    // stacked stage bar, launch stage on the left
    c_.text("STAGE \xCE\x94v", 1.9, LABEL, px, dvp.y + 26.6 * u);
    const Rect stack = Rect::f(px, dvp.y + 29.4 * u, pw, 3.4 * u);
    c_.rect(stack, GRID);
    if (!pending && total > 0) {
        double x = stack.x;
        int index = 0;
        for (const auto& st : r.stages) {
            if (!std::isfinite(st.delta_v) || st.delta_v <= 0) continue;
            const double w = stack.w * st.delta_v / total;
            const Color col = STAGE_COLORS[index++ % (sizeof STAGE_COLORS / sizeof STAGE_COLORS[0])];
            c_.fill_rect(float(x), float(stack.y), float(std::max(1.0, w - line)), float(stack.h), col);
            const std::string n = std::to_string(st.stage);
            if (c_.text_width(c_.font(1.9f), n) + .8 * u < w)
                c_.text(n, 1.9, BG, x + w / 2, stack.centery(), Anchor::Center);
            x += w;
        }
    }

    // stage table
    const double ty = dvp.y + 35.6 * u;
    const double c_stage = px, c_dv = px + pw * .30, c_vac = px + pw * .46, c_twr = px + pw * .58,
                 c_burn = px + pw * .71, c_events = px + pw * .75;
    c_.text("STAGE", 1.8, MUTED, c_stage, ty);
    c_.text("\xCE\x94v", 1.8, MUTED, c_dv, ty, Anchor::TopRight);
    c_.text("VAC", 1.8, MUTED, c_vac, ty, Anchor::TopRight);
    c_.text("TWR", 1.8, MUTED, c_twr, ty, Anchor::TopRight);
    c_.text("BURN", 1.8, MUTED, c_burn, ty, Anchor::TopRight);
    c_.text("FIRES", 1.8, MUTED, c_events, ty);
    c_.line({float(px), float(ty + 3 * u)}, {float(pr), float(ty + 3 * u)}, line, GRID);
    const double row0 = ty + 4 * u, avail = dvp.bottom() - 1.5 * u - row0;
    // SIM-03 (visual QA 2026-12-06): four stages were paged 3 + 1 although they fit at a closer pitch (7.8u still
    // holds a row's figures and its two detail lines).
    double pitch = 9.5 * u;
    if (const double n = double(r.stages.size()); n * pitch > avail && n * 7.8 * u <= avail) pitch = avail / n;
    const int rows = std::max(1, static_cast<int>(avail / pitch + 1e-6));
    if (pending && r.empty_craft()) {  // KSP never computes delta-v without parts: not "calculating"
        c_.text("EMPTY CRAFT", 3.4, VALUE, dvp.centerx(), row0 + 3 * u, Anchor::MidTop);
        c_.text("Add parts to see the delta-v report", 2.2, MUTED, dvp.centerx(), row0 + 9 * u, Anchor::MidTop);
    } else if (pending) {
        const Rect plate = Rect::f(px, row0 + 1.5 * u, pw, 12 * u);
        outline(c_, plate, line * 2, WARN);
        c_.text("Calculating \xCE\x94v\xE2\x80\xA6", 3.4, WARN, dvp.centerx(), row0 + 3 * u, Anchor::MidTop);
        c_.text("KSP is computing the stage delta-v of this ship", 2.2, MUTED, dvp.centerx(), row0 + 9 * u, Anchor::MidTop);
    } else if (r.stages.empty()) {
        c_.text("No stages", 3.0, MUTED, dvp.centerx(), row0 + 3 * u, Anchor::MidTop);
    }
    const PageSlice stages = page_slice(r.stages.size(), rows, snap.received);
    for (size_t i = stages.begin; !pending && i < stages.end; ++i) {
        const StageReport& st = r.stages[i];
        double y = row0 + (i - stages.begin) * pitch;
        // [vab] TWR thresholds: launch stage red / amber, upper stages amber (stages without delta-v not judged)
        const TwrLevel level = twr_level(r, static_cast<size_t>(i), cfg_.vab.twr);
        const Color twr_color = level == TwrLevel::Bad ? BAD : level == TwrLevel::Warn ? WARN : VALUE;
        c_.text(std::to_string(st.stage), 3.0, ACCENT, c_stage, y);
        c_.text(std::isfinite(st.delta_v) ? fmt::str("%.0f", st.delta_v) : "--", 3.0, VALUE, c_dv, y, Anchor::TopRight);
        c_.text(std::isfinite(st.delta_v_vac) ? fmt::str("%.0f", st.delta_v_vac) : "--", 2.4, LABEL, c_vac, y + .5 * u,
                Anchor::TopRight);
        // SIM-03: a stage without engines has no TWR or burn ("0.00" and "0s" read as values)
        c_.text(std::isfinite(st.twr) && st.twr > 0 ? fmt::str("%.2f", st.twr) : "--", 3.0, twr_color, c_twr, y, Anchor::TopRight);
        c_.text(std::isfinite(st.burn) && st.burn > 0 ? fmt::duration(st.burn, day_hours_) : "--", 2.4, LABEL, c_burn, y + .5 * u,
                Anchor::TopRight);
        const std::string ev = events_text(st);
        if (!ev.empty()) c_.text(ev, fit_units(c_, ev, 2.0f, pr - c_events), LABEL, c_events, y + .7 * u);
        const auto details = stage_detail_lines(st);
        const PageSlice parts = page_slice(details.size(), 2, snap.received / stages.pages);
        for (size_t j = parts.begin; j < parts.end; ++j)
            c_.text(details[j], fit_units(c_, details[j], 1.65f, pw), LABEL, px, y + (3.4 + 2.0 * (j - parts.begin)) * u);
    }

    // ---- right: destinations
    const int n = static_cast<int>(cfg_.vab.destinations.size());
    const int cols = 2, drows = std::max(1, (std::min(n, MAX_DESTINATIONS) + cols - 1) / cols);
    const double dest_h = 7.4 * u + 6 * dpitch;
    const Rect dp = Rect::f(x1, right_top, right_r - x1, dest_h);
    if (on_vab_panel) on_vab_panel("destinations", dp);
    panel(c_, dp);
    const double dx = dp.x + 1.3 * u, dw = dp.w - 2.6 * u, cell_w = (dw - u) / cols;
    c_.text("DESTINATIONS", 2.4, LABEL, dx, dp.y + u);
    c_.text("\xCE\x94v FROM THE PAD", 1.7, MUTED, dp.right() - 1.3 * u, dp.y + 1.3 * u, Anchor::TopRight);
    // what the lamps are judged with: the mission delta-v and its basis
    const std::string basis = (pending ? std::string("MISSION \xCE\x94v --") : "MISSION \xCE\x94v " + dv_text(mtotal)) +
                              "  \xC2\xB7  " + mission_basis(r, mission);
    c_.text(basis, fit_units(c_, basis, 1.8f, dw), mission.kerbin_asl ? LABEL : WARN, dx, dp.y + 4.0 * u);
    if (n == 0) c_.text("No destinations in config.toml [vab.destinations]", 2.0, MUTED, dp.centerx(), dp.centery(), Anchor::Center);
    for (int i = 0; i < n && i < MAX_DESTINATIONS; ++i) {
        const Destination& d = cfg_.vab.destinations[i];
        const int col = i / drows, row = i % drows;  // down the first column, then the second
        const Rect cell = Rect::f(dx + col * (cell_w + u), dp.y + 7.2 * u + row * dpitch, cell_w, dpitch - .6 * u);
        const bool reach = !pending && mtotal >= d.delta_v;
        if (target && d.key == target->key) outline(c_, cell.inflate(.3 * u, .2 * u), line, ACCENT);
        c_.circle(float(cell.x + 1.4 * u), float(cell.centery()), float(.8 * u), pending ? MUTED : reach ? GOOD : BAD);
        // R-005: beside the green / red dot, a check mark (1.4u, above the 1.9u digits' cap height) when reached,
        // else the shortfall in red ("5090  -20"); the name shrinks to fit, never cut.
        const ReachMark mark = reach_mark(mtotal, d.delta_v, pending);
        double right = cell.right() - .6 * u;
        if (mark.known && mark.reach) {
            const float h = float(1.4 * u), cw = Canvas::check_mark_width(h);
            c_.check_mark(float(right - cw), float(cell.centery()), h, GOOD);
            right -= cw + .6 * u;
        } else if (mark.known) {
            const Rect m = c_.text(mark.shortfall, 1.9, BAD, right, cell.centery(), Anchor::MidRight);
            right = m.x - 1.0 * u;
        }
        const std::string value = fmt::str("%.0f", d.delta_v);
        const double vw = c_.text_width(c_.font(1.9f), value);
        c_.text(value, 1.9, LABEL, right, cell.centery(), Anchor::MidRight);
        const std::string name = destination_label(d.key);
        c_.text(name, fit_units(c_, name, 2.1f, right - vw - 1.2 * u - (cell.x + 2.8 * u)),
                pending || reach ? VALUE : LABEL, cell.x + 2.8 * u, cell.centery(), Anchor::MidLeft);
    }

    // ---- right: vehicle summary
    const double vy = dp.bottom() + gap;
    c_.text("VEHICLE", 2.4, LABEL, x1 + .3 * u, vy);
    const double tw = (right_r - x1 - .8 * u) / 2, tg = .8 * u, t0 = vy + 3.4 * u;
    auto opt = [](const std::optional<double>& v, const char* f) { return v ? fmt::str(f, *v) : std::string("--"); };
    auto num = [](const std::optional<int>& v) { return v ? std::to_string(*v) : std::string("--"); };
    const std::string size = r.height && r.width ? fmt::str("%.1f \xC3\x97 %.1f m", *r.height, *r.width) : "--";
    // the facility limits beside the figures ("18.40 t / 140.0 t", "42 / 255"; docs/hmi.rst "Pre-launch checklist")
    auto lim = [&r](const char* key) {
        const std::string l = limit_suffix(r, key);
        return l.empty() ? l : " " + l;
    };
    const struct {
        const char* label;
        std::string value;
    } tiles[8] = {
        {"MASS", opt(r.mass, "%.2f t") + lim("mass")}, {"DRY MASS", opt(r.dry, "%.2f t")},
        {"COST", opt(r.cost, "%.0f")},            {"FUNDS", r.funds ? fmt::str("%.0f", *r.funds) : "--"},
        {"PARTS", num(r.parts) + lim("parts")},   {"CREW / SEATS", num(r.crew) + " / " + num(r.seats)},
        {"HEIGHT \xC3\x97 WIDTH", size},          {"ENGINES", num(r.engines)},
    };
    for (int i = 0; i < 8; ++i) {
        const Rect t = Rect::f(x1 + (i % 2) * (tw + tg), t0 + (i / 2) * (th + tg), tw, th);
        if (on_vab_panel) on_vab_panel(tiles[i].label, t);
        Color color = VALUE;
        if (i == 3 && r.funds && r.cost) color = *r.funds >= *r.cost ? GOOD : BAD;  // can the program pay for it
        if ((i == 0 && over_limit(r, "mass")) || (i == 4 && over_limit(r, "parts")) ||
            (i == 6 && (over_limit(r, "height") || over_limit(r, "width"))))
            color = BAD;  // over the building's or the pad's limit
        tile(t, tiles[i].label, tiles[i].value, color);
    }
    c_.text(fmt::str("SAS NEXT / RCS PREV | STAGES %zu/%zu", stages.page + 1, stages.pages), 2.2, MUTED, x1,
            foot - 2.6 * u);
}

void Display::facility(const Snapshot& snap) {
    if (snap.scene == "vab" && snap.ship) {  // the live editor report replaces the VAB cards
        vab_report(snap);
        return;
    }
    const double u = c_.u;
    const View* view = find_view(snap.scene);
    c_.text(view->title, 6.5, VALUE, 4 * u, 13 * u);
    // S-029: the SPACE PROGRAM strip under the title; below it the building's own data on the left and the checklist
    // compacted to the right half.
    // The main screen's portrait canvas (two displays): strip, data and checklist each across the width.
    const bool tall = main_portrait(c_);
    const FacilityPortrait P = facility_portrait(c_, 20.5 * u, 4 * u, (4.5 + 2 * 16.3 + 14) * u);
    const double half = tall ? P.checklist.w : (c_.w - 10 * u) / 2, cards_x = tall ? P.checklist.x : 4 * u + half + 2 * u;
    const double cards_y = tall ? P.checklist.y : 32.5 * u;
    {
        ClassicCockpitPainter painter;
        const Rect strip = tall ? P.strip : Rect::f(4 * u, 20.5 * u, c_.w - 8 * u, 10 * u);
        const Rect data = tall ? P.data : Rect::f(4 * u, 32.5 * u, half, 51.1 * u);
        for (bool art : {true, false}) {
            paint_program_strip(c_, art, snap, painter, strip);
            paint_facility_data(c_, art, snap, painter, data);
        }
    }
    c_.text("PREPARATION CHECKLIST", 2.8, ACCENT, cards_x, cards_y);
    for (int index = 0; index < 3; ++index) {
        const Card& card = view->cards[index];
        double y = cards_y + (4.5 + index * 16.3) * u;
        const double room = half - 4 * u;
        panel(c_, Rect::f(cards_x, y, half, 14 * u));
        c_.text(card.label, 2.6, ACCENT, cards_x + 2 * u, y + 1.5 * u);
        c_.text(card.heading, fit_units(c_, card.heading, 4.2f, room), VALUE, cards_x + 2 * u, y + 4.7 * u);
        c_.text(card.hint, fit_units(c_, card.hint, 2.8f, room), LABEL, cards_x + 2 * u, y + 10 * u);
    }
    c_.text("Scene context live  |  Flight telemetry resumes when you launch", 2.6, MUTED, 4 * u,
            tall ? c_.h - 4.6 * u : 87 * u);
}

void Display::flight(const Snapshot& s) {
    const double u = c_.u;
    const double top = 13 * u, bottom = c_.h - 2.5 * u;
    const double left_w = c_.w * 0.44;
    const double x0 = 2.5 * u;
    const double metric_gap = .8 * u;
    const double col_w = (left_w - x0 - metric_gap) / 2;

    // The main screen's portrait canvas (two displays): instruments_portrait()'s panels, the tiles in four columns.
    const bool portrait = main_portrait(c_);
    const InstrumentsPortrait P = instruments_portrait(c_, false);
    const double pw = (P.telemetry.w - 3 * metric_gap) / 4, ph = (P.telemetry.h - 2 * metric_gap) / 3;
    auto cell = [&](int i) {
        return Rect::f(P.telemetry.x + (i % 4) * (pw + metric_gap), P.telemetry.y + (i / 4) * (ph + metric_gap), pw, ph);
    };
    // Compact Ap / Pe row keeps the countdowns in the label line.
    const double big_h = 7 * u;
    const Level pe_level = periapsis_level(s);  // like the cautions: no periapsis colour on the ground
    // R-008: the values are white; green Ap and cyan Pe identify them in the captions, so a coloured value means
    // only caution (amber) or warning (red), with the shared periapsis_level().
    Color pe_color = pe_level == Level::Bad ? BAD : pe_level == Level::Warn ? WARN : VALUE;
    bool hyperbolic = s.eccentricity >= 1;
    tile(portrait ? cell(0) : Rect::f(x0, top, col_w, big_h), "APOAPSIS", hyperbolic ? "Escape" : fmt::distance(s.apoapsis), VALUE,
         hyperbolic ? "" : fmt::countdown(s.time_to_apoapsis), GOOD);
    std::string pe_note = s.on_ground()              ? ""
                          : s.periapsis < 0                ? "below the surface"
                          : s.periapsis < s.atmosphere_depth ? "inside the atmosphere" : "";
    tile(portrait ? cell(1) : Rect::f(x0 + col_w + metric_gap, top, col_w, big_h), "PERIAPSIS", fmt::distance(s.periapsis), pe_color,
         fmt::countdown(s.time_to_periapsis), ACCENT);
    // R-008: vertical speed is amber only while falling toward the ground, the condition that opens DESCENT
    // (descent() with the same hysteresis the ORBIT panel uses); a normal half-orbit's negative rate stays white.
    const bool falling = descent(s, descent_active_).has_value();

    struct Row {
        const char* la;
        std::string va;
        Color ca;
        const char* lb;
        std::string vb;
        Color cb;
    };
    const Row rows[] = {
        {"ALTITUDE", fmt::distance(s.altitude), VALUE, "VERTICAL SPEED", fmt::speed(s.vertical_speed),
         falling ? WARN : VALUE},
        {"ORBITAL SPEED", fmt::speed(s.orbital_speed), VALUE, "SURFACE SPEED", fmt::speed(s.surface_speed), VALUE},
        {"INCLINATION", fmt::degrees(s.inclination), VALUE, "ECCENTRICITY", fmt::str("%.4f", s.eccentricity), VALUE},
        {"PERIOD", hyperbolic ? "--" : fmt::duration(s.period, day_hours_), VALUE, "SEMI-MAJOR AXIS",
         fmt::distance(s.semi_major_axis), VALUE},
    };
    if (portrait) {
        // Four columns: APOAPSIS PERIAPSIS ALTITUDE VERTICAL SPEED, then the speeds and shape, then PERIOD and
        // SEMI-MAJOR AXIS with the periapsis note in the free half of the last row.
        int k = 2;
        for (const Row& row : rows) {
            tile(cell(k), row.la, row.va, row.ca);
            tile(cell(k + 1), row.lb, row.vb, row.cb);
            k += 2;
        }
        const Rect note = cell(10);
        if (!pe_note.empty())
            c_.text("PERIAPSIS: " + upper_text(pe_note), VALUE_FLOOR, pe_color, note.x + u, note.centery(), Anchor::MidLeft);
    } else {
        double y = top + big_h + metric_gap;
        const double row_h = 7 * u;
        for (const Row& row : rows) {
            tile(Rect::f(x0, y, col_w, row_h), row.la, row.va, row.ca);
            tile(Rect::f(x0 + col_w + metric_gap, y, col_w, row_h), row.lb, row.vb, row.cb);
            y += row_h + metric_gap;
        }
        if (!pe_note.empty()) c_.text("PERIAPSIS: " + upper_text(pe_note), 1.8, pe_color, x0 + u, y - .3 * u);
    }
    if (portrait) {
        // Classic has no NEXT EVENTS: RESOURCES and STAGING share the left column (a kerbal's resources fill it).
        const Rect column = span(P.resources, P.staging);
        const double res_h = s.eva() ? column.h : (column.h - 1.6 * u) * .45;
        const Rect res = Rect::f(column.x, column.y, column.w, res_h);
        resources(res, s);
        left_panel(res);
        if (!s.eva()) {
            const Rect stages = Rect::f(column.x, res.bottom() + 1.6 * u, column.w, column.bottom() - res.bottom() - 1.6 * u);
            staging(stages, s);
            left_panel(stages);
        }
    } else if (s.eva()) {  // a kerbal has no stages: its resources take the staging panel's place
        const Rect res = Rect::f(x0, 54 * u, left_w - x0, bottom - 54 * u);
        resources(res, s);
        left_panel(res);
    } else {
        const Rect res = Rect::f(x0, 54 * u, left_w - x0, 25 * u), stages = Rect::f(x0, 80.6 * u, left_w - x0, bottom - 80.6 * u);
        resources(res, s);
        staging(stages, s);
        left_panel(res), left_panel(stages);
    }

    const FlightLayout layout = flight_layout(c_);
    orbit(layout.orbit, s);
    vessel(layout.vessel, s);
    navball_.draw(c_, layout.navball, s.nav);
}

void Display::tile(const Rect& rect, const std::string& label, const std::string& value, Color color,
                   const std::string& note, std::optional<Color> caption) {
    if (on_tile_begin) on_tile_begin(rect);
    const double u = c_.u, pad = 1 * u;
    panel(c_, rect);
    // S-004: a caution / warning value also fills its label row in that colour, with a triangle / square, so the state
    // never rests on hue alone (amber vs green or white is nearly invisible under deuteranopia).
    const bool band = color == WARN || color == BAD;
    if (band) {
        c_.fill_rect(float(rect.x + .3 * u), float(rect.y + .3 * u), float(rect.w - .6 * u), float(2.5 * u), color);
        caution_mark(c_, rect.x + pad, rect.y + 1.55 * u, 1.4 * u, color == BAD, BAND_INK);
    }
    const double label_x = band ? rect.x + pad + 2.0 * u : rect.x + pad;
    c_.text(label, 1.9, band ? BAND_INK : caption.value_or(LABEL), label_x, rect.y + .7 * u);
    c_.text(value, 4.0, color, rect.x + pad, rect.y + 2.9 * u);
    if (!note.empty())  // R-006
        c_.text(note, VALUE_FLOOR, band ? BAND_INK : LABEL, rect.right() - pad, rect.y + .5 * u, Anchor::TopRight);
    if (on_tile_end) on_tile_end(rect);
}

void Display::resources(const Rect& rect, const Snapshot& snap) {
    const double u = c_.u;
    panel(c_, rect);
    c_.text("RESOURCES", 2.4, LABEL, rect.x + 1.3 * u, rect.y + u);
    const auto resource_names = hmi_resource_names(snap);
    const auto resource_labels = hmi_resource_labels(snap, RESOURCE_LABELS.data());
    const bool native = snap.systems && snap.systems->native_resources;
    c_.text(snap.eva()  ? "CARRIED BY THE KERBAL \xC2\xB7 KSP UNITS"
            : native ? "VESSEL TOTALS \xC2\xB7 NATIVE UNITS"
                     : "VESSEL TOTALS \xC2\xB7 KSP UNITS",
            main_portrait(c_) ? VALUE_FLOOR : 1.7f, MUTED, rect.right() - 1.3 * u, rect.y + u, Anchor::TopRight);  // CL-10
    if (!snap.systems) {
        c_.text("Resource data unavailable", 2.4, MUTED, rect.centerx(), rect.centery(), Anchor::Center);
        return;
    }
    std::vector<std::pair<int, const Resource*>> visible;  // index in RESOURCE_NAMES, resource
    for (int i = 0; i < static_cast<int>(resource_names.size()); ++i) {
        const Resource* found = nullptr;
        for (const auto& r : snap.systems->resources)
            if (r.name == resource_names[i]) found = &r;  // last one wins, as a dict built from the tuple
        if (found && (i < 4 || found->capacity.value_or(0) > 0)) visible.emplace_back(i, found);
    }
    if (visible.empty()) {  // a kerbal without a jetpack carries nothing; a vessel always has some slot
        if (snap.eva()) c_.text("No propellant carried", 2.4, MUTED, rect.centerx(), rect.centery(), Anchor::Center);
        return;
    }
    std::vector<int> names;
    for (const auto& v : visible) names.push_back(v.first);
    if (!gauge_layout_ || !(gauge_layout_->rect == rect) || gauge_layout_->names != names ||
        gauge_layout_->labels != resource_labels) {
        GaugeLayout g;
        g.rect = rect;
        g.names = names;
        g.labels = resource_labels;
        double text_h = (GAUGE_LABEL + GAUGE_AMOUNT + GAUGE_GAP) * u;
        auto l = gauges::layout(rect.x + .6 * u, rect.y + 4.2 * u, rect.w - 1.2 * u, rect.h - 4.6 * u,
                                static_cast<int>(names.size()), text_h, .4 * u);
        g.radius = l.radius;
        // The labels may use the cell's width less a small margin on the main portrait canvas, whose four cells are
        // narrower in units than landscape's: with a wider fallback font (Arial on a Mac) the labels shrank below
        // the landscape size there (visual QA T-03). A label that fits at full size is unchanged.
        const double margin = main_portrait(c_) ? .8 * u : 2 * u;
        double room = 1e300;
        for (const auto& cell : l.cells) {
            g.cells.push_back({cell.cx, cell.cy, cell.cell_x, cell.cell_w});
            room = std::min(room, cell.cell_w - margin);
        }
        int widest = 1;
        for (int n : names) widest = std::max(widest, c_.text_width(c_.font(GAUGE_LABEL), resource_labels[n]));
        g.label_units = static_cast<float>(std::floor(GAUGE_LABEL * std::min(1.0, room / widest) * 20) / 20);
        gauge_layout_ = std::move(g);
    }
    const GaugeLayout& g = *gauge_layout_;
    for (size_t i = 0; i < visible.size(); ++i) {
        const auto& cell = g.cells[i];
        gauge(*visible[i].second, resource_labels[visible[i].first], cell[0], cell[1], g.radius, cell[3] - 2 * u,
              g.label_units);
    }
}

SDL_Texture* Display::gauge_face(int radius, int state, const std::string& name) {
    auto key = std::make_tuple(radius, state, name);
    auto found = gauge_faces_.find(key);
    if (found != gauge_faces_.end()) return found->second;
    if (gauge_faces_.size() > 40) {
        for (auto& [k, texture] : gauge_faces_) gpu::destroy(texture);
        gauge_faces_.clear();
    }
    int side = 2 * radius + 4, big = 2 * side;
    SDL_Surface* hi = SDL_CreateRGBSurfaceWithFormat(0, big, big, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Surface* lo = SDL_CreateRGBSurfaceWithFormat(0, side, side, 32, SDL_PIXELFORMAT_ARGB8888);
    SDL_Renderer* renderer = hi ? SDL_CreateSoftwareRenderer(hi) : nullptr;
    SDL_Texture* texture = nullptr;
    if (hi && lo && renderer) {
        {
            Canvas f(renderer, big, big, false);
            f.clear(PANEL);
            const double c = side, r = 2.0 * radius;
            const bool live = state == GAUGE_LIVE;
            // Style review S-012: a dark face (#0B1017) in a dark metal bezel, so the brightest thing in the gauge is
            // the data (white needle, the % in the level colour), not the chrome. Same footprint as before.
            gradient_disc(f, c, c, r, {{0, 112}, {.38, 88}, {.52, 46}, {.70, 58}, {1, 92}});
            f.ring(float(c), float(c), float(r), std::max(1.0f, rnd(.012 * r)), Color{30, 34, 40});
            gradient_disc(f, c, c, std::round(.88 * r), {{0, 34}, {.5, 64}, {1, 100}});
            f.circle(float(c), float(c), float(std::round(.83 * r)), Color{8, 10, 14});
            f.arc(float(c), float(c), float(.95 * r), 100 * PI / 180, 160 * PI / 180, std::max(2.0f, rnd(.03 * r)),
                  Color{150, 158, 168});
            static const Color RIM[3] = {{22, 30, 42}, {18, 24, 32}, {16, 20, 26}};
            static const Color MID[3] = {{11, 16, 23}, {12, 16, 22}, {12, 15, 20}};
            const Color rim = RIM[state], mid = MID[state];
            int fr = static_cast<int>(std::lround(gauges::FACE * r));
            for (int i = fr; i > 0; i -= std::max(1, fr / 48)) {
                double t = std::pow(std::clamp((fr - i) / (.45 * fr), 0.0, 1.0), .7);  // darker towards the rim
                f.circle(float(c), float(c), float(i), mix(rim, mid, t));
            }
            const Color ink = live ? LABEL : state == GAUGE_UNKNOWN ? Color{84, 96, 114} : Color{58, 66, 80};
            auto [px, py] = gauges::pivot(c, c, r);
            if (live) {
                dial_sector(f, px, py, gauges::ZONE_OUT * r, gauges::ZONE_IN * r, 0, gauges::BAD_BELOW,
                            Color{214, 30, 30}, 1);
                dial_sector(f, px, py, gauges::ZONE_OUT * r, gauges::ZONE_IN * r, gauges::BAD_BELOW,
                            gauges::WARN_BELOW, Color{236, 150, 20}, 1);
            }
            for (int step = 0; step <= 8; ++step) {
                double length = step == 4 ? .22 : step % 2 == 0 ? .16 : .09;
                double half = (step % 2 == 0 ? .050 : .026) * r / 2;
                double a = gauges::angle(step / 8.0), dx = std::cos(a), dy = -std::sin(a), nx = std::sin(a),
                       ny = std::cos(a);
                double outer = gauges::SCALE * r, inner = (gauges::SCALE - length) * r;
                f.polygon({{float(px + dx * outer + nx * half), float(py + dy * outer + ny * half)},
                           {float(px + dx * outer - nx * half), float(py + dy * outer - ny * half)},
                           {float(px + dx * inner - nx * half), float(py + dy * inner - ny * half)},
                           {float(px + dx * inner + nx * half), float(py + dy * inner + ny * half)}},
                          ink, false);
            }
            for (auto [s, fraction] : {std::pair{"E", 0.0}, std::pair{"F", 1.0}}) {
                auto p = gauges::point(px, py, gauges::LETTERS * r, fraction);
                face_text(f, s, .40 * r, ink, p.first, p.second);
            }
            gauge_icon(f, name, c, c - .13 * r, .34 * r, ink, mid);  // no window box: the % sits on the dark face
            f.flush();
        }
        SDL_RenderPresent(renderer);
        if (SDL_SoftStretchLinear(hi, nullptr, lo, nullptr) == 0) {
            texture = gpu::from_surface(c_.renderer(), lo);
            if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
        }
    }
    if (renderer) SDL_DestroyRenderer(renderer);
    if (lo) SDL_FreeSurface(lo);
    if (hi) SDL_FreeSurface(hi);
    if (texture) gauge_faces_[key] = texture;  // a failed upload is tried again on a later frame
    return texture;
}

void Display::gauge(const Resource& resource, const std::string& label, double cx, double cy, double radius,
                    double room, float label_units) {
    const double u = c_.u;
    auto fraction = resource.fraction();
    int r = std::max(4, static_cast<int>(radius));
    bool absent = !fraction && resource.capacity && *resource.capacity == 0;
    int state = fraction ? GAUGE_LIVE : absent ? GAUGE_ABSENT : GAUGE_UNKNOWN;
    if (on_gauge) on_gauge(label, Rect::f(cx - radius, cy - radius, 2 * radius, 2 * radius));
    if (SDL_Texture* face = gauge_face(r, state, resource.name)) {
        float side = static_cast<float>(2 * r + 4);
        // the face is centred with integer rects on (int(cx), int(cy))
        int left = static_cast<int>(cx) - (2 * r + 4) / 2, top = static_cast<int>(cy) - (2 * r + 4) / 2;
        c_.image(face, static_cast<float>(left), static_cast<float>(top), side, side);
    }
    auto [px, py] = gauges::pivot(static_cast<int>(cx), static_cast<int>(cy), r);
    Color color = MUTED, digits = MUTED;
    std::string window, amount, reference;
    if (fraction) {
        color = *fraction <= gauges::BAD_BELOW ? BAD : *fraction <= gauges::WARN_BELOW ? WARN : GOOD;
        digits = color == GOOD ? DIGITS : color;
        std::vector<Pt> needle;
        for (auto [x, y] : gauges::needle(px, py, r, *fraction)) needle.push_back({float(x), float(y)});
        c_.polygon(needle, Color{232, 238, 245});  // S-012: white needle #E8EEF5 on the dark face
        window = fmt::str("%lld%%", py_round(100 * *fraction));
        amount = amount_text(*resource.amount) + " / " + amount_text(*resource.capacity);
        reference = amount_text(*resource.capacity) + " / " + amount_text(*resource.capacity);
        // R-005: LOW / CRIT after the amount repeat the colour in words; the reference width includes the word, so
        // the line shrinks (never shortens) only when a long capacity and the word do not fit together.
        if (const char* tag = resource_tag(fraction); *tag) {
            amount += std::string("  ") + tag;
            reference += std::string("  ") + tag;
        }
    } else {
        window = absent ? "N/A" : "--";
        amount = reference = absent ? "NOT INSTALLED" : "--";
    }
    // charcoal hub with a small highlight, over the needle
    float hub = static_cast<float>(.13 * r), hx = static_cast<float>(std::round(px)), hy = static_cast<float>(std::round(py));
    c_.circle(hx, hy, hub, Color{20, 21, 24});
    c_.circle(hx, hy, .78f * hub, Color{58, 60, 66});
    c_.circle(hx - .22f * hub, hy - .22f * hub, .22f * hub, Color{92, 95, 102});
    // S-012: the % at up to 3.4u inside the face, in the level colour (no black box).
    {
        float units = 3.4f;
        const double room = gauges::WINDOW_W * r * 1.15;
        while (units > 1.0f && c_.text_width(c_.font(units), window) > room) units -= .1f;
        units = std::min(units, float(.62 * r / u));
        c_.text(window, units, digits == DIGITS ? VALUE : digits, cx,
                cy + (gauges::WINDOW_TOP + gauges::WINDOW_BOTTOM) / 2 * r, Anchor::Center);
    }
    double top = cy + gauges::BELOW_CENTRE * r;
    c_.text(label, label_units, fraction ? LABEL : MUTED, cx, top, Anchor::MidTop);
    int width = c_.text_width(c_.font(GAUGE_AMOUNT), reference);
    float amount_units = static_cast<float>(std::floor(GAUGE_AMOUNT * std::min(1.0, room / std::max(width, 1)) * 20) / 20);
    c_.text(amount, amount_units, color, cx, top + (label_units + GAUGE_GAP) * u, Anchor::MidTop);
}

void Display::staging(const Rect& rect, const Snapshot& snap) {
    const double u = c_.u;
    panel(c_, rect);
    c_.text("STAGING", 2.4, LABEL, rect.x + 1.3 * u, rect.y + u);
    const auto& data = snap.systems;
    std::string current = data && data->current_stage ? std::to_string(*data->current_stage) : "--";
    c_.text("CURRENT " + current, 2.4, ACCENT, rect.right() - 1.3 * u, rect.y + u, Anchor::TopRight);
    if (!data || data->stages.empty()) {
        c_.text((!data || data->native_resources) ? "Stage data unavailable" : "No pending activation stages", 2.2, MUTED, rect.centerx(),
                rect.y + 8 * u, Anchor::Center);
        return;
    }
    for (size_t index = 0; index < data->stages.size() && index < 4; ++index) {
        const Stage& stage = data->stages[index];
        double y = rect.y + (5 + index * 2.7) * u;
        bool active = data->current_stage && stage.number == *data->current_stage;
        Color color = active ? ACCENT : VALUE;
        c_.text(fmt::str("%02d  %s", stage.number, active ? "CURRENT" : "PENDING"), 2.2, color, rect.x + 1.3 * u, y);
        c_.text((stage.parts ? std::to_string(*stage.parts) : std::string("--")) + " parts", VALUE_FLOOR, LABEL, rect.centerx(), y);
        c_.text(stage.delta_v ? "DV " + fmt::speed(*stage.delta_v) : "DV --", 2.2, color, rect.right() - 1.3 * u, y,
                Anchor::TopRight);
    }
}

int Display::apsis_label_width() {
    Font& f = c_.font(2.8);
    return std::max(c_.text_width(f, "Ap"), c_.text_width(f, "Pe"));
}

namespace {
// Nice spacing of ORBIT's time ticks: about `want` seconds, rounded to a readable step.
double tick_step(double want) {
    static const double steps[] = {10,    30,    60,     120,    300,    600,    900,    1800,    3600,    7200,
                                   10800, 21600, 43200,  86400,  172800, 432000, 864000, 2160000, 4320000, 8640000,
                                   21600000, 43200000, 86400000, 216000000};
    for (double step : steps)
        if (step >= want) return step;
    return steps[sizeof steps / sizeof steps[0] - 1];
}
std::string tick_text(double t) {
    const long long s = std::llround(t);
    if (s % 86400 == 0 && s >= 86400) return fmt::str("+%lldd", s / 86400);
    if (s % 3600 == 0) return fmt::str("+%lldh", s / 3600);
    if (s >= 3600) return fmt::str("+%lldh%02lld", s / 3600, (s % 3600) / 60);
    if (s % 60 == 0) return fmt::str("+%lldm", s / 60);
    return fmt::str("+%llds", s);
}
// A readable length near `want` metres: 1, 2 or 5 times a power of ten.
double nice_length(double want) {
    if (!(want > 0) || !std::isfinite(want)) return 0;
    const double p = std::pow(10, std::floor(std::log10(want)));
    for (double k : {5.0, 2.0, 1.0})
        if (k * p <= want) return k * p;
    return p;
}
Axes side_axes(const Axes& top) {
    const Vec3 north{0, 1, 0};  // kRPC's body non-rotating frame: y towards the north pole
    auto x = unit(top.x - north * dot(top.x, north));
    return Axes{x ? *x : Vec3{1, 0, 0}, north};
}
std::string degrees(double radians) { return fmt::str("%.1f°", radians * 180 / PI); }
}  // namespace

bool Display::label_free(const Rect& r) const { return orbit_labels_.free(r); }

bool Display::behind_body(const OrbitState& state, const Vec3& v, double radius) const {
    if (!orbit_side) return false;
    const Vec3 toward = cross(state.axes.x, state.axes.y);  // x right, y up: z out of the screen
    auto [x, y] = state.project(v);
    return dot(v, toward) < 0 && std::hypot(x, y) < radius;
}

Rect Display::orbit_pin(Pt p, const std::string& legend, Color fill, int dir, bool hollow) {
    const double u = c_.u;
    // ksp1 with the game's art: KSP's own Ap / Pe / AN / DN icon with its caption beside it (MapNode.AttachLabel).
    const std::string key = legend == "Ap" ? "map.ap" : legend == "Pe" ? "map.pe" : legend == "AN" ? "map.an" : legend == "DN" ? "map.dn" : "";
    // A planned (hollow) pin is always the drawn one: the game's icon has no hollow form.
    if (const GameIcons* gi = game_icons(); gi && !orbit_crt && !key.empty() && !hollow) {
        const float size = float((orbit_detail ? 3.4 : 2.2) * u);  // S-016: the scene's pins 3.0u+
        if (gi->draw(c_, key, p.x, p.y, size, fill)) {
            const double half = size / 2.0;
            const Rect box = Rect::f(p.x - half, p.y - half, 2 * half, 2 * half);
            const float units = orbit_detail ? 2.4f : 1.4f;
            const double x = dir == 1 || legend == "AN" ? p.x + half + .2 * u : legend == "DN" ? p.x - half - .2 * u : p.x;
            const double y = legend == "Ap" || legend == "Pe" ? p.y - half - .7 * u : p.y;
            const Anchor a = legend == "AN" ? Anchor::MidLeft : legend == "DN" ? Anchor::MidRight : Anchor::Center;
            orbit_text(legend, units, fill, x, y, a);
            orbit_labels_.reserve(box);
            return box;
        }
    }
    // S-016: the ORBIT scene's 68u plot letters its pins at 3.0u (the 30u inset keeps 1.7u).
    const float units = orbit_detail ? 3.0f : 1.7f;
    const double w = c_.text_width(c_.font(units), legend) + 1.0 * u, h = (orbit_detail ? 3.4 : 2.3) * u;
    double tip = (orbit_detail ? 1.0 : .75) * u;
    Rect box;
    std::vector<Pt> shape;
    auto P = [](double x, double y) { return Pt{static_cast<float>(x), static_cast<float>(y)}; };
    // An upward pin on top of an earlier one (IMPACT and Ap a few pixels apart on a descent, visual QA 2026-12-05)
    // turns to the side that is free: its tip stays on the point.
    // The side covering the least (a planet's disc weighs little next to a pin or the vessel icon).
    // Visual QA 2026-12-06 (SIM-01, CL-01, AP-08, K1-12, K2-25, SP-17): a pin on the vessel icon (Pe with the vessel at
    // periapsis, IMPACT and Ap beside a kerbal) was covered by it on every side: the pin's stem then grows, up to
    // twice, so its legend stands clear of the icon; the first free candidate wins, else the least covered.
    if (dir == 0 && !orbit_labels_.free(Rect::f(p.x - w / 2, p.y - tip - h, w, h))) {
        const double base = tip;
        long best = -1;
        int best_dir = 0;
        double best_tip = tip;
        for (double lift : {0.0, 1.2 * u, 2.4 * u}) {
            const double t = base + lift;
            const Rect sides[] = {Rect::f(p.x - w / 2, p.y - t - h, w, h), Rect::f(p.x + t, p.y - h / 2, w, h),
                                  Rect::f(p.x - t - w, p.y - h / 2, w, h)};
            for (int i = 0; i < 3; ++i) {
                const long o = orbit_labels_.free(sides[i]) ? 0 : orbit_labels_.overlap(sides[i]) + 1;
                if (best < 0 || o < best) best = o, best_dir = i, best_tip = t;
            }
            if (best == 0) break;
        }
        dir = best_dir, tip = best_tip;
    }
    if (dir == 0) {
        box = Rect::f(p.x - w / 2, p.y - tip - h, w, h);
        shape = {P(box.x, box.y), P(box.right(), box.y), P(box.right(), box.bottom()), P(p.x + tip, box.bottom()),
                 P(p.x, p.y), P(p.x - tip, box.bottom()), P(box.x, box.bottom())};
    } else if (dir == 1) {
        box = Rect::f(p.x + tip, p.y - h / 2, w, h);
        shape = {P(p.x, p.y), P(box.x, box.y), P(box.right(), box.y), P(box.right(), box.bottom()), P(box.x, box.bottom())};
    } else {
        box = Rect::f(p.x - tip - w, p.y - h / 2, w, h);
        shape = {P(box.x, box.y), P(box.right(), box.y), P(p.x, p.y), P(box.right(), box.bottom()), P(box.x, box.bottom())};
    }
    const double cx = box.x + box.w / 2.0, cy = box.y + box.h / 2.0;
    // Convex pieces of the outline grown by g pixels (negative: inset). Canvas::polygon fills convex shapes only:
    // the downward pin is its box and its tip triangle; the side pins are convex pentagons.
    auto pieces = [&](double g) {
        std::vector<std::vector<Pt>> out;
        if (dir == 0) {
            out.push_back({P(box.x - g, box.y - g), P(box.right() + g, box.y - g), P(box.right() + g, box.bottom() + g),
                           P(box.x - g, box.bottom() + g)});
            const double base = g > 0 ? box.bottom() : box.bottom() + g, half = g > 0 ? tip + 1.41 * g : tip + .41 * g;
            out.push_back({P(p.x - half, base), P(p.x + half, base), P(p.x, p.y + 1.41 * g)});
        } else {
            std::vector<Pt> q;
            for (const Pt& v : shape) {
                const double dx = v.x - cx, dy = v.y - cy, k = std::hypot(dx, dy);
                q.push_back(P(v.x + (k > 0 ? dx / k : 0) * g, v.y + (k > 0 ? dy / k : 0) * g));
            }
            out.push_back(std::move(q));
        }
        return out;
    };
    for (const auto& piece : pieces(.18 * u)) c_.polygon(piece, orbit_ink(BG));  // a dark rim over lines and planet
    for (const auto& piece : pieces(0)) c_.polygon(piece, orbit_ink(fill));
    if (hollow)  // review R-024: planned pins are outlines (0.25u) around the well colour, solid ones stay current
        for (const auto& piece : pieces(-std::max(1.0, .25 * u))) c_.polygon(piece, orbit_well);
    orbit_text(legend, units, hollow ? fill : VALUE, cx, cy, Anchor::Center);
    orbit_labels_.reserve(box);
    return box;
}

void Display::pin_value(const Rect& box, double, const std::string& top, const std::string& bottom, Color ink) {
    if (top.empty() && bottom.empty()) {
        orbit_labels_.reserve(box);
        return;
    }
    orbit_tags_.push_back(OrbitTag{box, top, bottom, ink});
}

void Display::place_orbit_tags() {
    // Review R-023: every pin is drawn and reserved first, then each label takes the first free position of right,
    // left, above and below its pin (labelplace.hpp) on an opaque plate of the well colour with 0.3u padding, so
    // no orbit line, pin or other label crosses it. A label is never hidden.
    const double u = c_.u;
    // R-006: in the INSTRUMENTS inset both lines carry values (distances, T- times): the 2.2u value floor.
    // S-016: the ORBIT scene's labels scale with its plot: values 2.4u, countdowns 2.2u in MUTED (S-003, 4.6:1).
    const float big = orbit_detail ? 2.4f : VALUE_FLOOR, small = VALUE_FLOOR;
    const Color when_ink = orbit_detail ? MUTED : LABEL;
    const int pad = std::max(1, static_cast<int>(std::lround(.3 * u))), gap = std::max(1, static_cast<int>(std::lround(.3 * u)));
    for (const OrbitTag& t : orbit_tags_) orbit_labels_.reserve(t.anchor);
    struct Placed {
        Rect plate;
        int top_h;
    };
    std::vector<Placed> placed;
    placed.reserve(orbit_tags_.size());
    for (const OrbitTag& t : orbit_tags_) {
        Rect a, b;
        {
            const Canvas::Measure measure(c_);  // through the skin's lettering hook: its size, case and spacing
            if (!t.top.empty()) a = orbit_text(t.top, t.units > 0 ? t.units : big, t.ink, 0, 0, Anchor::TopLeft);
            if (!t.bottom.empty()) b = orbit_text(t.bottom, small, when_ink, 0, 0, Anchor::TopLeft);
        }
        const int w = std::max(a.w, b.w) + 2 * pad, h = a.h + b.h + 2 * pad;
        placed.push_back({orbit_labels_.place(t.anchor, w, h, gap), a.h});
    }
    const Color plate = orbit_well;  // opaque: one batch of plain rectangles
    for (const Placed& p : placed)
        c_.fill_rect(static_cast<float>(p.plate.x), static_cast<float>(p.plate.y), static_cast<float>(p.plate.w),
                     static_cast<float>(p.plate.h), plate);
    for (size_t i = 0; i < placed.size(); ++i) {
        const OrbitTag& t = orbit_tags_[i];
        const Rect& r = placed[i].plate;
        if (!t.top.empty()) orbit_text(t.top, t.units > 0 ? t.units : big, t.ink, r.x + pad, r.y + pad, Anchor::TopLeft);
        if (!t.bottom.empty()) orbit_text(t.bottom, small, when_ink, r.x + pad, r.y + pad + placed[i].top_h, Anchor::TopLeft);
    }
    orbit_tags_.clear();
}

void Display::vessel_icon(Pt p, const std::string& type) {
    const double u = c_.u, k = orbit_detail ? 1.25 : 1.0;
    if (const GameIcons* gi = game_icons(); gi && !orbit_crt && gi->draw(c_, game_art_vessel_key(type), p.x, p.y, float(2.8 * u * k), VALUE))
        return;
    c_.circle(p.x, p.y, static_cast<float>(1.55 * u * k), orbit_ink(BG));
    c_.ring(p.x, p.y, static_cast<float>(1.55 * u * k), static_cast<float>(std::max(1.0, .12 * u)), orbit_ink(MUTED));
    vessel_glyph(c_, p, type, u * k, orbit_ink(VALUE));
}

Color Display::orbit_ink(Color original) const {
    if (!orbit_crt) return original;
    if (original == BG) return Color{0,8,3};
    if (original == ATMOSPHERE) return Color{3,32,12};
    if (original == MANEUVER || original == orbit_style.target || original == orbit_style.encounter || original == MUTED)
        return Color{48,178,84};
    if (original == VALUE || original == WARN || original == BAD) return Color{156,255,181};
    return Color{83,232,120};
}

void Display::orbit_line(const std::vector<Pt>& points, bool closed, float width, Color color) {
    if (orbit_crt) {
        c_.polyline(points,closed,width+float(.45*c_.u),Color{3,35,13});
        c_.polyline(points,closed,width+float(.17*c_.u),Color{12,78,31});
    }
    c_.polyline(points,closed,width,orbit_ink(color));
}

void Display::orbit(const Rect& rect, const Snapshot& s) {
    last_orbit_rect = rect;
    const double u = c_.u;
    if (panel_titles) panel(c_, rect);
    last_descent = descent(s, descent_active_);
    descent_active_ = last_descent.has_value();
    last_descent_map = false;
    const bool descending = last_descent && !orbit_system;
    Rect title;
    if (panel_titles) title = c_.text(descending ? "DESCENT" : "ORBIT", 2.6, LABEL, rect.x + 1.8 * u, rect.y + 1.8 * u);
    if (s.orbit_state && panel_titles && !descending)  // coming down: BURN / IMPACT there, the model on the bottom line
        c_.text("INERTIAL", 1.8, MUTED, rect.right() - 1.8 * u, rect.y + 1.8 * u, Anchor::TopRight);
    // Escape trajectories are unbounded: contain every primitive, including off-screen vessel markers, without
    // covering the panel title, and always give the caller its clip back.
    const Rect previous_clip = c_.clip();
    Rect plot = Rect::f(rect.x + 1.2 * u, rect.y + 5 * u, rect.w - 2.4 * u, rect.h - 6.2 * u);
    c_.set_clip(previous_clip.clip(plot));
    // Pin labels: tested on a 0.25u grid so sub-pixel motion of a pin cannot flip its label between sides.
    orbit_labels_.reset(std::max(1, static_cast<int>(std::lround(.25 * u))), previous_clip.clip(plot));
    orbit_tags_.clear();
    try {
        if (last_descent && !orbit_system) {  // coming down: the DESCENT view (Ctrl+9 still shows the system)
            descent_view(rect, s, *last_descent);
        } else if (orbit_side && s.orbit_state) {  // the same drawing, seen from the equatorial plane, north up
            Snapshot side = s;
            side.orbit_state->axes = side_axes(s.orbit_state->axes);
            orbit_contents(rect, side);
        } else {
            orbit_contents(rect, s);
        }
    } catch (...) {
        orbit_tags_.clear();
        c_.set_clip(previous_clip);
        throw;
    }
    orbit_tags_.clear();
    c_.set_clip(previous_clip);
    if (descending) {
        const Rect row = panel_titles ? Rect::f(rect.x, rect.y + 1.2 * u, rect.w - 1.8 * u, 3.4 * u) : descent_title;
        const Rect keep = panel_titles ? title : descent_title_keepout;
        if (row.w > 0) descent_title_chips(row, keep, *last_descent);
    }
}

// Right-aligned in `row`, never over the panel's title (`keepout`) nor past the row: the text shrinks to fit the room
// left (down to 1.4u), then the impact countdown gives way to the burn's; with no room at all nothing is drawn.
void Display::descent_title_chips(const Rect& row, const Rect& keepout, const Descent& d) {
    const double u = c_.u;
    const auto clock = [](double t) { return fmt::mmss(t); };
    std::vector<std::pair<std::string, Color>> parts;
    if (d.burn) {
        if (!d.burn->possible) parts.push_back({"CANNOT STOP", BAD});
        else if (d.burn->in && *d.burn->in < 0) parts.push_back({"BURN NOW", BAD});
        else if (d.burn->in) parts.push_back({"BURN " + clock(*d.burn->in), orbit_style.planned});
    }
    if (std::isfinite(d.impact_in) && d.impact_in >= 0) parts.push_back({"IMPACT " + clock(d.impact_in), BAD});
    if (parts.empty()) return;
    const double left = keepout.w > 0 ? std::max(double(row.x), keepout.right() + .8 * u) : double(row.x);
    const double room = row.right() - left;
    constexpr float MIN_UNITS = 1.4f;
    float units = descent_title_units;
    double w = 0, gap = 0, pad = 0;
    auto measure = [&] {
        Font& f = c_.font(units);
        const double k = units / descent_title_units;  // the chip's padding and gap shrink with its text
        gap = 2.0 * u * k, pad = .8 * u * k, w = 2 * pad;
        for (size_t i = 0; i < parts.size(); ++i) w += c_.text_width(f, parts[i].first) + (i ? gap : 0);
    };
    for (measure(); w > room;) {
        if (units > MIN_UNITS) {  // proportional first, then 0.1u steps: glyph widths round to whole pixels
            const float next = float(std::floor(units * room / w * 10) / 10);
            units = std::max(MIN_UNITS, std::min(next, units - .1f));
        } else if (parts.size() > 1) {
            parts.pop_back(), units = descent_title_units;
        } else {
            return;
        }
        measure();
    }
    const double h = c_.font(units).height() + .3 * u * units / descent_title_units;
    const Rect chip = Rect::f(row.right() - w, row.centery() - h / 2, w, h);
    descent_chip_ = chip, descent_chip_keepout_ = keepout;
    c_.rounded_rect(chip, float(.5 * u), Color{14, 16, 18});
    double x = chip.right() - pad;
    for (size_t i = parts.size(); i-- > 0;) {
        const Rect r = c_.text(parts[i].first, units, parts[i].second, x, chip.centery(), Anchor::MidRight);
        x = r.x - gap;
    }
}

void Display::orbit_contents(const Rect& rect, const Snapshot& s) {
    last_vessel_marker.reset();
    if (s.orbit_state) {
        inertial_orbit(rect, s);
        return;
    }
    const double u = c_.u;
    // Reserve room for the labels outside both apsis markers.
    double side_margin = apsis_label_width() + 2.6 * u;
    Rect area = rect.inflate(-2 * side_margin, -10 * u).move(0, 2 * u);

    double radius = std::max(s.body_radius, 1.0);
    double atmo = radius + s.atmosphere_depth;
    double e = s.eccentricity, a = s.semi_major_axis;
    double rp = a * (1 - e);
    bool elliptic = e < 1 && a > 0;
    double xmin, xmax, ymax;
    if (elliptic) {
        double ra = a * (1 + e), b = a * std::sqrt(1 - e * e);
        xmin = std::min(-ra, -atmo), xmax = std::max(rp, atmo), ymax = std::max(b, atmo);
    } else {  // hyperbolic: show the neighbourhood of the body only
        double view = std::max(4 * atmo, 2.5 * std::fabs(rp));
        xmin = -view, xmax = view, ymax = view;
    }
    double scale = std::min(area.w / (xmax - xmin), area.h / (2 * ymax));
    double fx = area.centerx() - (xmin + xmax) / 2 * scale;  // focus (body centre) on screen
    double fy = area.centery();
    auto to_screen = [&](double r, double nu) {
        return Pt{static_cast<float>(fx + r * std::cos(nu) * scale), static_cast<float>(fy - r * std::sin(nu) * scale)};
    };
    if (s.atmosphere_depth > 0)
        c_.circle(static_cast<float>(fx), static_cast<float>(fy), static_cast<float>(std::max(3.0, atmo * scale)), (orbit_crt ? orbit_ink(ATMOSPHERE) : OrbitArt::atmosphere_color(s.body)));
    double p = a * (1 - e * e);
    std::vector<Pt> points;
    double limit = 3 * std::max(xmax - xmin, 2 * ymax);
    for (int i = 0; i < 241; ++i) {
        double nu = -PI + 2 * PI * i / 240;
        double denom = 1 + e * std::cos(nu);
        if (denom <= 1e-3) continue;
        double r = p / denom;
        if (0 < r && r < limit) points.push_back(to_screen(r, nu));
    }
    if (points.size() > 1) orbit_line(points, elliptic, 1, orbit_body ? Color{155,242,139} : ACCENT);
    const double shown = shown_body_radius(radius * scale, std::fabs(rp) * scale, u);
    if (orbit_body) orbit_body(fx, fy, shown);
    else orbit_art_->body(c_, s.body, fx, fy, shown, orbit_crt);
    orbit_labels_.reserve(Rect::f(fx - shown, fy - shown, 2 * shown, 2 * shown), LabelPlacer::SOFT);
    if(orbit_body) orbit_text(s.body, 2.8, VALUE, fx, fy, Anchor::Center);
    else orbit_text(s.body, 1.8, VALUE, rect.right()-2*u, rect.y+6*u, Anchor::MidRight);

    if (elliptic) pin_value(orbit_pin(to_screen(a * (1 + e), PI), "Ap", orbit_style.apsis, 0), fx, fmt::distance(s.apoapsis), "", VALUE);
    const Color pe_fill = s.periapsis < 0 ? BAD : s.periapsis < s.atmosphere_depth ? WARN : orbit_style.apsis;
    pin_value(orbit_pin(to_screen(rp, 0.0), "Pe", pe_fill, 0), fx, fmt::distance(s.periapsis), "", VALUE);

    double denom = 1 + e * std::cos(s.true_anomaly);
    double r_now = denom > 1e-3 ? p / denom : 0;
    if (r_now > 0) {
        Pt v = to_screen(r_now, s.true_anomaly);
        const double k = (orbit_detail ? 1.25 : 1.0) * 1.6 * u;
        orbit_labels_.reserve(Rect::f(v.x - k, v.y - k, 2 * k, 2 * k));
        vessel_icon(v, s.vessel_type);
        last_vessel_marker = v;
        place_orbit_tags();
    }
}

void Display::inertial_orbit(const Rect& rect, const Snapshot& s) {
    // Keep the body and the inertial view axes fixed; plot the measured position directly.
    const double u = c_.u;
    const OrbitState& state = *s.orbit_state;
    if (!state.position.finite() || !state.velocity.finite()) return;
    auto conic = state.conic();
    double radius = std::max(s.body_radius, 1.0);
    double atmo = radius + s.atmosphere_depth;
    double reach;
    if (!conic) reach = std::max(4 * atmo, std::sqrt(dot(state.position, state.position)));
    else if (conic->apoapsis()) reach = std::max(atmo, *conic->apoapsis());
    else reach = std::max(4 * atmo, 2.5 * conic->periapsis());
    const double base = reach;  // the current orbit alone
    // Optional content (planned orbit, target, encounters) widens the view at most 20 times; the system zoom has
    // no cap: it frames the moons (or planets) and their spheres of influence.
    const double cap = orbit_system ? 1e300 : 20 * base;
    // The post-burn orbit shares the frame and the view axes; widen the view to show it.
    std::optional<Conic> next;
    std::optional<ConicSpan> next_span;
    if (s.maneuver_orbit && s.maneuver_orbit->position.finite() && s.maneuver_orbit->velocity.finite()) {
        next = s.maneuver_orbit->conic(state);
        if (next) next_span = conic_span(*next, anomaly_of(*next, s.maneuver_orbit->position), s.maneuver_orbit->soi);
    }
    // A moon's sphere of influence ahead ends the patch there, as KSP's map view does; the patch inside it follows.
    const Encounter *current_encounter = nullptr, *planned_encounter = nullptr;
    for (const Encounter& e : s.encounters)
        if (e.center.finite() && e.position.finite() && e.velocity.finite() && e.conic() && e.span())
            (e.planned ? planned_encounter : current_encounter) = &e;
    if (!(next && next_span)) planned_encounter = nullptr;
    if (planned_encounter)
        next_span = span_until(*next, *next_span, anomaly_of(*next, s.maneuver_orbit->position), planned_encounter->entry());
    std::optional<ConicSpan> current_span;  // nothing: the whole conic
    if (current_encounter && conic)
        current_span = span_until(*conic, ConicSpan{-PI, PI, true}, anomaly_of(*conic, state.position), current_encounter->entry());
    else current_encounter = nullptr;
    std::optional<Conic> target;
    if (s.target_orbit && s.target_orbit->position.finite() && s.target_orbit->velocity.finite())
        target = s.target_orbit->conic(state);
    if (next && next_span) {
        double node = std::sqrt(dot(s.maneuver_orbit->position, s.maneuver_orbit->position));
        double far = next_span->closed && next->apoapsis() ? *next->apoapsis()
                                                            : std::max(2.5 * next->periapsis(), 3 * node);
        if (s.maneuver_orbit->soi > 0 && std::isfinite(s.maneuver_orbit->soi)) far = std::min(far, s.maneuver_orbit->soi);
        if (std::isfinite(far)) reach = std::max(reach, std::min(far, cap));
    }
    // Fit what is drawn (body and atmosphere, vessel, current conic, planned orbit, target, encounters) to the
    // drawable area, using its full width and height. The view axes stay fixed: only the scale and the offset follow.
    double margin = apsis_label_width() + 2.6 * u;  // Ap/Pe labels sit beside their markers
    // Room above for the pins (box and point stand about 3u over their apsis).
    Rect area = Rect::f(rect.x + margin, rect.y + 9.0 * u, rect.w - 2 * margin, rect.h - 11.8 * u);
    double x0 = -atmo, x1 = atmo, y0 = -atmo, y1 = atmo;
    auto include = [&](double x, double y, double rx, double ry) {
        if (!std::isfinite(x + y + rx + ry)) return;
        x0 = std::min(x0, x - rx), x1 = std::max(x1, x + rx), y0 = std::min(y0, y - ry), y1 = std::max(y1, y + ry);
    };
    auto include_point = [&](const Vec3& v, double r) {  // optional content only within the cap
        auto [x, y] = state.project(v);
        if (std::hypot(x, y) <= cap) include(x, y, r, r);
    };
    // Projected ellipse: centre - a e P + a cos E P + b sin E T, so each axis spans +-hypot(a P_i, b T_i).
    auto ellipse = [&](const Conic& c, double limit) {
        double e = c.eccentricity, a = c.p / (1 - e * e), b = a * std::sqrt(1 - e * e);
        // `limit` is often this very apoapsis computed as p / (1 - e): a * (1 + e) is the same value up to rounding,
        // which differed between the PC and the Pi (FMA) and switched the whole fit. A relative 1e-9 absorbs it.
        if (!(a * (1 + e) <= limit * (1 + 1e-9))) return false;
        auto [px, py] = state.project(c.peri_direction);
        auto [tx, ty] = state.project(c.transverse);
        include(-a * e * px, -a * e * py, std::hypot(a * px, b * tx), std::hypot(a * py, b * ty));
        return true;
    };
    if (!(conic && conic->apoapsis() && ellipse(*conic, 1e300))) include(0, 0, base, base);
    if (next && next_span) {
        double limit = std::min(reach, cap);
        if (!(next_span->closed && ellipse(*next, limit))) include(0, 0, limit, limit);
    }
    if (target && !(target->apoapsis() && ellipse(*target, cap))) include_point(s.target_orbit->position, 0);
    for (const Encounter* e : {current_encounter, planned_encounter})
        if (e) include_point(e->center, std::min(e->soi, cap));
    if (s.approach) include_point(s.approach->vessel, 0), include_point(s.approach->target, 0);
    if (orbit_system)
        for (const SystemBody& b : s.satellites) {
            if (!b.position.finite() || !b.velocity.finite()) continue;
            if (auto bc = b.conic(state); !(bc && bc->apoapsis() && ellipse(*bc, cap))) include_point(b.position, 0);
            include_point(b.position, b.soi > 0 && std::isfinite(b.soi) ? b.soi : b.radius);
        }
    auto [vx, vy] = state.vessel_point();
    include(vx, vy, 0, 0);
    // Optional data that appears and disappears (a node, a target, an encounter) must not make the scale jump:
    // grow at once, shrink only after the content has filled less than 60 % of the view for 2 s.
    {
        ViewFit& f = view_fit_;
        const bool same = f.valid && f.body == s.body && f.mu == state.mu && f.axis_x == state.axes.x &&
                          f.axis_y == state.axes.y && f.w == area.w && f.h == area.h && f.system == orbit_system;
        const double t = s.received;
        auto fit_scale = [&](double a0, double a1, double b0, double b1) {
            return std::min(area.w / (a1 - a0), area.h / (b1 - b0));
        };
        const bool inside = same && x0 >= f.x0 && x1 <= f.x1 && y0 >= f.y0 && y1 <= f.y1;
        if (!same) {
            f = ViewFit{true, s.body, state.mu, state.axes.x, state.axes.y, area.w, area.h, x0, x1, y0, y1, t, false, orbit_system};
        } else if (!inside) {  // content left the view: grow at once to hold both
            f.x0 = std::min(f.x0, x0), f.x1 = std::max(f.x1, x1), f.y0 = std::min(f.y0, y0), f.y1 = std::max(f.y1, y1);
            f.shrinking = false;
        } else if (fit_scale(f.x0, f.x1, f.y0, f.y1) < .6 * fit_scale(x0, x1, y0, y1)) {
            if (!f.shrinking) f.shrinking = true, f.since = t;
            else if (!(t - f.since < 2.0)) f.x0 = x0, f.x1 = x1, f.y0 = y0, f.y1 = y1, f.shrinking = false;
        } else {
            f.shrinking = false;
        }
        x0 = f.x0, x1 = f.x1, y0 = f.y0, y1 = f.y1;
    }
    reach = std::max({std::fabs(x0), std::fabs(x1), std::fabs(y0), std::fabs(y1)});
    double scale = std::min(area.w / (x1 - x0), area.h / (y1 - y0));
    // Quantise the scale (0.5 % steps) so the cached dashes survive small changes of reach.
    if (scale > 0 && std::isfinite(scale)) scale = std::exp(std::round(std::log(scale) * 200) / 200);
    last_orbit_scale = scale;
    orbit_labels_.clear();
    orbit_tags_.clear();
    orbit_tiny_ = orbit_system && base * scale < 9 * u;  // only the system zoom shrinks an orbit that far on purpose
    // Hidden: behind the body in the side view, or under its surface (never reached: the impact comes first).
    auto hidden = [&](const Vec3& v) { return behind_body(state, v, radius) || dot(v, v) < radius * radius; };
    double cx = area.x + area.w / 2.0 - (x0 + x1) / 2 * scale, cy = area.y + area.h / 2.0 + (y0 + y1) / 2 * scale;
    auto point = [&](const Vec3& v) {
        auto [x, y] = state.project(v);
        return Pt{static_cast<float>(cx + x * scale), static_cast<float>(cy - y * scale)};
    };
    {
        const Pt v = point(state.position);
        const double k = (orbit_detail ? 1.25 : 1.0) * 1.6 * u;
        orbit_labels_.reserve(Rect::f(v.x - k, v.y - k, 2 * k, 2 * k));  // the vessel icon, drawn last
    }
    if (s.atmosphere_depth > 0) {
        const double ar = std::max(3.0, atmo * scale);
        c_.circle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(ar), (orbit_crt ? orbit_ink(ATMOSPHERE) : OrbitArt::atmosphere_color(s.body)));
        // The atmosphere's top as a dotted ring, as an entry line to aim at.
        if (ar > 4 * u) {
            std::vector<Point2> ring;
            for (int i = 0; i <= 180; ++i) ring.push_back({cx + ar * std::cos(i * PI / 90), cy + ar * std::sin(i * PI / 90)});
            for (const auto& d : dash_polyline(ring, .45 * u, .55 * u))
                orbit_line({{static_cast<float>(d.front().first), static_cast<float>(d.front().second)},
                            {static_cast<float>(d.back().first), static_cast<float>(d.back().second)}},
                           false, static_cast<float>(std::max(1.0, .1 * u)), mix(OrbitArt::atmosphere_color(s.body), VALUE, .45));
        }
    }
    // Side view: the equator, edge-on through the body.
    if (orbit_side) {
        std::vector<Point2> eq{{double(rect.x), cy}, {double(rect.right()), cy}};  // clang: no int -> double narrowing
        for (const auto& d : dash_polyline(eq, .8 * u, .6 * u))
            orbit_line({{static_cast<float>(d.front().first), static_cast<float>(d.front().second)},
                        {static_cast<float>(d.back().first), static_cast<float>(d.back().second)}},
                       false, static_cast<float>(std::max(1.0, .1 * u)), MUTED);
    }
    const float orbit_width = static_cast<float>(std::max(1.5, .14 * u));  // as the dashed orbit
    // Like KSP's map view, an orbit line is brightest and widest just behind its body or vessel (the path it has
    // just travelled) and fades and thins towards where it is going (user, 2026-11-16). `here` is the object's true
    // anomaly; without one the line is drawn uniform. Drawn in 24 steps of opaque colour (no alpha blending).
    auto solid = [&](const Conic& c, double from, double to, Color color, float width, const Vec3& origin,
                     std::optional<double> here) {
        auto shade = [&](double anomaly) {
            if (!here) return 1.0;
            double behind = std::fmod(*here - anomaly, 2 * PI);
            if (behind < 0) behind += 2 * PI;
            return 1.0 - behind / (2 * PI);  // 1 just behind the object, 0 just ahead of it
        };
        std::vector<Pt> segment;
        int step = -1;
        auto flush = [&] {
            if (segment.size() > 1) {
                const double k = step < 0 ? 1.0 : (step + .5) / 24;
                orbit_line(segment, false, static_cast<float>(width * (.55 + .65 * k)), mix(BG, color, .3 + .7 * k));
            }
        };
        for (int index = 0; index <= 240; ++index) {
            const double anomaly = from + (to - from) * index / 240;
            auto vector = c.position(anomaly);
            if (vector && dot(*vector + origin, *vector + origin) <= (12 * reach) * (12 * reach)) {
                const int now = here ? std::min(23, static_cast<int>(shade(anomaly) * 24)) : -1;
                Pt p = point(*vector + origin);
                if (now != step && !segment.empty()) {
                    flush();
                    Pt last = segment.back();
                    segment.clear();
                    segment.push_back(last);  // keep the line continuous across shade steps
                }
                step = now;
                segment.push_back(p);
            } else {
                flush();
                segment.clear();
            }
        }
        flush();
    };
    // Moons (or planets): their orbits faint under everything else; a body that is the target is drawn as one.
    auto is_target_body = [&](const SystemBody& b) {
        return s.target_orbit && s.target_orbit->body && s.target_orbit->name == b.name;
    };
    for (const SystemBody& b : s.satellites)
        if (!is_target_body(b) && b.position.finite() && b.velocity.finite())
            if (auto bc = b.conic(state)) {
                std::optional<double> at = anomaly_of(*bc, b.position);
                solid(*bc, -PI, PI, mix(BG, orbit_style.satellite, .7), orbit_width * .6f, Vec3{}, at);
            }
    if (target) {
        std::optional<double> at;
        if (s.target_orbit) at = anomaly_of(*target, s.target_orbit->position);
        solid(*target, -PI, PI, orbit_style.target, orbit_width * .85f, Vec3{}, at);
    }
    const double now_anomaly = conic ? anomaly_of(*conic, state.position) : 0;
    if (conic) {
        double from = current_span ? current_span->from : -PI, to = current_span ? current_span->to : PI;
        solid(*conic, from, to, orbit_body ? Color{155, 242, 139} : ACCENT, orbit_width, Vec3{}, now_anomaly);
    }
    // The burn: where the engine runs, centred on the node, as a thick arc on the current orbit.
    if (conic && !orbit_tiny_ && next && s.nav && s.nav->burn_seconds && *s.nav->burn_seconds > 0 && std::isfinite(*s.nav->burn_seconds)) {
        const double at = anomaly_of(*conic, s.maneuver_orbit->position), half = *s.nav->burn_seconds / 2;
        auto a0 = anomaly_after(*conic, state.mu, at, -half), a1 = anomaly_after(*conic, state.mu, at, half);
        if (a0 && a1) {
            double from = *a0, to = *a1;
            if (to < from) to += 2 * PI;
            if (to - from < 2 * PI) solid(*conic, from, to, orbit_style.planned, orbit_width * 2.4f, Vec3{}, std::nullopt);
        }
    }
    // Time marks ahead on the current orbit: one period (open: until it leaves the view), about eight of them. Their
    // labels wait for the pins and tags (visual QA 2026-12-06 CL-03, K1-07, K2-12, SP-10, AP-11: "+20m" under the Ap
    // pin, struck through by the orbit): each stands clear of its tick outwards and is drawn only where it is free.
    struct TickLabel {
        std::string text;
        Pt at;
        double ox, oy;
    };
    std::vector<TickLabel> tick_labels;
    if (conic && !orbit_tiny_ && mean_motion(*conic, state.mu)) {
        const double n = *mean_motion(*conic, state.mu);
        std::optional<double> horizon;
        if (conic->apoapsis()) horizon = 2 * PI / n;
        else if (double k = (conic->p / (1.2 * reach) - 1) / conic->eccentricity; k > -1 && k < 1)
            horizon = seconds_between(*conic, state.mu, now_anomaly, std::acos(k));
        if (current_span && !current_span->closed)
            if (auto end = seconds_between(*conic, state.mu, now_anomaly, current_span->to); end && (!horizon || *end < *horizon))
                horizon = end;
        if (horizon && *horizon > 0) {
            tick_labels.clear();
            const double step = tick_step(*horizon / 8);
            const Color tick = mix(BG, VALUE, .55);
            for (int k = 1; k <= 24 && k * step < *horizon - .3 * step; ++k) {
                auto an = anomaly_after(*conic, state.mu, now_anomaly, k * step);
                if (!an) break;
                auto here = conic->position(*an), before = conic->position(*an - .01), after = conic->position(*an + .01);
                if (!here || !before || !after || hidden(*here)) continue;
                const Pt p = point(*here), a = point(*before), b = point(*after);
                double dx = b.x - a.x, dy = b.y - a.y, length = std::hypot(dx, dy);
                if (!(length > 0)) continue;
                dx /= length, dy /= length;
                const double half = (orbit_detail ? .85 : .6) * u;
                orbit_line({{static_cast<float>(p.x - dy * half), static_cast<float>(p.y + dx * half)},
                            {static_cast<float>(p.x + dy * half), static_cast<float>(p.y - dx * half)}},
                           false, static_cast<float>(std::max(1.0, .14 * u)), tick);
                if (orbit_detail) {
                    // Across the trajectory, on the side away from the body (radially, the side view's flat
                    // orbit put the label along its own line).
                    double ox = -dy, oy = dx;
                    if (ox * (p.x - cx) + oy * (p.y - cy) < 0) ox = -ox, oy = -oy;
                    tick_labels.push_back({tick_text(k * step), p, ox, oy});
                }
            }
        }
    }
    last_node_marker.reset();
    if (next && next_span) maneuver_orbit(s, *next, *next_span, scale, reach, cx, cy, rect, false);
    for (const Encounter* e : {current_encounter, planned_encounter})
        if (e) encounter_patch(*e, point, scale, reach, rect, false);
    const double periapsis = conic ? conic->periapsis() : std::sqrt(dot(state.position, state.position));
    const double shown = shown_body_radius(radius * scale, periapsis * scale, u);
    if (orbit_body) orbit_body(cx, cy, shown);
    else orbit_art_->body(c_, s.body, cx, cy, shown, orbit_crt);
    // Pin labels keep off the planet's disc as well (its bounding square): a plate over it hides the body.
    orbit_labels_.reserve(Rect::f(cx - shown, cy - shown, 2 * shown, 2 * shown), LabelPlacer::SOFT);
    if(orbit_body) orbit_text(s.body, 2.8, VALUE, cx, cy, Anchor::Center);
    else orbit_text(s.body, 1.8, VALUE, rect.right()-2*u, rect.y+6*u, Anchor::MidRight);
    // Moons (or planets) where they are now, with a faint sphere of influence and their name.
    for (const SystemBody& b : s.satellites) {
        if (is_target_body(b) || !b.position.finite()) continue;
        const Pt p = point(b.position);
        const double r = std::max(b.radius * scale, .55 * u);
        if (!rect.inflate(-3 * u, -3 * u).contains(Rect::f(p.x - r, p.y - r, 2 * r, 2 * r))) {  // out of the view
            if (b.soi > 0 && std::isfinite(b.soi) && b.soi * scale > r + 2 * u && b.soi * scale < 4 * std::max(rect.w, rect.h))
                c_.ring(p.x, p.y, static_cast<float>(b.soi * scale), static_cast<float>(std::max(1.0, .08 * u)),
                        orbit_ink(mix(BG, orbit_style.satellite, .35)));
            continue;
        }
        if (b.soi > 0 && std::isfinite(b.soi) && b.soi * scale > r + 2 * u && b.soi * scale < 4 * std::max(rect.w, rect.h))
            c_.ring(p.x, p.y, static_cast<float>(b.soi * scale), static_cast<float>(std::max(1.0, .08 * u)),
                    orbit_ink(mix(BG, orbit_style.satellite, .35)));
        auto& art = satellite_art_[b.name];
        if (!art) art = std::make_unique<OrbitArt>();
        if (orbit_crt) c_.circle(p.x, p.y, static_cast<float>(r), orbit_ink(BODY));
        else art->body(c_, b.name, p.x, p.y, r, false);
        orbit_text(b.name, orbit_detail ? 2.2f : 1.5f, MUTED, p.x, p.y + r + .5 * u, Anchor::MidTop);
    }
    // Atmosphere entry and impact on a descending conic (no drag, no terrain), as NEXT EVENTS lists them.
    if (conic && !orbit_tiny_ && s.altitude > 0) {
        auto mark = [&](double r, const char* legend, Color fill) {
            auto an = inbound_anomaly(*conic, r);
            if (!an || (current_span && !span_contains(*current_span, *an))) return;
            if (std::sqrt(dot(state.position, state.position)) <= r) return;  // already inside
            if (auto v = conic->position(*an); v && !hidden(*v)) orbit_pin(point(*v), legend, fill, 0);
        };
        if (s.atmosphere_depth > 0 && s.periapsis < s.atmosphere_depth) mark(atmo, "ATM", WARN);
        if (s.periapsis < 0) mark(radius, "IMPACT", BAD);
    }
    // KSP's apsis pins with height and time. At zero eccentricity the apsides have no unique direction: none.
    // SIM-01: a circular orbit (ECCENTRICITY 0.0000 in the data) has no apsis pins: 5e-5 is that column's precision.
    if (conic && !orbit_tiny_ && conic->eccentricity >= 5e-5) {
        if (auto position = conic->position(PI); position && !hidden(*position) && (!current_span || span_contains(*current_span, PI))) {
            const Rect box = orbit_pin(point(*position), "Ap", orbit_style.apsis, 0);
            pin_value(box, cx, fmt::distance(s.apoapsis),
                      std::isfinite(s.time_to_apoapsis) && s.time_to_apoapsis >= 0 ? "T-" + fmt::mmss(s.time_to_apoapsis) : "",
                      VALUE);
        }
        if ((!current_span || span_contains(*current_span, 0)) && !hidden(*conic->position(0))) {
            const Color fill = s.periapsis < 0 ? BAD : s.periapsis < s.atmosphere_depth ? WARN : orbit_style.apsis;
            const Rect box = orbit_pin(point(*conic->position(0)), "Pe", fill, 0);
            pin_value(box, cx, fmt::distance(s.periapsis),
                      std::isfinite(s.time_to_periapsis) && s.time_to_periapsis >= 0 ? "T-" + fmt::mmss(s.time_to_periapsis) : "",
                      s.periapsis < 0 ? BAD : s.periapsis < s.atmosphere_depth ? WARN : VALUE);
        }
    }
    // The target's own apsides (a vessel, as KSP shows them) and the relative AN / DN on the current orbit.
    last_an_marker.reset(), last_dn_marker.reset();
    // (only in the ORBIT scene: the small panel has no room for a second pair of apsides)
    if (target && orbit_detail && !orbit_tiny_ && s.target_orbit && !s.target_orbit->body && target->eccentricity > 1e-5) {
        if (auto ap = target->position(PI); ap && !hidden(*ap)) orbit_pin(point(*ap), "Ap", orbit_style.target_apsis, 0);
        if (auto pe = target->position(0); pe && !hidden(*pe)) orbit_pin(point(*pe), "Pe", orbit_style.target_apsis, 0);
    }
    if (target && conic && !orbit_tiny_ && s.target_orbit && s.game != "ksp2") {
        if (auto nodes = relative_nodes(*conic, state.position, state.velocity, s.target_orbit->position, s.target_orbit->velocity)) {
            for (int i = 0; i < 2; ++i) {
                const double an = i == 0 ? nodes->an : nodes->dn;
                if (current_span && !span_contains(*current_span, an)) continue;
                auto v = conic->position(an);
                if (!v || hidden(*v)) continue;
                const Pt p = point(*v);
                const Rect box = orbit_pin(p, i == 0 ? "AN" : "DN", orbit_style.nodes, i == 0 ? 1 : 2);
                std::string when;
                if (orbit_detail)
                    if (auto t = seconds_between(*conic, state.mu, now_anomaly, an)) when = "T-" + fmt::mmss(*t);
                pin_value(box, cx, degrees(nodes->inclination), when, VALUE);
                (i == 0 ? last_an_marker : last_dn_marker) = p;
            }
        }
    }
    if (next && next_span) maneuver_orbit(s, *next, *next_span, scale, reach, cx, cy, rect, true);
    last_encounter_marker.reset();
    for (const Encounter* e : {current_encounter, planned_encounter})
        if (e) encounter_patch(*e, point, scale, reach, rect, true);
    target_marks(s, point, scale, cx);
    // The white ring followed during docking: never from true anomaly, attitude, target velocity, or the changing
    // periapsis direction. Drawn before the labels (its area is reserved): no icon over a label.
    Pt position = point(state.position);
    vessel_icon(position, s.vessel_type);
    last_vessel_marker = position;
    // The Sun's mark on the plot's edge is drawn below with the overlays: reserve it now, as every icon.
    if (s.sun_direction) {
        auto [dx, dy] = state.project(*s.sun_direction);
        const double length = std::hypot(dx, dy);
        if (length > .15) {
            dx /= length, dy /= length;
            const Rect edge = Rect::f(rect.x + 1.2 * u, rect.y + 5 * u, rect.w - 2.4 * u, rect.h - 6.2 * u);
            const double margin = 2.2 * u, hx = edge.w / 2.0 - margin, hy = edge.h / 2.0 - margin;
            const double k = std::min(std::fabs(dx) > 1e-9 ? hx / std::fabs(dx) : 1e300, std::fabs(dy) > 1e-9 ? hy / std::fabs(dy) : 1e300);
            const double sx = edge.x + edge.w / 2.0 + dx * k, sy = edge.y + edge.h / 2.0 - dy * k;
            orbit_labels_.reserve(Rect::f(sx - 1.3 * u, sy - 1.3 * u, 2.6 * u, 2.6 * u));
        }
    }
    place_orbit_tags();
    for (const TickLabel& t : tick_labels) {
        Rect size;
        {
            const Canvas::Measure measure(c_);
            size = orbit_text(t.text, 1.45f, MUTED, 0, 0, Anchor::TopLeft);
        }
        const double reach = std::fabs(t.ox) * size.w / 2.0 + std::fabs(t.oy) * size.h / 2.0 + .7 * u;
        const double x = t.at.x + t.ox * reach, y = t.at.y + t.oy * reach;
        const Rect box = Rect::f(x - size.w / 2.0, y - size.h / 2.0, size.w, size.h);
        // Over the planet's disc (a SOFT reservation) is allowed, as before; over a pin, tag, icon or label not.
        const Rect& bounds = orbit_labels_.bounds();
        if (bounds.w > 0 && !bounds.contains(box)) continue;
        if (orbit_labels_.overlap(box) >= long(box.w) * box.h * 2) continue;
        orbit_labels_.reserve(box);
        orbit_text(t.text, 1.45f, MUTED, x, y, Anchor::Center);
    }

    // Overlays in the plot's corners: rendezvous block (top left), scale bar (bottom left), view mode (bottom right),
    // the Sun's direction on the plot's edge.
    const Rect plot = Rect::f(rect.x + 1.2 * u, rect.y + 5 * u, rect.w - 2.4 * u, rect.h - 6.2 * u);
    const float small = orbit_detail ? 2.2f : 1.5f;
    const float value_small = orbit_detail ? small : VALUE_FLOOR;  // R-006: SEP / scale bar carry values
    if (target && conic && s.target_orbit && !orbit_detail) {  // the ORBIT scene lists it in its data column
        const Vec3 gap = s.target_orbit->position - state.position;
        std::string line = "SEP " + fmt::distance(std::sqrt(dot(gap, gap)));
        if (auto nodes = relative_nodes(*conic, state.position, state.velocity, s.target_orbit->position, s.target_orbit->velocity))
            line += "   REL INC " + degrees(nodes->inclination);  // an angle: right in either handedness
        if (auto phase = phase_angle(state.position, state.velocity, s.target_orbit->position)) line += "   PHASE " + degrees(*phase);
        const double lw = c_.text_width(c_.font(value_small), line), lh = value_small * 1.1 * u;
        const Rect where = Rect::f(plot.x + plot.w / 2.0 - lw / 2, plot.bottom() - 1.0 * u - lh / 2, lw, lh);
        if (label_free(where)) orbit_text(line, value_small, VALUE, plot.x + plot.w / 2.0, plot.bottom() - 1.0 * u, Anchor::Center);
    }
    {
        const double length = nice_length(plot.w * .22 / scale);
        if (length > 0) {
            const float px = static_cast<float>(length * scale);
            const float x = static_cast<float>(plot.x + .8 * u), y = static_cast<float>(plot.bottom() - 1.0 * u);
            const float w = static_cast<float>(std::max(1.0, .14 * u)), tick = static_cast<float>(.5 * u);
            c_.line({x, y}, {x + px, y}, w, orbit_ink(MUTED));
            c_.line({x, y - tick}, {x, y + tick}, w, orbit_ink(MUTED));
            c_.line({x + px, y - tick}, {x + px, y + tick}, w, orbit_ink(MUTED));
            std::string text = fmt::distance(length);  // "500.0 km" -> "500 km"
            for (const char* zero : {".00 ", ".0 "})
                if (auto at = text.find(zero); at != std::string::npos) text.erase(at, std::string(zero).size() - 1);
            orbit_text(text, value_small, LABEL, x + px / 2, y - (orbit_detail ? .9 : 1.3) * u, Anchor::Center);
        }
        std::string mode = std::string(orbit_side ? "SIDE VIEW" : "") + (orbit_side && orbit_system ? "  " : "") +
                           (orbit_system ? "SYSTEM" : "");
        if (!mode.empty()) orbit_text(mode, small, MUTED, plot.right() - .8 * u, plot.bottom() - 1.0 * u, Anchor::MidRight);
    }
    last_sun_marker.reset();
    if (s.sun_direction) {
        auto [dx, dy] = state.project(*s.sun_direction);
        const double length = std::hypot(dx, dy);
        if (length > .15) {  // the Sun nearly along the view axis has no useful direction on the plot
            dx /= length, dy /= length;
            const double margin = 2.2 * u, hx = plot.w / 2.0 - margin, hy = plot.h / 2.0 - margin;
            const double k = std::min(std::fabs(dx) > 1e-9 ? hx / std::fabs(dx) : 1e300, std::fabs(dy) > 1e-9 ? hy / std::fabs(dy) : 1e300);
            const Pt p{static_cast<float>(plot.x + plot.w / 2.0 + dx * k), static_cast<float>(plot.y + plot.h / 2.0 - dy * k)};
            const Color sun = orbit_ink(Color{255, 206, 84});
            const float r = static_cast<float>(.55 * u);
            c_.circle(p.x, p.y, r, sun);
            for (int i = 0; i < 8; ++i) {
                const double a = i * PI / 4;
                c_.line({static_cast<float>(p.x + std::cos(a) * .85 * u), static_cast<float>(p.y + std::sin(a) * .85 * u)},
                        {static_cast<float>(p.x + std::cos(a) * 1.3 * u), static_cast<float>(p.y + std::sin(a) * 1.3 * u)},
                        static_cast<float>(std::max(1.0, .14 * u)), sun);
            }
            // The name's real box, through the skin's lettering hook (its size, case and spacing), at the first
            // free spot round the mark: inwards, below, above, then beside it. Every pin, label plate and icon is
            // already reserved; with no free spot the mark goes unnamed rather than lettered over a countdown.
            Rect box;
            {
                const Canvas::Measure measure(c_);
                box = orbit_text("KERBOL", small, Color{255, 206, 84}, 0, 0, Anchor::Center);
            }
            const double tw = box.w, th = std::max(double(box.h), small * 1.1 * u);
            const Pt spots[] = {{static_cast<float>(p.x - dx * (1.8 * u + tw / 2)), static_cast<float>(p.y + dy * 2.8 * u)},
                                {p.x, static_cast<float>(p.y + 2.4 * u)}, {p.x, static_cast<float>(p.y - 2.4 * u)},
                                {static_cast<float>(p.x - 1.8 * u - tw / 2), p.y}, {static_cast<float>(p.x + 1.8 * u + tw / 2), p.y}};
            for (const Pt& q : spots) {
                const Rect spot = Rect::f(q.x - tw / 2, q.y - th / 2, tw, th);
                if (!label_free(spot)) continue;
                orbit_text("KERBOL", small, Color{255, 206, 84}, q.x, q.y, Anchor::Center);
                orbit_labels_.reserve(spot);
                break;
            }
            last_sun_marker = p;
        }
    }
}

void Display::encounter_patch(const Encounter& e, const std::function<Pt(const Vec3&)>& point, double scale,
                              double reach, const Rect& rect, bool markers) {
    // KSP's patched conics: the trajectory inside the moon's sphere of influence, drawn around the moon at the
    // entry time, with the SOI entry / exit icons and the encounter periapsis.
    const double u = c_.u;
    const Color ink = orbit_style.encounter;
    auto conic = e.conic();
    auto span = e.span();
    if (!conic || !span) return;
    if (!markers) {
        std::vector<Point2> track;
        const double limit = 12 * reach;
        for (int i = 0; i <= 160; ++i) {
            double anomaly = span->from + (span->to - span->from) * i / 160;
            auto v = conic->position(anomaly);
            if (!v) continue;
            Vec3 w = e.center + *v;
            if (dot(w, w) > limit * limit) continue;
            Pt p = point(w);
            track.push_back({p.x, p.y});
        }
        const float width = static_cast<float>(std::max(1.5, .14 * u));
        if (e.planned) {  // planned patches are dashed, as the post-burn orbit
            const double dash = std::max(3.0, .012 * rect.h);
            for (const auto& d : dash_polyline(track, dash, dash)) {
                std::vector<Pt> line;
                for (const Point2& p : d) line.push_back({static_cast<float>(p.first), static_cast<float>(p.second)});
                orbit_line(line, false, width, ink);
            }
        } else if (track.size() > 1) {
            std::vector<Pt> line;
            for (const Point2& p : track) line.push_back({static_cast<float>(p.first), static_cast<float>(p.second)});
            orbit_line(line, false, width, ink);
        }
        // The moon where the vessel meets it: an outline, so the live target disc stays the solid one.
        Pt c = point(e.center);
        const float r = static_cast<float>(std::max(e.radius * scale, .7 * u));
        c_.ring(c.x, c.y, r, static_cast<float>(std::max(1.0, .16 * u)), orbit_ink(ink));
        return;
    }
    Pt c = point(e.center);
    // A small ring with a notch pointing into (entry) or out of (exit) the sphere of influence.
    auto soi_icon = [&](const Vec3& where, bool entering) {
        Pt p = point(where);
        const float r = static_cast<float>(.95 * u);
        c_.circle(p.x, p.y, r, orbit_ink(BG));
        c_.ring(p.x, p.y, r, static_cast<float>(.24 * u), orbit_ink(ink));
        double dx = c.x - p.x, dy = c.y - p.y, length = std::hypot(dx, dy);
        if (!(length > 1e-3)) dx = 0, dy = 1, length = 1;
        dx /= length, dy /= length;
        if (!entering) dx = -dx, dy = -dy;
        const double tip = .55 * u, back = .35 * u, half = .38 * u;
        orbit_labels_.reserve(Rect::f(p.x - r, p.y - r, 2 * r, 2 * r));
        c_.polygon({{static_cast<float>(p.x + dx * tip), static_cast<float>(p.y + dy * tip)},
                    {static_cast<float>(p.x - dx * back - dy * half), static_cast<float>(p.y - dy * back + dx * half)},
                    {static_cast<float>(p.x - dx * back + dy * half), static_cast<float>(p.y - dy * back - dx * half)}},
                   orbit_ink(ink));
        return p;
    };
    last_encounter_marker = soi_icon(e.entry(), true);
    if (auto out = e.exit()) soi_icon(e.center + *out, false);
    if (span_contains(*span, 0)) {
        auto altitude = e.periapsis_altitude();
        Pt pe = point(e.center + *conic->position(0));
        const Color color = altitude && *altitude < 0 ? WARN : ink;
        c_.circle(pe.x, pe.y, static_cast<float>(.6 * u), orbit_ink(color));
        std::string label = "Pe " + (altitude ? fmt::distance(*altitude) : std::string("--"));
        orbit_tags_.push_back(OrbitTag{Rect::f(pe.x - .6 * u, pe.y - .6 * u, 1.2 * u, 1.2 * u), label, "", color, 2.2f});
    }
}

void Display::target_marks(const Snapshot& s, const std::function<Pt(const Vec3&)>& point, double scale, double cx) {
    const double u = c_.u;
    last_target_marker.reset();
    last_approach_marker.reset();
    const Color ink = orbit_style.target;
    // KSP shows the encounter instead of the closest approach once the path enters the target's sphere.
    bool encounter = false;
    for (const Encounter& e : s.encounters)
        if (s.target_orbit && e.body == s.target_orbit->name) encounter = true;
    if (s.approach && !encounter && s.approach->vessel.finite() && s.approach->target.finite()) {
        const ClosestApproach& a = *s.approach;
        Pt v = point(a.vessel), t = point(a.target);
        // KSP's closest approach: an hourglass on each orbit (the vessel's orange, the target's magenta) and a dotted
        // line between them, each half in its marker's colour.
        auto hourglass = [&](Pt p, Color color) {
            if (const GameIcons* gi = game_icons(); gi && !orbit_crt &&
                gi->draw(c_, color == orbit_style.approach_target ? "map.approach_target" : "map.approach", p.x, p.y, float(2.4 * u), color))
                return;
            const float h = static_cast<float>(1.1 * u), w = static_cast<float>(.7 * u), o = static_cast<float>(.2 * u);
            c_.polygon({{p.x - w - o, p.y - h - o}, {p.x + w + o, p.y - h - o}, {p.x, p.y}}, orbit_ink(BG));
            c_.polygon({{p.x, p.y}, {p.x + w + o, p.y + h + o}, {p.x - w - o, p.y + h + o}}, orbit_ink(BG));
            c_.polygon({{p.x - w, p.y - h}, {p.x + w, p.y - h}, {p.x, p.y}}, orbit_ink(color));
            c_.polygon({{p.x, p.y}, {p.x + w, p.y + h}, {p.x - w, p.y + h}}, orbit_ink(color));
        };
        const Color vessel_ink = a.planned ? MANEUVER : orbit_style.approach_vessel;
        if (std::hypot(v.x - t.x, v.y - t.y) > 1.5 * u) {
            const Point2 mid{(v.x + t.x) / 2.0, (v.y + t.y) / 2.0};
            for (int half = 0; half < 2; ++half) {
                std::vector<Point2> link{half ? mid : Point2{v.x, v.y}, half ? Point2{t.x, t.y} : mid};
                for (const auto& d : dash_polyline(link, .3 * u, .45 * u))
                    orbit_line({{static_cast<float>(d.front().first), static_cast<float>(d.front().second)},
                                {static_cast<float>(d.back().first), static_cast<float>(d.back().second)}},
                               false, static_cast<float>(std::max(1.5, .16 * u)), half ? orbit_style.approach_target : vessel_ink);
            }
        }
        hourglass(t, orbit_style.approach_target);
        hourglass(v, vessel_ink);
        const std::string label = fmt::distance(a.distance());
        const std::string when = std::isfinite(s.ut) && a.ut > s.ut ? "T-" + fmt::mmss(a.ut - s.ut) : "";
        const Rect box = Rect::f(v.x - 1.0 * u, v.y - 1.3 * u, 2.0 * u, 2.6 * u);
        pin_value(box, cx, label, when, VALUE);
        last_approach_marker = v;
    }
    if (!s.target_orbit || !s.target_orbit->position.finite()) return;
    const TargetOrbit& target = *s.target_orbit;
    Pt p = point(target.position);
    double ring = 1.1 * u;
    if (target.body) {
        const double r = std::max(target.radius * scale, 1.0 * u);
        if (orbit_crt) c_.circle(p.x, p.y, static_cast<float>(r), orbit_ink(BODY));
        else target_art_->body(c_, target.name, p.x, p.y, r, false);
        ring = r + .55 * u;
    } else {
        c_.circle(p.x, p.y, static_cast<float>(.28 * u), orbit_ink(ink));
    }
    // The NavBall's target mark: a ring with four ticks.
    const float width = static_cast<float>(std::max(1.5, .2 * u));
    c_.ring(p.x, p.y, static_cast<float>(ring), width, orbit_ink(ink));
    for (int i = 0; i < 4; ++i) {
        const double a = i * PI / 2, dx = std::cos(a), dy = std::sin(a);
        c_.line({static_cast<float>(p.x + dx * (ring - .1 * u)), static_cast<float>(p.y + dy * (ring - .1 * u))},
                {static_cast<float>(p.x + dx * (ring + .6 * u)), static_cast<float>(p.y + dy * (ring + .6 * u))}, width,
                orbit_ink(ink));
    }
    pin_value(Rect::f(p.x - ring - .6 * u, p.y - ring - .6 * u, 2 * ring + 1.2 * u, 2 * ring + 1.2 * u), cx, target.name, "", ink);
    last_target_marker = p;
}

void Display::maneuver_orbit(const Snapshot& s, const Conic& next, const ConicSpan& span, double scale, double reach,
                             double cx, double cy, const Rect& rect, bool markers) {
    // KSP's map view: the planned orbit is an orange dashed line with its own Ap/Pe, the current one stays solid.
    const double u = c_.u;
    const ManeuverOrbit& m = *s.maneuver_orbit;
    const OrbitState& state = *s.orbit_state;
    auto screen = [&](const Point2& p) {
        return Pt{static_cast<float>(cx + p.first * scale), static_cast<float>(cy - p.second * scale)};
    };
    auto point = [&](const Vec3& v) { return screen(state.project(v)); };
    if (!markers) {
        // Constant on-screen pattern: dash and gap in pixels, converted to metres at the (quantised) scale.
        const double dash_px = std::max(3.0, .012 * rect.h);
        ManeuverCache& k = maneuver_cache_;
        if (!k.valid || k.position != m.position || k.velocity != m.velocity || k.mu != state.mu ||
            k.axis_x != state.axes.x || k.axis_y != state.axes.y || k.soi != m.soi || k.scale != scale ||
            k.dash != dash_px || k.w != rect.w || k.h != rect.h || k.from != span.from || k.to != span.to ||
            k.closed != span.closed) {
            k = ManeuverCache{true, m.position, m.velocity, state.axes.x, state.axes.y, state.mu, m.soi, scale,
                              dash_px, rect.w, rect.h, {}, span.from, span.to, span.closed};
            ++maneuver_builds;
            const double limit = 12 * reach;  // farther points are far outside the panel: split there
            std::vector<Point2> piece;
            auto flush = [&] {
                for (auto& d : dash_polyline(piece, dash_px / scale, dash_px / scale)) k.dashes.push_back(std::move(d));
                piece.clear();
            };
            for (const Point2& p : conic_track(next, span, state.axes, 480)) {
                if (std::hypot(p.first, p.second) <= limit) piece.push_back(p);
                else flush();
            }
            flush();
        }
        const float width = static_cast<float>(std::max(1.5, .14 * u));
        std::vector<Pt> line;
        for (const auto& d : k.dashes) {
            line.clear();
            for (const Point2& p : d) line.push_back(screen(p));
            orbit_line(line, false, width, orbit_style.planned);
        }
        return;
    }
    // Own Ap/Pe and the node. Labels sit beside the marker, away from the body (the side margins are reserved
    // for apsis labels), so they never cover the body or the vessel.
    const double radius = std::max(s.body_radius, 1.0);
    const double at_node = anomaly_of(next, m.position);
    const std::optional<double> node_in = s.nav && s.nav->node_time && std::isfinite(*s.nav->node_time)
                                              ? s.nav->node_time : std::nullopt;
    const double size = (next.apoapsis() && span.closed ? *next.apoapsis() : 2.5 * next.periapsis()) * scale;
    if (orbit_system && size < 9 * u) {  // a few pixels across (system zoom): the node mark alone
        Pt node = point(m.position);
        c_.circle(node.x, node.y, static_cast<float>(.35 * u), orbit_ink(orbit_style.planned));
        last_node_marker = node;
        return;
    }
    auto apsis = [&](const char* label, double anomaly) {
        auto where = next.position(anomaly);
        const double body = std::max(s.body_radius, 1.0);
        if (!where || behind_body(state, *where, body) || dot(*where, *where) < body * body) return;
        const Rect box = orbit_pin(point(*where), label, orbit_style.planned, 0, true);
        const double height = std::sqrt(dot(*where, *where)) - radius;
        std::string when;  // the small panel shows the height only
        if (node_in && orbit_detail)
            if (auto t = seconds_between(next, state.mu, at_node, anomaly)) when = "T-" + fmt::mmss(*node_in + *t);
        pin_value(box, cx, fmt::distance(height), when, height < 0 ? BAD : orbit_style.planned);
    };
    if (next.eccentricity > 1e-5) {
        if (span_contains(span, PI)) apsis("Ap", PI);
        if (span_contains(span, 0)) apsis("Pe", 0);
    }
    // KSP's node: a ring with a dot, its delta-v and countdown beside it.
    Pt node = point(m.position);
    c_.circle(node.x, node.y, static_cast<float>(1.05 * u), orbit_ink(BG));
    c_.ring(node.x, node.y, static_cast<float>(.85 * u), static_cast<float>(std::max(1.5, .3 * u)), orbit_ink(orbit_style.planned));
    c_.circle(node.x, node.y, static_cast<float>(.3 * u), orbit_ink(orbit_style.planned));
    orbit_labels_.reserve(Rect::f(node.x - 1.1 * u, node.y - 1.1 * u, 2.2 * u, 2.2 * u));
    if (s.nav) {
        const std::optional<double> dv = s.nav->node_remaining ? s.nav->node_remaining : s.nav->node_dv;
        if (dv && std::isfinite(*dv)) {
            const Rect box = Rect::f(node.x - 1.1 * u, node.y - 1.1 * u, 2.2 * u, 2.2 * u);
            pin_value(box, cx, "DV " + fmt::speed(std::max(0.0, *dv)), node_in ? "T-" + fmt::mmss(*node_in) : "", orbit_style.planned);
        }
    }
    last_node_marker = node;
}

}  // namespace ksphmi
