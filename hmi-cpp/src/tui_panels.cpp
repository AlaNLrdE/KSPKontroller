// ksptui COCKPIT (F5), MECHJEB (F6), CONTRACTS (F8), VESSEL (F11), CAMERAS (F9) and the facility screens (VAB / SPH
// ship report, Tracking Station fleet). They draw the Snapshot and the Controller's state (tui_control.hpp) and
// register click targets as command lines; nothing is sent from here.
#include <algorithm>
#include <cmath>

#include "fmt.hpp"
#include "shipreport.hpp"
#include "tui_draw.hpp"
#include "vesselwire.hpp"

namespace ksphmi::tui {

namespace {

const char* const SAS_WORDS[10] = {"stability", "prograde", "retrograde", "normal", "antinormal",
                                   "radial",    "antiradial", "target",   "antitarget", "maneuver"};

/// A tick mark for a control the game has not confirmed yet (sent) or refused (rejected).
void feedback_mark(Area& a, int x, int y, CockpitInput::Feedback f) {
    if (f == CockpitInput::Feedback::Sent) a.text(x, y, "sent", a.t.acc);
    else if (f == CockpitInput::Feedback::Rejected) a.text(x, y, "rej", a.t.warn, std::nullopt, BOLD);
}

std::string check(std::optional<bool> on) { return !on ? "[?]" : *on ? "[x]" : "[ ]"; }

double now_ut(const Snapshot& s, double report_ut) { return s.ut > 0 ? s.ut : report_ut; }

std::string stars(int prestige) {
    std::string out;
    for (int i = 0; i <= std::clamp(prestige, 0, 2); ++i) out += "★";
    return out;
}

std::string money(double v) { return grouped(v, 0); }

void log_box(Area& a, int x, int y, int w, int h, const Ui& ui, const std::string& hint) {
    const Theme& t = a.t;
    a.box(x, y, w, h, "COMMAND LINE");
    const int rows = h - 2 - (hint.empty() ? 0 : 1);
    const int first = std::max(0, int(ui.log.size()) - rows);
    int row = y + 1;
    if (ui.log.empty()) a.text(x + 2, row++, "press : to type a command (Tab completes, :help lists them)", t.dim);
    for (int i = first; i < int(ui.log.size()); ++i, ++row) {
        const auto& [line, m] = ui.log[size_t(i)];
        const Rgb c = m.level == Message::Ok ? t.good : m.level == Message::Warn ? t.warn
                      : m.level == Message::Error ? t.bad : t.fg;
        int cx = x + 2;
        if (!line.empty()) cx = a.text(cx, row, clip("› " + line, 24), t.dim) + 2;
        a.text(std::max(cx, x + (line.empty() ? 2 : 28)), row, clip(m.text, w - (line.empty() ? 4 : 30)), c);
    }
    if (!hint.empty()) a.text(x + 2, y + h - 2, clip(hint, w - 4), t.dim);
}

// ------------------------------------------------------------------------------------------------- COCKPIT
void sas_box(Area& a, int x, int y, int w, int h, const Snapshot& s, const Ui& ui, double now, bool compact) {
    const Theme& t = a.t;
    const bool known = s.nav && !s.eva();
    const bool on = known && s.nav->sas;
    a.box(x, y, w, h, compact ? "SAS" : "SAS · MODE");
    // the SAS switch: its own row, or beside the title where the box is short
    const int sx = compact ? x + 8 : x + 2, sy = compact ? y : y + 1, top = compact ? y + 1 : y + 2;
    a.button(sx, sy, std::string(on ? "[x]" : "[ ]") + (compact ? "" : " SAS"), "sas", on ? t.good : t.fg, BOLD);
    feedback_mark(a, x + w - 6, sy, ui.cockpit.feedback(Ctl::Sas, now));
    for (int i = 0; i < 10 && top + i < y + h - 1; ++i) {
        const bool cur = on && s.nav->sas_mode == SAS_MODES_HMI[i].name;
        const bool off = known && sas_mode_unavailable(i, s);
        const int row = top + i;
        if (cur) a.select(x + 1, row, w - 2);
        const std::string word = upper(SAS_WORDS[i]);
        const std::string ln = std::string(cur ? "(•) " : "( ) ") + (compact ? clip(SAS_MODES_HMI[i].legend, 5) : word);
        a.button(x + 2, row, ln, std::string("sas ") + SAS_WORDS[i], off ? t.dim : cur ? t.acc : t.fg, cur ? BOLD : 0);
        a.text_right(x + w - 2, row, std::to_string((i + 1) % 10), t.dim);
        feedback_mark(a, x + w - 8, row, ui.cockpit.feedback(ctl_at(Ctl::Mode0, i), now));
    }
}

void systems_box(Area& a, int x, int y, int w, int h, const Snapshot& s, const Ui& ui, double now) {
    const Theme& t = a.t;
    a.box(x, y, w, h, "SYSTEMS");
    struct Row {
        const char* word;
        Ctl ctl;
        const char* key;
    };
    static const Row rows[] = {{"rcs", Ctl::Rcs, "r"},          {"gear", Ctl::Gear, "g"},
                               {"lights", Ctl::Lights, "u"},    {"brakes", Ctl::Brakes, "b"},
                               {"panels", Ctl::Solar, "p"},     {"antennas", Ctl::Antennas, "a"},
                               {"radiators", Ctl::Radiators, ""}, {"bays", Ctl::CargoBays, ""},
                               {"wheels", Ctl::Wheels, ""},     {"intakes", Ctl::Intakes, ""}};
    int row = y + 1;
    for (const Row& r : rows) {
        if (row >= y + h - 1) break;
        std::optional<bool> on, fitted;
        if (r.ctl == Ctl::Rcs) {
            if (s.nav && !s.eva()) on = s.nav->rcs;
        } else if (s.cockpit) {
            if (const auto k = switch_of(r.ctl)) on = s.cockpit->at(*k).on, fitted = s.cockpit->at(*k).fitted;
        }
        const bool none = fitted && !*fitted;
        const Rgb c = none ? t.dim : on.value_or(false) ? t.good : t.fg;
        a.button(x + 2, row, (none ? std::string("[-]") : check(on)) + " " + upper(r.word), r.word, c);
        if (*r.key) a.text_right(x + w - 2, row, r.key, t.dim);
        feedback_mark(a, x + w - 8, row, ui.cockpit.feedback(r.ctl, now));
        ++row;
    }
    if (row < y + h - 1 && s.cockpit && s.cockpit->chutes) {
        const int n = *s.cockpit->chutes;
        const unsigned st = s.cockpit->chute_states;
        const char* what = n == 0                                ? "none"
                           : st & (1u << CHUTE_DEPLOYED)         ? "deployed"
                           : st & (1u << CHUTE_SEMI_DEPLOYED)    ? "semi"
                           : st & (1u << CHUTE_ARMED)            ? "armed"
                           : st & (1u << CHUTE_CUT)              ? "cut"
                                                                 : "stowed";
        a.button(x + 2, row, std::string("    CHUTES ") + what, "chutes", n ? t.fg : t.dim);
    }
}

void groups_box(Area& a, int x, int y, int w, int h, const Snapshot& s, bool two_columns) {
    const Theme& t = a.t;
    a.box(x, y, w, h, "ACTION GROUPS");
    for (int g = 0; g < 10; ++g) {
        const int col = two_columns ? g / 5 : 0, row = two_columns ? g % 5 : g;
        if (y + 1 + row >= y + h - 1) continue;
        const std::optional<bool> on = s.cockpit ? s.cockpit->groups[size_t(g)] : std::nullopt;
        const int cx = x + 2 + col * ((w - 2) / 2);
        a.button(cx, y + 1 + row, fmt::str("[%2d] AG%d", g + 1, g + 1), "ag " + std::to_string(g + 1),
                 on.value_or(false) ? t.good : t.fg, on.value_or(false) ? BOLD : 0);
    }
}

void guard_box(Area& a, int x, int y, int w, int h, const Snapshot& s, const Ui& ui, double now, bool compact) {
    const Theme& t = a.t;
    a.box(x, y, w, h, compact ? "STAGE·ABORT" : "STAGING · ABORT");
    const bool armed = ui.guard.armed(now);
    int row = y + 1;
    for (const char* word : {"STAGE", "ABORT"}) {
        const int end = a.button(x + 2, row, std::string("[ ") + word + " ]", upper(word) == "STAGE" ? "stage" : "abort",
                                 armed ? t.bad : t.fg, BOLD);
        a.text(end + 1, row, armed ? "ARMED" : "LOCKED", armed ? t.bad : t.dim, std::nullopt, armed ? BOLD : 0);
        ++row;
    }
    ++row;
    if (armed) {
        a.text(x + 2, row, fmt::str("armed %.1f s", ui.guard.left(now)), t.bad, std::nullopt, BOLD);
        a.hbar(x + 2, row + 1, w - 4, ui.guard.left(now) / Guard::WINDOW, t.bad);
    } else if (const auto hold = ui.guard.holding(now)) {
        a.text(x + 2, row, "hold F12…", t.warn);
        a.hbar(x + 2, row + 1, w - 4, *hold, t.warn);
    } else {
        if (compact) {
            a.text(x + 2, row, clip(ui.kitty_keys ? "arm: hold F12" : "arm: type STAGE", w - 4), t.dim);
            a.text(x + 2, row + 1, clip(ui.kitty_keys ? "or type STAGE" : "or ABORT on :", w - 4), t.dim);
        } else {
            a.text(x + 2, row, clip(ui.kitty_keys ? "hold F12 1 s to arm" : "type STAGE to arm", w - 4), t.dim);
            a.text(x + 2, row + 1, clip(ui.kitty_keys ? "or type STAGE / ABORT" : "(or ABORT) on the : line", w - 4),
                   t.dim);
        }
    }
    row += 3;
    if (row < y + h - 1 && s.systems && s.systems->current_stage)
        a.text(x + 2, row++, fmt::str("stage %d", *s.systems->current_stage), t.fg);
    if (s.cockpit && s.cockpit->next_known)
        for (const auto& [part, n] : s.cockpit->next_stage) {
            if (row >= y + h - 1) break;
            a.text(x + 2, row++, clip((n > 1 ? std::to_string(n) + "× " : "") + part, w - 4), t.dim);
        }
}

void throttle_box(Area& a, int x, int y, int w, int h, const Snapshot& s, const Ui& ui, bool compact) {
    const Theme& t = a.t;
    a.box(x, y, w, h, "THROTTLE · WARP");
    const double thr = s.nav && !s.eva() ? s.nav->throttle : 0;
    const int bx = x + 12, bw = w - 20;
    a.text(x + 2, y + 1, "THROTTLE", t.dim);
    a.hbar(bx, y + 1, bw, thr, t.acc);
    a.drag(bx, y + 1, bw, "throttle");
    a.text_right(x + w - 2, y + 1, fmt::str("%3.0f %%", thr * 100), t.fg, std::nullopt, BOLD);
    int row = y + 2;
    if (!compact) {
        for (int p = 0; p <= 100; p += 25) {
            const int cx = bx + int(std::lround((bw - 1) * p / 100.0));
            const std::string lab = std::to_string(p);
            a.text(std::min(cx, bx + bw - int(lab.size())), row, lab, t.dim);
        }
        const int cx = a.button(x + 2, row + 1, "[ FULL z ]", "throttle full", t.fg);
        a.button(cx + 2, row + 1, "[ CUT x ]", "throttle cut", t.fg);
        a.text(cx + 15, row + 1, "click or drag the bar; :throttle N", t.dim);
        row += 2;
    }
    std::optional<double> rate = s.warp_rate;
    if (!rate && s.cockpit) rate = s.cockpit->warp_rate;
    const int cur = rate ? warp_index(*rate) : -1;
    int cx = a.text(x + 2, row, "WARP", t.dim) + 2;
    static const char* const names[8] = {"1x", "5x", "10x", "50x", "100x", "1Kx", "10Kx", "100Kx"};
    for (int i = 0; i < 8; ++i) {
        const bool sel = i == cur;
        const std::string lab = std::string(sel ? "(•)" : "( )") + names[i];
        if (cx + int(lab.size()) >= x + w - 1) break;
        cx = a.button(cx, row, lab, "warp " + std::to_string(i), sel ? t.acc : t.fg, sel ? BOLD : 0) + (compact ? 1 : 2);
    }
    if (!compact) a.text_right(x + w - 2, row, ", slower  . faster  / stop", t.dim);
}

// ------------------------------------------------------------------------------------------------- MECHJEB
std::string mj_value(const MechJebReport& r, const std::string& key) {
    const MjField* f = mj_field(key);
    if (f) {
        if (const auto n = r.number(key)) return mj_format(*f, *n) + (*f->unit ? std::string(" ") + f->unit : "");
    }
    return r.text(key).value_or("--");
}

void mj_feedback(Area& a, int x, int y, const Ui& ui, const std::string& id, double now) {
    const auto f = ui.mj.feedback(id, now);
    if (f == MechJebInput::Feedback::Sent) a.text(x, y, "sent", a.t.acc);
    else if (f == MechJebInput::Feedback::Rejected) a.text(x, y, "rejected", a.t.warn, std::nullopt, BOLD);
}

void mj_page_rows(Area& a, int x, int y, int w, int h, const Snapshot& s, const Ui& ui, double now) {
    const Theme& t = a.t;
    const MechJebReport& r = *s.mechjeb;
    const MjPage page = ui.mj.page();
    const auto rows = mj_rows(page, &r);
    const int label_w = std::min(30, w / 2 - 2);
    const int vx = x + label_w + 1;
    const int sel = ui.mj_list ? -1 : std::clamp(ui.mj_row, 0, std::max(0, int(rows.size()) - 1));
    const int first = sel >= h ? sel - h + 1 : 0;
    for (int i = first; i < int(rows.size()) && i - first < h; ++i) {
        const MjRow& row = rows[size_t(i)];
        const int yy = y + i - first;
        if (i == sel) a.select(x - 1, yy, w + 2);
        const Rgb lc = row.kind == MjRow::Readout ? t.dim : t.fg;
        if (row.kind != MjRow::Action && row.kind != MjRow::Arm) a.text(x, yy, clip(row.label, label_w), lc);
        switch (row.kind) {
            case MjRow::Arm: {
                const bool armed = ui.mj.armed(now);
                const int end = a.button(x, yy, "[ ARM ]", "mj arm", armed ? t.bad : t.fg, BOLD);
                a.text(end + 1, yy, armed ? fmt::str("ARMED %.1f s", ui.mj.armed_left(now)) : "engage needs ARM first",
                       armed ? t.bad : t.dim);
                break;
            }
            case MjRow::Flag: {
                const auto f = r.flag(row.key);
                a.button(vx, yy, check(f), "mj flag " + row.key, f.value_or(false) ? t.good : t.fg);
                mj_feedback(a, vx + 5, yy, ui, row.key, now);
                break;
            }
            case MjRow::Number: {
                int cx = a.button(vx, yy, "[-]", "mj step " + row.key + " -1", t.dim);
                cx = a.button(cx + 1, yy, pad(mj_value(r, row.key), 14), "mj edit " + row.key, t.fg, BOLD);
                cx = a.button(cx + 1, yy, "[+]", "mj step " + row.key + " +1", t.dim);
                mj_feedback(a, cx + 1, yy, ui, row.key, now);
                break;
            }
            case MjRow::Path:
            case MjRow::Choice: {
                const int cur = int(r.number(row.key).value_or(0));
                std::string legend;
                int prev = 0, next = 0;
                if (row.kind == MjRow::Path) {
                    legend = cur >= 0 && cur < 3 ? MJ_PATHS[cur] : "--";
                    prev = (cur + 2) % 3, next = (cur + 1) % 3;
                } else {
                    const auto& c = *mj_row_choices(row.key);
                    legend = mj_choice_legend(c, cur);
                    size_t k = 0;
                    while (k < c.size() && c[k].value != cur) ++k;
                    if (k >= c.size()) k = 0;
                    if (!c.empty()) prev = c[(k + c.size() - 1) % c.size()].value, next = c[(k + 1) % c.size()].value;
                }
                const std::string pre = row.kind == MjRow::Path ? "mj path " : "mj choice " + row.key + " ";
                int cx = a.button(vx, yy, "◂", pre + std::to_string(prev), t.dim);
                cx = a.text(cx + 1, yy, pad(upper(legend), 18), t.fg, std::nullopt, BOLD);
                a.button(cx + 1, yy, "▸", pre + std::to_string(next), t.dim);
                break;
            }
            case MjRow::Action: {
                const MjActionInfo& info = mj_actions()[size_t(row.index)];
                const int end = a.button(x, yy, std::string("[ ") + info.legend + " ]", "mj do " + row.key,
                                         info.arm ? t.warn : t.acc, BOLD);
                if (info.arm && !ui.mj.armed(now)) a.text(end + 1, yy, "needs ARM", t.dim);
                mj_feedback(a, end + 11, yy, ui, "action:" + std::to_string(row.index), now);
                break;
            }
            case MjRow::Readout: a.text(vx, yy, clip(mj_value(r, row.key), w - label_w - 1), t.fg); break;
        }
    }
    if (rows.empty()) a.text(x, y, "this MechJeb reports nothing for the page", t.dim);
}

// ------------------------------------------------------------------------------------------------- VESSEL
void wire_view(Area& a, int x, int y, int cw, int ch, const VesselWire& wire, double now) {
    Braille br(cw, ch);
    const double spin = std::fmod(now * 12.0, 360.0);
    const WireProjection pj = fit_vessel_wire(wire, 1, 1, br.width() - 2, br.height() - 2, spin);
    for (const WirePart& part : wire.parts) {
        const ksphmi::Rgb pc = vv_part_color(part, VesselMode::Fuel);
        const Rgb c{pc.r, pc.g, pc.b};
        for (uint32_t e = part.first_edge; e < part.first_edge + part.edges && e < wire.edges.size(); ++e) {
            const auto& ed = wire.edges[e];
            if (ed[0] >= wire.points.size() || ed[1] >= wire.points.size()) continue;
            const Vec3f& p = wire.points[ed[0]];
            const Vec3f& q = wire.points[ed[1]];
            const Point2 s0 = pj(p[0], p[1], p[2]), s1 = pj(q[0], q[1], q[2]);
            br.line(s0.first, s0.second, s1.first, s1.second, c);
        }
    }
    br.blit(a.b, a.tier, a.ox + x, a.oy + y);
}

void parts_summary(Area& a, int x, int y, int w, int h, const VesselWire& wire) {
    const Theme& t = a.t;
    int active = 0, dead = 0, hot = 0, empty = 0;
    int hottest = 0;
    for (const WirePart& p : wire.parts) {
        active += p.state == 'a';
        dead += p.state == 'x';
        hot += p.heat >= 500;
        empty += p.fuel == 0;
        hottest = std::max(hottest, p.heat);
    }
    int row = y;
    a.text(x, row++, fmt::str("%zu parts · %zu engines", wire.parts.size(), wire.engines.size()), t.fg);
    if (row < y + h) a.text(x, row++, fmt::str("%d active  %d dead  %d empty tanks", active, dead, empty), t.fg);
    if (row < y + h)
        a.text(x, row++, fmt::str("hottest part %d %% of its limit", hottest / 10),
               hottest >= 800 ? t.bad : hottest >= 500 ? t.warn : t.fg);
    if (row < y + h && hot) a.text(x, row++, fmt::str("%d parts above half their limit", hot), t.warn);
    if (row < y + h) a.text(x, row++, clip("colours: fuel left (blue empty → yellow full)", w), t.dim);
}

// ------------------------------------------------------------------------------------------------- facilities
void ship_screen(SceneContext& c) {
    Area& a = c.a;
    const Theme& t = a.t;
    const ShipReport& r = *c.s.ship;
    const bool compact = c.compact();
    const int W = c.W, top = compact ? 1 : 2, bottom = c.H - 3;
    const std::string fac = upper(r.facility.empty() ? "editor" : r.facility);
    a.box(compact ? 0 : 1, top, compact ? W : W - 2, bottom - top + 1,
          fac + " · " + upper(r.name.empty() ? "untitled" : r.name));
    const int x = compact ? 2 : 4;
    int row = top + 1;
    a.text(x, row++, clip(r.situation_label(), W - 6), t.acc, std::nullopt, BOLD);
    // the change readout (docs/hmi.rst "Change readout"): what the last edit did, for SHIP_CHANGE_SECONDS
    if (c.s.ship_change) {
        const auto items = change_items(*c.s.ship_change, c.v.atmosphere_dv, c.v.twr);
        if (!items.empty()) a.text(x, row++, clip("LAST EDIT  " + change_line(items), W - 6), t.hero, std::nullopt, BOLD);
    }
    auto num = [](const std::optional<double>& v, const char* f) { return v ? fmt::str(f, *v) : std::string("--"); };
    auto cnt = [](const std::optional<int>& v) { return v ? std::to_string(*v) : std::string("--"); };
    // the facility limits beside the figures (docs/hmi.rst "Facility limits"; plugin 0.19.40.0+, not in sandbox)
    auto lim = [&r](const char* key) {
        const std::string s = limit_suffix(r, key);
        return s.empty() ? s : " " + s;
    };
    const std::string facts = "MASS " + num(r.mass, "%.1f t") + lim("mass") + "   DRY " + num(r.dry, "%.1f t") +
                              "   COST " + (r.cost ? money(*r.cost) : "--") + lim("cost") + "   PARTS " + cnt(r.parts) +
                              lim("parts") + "   CREW " + cnt(r.crew) + "/" + cnt(r.seats) + "   ENGINES " +
                              cnt(r.engines);
    const bool over = over_limit(r, "mass") || over_limit(r, "cost") || over_limit(r, "parts");
    a.text(x, row++, clip(facts, W - 6), over ? t.bad : t.fg);
    if (!compact && (r.height || r.width))
        a.text(x, row++, "HEIGHT " + num(r.height, "%.1f m") + lim("height") + "   WIDTH " + num(r.width, "%.1f m") +
                             lim("width"),
               over_limit(r, "height") || over_limit(r, "width") ? t.bad : t.fg);
    // the pre-launch checklist (docs/hmi.rst "Pre-launch checklist"): its summary, then what fails or warns, failures
    // first; shown only when the plugin sends checks or limits (0.19.40.0+), so an older plugin's screen is unchanged
    if (r.has_checks || r.has_limits) {
        const auto items = preflight_checklist(r, c.v.twr);
        const CheckLevel worst = checklist_worst(items);
        auto tone = [&t](CheckLevel l) { return l == CheckLevel::Bad ? t.bad : l == CheckLevel::Warn ? t.warn : l == CheckLevel::Ok ? t.good : t.dim; };
        a.text(x, row++, clip("CHECKS  " + checklist_summary(items), W - 6), tone(worst), std::nullopt, BOLD);
        const auto problems = checklist_problems(items);
        const size_t shown = compact ? std::min<size_t>(problems.size(), 2) : std::min<size_t>(problems.size(), 5);
        for (size_t i = 0; i < shown && row < bottom - 3; ++i) {
            const ChecklistItem& p = problems[i];
            std::string ln = (p.level == CheckLevel::Bad ? "  FAIL  " : "  WARN  ") + p.label;
            if (!p.reason.empty()) ln += "  " + p.reason;
            if (i + 1 == shown && problems.size() > shown) ln += fmt::str("   +%zu more", problems.size() - shown);
            a.text(x, row++, clip(ln, W - 6), tone(p.level));
        }
    }
    ++row;
    a.text(x, row++, compact ? "STG   ΔV m/s  ΔV vac   TWR   BURN" : "STAGE     ΔV m/s     ΔV vac       TWR      BURN   EVENTS",
           t.dim, std::nullopt, BOLD);
    for (const StageReport& st : r.stages) {
        if (row >= bottom - 1) break;
        auto f = [](double v, int d) { return std::isfinite(v) ? grouped(v, d) : std::string("--"); };
        std::string ev;
        for (const StageEvent& e : st.events) ev += (ev.empty() ? "" : ", ") + std::to_string(e.count) + " " + e.kind;
        const std::string ln =
            compact ? fmt::str("%3d %9s %8s %5s %6s", st.stage, f(st.delta_v, 0).c_str(), f(st.delta_v_vac, 0).c_str(),
                               std::isfinite(st.twr) ? fmt::str("%.2f", st.twr).c_str() : "--",
                               std::isfinite(st.burn) && st.burn > 0 ? fmt::mmss(st.burn).c_str() : "--")
                    : fmt::str("%5d %10s %10s %9s %9s   ", st.stage, f(st.delta_v, 0).c_str(),
                               f(st.delta_v_vac, 0).c_str(), std::isfinite(st.twr) ? fmt::str("%.2f", st.twr).c_str() : "--",
                               std::isfinite(st.burn) && st.burn > 0 ? fmt::mmss(st.burn).c_str() : "--") + ev;
        a.text(x, row++, clip(ln, W - 6), t.fg);
    }
    if (r.delta_v_pending) a.text(x, row++, "delta-v: KSP is still computing", t.warn);
    a.text(x, bottom - 1,
           clip("TOTAL ΔV " + grouped(r.total_delta_v(), 0) + " m/s   (vacuum " + grouped(r.total_delta_v_vac(), 0) +
                    " m/s)   read-only: the editor is driven in the game",
                W - 6),
           t.dim);
}

void tracking_screen(SceneContext& c) {
    Area& a = c.a;
    const Theme& t = a.t;
    const Fleet& f = *c.s.fleet;
    const bool compact = c.compact();
    const int W = c.W, top = compact ? 1 : 2, bottom = c.H - 3;
    const int lw = compact ? W : 78, x0 = compact ? 0 : 1;
    const int vessel_h = compact ? bottom - top + 1 - 6 : bottom - top + 1;
    a.box(x0, top, lw, vessel_h, "TRACKING STATION · FLEET");
    int row = top + 1;
    a.text(x0 + 2, row++, compact ? "VESSEL            TYPE   BODY     ORBIT" :
                                    "VESSEL                    TYPE     SITUATION    BODY      AP / PE           CREW",
           t.dim, std::nullopt, BOLD);
    for (const FleetVessel& v : f.vessels) {
        if (row >= top + vessel_h - 1) break;
        const std::string orbit = v.situation == "orbiting" || v.situation == "sub_orbital" || v.situation == "escaping"
                                      ? fmt::distance(v.apoapsis) + " / " + fmt::distance(v.periapsis)
                                      : fmt::situation(v.situation);
        const std::string ln =
            compact ? pad(clip(v.name, 17), 18) + pad(clip(v.type, 6), 7) + pad(clip(fmt::body(v.body), 8), 9) + orbit
                    : pad(clip(v.name, 25), 26) + pad(clip(v.type, 8), 9) + pad(clip(fmt::situation(v.situation), 12), 13) +
                          pad(clip(fmt::body(v.body), 9), 10) + pad(clip(orbit, 17), 18) + std::to_string(v.crew);
        a.text(x0 + 2, row++, clip(ln, lw - 4), v.decaying() ? t.warn : t.fg);
    }
    if (f.vessels.empty()) a.text(x0 + 2, row, "no vessels", t.dim);
    // the program and its contracts
    const int px = compact ? 0 : 80, py = compact ? top + vessel_h : top, pw = compact ? W : W - 81,
              ph = compact ? 6 : bottom - top + 1;
    a.box(px, py, pw, ph, "PROGRAM");
    row = py + 1;
    std::string prog;
    if (f.funds) prog += "FUNDS " + money(*f.funds) + "  ";
    if (f.science) prog += fmt::str("SCI %.0f  ", *f.science);
    if (f.reputation) prog += fmt::str("REP %.0f", *f.reputation);
    a.text(px + 2, row++, clip(prog.empty() ? "sandbox" : prog, pw - 4), t.fg, std::nullopt, BOLD);
    if (f.contracts) a.text(px + 2, row++, fmt::str("%d active contracts", *f.contracts), t.dim);
    for (const FleetContract& ct : f.contract_list) {
        if (row >= py + ph - 1) break;
        std::string ln = ct.title;
        if (ct.deadline) ln += "  · due " + fmt::countdown(*ct.deadline - f.ut);
        a.text(px + 2, row++, clip(ln, pw - 4), t.fg);
        if (!compact && !ct.requirement.empty() && row < py + ph - 1)
            a.text(px + 4, row++, clip("[ ] " + ct.requirement, pw - 6), t.dim);
    }
}

}  // namespace

// ================================================================================================= scenes
void cockpit_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Ui& ui = c.ui;
    const double now = c.v.now;
    const std::string gate = gate_refusal(&s, ui.shortcuts, now);
    if (c.compact()) {
        sas_box(a, 0, 1, 20, 12, s, ui, now, true);
        systems_box(a, 20, 1, 22, 12, s, ui, now);
        groups_box(a, 42, 1, 18, 12, s, false);
        guard_box(a, 60, 1, 20, 12, s, ui, now, true);
        throttle_box(a, 0, 13, 80, 4, s, ui, true);
        log_box(a, 0, 17, 80, 5, ui, gate.empty() ? "" : "commands refused: " + gate);
        return;
    }
    sas_box(a, 1, 2, 29, 14, s, ui, now, false);
    systems_box(a, 31, 2, 29, 14, s, ui, now);
    groups_box(a, 61, 2, 28, 14, s, true);
    guard_box(a, 90, 2, 29, 14, s, ui, now, false);
    throttle_box(a, 1, 16, 118, 6, s, ui, false);
    log_box(a, 1, 22, 118, 16, ui,
            gate.empty() ? "keys: 1-0 SAS modes  r g u b p a switches  t SAS  z/x throttle  , . / warp  : command line"
                         : "commands refused: " + gate);
}

void mechjeb_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Theme& t = a.t;
    const Ui& ui = c.ui;
    const double now = c.v.now;
    const bool compact = c.compact();
    const int top = compact ? 1 : 2, h = compact ? 21 : 36;
    const int lw = compact ? 24 : 30, px = compact ? 24 : 32, pw = compact ? 56 : 87;
    const int lx = compact ? 0 : 1;
    const MechJebReport* r = s.mechjeb && s.mechjeb->ok() ? s.mechjeb.get() : nullptr;
    const int cur = int(ui.mj.page()) - 1;
    a.box(lx, top, lw, h, ui.mj_list ? "MODULES ◂" : "MODULES");
    const int step = compact ? 2 : 3;
    for (int i = 0; i < MJ_MODULE_COUNT; ++i) {
        const int y = top + 1 + i * step;
        if (y >= top + h - 1) break;
        const bool sel = i == cur;
        if (sel) a.select(lx + 1, y, lw - 2);
        const auto engaged = r ? mj_module_engaged(i, *r) : std::nullopt;
        const auto unavailable = r ? mj_module_unavailable(i, *r, s) : std::nullopt;
        const Rgb col = unavailable ? t.dim : sel ? t.acc : t.fg;
        a.button(lx + 2, y, clip(upper(MJ_MODULES[i].title), lw - 6),
                 std::string("mj page ") + mj_page_name(MjPage(i + 1)), col, sel ? BOLD : 0);
        if (engaged) a.text_right(lx + lw - 2, y, *engaged ? "●" : "○", *engaged ? t.good : t.dim);
        if (!compact && y + 1 < top + h - 1)
            a.text(lx + 4, y + 1, clip(unavailable ? *unavailable : MJ_MODULES[i].summary, lw - 6), t.dim);
    }
    const std::string title = cur >= 0 && cur < MJ_MODULE_COUNT ? upper(MJ_MODULES[cur].title) : "MECHJEB";
    a.box(px, top, pw, h, title + (ui.mj_list ? "" : " ◂"));
    const int x = px + 2, w = pw - 4;
    if (!s.mechjeb || s.mechjeb->status != MechJebReport::Status::Ok) {
        std::string why = s.mechjeb_problem.empty() ? "no MechJeb data yet" : s.mechjeb_problem;
        if (s.mechjeb && s.mechjeb->status == MechJebReport::Status::Missing) why = "MechJeb is not installed";
        if (s.mechjeb && s.mechjeb->status == MechJebReport::Status::NoCore) why = "this vessel has no MechJeb core";
        if (s.mechjeb && s.mechjeb->status == MechJebReport::Status::Error) why = "MechJeb error: " + s.mechjeb->error;
        a.text(x, top + 2, clip(why, w), t.dim);
        a.text(x, top + 4, clip("the page fills in when the game reports MechJeb (KSPHMIFlight.MechJebReport)", w), t.dim);
        return;
    }
    int row = top + 1;
    std::string status = mechjeb_status(ui.mj.page(), *r);
    if (status.empty() && cur >= 0 && cur < MJ_MODULE_COUNT) {
        const auto on = mj_module_engaged(cur, *r);
        status = on && *on ? MJ_MODULES[cur].state : "IDLE";
    }
    a.text(x, row++, clip("STATUS  " + status, w), t.acc, std::nullopt, BOLD);
    if (ui.mj.page() == MjPage::Rendezvous) {
        const std::string m = mj_rendezvous_message(*r);
        if (!m.empty()) a.text(x, row++, clip(m, w), t.warn);
    }
    const std::string notice = ui.mj.notice(now);
    if (!notice.empty()) a.text(x, row++, clip(notice, w), t.warn, std::nullopt, BOLD);
    ++row;
    const int foot = compact ? 1 : 2;
    const Keypad& kp = ui.mj.keypad();
    const int pad_rows = kp.is_open() ? 3 : 0;
    mj_page_rows(a, x, row, w, top + h - 1 - foot - pad_rows - row, s, ui, now);
    if (kp.is_open()) {
        const int y = top + h - 1 - foot - pad_rows;
        const MjField* f = mj_field(kp.key());
        a.box(x - 1, y, w + 2, 3, "EDIT " + std::string(f ? f->label : kp.key().c_str()));
        int cx = a.text(x + 1, y + 1, kp.text(), t.fg, std::nullopt, BOLD);
        a.put(cx, y + 1, U' ', t.bg, t.acc, a.tier == Tier::T0 ? REVERSE : 0);
        if (f && *f->unit) a.text(cx + 2, y + 1, f->unit, t.dim);
        a.text_right(x + w - 1, y + 1, kp.error().empty() ? "Enter sets · Esc cancels" : kp.error(),
                     kp.error().empty() ? t.dim : t.warn);
    }
    a.text(x, top + h - 2,
           clip(ui.mj_list ? "↑↓ module  Enter/→ page  Tab page" : "↑↓ row  ←→ step / choose  Enter toggle / edit  Esc list",
                w),
           t.dim);
    if (!compact) {
        const std::string gate = gate_refusal(&s, ui.shortcuts, now);
        if (!gate.empty()) a.text(x, top + h - 3, clip("commands refused: " + gate, w), t.warn);
    }
}

void contracts_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Theme& t = a.t;
    const Ui& ui = c.ui;
    const bool compact = c.compact();
    const int top = compact ? 1 : 2, h = compact ? 21 : 36;
    const int lx = compact ? 0 : 1, lw = compact ? 34 : 58, dx = lx + lw, dw = (compact ? 80 : 119) - dx;
    if (!s.contracts) {
        a.box(lx, top, (compact ? 80 : 118), h, "CONTRACTS");
        a.text(lx + 2, top + 2, clip(s.contracts_problem.empty() ? "no contract data yet" : s.contracts_problem, 70), t.dim);
        return;
    }
    const ContractsReport& r = *s.contracts;
    const auto list = contracts_by_deadline(r);
    const double ut = now_ut(s, r.ut);
    std::string head = "CONTRACTS · " + upper(r.mode);
    a.box(lx, top, lw, h, head);
    int row = top + 1;
    std::string prog;
    if (r.funds) prog += "FUNDS " + money(*r.funds) + "  ";
    if (r.science) prog += fmt::str("SCI %.0f  ", *r.science);
    if (r.reputation) prog += fmt::str("REP %.0f", *r.reputation);
    if (!prog.empty()) a.text(lx + 2, row++, clip(prog, lw - 4), t.fg, std::nullopt, BOLD);
    const int sel = list.empty() ? -1 : std::clamp(ui.contract, 0, int(list.size()) - 1);
    const int rows = top + h - 1 - row;
    const int first = sel >= rows ? sel - rows + 1 : 0;
    for (int i = first; i < int(list.size()) && row < top + h - 1; ++i, ++row) {
        const Contract& ct = *list[size_t(i)];
        if (i == sel) a.select(lx + 1, row, lw - 2);
        const Rgb col = !ct.active() ? t.dim : ct.failing() ? t.bad : i == sel ? t.acc : t.fg;
        std::string right;
        if (ct.active() && ct.deadline) right = fmt::countdown(*ct.deadline - ut);
        else if (!ct.active()) right = contract_status_label(ct.status);
        const int rw = int(right.size());
        a.button(lx + 2, row, clip(fmt::str("%d/%d ", ct.done(), ct.required()) + ct.title, lw - 6 - rw),
                 "contract " + std::to_string(i), col, i == sel ? BOLD : 0);
        if (rw) a.text_right(lx + lw - 2, row, right, ct.active() && ct.deadline && *ct.deadline - ut < 86400 ? t.warn : t.dim);
    }
    if (list.empty()) a.text(lx + 2, row, "no contracts", t.dim);
    // the selected contract
    a.box(dx, top, dw, h, "REQUIREMENTS");
    if (sel < 0) return;
    const Contract& ct = *list[size_t(sel)];
    const int x = dx + 2, w = dw - 4;
    row = top + 1;
    a.text(x, row++, clip(ct.title, w), t.fg, std::nullopt, BOLD);
    a.text(x, row++, clip(stars(ct.prestige) + "  " + ct.agent + "  · " + contract_status_label(ct.status), w), t.dim);
    if (ct.deadline) a.text(x, row++, clip("deadline in " + fmt::countdown(*ct.deadline - ut), w), t.fg);
    ++row;
    const int reward_rows = compact ? 2 : 4;
    for (const ContractParam& p : ct.params) {
        if (row >= top + h - 1 - reward_rows) break;
        const char* box = p.state == ContractParam::State::Complete ? "[x] " : p.state == ContractParam::State::Failed ? "[!] " : "[ ] ";
        const Rgb col = p.state == ContractParam::State::Complete ? t.good : p.state == ContractParam::State::Failed ? t.bad : t.fg;
        const int ind = std::min(p.depth, 4) * 2;
        a.text(x + ind, row++, clip(box + p.title + (p.optional ? " (optional)" : ""), w - ind), col);
    }
    row = top + h - 1 - reward_rows;
    auto rewards = [&](double funds, double sci, double rep) {
        std::string out;
        if (funds) out += "√" + money(funds) + "  ";
        if (sci) out += fmt::str("%.0f sci  ", sci);
        if (rep) out += fmt::str("%.0f rep", rep);
        return out.empty() ? std::string("--") : out;
    };
    a.text(x, row++, clip("ON COMPLETION  " + rewards(ct.completion, ct.science, ct.reputation), w), t.good);
    if (!compact) a.text(x, row++, clip("ADVANCE        " + rewards(ct.advance, 0, 0), w), t.fg);
    a.text(x, row++, clip("ON FAILURE     " + rewards(ct.failure, 0, ct.reputation_failure), w), t.warn);
    if (!compact) a.text(x, row, "↑↓ select · read-only (accept and decline in the game)", t.dim);
}

void vessel_scene(SceneContext& c) {
    Area& a = c.a;
    const Snapshot& s = c.s;
    const Theme& t = a.t;
    const bool compact = c.compact();
    const int top = compact ? 1 : 2, h = compact ? 21 : 36;
    const int vw = compact ? 30 : 58, rx = (compact ? 0 : 1) + vw, rw = (compact ? 80 : 119) - rx;
    const int vx = compact ? 0 : 1;
    a.box(vx, top, vw, h, "VESSEL · " + upper(s.vessel));
    if (s.vessel_wire && !s.vessel_wire->parts.empty()) {
        // labels first: the braille only fills blank cells
        if (!compact) parts_summary(a, vx + 2, top + h - 6, vw - 4, 5, *s.vessel_wire);
        wire_view(a, vx + 1, top + 1, vw - 2, compact ? h - 2 : h - 8, *s.vessel_wire, c.v.now);
    } else {
        a.text(vx + 2, top + 2, "no vessel wireframe", t.dim);
        a.text(vx + 2, top + 3, clip("(KSPHMIFlight.VesselWire, plugin 0.19.10)", vw - 4), t.dim);
    }
    const int res_h = compact ? 8 : 12;
    a.box(rx, top, rw, res_h, "RESOURCES");
    resources(a, rx + 2, top + 1, rw - 4, res_h - 2, s, compact);
    a.box(rx, top + res_h, rw, h - res_h, "STAGES");
    staging(a, rx + 2, top + res_h + 1, rw - 4, h - res_h - 3, s);
}

namespace {
/// The picture's cells inside `max_cols` x `max_rows` for a frame of fw x fh pixels: a cell is about twice as tall as
/// it is wide, so a 16:9 frame takes 16 columns for every 4.5 rows.
std::pair<int, int> picture_cells(int max_cols, int max_rows, int fw, int fh) {
    if (fw <= 0 || fh <= 0) fw = 16, fh = 9;
    int cols = int(std::lround(max_rows * 2.0 * fw / fh)), rows = max_rows;
    if (cols > max_cols) cols = max_cols, rows = std::max(1, int(std::lround(max_cols * fh / (2.0 * fw))));
    return {cols, rows};
}
}  // namespace

void cameras_scene(SceneContext& c) {
    Area& a = c.a;
    const Theme& t = a.t;
    const Ui& ui = c.ui;
    const bool compact = c.compact();
    const int top = compact ? 1 : 2, h = compact ? 21 : 36, x0 = compact ? 0 : 1, w = compact ? 80 : 118;
    a.box(x0, top, w, h, "CAMERAS");
    const CameraFeedState* st = ui.cameras.get();
    const int hint_row = top + h - 2;
    if (!st || st->link != CameraFeedState::Link::Linked) {
        int row = top + 1;
        if (!st || st->link == CameraFeedState::Link::Off) a.text(x0 + 2, row, "no camera link", t.dim);
        else if (st->link == CameraFeedState::Link::Connecting) a.text(x0 + 2, row, "connecting to the game's camera feed…", t.dim);
        else a.text(x0 + 2, row, clip("camera feed unreachable: " + st->problem, w - 4), t.warn);
        a.text(x0 + 2, hint_row, clip("the vessel's cameras stream from KSPSerialIO (TCP 50004) while this scene shows", w - 4), t.dim);
        return;
    }
    const CameraInfo* cam = st->current();
    const auto frame = st->frame;
    // Line 1: the vessel, the camera and the stream's numbers.
    std::string info = "VESSEL " + upper(st->list.vessel);
    if (cam) info += " · " + upper(cam->name);
    a.text(x0 + 2, top + 1, clip(info, w - 4), t.fg, std::nullopt, BOLD);
    if (frame && !compact) {
        const double age = st->frame_age(c.v.now);
        a.text_right(x0 + w - 2, top + 1,
                     fmt::str("%dx%d  %.1f fps  %.0f KB  %.1f s", frame->w, frame->h, st->fps, st->kb_per_frame,
                              std::max(0.0, age)),
                     t.dim);
    }

    // The picture area and the list: the standard layout lists the cameras under the picture, the compact one beside.
    const int area_rows = compact ? 16 : 27, area_cols = compact ? 56 : 116;
    const auto [cols, rows] = picture_cells(area_cols, area_rows, frame ? frame->w : 16, frame ? frame->h : 9);
    const int px = compact ? x0 + 1 : x0 + 1 + (area_cols - cols) / 2, py = top + 2;
    const Pictures mode = c.v.pictures;
    if (mode == Pictures::Off) {
        a.text(px + 1, py + 1, clip("pictures need a colour terminal (t1 or better)", cols - 2), t.dim);
    } else if (!frame) {
        const std::string why = st->status.state == "paused" && !st->status.reason.empty()
                                    ? "camera paused: " + st->status.reason
                                    : st->list.cameras.empty() ? std::string() : "waiting for the first frame…";
        if (!why.empty()) a.text(px + 1, py + rows / 2, clip(why, cols - 2), t.dim);
    } else if (mode == Pictures::Kitty || mode == Pictures::Sixel) {
        a.fill(px, py, cols, rows, t.bg);  // blank cells under the image
        if (c.v.picture) *c.v.picture = PicturePlace{a.ox + px, a.oy + py, cols, rows, frame};
    } else {
        draw_picture(a.b, a.ox + px, a.oy + py, cols, rows, frame->pixels, frame->w, frame->h, mode == Pictures::Cells);
    }

    // The camera list (click a row, or ↑↓).
    const int lx = compact ? px + cols + 2 : x0 + 2, lw = compact ? x0 + w - 2 - lx : w - 4;
    int row = compact ? py : py + area_rows + 1;
    const int last = hint_row - 1;
    if (st->listed && st->list.cameras.empty()) a.text(lx, row, clip("this vessel has no cameras", lw), t.dim);
    for (size_t i = 0; i < st->list.cameras.size() && row < last; ++i, ++row) {
        const CameraInfo& ci = st->list.cameras[i];
        const bool sel = int(i) == st->selected;
        if (sel) a.select(lx - 1, row, lw + 1);
        const std::string ln = compact ? std::to_string(i + 1) + " " + ci.name
                                       : std::to_string(i + 1) + "  " + pad(camera_kind_label(ci.kind), 16) +
                                             pad(clip(ci.name, 31), 32) + ci.part;
        a.text(lx, row, clip(ln, lw), sel ? t.acc : t.fg, std::nullopt, sel ? BOLD : 0);
        a.hit(lx - 1, row, lw + 1, "camera " + std::to_string(i + 1));
    }
    if (compact && cam) a.text(lx, std::min(last, py + rows - 1), clip(camera_kind_label(cam->kind), lw), t.dim);
    a.text(x0 + 2, hint_row,
           clip(std::string("↑↓ or :camera N picks the camera · picture: ") + pictures_name(mode), w - 4), t.dim);
}

bool facility_scene(SceneContext& c) {
    if (c.s.state != State::NoVessel) return false;
    if (c.s.ship) {
        ship_screen(c);
        return true;
    }
    if (c.s.fleet) {
        tracking_screen(c);
        return true;
    }
    return false;
}

}  // namespace ksphmi::tui
