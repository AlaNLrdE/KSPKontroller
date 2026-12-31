#include "cockpit.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {

namespace {

constexpr Ctl SWITCH_ROW_SYSTEMS[8] = {Ctl::Gear,     Ctl::Lights,    Ctl::Brakes,    Ctl::Solar,
                                       Ctl::Antennas, Ctl::Radiators, Ctl::CargoBays, Ctl::Intakes};

size_t at(Ctl c) { return static_cast<size_t>(c); }

Color mix(Color a, Color b, double t) {
    return Color{uint8_t(std::lround(a.r + (b.r - a.r) * t)), uint8_t(std::lround(a.g + (b.g - a.g) * t)),
                 uint8_t(std::lround(a.b + (b.b - a.b) * t)), a.a};
}

void outline(Canvas& c, const Rect& r, float t, Color color) {
    c.fill_rect(float(r.x), float(r.y), float(r.w), t, color);
    c.fill_rect(float(r.x), float(r.bottom() - t), float(r.w), t, color);
    c.fill_rect(float(r.x), float(r.y), t, float(r.h), color);
    c.fill_rect(float(r.right() - t), float(r.y), t, float(r.h), color);
}

/// The navball marker of each SAS mode button (HMI order), in the skin's ink.
void sas_icon(Canvas& c, int mode, double cx, double cy, double r, Color ink) {
    const float w = std::max(1.5f, float(r * .2));
    auto ring = [&](double radius) { c.ring(float(cx), float(cy), float(radius), w, ink); };
    auto line = [&](double x0, double y0, double x1, double y1) {
        c.line({float(cx + x0 * r), float(cy + y0 * r)}, {float(cx + x1 * r), float(cy + y1 * r)}, w, ink);
    };
    auto dot = [&](double radius) { c.circle(float(cx), float(cy), float(radius * r), ink); };
    switch (mode) {
        case 0: ring(r * .75), dot(.18); break;  // HOLD
        case 1:                                    // PRO: circle, centre dot, three spikes
            ring(r * .62), dot(.16);
            line(-.62, 0, -1.05, 0), line(.62, 0, 1.05, 0), line(0, -.62, 0, -1.05);
            break;
        case 2:  // RET: circle with a cross and a tail
            ring(r * .62);
            line(-.4, -.4, .4, .4), line(.4, -.4, -.4, .4), line(0, .62, 0, 1.05);
            break;
        case 3:
        case 4: {  // N+ / N-: triangle (N- with a dot instead of the apex spike)
            const std::vector<Pt> tri = {{float(cx), float(cy - .8 * r)},
                                         {float(cx + .78 * r), float(cy + .55 * r)},
                                         {float(cx - .78 * r), float(cy + .55 * r)}};
            c.polyline(tri, true, w, ink);
            if (mode == 4) dot(.16);
            else line(0, -.8, 0, -1.1);
            break;
        }
        case 5:  // R+: circle, dot and four spikes out
            ring(r * .6), dot(.16);
            line(0, -.6, 0, -1.05), line(0, .6, 0, 1.05), line(-.6, 0, -1.05, 0), line(.6, 0, 1.05, 0);
            break;
        case 6:  // R-: circle with four spikes in
            ring(r * .75);
            line(0, -.75, 0, -.3), line(0, .75, 0, .3), line(-.75, 0, -.3, 0), line(.75, 0, .3, 0);
            break;
        case 7:  // TGT: circle, dot, four short ticks
            ring(r * .7), dot(.16);
            line(0, -.7, 0, -1.0), line(0, .7, 0, 1.0), line(-.7, 0, -1.0, 0), line(.7, 0, 1.0, 0);
            break;
        case 8:  // ANTI: circle with a cross
            ring(r * .75);
            line(-.45, -.45, .45, .45), line(.45, -.45, -.45, .45);
            break;
        default:  // NODE: open bowl with two horns and a dot
            c.arc(float(cx), float(cy - .1 * r), float(.85 * r), PI, 2 * PI, w, ink);
            line(-.85, -.1, -1.05, -.65), line(.85, -.1, 1.05, -.65);
            dot(.17);
            break;
    }
}

}  // namespace

// ============================================================================================ layout
RibbonLayout ribbon_layout(const Canvas& c) {
    const double u = c.u, W = c.w, m = 2.5 * u;
    RibbonLayout r;
    r.ribbon = Rect::f(m, 11.4 * u, W - 2 * m, 4.4 * u);
    // The touch screen of two displays has no ribbon (its control strip navigates): no tabs to draw or press.
    if (c.touch_panel) return r;
    // Nor the main screen of two displays (the touch screen picks its scene): on its portrait canvas an empty ribbon
    // 1.6u above INSTRUMENTS' panels (12.4u), so every scene's panels start where INSTRUMENTS' do.
    if (c.main_of_two) {
        if (main_portrait(c)) r.ribbon = Rect::f(m, 10.8 * u, W - 2 * m, 0);
        return r;
    }
    // A tab per scene this screen shows (Canvas::scene_mask: the main screen of two displays lists its own only).
    int n = 0;
    for (int i = 0; i < FLIGHT_SCENES; ++i) n += shows_scene(c, static_cast<FlightScene>(i));
    if (n == 0) return r;
    const double gap = u, th = 3.6 * u;
    double ty = r.ribbon.y + .4 * u;
    if (main_portrait(c)) {
        // The main screen's portrait canvas: two rows of tabs (half the scenes each) between the captions, so the
        // legends keep the landscape ribbon's size on the narrower canvas; below the two-row headers (12.4u).
        r.ribbon.y = int(std::lround(12.4 * u));
        r.ribbon.h = int(std::lround(8.8 * u));
        ty = r.ribbon.y + .4 * u;
        const int per_row = (n + 1) / 2;
        const double tw = std::min(20.0 * u, (r.ribbon.w - 26 * u - (per_row - 1) * gap) / per_row);
        for (int i = 0, k = 0; i < FLIGHT_SCENES; ++i) {
            if (!shows_scene(c, static_cast<FlightScene>(i))) continue;
            const int row = k / per_row, col = k % per_row, in_row = row == 0 ? per_row : n - per_row;
            const double x0 = W / 2 - (in_row * tw + (in_row - 1) * gap) / 2;
            r.tabs[size_t(i)] = Rect::f(x0 + col * (tw + gap), ty + row * (th + .8 * u), tw, th);
            ++k;
        }
        return r;
    }
    // Tabs as wide as the ribbon allows between its "< CTRL -" / "CTRL + >" captions, at most 17u each.
    const double tw = std::min(17.0 * u, (r.ribbon.w - 26 * u - (n - 1) * gap) / n);
    const double x0 = W / 2 - (n * tw + (n - 1) * gap) / 2;
    for (int i = 0, k = 0; i < FLIGHT_SCENES; ++i)
        if (shows_scene(c, static_cast<FlightScene>(i))) r.tabs[size_t(i)] = Rect::f(x0 + k++ * (tw + gap), ty, tw, th);
    return r;
}

std::array<Rect, FLIGHT_SCENES> ribbon_tab_hits(const Canvas& c, const std::string& skin) {
    const RibbonLayout r = ribbon_layout(c);
    const double u = c.u;
    const bool game = skin == "ksp1" || skin == "ksp2" || skin == "terminal" || skin == "bit8" || skin == "bit16";
    const double top = (game ? 6.0 : skin == "apollo" ? 10.9 : skin == "steampunk" ? 7.0 : 11.0) * u;
    const double bottom = (game ? 15.8 : 16.4) * u;
    std::array<Rect, FLIGHT_SCENES> hits{};
    if (main_portrait(c)) {  // two rows: the upper row up into the band, the lower one down to the panels; they meet
        const double mid = r.ribbon.y + r.ribbon.h / 2.0, low = r.ribbon.bottom() + .8 * u;
        for (int i = 0; i < FLIGHT_SCENES; ++i) {
            const Rect& t = r.tabs[size_t(i)];
            if (t.w <= 0) continue;
            const double up = r.ribbon.y - .6 * u;  // the headers' second row is right above
            hits[size_t(i)] = t.y < mid ? Rect::f(t.x, up, t.w, mid - up)
                                        : Rect::f(t.x, mid, t.w, low - mid);
        }
        return hits;
    }
    for (int i = 0; i < FLIGHT_SCENES; ++i) {
        const Rect& t = r.tabs[size_t(i)];
        if (t.w <= 0) continue;  // not on this screen
        hits[size_t(i)] = Rect::f(t.x, std::min<double>(top, t.y), t.w, std::max<double>(bottom, t.bottom()) - std::min<double>(top, t.y));
    }
    return hits;
}

void paint_ribbon(Canvas& c, bool art, FlightScene shown, CockpitPainter& p) {
    // The touch screen of two displays: its control strip is the navigation, and it picks the main screen's scene.
    if (c.touch_panel || c.main_of_two) return;
    const RibbonLayout r = ribbon_layout(c);
    const double u = c.u;
    if (art) {
        c.rounded_rect(r.ribbon, float(.5 * u), p.ribbon_fill());
        if (c.shortcut_hints) {
            // a pixel skin's smallest readable face can be wider than the caption's 13u at a small pixel size: fitted there
            const double room = c.retro && c.retro->flat ? 11.4 * u : 0;
            p.text(c, "< CTRL -", 1.5f, p.key_ink(), r.ribbon.x + 1.2 * u, r.ribbon.centery(), Anchor::MidLeft, room);
            p.text(c, "CTRL + >", 1.5f, p.key_ink(), r.ribbon.right() - 1.2 * u, r.ribbon.centery(), Anchor::MidRight, room);
        }
    }
    // S-009: one legend size for the whole ribbon, the largest at which its longest legend still fits.
    float units = 1e9f;
    p.ribbon = true;
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (r.tabs[size_t(i)].w > 0)
            units = std::min(units, p.lamp_units(c, r.tabs[size_t(i)], ctl_legend(ctl_at(Ctl::TabInstruments, i))));
    struct Scope {
        CockpitPainter& p;
        ~Scope() { p.legend_units = 0, p.ribbon = false; }
    } scope{p};
    p.legend_units = units, p.ribbon = true;
    for (int i = 0; i < FLIGHT_SCENES; ++i) {
        const Ctl tab = ctl_at(Ctl::TabInstruments, i);
        if (r.tabs[size_t(i)].w <= 0) continue;
        p.lamp(c, r.tabs[size_t(i)], ctl_legend(tab), static_cast<FlightScene>(i) == shown ? Lamp::White : Lamp::Off, art);
    }
}

namespace {

/// The touch screen's portrait panel (two displays): no ribbon and no key caps (the panel has no keyboard), the
/// groups reflowed down the 1080 px wide canvas: ATTITUDE CONTROL across the width, STAGING & ABORT beside RECOVERY,
/// SYSTEMS beside ACTION GROUPS, then THROTTLE · TIME WARP · VIEW in two rows. Every button at least 7.8u tall (about
/// 92 px with the touch screen's unit) and wide; vertical sizes are stretched together to fill the canvas height.
CockpitLayout cockpit_layout_portrait(const Canvas& c) {
    const double u = c.u, W = c.w / u;  // horizontal sizes in u; vertical sizes in u times `v`
    constexpr double m = 1.5, g = 1.5, pad = 1.2, IN = 4.6, B = 7.8;  // margins, gaps, inner pad, title, button
    constexpr double HA = IN + 13 + .8 + 2.6 + 2 * B + .8 + .8 + 2.6 + B + pad;  // ATTITUDE CONTROL
    constexpr double HB = 29, HC = IN + 2 * 13 + .6 + pad, HD = IN + B + 1.2 + B + pad;
    constexpr double NATURAL = m + HA + g + HB + g + HC + g + HD + m;
    const double v = (c.h / u) / NATURAL;
    CockpitLayout l;
    auto R = [&](double x, double y, double w, double h) { return Rect::f(x * u, y * v * u, w * u, h * v * u); };
    auto caption = [&](const std::string& text, float units, double x, double y, Anchor a) {
        l.captions.push_back({text, units, x * u, y * v * u, a});
    };
    // A switch: name lamp on top, lever below; the whole cell is one click area (R-028).
    auto toggle = [&](Ctl id, double x, double y, double w) {
        l.face[at(id)] = R(x, y, w, 13);
        l.lamp[at(id)] = R(x + .5, y, w - 1, 3.6);
        const double s = std::min(8.0, w - 2);
        l.lever[at(id)] = R(x + w / 2 - s / 2, y + 4.4, s, 8);
    };
    const double fw = W - 2 * m, iw = fw - 2 * pad, cw2 = (W - 2 * m - g) / 2, iw2 = cw2 - 2 * pad;
    const double x0 = m, x1 = m + cw2 + g;
    const double A = m, Bt = A + HA + g, C = Bt + HB + g, D = C + HC + g;
    l.attitude = R(x0, A, fw, HA);
    l.staging = R(x0, Bt, cw2, HB);
    l.recovery = R(x1, Bt, cw2, HB);
    l.systems = R(x0, C, cw2, HC);
    l.groups = R(x1, C, cw2, HC);
    l.strip = R(x0, D, fw, HD);
    // ATTITUDE CONTROL: SAS / RCS / WHEELS across, the ten SAS modes in two rows, the speed reference and readout.
    {
        const double ix = x0 + pad, y = A + IN, tw = (iw - 1.6) / 3;
        toggle(Ctl::Sas, ix, y, tw), toggle(Ctl::Rcs, ix + tw + .8, y, tw), toggle(Ctl::Wheels, ix + 2 * (tw + .8), y, tw);
        const double y1 = y + 13.8;
        caption("SAS MODE", 1.6f, ix, y1, Anchor::TopLeft);
        const double bw = (iw - 4 * .8) / 5;
        for (int i = 0; i < 10; ++i)
            l.face[at(ctl_at(Ctl::Mode0, i))] = R(ix + (i % 5) * (bw + .8), y1 + 2.6 + (i / 5) * (B + .8), bw, B);
        const double y2 = y1 + 2.6 + 2 * B + .8 + .8, rw = 15.5;
        caption("SPEED REFERENCE", 1.6f, ix, y2, Anchor::TopLeft);
        for (int i = 0; i < 3; ++i) l.face[at(ctl_at(Ctl::RefOrbit, i))] = R(ix + i * (rw + .8), y2 + 2.6, rw, B);
        const double rx = ix + 3 * (rw + .8) + .8;
        l.speed_readout = R(rx, y2 + 2.6, ix + iw - rx, B);
        caption("SPEED  m/s", 1.3f, rx, y2, Anchor::TopLeft);
    }
    // STAGING & ABORT: the next stage and its parts, then ARM, STAGE and the guarded ABORT.
    {
        const double ix = x0 + pad, y = Bt + IN;
        l.stage_readout = R(ix, y, 9, 8);
        caption("NEXT", 1.3f, ix + 4.5, y + 8.5, Anchor::MidTop);
        caption("NEXT STAGE", 1.4f, ix + 11, y, Anchor::TopLeft);
        l.next_list = R(ix + 11, y + 2.4, iw2 - 11, 8.4);
        const double y2 = y + 11.2, aw = iw2 * .27, sw = iw2 * .36;
        l.face[at(Ctl::Arm)] = R(ix, y2, aw, B);
        l.arm_lamp = R(ix, y2 + B + .6, aw, 3.4);
        l.face[at(Ctl::Stage)] = R(ix + iw2 / 2 - sw / 2, y2, sw, 12);
        l.face[at(Ctl::Abort)] = R(ix + iw2 - aw, y2, aw, 12);
    }
    // RECOVERY: DEPLOY, the chute state lamps, the guarded CUT; KSP's deployment safety below.
    {
        const double ix = x1 + pad, y = Bt + IN, lx = ix + iw2 * .33, lw = (iw2 * .42 - .8) / 2;
        l.face[at(Ctl::Deploy)] = R(ix, y, iw2 * .30, 10.6);
        for (int i = 0; i < 4; ++i) l.chute_lamps[size_t(i)] = R(lx + (i % 2) * (lw + .8), y + (i / 2) * 5.6, lw, 5);
        l.face[at(Ctl::Cut)] = R(ix + iw2 * .78, y, iw2 * .22, 10.6);
        caption("CHUTE SAFETY", 1.4f, ix, y + 11.4, Anchor::TopLeft);
        const double sw = (iw2 - 1.6) / 3;
        for (int i = 0; i < 3; ++i) l.safety_lamps[size_t(i)] = R(ix + i * (sw + .8), y + 13.8, sw, 5);
    }
    // SYSTEMS: two rows of four switches.
    {
        const double ix = x0 + pad, y = C + IN, cw = iw2 / 4;
        for (int i = 0; i < 8; ++i) toggle(SWITCH_ROW_SYSTEMS[i], ix + (i % 4) * cw, y + (i / 4) * 13.6, cw);
    }
    // ACTION GROUPS: 1-5 and 6-10, as tall as SYSTEMS beside them.
    {
        const double ix = x1 + pad, y = C + IN, bw = (iw2 - 4 * .6) / 5, bh = (HC - IN - pad - .8) / 2;
        for (int i = 0; i < 10; ++i)
            l.face[at(ctl_at(Ctl::Group1, i))] = R(ix + (i % 5) * (bw + .6), y + (i / 5) * (bh + .8), bw, bh);
    }
    // THROTTLE · TIME WARP · VIEW: throttle bar, readout, FULL, CUT and MAP; then the warp readout, its three keys,
    // QUICK SAVE and the guarded LOAD.
    {
        const double ix = x0 + pad, right = ix + iw, y = D + IN, y2 = y + B + 1.2;
        l.face[at(Ctl::Map)] = R(right - 14, y, 14, B);
        l.face[at(Ctl::ThrottleCut)] = R(right - 14 - 2 - 11, y, 11, B);
        l.face[at(Ctl::ThrottleFull)] = R(right - 14 - 2 - 11 - .8 - 11, y, 11, B);
        l.throttle_readout = R(right - 14 - 2 - 2 * 11 - .8 - 1.2 - 11, y + 1.2, 11, 5.4);
        const double tr = right - 14 - 2 - 2 * 11 - .8 - 1.2 - 11;
        l.throttle_bar = R(ix, y + 1.2, tr - 1.2 - ix, 3.2);
        caption("THROTTLE", 1.3f, ix, y + 1.2 + 3.2 + 1.0, Anchor::TopLeft);
        l.warp_readout = R(ix, y2, 13, 5.4);
        caption("TIME WARP", 1.3f, ix, y2 + 5.8, Anchor::TopLeft);
        double x = ix + 14.2;
        for (Ctl id : {Ctl::WarpDown, Ctl::WarpStop, Ctl::WarpUp}) l.face[at(id)] = R(x, y2, 9, B), x += 9.8;
        l.face[at(Ctl::Quickload)] = R(right - 18, y2, 18, B);
        l.face[at(Ctl::Quicksave)] = R(right - 18 - .8 - 18, y2, 18, B);
    }
    return l;
}

}  // namespace

CockpitLayout cockpit_layout(const Canvas& c) {
    if (c.touch_panel && c.h > c.w) return cockpit_layout_portrait(c);
    const double u = c.u, W = c.w, m = 2.5 * u, g = 1.8 * u;
    CockpitLayout l;
    auto R = [](double x, double y, double w, double h) { return Rect::f(x, y, w, h); };
    auto key_under = [&](Ctl id, const Rect& face, double gap = .5) {
        const std::string k = ctl_key(id);
        if (k.empty()) return;
        const double w = std::max(4.2 * u, k.size() * 1.05 * u + 1.6 * u);
        l.key[at(id)] = R(face.centerx() - w / 2, face.bottom() + gap * u, w, 2.2 * u);
    };
    auto caption = [&](const std::string& text, float units, double x, double y, Anchor a) {
        l.captions.push_back({text, units, x, y, a});
    };
    // Ribbon: which flight scene is shown, and a tab per scene (also clickable; paint_ribbon draws it).
    const RibbonLayout ribbon = ribbon_layout(c);
    l.ribbon = ribbon.ribbon;
    for (int i = 0; i < FLIGHT_SCENES; ++i) l.face[at(ctl_at(Ctl::TabInstruments, i))] = ribbon.tabs[size_t(i)];

    const double IN = 4.6 * u;  // below a group frame's title (the KSP skins' title bars are the tallest)
    const double T = 16.5 * u, colw = (W - 2 * m - 2 * g) / 3;
    const double x0 = m, x1 = m + colw + g, x2 = m + 2 * (colw + g), pad = 1.2 * u, iw = colw - 2 * pad;
    l.attitude = R(x0, T, colw, 66 * u);
    l.staging = R(x1, T, colw, 37 * u);
    l.recovery = R(x1, T + 39 * u, colw, 27 * u);
    l.systems = R(x2, T, colw, 37 * u);
    l.groups = R(x2, T + 39 * u, colw, 27 * u);
    l.strip = R(m, 84.5 * u, W - 2 * m, 14 * u);

    // A switch cell: name lamp on top, lever below, key cap at the bottom (15.4u tall). The whole cell is one click
    // area (R-028): lamp, lever and key cap all press the switch.
    auto toggle = [&](Ctl id, double x, double y, double w) {
        l.face[at(id)] = R(x, y, w, 15.4 * u);
        l.lamp[at(id)] = R(x + .5 * u, y, w - u, 3.6 * u);
        const double s = std::min(8.0 * u, w - 2 * u);
        l.lever[at(id)] = R(x + w / 2 - s / 2, y + 4.4 * u, s, 8 * u);
        const std::string k = ctl_key(id);
        if (!k.empty()) l.key[at(id)] = R(x + w / 2 - 2.6 * u, y + 12.9 * u, 5.2 * u, 2.2 * u);
    };

    // ATTITUDE CONTROL
    {
        const double ix = x0 + pad, y = T + IN, cw = iw / 3;
        toggle(Ctl::Sas, ix, y, cw), toggle(Ctl::Rcs, ix + cw, y, cw), toggle(Ctl::Wheels, ix + 2 * cw, y, cw);
        caption("SAS MODE", 1.6f, ix, T + 21.4 * u, Anchor::TopLeft);
        const double bw = (iw - 4 * .8 * u) / 5, bh = 7.2 * u;
        for (int i = 0; i < 10; ++i) {
            const Ctl id = ctl_at(Ctl::Mode0, i);
            l.face[at(id)] = R(ix + (i % 5) * (bw + .8 * u), T + 23.8 * u + (i / 5) * (bh + 3.4 * u), bw, bh);
            key_under(id, l.face[at(id)]);
        }
        caption("SPEED REFERENCE", 1.6f, ix, T + 45.4 * u, Anchor::TopLeft);
        const double rw = (iw - 1.6 * u) / 3;
        for (int i = 0; i < 3; ++i) l.face[at(ctl_at(Ctl::RefOrbit, i))] = R(ix + i * (rw + .8 * u), T + 47.8 * u, rw, 4.2 * u);
        l.speed_readout = R(ix, T + 53.8 * u, iw, 6.2 * u);
        caption("SPEED  m/s", 1.3f, ix, T + 60.7 * u, Anchor::TopLeft);
    }
    // STAGING & ABORT
    {
        const double ix = x1 + pad, y = T + IN;
        l.stage_readout = R(ix, y, 9 * u, 8 * u);
        caption("NEXT", 1.3f, ix + 4.5 * u, y + 8.5 * u, Anchor::MidTop);
        caption("NEXT STAGE", 1.4f, ix + 11 * u, y, Anchor::TopLeft);
        l.next_list = R(ix + 11 * u, y + 2.4 * u, iw - 11 * u, 8.4 * u);
        const double y2 = y + 13.6 * u, aw = iw * .27, sw = iw * .36;
        l.face[at(Ctl::Arm)] = R(ix, y2, aw, 7.6 * u);
        l.arm_lamp = R(ix, y2 + 8.4 * u, aw, 3.6 * u);
        l.face[at(Ctl::Stage)] = R(ix + iw / 2 - sw / 2, y2, sw, 13 * u);
        key_under(Ctl::Stage, l.face[at(Ctl::Stage)]);
        l.face[at(Ctl::Abort)] = R(ix + iw - aw, y2, aw, 12 * u);
        key_under(Ctl::Abort, l.face[at(Ctl::Abort)], 1.5);
    }
    // RECOVERY: the chute state and safety lamps 5u tall (R-028), the safety row using the room that was left below
    // the parachute count; the state lamps' two rows end level with DEPLOY.
    {
        const double ix = x1 + pad, y = l.recovery.y + IN, area = iw * .63, lx = ix + iw * .37;
        l.face[at(Ctl::Deploy)] = R(ix, y, iw * .34, 10.6 * u);
        const double lw = (area * .64 - .8 * u) / 2;
        for (int i = 0; i < 4; ++i) l.chute_lamps[size_t(i)] = R(lx + (i % 2) * (lw + .8 * u), y + (i / 2) * 5.6 * u, lw, 5 * u);
        l.face[at(Ctl::Cut)] = R(ix + iw - area * .33, y, area * .33, 8 * u);
        caption("CHUTE SAFETY", 1.4f, ix, y + 11.2 * u, Anchor::TopLeft);
        const double sw = (iw - 1.6 * u) / 3;
        for (int i = 0; i < 3; ++i) l.safety_lamps[size_t(i)] = R(ix + i * (sw + .8 * u), y + 13.5 * u, sw, 5 * u);
    }
    // SYSTEMS
    {
        const double ix = x2 + pad, y = T + IN, cw = iw / 4;
        for (int i = 0; i < 8; ++i) toggle(SWITCH_ROW_SYSTEMS[i], ix + (i % 4) * cw, y + (i / 4) * 16.0 * u, cw);
    }
    // ACTION GROUPS
    {
        const double ix = x2 + pad, y = l.groups.y + IN, bw = (iw - 4 * .8 * u) / 5, bh = 7 * u;
        for (int i = 0; i < 10; ++i) {
            const Ctl id = ctl_at(Ctl::Group1, i);
            l.face[at(id)] = R(ix + (i % 5) * (bw + .8 * u), y + (i / 5) * 10.2 * u, bw, bh);
            key_under(id, l.face[at(id)]);
        }
    }
    // THROTTLE · TIME WARP · VIEW
    {
        const double ix = l.strip.x + pad, right = l.strip.right() - pad, y = l.strip.y + IN;
        l.throttle_bar = R(ix, y + .6 * u, std::min(W * .24, 40 * u), 3.2 * u);
        caption("THROTTLE", 1.3f, ix, l.throttle_bar.bottom() + 1.1 * u, Anchor::TopLeft);
        l.throttle_readout = R(l.throttle_bar.right() + 1.2 * u, y - .2 * u, 8.5 * u, 5 * u);
        double x = l.throttle_readout.right() + 1.2 * u;
        // FULL / CUT 6u tall (R-028), as tall as the throttle bar with its caption below it.
        for (Ctl id : {Ctl::ThrottleFull, Ctl::ThrottleCut}) {
            l.face[at(id)] = R(x, y + .3 * u, 6.5 * u, 6 * u);
            key_under(id, l.face[at(id)], .4);
            x += 7.3 * u;
        }
        const double wx = std::max(x + 2 * u, ix + (right - ix) * .46);
        l.warp_readout = R(wx, y - .2 * u, 10 * u, 5 * u);
        caption("TIME WARP", 1.3f, wx, l.warp_readout.bottom() + .5 * u, Anchor::TopLeft);
        x = l.warp_readout.right() + 1.2 * u;
        for (Ctl id : {Ctl::WarpDown, Ctl::WarpStop, Ctl::WarpUp}) {
            l.face[at(id)] = R(x, y, 5.4 * u, 4.2 * u);
            key_under(id, l.face[at(id)]);
            x += 6.2 * u;
        }
        // 11u: "QUICK SAVE" fits whole at the readable legend size (9u ended in "QUICK LO..."). 6u tall (R-027):
        // the closed guard's plate 0.8u inside the stripes still carries a readable "LOAD"; SAVE and MAP match it.
        x = right - 11 * u;
        for (Ctl id : {Ctl::Quickload, Ctl::Quicksave, Ctl::Map}) {
            l.face[at(id)] = R(x, y + .3 * u, 11 * u, 6 * u);
            key_under(id, l.face[at(id)], .4);
            x -= 11.8 * u;
        }
    }
    return l;
}

Rect guard_rect(const CockpitLayout& l, Ctl id, double u) {
    return l.face[at(id)].inflate(-(id == Ctl::Quickload ? .4 : .5) * u, -(id == Ctl::Quickload ? .4 : .5) * u);
}

std::optional<Ctl> cockpit_hit(const CockpitLayout& l, int x, int y) {
    for (int i = 0; i < CTL_COUNT; ++i) {
        const Rect& r = l.face[size_t(i)];
        if (r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom()) return static_cast<Ctl>(i);
    }
    return std::nullopt;
}

// ============================================================================================ default materials
Color CockpitPainter::lamp_color(Lamp l) const {
    switch (l) {
        case Lamp::Green: return theme::GOOD;
        case Lamp::White: return Color{236, 236, 222};
        case Lamp::Amber: return theme::WARN;
        case Lamp::Red: return theme::BAD;
        default: return Color{40, 48, 60};
    }
}

std::string shorten_to(CockpitPainter& p, Canvas& c, std::string s, float units, double room) {
    if (room <= 0 || p.measure(c, s, units) <= room) return s;
    while (!s.empty() && p.measure(c, s + "...", units) > room) {
        size_t end = s.size() - 1;
        while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xc0) == 0x80) --end;  // whole UTF-8 characters
        s.resize(end);
    }
    return s.empty() ? s : s + "...";
}

float fitted_units(CockpitPainter& p, Canvas& c, const std::string& s, float units, double room) {
    float size = units;
    const int w = p.measure(c, s, units);
    if (w > room) size = std::max(.8f, float(units * room / std::max(1, w)));
    while (size > .8f && p.measure(c, s, size) > room) size = std::max(.8f, size - .05f);
    return size;
}

bool split_number(const std::string& value, std::string& number, std::string& unit) {
    size_t i = 0;
    if (i < value.size() && (value[i] == '-' || value[i] == '+')) ++i;
    const size_t digits = i;
    while (i < value.size() && (std::isdigit(static_cast<unsigned char>(value[i])) || value[i] == ',')) ++i;
    if (i == digits || !std::isdigit(static_cast<unsigned char>(value[digits]))) return false;
    if (i < value.size() && value[i] == '.') {
        ++i;
        while (i < value.size() && std::isdigit(static_cast<unsigned char>(value[i]))) ++i;
    }
    number = value.substr(0, i);
    size_t j = i;
    while (j < value.size() && value[j] == ' ') ++j;
    unit = value.substr(j);
    for (char ch : unit)  // one unit word: no spaces, no figures ("37m 17s", "3 of 4" are text)
        if (ch == ' ' || std::isdigit(static_cast<unsigned char>(ch))) return false;
    return true;
}

void data_label(Canvas& c, CockpitPainter& p, const DataColumns& col, double y, const std::string& label) {
    p.text(c, label, exact_units(DataColumns::LABEL), p.dim_ink(), col.label_x, y, Anchor::MidLeft,
           col.value_x - col.label_x - c.u);
}

void data_value(Canvas& c, CockpitPainter& p, const DataColumns& col, double y, const std::string& value, Color ink,
                const std::string& countdown, Color countdown_ink) {
    const double u = c.u;
    const float number_units = exact_units(DataColumns::NUMBER), small = exact_units(DataColumns::UNIT);
    double end = col.value_x;
    std::string number, unit;
    const bool numeric = split_number(value, number, unit);
    if (numeric) {
        // Fixed digit cells: the widest digit's advance, every digit centred in its cell.
        int cell = 0;
        for (char d = '0'; d <= '9'; ++d) cell = std::max(cell, p.measure(c, std::string(1, d), number_units));
        const size_t point = std::min(number.find('.'), number.size());
        auto width = [&](const std::string& part) {
            double w = 0;
            for (char ch : part)
                w += std::isdigit(static_cast<unsigned char>(ch)) ? cell : p.measure(c, std::string(1, ch), number_units);
            return w;
        };
        // The decimal point sits five digit cells right of value_x; a longer whole part pushes it right.
        const double dec_x = col.value_x + std::max(5.0 * cell, width(number.substr(0, point)));
        double x = dec_x - width(number.substr(0, point));
        for (char ch : number) {
            const std::string g(1, ch);
            const double w = std::isdigit(static_cast<unsigned char>(ch)) ? cell : p.measure(c, g, number_units);
            p.text(c, g, number_units, ink, x + w / 2, y, Anchor::Center);
            x += w;
        }
        end = x;
        if (!unit.empty()) {
            const double gap = unit == "°" || unit == "%" ? .1 * u : .5 * u;
            p.text(c, unit, small, p.dim_ink(), end + gap, y + .15 * u, Anchor::MidLeft);
            end += gap + p.measure(c, unit, small);
        }
    }
    double countdown_left = col.right;
    if (!countdown.empty()) {
        const double room = std::max(4 * u, col.right - std::max(end, col.value_x) - u);
        p.text(c, countdown, small, countdown_ink, col.right, y, Anchor::MidRight, room);
        countdown_left = col.right - std::min(room, double(p.measure(c, countdown, small))) - u;
    }
    if (!numeric && !value.empty())
        p.text(c, value, number_units, ink, col.value_x, y, Anchor::MidLeft, countdown_left - col.value_x);
}

void CockpitPainter::text(Canvas& c, const std::string& s, float units, Color color, double x, double y, Anchor a,
                          double room) {
    if (s.empty()) return;
    float size = units;
    std::string shown = s;
    std::optional<Canvas::NoTracking> untracked;
    if (room > 0) {
        if (measure(c, s, units) > room) {  // at the smallest readable size, would it still need "..."?
            float least = units;
            while (least > .8f && measure(c, s, least) > room) least = std::max(.8f, least - .05f);
            if (measure(c, s, least) > room || readable_units(least) <= 1.95f) untracked.emplace(c);
        }
        const int w = measure(c, s, units);
        if (w > room) size = std::max(.8f, float(units * room / std::max(1, w)));
        while (size > .8f && measure(c, s, size) > room) size = std::max(.8f, size - .05f);
        shown = shorten_to(*this, c, s, size, room);
    }
    c.text(shown, readable_units(size), color, x, y, a);
}

void CockpitPainter::lever(Canvas& c, const Rect& r, std::optional<bool> on, bool fitted, bool art) {
    const double u = c.u;
    const Rect track = Rect::f(r.centerx() - 1.6 * u, r.y + .4 * u, 3.2 * u, r.h - .8 * u);
    if (art) {
        c.rounded_rect(track.inflate(.4 * u, .4 * u), float(1.9 * u), mix(well(), dim_ink(), .25));
        c.rounded_rect(track, float(1.6 * u), well());
        return;
    }
    if (!on) return;  // unknown: no knob, never a guessed position
    const double ky = *on ? track.y + 1.6 * u : track.bottom() - 1.6 * u;
    const Color knob = !fitted ? mix(well(), dim_ink(), .4) : *on ? lamp_color(Lamp::Green) : mix(well(), ink(), .55);
    c.circle(float(track.centerx()), float(ky), float(1.35 * u), knob);
}

void CockpitPainter::readout(Canvas& c, const Rect& r, const std::string&, const std::string& text, bool art) {
    if (art) {
        c.rounded_rect(r, float(.5 * c.u), well());
        return;
    }
    this->text(c, text, float(r.h / c.u * .62), ink(), r.right() - .8 * c.u, r.centery(), Anchor::MidRight, r.w - 1.6 * c.u);
}

void CockpitPainter::keycap(Canvas& c, const Rect& r, const std::string& key) {
    if (c.main_of_two) return;  // D-007: nothing on the main screen of two displays is pressed (no key hints)
    Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, key});
    c.rounded_rect(r, float(.35 * c.u), key_fill());
    text(c, key, float(r.h / c.u * .58), key_ink(), r.centerx(), r.centery(), Anchor::Center, r.w - .6 * c.u);
}

void CockpitPainter::bar(Canvas& c, const Rect& r, double fraction, bool art) {
    if (art) {
        c.rounded_rect(r, float(.4 * c.u), well());
        for (int i = 0; i <= 10; ++i) {
            const float x = float(r.x + r.w * i / 10.0);
            c.fill_rect(x, float(r.bottom() + .2 * c.u), std::max(1.0f, float(.12 * c.u)), float(.6 * c.u), dim_ink());
        }
        return;
    }
    const double f = std::clamp(fraction, 0.0, 1.0);
    if (f > 0)
        c.rounded_rect(Rect::f(r.x + 2, r.y + 2, (r.w - 4) * f, r.h - 4), float(.3 * c.u), lamp_color(Lamp::Green));
}

void CockpitPainter::guard(Canvas& c, const Rect& r, bool open) {
    const double u = c.u;
    if (open) {  // raised: only its hinge and frame stay visible above the button
        outline(c, r.inflate(.6 * u, .6 * u), std::max(2.0f, float(.25 * u)), Color{242, 194, 48});
        c.fill_rect(float(r.x - .3 * u), float(r.y - .9 * u), float(r.w + .6 * u), float(.6 * u), Color{242, 194, 48});
        return;
    }
    // Closed: a striped collar around a clear cover, so the button's legend stays readable through it.
    const Rect previous = c.clip();
    const double band = std::min(1.3 * u, std::min(r.w, r.h) * .22);
    const Rect bands[4] = {Rect::f(r.x, r.y, r.w, band), Rect::f(r.x, r.bottom() - band, r.w, band),
                           Rect::f(r.x, r.y, band, r.h), Rect::f(r.right() - band, r.y, band, r.h)};
    const double step = 2.2 * u;
    for (const Rect& b : bands) {
        c.set_clip(previous.w > 0 ? b.clip(previous) : b);
        c.rect(b, Color{24, 24, 24});
        for (double x = r.x - r.h; x < r.right(); x += step)
            c.polygon({{float(x), float(r.bottom())},
                       {float(x + step / 2), float(r.bottom())},
                       {float(x + step / 2 + r.h), float(r.y)},
                       {float(x + r.h), float(r.y)}},
                      Color{242, 194, 48}, false);
    }
    c.set_clip(previous);
    outline(c, r, std::max(2.0f, float(.2 * u)), Color{30, 30, 30});
}

Rect guard_plate(const Canvas& c, const Rect& guard) {
    return guard.inflate(-2 * GUARD_PLATE_INSET * c.u, -2 * GUARD_PLATE_INSET * c.u);  // inflate() changes the whole size
}

void CockpitPainter::sas_mode(Canvas& c, const Rect& r, int index, const std::string& legend, Lamp lit, bool art) {
    lamp(c, r, "", lit, art);
    if (art || lit != Lamp::Off) {
        const Color ink = face_ink(lit);
        sas_icon(c, index, r.centerx(), r.y + r.h * .38, std::min(r.w, r.h) * .22, ink);
        text(c, legend, 1.7f, ink, r.centerx(), r.bottom() - r.h * .2, Anchor::Center, r.w - .6 * c.u);
    }
}

void paint_guarded(Canvas& c, CockpitPainter& p, const Rect& r, const std::string& legend, Lamp lit, bool open) {
    if (!open && p.guard_cover(c, r, legend, lit)) return;  // the skin's own closed cover
    p.guard(c, r, open);
    if (open) return;  // lifted: the button itself shows, its legend and lamp unchanged
    // Closed (R-027): ARM's pattern. A solid plate in the key cap colour inside the stripes, the legend on it, and
    // the cover's diagonal glint only across the plate's top-left corner, kept clear of the legend.
    const double u = c.u;
    const Rect plate = guard_plate(c, r);
    const double corner = std::min(2.0 * u, std::min(plate.w, plate.h) * .32);
    c.rounded_rect(plate, float(std::min(.5 * u, plate.h * .2)), p.key_fill());
    c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the closed cover hides the key's own legend
    Canvas::Owned own(c, {Canvas::LayoutBox::Key, plate, {}, {}, legend});
    // The legend is centred and stays clear of the corner glint: when its half height does not fit below the
    // corner, it is centred in the columns right of the corner instead.
    const float units = float(std::min(2.8, plate.h / u * .5));
    const double half = c.font(readable_units(units)).height() / 2.0;
    const bool below = plate.h / 2 - half >= corner + .2 * u;
    const double left = below ? plate.x + .5 * u : plate.x + corner + .3 * u, room = plate.right() - .5 * u - left;
    if (lit != Lamp::Off) p.lamp(c, plate, legend, lit, false);
    else p.text(c, legend, units, p.plate_ink(), below ? plate.centerx() : left + room / 2, plate.centery(), Anchor::Center, room);
    c.line({float(plate.x + .25 * u), float(plate.y + corner)}, {float(plate.x + corner), float(plate.y + .25 * u)},
           std::max(1.5f, float(.25 * u)), mix(p.key_fill(), Color{255, 255, 255}, .45));
}

void CockpitPainter::veil(Canvas& c, const Rect& r) { c.rounded_rect(r, float(.4 * c.u), Color{20, 22, 24, 150}); }

void CockpitPainter::feedback(Canvas& c, const Rect& r, CockpitInput::Feedback f, double now) {
    if (f == CockpitInput::Feedback::None) return;
    const double u = c.u;
    if (f == CockpitInput::Feedback::Rejected) {
        const bool on = std::fmod(now, .4) < .25;  // blinking amber: the game did not change
        if (on) outline(c, r.inflate(.7 * u, .7 * u), std::max(2.0f, float(.35 * u)), lamp_color(Lamp::Amber));
        return;
    }
    outline(c, r.inflate(.5 * u, .5 * u), std::max(2.0f, float(.22 * u)), mix(ink(), lamp_color(Lamp::White), .5));
}

// ============================================================================================ composition
namespace {
/// One legend size (and one bulb) for a group of lamps while it lives, when the painter asks for it.
struct LegendGroup {
    CockpitPainter& p;
    float units;
    std::string sizing;
    LegendGroup(CockpitPainter& painter, Canvas& c, const std::vector<std::pair<Rect, std::string>>& lamps)
        : p(painter), units(painter.legend_units), sizing(painter.sizing_legend) {
        // Every skin letters a group at one size (visual QA 2026-12-06 CL-24, K2-06, K2-07: CARGO BAY and STOWED
        // were shrunk below their neighbours); bulb lamps also size every bulb as for the longest legend.
        float least = 1e9f;
        if (p.bulb_lamps()) {
            std::string widest;
            int most = -1;
            for (const auto& [r, legend] : lamps) {
                if (r.w <= 0) continue;
                const int w = p.measure(c, legend, 1.6f);
                if (w > most) most = w, widest = legend;
            }
            p.sizing_legend = widest;  // every lamp's bulb as for the longest legend
        }
        for (const auto& [r, legend] : lamps)
            if (r.w > 0) least = std::min(least, p.lamp_units(c, r, legend));
        if (least < 1e9f) p.legend_units = units > 0 ? std::min(units, least) : least;
    }
    ~LegendGroup() { p.legend_units = units, p.sizing_legend = sizing; }
};
}  // namespace

void paint_cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& v, CockpitPainter& p) {
    if (p.cockpit(c, art, s, v)) return;  // a skin with its own controls (terminal)
    const CockpitLayout l = cockpit_layout(c);
    const double u = c.u;
    const Cockpit* k = s.cockpit ? &*s.cockpit : nullptr;
    const Navigation* nav = s.nav ? &*s.nav : nullptr;
    const CockpitInput* in = art ? nullptr : v.input;
    const double now = v.now;
    const bool armed = in && in->armed(now);
    auto face = [&](Ctl id) -> const Rect& { return l.face[at(id)]; };

    paint_ribbon(c, art, FlightScene::Cockpit, p);
    if (art) {
        p.frame(c, l.attitude, "ATTITUDE CONTROL");
        p.frame(c, l.staging, "STAGING & ABORT");
        p.frame(c, l.recovery, "RECOVERY");
        p.frame(c, l.systems, "SYSTEMS");
        p.frame(c, l.groups, "ACTION GROUPS");
        p.frame(c, l.strip, "THROTTLE  \xC2\xB7  TIME WARP  \xC2\xB7  VIEW");
        for (const auto& cap : l.captions)
            p.text(c, cap.text, cap.units, cap.ribbon ? p.key_ink() : p.ink(), cap.x, cap.y, cap.anchor);
        for (int i = 0; i < CTL_COUNT; ++i)
            if (l.key[size_t(i)].w > 0) p.keycap(c, l.key[size_t(i)], ctl_key(static_cast<Ctl>(i)));
    }

    // Switches: name lamp lit while on, lever up/down, grey when the vessel has no such part.
    auto switch_cell = [&](Ctl id, std::optional<bool> on, std::optional<bool> fitted) {
        const bool is_fitted = fitted.value_or(true);
        p.switch_lamp(c, face(id), l.lamp[at(id)], l.lever[at(id)], ctl_legend(id),
                      on.value_or(false) && is_fitted ? Lamp::Green : Lamp::Off, art);
        if (art || is_fitted) p.lever(c, l.lever[at(id)], on, is_fitted, art);
        if (!art && !is_fitted) {
            // Visual QA 2026-12-05: "NOT FITTED" was lettered across the toggle's knob, the words of neighbouring cells
            // nearly touching. Now a plate covers the toggle and carries NOT / FITTED on two lines inside the cell.
            // AP-24: the full veil left the name lamp's legend dark grey on dark grey; a light one keeps it readable
            // (the NOT FITTED plate says why the switch does nothing).
            c.rounded_rect(face(id), float(.4 * u), Color{20, 22, 24, 84});
            const Rect lever = l.lever[at(id)];
            const Rect plate = Rect::f(face(id).x + .5 * u, lever.y, face(id).w - u, lever.h);
            c.rounded_rect(plate, float(.5 * u), p.key_fill());
            c.layout_box({Canvas::LayoutBox::Cover, plate, {}, {}, ""});
            const double room = plate.w - .8 * u;
            // a pixel skin's rows are whole glyph rows apart (5 px and a gap)
            const double gap = std::max(std::min(1.9 * u, plate.h * .22), c.retro && c.retro->flat ? 7.0 : 0.0);
            p.text(c, "NOT", 1.3f, p.key_ink(), plate.centerx(), plate.centery() - gap / 2 - .1 * u, Anchor::Center, room);
            p.text(c, "FITTED", 1.3f, p.key_ink(), plate.centerx(), plate.centery() + gap / 2 + .1 * u, Anchor::Center, room);
        }
    };
    auto lamps_of = [&](std::initializer_list<Ctl> ids) {
        std::vector<std::pair<Rect, std::string>> out;
        for (Ctl id : ids) out.push_back({l.lamp[at(id)], ctl_legend(id)});
        return out;
    };
    {
        const LegendGroup group(p, c, lamps_of({Ctl::Sas, Ctl::Rcs, Ctl::Wheels}));
        switch_cell(Ctl::Sas, nav ? std::optional<bool>(nav->sas) : std::nullopt, true);
        switch_cell(Ctl::Rcs, nav ? std::optional<bool>(nav->rcs) : std::nullopt, true);
        const SwitchState st = k ? k->at(*switch_of(Ctl::Wheels)) : SwitchState{};
        switch_cell(Ctl::Wheels, st.on, st.fitted);
    }
    {
        const LegendGroup group(p, c, lamps_of({Ctl::Gear, Ctl::Lights, Ctl::Brakes, Ctl::Solar, Ctl::Antennas,
                                                Ctl::Radiators, Ctl::CargoBays, Ctl::Intakes}));
        for (Ctl id : {Ctl::Gear, Ctl::Lights, Ctl::Brakes, Ctl::Solar, Ctl::Antennas, Ctl::Radiators, Ctl::CargoBays,
                       Ctl::Intakes}) {
            const SwitchState st = k ? k->at(*switch_of(id)) : SwitchState{};
            switch_cell(id, st.on, st.fitted);
        }
    }

    // SAS modes: icon and legend; lit green on the active mode (white when SAS is off but that mode is set).
    for (int i = 0; i < 10; ++i) {
        const Ctl id = ctl_at(Ctl::Mode0, i);
        const Rect& r = face(id);
        const bool selected = nav && nav->sas_mode == SAS_MODES_HMI[i].name;
        const Lamp lit = selected ? (nav->sas ? Lamp::Green : Lamp::White) : Lamp::Off;
        p.sas_mode(c, r, i, SAS_MODES_HMI[i].legend, lit, art);
        if (!art && sas_mode_unavailable(i, s)) p.veil(c, r);
    }
    // Speed reference
    static const char* const speed_modes[3] = {"orbit", "surface", "target"};
    for (int i = 0; i < 3; ++i) {
        const Ctl id = ctl_at(Ctl::RefOrbit, i);
        p.choice(c, face(id), ctl_legend(id), nav && nav->speed_mode == speed_modes[i] ? Lamp::Green : Lamp::Off, art);
        if (!art && i == 2 && nav && !nav->target) p.veil(c, face(id));
    }
    p.readout(c, l.speed_readout, "88888.8",
              nav && nav->speed && std::isfinite(*nav->speed) ? fmt::str("%.1f", std::min(99999.9, std::fabs(*nav->speed))) : "",
              art);

    // Staging: the stage STAGE fires next, what it holds, ARM -> STAGE, guarded ABORT. KSP's current stage is the
    // last one activated (6 on the pad with stages 5..0), so the next is current - 1 and none at 0 (user, 2026-12-04:
    // the readout said 6 for a vessel whose next stage was 5).
    const std::optional<int> current = s.systems ? s.systems->current_stage : std::nullopt;
    p.readout(c, l.stage_readout, "88", current ? (*current > 0 ? std::to_string(std::min(*current - 1, 99)) : "--") : "--",
              art);  // K1-15 / SP-18: an unknown value reads "--", never an empty window
    if (!art) {
        const Rect& n = l.next_list;
        const double row = n.h / 3;
        std::vector<std::string> lines;
        if (!k || !k->next_known) lines.push_back("--");
        else if (k->next_stage.empty()) lines.push_back("NOTHING TO ACTIVATE");
        else
            for (size_t i = 0; i < k->next_stage.size(); ++i) {
                if (i == 2 && k->next_stage.size() > 3) {
                    lines.push_back(fmt::str("+ %d MORE", int(k->next_stage.size() - 2)));
                    break;
                }
                const auto& [title, count] = k->next_stage[i];
                lines.push_back(count > 1 ? fmt::str("%dx ", count) + title : title);
            }
        for (size_t i = 0; i < lines.size() && i < 3; ++i)
            p.text(c, lines[i], 1.5f, i == 0 ? p.ink() : p.dim_ink(), n.x, n.y + row * (i + .5), Anchor::MidLeft, n.w);
    }
    {
        const Rect& a = face(Ctl::Arm);
        const Rect plate = Rect::f(a.x + a.w * .18, a.y + a.h * .26, a.w * .64, a.h * .48);
        if (art) p.guard(c, a, false);
        p.lamp(c, plate, "ARM", armed ? Lamp::Amber : Lamp::Off, art);
    }
    if (!art) {
        p.text(c, armed ? fmt::str("ARMED  %.0f S", std::ceil(in->armed_left(now))) : "SAFE", 1.5f,
               armed ? p.ink() : p.dim_ink(), l.arm_lamp.centerx(), l.arm_lamp.centery(),
               Anchor::Center, l.arm_lamp.w);
    }
    const bool locked = k && k->stage_lock.value_or(false);
    p.lamp(c, face(Ctl::Stage), "STAGE", armed && !locked ? Lamp::White : Lamp::Off, art);
    if (!art && locked) {
        p.veil(c, face(Ctl::Stage));
        p.text(c, "STAGE LOCK", 1.5f, p.lamp_color(Lamp::Amber), face(Ctl::Stage).centerx(),
               face(Ctl::Stage).bottom() - 1.6 * u, Anchor::Center, face(Ctl::Stage).w);
    }
    const Lamp abort_lit = k && k->abort.value_or(false) ? Lamp::Red : Lamp::Off;
    p.lamp(c, face(Ctl::Abort), "ABORT", abort_lit, art);
    if (!art) paint_guarded(c, p, guard_rect(l, Ctl::Abort, u), "ABORT", abort_lit, in && in->cover_open(Ctl::Abort, now));

    // Recovery: deploy, the parachutes' states and KSP's own deployment safety.
    const bool chutes_known = k && k->chutes.has_value();
    const bool no_chutes = chutes_known && *k->chutes == 0;
    const unsigned states = k ? k->chute_states : 0;
    const bool open = states & ((1u << CHUTE_SEMI_DEPLOYED) | (1u << CHUTE_DEPLOYED));
    p.lamp(c, face(Ctl::Deploy), "DEPLOY", open ? Lamp::Green : Lamp::Off, art);
    if (!art && no_chutes) p.veil(c, face(Ctl::Deploy));
    static const char* const chute_legends[4] = {"STOWED", "ARMED", "OPEN", "CUT"};
    const bool chute_on[4] = {bool(states & (1u << CHUTE_STOWED)), bool(states & (1u << CHUTE_ARMED)), open,
                              bool(states & (1u << CHUTE_CUT))};
    const Lamp chute_lit[4] = {Lamp::White, Lamp::Amber, Lamp::Green, Lamp::Red};
    {
        // Bulb lamps (Steampunk): the 2x2 block becomes one column of four, so each legend gets the block's width
        // beside its bulb (SP-01: STOWED was lettered at 7 px in half of it). The lamps are indicators, not controls.
        std::array<Rect, 4> chute = l.chute_lamps;
        if (p.bulb_lamps()) {
            int x0 = chute[0].x, y0 = chute[0].y, x1 = chute[0].right(), y1 = chute[0].bottom();
            for (const Rect& r : chute)
                x0 = std::min(x0, r.x), y0 = std::min(y0, r.y), x1 = std::max(x1, r.right()), y1 = std::max(y1, r.bottom());
            const Rect block(x0, y0, x1 - x0, y1 - y0);
            const double gap = .25 * u, row = (block.h - 3 * gap) / 4;
            for (int i = 0; i < 4; ++i) chute[size_t(i)] = Rect::f(block.x, block.y + i * (row + gap), block.w, row);
        }
        std::vector<std::pair<Rect, std::string>> group_lamps;
        for (int i = 0; i < 4; ++i) group_lamps.push_back({chute[size_t(i)], chute_legends[i]});
        const LegendGroup group(p, c, group_lamps);
        for (int i = 0; i < 4; ++i) p.lamp(c, chute[size_t(i)], chute_legends[i], chute_on[i] ? chute_lit[i] : Lamp::Off, art);
    }
    p.lamp(c, face(Ctl::Cut), "CUT", Lamp::Off, art);
    if (!art) paint_guarded(c, p, guard_rect(l, Ctl::Cut, u), "CUT", Lamp::Off, in && in->cover_open(Ctl::Cut, now));
    static const char* const safety[3] = {"SAFE", "RISKY", "UNSAFE"};
    const Lamp safety_lit[3] = {Lamp::Green, Lamp::Amber, Lamp::Red};
    {
        std::vector<std::pair<Rect, std::string>> group_lamps;
        for (int i = 0; i < 3; ++i) group_lamps.push_back({l.safety_lamps[size_t(i)], safety[i]});
        const LegendGroup group(p, c, group_lamps);
        for (int i = 0; i < 3; ++i)
            p.lamp(c, l.safety_lamps[size_t(i)], safety[i], k && k->chute_safety == i ? safety_lit[i] : Lamp::Off,
                   art);
    }
    if (!art) {
        const std::string count = !chutes_known ? "PARACHUTES: NO DATA"
                                  : no_chutes   ? "NO PARACHUTES FITTED"
                                                : fmt::str("%d PARACHUTE%s", *k->chutes, *k->chutes == 1 ? "" : "S");
        const Rect& last = l.safety_lamps[0];
        p.text(c, count, 1.4f, p.dim_ink(), last.x, last.bottom() + 1.2 * u, Anchor::MidLeft, l.recovery.w - 2.4 * u);
    }

    // Action groups
    for (int i = 0; i < 10; ++i) {
        const Ctl id = ctl_at(Ctl::Group1, i);
        p.group_key(c, face(id), ctl_legend(id), k && k->groups[size_t(i)].value_or(false) ? Lamp::Green : Lamp::Off, art);
    }

    // Throttle, time warp, view
    const double throttle = nav ? nav->throttle : 0;
    p.bar(c, l.throttle_bar, throttle, art);
    p.readout(c, l.throttle_readout, "888", nav ? std::to_string(int(std::lround(throttle * 100))) : "--", art);
    const std::optional<double> warp = k ? k->warp_rate : std::nullopt;
    p.readout(c, l.warp_readout, "888888", warp ? fmt::str("%.0f", std::min(999999.0, *warp)) : "--", art);
    for (Ctl id : {Ctl::ThrottleFull, Ctl::ThrottleCut, Ctl::WarpDown, Ctl::WarpUp, Ctl::Map, Ctl::Quicksave})
        p.lamp(c, face(id), ctl_legend(id), Lamp::Off, art);
    p.lamp(c, face(Ctl::WarpStop), ctl_legend(Ctl::WarpStop), warp && *warp <= 1.0001 ? Lamp::Green : Lamp::Off, art);
    // "LOAD" over its F9 cap (R-027): "QUICK LOAD" did not fit the guard's plate; F5 keeps "QUICK SAVE".
    p.lamp(c, face(Ctl::Quickload), QUICKLOAD_LEGEND, Lamp::Off, art);
    if (!art)
        paint_guarded(c, p, guard_rect(l, Ctl::Quickload, u), QUICKLOAD_LEGEND, Lamp::Off,
                      in && in->cover_open(Ctl::Quickload, now));

    // Click feedback on top of everything
    if (in)
        for (int i = 0; i < CTL_COUNT; ++i) {
            const Ctl id = static_cast<Ctl>(i);
            const Rect& r = id == Ctl::Arm ? face(Ctl::Arm) : l.face[size_t(i)];
            p.feedback(c, r, in->feedback(id, now), now);
        }
}

// ============================================================================================ classic
Color ClassicCockpitPainter::ink() const { return theme::VALUE; }
Color ClassicCockpitPainter::dim_ink() const { return theme::LABEL; }

void ClassicCockpitPainter::frame(Canvas& c, const Rect& r, const std::string& title) {
    theme::panel(c, r);
    const Rect band = title.empty() ? Rect() : Rect::f(r.x, r.y, r.w, 1.0 * c.u + c.font(readable_units(2.0f)).height());
    Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band, title});
    text(c, title, 2.0f, theme::LABEL, r.x + 1.6 * c.u, r.y + 1.0 * c.u, Anchor::TopLeft, r.w - 3.2 * c.u);
}

float ClassicCockpitPainter::lamp_units(Canvas& c, const Rect& r, const std::string& legend) {
    return fitted_units(*this, c, legend, std::min(1.7f, float(r.h / c.u * .5)), r.w - .8 * c.u);
}

void ClassicCockpitPainter::lamp(Canvas& c, const Rect& r, const std::string& legend, Lamp lit, bool art) {
    Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, legend});
    const double u = c.u;
    const float rad = float(std::min(.9 * u, r.h * .3));
    float units = std::min(1.7f, float(r.h / u * .5));
    if (legend_units > 0) units = std::min(units, legend_units);
    if (art) {
        // D-007: on the main screen of two displays (no touch) a control is a status lamp, not a button: unlit, a
        // recessed well with a dim legend (no raised slate face); lit, the same lamp colour as a button.
        const bool indicator = c.main_of_two;
        c.rounded_rect(r, rad, indicator ? theme::BG : Color{38, 50, 68});
        text(c, legend, units, indicator ? theme::LABEL : Color{196, 208, 222}, r.centerx(), r.centery(), Anchor::Center,
             r.w - .8 * u);
        return;
    }
    if (lit == Lamp::Off) return;
    c.rounded_rect(r, rad, lamp_color(lit));
    text(c, legend, units, lit_ink(), r.centerx(), r.centery(), Anchor::Center, r.w - .8 * u);
}

}  // namespace ksphmi
