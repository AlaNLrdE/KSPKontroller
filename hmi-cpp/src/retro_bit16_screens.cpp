// bit16's own screens (retro_bit16.hpp): Bit16Skin, its header, INSTRUMENTS (window tiles, the lit NavBall, round
// resource dials, the staging equipment list), the title-screen waiting screens, facilities and the editor. Every
// other scene is a shared composition through Bit16Painter. Everything draws on the logical canvas in whole pixels.
#include "retro_bit16.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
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
#include "retro_bit16_mat.hpp"
#include "scenes.hpp"
#include "shipreport.hpp"
#include "theme.hpp"
#include "tracking.hpp"

namespace ksphmi {

using namespace bit16;

namespace {
// Meanings handed to the materials (never drawn as given: the materials pick the ramp).
constexpr Color AMBER = theme::WARN, RED = theme::BAD;

std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
std::string number(double v, int dp = 0) { return std::isfinite(v) ? fmt::str("%.*f", dp, v) : "--"; }

const char* const CAUTION_MARK[7] = {"...O...", "..OOO..", "..O.O..", ".OO.OO.", ".OOOOO.", "OOO.OOO", "OOOOOOO"};
const char* const WARNING_MARK[7] = {"..RRR..", ".RRRRR.", "RRR.RRR", "RRR.RRR", "RRRRRRR", ".RR.RR.", "..RRR.."};
const char* const CHECK[6] = {".....KK", "....KK.", "KK.KK..", "KKKK...", ".KK....", "......."};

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
        return Rect(r.x + 4, r.y, std::min(r.w - 8, width_of(c, title, TALL) + 8), std::max(12, int(3.4 * u)));
    }
    /// A menu window with its gold title and rule.
    void group(const Rect& r, const std::string& title) {
        window(c, r);
        window_title(c, r, title);
    }
    /// A pad: raised and plain, or sunk and lit in the ramp of `on` (good, accent, AMBER, RED).
    void button(const Rect& r, const std::string& label, bool active, Color on, Face most = TALL) {
        const Ramp* lit = active ? ramp_of(ink_of(on)) : nullptr;
        key(c, r, label, active ? (lit ? lit : &GOOD) : nullptr, now, on == RED ? 2 : on == AMBER ? 1 : 0, most);
    }
    /// A value tile: a small window, the caption at its top left, the value below as a large number and a small
    /// unit. `most` and `caption`: the faces a row of tiles shares (its smallest).
    void metric(const Rect& r, const std::string& label, const std::string& value, Color ink, bool art, Face most = GIANT,
                Face caption = TALL) {
        const Face cap = r.h >= 32 ? caption : std::min(caption, SMALL);
        const int band = cap == TALL ? 15 : 12;
        if (art) {
            window(c, r);
            const Rect title = Rect(r.x, r.y, r.w, band);
            const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, title, title, label});
            put(c, label, cap, S.dim, r.x + 5, r.y + 4, Anchor::TopLeft, r.w - 10);
            return;
        }
        const bool caution = ink == AMBER, warning = ink == RED;
        if (warning) sprite(c, WARNING_MARK, r.right() - 12, r.y + 4);
        else if (caution) sprite(c, CAUTION_MARK, r.right() - 12, r.y + 4);
        const int avail = r.h - band - 4;
        const Face top = avail >= 31 ? GIANT : avail >= 21 ? BIG : avail >= 15 ? WIDE : avail >= 10 ? TALL : SMALL;
        value_text(value, std::min(most, top), ink_of(ink), r.x + 5, r.y + band + (r.h - band - 3) / 2, r.w - 10);
    }
    /// A value's unit: the 5x7 face beside a large number, the tiny one beside a small number.
    static Face unit_face(Face number) { return number > TALL ? SMALL : TINY; }
    /// The face value_text() letters the number of `value` in, from `most` down: a row of tiles uses the smallest.
    Face value_face(const std::string& value, Face most, double room) {
        std::string num, unit;
        if (!split_number(value, num, unit) || unit.empty()) return std::max(SMALL, fitting(c, value, most, room));
        unit = upper(unit);
        for (int pass = 0; pass < 2; ++pass) {
            for (int f = most; f > SMALL; --f)
                if (width_of(c, num, Face(f)) + 2 + width_of(c, unit, unit_face(Face(f))) <= room) return Face(f);
            if (const auto dot = num.find('.'); dot != std::string::npos) num.resize(dot);
            else break;
        }
        return SMALL;
    }
    /// "2400.9 m/s" as a large number and a small unit on its baseline, left-aligned at (x, cy): the number steps
    /// down a face, then loses its decimals, before anything is cut.
    void value_text(const std::string& value, Face most, Color ink, double x, double cy, double room) {
        std::string num, unit;
        if (!split_number(value, num, unit) || unit.empty()) {
            put(c, value, most, ink, x, cy, Anchor::MidLeft, room);
            return;
        }
        unit = upper(unit);
        for (int pass = 0; pass < 2; ++pass) {
            for (int f = most; f >= SMALL; --f) {
                const Face uf = unit_face(Face(f));
                const int nw = width_of(c, num, Face(f)), uw = width_of(c, unit, uf);
                if (nw + 2 + uw > room) continue;
                const Rect n = put(c, num, Face(f), ink, x, cy, Anchor::MidLeft);
                // the unit stands on the number's baseline, a degree sign at its top
                static const int cap[] = {5, 7, 8, 8, 16, 24};
                const bool high = unit.rfind("\xC2\xB0", 0) == 0;
                put(c, unit, uf, S.dim, x + nw + 2, high ? n.y : n.y + cap[f] - height_of(uf), Anchor::TopLeft);
                return;
            }
            if (const auto dot = num.find('.'); dot != std::string::npos) num.resize(dot);
            else break;
        }
        put(c, value, TALL, ink, x, cy, Anchor::MidLeft, room);
    }
    void bar(const Rect& r, double fraction, Color ink, bool art = false) {
        const Rect b(r.x, r.y, r.w, std::max(5, r.h));
        if (art) well(c, b);
        else if (const Ramp* rmp = ramp_of(ink_of(ink))) bar_fill(c, b, fraction, *rmp);
        else bar_fill(c, b, fraction, GOOD);
    }
    void rule(double x0, double x1, double y) { fill(c, Rect(int(x0), int(y), int(x1 - x0), 1), BEVEL_D2); }
};

const Resource* resource(const Snapshot& s, const char* name) {
    if (s.systems)
        for (const auto& r : s.systems->resources)
            if (r.name == name) return &r;
    return nullptr;
}
// Short names: a dial's caption is as wide as its dial.
const std::array<const char*, 6> resource_labels = {"ELECTRIC", "LIQ FUEL", "OXIDIZER", "MONOPROP", "SOLID FUEL", "XENON"};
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

// ---------------------------------------------------------------------------------------------- title screen
// The waiting screens as a title screen in our own style (owner, 2026-12-06): a starfield in three layers that
// drift at different speeds (parallax; only here, never on a flight screen), the lit limb of a planet with a sprite
// rocket climbing over it, and the status as a blinking prompt. All live-pass sprites and single pixels.
/// `count` stars over `area` in three layers: the far ones dim and slow, the near ones bright and fast; a near star
/// is a small cross.
void title_stars(Canvas& c, const PixelStyle&, const Rect& area, double now, int count, uint32_t seed) {
    if (area.w < 8 || area.h < 4) return;
    const Canvas::RetroRaw raw(c);
    uint32_t h = seed * 2654435761u + 0x9E3779B9u;
    auto next = [&h] {
        h ^= h << 13, h ^= h >> 17, h ^= h << 5;
        return h;
    };
    static const double speed[3] = {1.5, 4.0, 9.0};  // logical pixels a second
    for (int i = 0; i < count; ++i) {
        const int layer = i % 3;
        const int x0 = int(next() % uint32_t(area.w)), y = area.y + 1 + int(next() % uint32_t(area.h - 2));
        const int shift = int(std::floor(now * speed[layer])) % area.w;
        const int x = area.x + ((x0 - shift) % area.w + area.w) % area.w;
        const Color ink = layer == 0 ? PALETTE[19] : layer == 1 ? PALETTE[16] : STAR_HI;
        c.fill_rect(float(x), float(y), 1, 1, ink);
        if (layer == 2 && i % 2 == 0 && x > area.x && x < area.right() - 1 && y > area.y + 1 && y < area.bottom() - 2) {
            c.fill_rect(float(x - 1), float(y), 3, 1, PALETTE[16]);
            c.fill_rect(float(x), float(y - 1), 1, 3, PALETTE[16]);
            c.fill_rect(float(x), float(y), 1, 1, ink);
        }
    }
}
/// A planet's lit limb along the foot of `area` (sea and land on their ramps, dithered, under a thin atmosphere)
/// and a sprite rocket climbing over it, its flame flickering between two frames.
void title_horizon(Canvas& c, const PixelStyle&, const Rect& area, double now) {
    if (area.w < 30 || area.h < 24) return;
    const int limb_h = std::min(26, area.h / 2);
    static std::map<std::pair<int, int>, Bmp> cache;
    auto it = cache.find({area.w, limb_h});
    if (it == cache.end()) {
        if (cache.size() > 8) cache.clear();
        Bmp b(area.w, limb_h);
        const Ramp& sea = ramp(RampId::Sea);
        const Ramp& lnd = ramp(RampId::Land);
        const double R = area.w * .95, cx = area.w * .5, cy = R + 3;  // a big sphere whose top shows
        for (int y = 0; y < b.h; ++y)
            for (int x = 0; x < b.w; ++x) {
                const double dx = x + .5 - cx, dy = y + .5 - cy, q = std::sqrt(dx * dx + dy * dy);
                if (q > R + 2.5) continue;
                if (q > R) {  // the atmosphere: a dithered rim
                    if (((x + y) & 1) == 0 || q < R + 1.2) b.set(x, y, shade(ACCENT, .55 + .18 * (q - R), x, y));
                    continue;
                }
                // light from the upper left; the limb itself is the brightest
                const double t = std::clamp(.12 + (R - q) / (limb_h * 1.15) + .35 * (dx / R + .5), 0.0, 1.0);
                const double n = .55 * std::sin(x * .13 + 1.7) + .3 * std::sin(x * .31 + y * .23) + .25 * std::sin(y * .5 + x * .07);
                b.set(x, y, shade(n > .28 ? lnd : sea, t, x, y));
            }
        it = cache.emplace(std::make_pair(area.w, limb_h), std::move(b)).first;
    }
    blit(c, it->second, area.x, area.bottom() - limb_h);
    static const char* const ROCKET[12] = {"....K....", "...KWK...", "..KWWSK..", "..KWWSK..", "..KAaSK..", "..KWWSK..",
                                           "..KWWSK..", ".KKWWSKK.", "KRKWWSKrK", "KRKMMMKrK", "KKKKKKKKK", "........."};
    static const char* const FLAME_A[5] = {"..YYY..", "..YOY..", "..OoO..", "...o...", "...o..."};
    static const char* const FLAME_B[3] = {"..YOY..", "...O...", "...o..."};
    const int bob = std::fmod(now, 2.0) < 1.0 ? 0 : 1;
    const int rx = area.centerx() + int(area.w * .18), ry = area.bottom() - limb_h - 13 - bob;
    sprite(c, ROCKET, rx - 4, ry);
    if (std::fmod(now, .4) < .2) sprite(c, FLAME_A, rx - 3, ry + 11);
    else sprite(c, FLAME_B, rx - 3, ry + 11);
}
/// The prompt line: `text` and a small "next" triangle, shown for the first half of every second (1 Hz).
void title_prompt(Canvas& c, const std::string& text, Color ink, double cx, double y, double room, double now) {
    if (std::fmod(now, 1.0) >= .5) return;
    static const char* const NEXT[4] = {"OOOOOOO", ".OOOOO.", "..OOO..", "...O..."};
    const Face f = fitting(c, text, TALL, room - 12);
    const Rect r = put(c, text, f, ink, cx - 5, y, Anchor::Center, room - 12);
    if (r.w > 0) sprite(c, NEXT, r.right() + 4, r.centery() - 2);
}
}  // namespace

// ================================================================================================ the skin
Bit16Skin::Bit16Skin(Display& display, RetroVariant variant)
    : d_(display), variant_(variant), st_(pixel_style(variant)), net_(display.config().krpc.address) {}
Bit16Skin::~Bit16Skin() { gpu::destroy(panel_); }

void Bit16Skin::build(const Snapshot& s, const std::string& key) {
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

void Bit16Skin::draw(const Snapshot& s, double now) {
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
        c.clear(SPACE);
    }
    paint(c, false, s, now);
    Bit16Painter painter(now);
    d_.contract_popup(c, painter, s, now);  // over any flight scene
    c.flush();
    if (!guard_was) c.retro.reset();
}

void Bit16Skin::paint(Canvas& c, bool art, const Snapshot& s, double now) {
    if (art) {
        c.clear(SPACE);
        starfield(c, Rect(0, 0, c.w, c.h), 1);
    }
    Bit16Painter painter(now);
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

// The header is a status line without boxes: the vessel's name as written (the tall face has lower case), where it
// is, the clock, and the link as a lit pad. A rule in the window's blue closes it.
void Bit16Skin::header(Canvas& c, bool art, const Snapshot& s, double now) {
    Mat p(c, st_, now);
    const double u = c.u;
    const Rect r = Rect::f(.8 * u, .5 * u, c.w - 1.6 * u, 5.4 * u);
    const bool tall = main_portrait(c);
    const Rect r2 = Rect::f(.8 * u, 6.2 * u, c.w - 1.6 * u, game_header_bottom(c) - 6.2 * u);
    if (art) {
        fill(c, Rect(r.x, r.bottom(), r.w, 1), RULE);
        fill(c, Rect(r.x, r.bottom() + 1, r.w, 1), BLACK);
        return;
    }
    const double name_room = tall ? 31.5 * u : c.w * .31, where_x = tall ? 36 * u : c.w * .34,
                 where_room = tall ? c.w - 37 * u : c.w * .29;
    const bool flight = s.state == State::Flight;
    const bool instruments = flight && d_.flight_scene() == FlightScene::Instruments && !c.main_of_two;
    const bool waiting = !flight && !s.ship && !find_view(s.scene);
    const std::string title = flight ? s.vessel : s.ship ? s.ship->name : find_view(s.scene) ? find_view(s.scene)->title : "";
    const int value_y = r.centery();
    auto field = [&](const std::string& value, Face most, Color ink, double x, double room, int cy) {
        put(c, value, most, ink, x, cy, Anchor::MidLeft, room);
    };
    if (instruments)
        paint_scene_indicator(c, scene_indicator(c, retro_skin_name(variant_)),
                              SceneIndicatorStyle{st_.key, st_.key, st_.ink, st_.ink}, scene_indicator_label(c));
    else if (waiting)
        field("KSP Kontroller", TALL, GOLD, r.x + u, name_room, value_y);
    else
        field(title, TALL, GOLD, r.x + u, name_room, value_y);
    const std::string where = flight     ? upper(s.body) + " \xC2\xB7 " + upper(fmt::situation(s.situation))
                              : s.ship   ? std::string(s.scene == "sph" ? "SPH" : "VAB") + " \xC2\xB7 " +
                                             editor_mode_label(s.ship->editor_mode)
                              : !waiting ? std::string("FACILITY")
                              : s.state == State::Connecting ? "LINK SEARCH" : "NOT IN FLIGHT";
    if (instruments) field(title + "  \xC2\xB7  " + where, TALL, st_.ink, where_x, where_room, value_y);
    else field(where, TALL, st_.dim, where_x, where_room, value_y);
    if (std::isfinite(s.ut) && s.ut > 0 && !waiting) {
        const std::string clock = fmt::clock(s.ut, d_.config().format.day_hours);
        if (tall) {
            const int cy = r2.centery();
            put(c, clock, TALL, st_.ink, 1.8 * u, cy, Anchor::MidLeft, 40 * u);
        } else {
            put(c, clock, TALL, st_.ink, c.w * .845, value_y, Anchor::MidRight, c.w * .2);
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

void Bit16Skin::orbit_style(Canvas& c, const Snapshot& s) {
    d_.orbit_well = SPACE;  // pin label plates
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
        globe(c, x, y, radius, body, spin);
    };
    d_.orbit_label = [this, &c, body](const std::string& value, float size, Color ink, double x, double y, Anchor a) {
        if (value == body) return Rect();
        // The small panel: a caption face, and the tiny one for a label that would cross the panel's clip.
        Face f = caption_face(c, d_.orbit_detail ? size : 1.9f);
        auto crosses = [&](Face face) {
            const int w = width_of(c, value, face);
            // (a left-anchored text is also measured at the origin, Canvas::Measure: only its right end counts)
            if (a == Anchor::MidLeft || a == Anchor::TopLeft) return x + w > c.clip().right();
            const double x0 = a == Anchor::Center || a == Anchor::MidTop ? x - w / 2.0 : x - w;
            return x0 < c.clip().x || x0 + w > c.clip().right();
        };
        if (!d_.orbit_detail && f > TINY && crosses(f)) f = TINY;
        // A run of chips that does not fit even at the tiny face loses its last ones, whole (never cut by the clip).
        if ((a == Anchor::MidLeft || a == Anchor::TopLeft) && crosses(f)) return Rect(int(x), int(y), 0, 0);
        return c.text(value, units_of(c, f), ink, x, y, a);
    };
}

void Bit16Skin::orbit(Canvas& c, const Rect& r, const Snapshot& s) {
    Mat p(c, st_);
    OrbitScope scope(d_);
    const DescentTitleScope title(d_, Rect::f(r.x, r.y + .2 * c.u, r.w - 1.2 * c.u, 3.4 * c.u), 3.4f, p.group_title(r, "ORBIT"));
    orbit_style(c, s);
    // orbit lines over space carry a one-pixel shadow line (only here: no other line of the skin does)
    const auto shadow_was = c.retro ? c.retro->line_shadow : std::optional<Color>();
    if (c.retro) c.retro->line_shadow = SHADOW;
    try {
        d_.orbit(Rect::f(r.x + .5 * c.u, r.y + 1.4 * c.u, r.w - c.u, r.h - 2.4 * c.u), s);
    } catch (...) {
        if (c.retro) c.retro->line_shadow = shadow_was;
        throw;
    }
    if (c.retro) c.retro->line_shadow = shadow_was;
    p.text(s.body, VALUE_FLOOR, st_.dim, r.right() - 1.6 * c.u, r.y + 5.3 * c.u, Anchor::MidRight, r.w * .7);
}

void Bit16Skin::flight(Canvas& c, bool art, const Snapshot& s, double now) {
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
    Face common = BIG;  // one size for the ten figures
    if (!art)
        for (const Metric& m : data) common = std::min(common, p.value_face(m.value, BIG, int(width) - 10));
    Face caption = TALL;  // and one for the ten captions
    for (const Metric& m : data) caption = std::min(caption, fitting(c, m.label, TALL, int(width) - 6));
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
    if (!art && available.empty())
        p.text("NO RESOURCE DATA", 2.6f, st_.dim, res.centerx(), res.centery(), Anchor::Center, res.w - 3 * u);
    // Round dials, one a resource: the name over the dial, the percentage (with LOW / CRIT in words, R-005) and the
    // amount under it. The face is static art (cached by radius), the needle and the figures are live. A panel too
    // low for dials (radius under 9) shows ramp bars instead.
    const int top = int(res.y + 4.4 * u), room_h = res.bottom() - 3 - top;
    const double cell = (res.w - 2.0 * u) / count;
    const bool amounts = room_h >= 9 + 2 * 12 + 9 + 7;
    const int radius = std::min(int(cell / 2) - 5, (room_h - 9 - 9 - (amounts ? 7 : 0) - 3) / 2);
    const bool dials = radius >= 9;
    const double rh = std::min(6.0 * u, double(room_h) / count);
    Face name_face = SMALL;  // one size for the names
    for (const auto& item : available)
        name_face = std::min(name_face, fitting(c, upper(item.second), SMALL, dials ? cell - 2 : res.w * .34 - 5 * u));
    for (size_t i = 0; i < available.size(); ++i) {
        auto r = resource(s, available[i].first.c_str());
        const auto fraction = r ? r->fraction() : std::nullopt;
        Color ink = st_.dim;
        if (fraction) ink = *fraction <= gauges::BAD_BELOW ? RED : *fraction <= gauges::WARN_BELOW ? AMBER : st_.good;
        const char* tag = resource_tag(fraction);  // R-005: LOW / CRIT repeat the colour in words
        if (dials) {
            const int cx = int(res.x + u + (i + .5) * cell), cy = top + 9 + radius;
            const Rect face(cx - radius, cy - radius, 2 * radius + 1, 2 * radius + 1);
            if (art) {
                put(c, upper(available[i].second), name_face, st_.ink, cx, top, Anchor::MidTop, cell - 2);
                dial_face(c, cx, cy, radius);
                continue;
            }
            if (d_.on_gauge) d_.on_gauge(available[i].first, face);
            std::string value = "UNKNOWN";
            if (fraction) {
                dial_needle(c, cx, cy, radius, *fraction);
                value = number(*fraction * 100) + "%";
                if (*tag) value = std::string(tag) + " " + value;
            } else if (r && r->capacity && *r->capacity == 0)
                value = "NONE";
            put(c, value, fitting(c, value, SMALL, cell - 2), p.ink_of(ink == st_.good ? st_.ink : ink), cx, face.bottom() + 2,
                Anchor::MidTop, cell - 2);
            if (amounts && fraction)
                put(c, number(*r->amount) + "/" + number(*r->capacity), TINY, st_.dim, cx, face.bottom() + 11, Anchor::MidTop, cell - 2);
            continue;
        }
        const double y = top + i * rh;
        const int bh = std::clamp(int(rh * .5), 5, 9);
        const Rect bar = Rect(int(res.x + res.w * .34), int(y + rh * .5) - bh / 2, int(res.w * .37), bh);
        if (art) {
            gem(c, int(res.x + 2.2 * u), int(y + rh * .5), 3, available[i].first == "ElectricCharge" ? CAUTION : ACCENT, false);
            put(c, upper(available[i].second), name_face, st_.ink, res.x + 4 * u, y + rh * .5, Anchor::MidLeft, res.w * .34 - 5 * u);
            p.bar(bar, 0, st_.good, true);
        } else {
            if (d_.on_gauge) d_.on_gauge(available[i].first, bar);
            std::string value = "UNKNOWN";
            if (fraction) {
                p.bar(bar, *fraction, ink);
                value = number(*r->amount) + "/" + number(*r->capacity) + " " + number(*fraction * 100) + "%";
            } else if (r && r->capacity && *r->capacity == 0)
                value = "NOT INSTALLED";
            const double vx = bar.right() + 3;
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
    if (art) bezel(c, int(globe.cx), int(globe.cy), int(globe.r) + 1, 4);  // the ball's metal bezel
    const double side = std::max(7 * u, std::min(globe.cx - globe.r - 5.5 * u - layout.navball.x,
                                                 layout.navball.right() - globe.cx - globe.r - 5.5 * u));
    const char* labels[] = {"SPEED", "PITCH", "THROTTLE", "HEADING", "ROLL", "G-FORCE"};
    std::string readings[6];
    // One face for the six figures and one for their captions: the widest worst case decides (SPEED), so the face
    // does not change while flying.
    Face figures = int(8.5 * u) - 7 >= 27 ? BIG : TALL, captions = TALL;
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
        captions = std::min(captions, fitting(c, labels[i], TALL, int(side) - 6));
    }
    figures = std::min(figures, p.value_face("8888.8 m/s", figures, int(side) - 10));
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
    {
        // SAS and RCS are pads that sink and light; the speed reference and the SAS modes are choice lists: menu
        // rows (static), the chosen one under the highlight bar with the glove (live).
        const auto buttons = instrument_buttons(c, retro_skin_name(variant_), s.eva());
        for (int i = s.eva() ? 2 : 0; i < 5; ++i) {
            const char* modes[] = {"SAS", "RCS", "ORBIT", "SURFACE", "TARGET"};
            const Ctl ctl[] = {Ctl::Sas, Ctl::Rcs, Ctl::RefOrbit, Ctl::RefSurface, Ctl::RefTarget};
            const bool on = s.nav && (i == 0   ? s.nav->sas
                                      : i == 1 ? s.nav->rcs
                                               : s.nav->speed_mode == (i == 2 ? "orbit" : i == 3 ? "surface" : "target"));
            const Rect f = instrument_face(buttons, ctl[i]);
            if (i < 2) {
                if (!art) p.button(f, modes[i], on, st_.good);
            } else
                menu_row(c, f, modes[i], art, !art && on ? &ACCENT : nullptr, now);
        }
        const auto& modes = Navball::sas_modes();
        Face mode_face = TALL;  // one face for the ten SAS modes
        for (int i = 0; i < int(modes.size()); ++i)
            mode_face = std::min(mode_face, menu_face(c, instrument_face(buttons, ctl_at(Ctl::Mode0, i)), modes[i].second));
        for (int i = 0; i < int(modes.size()) && !s.eva(); ++i) {
            const bool on = s.nav && s.nav->sas && s.nav->sas_mode == modes[i].first;
            menu_row(c, instrument_face(buttons, ctl_at(Ctl::Mode0, i)), modes[i].second, art, !art && on ? &GOOD : nullptr, now,
                     mode_face);
        }
    }
    if (!art) {
        auto& n = d_.navball();
        const bool chrome = n.chrome;
        const GameIcons* icons = n.icons;
        n.chrome = false;
        n.icons = nullptr;  // D5: never the game's marker art
        Navball::Wire wire{st_.black, st_.sky_line, st_.ink, st_.ink, st_.ink, st_.ink, st_.planned, st_.good};
        wire.disc = [](Canvas& cv, double cx, double cy, double r, const Basis& axes) { navball_disc(cv, cx, cy, r, axes); };
        const Color level = st_.caution;
        wire.symbol = [level](Canvas& cv, const std::string& kind, Color ink, float x, float y) {
            navball_symbol(cv, kind, kind == "level" ? level : ink, x, y);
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
void Bit16Skin::events(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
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
    const double label_w = r.w * .30, time_x = r.x + r.w * .52, detail_x = r.x + r.w * .55;
    for (int i = 0; i < rows && i < int(list.size()); ++i) {
        const FlightEvent& ev = list[size_t(i)];
        const double y = top + (i + .5) * row;
        const Color ink = ev.warning ? (ev.label == "SURFACE" ? RED : AMBER) : ev.planned ? st_.planned : st_.accent;
        p.text(ev.planned ? ev.label + " (PLAN)" : ev.label, 2.6f, ink, r.x + 1.2 * u, y, Anchor::MidLeft, label_w);
        p.text("T-" + fmt::mmss(ev.seconds), 2.6f, st_.ink, time_x, y, Anchor::MidRight, time_x - (r.x + 1.6 * u + label_w));
        p.text(ev.detail, 2.6f, st_.dim, detail_x, y, Anchor::MidLeft, r.right() - u - detail_x);
    }
}

// STAGING as an equipment list: one row a stage, soonest first, each with a gem (lit green: active; blue: still to
// come; grey: spent), its state, parts, delta-v and burn time. The stage that burns now (or next) lies under the
// highlight bar. Read only.
void Bit16Skin::staging(Canvas& c, bool art, const Rect& r, const Snapshot& s) {
    Mat p(c, st_);
    const double u = c.u;
    const int top = int(r.y + 4.6 * u), head = 9;
    const int row = std::clamp(int((r.bottom() - 3 - top - head) / 4), 9, 14);
    const int rows = std::max(1, (r.bottom() - 3 - top - head) / row);
    const double x_name = r.x + 5 * u, x_state = r.x + r.w * .27, x_parts = r.x + r.w * .56, x_dv = r.x + r.w * .78,
                 x_burn = r.right() - 1.6 * u;
    if (art) {
        p.group(r, "STAGING / READ ONLY");
        put(c, "STAGE", SMALL, st_.dim, x_name, top, Anchor::TopLeft);
        put(c, "STATE", SMALL, st_.dim, x_state, top, Anchor::TopLeft);
        put(c, "PARTS", SMALL, st_.dim, x_parts, top, Anchor::TopRight);
        put(c, "DV M/S", SMALL, st_.dim, x_dv, top, Anchor::TopRight);
        put(c, "BURN", SMALL, st_.dim, x_burn, top, Anchor::TopRight);
        return;
    }
    const std::vector<Stage> none;
    const std::vector<Stage>& stages = s.systems ? s.systems->stages : none;
    const std::optional<int> current = s.systems ? s.systems->current_stage : std::nullopt;
    auto opt = [](const std::optional<double>& v, auto format) -> std::string {
        return v && std::isfinite(*v) ? format(*v) : "--";
    };
    if (stages.empty()) {
        p.text("--", 2.6f, st_.dim, r.centerx(), top + head + row, Anchor::Center, r.w - 2 * u);
        return;
    }
    size_t burning = 0;
    for (size_t i = 0; i < stages.size(); ++i)
        if (stages[i].delta_v && *stages[i].delta_v > 0) {
            burning = i;
            break;
        }
    const Face f = row >= 12 ? TALL : SMALL;
    for (size_t i = 0; i < stages.size() && int(i) < rows; ++i) {
        const Stage& t = stages[i];
        const int y = top + head + int(i) * row, cy = y + row / 2;
        const bool active = current && t.number == *current, staged = current && t.number > *current;
        if (i == burning) {  // the highlight bar
            fill(c, Rect(int(r.x + 1.2 * u), y, int(r.w - 2.4 * u), row), BLACK);
            fill(c, Rect(int(r.x + 1.2 * u) + 1, y + 1, int(r.w - 2.4 * u) - 2, row - 2), PALETTE[19]);
            fill(c, Rect(int(r.x + 1.2 * u) + 1, y + 1, int(r.w - 2.4 * u) - 2, 1), PALETTE[17]);
        }
        gem(c, int(r.x + 3 * u), cy, 3, active ? GOOD : staged ? METAL : ACCENT, active);
        const Color ink = active ? st_.good : staged ? st_.dim : st_.ink;
        put(c, std::to_string(t.number), f, ink, x_name, cy, Anchor::MidLeft);
        put(c, active ? "ACTIVE" : staged ? "STAGED" : i == burning ? "NEXT BURN" : "PENDING", f, ink, x_state, cy, Anchor::MidLeft,
            x_parts - x_state - 5 * u);
        put(c, t.parts ? std::to_string(*t.parts) : "--", f, staged ? st_.dim : st_.ink, x_parts, cy, Anchor::MidRight);
        put(c, opt(t.delta_v, [](double v) { return number(v); }), f, staged ? st_.dim : st_.ink, x_dv, cy, Anchor::MidRight);
        put(c, opt(t.burn_time, [](double v) { return fmt::duration(v); }), f, staged ? st_.dim : st_.ink, x_burn, cy, Anchor::MidRight,
            x_burn - x_dv - u);
    }
}

// The waiting / link screens as a title screen: LINK STATUS, LINK SEARCH with the sprite globe and the sweep's
// satellite, CONNECTION, and a blinking prompt line.
void Bit16Skin::waiting(Canvas& c, bool art, const Snapshot& s, double now) {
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
    const auto hint_lines = wrap_words(hint, middle.w - 6 * u, measure(TALL));
    const double globe_r = 7 * k * u, track_r = 9.6 * k * u;
    const double block = 2 * track_r + 3 * u + hint_lines.size() * 10 + 2 * u + 2 * 8;
    const double globe_y = middle.y + 5 * u + std::max(2 * u, (middle.h - 6 * u - block) / 2) + track_r;
    if (art) {
        p.group(left, "LINK STATUS");
        p.group(middle, "LINK SEARCH");
        p.group(right, "CONNECTION");
        // the link's lamp: an orb that glows amber while searching, green when the game answers
        gem(c, left.centerx(), int(left.y + 16 * u), 8, s.state == State::Connecting ? CAUTION : GOOD, true, true);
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
        globe(c, cx, globe_y, globe_r, "Kerbin", std::fmod(now * 14.0, 360.0));
        const double dx = cx + track_r * std::cos(ang), dy = globe_y + track_r * std::sin(ang);
        static const char* const SAT[5] = {"AK.KA", "aKSKa", "KSWSK", "aKSKa", "AK.KA"};
        sprite(c, SAT, int(dx) - 2, int(dy) - 2);
        double y = globe_y + track_r + 4.5 * u;
        for (const auto& line : hint_lines) {
            put(c, line, TALL, st_.ink, cx, y, Anchor::Center, middle.w - 3 * u);
            y += 10;
        }
        y += 2 * u;
        auto lines = wrap_words(detail, middle.w - 6 * u, measure(TALL));
        if (lines.size() > 4) lines.resize(4);
        for (const auto& line : lines) {
            put(c, line, TALL, st_.dim, cx, y, Anchor::Center, middle.w - 3 * u);
            y += 10;
        }
        const bool searching = s.state == State::Connecting;
        // the prompt line blinks (a title screen's), never the status word itself
        put(c, searching ? "WAITING FOR GAME" : "NOT IN FLIGHT", TALL, searching ? st_.caution : st_.ink, left.centerx(),
            left.y + 29 * u, Anchor::Center, left.w - 3 * u);
        title_prompt(c, searching ? "SEARCHING FOR KSP" : "STANDING BY", st_.accent, left.centerx(), left.y + 34 * u,
                     left.w - 3 * u, now);
        put(c, "NO FLIGHT DATA", TALL, st_.dim, left.centerx(), left.y + 42 * u, Anchor::Center, left.w - 3 * u);
        put(c, net_.line(), TALL, st_.dim, c.w / 2.0, tall ? P.net_y : 94 * u, Anchor::Center, c.w - 5 * u);
        put(c, std::string("KSP KONTROLLER HMI BUILD ") + build_id(), TALL, st_.dim, c.w / 2.0, tall ? P.build_y : 98 * u,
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

void Bit16Skin::facility(Canvas& c, bool art, const Snapshot& s) {
    Mat p(c, st_);
    const double u = c.u;
    const auto* view = find_view(s.scene);
    if (!view) return;
    const bool tall = main_portrait(c);
    const FacilityPortrait P = facility_portrait(c, 18 * u, 3 * u, (2 * 20 + 18) * u);
    const double half = (c.w - 7 * u) / 2;
    Bit16Painter painter(now_);
    paint_program_strip(c, art, s, painter, tall ? P.strip : Rect::f(3 * u, 18 * u, c.w - 6 * u, 10 * u));
    paint_facility_data(c, art, s, painter, tall ? P.data : Rect::f(3 * u, 30 * u, half, 58 * u));
    if (art) {
        put(c, upper(view->title), BIG, st_.ink, 3 * u, 12 * u, Anchor::TopLeft, c.w - 6 * u);
        for (int i = 0; i < 3; ++i) {
            const Rect r = tall ? Rect::f(P.checklist.x, P.checklist.y + i * 20 * u, P.checklist.w, 18 * u)
                                : Rect::f(4 * u + half, (30 + i * 20) * u, half, 18 * u);
            p.group(r, upper(view->cards[i].label));
            // the step's number in a slot tile, as a menu's entry
            const Rect slot = Rect(int(r.x + 1.6 * u), int(r.y + 5.5 * u), 18, 20);
            well(c, slot);
            put(c, std::to_string(i + 1), BIG, st_.caution, slot.centerx() + 1, slot.centery(), Anchor::Center);
            put(c, upper(view->cards[i].heading), TALL, st_.ink, r.x + 8 * u, r.y + 6.5 * u, Anchor::TopLeft, r.w - 9 * u);
            put(c, upper(view->cards[i].hint), TALL, st_.dim, r.x + 8 * u, r.y + 12 * u, Anchor::TopLeft, r.w - 9 * u);
        }
        put(c, "SCENE CONTEXT LIVE / PREPARATION CHECKLIST", TALL, st_.dim, 3 * u, tall ? c.h - 4.4 * u : 92 * u, Anchor::TopLeft,
            c.w - 6 * u);
    }
}

void Bit16Skin::editor(Canvas& c, bool art, const Snapshot& s) {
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
            if (selected) glove(c, int(r.x + 1.6 * u) + 10 + (std::fmod(now_, .8) < .4 ? 0 : 1), int(y) + 5);
            p.rule(r.x + u, r.right() - u, y + 6.2 * u);
            const Color ink = row.warning ? RED : selected ? st_.caution : st_.ink;
            p.text(row.label, 2.6f, ink, r.x + 1.6 * u + (selected ? 13 : 0), y, Anchor::TopLeft, r.w * .57 - (selected ? 13 : 0));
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

void Bit16Skin::construction(Canvas& c, bool art, const Snapshot& s) {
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
    Face dest_face = TALL;
    for (const auto& d : ds) dest_face = std::min(dest_face, fitting(c, destination_label(d.key), TALL, cellw - .7 * u - 6));
    for (size_t i = 0; i < ds.size(); ++i) {
        const auto& d = ds[i];
        const Rect r = Rect::f(destinations.x + u + (i % 3) * cellw, destinations.y + (5 + (i / 3) * 5.5) * u, cellw - .7 * u, 4.4 * u);
        const ReachMark mark = reach_mark(mission.total, d.delta_v, pending);
        const bool reach = !pending && mark.known && mark.reach;
        const std::string name = destination_label(d.key);  // as written: the faces fold it to capitals
        c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, name});
        pad(c, r, reach ? GOOD : KEY, reach);
        const Color ink = reach ? st_.black : pending ? st_.dim : st_.ink;
        const bool rows = r.h >= 15;
        const Face nf = rows && r.h < 17 ? TINY : dest_face;
        const int top = r.y + (r.h - (height_of(nf) + 1 + 5)) / 2;
        if (rows) {
            put(c, legend_for(c, name, r.w - 6), nf, ink, r.x + 3, top, Anchor::TopLeft, r.w - 6);
            const int y2 = top + height_of(nf) + 1;
            put(c, number(d.delta_v), TINY, ink, r.x + 3, y2, Anchor::TopLeft, r.w * .5);
            if (reach) sprite(c, CHECK, r.right() - 10, y2);
            else if (mark.known && !mark.reach) put(c, mark.shortfall, TINY, pending ? st_.dim : st_.warning, r.right() - 3, y2, Anchor::TopRight, r.w * .45);
        } else {  // a low key: the name, and the shortfall or the check
            const int side = reach ? 8 : mark.known && !mark.reach ? width_of(c, mark.shortfall, TINY) + 3 : 0;
            put(c, legend_for(c, name, r.w - 6 - side), TINY, ink, r.x + 3, r.centery(), Anchor::MidLeft, r.w - 6 - side);
            if (reach) sprite(c, CHECK, r.right() - 10, r.centery() - 2);
            else if (side) put(c, mark.shortfall, TINY, pending ? st_.dim : st_.warning, r.right() - 3, r.centery(), Anchor::MidRight);
        }
        if (dest && dest->key == d.key) rim(c, r.inflate(2, 2), GOLD);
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
        p.value_text(fields[i].second, BIG, *limited[i] && over_limit(report, limited[i]) ? RED : st_.ink, x, y + (tall ? 3.0 : 2.6) * u + 7, vehicle.w * .45);
    }
    p.text(mission_basis(report, mission), 2.6f, st_.dim, tall ? 3 * u : 2 * u, foot + u, Anchor::TopLeft, c.w - (tall ? 6 : 4) * u);
    if (!tall) mode_strip(p, Rect::f(2 * u, foot + 4 * u, c.w - 4 * u, 4.5 * u), "construction");
}

}  // namespace ksphmi
