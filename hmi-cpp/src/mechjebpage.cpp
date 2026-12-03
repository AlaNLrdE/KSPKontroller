#include "mechjebpage.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "fmt.hpp"

namespace ksphmi {

namespace {

constexpr double RH = 4.6, PITCH = 5.5, IN = 4.6, PAD = 1.2;  // row height, row pitch, below a title, inner pad

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

/// Builds the rows of one group: label or flag lamp on the left, - [value] + and the unit on the right.
struct Rows {
    MechJebLayout& l;
    double u, x, w, y;

    void caption(const std::string& text, float units, double cx, double cy, Anchor a, double room, bool dim = false) {
        l.captions.push_back({text, units, cx, cy, a, room, dim});
    }
    /// The stepper of `key` at the right of the row; returns where the left part ends.
    double stepper(const std::string& key) {
        const MjField* f = mj_field(key);
        const double uw = 5.2 * u, bw = 3.8 * u, vw = 11 * u, g = .4 * u;
        const double ux = x + w - uw;
        const Rect plus = Rect::f(ux - g - bw, y, bw, RH * u);
        const Rect value = Rect::f(plus.x - g - vw, y, vw, RH * u);
        const Rect minus = Rect::f(value.x - g - bw, y, bw, RH * u);
        l.items.push_back({MjControl{MjControl::Minus, 0, key}, minus, "-"});
        l.items.push_back({MjControl{MjControl::Value, 0, key}, value, ""});
        l.items.push_back({MjControl{MjControl::Plus, 0, key}, plus, "+"});
        if (f && *f->unit) caption(f->unit, 1.4f, ux + .5 * u, y + RH * u / 2, Anchor::MidLeft, uw - .6 * u, true);
        return minus.x - .8 * u;
    }
    void number(const std::string& key) {
        const double left = stepper(key);
        const MjField* f = mj_field(key);
        caption(f ? f->label : key, 1.5f, x, y + RH * u / 2, Anchor::MidLeft, left - x);
        y += PITCH * u;
    }
    void flag_number(const std::string& flag, const std::string& key) {
        const double left = stepper(key);
        const MjField* f = mj_field(flag);
        l.items.push_back({MjControl{MjControl::Flag, 0, flag}, Rect::f(x, y, left - x, RH * u), f ? f->label : flag});
        y += PITCH * u;
    }
    void flags(const std::vector<std::string>& keys) {
        const double g = .8 * u, fw = (w - g * (keys.size() - 1)) / keys.size();
        for (size_t i = 0; i < keys.size(); ++i) {
            const MjField* f = mj_field(keys[i]);
            l.items.push_back({MjControl{MjControl::Flag, 0, keys[i]}, Rect::f(x + i * (fw + g), y, fw, RH * u),
                               f ? f->label : keys[i]});
        }
        y += PITCH * u;
    }
    /// Lamps that write `key`, `per_row` to a row.
    void choices(const std::string& key, const std::vector<MjChoice>& options, int per_row) {
        const double g = .8 * u, fw = (w - g * (per_row - 1)) / per_row;
        for (size_t i = 0; i < options.size(); ++i) {
            const int col = int(i) % per_row;
            if (i > 0 && col == 0) y += PITCH * u;
            l.items.push_back({MjControl{MjControl::Choice, options[i].value, key}, Rect::f(x + col * (fw + g), y, fw, RH * u),
                               options[i].legend});
        }
        y += PITCH * u;
    }
    /// One row of action buttons (mj_actions() names), equal widths.
    void actions(const std::vector<const char*>& names) {
        const double g = .8 * u, fw = (w - g * (names.size() - 1)) / names.size();
        for (size_t i = 0; i < names.size(); ++i) {
            const int a = mj_action_index(names[i]);
            l.items.push_back({MjControl{MjControl::Action, a}, Rect::f(x + i * (fw + g), y, fw, RH * u),
                               a >= 0 ? mj_actions()[size_t(a)].legend : names[i]});
        }
        y += PITCH * u;
    }
    /// ARM and the module's main buttons, tall, with the arming countdown below ARM.
    void arm(const std::vector<const char*>& names) {
        const double bh = 7 * u, aw = w * .2, g = .8 * u;
        const Rect a = Rect::f(x, y, aw, bh);
        l.items.push_back({MjControl{MjControl::Arm}, a, "ARM"});
        const double rest = w - aw - g, bw = (rest - g * (names.size() - 1)) / names.size();
        for (size_t i = 0; i < names.size(); ++i) {
            const int k = mj_action_index(names[i]);
            l.items.push_back({MjControl{MjControl::Action, k}, Rect::f(a.right() + g + i * (bw + g), y, bw, bh),
                               k >= 0 ? mj_actions()[size_t(k)].legend : names[i]});
        }
        l.arm_text = Rect::f(x, y + bh + .3 * u, aw + 4 * u, 2.4 * u);
        y += bh + 3.2 * u;
    }
    /// A reported number: its label, a window where the stepper would be and the unit.
    void readout(const std::string& key, const char* label = nullptr) {
        const MjField* f = mj_field(key);
        const double uw = 5.2 * u, vw = 11 * u + 2 * (3.8 + .4) * u;
        const Rect face = Rect::f(x + w - uw - .4 * u - vw, y, vw, RH * u);
        l.readouts.push_back({face, key, false});
        if (f && *f->unit) caption(f->unit, 1.4f, x + w - uw + .5 * u, y + RH * u / 2, Anchor::MidLeft, uw - .6 * u, true);
        caption(label ? label : f ? f->label : key, 1.5f, x, y + RH * u / 2, Anchor::MidLeft, face.x - .8 * u - x);
        y += PITCH * u;
    }
    /// A reported text: its label on the left, the text in the rest of the row.
    void text(const std::string& key, const char* label) {
        const double lw = w * .34;
        caption(label, 1.5f, x, y + RH * u / 2, Anchor::MidLeft, lw - .6 * u);
        l.readouts.push_back({Rect::f(x + lw, y, w - lw, RH * u), key, true});
        y += PITCH * u;
    }
    /// STATUS, MechJeb's text (two lines) and the last refusal.
    void status() {
        caption("STATUS", 1.4f, x, y, Anchor::TopLeft, w, true);
        l.status = Rect::f(x, y + 2 * u, w, 4.6 * u);
        l.notice = Rect::f(x, l.status.bottom() + .2 * u, w, 2.4 * u);
        y = l.notice.bottom() + .8 * u;
    }
    /// FLIGHT: apoapsis, periapsis, altitude and vertical speed from the snapshot.
    void flight() {
        caption("FLIGHT", 1.4f, x, y, Anchor::TopLeft, w, true);
        y += 2.2 * u;
        static const char* const names[4] = {"APOAPSIS  km", "PERIAPSIS  km", "ALTITUDE  km", "VERTICAL  m/s"};
        const double fw = (w - 1.2 * u) / 2;
        for (int i = 0; i < 4; ++i) {
            const double fx = x + (i % 2) * (fw + 1.2 * u), fy = y + (i / 2) * 6.6 * u;
            l.flight[size_t(i)] = Rect::f(fx, fy, fw, 4.2 * u);
            caption(names[i], 1.3f, fx, fy + 4.4 * u, Anchor::TopLeft, fw, true);
        }
        y += 13.2 * u;
    }
};

/// The phase 2 module pages: three columns of groups, like Ascent Guidance.
void module_layout(MechJebLayout& l, const Canvas& c, MjPage page, double top, double bottom) {
    const double u = c.u, W = c.w, m = 2.5 * u, g = 1.8 * u;
    const double colw = (W - 2 * m - 2 * g) / 3, iw = colw - 2 * PAD * u;
    const double xs[3] = {m, m + colw + g, m + 2 * (colw + g)};
    double ys[3] = {top, top, top};
    // A group of `rows` row pitches (plus `extra` units) in column `col`; -1 rows: to the bottom.
    auto group = [&](int col, double rows, const char* title, double extra = 0) {
        const double h = rows < 0 ? bottom - ys[col] : (IN + rows * PITCH + .4 + extra) * u;
        l.groups.push_back({Rect::f(xs[col], ys[col], colw, h), title});
        Rows r{l, u, xs[col] + PAD * u, iw, ys[col] + IN * u};
        ys[col] += h + g;
        return r;
    };
    constexpr double ARM = 10.2 / PITCH, STATUS = 10 / PITCH;  // in row pitches
    switch (page) {
        case MjPage::Maneuver: {
            Rows op = group(0, 4, "OPERATION");
            op.choices("maneuver.operation", mj_operations(), 2);
            Rows par = group(0, 3, "PARAMETERS");
            for (const char* k : {"maneuver.apoapsis", "maneuver.periapsis", "maneuver.inclination"}) par.number(k);
            Rows when = group(1, 9, "WHEN");
            when.choices("maneuver.time_ref", mj_time_refs(), 2);
            when.number("maneuver.lead_time");
            when.number("maneuver.time_altitude");
            Rows nodes = group(2, 3 + STATUS, "NODES");
            nodes.actions({"maneuver.create", "maneuver.replace"});
            nodes.actions({"maneuver.remove_all"});
            nodes.readout("node.count");
            nodes.status();
            Rows ex = group(2, -1, "EXECUTE");
            ex.arm({"node.execute_one", "node.abort"});
            ex.readout("node.next_in");
            ex.readout("node.next_dv");
            break;
        }
        case MjPage::Node: {
            Rows set = group(0, 4, "EXECUTOR SETTINGS");
            set.flags({"node.autowarp"});
            set.flags({"node.rcs_only", "node.kill_roll"});
            set.number("node.lead_time");
            set.caption("LEAD TIME: START THE BURN THIS EARLY", 1.3f, set.x, set.y + RH * u / 2, Anchor::MidLeft, iw, true);
            Rows next = group(1, 4, "NEXT NODE");
            next.readout("node.count");
            next.readout("node.next_in");
            next.readout("node.next_dv");
            next.text("node.burn_time", "BURN TIME");
            Rows ex = group(2, -1, "EXECUTE");
            ex.arm({"node.execute_one", "node.abort"});
            ex.actions({"node.execute_all"});
            ex.status();
            ex.flight();
            break;
        }
        case MjPage::Landing: {
            Rows t = group(0, 4, "TARGET");
            t.number("landing.target_lat");
            t.number("landing.target_lon");
            t.actions({"landing.target_ksc"});
            t.caption("A TYPED LATITUDE OR LONGITUDE SETS THE TARGET", 1.3f, t.x, t.y + RH * u / 2, Anchor::MidLeft, iw, true);
            Rows o = group(1, 4, "OPTIONS");
            o.number("landing.touchdown_speed");
            o.flag_number("landing.deploy_gears", "landing.limit_gears_stage");
            o.flag_number("landing.deploy_chutes", "landing.limit_chutes_stage");
            o.flags({"landing.rcs_adjustment"});
            Rows ap = group(2, -1, "AUTOPILOT");
            ap.arm({"landing.land_target", "landing.stop"});
            ap.actions({"landing.land_somewhere"});
            ap.status();
            ap.flight();
            break;
        }
        case MjPage::Rendezvous:
        case MjPage::Docking: {
            const bool rdv = page == MjPage::Rendezvous;
            Rows t = group(0, 3, "TARGET");
            t.text("target.name", "NAME");
            t.readout("target.distance");
            t.readout("target.speed");
            if (rdv) {
                Rows set = group(1, 3, "SETTINGS");
                for (const char* k : {"rendezvous.desired_distance", "rendezvous.max_phasing_orbits", "rendezvous.max_closing_speed"})
                    set.number(k);
            } else {
                Rows set = group(1, 4, "SETTINGS");
                set.number("docking.speed_limit");
                set.flag_number("docking.force_roll", "docking.roll");
                set.flag_number("docking.override_safe_distance", "docking.safe_distance");
                set.flag_number("docking.override_target_size", "docking.target_size");
            }
            Rows ap = group(2, -1, "AUTOPILOT");
            ap.arm({rdv ? "rendezvous.engage" : "docking.engage", rdv ? "rendezvous.disengage" : "docking.disengage"});
            ap.status();
            ap.caption(rdv ? "NEEDS A TARGET VESSEL" : "NEEDS A TARGET DOCKING PORT AND RCS", 1.3f, ap.x,
                       ap.y + RH * u / 2, Anchor::MidLeft, iw, true);
            break;
        }
        case MjPage::Translatron: {
            Rows sp = group(0, 4, "SPEED");
            sp.number("translatron.speed");
            sp.actions({"translatron.exec"});
            sp.readout("translatron.active_speed");
            sp.flags({"translatron.kill_h"});
            Rows mode = group(1, 4 + ARM, "MODE");
            mode.arm({"translatron.off"});
            mode.actions({"translatron.keep_orbital", "translatron.keep_surface"});
            mode.actions({"translatron.keep_vertical", "translatron.direct"});
            mode.actions({"translatron.panic"});
            mode.caption("PANIC: KILL THE BURN, STAGE AWAY, HOLD VERTICAL", 1.3f, mode.x, mode.y + RH * u / 2,
                         Anchor::MidLeft, iw, true);
            Rows st = group(2, -1, "STATE");
            st.status();
            st.flight();
            break;
        }
        case MjPage::Spaceplane: {
            Rows land = group(0, 7, "AUTOLAND");
            land.number("spaceplane.runway");
            land.text("spaceplane.runway_name", "NAME");
            for (const char* k : {"spaceplane.glideslope", "spaceplane.approach_speed", "spaceplane.touchdown_speed",
                                  "spaceplane.max_bank"})
                land.number(k);
            land.flags({"spaceplane.brake_on_landing"});
            Rows holds = group(1, 5, "HOLDS");
            holds.flag_number("airplane.heading_hold", "airplane.heading");
            holds.flag_number("airplane.altitude_hold", "airplane.altitude");
            holds.flag_number("airplane.vspeed_hold", "airplane.vspeed");
            holds.flag_number("airplane.speed_hold", "airplane.speed");
            holds.flag_number("airplane.roll_hold", "airplane.roll");
            Rows ap = group(2, -1, "AUTOPILOT");
            ap.arm({"spaceplane.autoland", "spaceplane.off"});
            ap.actions({"airplane.engage", "airplane.disengage"});
            ap.status();
            ap.flight();
            break;
        }
        case MjPage::SmartAss: {
            const auto& all = mj_smartass_targets();
            const std::vector<MjChoice> orbital(all.begin(), all.begin() + 9), surface(all.begin() + 9, all.begin() + 15),
                target(all.begin() + 15, all.end());
            Rows o = group(0, 5, "ORBITAL");
            o.choices("smartass.target", orbital, 2);
            Rows sf = group(0, 3, "SURFACE");
            sf.choices("smartass.target", surface, 2);
            Rows t = group(1, 3, "TARGET");
            t.choices("smartass.target", target, 2);
            Rows att = group(1, 3, "SURFACE ATTITUDE");
            for (const char* k : {"smartass.surface_heading", "smartass.surface_pitch", "smartass.surface_roll"}) att.number(k);
            Rows opt = group(2, -1, "OPTIONS");
            opt.flag_number("smartass.force_roll", "smartass.roll");
            opt.flags({"smartass.auto_disable"});
            opt.status();
            opt.caption("A CHOICE ENGAGES AT ONCE, LIKE MECHJEB'S BUTTONS", 1.3f, opt.x, opt.y + RH * u / 2,
                        Anchor::MidLeft, iw, true);
            break;
        }
        default: break;
    }
}

/// `s` cut with "..." until it fits `room` pixels at `units` (the painter may still shrink it a little).
}  // namespace

// ============================================================================================ layout
MechJebLayout mechjeb_layout(const Canvas& c, MjPage page, int path) {
    const double u = c.u, W = c.w, m = 2.5 * u, g = 1.8 * u;
    MechJebLayout l;
    l.ribbon = ribbon_layout(c);
    for (int i = 0; i < FLIGHT_SCENES; ++i)
        l.items.push_back({MjControl{MjControl::Tab, i}, l.ribbon.tabs[size_t(i)], ctl_legend(ctl_at(Ctl::TabInstruments, i))});
    l.bar = Rect::f(m, 15.8 * u, W - 2 * m, 4.8 * u);
    const double top = 21.8 * u, bottom = 98.5 * u;

    if (page == MjPage::Menu) {
        l.captions.push_back({"MECHJEB 2  \xC2\xB7  MODULES", 2.2f, l.bar.x + 1.2 * u, double(l.bar.centery()),
                              Anchor::MidLeft, (W - 2 * m) * .5, false, true});
        const double tw = (W - 2 * m - 2 * g) / 3, th = (bottom - top - 2 * g) / 3;
        for (int i = 0; i < MJ_MODULE_COUNT; ++i) {
            const Rect tile = Rect::f(m + (i % 3) * (tw + g), top + (i / 3) * (th + g), tw, th);
            l.groups.push_back({tile, MJ_MODULES[i].title});
            l.items.push_back({MjControl{MjControl::Module, i}, tile, ""});
            const double ix = tile.x + PAD * u, iw = tile.w - 2 * PAD * u;
            l.captions.push_back({MJ_MODULES[i].summary, 1.6f, ix, tile.y + (IN + 1.6) * u, Anchor::MidLeft, iw, true});
            l.tile_state[size_t(i)] = Rect::f(ix, tile.bottom() - 6.4 * u, iw, 4.6 * u);
            const double info_top = tile.y + (IN + 3.6) * u;
            l.tile_info[size_t(i)] = Rect::f(ix, info_top, iw, std::max(0.0, l.tile_state[size_t(i)].y - .6 * u - info_top));
            if (!MJ_MODULES[i].live)
                l.captions.push_back({"COMING LATER", 1.6f, double(tile.centerx()),
                                      double(l.tile_state[size_t(i)].centery()), Anchor::Center, iw, true});
        }
        return l;
    }

    // A module page: back button and title on the page bar, then three columns of groups.
    const Rect back = Rect::f(l.bar.x + .6 * u, l.bar.y + .5 * u, 14 * u, l.bar.h - 1.0 * u);
    l.items.push_back({MjControl{MjControl::Back}, back, "< MECHJEB"});
    const int module = std::clamp(int(page) - 1, 0, MJ_MODULE_COUNT - 1);
    l.captions.push_back({MJ_MODULES[module].title, 2.2f, back.right() + 1.6 * u, double(l.bar.centery()), Anchor::MidLeft,
                          (W - 2 * m) * .4, false, true});
    if (page != MjPage::Ascent) {
        module_layout(l, c, page, top, bottom);
        return l;
    }
    const double colw = (W - 2 * m - 2 * g) / 3, iw = colw - 2 * PAD * u;
    const double x0 = m, x1 = m + colw + g, x2 = m + 2 * (colw + g);
    auto group = [&](double x, double y, double h, const char* title) {
        l.groups.push_back({Rect::f(x, y, colw, h), title});
        return Rows{l, u, x + PAD * u, iw, y + IN * u};
    };
    auto height = [&](int rows, double extra = 0) { return (IN + rows * PITCH + .4 + extra) * u; };

    // column 1: TARGET ORBIT, ASCENT PATH
    double y = top;
    {
        Rows r = group(x0, y, height(2), "TARGET ORBIT");
        r.number("ascent.altitude");
        r.number("ascent.inclination");
        y += height(2) + g;
    }
    {
        Rows r = group(x0, y, bottom - y, "ASCENT PATH");
        const double pw = (iw - 1.6 * u) / 3;
        for (int i = 0; i < 3; ++i)
            l.items.push_back({MjControl{MjControl::Path, i}, Rect::f(r.x + i * (pw + .8 * u), r.y, pw, RH * u), MJ_PATHS[i]});
        r.y += (PITCH + .6) * u;
        if (path == 0) {
            r.flags({"ascent.classic.auto"});
            for (const char* k : {"ascent.classic.turn_start_altitude", "ascent.classic.turn_start_velocity",
                                  "ascent.classic.turn_end_altitude", "ascent.classic.turn_end_angle",
                                  "ascent.classic.turn_shape_exponent"})
                r.number(k);
        } else if (path == 1) {
            r.number("ascent.classic.turn_start_altitude");
            r.number("ascent.classic.turn_start_velocity");
            r.caption("MORE GRAVITY TURN SETTINGS IN A LATER VERSION", 1.4f, r.x, r.y + RH * u / 2, Anchor::MidLeft, iw, true);
        } else if (path == 2) {
            for (const char* k : {"ascent.pvg.desired_apoapsis", "ascent.pvg.desired_attach_alt", "ascent.pvg.desired_fpa",
                                  "ascent.pvg.pitch_start_velocity", "ascent.pvg.pitch_rate"})
                r.number(k);
        } else {
            r.caption("PATH SETTINGS: NO DATA", 1.5f, r.x, r.y + RH * u / 2, Anchor::MidLeft, iw, true);
        }
    }
    // column 2: GUIDANCE, THRUST
    y = top;
    {
        Rows r = group(x1, y, height(5), "GUIDANCE");
        r.flag_number("ascent.force_roll", "ascent.vertical_roll");
        r.number("ascent.turn_roll");
        r.flag_number("ascent.limit_aoa", "ascent.max_aoa");
        r.flag_number("ascent.limit_qa", "ascent.max_qa");
        r.flag_number("ascent.corrective_steering", "ascent.corrective_steering_gain");
        y += height(5) + g;
    }
    {
        Rows r = group(x1, y, bottom - y, "THRUST");
        r.flag_number("thrust.limit_q", "thrust.max_q");
        r.flag_number("thrust.limit_acceleration", "thrust.max_acceleration");
        r.flag_number("thrust.limit_throttle", "thrust.max_throttle");
        r.flag_number("thrust.limit_min_throttle", "thrust.min_throttle");
        r.flags({"thrust.limit_overheat", "thrust.smooth_throttle"});
    }
    // column 3: STAGING & FINISH, LAUNCH
    y = top;
    {
        Rows r = group(x2, y, height(3), "STAGING & FINISH");
        r.flag_number("ascent.autostage", "ascent.last_stage");
        r.flags({"ascent.autodeploy_solar_panels", "ascent.autodeploy_antennas"});
        r.flags({"ascent.skip_circularization"});
        y += height(3) + g;
    }
    {
        Rows r = group(x2, y, bottom - y, "LAUNCH");
        const double ix = r.x, bh = 7 * u, aw = iw * .2, dw = iw * .3, ew = iw - aw - dw - 1.6 * u;
        const Rect arm = Rect::f(ix, r.y, aw, bh);
        l.items.push_back({MjControl{MjControl::Arm}, arm, "ARM"});
        l.items.push_back({MjControl{MjControl::Action, int(MjAction::Engage)}, Rect::f(arm.right() + .8 * u, r.y, ew, bh),
                           mj_action_legend(MjAction::Engage)});
        l.items.push_back({MjControl{MjControl::Action, int(MjAction::Disengage)},
                           Rect::f(ix + iw - dw, r.y, dw, bh), mj_action_legend(MjAction::Disengage)});
        l.arm_text = Rect::f(ix, r.y + bh + .3 * u, aw + 4 * u, 2.4 * u);
        r.y += bh + 3.2 * u;
        const double hw = (iw - .8 * u) / 2;
        l.items.push_back({MjControl{MjControl::Action, int(MjAction::LaunchRendezvous)}, Rect::f(ix, r.y, hw, RH * u),
                           mj_action_legend(MjAction::LaunchRendezvous)});
        l.items.push_back({MjControl{MjControl::Action, int(MjAction::LaunchTargetPlane)},
                           Rect::f(ix + hw + .8 * u, r.y, hw, RH * u), mj_action_legend(MjAction::LaunchTargetPlane)});
        r.y += PITCH * u;
        l.items.push_back({MjControl{MjControl::Action, int(MjAction::AbortTimedLaunch)}, Rect::f(ix, r.y, iw, RH * u),
                           mj_action_legend(MjAction::AbortTimedLaunch)});
        r.y += (PITCH + .6) * u;
        r.caption("STATUS", 1.4f, ix, r.y, Anchor::TopLeft, iw, true);
        l.status = Rect::f(ix, r.y + 2 * u, iw, 4.6 * u);
        l.notice = Rect::f(ix, l.status.bottom() + .2 * u, iw, 2.4 * u);
        r.y = l.notice.bottom() + .8 * u;
        r.caption("FLIGHT", 1.4f, ix, r.y, Anchor::TopLeft, iw, true);
        r.y += 2.2 * u;
        static const char* const names[4] = {"APOAPSIS  km", "PERIAPSIS  km", "ALTITUDE  km", "VERTICAL  m/s"};
        const double fw = (iw - 1.2 * u) / 2;
        for (int i = 0; i < 4; ++i) {
            const double fx = ix + (i % 2) * (fw + 1.2 * u), fy = r.y + (i / 2) * 6.6 * u;
            l.flight[size_t(i)] = Rect::f(fx, fy, fw, 4.2 * u);
            r.caption(names[i], 1.3f, fx, fy + 4.4 * u, Anchor::TopLeft, fw, true);
        }
    }
    return l;
}

KeypadLayout keypad_layout(const Canvas& c) {
    const double u = c.u, w = std::min(48 * u, c.w - 8 * u), h = 58 * u;
    KeypadLayout k;
    k.rect = Rect::f(c.w / 2.0 - w / 2, 24 * u, w, h);
    const double ix = k.rect.x + 2 * u, iw = w - 4 * u;
    k.title_y = k.rect.y + 2.6 * u;
    k.entry = Rect::f(ix, k.rect.y + 5 * u, iw, 7.4 * u);
    k.error_y = k.entry.bottom() + 1.7 * u;
    k.range_y = k.entry.bottom() + 4.2 * u;
    const double gap = .9 * u, kw = (iw - 3 * gap) / 4, kh = 8.2 * u, ky = k.rect.y + 19.4 * u;
    auto at = [&](int col, int row, double span = 1) {
        return Rect::f(ix + col * (kw + gap), ky + row * (kh + gap), kw * span + gap * (span - 1), kh);
    };
    const int grid[3][3] = {{7, 8, 9}, {4, 5, 6}, {1, 2, 3}};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) k.keys[size_t(grid[row][col])] = at(col, row);
    k.keys[PAD_DELETE] = at(3, 0);
    k.keys[PAD_MINUS] = at(3, 1);
    k.keys[PAD_POINT] = at(3, 2);
    k.keys[0] = at(0, 3);
    const double rest = (iw - kw - gap - gap) / 2;
    k.keys[PAD_CANCEL] = Rect::f(ix + kw + gap, ky + 3 * (kh + gap), rest, kh);
    k.keys[PAD_SET] = Rect::f(ix + kw + 2 * gap + rest, ky + 3 * (kh + gap), rest, kh);
    return k;
}

std::optional<MjControl> mechjeb_hit(const MechJebLayout& l, bool keypad_open, const KeypadLayout& k, int x, int y) {
    auto in = [&](const Rect& r) { return r.w > 0 && x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); };
    if (keypad_open) {
        for (int i = 0; i < PAD_KEYS; ++i)
            if (in(k.keys[size_t(i)])) return MjControl{MjControl::Pad, i};
        return std::nullopt;  // modal: CANCEL or Escape closes it
    }
    for (const MjItem& i : l.items)
        if (in(i.face)) return i.ctl;
    return std::nullopt;
}

int mechjeb_path(const Snapshot& s) {
    if (!s.mechjeb || !s.mechjeb->ok()) return -1;
    const std::optional<double> p = s.mechjeb->number("ascent.path");
    return p && *p >= 0 && *p <= 2 && *p == std::round(*p) ? int(*p) : -1;
}

// ============================================================================================ composition
void paint_mechjeb(Canvas& c, bool art, const Snapshot& s, const MechJebView& v, CockpitPainter& p) {
    const MechJebInput* in = art ? nullptr : v.input;
    const MjPage page = v.input ? v.input->page() : MjPage::Menu;
    const MechJebLayout l = mechjeb_layout(c, page, mechjeb_path(s));
    const double u = c.u, now = v.now;
    const MechJebReport* mj = s.mechjeb && s.mechjeb->ok() ? s.mechjeb.get() : nullptr;

    paint_ribbon(c, art, FlightScene::MechJeb, p);
    if (art) {
        c.rounded_rect(l.bar, float(.5 * u), p.key_fill());
        for (const auto& g : l.groups) p.frame(c, g.rect, g.title);
        for (const auto& t : l.captions)
            p.text(c, t.text, t.units, t.bar ? p.key_ink() : t.dim ? p.dim_ink() : p.ink(), t.x, t.y, t.anchor, t.room);
    }

    // MechJeb's state on the page bar: never a value it did not report.
    std::string state;
    Lamp tone = Lamp::Off;
    if (!s.mechjeb) state = s.mechjeb_problem.empty() ? "MECHJEB: NO DATA" : "MECHJEB: NO DATA  (" + s.mechjeb_problem + ")";
    else if (s.mechjeb->status == MechJebReport::Status::Missing) state = "MECHJEB NOT INSTALLED", tone = Lamp::Amber;
    else if (s.mechjeb->status == MechJebReport::Status::NoCore) state = "NO MECHJEB CORE ON THIS VESSEL", tone = Lamp::Amber;
    else if (s.mechjeb->status == MechJebReport::Status::Error) state = "MECHJEB ERROR: " + upper(s.mechjeb->error), tone = Lamp::Red;
    else state = "MECHJEB " + s.mechjeb->version, tone = Lamp::Green;
    if (!art)
        p.text(c, state, 1.6f, tone == Lamp::Off ? p.key_ink() : p.lamp_color(tone), l.bar.right() - 1.2 * u,
               l.bar.centery(), Anchor::MidRight, l.bar.w * .45);

    const std::optional<bool> engaged = mj ? mj->flag("ascent.enabled") : std::nullopt;
    const bool armed = in && in->armed(now);
    // maneuver.time_ref choices the current operation does not offer are veiled
    std::vector<std::string> offered;
    if (mj)
        if (const auto refs = mj->text("maneuver.time_refs")) {
            size_t start = 0;
            while (start <= refs->size()) {
                const size_t comma = refs->find(',', start);
                offered.push_back(refs->substr(start, comma == std::string::npos ? std::string::npos : comma - start));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        }
    for (const MjItem& item : l.items) {
        const MjControl& k = item.ctl;
        switch (k.kind) {
            case MjControl::Tab: break;  // paint_ribbon
            case MjControl::Module: {
                const Rect& st = l.tile_state[size_t(k.index)];
                if (MJ_MODULES[k.index].live) {
                    // The tile's live summary: label on the left, value on the right, as many lines as fit.
                    const Rect& info = l.tile_info[size_t(k.index)];
                    if (!art && mj && info.h > 0) {
                        const auto lines = mj_module_lines(k.index, *mj);
                        const double pitch = std::min(4.2 * u, info.h / 4.0);  // four lines' room in every tile, one size
                        const float units = float(std::min(2.0, pitch / u * .6));
                        for (size_t n = 0; n < lines.size() && (n + 1) * pitch <= info.h + 1; ++n) {
                            const double y = info.y + (n + .5) * pitch;
                            p.text(c, lines[n].first, units, p.dim_ink(), info.x, y, Anchor::MidLeft, info.w * .42);
                            p.text(c, shorten_to(p, c, lines[n].second, units, info.w * .56), units, p.ink(), info.right(), y,
                                   Anchor::MidRight, info.w * .56);
                        }
                    }
                    const bool lit = mj && mj_module_engaged(k.index, *mj).value_or(false);
                    p.lamp(c, st, MJ_MODULES[k.index].state, lit ? Lamp::Green : Lamp::Off, art);
                    if (!art && !mj) p.veil(c, st);
                } else if (!art) {
                    p.veil(c, item.face.inflate(-.8 * u, -.8 * u));
                }
                break;
            }
            case MjControl::Value: {
                const MjField* f = mj_field(k.key);
                const std::string pattern = f ? mj_pattern(*f) : "8888";
                std::string text;
                if (!art && mj && f)
                    if (const std::optional<double> x = mj->number(k.key)) {
                        text = mj_format(*f, *x);
                        if (text.size() > pattern.size() + 1) text = std::string(pattern.size(), 'E');  // off the scale
                    }
                p.readout(c, item.face, pattern, text, art);
                break;
            }
            case MjControl::Flag:
                p.lamp(c, item.face, item.legend, mj && mj->flag(k.key).value_or(false) ? Lamp::Green : Lamp::Off, art);
                break;
            case MjControl::Path:
                p.lamp(c, item.face, item.legend, mechjeb_path(s) == k.index ? Lamp::Green : Lamp::Off, art);
                break;
            case MjControl::Choice: {
                const std::optional<double> v = mj ? mj->number(k.key) : std::nullopt;
                p.lamp(c, item.face, item.legend, v && *v == k.index ? Lamp::Green : Lamp::Off, art);
                if (!art && mj && k.key == "maneuver.time_ref" && mj->has("maneuver.time_refs") &&
                    std::find(offered.begin(), offered.end(), std::to_string(k.index)) == offered.end())
                    p.veil(c, item.face);  // not offered by this operation
                break;
            }
            case MjControl::Arm: p.lamp(c, item.face, item.legend, armed ? Lamp::Amber : Lamp::Off, art); break;
            case MjControl::Action: {
                // An action that starts something is lit green while the report says it runs (white while armed);
                // ABORT TIMED LAUNCH amber while a countdown runs.
                Lamp lit = Lamp::Off;
                if (k.index >= 0 && k.index < int(mj_actions().size())) {
                    const MjActionInfo& a = mj_actions()[size_t(k.index)];
                    const std::optional<double> v = mj && *a.confirm ? mj->number(a.confirm) : std::nullopt;
                    const bool on = a.arm && a.expect != 0 && v && *v == a.expect;
                    if (on) lit = Lamp::Green;
                    else if (a.arm && armed && a.expect != 0 && std::string(a.confirm) != "translatron.mode") lit = Lamp::White;
                }
                if (k.index == int(MjAction::AbortTimedLaunch) && mj && mj->number("ascent.t_minus").value_or(0) > 0)
                    lit = Lamp::Amber;
                p.lamp(c, item.face, item.legend, lit, art);
                break;
            }
            default: p.lamp(c, item.face, item.legend, Lamp::Off, art); break;  // Back, Minus, Plus
        }
        // Without MechJeb data the page's controls cannot act: veiled, with no value behind them.
        const bool setting = k.kind != MjControl::Tab && k.kind != MjControl::Back && k.kind != MjControl::Module;
        if (!art && setting && !mj) p.veil(c, item.face);
        else if (!art && mj && (k.kind == MjControl::Value || k.kind == MjControl::Flag) && !mj->has(k.key))
            p.veil(c, item.face);  // this MechJeb has no such setting
    }

    for (const MjReadout& r : l.readouts) {
        if (r.text) {
            if (!art && mj)
                if (const auto t = mj->text(r.key); t && !t->empty())
                    p.text(c, shorten_to(p, c, upper(*t), 1.6f, r.face.w), 1.6f, p.ink(), r.face.x, r.face.centery(),
                           Anchor::MidLeft, r.face.w);
            continue;
        }
        const MjField* f = mj_field(r.key);
        const std::string pattern = f ? mj_pattern(*f) : "88888";
        std::string text;
        if (!art && mj && f)
            if (const std::optional<double> x = mj->number(r.key)) {
                text = mj_format(*f, *x);
                if (text.size() > pattern.size() + 1) text = std::string(pattern.size(), 'E');
            }
        p.readout(c, r.face, pattern, text, art);
    }

    if (page != MjPage::Menu) {
        for (int i = 0; i < 4 && l.flight[0].w > 0; ++i) {
            std::string text;
            if (!art && s.state == State::Flight) {
                const double values[4] = {s.apoapsis / 1000, s.periapsis / 1000, s.altitude / 1000, s.vertical_speed};
                if (std::isfinite(values[i]))
                    text = fmt::str(i == 3 ? "%.0f" : "%.1f", std::clamp(values[i], -99999.0, 999999.0));
            }
            p.readout(c, l.flight[size_t(i)], i == 3 ? "-88888" : "888888.8", text, art);
        }
        if (!art) {
            if (l.arm_text.w > 0)
                p.text(c, armed ? fmt::str("ARMED  %.0f S", std::ceil(in->armed_left(now))) : "SAFE", 1.5f,
                       armed ? p.lamp_color(Lamp::Amber) : p.dim_ink(), l.arm_text.x, l.arm_text.centery(),
                       Anchor::MidLeft, l.arm_text.w);
            std::string status;
            Color color = p.ink();
            if (!mj) status = state, color = tone == Lamp::Off ? p.dim_ink() : p.lamp_color(tone);
            else if (page != MjPage::Ascent) {
                status = mechjeb_status(page, *mj);
                if (page == MjPage::Maneuver && !mj->text("maneuver.error").value_or("").empty())
                    color = p.lamp_color(Lamp::Amber);
            } else {
                status = upper(mj->text("ascent.status").value_or(""));
                if (status.empty()) status = "--";
                const double t = mj->number("ascent.t_minus").value_or(0);
                if (t > 0) status += fmt::str("  \xC2\xB7  T-%.0f S", std::ceil(t));
                if (engaged) status = std::string(*engaged ? "ENGAGED  \xC2\xB7  " : "OFF  \xC2\xB7  ") + status;
            }
            // One line when it fits, else two (split at the space nearest the middle), each shortened with "..."
            // if MechJeb's text is longer still: the status never leaves its group.
            const float units = 1.7f, small = 1.4f;
            if (l.status.w <= 0) {
                // no STATUS on this page
            } else if (p.measure(c, status, units) <= l.status.w) {
                p.text(c, status, units, color, l.status.x, l.status.centery(), Anchor::MidLeft, l.status.w);
            } else {
                size_t cut = status.size() / 2;
                const size_t before = status.rfind(' ', cut), after = status.find(' ', cut);
                if (before != std::string::npos && (after == std::string::npos || cut - before <= after - cut)) cut = before;
                else if (after != std::string::npos) cut = after;
                const std::string lines[2] = {status.substr(0, cut), cut < status.size() ? status.substr(cut + 1) : ""};
                for (int i = 0; i < 2; ++i)
                    p.text(c, shorten_to(p, c, lines[i], small, l.status.w), small, color, l.status.x,
                           l.status.y + l.status.h * (i ? .75 : .25), Anchor::MidLeft, l.status.w);
            }
            if (in) {
                const std::string notice = in->notice(now);
                if (!notice.empty() && l.notice.w > 0)
                    p.text(c, notice, 1.4f, p.lamp_color(Lamp::Amber), l.notice.x, l.notice.centery(), Anchor::MidLeft,
                           l.notice.w);
            }
        }
    }

    if (!in) return;
    for (const MjItem& item : l.items) p.feedback(c, item.face, in->feedback(item.ctl.id(), now), now);

    // The keypad overlay, on top of everything (live pass only).
    const Keypad& pad = in->keypad();
    if (!pad.is_open()) return;
    const KeypadLayout k = keypad_layout(c);
    const MjField* f = mj_field(pad.key());
    c.rounded_rect(Rect(0, l.ribbon.ribbon.bottom(), c.w, c.h - l.ribbon.ribbon.bottom()), 0, Color{0, 0, 0, 120});
    c.rounded_rect(k.rect.inflate(2 * u, 2 * u), float(.8 * u), p.well());  // one unit around the frame
    p.frame(c, k.rect, f ? std::string(f->label) + (*f->unit ? std::string("  (") + f->unit + ")" : "") : pad.key());
    p.readout(c, k.entry, std::string(Keypad::MAX_CHARS, '8'), "", true);
    p.readout(c, k.entry, std::string(Keypad::MAX_CHARS, '8'), pad.text(), false);
    if (!pad.error().empty())
        p.text(c, pad.error(), 1.5f, p.lamp_color(Lamp::Amber), k.rect.centerx(), k.error_y, Anchor::Center, k.rect.w - 4 * u);
    else if (f)
        p.text(c, fmt::str("RANGE %s TO %s", mj_format(*f, f->min / f->scale).c_str(), mj_format(*f, f->max / f->scale).c_str()),
               1.4f, p.dim_ink(), k.rect.centerx(), k.error_y, Anchor::Center, k.rect.w - 4 * u);
    p.text(c, "KEYBOARD: DIGITS  .  -  BACKSPACE  ENTER  ESC", 1.3f, p.dim_ink(), k.rect.centerx(), k.range_y,
           Anchor::Center, k.rect.w - 4 * u);
    for (int i = 0; i < PAD_KEYS; ++i) {
        p.lamp(c, k.keys[size_t(i)], mj_pad_legend(i), Lamp::Off, true);
        if (i == PAD_SET) p.lamp(c, k.keys[size_t(i)], mj_pad_legend(i), Lamp::Green, false);
    }
}

}  // namespace ksphmi
