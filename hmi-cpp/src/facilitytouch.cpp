#include "facilitytouch.hpp"

#include <algorithm>
#include <cmath>

#include "contractscene.hpp"
#include "fmt.hpp"
#include "scenes.hpp"
#include "shipreport.hpp"
#include "theme.hpp"

namespace ksphmi {

namespace {

struct KeyInfo {
    TouchKey key;
    const char* target;
    const char* legend;
};
constexpr KeyInfo KEYS[TOUCH_KEYS] = {
    {TouchKey::SpaceCenter, "space_center", "SPACE CENTER"},
    {TouchKey::Vab, "vab", "VAB"},
    {TouchKey::Sph, "sph", "SPH"},
    {TouchKey::LaunchPad, "launchpad", "LAUNCH PAD"},
    {TouchKey::Runway, "runway", "RUNWAY"},
    {TouchKey::TrackingStation, "tracking_station", "TRACKING STATION"},
    {TouchKey::MissionControl, "mission_control", "MISSION CONTROL"},
    {TouchKey::AstronautComplex, "astronaut_complex", "ASTRONAUT COMPLEX"},
    {TouchKey::Research, "research", "R&D"},
    {TouchKey::Administration, "administration", "ADMINISTRATION"},
    {TouchKey::PageBuild, "", "BUILD"},
    {TouchKey::PageActions, "", "ACTIONS"},
    {TouchKey::PageCrew, "", "CREW & CARGO"},
    {TouchKey::Launch, "launch", "LAUNCH!"},
    {TouchKey::ContractsNext, "", "MORE CONTRACTS"},
};

bool is_dialog(const std::string& scene) {
    return scene == "mission_control" || scene == "astronaut_complex" || scene == "research" || scene == "administration";
}

bool is_page(TouchKey k) { return k == TouchKey::PageBuild || k == TouchKey::PageActions || k == TouchKey::PageCrew; }

/// The editor page a key opens, as KSPSerialIO's EditorPages ("construction", "actions", "crew").
const char* page_mode(TouchKey k) {
    return k == TouchKey::PageActions ? "actions" : k == TouchKey::PageCrew ? "crew" : "construction";
}
int page_index(const std::string& mode) { return mode == "actions" ? 1 : mode == "crew" || mode == "cargo" ? 2 : 0; }

std::string upper(std::string s) {
    for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

/// "Vehicle Assembly Building" for a context scene, "" when unknown.
std::string place_title(const std::string& scene) {
    if (scene == "space_center") return "KERBAL SPACE CENTER";
    if (const View* v = find_view(scene)) return upper(v->title);
    return "";
}

}  // namespace

const char* touch_key_target(TouchKey k) { return KEYS[static_cast<int>(k)].target; }
const char* touch_key_legend(TouchKey k) { return KEYS[static_cast<int>(k)].legend; }

std::optional<TouchKey> touch_key_for_place(const std::string& scene) {
    if (scene.empty()) return std::nullopt;
    for (const KeyInfo& i : KEYS)
        if (*i.target && scene == i.target) return i.key;
    return std::nullopt;
}

TouchPanel touch_panel_kind(const Snapshot& s) {
    if (s.state == State::NoVessel) {
        if (s.scene == "vab" || s.scene == "sph") return TouchPanel::Editor;
        if (s.scene == "space_center" || s.scene == "tracking_station" || is_dialog(s.scene)) return TouchPanel::Ksc;
    }
    return TouchPanel::Status;
}

TouchPanelLayout touch_panel_layout(const Canvas& c, TouchPanel kind) {
    TouchPanelLayout l;
    l.kind = kind;
    const double u = c.u, m = 3 * u, w = c.w - 2 * m, gap = 3 * u;
    l.title = Rect::f(m, 1.5 * u, w, 11 * u);
    // The reply line and SPACE CENTER sit at the bottom, where the thumb rests; the groups share what is left.
    l.notice = Rect::f(m, c.h - 13.5 * u, w, 11 * u);
    // Below the group's title band in every skin (KSP1's bar ends 4.1u down, Classic's title about 3.6u).
    l.notice_text = Rect::f(l.notice.x + 2 * u, l.notice.y + 5 * u, l.notice.w - 4 * u, l.notice.h - 6.2 * u);
    if (kind == TouchPanel::Status) {
        l.info = Rect::f(m, l.title.bottom() + gap, w, l.notice.y - gap - (l.title.bottom() + gap));
        // K1-04 / K2-45 (visual QA 2026-12-06): the lamp, the state word and up to four lines (44.5u from the lamp's
        // top to the last line) are centred in STATUS; they sat in its top half, the lower half empty.
        l.state_lamp = Rect::f(l.info.centerx() - 14 * u, l.info.centery() - 22.25 * u, 28 * u, 9 * u);
        return l;
    }
    const Rect home = Rect::f(m + 1.5 * u, l.notice.y - gap - 17 * u, w - 3 * u, 17 * u);
    if (kind == TouchPanel::Editor) {  // LAUNCH! beside SPACE CENTER, the wider of the two
        const double lw = (home.w - 2.4 * u) * .58;
        l.buttons.push_back({TouchKey::Launch, Rect::f(home.x, home.y, lw, home.h)});
        l.buttons.push_back({TouchKey::SpaceCenter, Rect::f(home.x + lw + 2.4 * u, home.y, home.w - lw - 2.4 * u, home.h)});
    } else {
        l.buttons.push_back({TouchKey::SpaceCenter, home});
    }
    const double top = l.title.bottom() + gap, bottom = home.y - gap;
    // A group: its frame, the title band (4.5u) on top, the keys 1.5u inside the frame.
    auto row = [&](const Rect& g, const std::vector<std::pair<TouchKey, double>>& keys, double y, double h) {
        const double inner = g.w - 3 * u, kgap = 2.4 * u;
        double weights = 0;
        for (const auto& k : keys) weights += k.second;
        double x = g.x + 1.5 * u;
        const double room = inner - kgap * double(keys.size() - 1);
        for (const auto& k : keys) {
            const double kw = room * k.second / weights;
            l.buttons.push_back({k.first, Rect::f(x, y, kw, h)});
            x += kw + kgap;
        }
    };
    if (kind == TouchPanel::Ksc) {
        const char* titles[] = {"BUILD", "LAUNCH", "OPERATIONS", "PROGRAM"};
        const std::vector<std::vector<std::pair<TouchKey, double>>> rows = {
            {{TouchKey::Vab, 1}, {TouchKey::Sph, 1}},
            {{TouchKey::LaunchPad, 1}, {TouchKey::Runway, 1}},
            {{TouchKey::TrackingStation, 1}, {TouchKey::MissionControl, 1}},
            {{TouchKey::AstronautComplex, 1.25}, {TouchKey::Research, .6}, {TouchKey::Administration, 1.15}},
        };
        const double gh = (bottom - top - 3 * gap) / 4;
        for (int i = 0; i < 4; ++i) {
            const Rect g = Rect::f(m, top + i * (gh + gap), w, gh);
            l.groups.push_back({g, titles[i]});
            row(g, rows[size_t(i)], g.y + 5.5 * u, g.h - 7 * u);
        }
        return l;
    }
    // The editor (user, 2026-12-05): the craft in two columns on top, the active contracts (what to build for) in
    // the middle, the three pages in one row below them; LAUNCH! and SPACE CENTER at the bottom.
    // PRE-LAUNCH CHECKS right above LAUNCH! (user, 2026-12-12: what fails or warns, with the reason; docs/hmi.rst
    // "Pre-launch checklist"), taken from the contracts list's room.
    const Rect craft = Rect::f(m, top, w, 19 * u);
    l.groups.push_back({craft, "CRAFT"});
    l.info = Rect::f(craft.x + 2 * u, craft.y + 5.5 * u, craft.w - 4 * u, craft.h - 7 * u);
    // The checks (3 lines) and lower page keys keep the contracts list at three a page (the touch keys stay over 90 px).
    const Rect checks = Rect::f(m, bottom - 18.5 * u, w, 18.5 * u);
    const Rect pages = Rect::f(m, checks.y - gap - 16 * u, w, 16 * u);
    const Rect list = Rect::f(m, craft.bottom() + gap, w, pages.y - gap - craft.bottom() - gap);
    l.groups.push_back({list, "ACTIVE CONTRACTS"});
    l.groups.push_back({pages, "EDITOR PAGES"});
    l.groups.push_back({checks, "PRE-LAUNCH CHECKS"});
    l.checks = Rect::f(checks.x + 2 * u, checks.y + 5.5 * u, checks.w - 4 * u, checks.h - 7 * u);
    const double kgap = 2.4 * u, more_h = 9 * u;
    l.buttons.push_back({TouchKey::ContractsNext, Rect::f(list.right() - 1.5 * u - 34 * u, list.bottom() - 1.5 * u - more_h,
                                                          34 * u, more_h)});
    l.contracts = Rect::f(list.x + 2 * u, list.y + 5.5 * u, list.w - 4 * u, list.h - 5.5 * u - 1.5 * u - more_h - 1.2 * u);
    l.contract_h = 10.5 * u;
    const TouchKey keys[] = {TouchKey::PageBuild, TouchKey::PageActions, TouchKey::PageCrew};
    const double kw = (pages.w - 3 * u - 2 * kgap) / 3;
    for (int i = 0; i < 3; ++i)
        l.buttons.push_back({keys[i], Rect::f(pages.x + 1.5 * u + i * (kw + kgap), pages.y + 5.5 * u, kw, pages.h - 7 * u)});
    return l;
}

int touch_contracts_per_page(const TouchPanelLayout& l) {
    return l.contract_h > 0 ? std::max(1, int(l.contracts.h / l.contract_h)) : 1;
}

const std::vector<FleetContract>& touch_contracts(const Snapshot& s) {
    static const std::vector<FleetContract> none;
    return s.fleet ? s.fleet->contract_list : none;
}

namespace {
int contract_pages(const Snapshot& s, int per_page) {
    const int n = int(touch_contracts(s).size());
    return std::max(1, (n + per_page - 1) / per_page);
}
bool in_editor(const Snapshot& s) { return s.state == State::NoVessel && (s.scene == "vab" || s.scene == "sph"); }
}  // namespace

bool touch_key_current(TouchKey k, const Snapshot& s) {
    if (s.state != State::NoVessel) return false;
    if (is_page(k)) return s.scene == "vab" && s.ship && page_index(s.ship->editor_mode) == page_index(page_mode(k));
    return s.scene == touch_key_target(k);
}

bool touch_key_enabled(TouchKey k, const Snapshot& s) {
    if (s.state != State::NoVessel) return false;
    if (is_page(k)) return s.scene == "vab" && s.ship != nullptr;
    if (k == TouchKey::Launch) return in_editor(s) && s.ship != nullptr;  // KSP checks the craft itself
    if (k == TouchKey::ContractsNext) return in_editor(s) && touch_contracts(s).size() > 1;  // pages: the panel's
    if (k == TouchKey::SpaceCenter) return touch_panel_kind(s) != TouchPanel::Status;
    return s.scene == "space_center" || s.scene == touch_key_target(k);
}

std::optional<TouchKey> touch_panel_hit(const TouchPanelLayout& l, const Snapshot& s, int x, int y) {
    for (const TouchButton& b : l.buttons)
        if (x >= b.r.x && x < b.r.right() && y >= b.r.y && y < b.r.bottom())
            return touch_key_enabled(b.key, s) ? std::optional<TouchKey>(b.key) : std::nullopt;
    return std::nullopt;
}

// ------------------------------------------------------------------------------------------------- input

std::string facility_reply_text(const FacilityReply& r) {
    const auto key = touch_key_for_place(r.target);
    const std::string name = key ? touch_key_legend(*key) : upper(r.target);
    if (r.target == "launch") {  // KSPSerialIO 0.19.36.0: the editor's own Launch button
        if (r.status == "ok") return "LAUNCH PRESSED: KSP CHECKS THE CRAFT ON THE PC";
        if (r.status == "refused" && r.reason == "empty_craft") return "NOTHING TO LAUNCH: THE CRAFT IS EMPTY";
        if (r.status == "refused" && r.reason == "not_in_editor") return "LAUNCH WORKS FROM THE VAB OR THE SPH";
        if (r.status == "refused" && r.reason == "confirm_required") return "LAUNCH NEEDS THE SECOND PRESS";
        if (r.status == "busy" && r.reason == "locked") return "KSP IS BUSY: LAUNCH NOT AVAILABLE NOW";
        if (r.status == "invalid") return "LAUNCH: KSPSerialIO 0.19.36.0 OR LATER NEEDED";
    }
    if (r.status == "ok") {
        if (r.reason == "here") return "ALREADY AT " + name;
        if (r.target == "space_center") return "BACK TO THE SPACE CENTER";
        if (r.target == "launchpad" || r.target == "runway") return name + ": PICK THE CRAFT ON THE PC";
        return "OPENING " + name;
    }
    if (r.status == "disabled") return "FACILITY KEYS ARE OFF: HmiSceneCommands = 1 IN KSPSerialIO'S config.xml";
    if (r.status == "unsaved") return "UNSAVED CRAFT: PRESS SPACE CENTER AGAIN, KSP ASKS ON THE PC";
    if (r.status == "busy") return "KSP IS BUSY: CLOSE ITS DIALOG FIRST";
    if (r.status == "no_reply") return "NO ANSWER FROM KSPSerialIO (0.19.34.0 OR LATER, UDP 50002)";
    if (r.status == "invalid") return name + ": NOT KNOWN TO THIS KSPSerialIO";
    if (r.status == "refused") {
        if (r.reason == "launch_dialog") return "CLOSE THE LAUNCH DIALOG FIRST";
        if (r.reason == "facility_open") return "CLOSE THE FACILITY FIRST";
        if (r.reason == "leave_the_editor_first" || r.reason == "leave_the_tracking_station_first")
            return "GO BACK TO THE SPACE CENTER FIRST";
        if (r.reason == "scenario") return "NOT IN THIS SCENARIO";
        return name + ": NOT FROM THIS SCENE";
    }
    std::string why = r.reason;
    std::replace(why.begin(), why.end(), '_', ' ');
    return name + " FAILED" + (why.empty() ? "" : ": " + upper(why));
}

void FacilityInput::say(const std::string& text, Lamp lamp, double now) {
    notice_ = text, notice_lamp_ = lamp, notice_until_ = now + NOTICE;
}

std::vector<Command> FacilityInput::press(TouchKey k, const Snapshot& s, double now) {
    if (!touch_key_enabled(k, s)) return {};
    if (pending(now) && *pending(now) == k) return {};  // the answer is on its way
    if (k == TouchKey::ContractsNext) {
        ++contracts_page_;  // the panel shows it modulo its page count
        return {};
    }
    if (k == TouchKey::Launch && now >= armed_until_) {  // the first press arms it, nothing is sent
        armed_until_ = now + ARM;
        return {};
    }
    if (k == TouchKey::Launch && now - (armed_until_ - ARM) < SETTLE) return {};  // the double tap that armed it
    if (is_page(k)) {
        // The board's editor step (KSPSerialIO EditorPages): SAS next page, RCS previous; BUILD -> ACTIONS -> CREW.
        const int from = page_index(s.ship ? s.ship->editor_mode : ""), to = page_index(page_mode(k));
        const int step = ((to - from) % 3 + 3) % 3;
        if (step == 0) return {};
        pending_ = k, pending_at_ = now, pending_page_ = page_mode(k);
        return {Command{step == 1 ? Command::ToggleSas : Command::ToggleRcs}};
    }
    Command c{Command::GoFacility};
    c.key = touch_key_target(k);
    c.value = (k == TouchKey::SpaceCenter && now < unsaved_until_) || k == TouchKey::Launch ? 1 : 0;
    armed_until_ = -1e9;
    unsaved_until_ = -1e9;
    pending_ = k, pending_at_ = now, pending_page_.clear();
    return {c};
}

void FacilityInput::update(const Snapshot& s, double now) {
    if (pending_ && !pending_page_.empty() && s.ship && page_index(s.ship->editor_mode) == page_index(pending_page_))
        pending_.reset();
    if (!s.facility_reply) return;
    const FacilityReply& r = *s.facility_reply;
    if (seq_known_ && r.seq == seen_seq_) return;
    const bool first = !seq_known_;
    seq_known_ = true, seen_seq_ = r.seq;
    if (first && !pending_) return;  // an answer from before this HMI looked: not news
    pending_.reset();
    const bool good = r.status == "ok";
    say(facility_reply_text(r), good ? Lamp::Green : r.status == "unsaved" || r.status == "busy" ? Lamp::Amber : Lamp::Red,
        now);
    if (r.status == "unsaved") unsaved_until_ = now + CONFIRM;
}

std::optional<TouchKey> FacilityInput::pending(double now) const {
    if (pending_ && now - pending_at_ <= PENDING) return pending_;
    return std::nullopt;
}

std::optional<FacilityInput::Notice> FacilityInput::notice(double now) const {
    if (now < notice_until_ && !notice_.empty()) return Notice{notice_, notice_lamp_};
    return std::nullopt;
}

std::optional<double> FacilityInput::launch_armed(double now) const {
    if (now < armed_until_) return armed_until_ - now;
    return std::nullopt;
}

bool FacilityInput::busy(double now) const {
    return pending(now).has_value() || now < notice_until_ + .1 || now < armed_until_ + .1;
}

void FacilityInput::reset() {
    pending_.reset();
    pending_page_.clear();
    notice_.clear();
    notice_until_ = unsaved_until_ = armed_until_ = -1e9;
    contracts_page_ = 0;
}

// ---------------------------------------------------------------------------------------------- painting

std::string touch_panel_key(const Snapshot& s) {
    const TouchPanel k = touch_panel_kind(s);
    return k == TouchPanel::Ksc ? "touch:ksc" : k == TouchPanel::Editor ? "touch:editor" : "touch:status";
}

namespace {
/// SP-27 (visual QA 2026-12-06): a bulb lamp (Steampunk) letters its legend beside the bulb at the rect's left, so the
/// LINK lamp sat left of centre: its rect is cut to the bulb and the legend and centred where the lamp was.
Rect status_lamp(Canvas& c, CockpitPainter& p, const Rect& r) {
    if (!p.bulb_lamps()) return r;
    const double u = c.u;
    Rect out = r;
    for (int pass = 0; pass < 2; ++pass) {
        const float units = p.lamp_units(c, out, "LINK");
        const double radius = std::min({out.h * .34, out.w * .16, 3.2 * u});
        const double w = std::min(double(r.w), radius * 2.36 + .75 * u + p.measure(c, "LINK", units) + .6 * u);
        out = Rect::f(r.centerx() - w / 2, r.y, w, r.h);
    }
    return out;
}
}  // namespace

void paint_touch_panel(Canvas& c, bool art, const Snapshot& s, const TouchPanelView& v, CockpitPainter& p) {
    const TouchPanel kind = touch_panel_kind(s);
    const TouchPanelLayout l = touch_panel_layout(c, kind);
    const double u = c.u;
    // Key legends as large as the type ramp's subtitle (2.6u): the keys are thumb-sized.
    const float keep_base = p.legend_base;
    p.legend_base = 2.6f;
    struct Restore {
        CockpitPainter& p;
        float base;
        ~Restore() { p.legend_base = base; }
    } restore{p, keep_base};
    if (art) {
        for (const TouchGroup& g : l.groups) p.frame(c, g.r, g.title);
        p.frame(c, l.notice, "GAME REPLY");
        if (kind == TouchPanel::Status) {
            p.frame(c, l.info, "STATUS");
            p.lamp(c, status_lamp(c, p, l.state_lamp), "LINK", Lamp::Off, true);
        }
        for (const TouchButton& b : l.buttons) p.lamp(c, b.r, touch_key_legend(b.key), Lamp::Off, true);
        return;
    }
    // Title band: where the game is.
    std::string title = "KSP KONTROLLER", subtitle = "TOUCH PANEL";
    if (kind == TouchPanel::Ksc) {
        title = "KERBAL SPACE CENTER";
        subtitle = s.scene == "space_center" ? "PICK A FACILITY" : "IN " + place_title(s.scene);
    } else if (kind == TouchPanel::Editor) {
        title = place_title(s.scene);
        subtitle = s.ship && !s.ship->name.empty() ? upper(s.ship->name) : "EDITOR";
    }
    p.text(c, title, 4.2f, p.ink(), l.title.centerx(), l.title.y + 3.6 * u, Anchor::Center, l.title.w);
    p.text(c, subtitle, 2.6f, p.dim_ink(), l.title.centerx(), l.title.y + 8.6 * u, Anchor::Center, l.title.w);
    const auto pending = v.input ? v.input->pending(v.now) : std::nullopt;
    const auto armed = v.input ? v.input->launch_armed(v.now) : std::nullopt;
    const int per_page = touch_contracts_per_page(l), pages = contract_pages(s, per_page);
    for (const TouchButton& b : l.buttons) {
        const bool current = touch_key_current(b.key, s);
        const bool waiting = pending && *pending == b.key;
        if (b.key == TouchKey::Launch && armed && !waiting) {
            // Armed (user, 2026-12-05): the hazard state, red with its countdown; the second press launches.
            p.lamp(c, b.r, fmt::str("ARMED: PRESS AGAIN  %.0f", std::ceil(*armed)), Lamp::Red, false);
            continue;
        }
        if (current || waiting) p.lamp(c, b.r, touch_key_legend(b.key), waiting ? Lamp::Amber : Lamp::Green, false);
        const bool usable = touch_key_enabled(b.key, s) && (b.key != TouchKey::ContractsNext || pages > 1);
        // CL-16 / AP-13 / K1-28 / K2-28 / SP-20 (visual QA 2026-12-06): the cockpit's veil (150/255) left the legends
        // of keys that cannot act here at about 3:1; a light one (36/255) keeps them at 4.5:1 and still dims them.
        if (!usable && !current) c.rounded_rect(b.r, float(.4 * u), Color{20, 22, 24, 36});
    }
    const double lx = l.info.x + 2.5 * u, rx = l.info.right() - 2.5 * u;
    if (kind == TouchPanel::Editor) {
        const ShipReport* r = s.ship.get();
        std::vector<std::pair<std::string, std::string>> rows;
        if (r) {
            rows.push_back({"PARTS", r->parts ? std::to_string(*r->parts) : "--"});
            rows.push_back({"MASS", r->mass ? fmt::str("%.1f t", *r->mass) : "--"});
            rows.push_back({"DELTA-V", r->delta_v_pending ? "..." : fmt::str("%.0f m/s", r->total_delta_v())});
            rows.push_back({"CREW", r->crew && r->seats ? fmt::str("%d / %d", *r->crew, *r->seats) : "--"});
        }
        if (rows.empty()) {
            p.text(c, s.scene == "sph" ? "NO CRAFT REPORT IN THE SPH" : "NO CRAFT REPORT YET", 2.6f, p.dim_ink(),
                   l.info.centerx(), l.info.centery(), Anchor::Center, l.info.w);
        } else {  // two columns of two: label left, value right in each half
            const double half = (rx - lx - 4 * u) / 2, step = l.info.h / 2;
            for (size_t i = 0; i < rows.size(); ++i) {
                const double x0 = lx + double(i % 2) * (half + 4 * u), y = l.info.y + step * (double(i / 2) + .5);
                p.text(c, rows[i].first, 2.6f, p.dim_ink(), x0, y, Anchor::MidLeft, half * .45);
                p.text(c, rows[i].second, 3.4f, p.ink(), x0 + half, y, Anchor::MidRight, half * .52);
            }
        }
        // ACTIVE CONTRACTS (user, 2026-12-05): what to build for. Title; its next requirement; deadline and rewards,
        // each only when the game told it.
        const auto& list = touch_contracts(s);
        const double cx = l.contracts.x, cw = l.contracts.w;
        if (list.empty()) {
            std::string why = "WAITING FOR THE GAME'S CONTRACTS";
            if (s.fleet && s.fleet->contracts && *s.fleet->contracts == 0) why = "NO ACTIVE CONTRACTS";
            else if (s.fleet && s.fleet->contracts) why = fmt::str("%d ACTIVE CONTRACTS (NO DETAILS FROM THE GAME)", *s.fleet->contracts);
            else if (s.fleet) why = "NO CONTRACTS IN THIS GAME MODE";
            p.text(c, why, 2.4f, p.dim_ink(), l.contracts.centerx(), l.contracts.y + 4 * u, Anchor::Center, cw);
        } else {
            const int page = (v.input ? v.input->contracts_page() : 0) % pages;
            const size_t first = size_t(page * per_page), last = std::min(list.size(), first + size_t(per_page));
            for (size_t i = first; i < last; ++i) {
                const FleetContract& k = list[i];
                const double y = l.contracts.y + double(i - first) * l.contract_h;
                p.text(c, upper(k.title), 2.6f, p.ink(), cx, y + 1.8 * u, Anchor::MidLeft, cw);
                if (!k.requirement.empty())
                    p.text(c, "NEXT: " + upper(k.requirement), 2.2f, p.dim_ink(), cx, y + 5.0 * u, Anchor::MidLeft, cw);
                std::vector<std::string> facts;
                if (k.deadline && s.fleet) {
                    const double left = *k.deadline - s.fleet->ut;
                    facts.push_back(left > 0 ? "DUE IN " + upper(fmt::duration(left)) : "OVERDUE");
                }
                if (k.funds) facts.push_back("+" + contract_amount(*k.funds) + " FUNDS");
                if (k.reputation) facts.push_back(fmt::str("+%.0f REP", *k.reputation));
                if (k.science) facts.push_back(fmt::str("+%.1f SCI", *k.science));
                std::string line;
                for (const auto& f : facts) line += (line.empty() ? "" : "  \xC2\xB7  ") + f;
                // AP-12: value_ink() is the data modules' light figure colour, near-white on Apollo's grey plate
                if (!line.empty()) p.text(c, line, 2.2f, p.ink(), cx, y + 8.0 * u, Anchor::MidLeft, cw);
            }
            if (pages > 1)
                p.text(c, fmt::str("PAGE %d / %d", page + 1, pages), 2.2f, p.dim_ink(), cx,
                       l.contracts.bottom() + 1.2 * u + 4.5 * u, Anchor::MidLeft, cw * .4);
        }
        // PRE-LAUNCH CHECKS: the summary in the title row, then one line per check that fails or warns, failures
        // first, each led by its caution mark; "+N MORE ON THE MAIN SCREEN" when they do not all fit.
        {
            const Rect& box = l.checks;
            const TouchGroup& g = l.groups[3];
            const double line_h = 3.8 * u;
            if (!r) {
                p.text(c, "NO CRAFT REPORT YET", 2.4f, p.dim_ink(), box.x, box.y + line_h / 2, Anchor::MidLeft, box.w);
            } else if (!r->has_checks && !r->has_limits) {
                p.text(c, "THE CHECKS NEED KSPSerialIO 0.19.40.0 OR LATER", 2.2f, p.dim_ink(), box.x, box.y + line_h / 2,
                       Anchor::MidLeft, box.w);
            } else {
                const auto items = preflight_checklist(*r, v.twr);
                const auto problems = checklist_problems(items);
                const CheckLevel worst = checklist_worst(items);
                // Lettering in the painter's ink (amber lamp colour is too faint on Apollo's grey plate); the caution
                // marks and a failure's red summary carry the level.
                const Color summary = worst == CheckLevel::Bad ? p.lamp_color(Lamp::Red) : p.ink();
                p.text(c, checklist_summary(items), 2.2f, summary, g.r.right() - 2 * u, g.r.y + 2.4 * u, Anchor::MidRight,
                       g.r.w * .45);
                if (problems.empty()) {
                    p.text(c, worst == CheckLevel::Ok ? "EVERY CHECK PASSES" : "KSP IS STILL CHECKING THE CRAFT", 2.4f,
                           p.dim_ink(), box.x, box.y + line_h / 2, Anchor::MidLeft, box.w);
                } else {
                    const size_t fit = std::max<size_t>(1, size_t(box.h / line_h));
                    const size_t shown = problems.size() <= fit ? problems.size() : fit - 1;
                    for (size_t i = 0; i < shown; ++i) {
                        const ChecklistItem& it = problems[i];
                        const bool bad = it.level == CheckLevel::Bad;
                        const double y = box.y + (double(i) + .5) * line_h, size = 2.2 * u;
                        theme::caution_mark(c, box.x, y, size, bad, p.lamp_color(bad ? Lamp::Red : Lamp::Amber));
                        const double x = box.x + size + 1.2 * u;
                        p.text(c, it.label, 2.6f, p.ink(), x, y, Anchor::MidLeft, box.w * .32);
                        p.text(c, it.reason.empty() ? std::string(bad ? "FAIL" : "WARN") : it.reason, 2.6f,
                               p.ink(), x + box.w * .34, y, Anchor::MidLeft,
                               box.right() - x - box.w * .34);
                    }
                    if (shown < problems.size())
                        p.text(c, fmt::str("+%zu MORE ON THE MAIN SCREEN", problems.size() - shown), 2.2f, p.dim_ink(),
                               box.x, box.y + (double(shown) + .5) * line_h, Anchor::MidLeft, box.w);
                }
            }
        }
        if (s.scene == "sph")  // the SPH has no editor pages (as for the board): said in the group's title row
            p.text(c, "VAB ONLY", 2.2f, p.dim_ink(), l.groups[2].r.right() - 2 * u, l.groups[2].r.y + 2.4 * u,
                   Anchor::MidRight, l.groups[2].r.w * .4);
    } else if (kind == TouchPanel::Status) {
        std::string state = "NOT IN FLIGHT";
        if (s.state == State::Connecting) state = s.link_lost ? "LINK LOST" : "LINK SEARCH";
        else if (s.scene == "mainmenu") state = "MAIN MENU";
        p.lamp(c, status_lamp(c, p, l.state_lamp), "LINK",
               s.state != State::Connecting ? Lamp::Green : s.link_lost ? Lamp::Red : Lamp::Amber, false);
        const double y0 = l.state_lamp.y + 18 * u;
        p.text(c, state, 6.0f, p.ink(), l.info.centerx(), y0, Anchor::Center, l.info.w - 4 * u);
        const std::vector<std::string> lines = touch_status_lines(s);
        for (size_t i = 0; i < lines.size(); ++i)
            p.text(c, lines[i], 2.6f, p.dim_ink(), l.info.centerx(), y0 + 10 * u + double(i) * 5 * u, Anchor::Center,
                   l.info.w - 4 * u);
    }
    // The reply line (visual QA 2026-12-05): one line under the GAME REPLY title, no lamp-shaped key (a "KSP" lamp sat
    // on the group's title band and read as a button). A refusal or a question leads with the caution mark (triangle:
    // amber, square: red); the pending key itself is lit amber above.
    const auto note = v.input ? v.input->notice(v.now) : std::nullopt;
    const Rect& text = l.notice_text;
    auto line = [&](const std::string& s, float units, Color ink, std::optional<Lamp> mark) {
        double x = text.x, room = text.w;
        if (mark) {
            const double size = 2.2 * u;
            theme::caution_mark(c, x, text.centery(), size, *mark == Lamp::Red, p.lamp_color(*mark));
            x += size + 1.2 * u, room -= size + 1.2 * u;
        }
        p.text(c, s, units, ink, x, text.centery(), Anchor::MidLeft, room);
    };
    if (note) {
        const bool trouble = note->lamp == Lamp::Amber || note->lamp == Lamp::Red;
        line(note->text, 2.6f, p.ink(), trouble ? std::optional<Lamp>(note->lamp) : std::nullopt);
    } else if (pending) {
        line(std::string("ASKING KSP: ") + touch_key_legend(*pending), 2.6f, p.ink(), std::nullopt);
    } else {  // K1-04 / K2-45: the reply line is never an empty frame
        line(kind == TouchPanel::Editor ? "PAGE KEYS STEP LIKE THE BOARD'S SAS / RCS"
             : kind == TouchPanel::Ksc  ? "A KEY OPENS THAT BUILDING IN KSP"
                                        : "NOTHING ASKED OF KSP YET",
             2.2f, p.dim_ink(), std::nullopt);
    }
}

std::vector<std::string> touch_status_lines(const Snapshot& s, bool hide) {
    // The address-hidden build hides the link details here too, as on the main screen (visual QA CL-13, SIM-05).
    std::vector<std::string> lines;
    if (!s.server.empty()) lines.push_back(shown_address(s.server, {}, hide));
    if (!s.detail.empty()) lines.push_back(shown_address(s.detail, {}, hide));
    // With the simulator as the source the main screen says it follows kspsim: no "game PC" here (CL-21).
    const bool sim = !s.source_label.empty();
    lines.push_back(s.state != State::Connecting ? "FLIGHT CONTROLS APPEAR HERE IN FLIGHT"
                    : sim                        ? "WAITING FOR KSPSIM, THE SIMULATOR"
                                                 : "WAITING FOR KSP ON THE GAME PC");
    lines.push_back("SPACE CENTER KEYS APPEAR AT THE KSC");
    return lines;
}

}  // namespace ksphmi
