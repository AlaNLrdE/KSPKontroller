#include "touchstatus.hpp"

#include <algorithm>

#include "contractpopup.hpp"
#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {

std::string TouchStatus::key() const {
    return link + '|' + std::to_string(int(link_level)) + '|' + source + '|' + caution + (caution_red ? "!" : "") + '|' +
           vessel + '|' + notice + (notice_bad ? "!" : "");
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

void paint_touch_status(Canvas& c, const Box& bar, const TouchStatus& st) {
    if (bar.w <= 0 || bar.h <= 0) return;
    c.fill_rect(float(bar.x), float(bar.y), float(bar.w), float(bar.h), theme::BG);
    c.fill_rect(float(bar.x), float(bar.y + bar.h - 3), float(bar.w), 3, theme::GRID);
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
        fit_text(c, st.source, badge, px * .8, theme::BAND_INK, true);
        word.w -= bw + 6;
    }
    fit_text(c, st.link, word, px, link_ink, false);
    // Caution: a filled band in caution / warning colour with the dark legend and the non-hue mark (S-004).
    if (!st.caution.empty()) {
        const Color band = st.caution_red ? theme::BAD : theme::WARN;
        c.rounded_rect(Rect(s.caution.x, s.caution.y, s.caution.w, s.caution.h), float(s.caution.h) * .2f, band);
        const double mark = s.caution.h * .5;
        theme::caution_mark(c, s.caution.x + mark * .5, s.caution.y + s.caution.h / 2.0, mark, st.caution_red, theme::BAND_INK);
        const Box legend{int(s.caution.x + mark * 1.6), s.caution.y, int(s.caution.w - mark * 1.8), s.caution.h};
        fit_text(c, st.caution, legend, px, theme::BAND_INK, true);
    } else {
        c.rounded_rect(Rect(s.caution.x, s.caution.y, s.caution.w, s.caution.h), float(s.caution.h) * .2f, theme::GRID);
        c.rounded_rect(Rect(s.caution.x + 2, s.caution.y + 2, s.caution.w - 4, s.caution.h - 4), float(s.caution.h) * .2f - 2,
                       theme::PANEL);
        fit_text(c, "NO CAUTION", s.caution, px * .9, theme::MUTED, true);  // CL-12: .8 read ~10 px
    }
    // Right: the main screen's contract popup as one line (D-003), else the vessel and its situation.
    if (!st.notice.empty()) {
        const Color ink = st.notice_bad ? theme::BAD : theme::GOOD;
        c.rounded_rect(Rect(s.right.x, s.right.y, s.right.w, s.right.h), float(s.right.h) * .2f, ink);
        c.rounded_rect(Rect(s.right.x + 2, s.right.y + 2, s.right.w - 4, s.right.h - 4), float(s.right.h) * .2f - 2, theme::PANEL);
        const Box line{s.right.x + s.right.h / 3, s.right.y, s.right.w - s.right.h * 2 / 3, s.right.h};
        fit_text(c, st.notice, line, px * .8, ink, false);
    } else if (!st.vessel.empty()) {
        fit_text(c, st.vessel, s.right, px * .85, theme::LABEL, false);
    }
}

}  // namespace ksphmi
