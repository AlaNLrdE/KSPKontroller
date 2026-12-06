#include "facilitytouch.hpp"

#include <algorithm>
#include <cmath>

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
        if (scene == i.target) return i.key;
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
        l.state_lamp = Rect::f(l.info.centerx() - 14 * u, l.info.y + l.info.h * .3 - 18 * u, 28 * u, 9 * u);
        return l;
    }
    const Rect home = Rect::f(m + 1.5 * u, l.notice.y - gap - 17 * u, w - 3 * u, 17 * u);
    l.buttons.push_back({TouchKey::SpaceCenter, home});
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
    // The editor: the craft on top, the three pages stacked below it.
    const double info_h = std::max(24 * u, (bottom - top - gap) * .32);
    const Rect craft = Rect::f(m, top, w, info_h);
    l.groups.push_back({craft, "CRAFT"});
    l.info = Rect::f(craft.x + 2 * u, craft.y + 5.5 * u, craft.w - 4 * u, craft.h - 7 * u);
    const Rect pages = Rect::f(m, craft.bottom() + gap, w, bottom - craft.bottom() - gap);
    l.groups.push_back({pages, "EDITOR PAGES"});
    const double kgap = 2.4 * u, kh = (pages.h - 7 * u - 2 * kgap) / 3;
    const TouchKey keys[] = {TouchKey::PageBuild, TouchKey::PageActions, TouchKey::PageCrew};
    for (int i = 0; i < 3; ++i)
        l.buttons.push_back({keys[i], Rect::f(pages.x + 1.5 * u, pages.y + 5.5 * u + i * (kh + kgap), pages.w - 3 * u, kh)});
    return l;
}

bool touch_key_current(TouchKey k, const Snapshot& s) {
    if (s.state != State::NoVessel) return false;
    if (is_page(k)) return s.scene == "vab" && s.ship && page_index(s.ship->editor_mode) == page_index(page_mode(k));
    return s.scene == touch_key_target(k);
}

bool touch_key_enabled(TouchKey k, const Snapshot& s) {
    if (s.state != State::NoVessel) return false;
    if (is_page(k)) return s.scene == "vab" && s.ship != nullptr;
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
    c.value = k == TouchKey::SpaceCenter && now < unsaved_until_ ? 1 : 0;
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

bool FacilityInput::busy(double now) const { return pending(now).has_value() || now < notice_until_ + .1; }

void FacilityInput::reset() {
    pending_.reset();
    pending_page_.clear();
    notice_.clear();
    notice_until_ = unsaved_until_ = -1e9;
}

// ---------------------------------------------------------------------------------------------- painting

std::string touch_panel_key(const Snapshot& s) {
    const TouchPanel k = touch_panel_kind(s);
    return k == TouchPanel::Ksc ? "touch:ksc" : k == TouchPanel::Editor ? "touch:editor" : "touch:status";
}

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
            p.lamp(c, l.state_lamp, "LINK", Lamp::Off, true);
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
    for (const TouchButton& b : l.buttons) {
        const bool current = touch_key_current(b.key, s);
        const bool waiting = pending && *pending == b.key;
        if (current || waiting) p.lamp(c, b.r, touch_key_legend(b.key), waiting ? Lamp::Amber : Lamp::Green, false);
        if (!touch_key_enabled(b.key, s) && !current) p.veil(c, b.r);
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
        } else {
            const double step = std::min(6.0 * u, l.info.h / double(rows.size()));
            for (size_t i = 0; i < rows.size(); ++i) {
                const double y = l.info.y + step * (double(i) + .5);
                p.text(c, rows[i].first, 2.6f, p.dim_ink(), lx, y, Anchor::MidLeft, (rx - lx) * .45);
                p.text(c, rows[i].second, 3.4f, p.ink(), rx, y, Anchor::MidRight, (rx - lx) * .5);
            }
        }
        if (s.scene == "sph")
            p.text(c, "EDITOR PAGES: VAB ONLY", 2.2f, p.dim_ink(), l.groups[1].r.right() - 2 * u, l.groups[1].r.y + 2.4 * u,
                   Anchor::MidRight, l.groups[1].r.w * .45);
    } else if (kind == TouchPanel::Status) {
        std::string state = "NOT IN FLIGHT";
        if (s.state == State::Connecting) state = s.link_lost ? "LINK LOST" : "LINK SEARCH";
        else if (s.scene == "mainmenu") state = "MAIN MENU";
        p.lamp(c, l.state_lamp, "LINK",
               s.state != State::Connecting ? Lamp::Green : s.link_lost ? Lamp::Red : Lamp::Amber, false);
        const double y0 = l.info.y + l.info.h * .3;
        p.text(c, state, 6.0f, p.ink(), l.info.centerx(), y0, Anchor::Center, l.info.w - 4 * u);
        std::vector<std::string> lines;
        if (!s.server.empty()) lines.push_back(s.server);
        if (!s.detail.empty()) lines.push_back(s.detail);
        lines.push_back(s.state == State::Connecting ? "WAITING FOR KSP ON THE GAME PC"
                                                     : "FLIGHT CONTROLS APPEAR HERE IN FLIGHT");
        lines.push_back("SPACE CENTER KEYS APPEAR AT THE KSC");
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
    } else if (kind != TouchPanel::Status) {
        line(kind == TouchPanel::Editor ? "PAGE KEYS STEP LIKE THE BOARD'S SAS / RCS" : "A KEY OPENS THAT BUILDING IN KSP",
             2.2f, p.dim_ink(), std::nullopt);
    }
}

}  // namespace ksphmi
