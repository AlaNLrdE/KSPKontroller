#include "contractscene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

#include "fmt.hpp"
#include "theme.hpp"

namespace ksphmi {
namespace {

constexpr double PAGE_SECONDS = 12;
constexpr double PAD = 1.2, TITLE_ROW = 3.4, AGENT_ROW = 2.8, PARAM_ROW = 2.95, GAP = 1.4;

double card_height(size_t rows, double u) { return (PAD * 2 + TITLE_ROW + AGENT_ROW + rows * PARAM_ROW) * u; }

}  // namespace

std::string contract_amount(double v) {
    if (!std::isfinite(v)) return "--";
    const double a = std::fabs(v);
    if (a < 100 && std::fabs(a - std::round(a)) > 1e-6) return fmt::str("%s%.1f", v < 0 ? "-" : "", a);
    std::string digits = fmt::str("%.0f", a), out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return (v < 0 ? "-" : "") + out;
}

namespace {

std::string amount(double v) { return contract_amount(v); }

/// Status colours, darkened on a light painted panel (dark lettering), as the ORBIT scene does.
struct Inks {
    Color text, dim, good, warn, bad;
    explicit Inks(CockpitPainter& p) {
        text = p.ink(), dim = p.dim_ink();
        const bool light = theme::dark_lettering(text);
        good = light ? theme::PLATE_GOOD : theme::GOOD;
        warn = light ? theme::PLATE_CAUTION : theme::WARN;
        bad = light ? theme::PLATE_WARNING : theme::BAD;
    }
};

/// A filled five-pointed star (Canvas::polygon fills convex shapes only: a pentagon and five points).
void star(Canvas& c, double cx, double cy, double r, Color col) {
    Pt outer[5], inner[5];
    for (int i = 0; i < 5; ++i) {
        const double a = -PI / 2 + i * 2 * PI / 5, b = a + PI / 5;
        outer[i] = {float(cx + r * std::cos(a)), float(cy + r * std::sin(a))};
        inner[i] = {float(cx + r * .42 * std::cos(b)), float(cy + r * .42 * std::sin(b))};
    }
    c.polygon({inner[0], inner[1], inner[2], inner[3], inner[4]}, col);
    for (int i = 0; i < 5; ++i) c.polygon({inner[(i + 4) % 5], outer[i], inner[i]}, col);
}

/// The deadline's countdown colour: under a KSP day red, under five days amber.
Color deadline_ink(double left, const Inks& k) { return left < 6 * 3600 ? k.bad : left < 5 * 6 * 3600 ? k.warn : k.text; }

// Under one KSP day a clock like every other countdown ("T-4:12:07", P2 m:ss rule); longer deadlines keep days
// ("T-8d 4h"), which no clock form reads as well.
std::string countdown(double left) {
    if (!(left > 0)) return "DUE";
    return left < 6 * 3600 ? fmt::countdown(left) : "T-" + fmt::duration(left);
}

/// The game's UT now: the vessel's, else the report's own.
double game_ut(const Snapshot& s) {
    return std::isfinite(s.ut) && s.ut > 0 ? s.ut : s.contracts ? s.contracts->ut : 0;
}

void paint_card(Canvas& c, CockpitPainter& p, const ContractCard& card, const Inks& k, double ut, bool first) {
    const double u = c.u;
    const Contract& ct = *card.contract;
    const Rect& r = card.r;
    if (!first) c.line({float(r.x), float(r.y - GAP * u / 2)}, {float(r.right()), float(r.y - GAP * u / 2)}, float(.12 * u), k.dim);
    double y = r.y + (PAD + TITLE_ROW / 2) * u;
    // Stars, title, done / required and the deadline.
    double x = r.x + .9 * u;
    for (int i = 0; i <= ct.prestige; ++i, x += 1.9 * u) star(c, x, y, .9 * u, k.warn);
    std::string right;
    Color right_ink = k.dim;
    const bool finished = !ct.active();
    if (finished) {
        right = contract_status_label(ct.status);
    } else if (ct.deadline) {
        const double left = *ct.deadline - ut;
        right = countdown(left), right_ink = deadline_ink(left, k);
    } else {
        right = "NO DEADLINE";
    }
    const int need = ct.required(), done = ct.done();
    const std::string progress = need && !finished ? fmt::str("%d/%d", done, need) : "";
    int right_w = p.measure(c, right, 2.2f);
    const int progress_w = progress.empty() ? 0 : p.measure(c, progress, 2.1f);
    if (finished) {  // a lit badge: COMPLETED green, FAILED / CANCELLED / EXPIRED red, others amber
        const Lamp lit = ct.status == Contract::Status::Completed ? Lamp::Green
                         : ct.status == Contract::Status::Withdrawn || ct.status == Contract::Status::Other ? Lamp::Amber
                                                                                                           : Lamp::Red;
        // The skin's lit lamp colour and lettering (its lamps' own legends are too small in some skins).
        const double bw = p.measure(c, right, 1.9f) + 2.4 * u, bh = 3.2 * u;
        const Rect badge = Rect::f(r.right() - .2 * u - bw, y - bh / 2, bw, bh);
        if (!p.badge(c, badge, right, lit)) {
            c.rounded_rect(badge, float(.5 * u), p.lamp_color(lit));
            p.text(c, right, 1.9f, p.lit_ink(), badge.centerx(), badge.centery(), Anchor::Center, bw - u);
        }
        right_w = int(bw - .2 * u);
    } else {
        p.text(c, right, 2.2f, right_ink, r.right() - .4 * u, y, Anchor::MidRight);
    }
    if (!progress.empty())
        p.text(c, progress, 2.1f, done == need ? k.good : k.dim, r.right() - .4 * u - right_w - 1.4 * u, y, Anchor::MidRight);
    const double title_room = r.right() - .4 * u - right_w - (progress_w ? progress_w + 2.6 * u : 1.4 * u) - (x + .2 * u);
    p.text(c, ct.title, 2.35f, finished ? k.dim : ct.failing() ? k.bad : k.text, x + .2 * u, y, Anchor::MidLeft,
           std::max(4.0 * u, title_room));
    // Agency and rewards.
    y += (TITLE_ROW / 2 + AGENT_ROW / 2) * u;
    // A failed, cancelled or expired contract shows what it cost instead.
    const bool lost = finished && ct.status != Contract::Status::Completed && ct.status != Contract::Status::Withdrawn &&
                      ct.status != Contract::Status::Other;
    std::string rewards;
    auto add = [&](const char* label, double v) {
        if (std::fabs(v) < 1e-9) return;
        rewards += (rewards.empty() ? "" : "   ") + std::string(label) + (lost ? " -" : " +") + amount(v);
    };
    add("FUNDS", lost ? ct.failure : ct.completion);
    if (!lost) add("SCI", ct.science);
    add("REP", lost ? ct.reputation_failure : ct.reputation);
    const int rewards_w = rewards.empty() ? 0 : p.measure(c, rewards, 1.8f);
    if (!rewards.empty())
        p.text(c, rewards, 1.8f, lost ? k.bad : k.good, r.right() - .4 * u, y, Anchor::MidRight, r.w * .55);
    p.text(c, ct.agent, 1.8f, k.dim, r.x + .9 * u, y, Anchor::MidLeft,
           std::max(4.0 * u, r.w - 2.6 * u - std::min(double(rewards_w), r.w * .55)));
    // The parameter tree.
    y += (AGENT_ROW / 2 + PARAM_ROW / 2) * u;
    const size_t total = ct.params.size();
    for (size_t i = 0; i < card.rows && i < total; ++i, y += PARAM_ROW * u) {
        const bool last = i + 1 == card.rows && card.rows < total;
        const double px = r.x + (1.8 + std::min(ct.params[i].depth, 4) * 3.0) * u;
        if (last) {
            p.text(c, fmt::str("+%zu MORE", total - i), 1.9f, k.dim, px + 2.2 * u, y, Anchor::MidLeft);
            break;
        }
        const ContractParam& pm = ct.params[i];
        const float mx = float(px + .7 * u), my = float(y), mr = float(.7 * u);
        Color ink = k.text;
        if (pm.state == ContractParam::State::Complete) {
            c.circle(mx, my, mr, k.good);
            ink = k.dim;
        } else if (pm.state == ContractParam::State::Failed) {
            c.line({mx - mr, my - mr}, {mx + mr, my + mr}, float(.22 * u), k.bad);
            c.line({mx - mr, my + mr}, {mx + mr, my - mr}, float(.22 * u), k.bad);
            ink = k.bad;
        } else {
            c.ring(mx, my, mr, float(.16 * u), pm.optional ? k.dim : k.text);
        }
        p.text(c, pm.title + (pm.optional ? "  (OPTIONAL)" : ""), 2.0f, ink, px + 2.2 * u, y, Anchor::MidLeft,
               r.right() - .4 * u - (px + 2.2 * u));
    }
}

}  // namespace

ContractsSceneLayout contracts_scene_layout(const Canvas& c) {
    const double u = c.u, W = c.w, H = c.h, m = 2.5 * u, top = 16.5 * u, bottom = H - 2.0 * u;
    ContractsSceneLayout l;
    l.ribbon = ribbon_layout(c);
    if (main_portrait(c)) {
        // The main screen's portrait canvas (two displays): the PROGRAM strip in two rows (FUNDS / REPUTATION /
        // SCIENCE, then ACTIVE / NEXT DEADLINE with the page and NEXT PAGE), the cards in one column below it.
        const double ptop = l.ribbon.ribbon.bottom() + 1.6 * u;
        l.summary = Rect::f(m, ptop, W - 2 * m, 17.0 * u);
        l.list = Rect::f(m, l.summary.bottom() + 1.6 * u, W - 2 * m, bottom - l.summary.bottom() - 1.6 * u);
        const double x0 = l.summary.x + 1.6 * u, cw = (l.summary.w - 3.2 * u) / 3;
        for (int i = 0; i < 5; ++i)
            l.cells.push_back(Rect::f(x0 + (i % 3) * cw, l.summary.y + (3.6 + (i / 3) * 6.6) * u, cw - u, 5.6 * u));
        l.next = Rect::f(l.summary.right() - 1.4 * u - 15 * u, l.cells[3].y + .5 * u, 15 * u, 4.6 * u);
        l.page = Rect::f(l.next.x - 9 * u, l.next.y, 8 * u, l.next.h);
        // The main screen of two displays has no touch: no NEXT PAGE key (the pages turn by themselves), the page
        // number where it was (user, 2026-12-05).
        if (c.main_of_two) l.page = Rect::f(l.summary.right() - 1.4 * u - 15 * u, l.next.y, 15 * u, l.next.h), l.next = Rect();
        return l;
    }
    l.summary = Rect::f(m, top, W - 2 * m, 10.0 * u);
    l.list = Rect::f(m, l.summary.bottom() + 1.6 * u, W - 2 * m, bottom - l.summary.bottom() - 1.6 * u);
    l.next = Rect::f(l.summary.right() - 1.4 * u - 15 * u, l.summary.y + 4.0 * u, 15 * u, 4.6 * u);
    l.page = Rect::f(l.next.x - 9 * u, l.next.y, 8 * u, l.next.h);
    const double x0 = l.summary.x + 1.6 * u, x1 = l.page.x - 1.0 * u, cw = (x1 - x0) / 5;
    for (int i = 0; i < 5; ++i) l.cells.push_back(Rect::f(x0 + i * cw, l.summary.y + 3.6 * u, cw - u, 5.6 * u));
    return l;
}

std::vector<std::vector<ContractCard>> contract_pages(const Rect& list, double u,
                                                      const std::vector<const Contract*>& order) {
    std::vector<std::vector<ContractCard>> pages;
    if (order.empty() || list.w <= 0) return pages;
    const int columns = list.w >= 120 * u ? 2 : 1;
    const double ix = list.x + 1.6 * u, iy = list.y + 4.6 * u, iw = list.w - 3.2 * u, ih = list.h - 5.8 * u;
    if (ih < card_height(1, u)) return pages;
    const double cw = (iw - (columns - 1) * 2.0 * u) / columns;
    const size_t max_rows = size_t(std::max(1.0, std::floor((ih / u - (PAD * 2 + TITLE_ROW + AGENT_ROW)) / PARAM_ROW)));
    int column = 0;
    double y = iy;
    pages.emplace_back();
    for (const Contract* ct : order) {
        const size_t rows = std::min(ct->params.size(), max_rows);
        const double h = card_height(rows, u);
        // (one pixel of slack: the list's rect is rounded to whole pixels, which at a small u is a visible part of
        // a row; three cards that fill the column exactly must not turn the page for it)
        if (y > iy && y + h > iy + ih + 1) {  // next column, else next page
            y = iy;
            if (++column == columns) column = 0, pages.emplace_back();
        }
        pages.back().push_back({ct, Rect::f(ix + column * (cw + 2.0 * u), y, cw, h), rows});
        y += h + GAP * u;
    }
    return pages;
}

std::optional<ContractsHit> contracts_scene_hit(const ContractsSceneLayout& l, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        if (in(l.ribbon.tabs[size_t(i)])) return ContractsHit{ContractsHit::Tab, i};
    if (in(l.next) || in(l.page) || in(l.list)) return ContractsHit{ContractsHit::NextPage, 0};
    return std::nullopt;
}

void paint_contracts_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now, int page_offset) {
    const ContractsSceneLayout l = contracts_scene_layout(c);
    const double u = c.u;
    static const char* const labels[] = {"FUNDS", "REPUTATION", "SCIENCE", "ACTIVE", "NEXT DEADLINE"};
    paint_ribbon(c, art, FlightScene::Contracts, p);
    if (art) {
        p.frame(c, l.summary, "SPACE PROGRAM");
        p.frame(c, l.list, "CONTRACTS");
        for (size_t i = 0; i < l.cells.size(); ++i)
            p.text(c, labels[i], 1.5f, p.dim_ink(), l.cells[i].x, l.cells[i].y + 1.0 * u, Anchor::MidLeft, l.cells[i].w);
        if (l.next.w > 0) p.lamp(c, l.next, "NEXT PAGE", Lamp::Off, true);
        return;
    }
    const Inks k(p);
    const ContractsReport* r = s.contracts.get();
    const double ut = game_ut(s);
    const auto order = r ? contracts_by_deadline(*r) : std::vector<const Contract*>{};
    // The PROGRAM strip.
    auto value = [&](size_t i, const std::string& text, Color ink) {
        p.text(c, text, 2.4f, ink, l.cells[i].x, l.cells[i].y + 3.9 * u, Anchor::MidLeft, l.cells[i].w);
    };
    if (r) {
        value(0, r->funds ? amount(*r->funds) : "--", k.text);
        value(1, r->reputation ? amount(*r->reputation) : "--", k.text);
        value(2, r->science ? amount(*r->science) : "--", k.text);
        value(3, std::to_string(std::count_if(r->contracts.begin(), r->contracts.end(),
                                              [](const Contract& ct) { return ct.active(); })),
              k.text);
        if (!order.empty() && order.front()->active() && order.front()->deadline) {
            const double left = *order.front()->deadline - ut;
            value(4, countdown(left), deadline_ink(left, k));
        } else {
            value(4, "--", k.dim);
        }
    }
    // The cards, or why there are none.
    const auto pages = contract_pages(l.list, u, order);
    const int count = int(pages.size());
    const int page = count ? ((int(std::floor(now / PAGE_SECONDS)) + page_offset) % count + count) % count : 0;
    // D-007: NEXT PAGE holds no state: unlit on the main screen of two displays (status lamps only)
    if (l.next.w > 0) p.lamp(c, l.next, "NEXT PAGE", count > 1 ? Lamp::White : Lamp::Off, false);
    if (count > 1)
        // (a pixel skin's smallest face is wider than 8u at a small pixel size: the free band at its left as well)
        p.text(c, fmt::str("PAGE %d/%d", page + 1, count), 1.6f, k.text, l.page.right(), l.page.centery(), Anchor::MidRight,
               c.retro && c.retro->flat ? l.page.w + 5 * c.u : l.page.w);
    if (count) {
        for (size_t i = 0; i < pages[size_t(page)].size(); ++i) {
            const ContractCard& card = pages[size_t(page)][i];
            paint_card(c, p, card, k, ut, i == 0 || card.r.y <= pages[size_t(page)][0].r.y);
        }
        return;
    }
    std::string why, hint;
    if (s.game == "ksp2") {
        why = "NO CONTRACTS IN KSP 2", hint = "contracts are a KSP 1 career feature";
    } else if (!r) {
        why = s.contracts_problem.empty() ? "READING CONTRACTS..." : "NO CONTRACT DATA";
        hint = s.contracts_problem.empty() ? "" : s.contracts_problem + " (KSPSerialIO.Hmi 0.19.9.0 or newer)";
    } else if (r->mode == "sandbox" || r->mode == "science") {
        why = r->mode == "sandbox" ? "SANDBOX GAME: NO CONTRACTS" : "SCIENCE MODE: NO CONTRACTS";
    } else {
        why = "NO ACTIVE CONTRACTS", hint = "accept contracts at Mission Control";
    }
    p.text(c, why, 2.6f, k.dim, l.list.centerx(), l.list.centery(), Anchor::Center, l.list.w - 4 * u);
    if (!hint.empty())
        p.text(c, hint, 1.6f, k.dim, l.list.centerx(), l.list.centery() + 3.4 * u, Anchor::Center, l.list.w - 4 * u);
}

}  // namespace ksphmi
