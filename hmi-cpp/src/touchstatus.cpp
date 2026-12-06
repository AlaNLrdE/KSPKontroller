#include "touchstatus.hpp"

#include <algorithm>
#include <optional>

#include "contractpopup.hpp"
#include "fmt.hpp"
#include "flightdeck.hpp"
#include "gameskin.hpp"
#include "retroskin.hpp"
#include "retro_pixel.hpp"
#include "retro_terminal.hpp"
#include "steampunk.hpp"
#include "theme.hpp"

namespace ksphmi {

std::string skin_typeface(const std::string& skin) {
    if (skin == "apollo") return flight_deck_font();
    if (skin == "steampunk") return steam_font(true);
    if (skin == "ksp1" || skin == "ksp2") return game_skin_font(skin == "ksp2");
    if (const auto v = retro_variant(skin)) return retro_font(*v);
    return "";
}

ChromeStyle chrome_style(const std::string& skin) {
    ChromeStyle st;
    st.face = skin_typeface(skin);
    st.band_ink = theme::BAND_INK;
    if (skin == "apollo") {  // the Flight Deck's charcoal glass, aluminium rims, white engraving, the CRT green
        st.bg = {22, 24, 23}, st.rule = {120, 126, 122}, st.panel = {42, 46, 44}, st.frame = {96, 100, 96};
        st.value = {235, 236, 224}, st.label = {196, 200, 190}, st.muted = {150, 158, 150};
        st.accent = {155, 242, 139}, st.accent_ink = {22, 24, 23};
    } else if (skin == "steampunk") {  // iron and brass, cream lettering; the shown key is the cream plate
        st.bg = {12, 10, 7}, st.rule = {176, 130, 62}, st.panel = {35, 25, 11}, st.frame = {150, 108, 48};
        st.value = {244, 227, 188}, st.label = {222, 200, 150}, st.muted = {194, 172, 126};
        st.accent = {240, 226, 190}, st.accent_ink = {26, 18, 8};
    } else if (skin == "ksp1") {  // KSP 1's grey panels and lime lamps
        st.bg = {26, 29, 30}, st.rule = {116, 121, 127}, st.panel = {59, 64, 70}, st.frame = {116, 121, 127};
        st.value = {231, 235, 239}, st.label = {182, 190, 193}, st.muted = {150, 158, 162};
        st.accent = {143, 232, 29}, st.accent_ink = {20, 26, 10};
    } else if (const auto v = retro_variant(skin)) {  // one hue: brightness steps only; a lit key is the HOT outline
        const RetroPalette& p = retro_palette(*v);
        st.bg = p.bg, st.rule = p.dim, st.panel = p.bg, st.frame = p.faint;
        st.value = p.ink, st.label = p.dim, st.muted = p.dim;
        st.accent = p.hot, st.accent_ink = p.hot, st.band_ink = p.hot;
        if (*v == RetroVariant::Terminal) st.painter = terminal_chrome();
        else st.painter = pixel_chrome(*v);
    } else if (skin == "ksp2") {  // KSP2 Redux's navy, violet rails and green lamps
        st.bg = {10, 14, 23}, st.rule = {66, 73, 155}, st.panel = {17, 20, 34}, st.frame = {117, 128, 157};
        st.value = {231, 235, 239}, st.label = {162, 172, 199}, st.muted = {140, 150, 180};
        st.accent = {76, 248, 53}, st.accent_ink = {10, 14, 23};
    } else {
        st.bg = theme::BG, st.rule = theme::GRID, st.panel = theme::PANEL, st.frame = theme::GRID;
        st.value = theme::VALUE, st.label = theme::LABEL, st.muted = theme::MUTED;
        st.accent = theme::ACCENT, st.accent_ink = theme::BG;
    }
    return st;
}

std::string TouchStatus::key() const {
    return link + '|' + std::to_string(int(link_level)) + '|' + source + '|' + caution + (caution_red ? "!" : "") + '|' +
           vessel + '|' + notice + (notice_bad ? "!" : "");
}

std::string touch_overlay_key(const std::string& skin, const TouchStatus* status) {
    return skin + '#' + (status ? status->key() : std::string());
}

const char* touch_caution_words(Caution c, bool link_lost) {
    switch (c) {
        case Caution::NoLink: return link_lost ? "LINK LOST" : "SEARCHING";
        case Caution::NoData: return "NO DATA";
        case Caution::PeSurf: return "PE SURFACE";
        case Caution::PeAtmo: return "PE ATMO";
        case Caution::LowPower: return "LOW POWER";
        case Caution::LowFuel: return "LOW FUEL";
        case Caution::Escape: return "ESCAPE";
        case Caution::None: break;
    }
    return "";
}

TouchStatus touch_status(const Snapshot& s, double now, const std::string& skin, const ContractEvent* popup) {
    TouchStatus t;
    const LinkStatus link = link_status(s, now);
    t.link = link_status_text(link, s, now);
    if (link == LinkStatus::NoData) {  // the lamp says STALE: the caution beside it already says NO DATA
        const std::string text = t.link;
        const size_t space = text.rfind(' ');
        t.link = "STALE" + (space == std::string::npos ? std::string() : text.substr(space));
    }
    t.link_level = link_status_level(link);
    t.source = s.source_label;
    // The same inputs as the main screen's header in this skin: KSP1 / KSP2 judge the lowest native propellant.
    const CautionFlags flags = caution_flags(s, now, caution_fuel(s, skin == "ksp1" || skin == "ksp2"));
    const Caution top = top_caution(flags);
    if (top != Caution::None) {
        t.caution = caution_text(touch_caution_words(top, flags.link_lost), other_cautions(flags));
        t.caution_red = caution_red(top, flags.link_lost);
    }
    if (!s.vessel.empty()) {
        t.vessel = s.vessel;
        if (!s.situation.empty()) t.vessel += "  \xC2\xB7  " + fmt::situation(s.situation);
    }
    if (popup) {
        const std::string& what = popup->param.empty() ? popup->contract : popup->param;
        t.notice = contract_popup_headline(popup->kind);
        if (!what.empty()) t.notice += "  \xC2\xB7  " + what;
        t.notice_bad = contract_popup_bad(popup->kind);
    }
    return t;
}

namespace {

/// The bar's three slots, left to right: link lamp (+ source badge), caution, vessel or notice.
struct StatusSlots {
    Box link, caution, right;
};

StatusSlots slots(const Box& bar) {
    const int m = std::max(4, bar.h / 10);
    const int link_w = bar.w * 27 / 100, caution_w = bar.w * 33 / 100;
    StatusSlots s;
    s.link = {bar.x + m, bar.y + m, link_w - m, bar.h - 2 * m};
    s.caution = {s.link.x + s.link.w + m, bar.y + m, caution_w - m, bar.h - 2 * m};
    const int rx = s.caution.x + s.caution.w + m;
    s.right = {rx, bar.y + m, bar.x + bar.w - m - rx, bar.h - 2 * m};
    return s;
}

/// Text `px` pixels tall, left or centred in `r`, shrunk until it fits.
void fit_text(Canvas& c, const std::string& s, const Box& r, double px, Color ink, bool centre) {
    float units = float(px / c.u);
    for (int i = 0; i < 6 && c.text_width(c.font(units, true), s) > r.w * .94; ++i) units *= .9f;
    std::string t = s;  // still too long (a contract title): cut it with an ellipsis, on a UTF-8 boundary
    while (t.size() > 1 && c.text_width(c.font(units, true), t + "...") > r.w * .94 &&
           c.text_width(c.font(units, true), t) > r.w * .94) {
        t.pop_back();
        while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0) == 0x80) t.pop_back();
        if (c.text_width(c.font(units, true), t + "...") <= r.w * .94) {
            t += "...";
            break;
        }
    }
    const std::string& s2 = t;
    if (centre) c.text(s2, units, ink, r.x + r.w / 2.0, r.y + r.h / 2.0, Anchor::Center);
    else c.text(s2, units, ink, r.x, r.y + r.h / 2.0, Anchor::MidLeft);
}

Color level_color(Level l) { return l == Level::Bad ? theme::BAD : l == Level::Warn ? theme::WARN : theme::GOOD; }

}  // namespace

StatusTap touch_status_tap(const Box& bar, const TouchStatus& st, int x, int y) {
    if (!bar.contains(x, y) || st.notice.empty()) return StatusTap::Nothing;
    return slots(bar).right.contains(x, y) ? StatusTap::DismissNotice : StatusTap::Nothing;
}

void paint_touch_status(Canvas& c, const Box& bar, const TouchStatus& st, const ChromeStyle& style) {
    if (bar.w <= 0 || bar.h <= 0) return;
    std::optional<TypefaceScope> face;
    if (!style.face.empty()) face.emplace(c, style.face);
    if (style.painter) {
        const StatusSlots own = slots(bar);
        style.painter->status(c, bar, own.link, own.caution, own.right, st, style);
        return;
    }
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), style.bg);
    c.fill_rect(float(bar.x), float(bar.y + bar.h - 3), float(bar.w), 3, style.rule);
    const StatusSlots s = slots(bar);
    const double px = s.link.h * .62;
    // Link lamp: a round lamp in the level colour, its word, then the SIMULATOR badge.
    const Color link_ink = level_color(st.link_level);
    const float d = float(s.link.h) * .42f;
    c.circle(float(s.link.x) + d * .6f, float(s.link.y + s.link.h / 2.0), d / 2, link_ink);
    Box word{int(s.link.x + d * 1.4f), s.link.y, s.link.w - int(d * 1.4f), s.link.h};
    if (!st.source.empty()) {
        const int bw = std::min(word.w / 2, int(c.text_width(c.font(float(px * .8 / c.u), true), st.source) + s.link.h * .5));
        const Box badge{word.x + word.w - bw, s.link.y + 2, bw, s.link.h - 4};
        c.rounded_rect(Rect(badge.x, badge.y, badge.w, badge.h), float(badge.h) * .25f, theme::WARN);
        fit_text(c, st.source, badge, px * .8, style.band_ink, true);
        word.w -= bw + 6;
    }
    fit_text(c, st.link, word, px, link_ink, false);
    // Caution: a filled band in caution / warning colour with the dark legend and the non-hue mark (S-004).
    if (!st.caution.empty()) {
        const Color band = st.caution_red ? theme::BAD : theme::WARN;
        c.rounded_rect(Rect(s.caution.x, s.caution.y, s.caution.w, s.caution.h), float(s.caution.h) * .2f, band);
        const double mark = s.caution.h * .5;
        theme::caution_mark(c, s.caution.x + mark * .5, s.caution.y + s.caution.h / 2.0, mark, st.caution_red, style.band_ink);
        const Box legend{int(s.caution.x + mark * 1.6), s.caution.y, int(s.caution.w - mark * 1.8), s.caution.h};
        fit_text(c, st.caution, legend, px, style.band_ink, true);
    } else {
        c.rounded_rect(Rect(s.caution.x, s.caution.y, s.caution.w, s.caution.h), float(s.caution.h) * .2f, style.frame);
        c.rounded_rect(Rect(s.caution.x + 2, s.caution.y + 2, s.caution.w - 4, s.caution.h - 4), float(s.caution.h) * .2f - 2,
                       style.panel);
        fit_text(c, "NO CAUTION", s.caution, px * .9, style.muted, true);  // CL-12: .8 read ~10 px
    }
    // Right: the main screen's contract popup as one line (D-003), else the vessel and its situation.
    if (!st.notice.empty()) {
        const Color ink = st.notice_bad ? theme::BAD : theme::GOOD;
        c.rounded_rect(Rect(s.right.x, s.right.y, s.right.w, s.right.h), float(s.right.h) * .2f, ink);
        c.rounded_rect(Rect(s.right.x + 2, s.right.y + 2, s.right.w - 4, s.right.h - 4), float(s.right.h) * .2f - 2, style.panel);
        const Box line{s.right.x + s.right.h / 3, s.right.y, s.right.w - s.right.h * 2 / 3, s.right.h};
        fit_text(c, st.notice, line, px * .8, ink, false);
    } else if (!st.vessel.empty()) {
        fit_text(c, st.vessel, s.right, px * .85, style.label, false);
    }
}

}  // namespace ksphmi
