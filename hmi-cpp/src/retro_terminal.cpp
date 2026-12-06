#include "retro_terminal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <optional>
#include <vector>

#include "cockpitinput.hpp"
#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace term {
namespace {

std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}
int width(Canvas& c, const std::string& s, float size) {
    const Canvas::NoTracking untracked(c);
    return c.text_width(c.font(size), upper(s));
}
/// An axis-aligned stroke in the ramp (the guard is bypassed: `ink` is already a ramp step).
void rect(Canvas& c, double x, double y, double w, double h, Color ink) {
    if (w <= 0 || h <= 0) return;
    const Canvas::RetroRaw raw(c);
    c.fill_rect(float(std::lround(x)), float(std::lround(y)), float(std::max(1L, std::lround(w))),
                float(std::max(1L, std::lround(h))), ink);
}

struct Variants {
    std::vector<std::string> unlit, lit;
};
Variants variants(Kind kind, const std::string& l) {
    switch (kind) {
        case Kind::Radio: return {{"( ) " + l, l}, {"(*) " + l, ">" + l + "<"}};
        case Kind::Toggle: return {{"[ ] " + l, l}, {"[X] " + l, ">" + l + "<"}};
        case Kind::Status: return {{"- " + l, l}, {"* " + l, ">" + l + "<"}};
        default: return {{"[ " + l + " ]", "[" + l + "]", l}, {">[ " + l + " ]<", ">[" + l + "]<", ">" + l + "<"}};
    }
}

}  // namespace

int cell(Canvas& c, float size) { return std::max(1, width(c, "M", size)); }

Rect text(const Pen& p, const std::string& raw, float size, Color ink, double x, double y, Anchor anchor, double room) {
    Canvas& c = p.c;
    std::string value = raw;
    if (value.empty()) return Rect();
    const Canvas::NoTracking untracked(c);
    const int w = width(c, value, size);
    float fitted = size * float(std::min(1.0, std::max(1.0, room) / std::max(1, w)));
    for (const float least = fitted * .8f; fitted > least && width(c, value, fitted) > room;) fitted -= .05f;
    if (width(c, value, fitted) > room) {
        const std::string suffix = "...";
        if (width(c, suffix, fitted) > room) return Rect();
        while (!value.empty() && width(c, value + suffix, fitted) > room) {
            size_t end = value.size() - 1;
            while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) --end;
            value.resize(end);
        }
        value += suffix;
    }
    if (p.cover) {
        Rect at;
        {
            const Canvas::Measure measuring(c);
            at = c.text(value, fitted, ink, x, y, anchor);
        }
        const Rect plate = at.inflate(.9 * c.u, .3 * c.u);
        c.fill_rect(float(plate.x), float(plate.y), float(plate.w), float(plate.h), p.P.bg);
    }
    return c.text(value, fitted, ink, x, y, anchor);
}

void hrule(const Pen& p, double x0, double x1, double y, Color ink, char glyph, double pitch) {
    Canvas& c = p.c;
    if (pitch <= 0) pitch = cell(c, 2.2f);
    const int n = int((x1 - x0) / pitch);
    if (n <= 0) return;
    const double start = x0 + ((x1 - x0) - n * pitch) / 2, t = p.stroke();
    for (int i = 0; i < n; ++i) {
        const double x = start + i * pitch;
        switch (glyph) {
            case '=':
                rect(c, x + pitch * .2, y - .28 * c.u - t / 2, pitch * .6, t, ink);
                rect(c, x + pitch * .2, y + .28 * c.u - t / 2, pitch * .6, t, ink);
                break;
            case '.': rect(c, x + pitch * .5 - t * .75, y - t * .75, t * 1.5, t * 1.5, ink); break;
            case '/':
                c.line({float(x + pitch * .22), float(y + pitch * .55)}, {float(x + pitch * .78), float(y - pitch * .55)},
                       float(t), ink);
                break;
            default: rect(c, x + pitch * .2, y - t / 2, pitch * .6, t, ink); break;
        }
    }
}

void vrule(const Pen& p, double x, double y0, double y1, Color ink) {
    const double want = 2.2 * cell(p.c, 2.2f);
    const int n = std::max(1, int(std::lround((y1 - y0) / want)));
    const double pitch = (y1 - y0) / n, t = p.stroke();
    for (int i = 0; i < n; ++i) rect(p.c, x - t / 2, y0 + (i + .19) * pitch, t, pitch * .62, ink);
}

void frame(const Pen& p, const Rect& r, const std::string& title) {
    Canvas& c = p.c;
    const double u = c.u;
    if (r.w <= 0 || r.h <= 0) return;
    const double top = title.empty() ? r.y : r.y + TITLE_Y * u, bottom = r.bottom(), x0 = r.x, x1 = r.right();
    const int cw = cell(c, 2.2f);
    const double t = p.stroke();
    // The title's span on the top rule: "[ TITLE ]" from two cells in.
    const float size = 2.6f;
    const int tc = cell(c, size);
    const double bx = x0 + 2.0 * u, tx = bx + 2 * tc, room = r.w - 4.0 * u - 4 * tc;
    Rect at;
    if (!title.empty()) {
        const Canvas::Measure measuring(c);
        at = text(p, title, size, p.P.ink, tx, top, Anchor::MidLeft, room);
    }
    const double cut0 = title.empty() ? 1e18 : bx - .5 * tc, cut1 = title.empty() ? -1e18 : at.right() + 2.5 * tc;
    // "-" rules: one dash a cell, the cells shared out so both corners fall on the grid.
    const int n = std::max(2, int(std::lround((x1 - x0) / cw)));
    const double pitch = (x1 - x0) / n;
    for (int i = 1; i < n; ++i) {
        const double x = x0 + i * pitch;
        if (x < cut0 || x > cut1) rect(c, x - pitch * .3, top - t / 2, pitch * .6, t, p.P.dim);
        rect(c, x - pitch * .3, bottom - t / 2, pitch * .6, t, p.P.dim);
    }
    // "|" sides.
    const int m = std::max(1, int(std::lround((bottom - top) / (2.2 * cw))));
    const double vp = (bottom - top) / m;
    for (int j = 0; j < m; ++j) {
        const double y = top + (j + .5) * vp;
        if (m == 1 && vp < 2.4 * cw) break;  // a one-line strip: the corners are enough
        rect(c, x0 - t / 2, y - vp * .3, t, vp * .6, p.P.dim);
        rect(c, x1 - t / 2, y - vp * .3, t, vp * .6, p.P.dim);
    }
    // "+" corners.
    const double arm = std::max(3.0, pitch * .36);
    for (int corner = 0; corner < 4; ++corner) {
        const double x = corner & 1 ? x1 : x0, y = corner & 2 ? bottom : top;
        rect(c, x - arm, y - t / 2, 2 * arm, t, p.P.ink);
        rect(c, x - t / 2, y - arm, t, 2 * arm, p.P.ink);
    }
    if (title.empty()) {
        c.layout_box({Canvas::LayoutBox::Frame, r, {}, {}, ""});
        return;
    }
    const Rect band = Rect::f(r.x, r.y, r.w, 3.4 * u);
    const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, band, band, title});
    text(p, "[", size, p.P.ink, bx, top, Anchor::MidLeft, 2 * tc);
    const Rect drawn = text(p, title, size, p.P.ink, tx, top, Anchor::MidLeft, room);
    text(p, "]", size, p.P.ink, drawn.right() + tc, top, Anchor::MidLeft, 2 * tc);
}

float key_units(const Pen& p, const Rect& r, const std::string& label, float cap) {
    Canvas& c = p.c;
    float size = std::min(3.0f, float(r.h / c.u * .62));
    if (cap > 0) size = std::min(size, cap);
    const double room = r.w - 1.0 * c.u;
    float fitted = size * float(std::min(1.0, std::max(1.0, room) / std::max(1, width(c, label, size))));
    for (const float least = fitted * .8f; fitted > least && width(c, label, fitted) > room;) fitted -= .05f;
    return fitted;
}

void corners(const Pen& p, const Rect& r, bool lit) {
    const double u = p.c.u;
    if (!lit || r.h < 5 * u || r.w < 5 * u) return;
    const double d = std::max(2.0, .2 * u), in = .35 * u;
    const Color ink = lit ? p.P.hot : p.P.dim;
    for (int corner = 0; corner < 4; ++corner) {
        const double x = corner & 1 ? r.right() - in - d : r.x + in, y = corner & 2 ? r.bottom() - in - d : r.y + in;
        rect(p.c, x, y, d, d, ink);
    }
}

namespace {
/// `form` (a legend `l` in its dressing) centred on (cx, cy): the dressing and the legend as separate texts on the
/// same grid, so the legend is lettered whole and alone (tests and the flicker's rules look at legends).
void dressed(const Pen& p, const std::string& form, const std::string& l, float size, Color ink, double cx, double cy, double room) {
    Canvas& c = p.c;
    const size_t at = l.empty() ? std::string::npos : form.find(l);
    if (at == std::string::npos) {
        text(p, form, size, ink, cx, cy, Anchor::Center, room);
        return;
    }
    const std::string pre = form.substr(0, at), post = form.substr(at + l.size());
    const double total = width(c, form, size), x0 = cx - total / 2, wp = width(c, pre, size), wl = width(c, l, size);
    // The dressing goes down two characters at a time (a shared "( ) " run would be compared across panels as if
    // it were a caption); every piece sits on the legend's own grid.
    auto pieces = [&](const std::string& run, double x) {
        for (size_t i = 0; i < run.size(); i += 2) {
            const std::string piece = run.substr(i, 2);
            if (piece.find_first_not_of(' ') == std::string::npos) continue;
            text(p, piece, size, ink, x + width(c, run.substr(0, i), size), cy, Anchor::MidLeft, width(c, piece, size) + 1);
        }
    };
    pieces(pre, x0);
    text(p, l, size, ink, x0 + wp, cy, Anchor::MidLeft, std::max(1.0, room - wp - width(c, post, size)));
    pieces(post, x0 + wp + wl);
}
}  // namespace

void key(const Pen& p, const Rect& r, const std::string& label, Kind kind, bool lit, Mark mark, float size, bool strong) {
    Canvas& c = p.c;
    const double u = c.u;
    if (r.w <= 0 || r.h <= 0) return;
    const std::string& l = label;  // the canvas letters it in capitals
    const double room = r.w - .8 * u;
    const Variants v = variants(kind, l);
    // The dressing that fits a five-letter legend at the key's size (so a row of equal keys is dressed alike) and
    // this legend at no less than three quarters of it; an unlit command needs no room for its "> <".
    const std::vector<std::string>& forms = lit ? v.lit : v.unlit;
    const Variants canon = variants(kind, "MMMMM");
    const std::vector<std::string>& canon_forms = lit || kind != Kind::Command ? canon.lit : canon.unlit;
    const float least = std::max(std::min(size, 1.95f), size * .75f);
    size_t pick = forms.size() - 1;
    for (size_t i = 0; i < forms.size(); ++i)
        if ((l.size() > 5 || width(c, canon_forms[i], size) <= room) && width(c, forms[i], least) <= room) {
            pick = i;
            break;
        }
    while (size > least && width(c, forms[pick], size) > room) size -= .03f;
    if (!lit) {
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
        corners(p, r, false);
        if (!l.empty()) dressed(p, forms[pick], l, size, strong ? p.P.ink : p.P.dim, r.centerx(), r.centery(), room);
        return;
    }
    c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), p.P.bg);
    c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});  // the lit face hides the unlit legend
    const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, label});
    if (l.empty()) {  // a bare cell (the caller draws its own symbol): a HOT cursor rule under it
        rect(c, r.x + r.w * .25, r.bottom() - .6 * u, r.w * .5, p.stroke(), p.P.hot);
        return;
    }
    const std::string shown = forms[pick];
    const double tw = std::min(room, double(width(c, shown, size))), half = .62 * size * u;
    if (mark != Mark::None) {
        const double side = std::min(1.3 * u, r.h * .4);
        if (tw + 2 * (side + .6 * u) <= room)
            theme::caution_mark(c, r.centerx() - tw / 2 - side - .5 * u, r.centery(), side, mark == Mark::Warning, p.P.hot);
        // Double rules over and under the legend; a warning's blink at 1 Hz.
        if (!(mark == Mark::Warning && std::fmod(p.now, 1.0) >= .5) && r.h >= 2 * half + 1.6 * u) {
            const double x0 = std::max(double(r.x) + .3 * u, r.centerx() - tw / 2 - 2.2 * u),
                         x1 = std::min(double(r.right()) - .3 * u, r.centerx() + tw / 2 + 2.2 * u);
            hrule(p, x0, x1, r.centery() - half - .35 * u, p.P.hot, '=');
            hrule(p, x0, x1, r.centery() + half + .35 * u, p.P.hot, '=');
        }
    } else if (kind == Kind::Command && r.h >= 2 * half + .8 * u) {  // the cursor rule under a lit command
        rect(c, r.centerx() - tw / 2, r.centery() + half, tw, std::max(2.0, .2 * u), p.P.hot);
    }
    dressed(p, shown, l, size, p.P.hot, r.centerx(), r.centery(), room);
}

void bar(const Pen& p, const Rect& r, double fraction, Color ink, bool art) {
    Canvas& c = p.c;
    const double u = c.u;
    if (r.w < 4 * u || r.h <= 0) return;
    const double bw = .7 * u, inner = r.w - 2 * bw;
    const int n = std::clamp(int(inner / (1.45 * u)), 6, 40);
    const double cw = inner / n, cy = r.centery(), half = std::min(r.h * .42, 1.3 * u);
    if (art) {
        const float w = std::max(1.0f, float(.16 * u));
        for (int side = 0; side < 2; ++side) {
            const float x = float(side ? r.right() - .2 * u : r.x + .2 * u), dir = side ? -1.0f : 1.0f;
            c.polyline({{x + dir * float(.5 * u), float(cy - half)}, {x, float(cy - half)}, {x, float(cy + half)},
                        {x + dir * float(.5 * u), float(cy + half)}}, false, w, p.P.ink);
        }
        const double d = std::max(2.0, .2 * u);
        for (int i = 0; i < n; ++i) rect(c, r.x + bw + (i + .5) * cw - d / 2, cy + half - d, d, d, p.P.dim);
        return;
    }
    const int lit = int(std::lround(std::clamp(fraction, 0.0, 1.0) * n));
    if (lit <= 0) return;
    // "#" per filled cell: two uprights each, the two cross strokes run through the whole filled run.
    const double t = std::max(1.0, std::floor(.14 * u + .5)), x0 = r.x + bw, run = lit * cw;
    c.fill_rect(float(x0), float(cy - half), float(run), float(2 * half), p.P.bg);
    rect(c, x0 + cw * .12, cy - half * .38 - t / 2, run - cw * .24, t, ink);
    rect(c, x0 + cw * .12, cy + half * .38 - t / 2, run - cw * .24, t, ink);
    for (int i = 0; i < lit; ++i) {
        const double x = x0 + i * cw;
        rect(c, x + cw * .32 - t / 2, cy - half, t, 2 * half, ink);
        rect(c, x + cw * .68 - t / 2, cy - half, t, 2 * half, ink);
    }
}

void metric_art(const Pen& p, const Rect& r, const std::string& label) {
    Canvas& c = p.c;
    const double u = c.u;
    const Rect title = Rect::f(r.x, r.y, r.w, 3.0 * u);
    Rect at;
    {
        const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, r, title, title, label});
        at = text(p, label, 2.4f, p.P.dim, r.x + 1.0 * u, r.y + 1.6 * u, Anchor::MidLeft, r.w - 1.6 * u);
    }
    // "CAPTION ........": the leader runs to the tile's right edge.
    const int cw = cell(c, 2.4f);
    const double x0 = r.x + 1.0 * u + std::ceil((at.right() + .6 * cw - (r.x + 1.0 * u)) / cw) * cw;  // on the caption's grid
    const int n = int((r.right() - .3 * u - x0) / cw);
    if (n > 0) hrule(p, x0, x0 + n * cw, r.y + 2.3 * u, p.P.dim, '.', cw);
}

void alert_rules(const Pen& p, const Rect& r, bool warning) {
    const double u = p.c.u;
    if (warning && std::fmod(p.now, 1.0) >= .5) return;
    hrule(p, r.x + .6 * u, r.right() - .3 * u, r.bottom() - .6 * u, p.P.hot, '=');
}

void leader(const Pen& p, const Rect& r) {
    hrule(p, r.x, r.right(), r.bottom() - .45 * p.c.u, p.P.dim, '.');
}

void cursor(const Pen& p, double x, double y, double w, double h, Color ink, bool blink) {
    if (blink && std::fmod(p.now, .5) >= .25) return;
    const double t = p.stroke();
    rect(p.c, x, y, w, t, ink), rect(p.c, x, y + h - t, w, t, ink);
    rect(p.c, x, y, t, h, ink), rect(p.c, x + w - t, y, t, h, ink);
}

// ============================================================================================ the cockpit panel
namespace {
size_t at(Ctl c) { return static_cast<size_t>(c); }

/// The largest size up to `cap` at which every string fits `room`.
float fit_units(Canvas& c, std::initializer_list<std::string> all, float cap, double room) {
    float size = cap;
    for (const std::string& s : all) {
        const int w = width(c, s, cap);
        if (w > room) size = std::min(size, cap * float(room / w));
    }
    for (const std::string& s : all)
        while (size > .6f && width(c, s, size) > room) size -= .03f;
    return size;
}
}  // namespace

void paint_cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& v, CockpitPainter& painter,
                   const RetroPalette& P) {
    const CockpitLayout l = cockpit_layout(c);
    const double u = c.u;
    const Cockpit* k = s.cockpit ? &*s.cockpit : nullptr;
    const Navigation* nav = s.nav ? &*s.nav : nullptr;
    const CockpitInput* in = art ? nullptr : v.input;
    const double now = v.now;
    const bool armed = in && in->armed(now);
    const Pen p{c, P, now, false};
    auto face = [&](Ctl id) -> const Rect& { return l.face[at(id)]; };
    const int cw = cell(c, 2.4f);

    paint_ribbon(c, art, FlightScene::Cockpit, painter);
    if (art) {
        frame(p, l.attitude, "ATTITUDE CONTROL");
        frame(p, l.staging, "STAGING & ABORT");
        frame(p, l.recovery, "RECOVERY");
        frame(p, l.systems, "SYSTEMS");
        frame(p, l.groups, "ACTION GROUPS");
        frame(p, l.strip, "THROTTLE  \xC2\xB7  TIME WARP  \xC2\xB7  VIEW");
        for (const auto& cap : l.captions)
            painter.text(c, cap.text, cap.units, cap.ribbon ? painter.key_ink() : painter.ink(), cap.x, cap.y, cap.anchor);
        for (int i = 0; i < CTL_COUNT; ++i)
            if (l.key[size_t(i)].w > 0) painter.keycap(c, l.key[size_t(i)], ctl_key(static_cast<Ctl>(i)));
    }

    // A legend lettered in a control's face (its Key box owns it, so it never flickers).
    auto legend = [&](const Rect& r, const std::string& name, const std::string& shown, float size, Color ink, double x,
                      double y, Anchor a, double room) {
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, name});
        return text(p, shown, size, ink, x, y, a, room);
    };

    // ---- switches: "SAS ........ [ON ]" in a wide cell, the name over its state in a narrow one.
    auto toggle = [&](Ctl id, std::optional<bool> on, std::optional<bool> fitted, float size) {
        const Rect& r = face(id);
        if (r.w <= 0) return;
        const std::string name = ctl_legend(id);
        const bool wide = r.w >= 21 * u;
        const int sc = cell(c, size);
        const double pad = 1.2 * u, state_w = 5 * sc;
        if (art) {
            corners(p, r, false);
            if (wide) {
                const Rect n = legend(r, name, name, size, P.ink, r.x + pad, r.centery(), Anchor::MidLeft, r.w - 2 * pad - state_w - 2 * sc);
                hrule(p, n.right() + sc, r.right() - pad - state_w - sc * .5, r.centery() + .32 * size * u, P.dim, '.', sc);
            } else {
                legend(r, name, name, size, P.ink, r.centerx(), r.y + r.h * .34, Anchor::Center, r.w - .6 * u);
            }
            return;
        }
        const bool is_fitted = fitted.value_or(true);
        const std::string state = !is_fitted ? "[N/A]" : !on ? "[ ? ]" : *on ? "[ON ]" : "[OFF]";
        const Color ink = !is_fitted || !on ? P.dim : *on ? P.hot : P.ink;
        if (wide) legend(r, name, state, size, ink, r.right() - pad, r.centery(), Anchor::MidRight, state_w + sc);
        else legend(r, name, state, size, ink, r.centerx(), r.y + r.h * .68, Anchor::Center, r.w - .4 * u);
    };
    {
        const float size = fit_units(c, {ctl_legend(Ctl::Wheels)}, 2.6f, face(Ctl::Wheels).w - 2.4 * u - 8 * cell(c, 2.6f));
        toggle(Ctl::Sas, nav ? std::optional<bool>(nav->sas) : std::nullopt, true, size);
        toggle(Ctl::Rcs, nav ? std::optional<bool>(nav->rcs) : std::nullopt, true, size);
        const SwitchState st = k ? k->at(*switch_of(Ctl::Wheels)) : SwitchState{};
        toggle(Ctl::Wheels, st.on, st.fitted, face(Ctl::Wheels).w >= 21 * u ? size : fit_units(c, {ctl_legend(Ctl::Wheels)}, 2.2f, face(Ctl::Wheels).w - .8 * u));
    }
    {
        const std::array<Ctl, 8> ids = {Ctl::Gear, Ctl::Lights, Ctl::Brakes, Ctl::Solar, Ctl::Antennas, Ctl::Radiators,
                                        Ctl::CargoBays, Ctl::Intakes};
        float size = 2.2f;
        for (Ctl id : ids)
            if (face(id).w > 0) size = std::min(size, fit_units(c, {ctl_legend(id), "[OFF]"}, 2.2f, face(id).w - .8 * u));
        for (Ctl id : ids) {
            const SwitchState st = k ? k->at(*switch_of(id)) : SwitchState{};
            toggle(id, st.on, st.fitted, size);
        }
    }

    // ---- choice lists: "( ) HOLD   (*) PRO"; "(-)" when the mode cannot be used now.
    auto radio = [&](const Rect& r, const std::string& name, bool selected, bool strong, bool unavailable, float size) {
        if (r.w <= 0) return;
        const double room = r.w - .6 * u;
        if (art) {
            corners(p, r, false);
            legend(r, name, "( ) " + name, size, P.dim, r.centerx(), r.centery(), Anchor::Center, room);
            return;
        }
        if (!selected && !unavailable) return;
        c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), P.bg);
        c.layout_box({Canvas::LayoutBox::Cover, r, {}, {}, ""});
        const std::string shown = std::string(selected ? "(*) " : "(-) ") + name;
        const Rect t = legend(r, name, shown, size, selected ? (strong ? P.hot : P.value) : P.dim, r.centerx(), r.centery(),
                              Anchor::Center, room);
        if (selected && strong) rect(c, t.x, r.centery() + .62 * size * u, t.w, std::max(2.0, .2 * u), P.hot);
    };
    {
        float size = 2.6f;
        for (int i = 0; i < 10; ++i) {
            const Rect& r = face(ctl_at(Ctl::Mode0, i));
            if (r.w > 0) size = std::min(size, fit_units(c, {std::string("(*) ") + SAS_MODES_HMI[i].legend}, std::min(2.6f, float(r.h / u * .6)), r.w - .8 * u));
        }
        for (int i = 0; i < 10; ++i) {
            const bool selected = nav && nav->sas_mode == SAS_MODES_HMI[i].name;
            radio(face(ctl_at(Ctl::Mode0, i)), SAS_MODES_HMI[i].legend, selected, nav && nav->sas, !art && sas_mode_unavailable(i, s), size);
        }
        static const char* const speed_modes[3] = {"orbit", "surface", "target"};
        float ref = 2.6f;
        for (int i = 0; i < 3; ++i) {
            const Ctl id = ctl_at(Ctl::RefOrbit, i);
            if (face(id).w > 0) ref = std::min(ref, fit_units(c, {std::string("(*) ") + ctl_legend(id)}, std::min(2.6f, float(face(id).h / u * .6)), face(id).w - .8 * u));
        }
        for (int i = 0; i < 3; ++i) {
            const Ctl id = ctl_at(Ctl::RefOrbit, i);
            radio(face(id), ctl_legend(id), nav && nav->speed_mode == speed_modes[i], true, !art && i == 2 && nav && !nav->target, ref);
        }
    }

    // ---- readouts: a dot leader (art) up to the value (live).
    auto readout = [&](const Rect& r, const std::string& value) {
        if (r.w <= 0) return;
        if (art) leader(p, r);
        else painter.text(c, value, float(r.h / u * .6), P.value, r.right() - .8 * u, r.centery() - .2 * u, Anchor::MidRight, r.w - 1.6 * u);
    };
    readout(l.speed_readout, nav && nav->speed && std::isfinite(*nav->speed) ? fmt::str("%.1f", std::min(99999.9, std::fabs(*nav->speed))) : "");
    const std::optional<int> current = s.systems ? s.systems->current_stage : std::nullopt;
    readout(l.stage_readout, current ? (*current > 0 ? std::to_string(std::min(*current - 1, 99)) : "--") : "--");

    // ---- staging: the next stage's parts as a console listing.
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
        const double mark = 2.0 * cell(c, readable_units(1.5f));
        for (size_t i = 0; i < lines.size() && i < 3; ++i) {
            painter.text(c, i == 0 ? ">" : "-", 1.5f, i == 0 ? P.hot : P.dim, n.x, n.y + row * (i + .5), Anchor::MidLeft, mark);
            painter.text(c, lines[i], 1.5f, i == 0 ? P.ink : P.dim, n.x + mark, n.y + row * (i + .5), Anchor::MidLeft, n.w - mark);
        }
    }

    // ---- guards: a hatch-of-slashes rule over and under the word and its lock state.
    auto slashes = [&](const Rect& r, Color ink) {
        const double pitch = std::max(6.0, double(cw) * .8), in = .5 * u, rise = pitch * .55 + 1;
        hrule(p, r.x + in, r.right() - in, r.y + in + rise, ink, '/', pitch);
        hrule(p, r.x + in, r.right() - in, r.bottom() - in - rise, ink, '/', pitch);
    };
    auto guarded = [&](Ctl id, const std::string& word, bool active) {
        const Rect& r = face(id);
        if (r.w <= 0) return;
        if (art) {
            corners(p, r, false);
            slashes(r, P.ink);
            return;
        }
        const bool open = in && in->cover_open(id, now);
        const double room = r.w - 1.2 * u, band = std::max(6.0, double(cw) * .8) * 1.1 + 1.0 * u;
        const double top = r.y + band, h = r.h - 2 * band;
        const bool two = h >= 5.2 * u;
        const float big = fit_units(c, {word}, std::min(3.0f, float(h / u * (two ? .42 : .7))), room);
        const std::vector<std::string> states = active ? std::vector<std::string>{"!! ACTIVE !!", "ACTIVE"}
                                                : open ? std::vector<std::string>{"[ARMED] > CONFIRM", "> CONFIRM", "CONFIRM"}
                                                       : std::vector<std::string>{"[LOCKED]", "LOCKED"};
        const float small = std::min(big, 2.2f);
        std::string state = states.back();
        for (const std::string& st : states)
            if (width(c, st, small) <= room) {
                state = st;
                break;
            }
        const Color ink = open || active ? P.hot : P.ink;
        if (two) {
            legend(r, word, word, big, ink, r.centerx(), top + h * .3, Anchor::Center, room);
            if (!(active && std::fmod(now, 1.0) >= .5))
                legend(r, word, state, small, open || active ? P.hot : P.dim, r.centerx(), top + h * .74, Anchor::Center, room);
        } else {  // a low cell: one line, "WORD [LOCKED]" when it fits
            const std::string line = word + " " + state;
            legend(r, word, width(c, line, big) <= room ? line : open ? "> " + word : word, big, ink, r.centerx(), r.centery(), Anchor::Center, room);
        }
        if (open) {
            corners(p, r, true);
            slashes(r, P.hot);
        }
    };
    {  // ARM: the guard's rule round "[ ARM ]"; lit (a caution) while the window is open
        const Rect& a = face(Ctl::Arm);
        if (art) slashes(a, P.ink);
        const Rect plate = Rect::f(a.x + .4 * u, a.y + a.h * .26, a.w - .8 * u, a.h * .48);
        const float size = key_units(p, plate, "ARM", 2.6f);
        if (art) key(p, plate, "ARM", Kind::Command, false, Mark::None, size);
        else if (armed) key(p, plate, "ARM", Kind::Command, true, Mark::None, size);
        if (!art)
            painter.text(c, armed ? fmt::str("ARMED  %.0f S", std::ceil(in->armed_left(now))) : "SAFE", 1.5f,
                         armed ? P.hot : P.dim, l.arm_lamp.centerx(), l.arm_lamp.centery(), Anchor::Center, l.arm_lamp.w);
    }
    auto command = [&](Ctl id, const std::string& word, bool lit, Mark mark = Mark::None, float cap = 2.8f) {
        const Rect& r = face(id);
        if (r.w <= 0) return;
        const float size = key_units(p, r, word, cap);
        if (art) key(p, r, word, Kind::Command, false, Mark::None, size);
        else if (lit) key(p, r, word, Kind::Command, true, mark, size);
    };
    const bool locked = k && k->stage_lock.value_or(false);
    command(Ctl::Stage, "STAGE", armed && !locked);
    if (!art && armed && !locked) {  // the prompt waits: a block cursor after the command
        const Rect& r = face(Ctl::Stage);
        cursor(p, r.centerx() - .6 * u, r.bottom() - 2.6 * u, 1.2 * u, 1.8 * u, P.hot);
    }
    if (!art && locked) {
        painter.veil(c, face(Ctl::Stage));
        painter.text(c, "STAGE LOCK", 1.5f, P.hot, face(Ctl::Stage).centerx(), face(Ctl::Stage).bottom() - 1.6 * u,
                     Anchor::Center, face(Ctl::Stage).w);
    }
    guarded(Ctl::Abort, "ABORT", k && k->abort.value_or(false));

    // ---- recovery
    const bool chutes_known = k && k->chutes.has_value();
    const bool no_chutes = chutes_known && *k->chutes == 0;
    const unsigned states = k ? k->chute_states : 0;
    const bool open = states & ((1u << CHUTE_SEMI_DEPLOYED) | (1u << CHUTE_DEPLOYED));
    command(Ctl::Deploy, "DEPLOY", open);
    if (!art && no_chutes) painter.veil(c, face(Ctl::Deploy));
    auto status_row = [&](const std::array<Rect, 4>& cells, int n, const char* const* words, const bool* on, const Mark* marks) {
        float size = 2.4f;
        for (int i = 0; i < n; ++i)
            if (cells[size_t(i)].w > 0)
                size = std::min(size, fit_units(c, {std::string("* ") + words[i]}, std::min(2.4f, float(cells[size_t(i)].h / u * .6)),
                                                cells[size_t(i)].w - .8 * u));
        for (int i = 0; i < n; ++i) {
            if (art) key(p, cells[size_t(i)], words[i], Kind::Status, false, Mark::None, size);
            else if (on[i]) key(p, cells[size_t(i)], words[i], Kind::Status, true, marks[i], size);
        }
    };
    {
        static const char* const words[4] = {"STOWED", "ARMED", "OPEN", "CUT"};
        const bool on[4] = {bool(states & (1u << CHUTE_STOWED)), bool(states & (1u << CHUTE_ARMED)), open,
                            bool(states & (1u << CHUTE_CUT))};
        const Mark marks[4] = {Mark::None, Mark::None, Mark::None, Mark::None};
        status_row(l.chute_lamps, 4, words, on, marks);
    }
    guarded(Ctl::Cut, "CUT", false);
    {
        static const char* const words[3] = {"SAFE", "RISKY", "UNSAFE"};
        const bool on[3] = {k && k->chute_safety == 0, k && k->chute_safety == 1, k && k->chute_safety == 2};
        const Mark marks[3] = {Mark::None, Mark::Caution, Mark::Warning};
        std::array<Rect, 4> cells{};
        for (int i = 0; i < 3; ++i) cells[size_t(i)] = l.safety_lamps[size_t(i)];
        status_row(cells, 3, words, on, marks);
    }
    if (!art) {
        const std::string count = !chutes_known ? "PARACHUTES: NO DATA"
                                  : no_chutes   ? "NO PARACHUTES FITTED"
                                                : fmt::str("PARACHUTES = %d", *k->chutes);
        const Rect& last = l.safety_lamps[0];
        painter.text(c, count, 1.4f, P.dim, last.x, last.bottom() + 1.2 * u, Anchor::MidLeft, l.recovery.w - 2.4 * u);
    }

    // ---- action groups: "AG01" over "[*]" / "[ ]".
    {
        const Rect& first = face(Ctl::Group1);
        const bool stacked = first.h >= 6.5 * u;
        const float size = fit_units(c, {stacked ? "AG10" : "AG10 [*]"}, 2.4f, first.w - .6 * u);
        for (int i = 0; i < 10; ++i) {
            const Ctl id = ctl_at(Ctl::Group1, i);
            const Rect& r = face(id);
            if (r.w <= 0) continue;
            const std::string name = ctl_legend(id), tag = fmt::str("AG%02d", i + 1);
            const std::optional<bool> on = k ? k->groups[size_t(i)] : std::nullopt;
            if (stacked) {
                if (art) {
                    corners(p, r, false);
                    legend(r, name, tag, size, P.ink, r.centerx(), r.y + r.h * .34, Anchor::Center, r.w - .4 * u);
                } else {
                    legend(r, name, !on ? "[?]" : *on ? "[*]" : "[ ]", size, on && *on ? P.hot : P.dim, r.centerx(), r.y + r.h * .66,
                           Anchor::Center, r.w - .4 * u);
                }
            } else if (!art) {
                legend(r, name, tag + (!on ? " [?]" : *on ? " [*]" : " [ ]"), size, on && *on ? P.hot : P.dim, r.centerx(), r.centery(),
                       Anchor::Center, r.w - .4 * u);
            }
        }
    }

    // ---- throttle, time warp, view
    const double throttle = nav ? nav->throttle : 0;
    bar(p, l.throttle_bar, throttle, P.value, art);
    readout(l.throttle_readout, nav ? std::to_string(int(std::lround(throttle * 100))) : "--");
    const std::optional<double> warp = k ? k->warp_rate : std::nullopt;
    readout(l.warp_readout, warp ? fmt::str("%.0f", std::min(999999.0, *warp)) : "--");
    for (Ctl id : {Ctl::ThrottleFull, Ctl::ThrottleCut, Ctl::WarpDown, Ctl::WarpUp, Ctl::Map, Ctl::Quicksave})
        command(id, ctl_legend(id), false);
    command(Ctl::WarpStop, ctl_legend(Ctl::WarpStop), warp && *warp <= 1.0001);
    guarded(Ctl::Quickload, QUICKLOAD_LEGEND, false);

    // ---- click feedback: the cell's corners light and a cursor rule runs under it; a refusal blinks slashes.
    if (in)
        for (int i = 0; i < CTL_COUNT; ++i) {
            const Ctl id = static_cast<Ctl>(i);
            const CockpitInput::Feedback f = in->feedback(id, now);
            const Rect& r = l.face[size_t(i)];
            if (f == CockpitInput::Feedback::None || r.w <= 0) continue;
            if (f == CockpitInput::Feedback::Rejected) {
                if (std::fmod(now, .4) < .25) {
                    hrule(p, r.x, r.right(), r.y + .2 * u, P.hot, '/', std::max(6.0, cw * .8));
                    hrule(p, r.x, r.right(), r.bottom() - .2 * u, P.hot, '/', std::max(6.0, cw * .8));
                }
                continue;
            }
            rect(c, r.x + .3 * u, r.bottom() - .3 * u, r.w - .6 * u, std::max(2.0, .2 * u), P.value);
            rect(c, r.x + .3 * u, r.y + .1 * u, r.w - .6 * u, std::max(2.0, .2 * u), P.value);
        }
}

}  // namespace term

// ============================================================================================ the shared painter's hooks
bool RetroPainter::cockpit(Canvas& c, bool art, const Snapshot& s, const CockpitView& view) {
    if (!terminal()) return false;
    term::paint_cockpit(c, art, s, view, *this, pal_);
    return true;
}

// MechJeb's module list as a text menu: "- TITLE ......" with its one-line summary; a working module's marker
// becomes "*" (running) or ">" (flying the ship) in HOT with the word in brackets at the row's end.
bool RetroPainter::module_row(Canvas& c, const Rect& face, const std::string& legend, const std::string& title,
                              const std::string& summary, bool home, bool shown, int run, bool art) {
    if (!terminal()) return false;
    const term::Pen p{c, pal_, now_, false};
    const double u = c.u;
    const char* const word = run == 2 ? "[FLYING]" : "[RUNNING]";
    if (!home) {  // the menu column: a radio item, the page shown selected
        const float size = term::key_units(p, face, legend, 2.6f);
        if (art) term::key(p, face, legend, term::Kind::Radio, false, term::Mark::None, size);
        else if (shown) term::key(p, face, legend, term::Kind::Radio, true, term::Mark::None, size);
        if (!art && run) {
            const Canvas::Owned own(c, {Canvas::LayoutBox::Key, face, {}, {}, legend});
            term::text(p, run == 2 ? ">" : "*", 2.2f, pal_.hot, face.x + .4 * u, face.centery(), Anchor::MidLeft, 2 * u);
        }
        return true;
    }
    const double mx = face.x + 1.2 * u, tx = face.x + 4.2 * u, room = face.w * .62, ty = face.y + face.h * .36;
    if (art) {
        term::text(p, "-", 3.0f, pal_.dim, mx, ty, Anchor::MidLeft, 2.4 * u);
        const Rect t = term::text(p, title, 3.0f, pal_.ink, tx, ty, Anchor::MidLeft, room);
        const int cw = term::cell(c, 3.0f);
        term::hrule(p, t.right() + cw, face.right() - 14 * u, ty + .9 * u, pal_.dim, '.', cw);
        term::text(p, summary, readable_units(1.9f), pal_.dim, tx, face.y + face.h * .72, Anchor::MidLeft, room);
        return true;
    }
    if (run) {
        const Rect mark = Rect::f(mx - .3 * u, ty - 1.8 * u, 2.6 * u, 3.6 * u);
        c.fill_rect(float(mark.x), float(mark.y), float(mark.w), float(mark.h), pal_.bg);
        c.layout_box({Canvas::LayoutBox::Cover, mark, {}, {}, ""});
        term::text(p, run == 2 ? ">" : "*", 3.0f, pal_.hot, mx, ty, Anchor::MidLeft, 2.4 * u);
        term::text(p, word, 2.6f, pal_.hot, face.right() - 1.0 * u, ty, Anchor::MidRight, 12.5 * u);
    }
    return true;
}

bool RetroPainter::badge(Canvas& c, const Rect& r, const std::string& word, Lamp) {
    if (!terminal()) return false;
    const term::Pen p{c, pal_, now_, false};
    term::text(p, "[" + word + "]", readable_units(1.9f), pal_.hot, r.right(), r.centery(), Anchor::MidRight, r.w + c.u);
    return true;
}

bool RetroPainter::meter(Canvas& c, const Rect& r, double fraction) {
    if (!terminal()) return false;
    const term::Pen p{c, pal_, now_, false};
    term::bar(p, r, fraction, pal_.value, true);
    term::bar(p, r, fraction, pal_.value, false);
    return true;
}

// ============================================================================================ the touch chrome
namespace {

struct TerminalChrome : ChromePainter {
    static term::Pen pen(Canvas& c) { return term::Pen{c, retro_palette(RetroVariant::Terminal), 0, false}; }
    static Rect R(const Box& b) { return Rect(b.x, b.y, b.w, b.h); }

    // A console status line: "* LIVE | NO CAUTION | VESSEL  SITUATION" over a dashed rule.
    void status(Canvas& c, const Box& bar, const Box& link, const Box& caution, const Box& right, const TouchStatus& st,
                const ChromeStyle&) const override {
        const term::Pen p = pen(c);
        const RetroPalette& P = p.P;
        const double u = c.u;
        c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), P.bg);
        term::hrule(p, bar.x, bar.x + bar.w, bar.y + bar.h - 2, P.dim, '-');
        for (const Box* b : {&caution, &right}) {
            const Canvas::RetroRaw raw(c);
            c.fill_rect(float(b->x - std::max(3, bar.h / 12)), float(bar.y + bar.h * .25), p.stroke(), float(bar.h * .45), P.dim);
        }
        const float size = float(link.h * .62 / u);
        const int cw = term::cell(c, size);
        // Link: "* LIVE", a caution "! STALE 12S", a warning "!! LINK LOST"; then the source as "[SIMULATOR]".
        const bool good = st.link_level == Level::Normal;
        const std::string mark = good ? "* " : st.link_level == Level::Bad ? "!! " : "! ";
        double room = link.w - .3 * u;
        if (!st.source.empty()) {
            const std::string badge = "[" + st.source + "]";
            const double bw = std::min(room * .55, double(c.text_width(c.font(size * .8f), badge)) + cw * .5);
            term::text(p, badge, size * .8f, P.hot, link.x + link.w, link.y + link.h / 2.0, Anchor::MidRight, bw);
            room -= bw + cw * .5;
        }
        term::text(p, mark + st.link, size, good ? P.value : P.hot, link.x + .3 * u, link.y + link.h / 2.0, Anchor::MidLeft, room);
        // Caution: "! PE ATMO !" between double rules (a warning "!! ... !!"); none: "NO CAUTION" in DIM.
        const double ccx = caution.x + caution.w / 2.0, ccy = caution.y + caution.h / 2.0;
        if (!st.caution.empty()) {
            const std::string bang = st.caution_red ? "!!" : "!";
            term::hrule(p, caution.x + cw * .5, caution.x + caution.w - cw * .5, caution.y + .35 * u, P.hot, '=');
            term::hrule(p, caution.x + cw * .5, caution.x + caution.w - cw * .5, caution.y + caution.h - .35 * u, P.hot, '=');
            term::text(p, bang + " " + st.caution + " " + bang, size * .9f, P.hot, ccx, ccy, Anchor::Center, caution.w - cw);
        } else {
            term::text(p, "NO CAUTION", size * .9f, P.dim, ccx, ccy, Anchor::Center, caution.w - cw);
        }
        // Right: the main screen's contract popup as a prompt line with its "[ OK ]", else the vessel.
        if (!st.notice.empty()) {
            const std::string ok = "[ OK ]";
            const double ow = c.text_width(c.font(size * .8f), ok) + cw * .5;
            term::text(p, ok, size * .8f, P.hot, right.x + right.w, right.y + right.h / 2.0, Anchor::MidRight, ow);
            term::text(p, "> " + st.notice, size * .8f, st.notice_bad ? P.hot : P.value, right.x + cw * .4, right.y + right.h / 2.0,
                       Anchor::MidLeft, right.w - ow - cw * 1.2);
        } else if (!st.vessel.empty()) {
            term::text(p, st.vessel, size * .85f, P.dim, right.x + cw * .4, right.y + right.h / 2.0, Anchor::MidLeft, right.w - cw * .6);
        }
    }

    /// One cell of the function-key bar: the small "F1 PREV" tag over its legend; the shown one in HOT.
    static void fkey(const term::Pen& p, const Rect& r, const std::string& tag, const std::string& name, const std::string& shown,
                     bool lit) {
        Canvas& c = p.c;
        const double u = c.u;
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, name});
        const float small = float(std::max(1.95, r.h * .17 / u));
        term::text(p, tag, small, lit ? p.P.value : p.P.dim, r.x + .6 * u, r.y + r.h * .2, Anchor::MidLeft, r.w - 1.0 * u);
        float size = float(r.h * .34 / u);
        const std::string dressed = lit ? ">" + shown + "<" : shown;
        for (int i = 0; i < 8 && c.text_width(c.font(size), dressed) > r.w * .92; ++i) size *= .9f;
        const Rect t = term::text(p, dressed, size, lit ? p.P.hot : p.P.ink, r.centerx(), r.y + r.h * .6, Anchor::Center, r.w - .6 * u);
        if (lit) {
            const Canvas::RetroRaw raw(c);
            c.fill_rect(float(t.x), float(r.y + r.h * .6 + .62 * size * u), float(t.w), std::max(2.0f, float(.2 * u)), p.P.hot);
        }
    }

    // A function-key bar: "F1 <<  F2 INSTRUMENTS  F3 >>  F4 COCKPIT  F5 MECHJEB", the cells parted by "|".
    void strip(Canvas& c, const ControlStrip& strip, const StripView& view, const ChromeStyle&) const override {
        const term::Pen p = pen(c);
        const RetroPalette& P = p.P;
        const Rect bar = R(strip.strip());
        c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), P.bg);
        term::hrule(p, bar.x, bar.right(), bar.y + 2, P.dim, '=');
        using B = ControlStrip::Button;
        const Rect prev = R(strip.button(B::Prev)), next = R(strip.button(B::Next)), name = R(strip.button(B::Name));
        const Rect cockpit = R(strip.button(B::Cockpit)), mechjeb = R(strip.button(B::MechJeb));
        for (const Rect* r : {&name, &next, &cockpit, &mechjeb}) {
            const Rect& before = r == &name ? prev : r == &next ? name : r == &cockpit ? next : cockpit;
            const Canvas::RetroRaw raw(c);
            c.fill_rect(float((before.right() + r->x) / 2.0), float(bar.y + bar.h * .2), p.stroke(), float(bar.h * .66), P.dim);
        }
        fkey(p, prev, "F1 PREV", "<<", "<<", false);
        fkey(p, name, "F2 MAIN SCREEN", strip_scene_title(view.main_scene), strip_scene_title(view.main_scene), strip.picker_open());
        fkey(p, next, "F3 NEXT", ">>", ">>", false);
        fkey(p, cockpit, "F4 TOUCH", "COCKPIT", "COCKPIT", view.touch_scene == FlightScene::Cockpit);
        fkey(p, mechjeb, "F5 TOUCH", "MECHJEB", "MECHJEB", view.touch_scene == FlightScene::MechJeb);
        if (!strip.picker_open()) return;
        // The picker: a text menu, one numbered row a scene, ">" on the main screen's own.
        const Rect area = R(strip.picker());
        c.fill_rect(float(area.x), float(area.y), float(area.w), float(area.h), {0, 0, 0, 190});
        c.layout_box({Canvas::LayoutBox::Cover, area, {}, {}, ""});
        const auto& rows = strip.rows();
        const auto& scenes = strip.scenes();
        for (size_t i = 0; i < rows.size(); ++i) {
            const Rect r = R(rows[i]).inflate(0, -6);
            menu_row(p, r, int(i) + 1, strip_scene_title(scenes[i]), scenes[i] == view.main_scene, float(std::min(bar.h * .34, r.h * .45) / c.u));
        }
    }

    /// A menu row: "> 01 TITLE" with a dot leader to the row's end; the current one in HOT.
    static void menu_row(const term::Pen& p, const Rect& r, int number, const std::string& title, bool current, float size) {
        Canvas& c = p.c;
        const double u = c.u;
        c.fill_rect(float(r.x), float(r.y), float(r.w), float(r.h), p.P.bg);
        const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, title});
        const int cw = term::cell(c, size);
        const std::string line = fmt::str("%s %02d  ", current ? ">" : " ", number) + title;
        const Rect t = term::text(p, line, size, current ? p.P.hot : p.P.ink, r.x + 1.5 * u, r.centery(), Anchor::MidLeft, r.w - 3 * u);
        term::hrule(p, t.right() + cw, r.right() - 1.5 * u - (current ? 2 * cw : 0), r.centery() + .3 * size * u, current ? p.P.ink : p.P.dim, '.', cw);
        if (current) term::text(p, "<", size, p.P.hot, r.right() - 1.5 * u, r.centery(), Anchor::MidRight, 2 * cw);
    }

    // The MAIN SCREEN sheet: a console window, "==" over its title, its buttons as bracketed commands.
    void sheet(Canvas& c, const TouchSheet& sheet, const ChromeStyle&) const override {
        const term::Pen p = pen(c);
        const RetroPalette& P = p.P;
        const double u = c.u;
        const Box& a = sheet.area();
        const Box& pn = sheet.panel();
        if (pn.y > a.y) c.fill_rect(float(a.x), float(a.y), float(a.w), float(pn.y - a.y), {0, 0, 0, 150});
        c.fill_rect(float(pn.x), float(pn.y), float(pn.w), float(pn.h), P.bg);
        term::hrule(p, pn.x, pn.x + pn.w, pn.y + 3, P.hot, '=');
        c.layout_box({Canvas::LayoutBox::Cover, R(a), {}, {}, ""});
        const Box& t = sheet.title();
        {
            const Rect band = R(t);
            const Canvas::Owned own(c, {Canvas::LayoutBox::Frame, R(pn), band, band, sheet.title_text()});
            term::text(p, sheet.title_text(), float(t.h * .55 / u), P.ink, t.x, t.y + t.h / 2.0, Anchor::MidLeft, t.w);
        }
        for (const SheetButton& b : sheet.buttons()) {
            const Rect r = R(b.r);
            static const char* const arrows[] = {"", "^", "v", "<", ">"};
            const std::string label = b.arrow >= 1 && b.arrow <= 4 ? arrows[b.arrow] : b.label;
            const float size = term::key_units(p, r, label, float(std::min(r.h * .34, 44.0) / u));
            if (b.arrow) {  // the arrow pad keeps its (empty) label for the layout report
                const Canvas::Owned own(c, {Canvas::LayoutBox::Key, r, {}, {}, b.label});
                term::corners(p, r, false);
                term::text(p, "[ " + label + " ]", size, b.dim ? P.dim : P.ink, r.centerx(), r.centery(), Anchor::Center, r.w - .8 * u);
                continue;
            }
            term::key(p, r, b.label, term::Kind::Command, b.lit, term::Mark::None, size, !b.dim);
        }
        if (!sheet.notice().empty()) {
            const Box& n = sheet.notice_box();
            term::text(p, sheet.notice(), float(n.h * .3 / u), P.dim, n.x + n.w / 2.0, n.y + n.h / 2.0, Anchor::Center, n.w * .94);
        }
    }
};

}  // namespace

const ChromePainter* terminal_chrome() {
    static const TerminalChrome chrome;
    return &chrome;
}

}  // namespace ksphmi
