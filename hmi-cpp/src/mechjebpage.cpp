#include "mechjebpage.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>

#include "fmt.hpp"

namespace ksphmi {

namespace {

constexpr double RH = 4.6, PITCH = 5.5, IN = 4.6, PAD = 1.2;  // row height, row pitch, below a title, inner pad
constexpr double STEP = 4.8, STEP_HIT = 6.0;  // S-021: stepper keys and their hit areas, square
constexpr float CAPTION_PORTRAIT = 1.25f;     // caption scale on the touch screen's portrait page

std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

/// Builds the rows of one group: label or flag lamp on the left, - [value] + and the unit on the right.
struct Rows {
    MechJebLayout& l;
    double u, x, w, y;
    double tu = 0;  ///< the unit of text-only blocks (STATUS, FLIGHT, ARM's countdown): the screen's u (0 = u)
    double t() const { return tu > 0 ? tu : u; }

    /// Captions on the touch screen's portrait page (tu set) are 1.25 times larger: at 1.5u they were ~10 px caps on
    /// the 1080x1920 panel (visual QA AP-20, CL-12, K1-19).
    void caption(const std::string& text, float units, double cx, double cy, Anchor a, double room, bool dim = false) {
        l.captions.push_back({text, tu > 0 ? units * CAPTION_PORTRAIT : units, cx, cy, a, room, dim});
    }
    /// The stepper of `key` at the right of the row; returns where the left part ends. Style review S-021: the
    /// - / + keys are 4.8 x 4.8u (hit area 6 x 6u, mechjeb_hit) and the value keeps its 11u; the unit column is
    /// gone, the unit follows the label instead ("TURN START ALT  km").
    double stepper(const std::string& key) {
        const double bw = STEP * u, vw = 11 * u, g = .5 * u, top = y + (RH - STEP) / 2 * u;
        const Rect plus = Rect::f(x + w - bw, top, bw, STEP * u);
        const Rect value = Rect::f(plus.x - g - vw, y, vw, RH * u);
        const Rect minus = Rect::f(value.x - g - bw, top, bw, STEP * u);
        l.items.push_back({MjControl{MjControl::Minus, 0, key}, minus, "-"});
        l.items.push_back({MjControl{MjControl::Value, 0, key}, value, ""});
        l.items.push_back({MjControl{MjControl::Plus, 0, key}, plus, "+"});
        return minus.x - .8 * u;
    }
    static std::string with_unit(const std::string& label, const MjField* f) {
        return f && *f->unit ? label + "  " + f->unit : label;
    }
    void number(const std::string& key) {
        const double left = stepper(key);
        const MjField* f = mj_field(key);
        caption(with_unit(f ? f->label : key, f), 1.5f, x, y + RH * u / 2, Anchor::MidLeft, left - x);
        y += PITCH * u;
    }
    void flag_number(const std::string& flag, const std::string& key) {
        const double left = stepper(key);
        const MjField* f = mj_field(flag);
        l.items.push_back({MjControl{MjControl::Flag, 0, flag}, Rect::f(x, y, left - x, RH * u),
                           with_unit(f ? f->label : flag, mj_field(key))});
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
        l.arm_text = Rect::f(x, y + bh + .3 * t(), aw + 4 * t(), 2.4 * t());
        y += bh + 4.4 * t();  // a gap under ARM's SAFE line: STATUS below it read as one block (visual QA AP-06, CL-14)
    }
    // Readouts are not controls: on the touch screen they keep the screen's unit (t), not the finger-sized rows.
    /// A reported number: its label, a window where the stepper would be and the unit.
    void readout(const std::string& key, const char* label = nullptr) {
        const MjField* f = mj_field(key);
        const double ru = t(), vw = 11 * ru + 2 * (STEP + .5) * ru;  // where a stepper's keys and value would be (S-021)
        const Rect face = Rect::f(x + w - vw, y, vw, RH * ru);
        l.readouts.push_back({face, key, MjReadout::Number});
        caption(with_unit(label ? label : f ? f->label : key, f), 1.5f, x, y + RH * ru / 2, Anchor::MidLeft,
                face.x - .8 * ru - x);
        y += PITCH * ru;
    }
    /// A reported text (or a text built from the report: `kind`): its label on the left, the text in the rest.
    void text(const std::string& key, const char* label, MjReadout::Kind kind = MjReadout::Text,
              const std::string& key2 = "", const std::string& none = "") {
        const double ru = t(), lw = w * .56;  // room for MechJeb's long planner labels
        caption(label, 1.5f, x, y + RH * ru / 2, Anchor::MidLeft, lw - .6 * ru);
        l.readouts.push_back({Rect::f(x + lw, y, w - lw, RH * ru), key, kind, key2, none});
        y += (RH + .5) * ru;
    }
    /// The Rendezvous Planner's message line across the group (MechJeb's own text, amber).
    void message() {
        const double ru = t();
        l.readouts.push_back({Rect::f(x, y, w, RH * ru), "rendezvous.planner_error", MjReadout::Message});
        y += (RH + .5) * ru;
    }
    /// An action button with the setting it uses at its right ("ESTABLISH NEW ORBIT" [- 200 +], "NEW ORBIT AT km").
    void action_number(const char* action, const std::string& key) {
        const double left = stepper(key);
        const Rect value = l.items[l.items.size() - 2].face;
        const int a = mj_action_index(action);
        l.items.push_back({MjControl{MjControl::Action, a}, Rect::f(x, y, left - x, RH * u),
                           a >= 0 ? mj_actions()[size_t(a)].legend : action});
        const MjField* f = mj_field(key);
        const bool unit = f && *f->unit;
        if (unit)  // the unit under the value window, as MechJeb's "km" beside its text box
            caption(f->unit, 1.4f, value.centerx(), y + RH * u + .2 * t(), Anchor::MidTop, value.w, true);
        y += PITCH * u + (unit ? 1.8 * t() : 0);
    }
    /// STATUS, MechJeb's text (two lines) and the last refusal.
    void status() {
        const double u = t();
        caption("STATUS", 1.4f, x, y, Anchor::TopLeft, w, true);
        l.status = Rect::f(x, y + 2 * u, w, 4.6 * u);
        l.notice = Rect::f(x, l.status.bottom() + .2 * u, w, 2.4 * u);
        y = l.notice.bottom() + .8 * u;
    }
    /// FLIGHT: apoapsis, periapsis, altitude and vertical speed from the snapshot.
    void flight() {
        const double u = t();
        caption("FLIGHT", 1.4f, x, y, Anchor::TopLeft, w, true);
        y += 2.2 * u;
        static const char* const names[4] = {"APOAPSIS  km", "PERIAPSIS  km", "ALTITUDE  km", "VERTICAL  m/s"};
        const double fw = (w - 1.2 * u) / 2;
        // Each caption sits right above its own window (it was under it, halfway to the next one: visual QA AP-04).
        for (int i = 0; i < 4; ++i) {
            const double fx = x + (i % 2) * (fw + 1.2 * u), fy = y + (i / 2) * 7.2 * u;
            // right-aligned, over the digits: segment windows are right-aligned in their face (Apollo, Steampunk)
            caption(names[i], 1.3f, fx + fw, fy, Anchor::TopRight, fw, true);
            l.flight[size_t(i)] = Rect::f(fx, fy + 2.4 * u, fw, 4.2 * u);
        }
        y += 14.6 * u;  // the last windows end 13.8u down: keep them off the frame's bottom rail (S-015)
    }
};

/// Places a module page's groups down the detail columns, then on further sheets: each group is built where it
/// would go, measured, and moved to the next column (or sheet) when it does not fit. Only the wanted sheet's
/// controls, captions and readouts stay in the layout; the last group of each column reaches the bottom.
struct Flow {
    MechJebLayout& l;
    double u, top, bottom, g, colw;
    std::vector<double> xs;
    int want = 0;
    int sheet = 0, col = 0;
    double y = 0;
    std::vector<int> last;  ///< per column, the wanted sheet's last group (index in l.groups), -1 none
    double in = 0;          ///< from a group's top to its first row (below the frame's title)
    double tu = 0;          ///< Rows::tu
    /// One column (the touch screen's portrait page): a group goes to the first sheet with room for it, not only to
    /// the last one, so a long group moved to the next sheet does not leave half a sheet empty (visual QA K2-23).
    bool fill = false;
    std::vector<double> ys;  ///< fill: the next free y of each sheet

    /// `columns` 0: three when the width allows, else two. `title` > 0: the title band in pixels (else IN units).
    Flow(MechJebLayout& layout, double unit, double x0, double width, double top_, double bottom_, int wanted,
         int columns = 0, double title = 0)
        : l(layout), u(unit), top(top_), bottom(bottom_), g(1.8 * unit), want(wanted), y(top_),
          in(title > 0 ? title : IN * unit) {
        const int n = columns > 0 ? columns : width >= 3 * 44 * u + 2 * g ? 3 : 2;
        colw = (width - (n - 1) * g) / n;
        for (int i = 0; i < n; ++i) xs.push_back(x0 + i * (colw + g));
        last.assign(size_t(n), -1);
    }
    double inner() const { return colw - 2 * PAD * u; }

    void add(const char* title, const std::function<void(Rows&)>& build) {
        const size_t ni = l.items.size(), nc = l.captions.size(), nr = l.readouts.size();
        const Rect arm = l.arm_text, status = l.status, notice = l.notice;
        const auto flight = l.flight;
        Rows r{l, u, xs[size_t(col)] + PAD * u, inner(), y + in, tu};
        build(r);
        const double h = r.y - y + .4 * u;
        const double x_built = xs[size_t(col)], y_built = y;
        if (fill) {
            if (ys.empty()) ys.push_back(top);
            size_t s = 0;
            while (s < ys.size() && ys[s] > top + 1 && ys[s] + h > bottom + 1) ++s;
            if (s == ys.size()) ys.push_back(top);
            sheet = int(s), y = ys[s];
        } else if (y > top + 1 && y + h > bottom + 1) {  // does not fit below the groups already in this column
            if (++col == int(xs.size())) col = 0, ++sheet;
            y = top;
        }
        const double dx = xs[size_t(col)] - x_built, dy = y - y_built;
        if (sheet != want) {  // another sheet: nothing of it in this layout
            l.items.resize(ni), l.captions.resize(nc), l.readouts.resize(nr);
            l.arm_text = arm, l.status = status, l.notice = notice, l.flight = flight;
        } else {
            for (size_t i = ni; i < l.items.size(); ++i) l.items[i].face = l.items[i].face.move(dx, dy);
            for (size_t i = nc; i < l.captions.size(); ++i) l.captions[i].x += dx, l.captions[i].y += dy;
            for (size_t i = nr; i < l.readouts.size(); ++i) l.readouts[i].face = l.readouts[i].face.move(dx, dy);
            auto moved = [&](Rect& now, const Rect& before) {
                if (!(now == before)) now = now.move(dx, dy);
            };
            moved(l.arm_text, arm), moved(l.status, status), moved(l.notice, notice);
            for (size_t i = 0; i < l.flight.size(); ++i) moved(l.flight[i], flight[i]);
            l.groups.push_back({Rect::f(xs[size_t(col)], y, colw, h), title});
            last[size_t(col)] = int(l.groups.size()) - 1;
        }
        y += h + g;
        if (fill) ys[size_t(sheet)] = y, y = ys.back();  // build the next group where a new sheet's would start
    }
    /// Stretch each column's last group to the bottom; the number of sheets.
    int finish() {
        for (int gi : last)
            if (gi >= 0) l.groups[size_t(gi)].rect.h = int(bottom - l.groups[size_t(gi)].rect.y);
        return fill ? std::max(1, int(ys.size())) : sheet + 1;
    }
};

/// Every module page's groups, the one with ARM / ENGAGE first so it is always on the first sheet.
void page_groups(Flow& f, MjPage page, int path) {
    const double u = f.u;
    switch (page) {
        case MjPage::Ascent:
            f.add("LAUNCH", [&](Rows& r) {
                const double ix = r.x, iw = r.w, bh = 7 * u, aw = iw * .2, dw = iw * .3, ew = iw - aw - dw - 1.6 * u;
                MechJebLayout& l = r.l;
                const Rect arm = Rect::f(ix, r.y, aw, bh);
                l.items.push_back({MjControl{MjControl::Arm}, arm, "ARM"});
                l.items.push_back({MjControl{MjControl::Action, int(MjAction::Engage)}, Rect::f(arm.right() + .8 * u, r.y, ew, bh),
                                   mj_action_legend(MjAction::Engage)});
                l.items.push_back({MjControl{MjControl::Action, int(MjAction::Disengage)}, Rect::f(ix + iw - dw, r.y, dw, bh),
                                   mj_action_legend(MjAction::Disengage)});
                l.arm_text = Rect::f(ix, r.y + bh + .3 * r.t(), aw + 4 * r.t(), 2.4 * r.t());
                r.y += bh + 3.2 * r.t();
                const double hw = (iw - .8 * u) / 2;
                l.items.push_back({MjControl{MjControl::Action, int(MjAction::LaunchRendezvous)}, Rect::f(ix, r.y, hw, RH * u),
                                   mj_action_legend(MjAction::LaunchRendezvous)});
                l.items.push_back({MjControl{MjControl::Action, int(MjAction::LaunchTargetPlane)},
                                   Rect::f(ix + hw + .8 * u, r.y, hw, RH * u), mj_action_legend(MjAction::LaunchTargetPlane)});
                r.y += PITCH * u;
                l.items.push_back({MjControl{MjControl::Action, int(MjAction::AbortTimedLaunch)}, Rect::f(ix, r.y, iw, RH * u),
                                   mj_action_legend(MjAction::AbortTimedLaunch)});
                r.y += (PITCH + .6) * u;
                r.status();
                r.flight();
            });
            f.add("TARGET ORBIT", [&](Rows& r) {
                r.number("ascent.altitude");
                r.number("ascent.inclination");
            });
            f.add("ASCENT PATH", [&](Rows& r) {
                const double pw = (r.w - 1.6 * u) / 3;
                for (int i = 0; i < 3; ++i)
                    r.l.items.push_back({MjControl{MjControl::Path, i}, Rect::f(r.x + i * (pw + .8 * u), r.y, pw, RH * u), MJ_PATHS[i]});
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
                    r.caption("MORE GRAVITY TURN SETTINGS IN A LATER VERSION", 1.4f, r.x, r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                    r.y += PITCH * u;
                } else if (path == 2) {
                    for (const char* k : {"ascent.pvg.desired_apoapsis", "ascent.pvg.desired_attach_alt", "ascent.pvg.desired_fpa",
                                          "ascent.pvg.pitch_start_velocity", "ascent.pvg.pitch_rate"})
                        r.number(k);
                } else {
                    r.caption("PATH SETTINGS: NO DATA", 1.5f, r.x, r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                    r.y += PITCH * u;
                }
            });
            f.add("STAGING & FINISH", [&](Rows& r) {
                r.flag_number("ascent.autostage", "ascent.last_stage");
                r.flags({"ascent.autodeploy_solar_panels", "ascent.autodeploy_antennas"});
                r.flags({"ascent.skip_circularization"});
            });
            f.add("GUIDANCE", [&](Rows& r) {
                r.flag_number("ascent.force_roll", "ascent.vertical_roll");
                r.number("ascent.turn_roll");
                r.flag_number("ascent.limit_aoa", "ascent.max_aoa");
                r.flag_number("ascent.limit_qa", "ascent.max_qa");
                r.flag_number("ascent.corrective_steering", "ascent.corrective_steering_gain");
            });
            f.add("THRUST", [&](Rows& r) {
                r.flag_number("thrust.limit_q", "thrust.max_q");
                r.flag_number("thrust.limit_acceleration", "thrust.max_acceleration");
                r.flag_number("thrust.limit_throttle", "thrust.max_throttle");
                r.flag_number("thrust.limit_min_throttle", "thrust.min_throttle");
                r.flags({"thrust.limit_overheat", "thrust.smooth_throttle"});
            });
            break;
        case MjPage::Maneuver:
            f.add("EXECUTE", [&](Rows& r) {
                r.arm({"node.execute_one", "node.abort"});
                r.readout("node.next_in");
                r.readout("node.next_dv");
            });
            f.add("NODES", [&](Rows& r) {
                r.actions({"maneuver.create", "maneuver.replace"});
                r.actions({"maneuver.remove_all"});
                r.readout("node.count");
                r.status();
            });
            f.add("OPERATION", [&](Rows& r) { r.choices("maneuver.operation", mj_operations(), 2); });
            f.add("PARAMETERS", [&](Rows& r) {
                for (const char* k : {"maneuver.apoapsis", "maneuver.periapsis", "maneuver.inclination"}) r.number(k);
            });
            f.add("WHEN", [&](Rows& r) {
                r.choices("maneuver.time_ref", mj_time_refs(), 2);
                r.number("maneuver.lead_time");
                r.number("maneuver.time_altitude");
            });
            break;
        case MjPage::Node:
            f.add("EXECUTE", [&](Rows& r) {
                r.arm({"node.execute_one", "node.abort"});
                r.actions({"node.execute_all"});
                r.status();
                r.flight();
            });
            f.add("NEXT NODE", [&](Rows& r) {
                r.readout("node.count");
                r.readout("node.next_in");
                r.readout("node.next_dv");
                r.text("node.burn_time", "BURN TIME", MjReadout::Plain);  // "24s", not "24S" (visual QA K1-17)
            });
            f.add("EXECUTOR SETTINGS", [&](Rows& r) {
                r.flags({"node.autowarp"});
                r.flags({"node.rcs_only", "node.kill_roll"});
                r.number("node.lead_time");
                r.caption("LEAD TIME: START THE BURN THIS EARLY", 1.3f, r.x, r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                r.y += PITCH * u;
            });
            break;
        case MjPage::Landing:
            f.add("AUTOPILOT", [&](Rows& r) {
                r.arm({"landing.land_target", "landing.stop"});
                r.actions({"landing.land_somewhere"});
                r.status();
                r.flight();
            });
            f.add("TARGET", [&](Rows& r) {
                r.number("landing.target_lat");
                r.number("landing.target_lon");
                r.actions({"landing.target_ksc"});
                r.caption("A TYPED LATITUDE OR LONGITUDE SETS THE TARGET", 1.3f, r.x, r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                r.y += PITCH * u;
            });
            f.add("OPTIONS", [&](Rows& r) {
                r.number("landing.touchdown_speed");
                r.flag_number("landing.deploy_gears", "landing.limit_gears_stage");
                r.flag_number("landing.deploy_chutes", "landing.limit_chutes_stage");
                r.flags({"landing.rcs_adjustment"});
            });
            break;
        case MjPage::Rendezvous:
            // MechJeb's Rendezvous Autopilot and Rendezvous Planner windows, line for line (user, 2026-12-05, with an
            // in-game screenshot): both in the one page, the autopilot first.
            f.add("AUTOPILOT", [&](Rows& r) {
                r.text("target.name", "RENDEZVOUS TARGET", MjReadout::Text, "", "NONE: SELECT ONE IN THE GAME");
                r.arm({"rendezvous.engage", "rendezvous.disengage"});
                for (const char* k : {"rendezvous.desired_distance", "rendezvous.max_phasing_orbits", "rendezvous.max_closing_speed"})
                    r.number(k);
                r.flags({"rendezvous.autowarp"});
                r.status();
            });
            f.add("PLANNER", [&](Rows& r) {
                r.text("rendezvous.target_pe", "TARGET ORBIT", MjReadout::Orbit, "rendezvous.target_ap");
                r.text("rendezvous.orbit_pe", "CURRENT ORBIT", MjReadout::Orbit, "rendezvous.orbit_ap");
                r.text("rendezvous.relative_inclination", "RELATIVE INCLINATION", MjReadout::Angle);
                r.text("rendezvous.closest_approach_in", "TIME UNTIL CLOSEST APPROACH", MjReadout::Duration);
                r.text("rendezvous.closest_approach_separation", "SEPARATION AT CLOSEST APPROACH", MjReadout::Distance);
                r.message();
                // MechJeb's buttons, in its order
                r.actions({"rendezvous.align_planes"});
                r.action_number("rendezvous.establish_orbit", "rendezvous.phasing_altitude");
                r.actions({"rendezvous.hohmann"});
                r.actions({"rendezvous.match_velocities"});
                r.actions({"rendezvous.get_closer"});
                r.actions({"rendezvous.remove_nodes"});
                r.flags({"rendezvous.autowarp"});
            });
            break;
        case MjPage::Docking: {
            const bool rdv = false;
            f.add("AUTOPILOT", [&](Rows& r) {
                r.arm({rdv ? "rendezvous.engage" : "docking.engage", rdv ? "rendezvous.disengage" : "docking.disengage"});
                r.status();
                r.caption(rdv ? "NEEDS A TARGET VESSEL" : "NEEDS A TARGET DOCKING PORT AND RCS", 1.3f, r.x,
                          r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                r.y += PITCH * u;
            });
            f.add("TARGET", [&](Rows& r) {
                r.text("target.name", "NAME");
                r.readout("target.distance");
                r.readout("target.speed");
            });
            f.add("SETTINGS", [&](Rows& r) {
                if (rdv) {
                    for (const char* k : {"rendezvous.desired_distance", "rendezvous.max_phasing_orbits", "rendezvous.max_closing_speed"})
                        r.number(k);
                } else {
                    r.number("docking.speed_limit");
                    r.flag_number("docking.force_roll", "docking.roll");
                    r.flag_number("docking.override_safe_distance", "docking.safe_distance");
                    r.flag_number("docking.override_target_size", "docking.target_size");
                }
            });
            break;
        }
        case MjPage::Translatron:
            f.add("MODE", [&](Rows& r) {
                r.arm({"translatron.off"});
                r.actions({"translatron.keep_orbital", "translatron.keep_surface"});
                r.actions({"translatron.keep_vertical", "translatron.direct"});
                r.actions({"translatron.panic"});
                r.caption("PANIC: KILL THE BURN, STAGE AWAY, HOLD VERTICAL", 1.3f, r.x, r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                r.y += PITCH * u;
            });
            f.add("STATE", [&](Rows& r) {
                r.status();
                r.flight();
            });
            f.add("SPEED", [&](Rows& r) {
                r.number("translatron.speed");
                r.actions({"translatron.exec"});
                r.readout("translatron.active_speed");
                r.flags({"translatron.kill_h"});
            });
            break;
        case MjPage::Spaceplane:
            f.add("AUTOPILOT", [&](Rows& r) {
                r.arm({"spaceplane.autoland", "spaceplane.off"});
                r.actions({"airplane.engage", "airplane.disengage"});
                r.status();
                r.flight();
            });
            f.add("AUTOLAND", [&](Rows& r) {
                r.number("spaceplane.runway");
                r.text("spaceplane.runway_name", "NAME");
                for (const char* k : {"spaceplane.glideslope", "spaceplane.approach_speed", "spaceplane.touchdown_speed",
                                      "spaceplane.max_bank"})
                    r.number(k);
                r.flags({"spaceplane.brake_on_landing"});
            });
            f.add("HOLDS", [&](Rows& r) {
                r.flag_number("airplane.heading_hold", "airplane.heading");
                r.flag_number("airplane.altitude_hold", "airplane.altitude");
                r.flag_number("airplane.vspeed_hold", "airplane.vspeed");
                r.flag_number("airplane.speed_hold", "airplane.speed");
                r.flag_number("airplane.roll_hold", "airplane.roll");
            });
            break;
        case MjPage::SmartAss: {
            const auto& all = mj_smartass_targets();
            const std::vector<MjChoice> orbital(all.begin(), all.begin() + 9), surface(all.begin() + 9, all.begin() + 15),
                target(all.begin() + 15, all.end());
            f.add("OPTIONS", [&](Rows& r) {
                r.flag_number("smartass.force_roll", "smartass.roll");
                r.flags({"smartass.auto_disable"});
                r.status();
                r.caption("A CHOICE ENGAGES AT ONCE, LIKE MECHJEB'S BUTTONS", 1.3f, r.x, r.y + RH * u / 2, Anchor::MidLeft, r.w, true);
                r.y += PITCH * u;
            });
            f.add("ORBITAL", [&](Rows& r) { r.choices("smartass.target", orbital, 2); });
            f.add("SURFACE", [&](Rows& r) { r.choices("smartass.target", surface, 2); });
            f.add("TARGET", [&](Rows& r) { r.choices("smartass.target", target, 2); });
            f.add("SURFACE ATTITUDE", [&](Rows& r) {
                for (const char* k : {"smartass.surface_heading", "smartass.surface_pitch", "smartass.surface_roll"}) r.number(k);
            });
            break;
        }
        default: break;
    }
}

}  // namespace

// ============================================================================================ layout
namespace {

/// The touch screen's portrait MechJeb (two displays, docs/hmi.rst "Two displays"; redesign approved by the user,
/// 2026-12-05): no ribbon. A 7.8u page bar on top: "MODULES" back to the list at its left on a module page, the
/// module's name, MechJeb's state at the right, or a red DISENGAGE there while an autopilot runs. Below it either the
/// module list (nine full-width rows, MJ_HOME_ORDER) or the module's page at full height in one column with its rows
/// 1.7 times as tall (7.8u, at least 90 px: every key a finger target); the sheets beyond the first behind a
/// full-width PAGE n/m key at the bottom.
MechJebLayout mechjeb_layout_portrait(const Canvas& c, MjPage page, int path, int sheet, bool home) {
    constexpr double ROW = 1.7;  // the page's row unit, in u
    const double u = c.u, W = c.w, m = 1.5 * u, H = c.h;
    const int module = std::clamp(int(page) - 1, 0, MJ_MODULE_COUNT - 1);
    const double bh = 7.8 * u, gap = .8 * u;
    const Rect bar = Rect::f(m, m, W - 2 * m, bh);
    const double top = bar.bottom() + 1.5 * u;
    auto head = [&](MechJebLayout& l) {
        l.ribbon = ribbon_layout(c);  // empty tabs on the touch screen
        l.bar = bar;
        l.home = home;
        l.message = Rect::f(m, top, W - 2 * m, H - m - top);
        double title_x = bar.x + 1.2 * u;
        if (!home) {
            const Rect back = Rect::f(bar.x, bar.y, 22 * u, bar.h);
            l.items.push_back({MjControl{MjControl::Back}, back, "<  MODULES"});
            title_x = back.right() + 1.6 * u;
        }
        // DISENGAGE: always placed, drawn and answering only while an autopilot runs (paint_mechjeb, MechJebInput).
        const int all = mj_action_index("all.disengage");
        l.items.push_back({MjControl{MjControl::Action, all}, Rect::f(bar.right() - 26 * u, bar.y, 26 * u, bar.h),
                           mj_actions()[size_t(all)].legend});
        // The control strip already says MECHJEB: the bar names the module only (the list: MechJeb itself).
        l.captions.push_back({home ? "MECHJEB 2" : MJ_MODULES[module].title, 2.4f, title_x, double(bar.centery()),
                              Anchor::MidLeft, bar.right() - 27 * u - title_x, false, true});
    };
    if (home) {
        MechJebLayout l;
        head(l);
        const double rh = std::min(13.0 * u, (H - m - top - (MJ_MODULE_COUNT - 1) * gap) / MJ_MODULE_COUNT);
        for (int row = 0; row < MJ_MODULE_COUNT; ++row)
            l.items.push_back({MjControl{MjControl::Module, MJ_HOME_ORDER[row]}, Rect::f(m, top + row * (rh + gap), W - 2 * m, rh), ""});
        return l;
    }
    auto build = [&](int want, double bottom) {
        MechJebLayout l;
        head(l);
        Flow f(l, ROW * u, m, W - 2 * m, top, bottom, want, 1, IN * u);
        f.tu = u;  // STATUS, FLIGHT and readouts are text and windows: the screen's own unit
        f.fill = true;
        page_groups(f, page, page == MjPage::Ascent ? path : -1);
        l.sheets = f.finish();
        l.sheet = want;
        if (l.sheets > 1)
            l.items.push_back({MjControl{MjControl::Sheet}, Rect::f(m, H - m - bh, W - 2 * m, bh), fmt::str("PAGE %d/%d  >", want + 1, l.sheets)});
        return l;
    };
    // The PAGE key names the next sheet's first group ("PAGE 1/2  \xC2\xB7  PLANNER  >").
    auto named = [&](MechJebLayout l, double bottom) {
        if (l.sheets > 1) {
            const MechJebLayout next = build((l.sheet + 1) % l.sheets, bottom);
            for (MjItem& it : l.items)
                if (it.ctl.kind == MjControl::Sheet && !next.groups.empty())
                    it.legend = fmt::str("PAGE %d/%d  \xC2\xB7  %s  >", l.sheet + 1, l.sheets, next.groups[0].title.c_str());
        }
        return l;
    };
    // One sheet when everything fits down to the bottom; otherwise room for the PAGE n/m key.
    const MechJebLayout whole = build(0, H - m);
    if (whole.sheets == 1) return whole;
    const double bottom = H - m - bh - 1.2 * u;
    MechJebLayout l = build(std::max(0, sheet), bottom);
    if (sheet < 0 || sheet >= l.sheets) l = build(((sheet % l.sheets) + l.sheets) % l.sheets, bottom);
    return named(std::move(l), bottom);
}

}  // namespace

Rect stepper_glyph(const Rect& key) {
    const double side = std::min(key.w, key.h), len = std::round(side * .4), bar = std::max(2.0, std::round(side * .09));
    return Rect::f(std::round(key.centerx() - len / 2), std::round(key.centery() - bar / 2), len, bar);
}

const int MJ_HOME_ORDER[MJ_MODULE_COUNT] = {0, 1, 2, 4, 5, 3, 6, 7, 8};

MechJebLayout mechjeb_layout(const Canvas& c, MjPage page, int path, int sheet, bool home) {
    if (page == MjPage::Menu) page = MjPage::Ascent;  // the menu is always beside a module page
    if (c.touch_panel && c.h > c.w) return mechjeb_layout_portrait(c, page, path, sheet, home);
    const double u = c.u, W = c.w, m = 2.5 * u, g = 1.8 * u;
    const RibbonLayout ribbon = ribbon_layout(c);
    const double bar_y = ribbon.ribbon.bottom() + .6 * u, top = bar_y + 5.8 * u, bottom = c.h - 1.5 * u;
    const double menu_w = (W - 2 * m - 2 * g) / 3, detail_x = m + menu_w + g;
    const int module = std::clamp(int(page) - 1, 0, MJ_MODULE_COUNT - 1);
    auto build = [&](int want) {
        MechJebLayout l;
        l.ribbon = ribbon;
        for (int i = 0; i < FLIGHT_SCENES; ++i)
            if (l.ribbon.tabs[size_t(i)].w > 0)  // only the screen's own scenes (none on the touch screen)
                l.items.push_back({MjControl{MjControl::Tab, i}, l.ribbon.tabs[size_t(i)], ctl_legend(ctl_at(Ctl::TabInstruments, i))});
        l.bar = Rect::f(m, bar_y, W - 2 * m, 4.6 * u);
        // The menu: every module, the shown one lit, a dot that turns green while its autopilot runs.
        const Rect menu = Rect::f(m, top, menu_w, bottom - top);
        l.groups.push_back({menu, "MODULES"});
        const double mx = menu.x + PAD * u, mw = menu.w - 2 * PAD * u, my = menu.y + IN * u, gap = .8 * u;
        const double bh = std::min(7.0 * u, (menu.bottom() - PAD * u - my - (MJ_MODULE_COUNT - 1) * gap) / MJ_MODULE_COUNT);
        for (int i = 0; i < MJ_MODULE_COUNT; ++i)
            l.items.push_back({MjControl{MjControl::Module, i}, Rect::f(mx, my + i * (bh + gap), mw, bh), MJ_MODULES[i].title});
        // The module's page beside it.
        Flow f(l, u, detail_x, W - m - detail_x, top, bottom, want);
        page_groups(f, page, page == MjPage::Ascent ? path : -1);
        l.sheets = f.finish();
        l.sheet = want;
        l.captions.push_back({std::string("MECHJEB 2  \xC2\xB7  ") + MJ_MODULES[module].title, 2.2f, l.bar.x + 1.2 * u,
                              double(l.bar.centery()), Anchor::MidLeft, l.bar.w * .36, false, true});
        if (l.sheets > 1)  // PAGE n/m: the next sheet of this module
            l.items.push_back({MjControl{MjControl::Sheet}, Rect::f(l.bar.x + l.bar.w * .385, l.bar.y + .5 * u, 15 * u, l.bar.h - u),
                               fmt::str("PAGE %d/%d  >", want + 1, l.sheets)});
        return l;
    };
    MechJebLayout l = build(std::max(0, sheet));
    if (sheet < 0 || sheet >= l.sheets) l = build(((sheet % l.sheets) + l.sheets) % l.sheets);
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
    // S-021: a stepper key answers within 6 x 6u around it (its face is 4.8u), where nothing else was hit.
    for (const MjItem& i : l.items)
        if (i.ctl.kind == MjControl::Minus || i.ctl.kind == MjControl::Plus) {
            const int grow = int(std::lround(i.face.h * (STEP_HIT / STEP - 1)));
            if (in(i.face.inflate(grow, grow))) return i.ctl;
        }
    return std::nullopt;
}

bool mj_module_flying(int i, const MechJebReport& r) {
    return i != 1 && mj_module_engaged(i, r).value_or(false);
}

std::string mj_autopilot_chip(const MechJebReport& r) {
    static const char* const names[MJ_MODULE_COUNT] = {"ASCENT",     "", "NODE",       "LANDING",     "RENDEZVOUS",
                                                       "DOCKING",    "TRANSLATRON",    "SPACEPLANE", "SMART A.S.S."};
    std::string list;
    for (int i = 0; i < MJ_MODULE_COUNT; ++i)
        if (mj_module_flying(i, r)) list += (list.empty() ? "" : " + ") + std::string(names[i]);
    return list.empty() ? "" : "AUTOPILOT ENGAGED  \xC2\xB7  " + list;
}

int mechjeb_path(const Snapshot& s) {
    if (!s.mechjeb || !s.mechjeb->ok()) return -1;
    const std::optional<double> p = s.mechjeb->number("ascent.path");
    return p && *p >= 0 && *p <= 2 && *p == std::round(*p) ? int(*p) : -1;
}

// ============================================================================================ composition
void paint_mechjeb(Canvas& c, bool art, const Snapshot& s, const MechJebView& v, CockpitPainter& p) {
    const MechJebInput* in = art ? nullptr : v.input;
    const MjPage page = v.input && v.input->page() != MjPage::Menu ? v.input->page() : MjPage::Ascent;
    const MechJebLayout l = mechjeb_layout(c, page, mechjeb_path(s), v.input ? v.input->sheet() : 0, v.input && v.input->home());
    const double u = c.u, now = v.now;
    const MechJebReport* mj = s.mechjeb && s.mechjeb->ok() ? s.mechjeb.get() : nullptr;
    const bool portrait = c.touch_panel && c.h > c.w;
    const int disengage_all = mj_action_index("all.disengage");
    const bool any_engaged = mj && mj_any_engaged(*mj);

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
    // R-031: while an autopilot flies the ship, a white lit chip replaces the version string.
    // The touch screen has its red DISENGAGE there instead.
    const std::string chip = mj && !portrait ? mj_autopilot_chip(*mj) : "";
    if (!art && portrait && any_engaged) {
        // the DISENGAGE key (below) takes the bar's right end
    } else if (!art && !chip.empty()) {
        // As wide as the bar allows right of PAGE n/m (or of the page title when the module has one sheet).
        double left = l.bar.x + l.bar.w * .385;
        for (const MjItem& item : l.items)
            if (item.ctl.kind == MjControl::Sheet && l.bar.contains(item.face)) left = item.face.right() + 1.0 * u;
        const double room = l.bar.right() - .4 * u - left, h = l.bar.h - .6 * u;
        const double w = std::min(room, p.measure(c, chip, MJ_CHIP_UNITS) + 3.0 * u);
        const Rect face = Rect::f(l.bar.right() - .4 * u - w, l.bar.centery() - h / 2, w, h);
        c.rounded_rect(face, float(.4 * u), p.lamp_color(Lamp::White));
        p.text(c, chip, MJ_CHIP_UNITS, p.lit_ink(), face.centerx(), face.centery(), Anchor::Center, w - 2.0 * u);
    } else if (!art)
        p.text(c, state, 1.6f, tone == Lamp::Off ? p.key_ink() : p.lamp_color(tone), l.bar.right() - 1.2 * u,
               l.bar.centery(), Anchor::MidRight, portrait ? 25 * u : l.bar.w * .45);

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
                // The menu: the shown module lit; a dot at the left, green while that module's autopilot runs.
                const bool shown = !l.home && int(page) - 1 == k.index;
                // A skin with its own list idiom (terminal) draws the row and its state; the veils below stay shared.
                const int run = art || !mj ? 0
                                : mj_module_flying(k.index, *mj) ? 2
                                : mj_module_engaged(k.index, *mj).value_or(false) && !(l.home && k.index == 1) ? 1 : 0;
                const bool own = p.module_row(c, item.face, item.legend, MJ_MODULES[k.index].title,
                                              MJ_MODULES[k.index].summary, l.home, shown, run, art);
                if (l.home) {
                    // The touch list: a full-width key per module in the page bar's material (a lamp would put
                    // Steampunk's jewel under the text), its title and one-line description at the left.
                    const double tx = item.face.x + 4.2 * u, room = item.face.w * .62;
                    if (art && own) {
                    } else if (art) {
                        c.rounded_rect(item.face, float(.6 * u), p.key_fill());
                        // the key's own ink (light on every skin's key face; p.ink() is for engraved panel captions)
                        p.text(c, MJ_MODULES[k.index].title, 3.0f, p.key_ink(), tx, item.face.y + item.face.h * .36,
                               Anchor::MidLeft, room);
                        p.text(c, MJ_MODULES[k.index].summary, 1.9f, p.key_ink(), tx, item.face.y + item.face.h * .72,
                               Anchor::MidLeft, room);
                    } else if (mj) {
                        if (const auto why = mj_module_unavailable(k.index, *mj, s)) {
                            p.veil(c, item.face);  // not applicable now: dimmed, still opens
                            p.text(c, *why, 1.9f, p.veil_ink(), item.face.right() - 2.0 * u, item.face.centery(),
                                   Anchor::MidRight, item.face.w * .3);
                        }
                    }
                }
                if (!l.home && !own) {
                    // S-020: the module list letters at up to 2.6u (Apollo / Steampunk lamps start from 2.24u).
                    struct Base {
                        CockpitPainter& p;
                        ~Base() { p.legend_base = 0; }
                    } base{p};
                    p.legend_base = 2.6f;
                    p.lamp(c, item.face, item.legend, shown ? Lamp::White : Lamp::Off, art);
                }
                const float dx = float(item.face.x + 1.6 * u), dy = float(item.face.centery()), dr = float(.6 * u);
                // S-020: a working module says so in a word as well as with its green bar (the 0.6u dot alone was
                // the only cue): FLYING for the one flying the ship (R-031), RUNNING for one engaged otherwise.
                auto state_word = [&](const char* word) {
                    const Color ink = shown ? p.face_ink(Lamp::White) : Color{155, 242, 139};  // #9BF28B on dark faces
                    // The touch screen's narrower module keys: the word in the lower right corner, under the legend.
                    const bool corner = portrait && !l.home;
                    p.text(c, word, exact_units(2.2f), ink, item.face.right() - 1.0 * u,
                           corner ? item.face.bottom() - 1.3 * u : dy, Anchor::MidRight, item.face.w * .3);
                };
                if (own) {
                } else if (art) {
                    c.ring(dx, dy, dr, float(.15 * u), p.dim_ink());
                } else if (mj && mj_module_flying(k.index, *mj)) {
                    // R-031: the flying module's row gets a 0.8u green bar at its left and a 1.6u running ring.
                    const Color green = p.lamp_color(Lamp::Green);
                    c.fill_rect(float(item.face.x), float(item.face.y), float(.8 * u), float(item.face.h), green);
                    const float rx = float(item.face.x + 1.8 * u), rr = float(.8 * u);
                    c.circle(rx, dy, rr, green);
                    c.ring(rx, dy, rr, float(.18 * u), shown ? p.lit_ink() : p.dim_ink());
                    state_word("FLYING");
                } else if (mj && mj_module_engaged(k.index, *mj).value_or(false) && !(l.home && k.index == 1)) {
                    const Color green = p.lamp_color(Lamp::Green);
                    c.fill_rect(float(item.face.x), float(item.face.y), float(.8 * u), float(item.face.h), green);
                    c.circle(dx, dy, dr, green);
                    c.ring(dx, dy, dr, float(.15 * u), shown ? p.lit_ink() : p.dim_ink());
                    state_word("RUNNING");
                }
                if (!art && !MJ_MODULES[k.index].live) p.veil(c, item.face);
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
                p.choice(c, item.face, item.legend, mechjeb_path(s) == k.index ? Lamp::Green : Lamp::Off, art);
                break;
            case MjControl::Choice: {
                const std::optional<double> v = mj ? mj->number(k.key) : std::nullopt;
                p.choice(c, item.face, item.legend, v && *v == k.index ? Lamp::Green : Lamp::Off, art);
                if (!art && mj && k.key == "maneuver.time_ref" && mj->has("maneuver.time_refs") &&
                    std::find(offered.begin(), offered.end(), std::to_string(k.index)) == offered.end())
                    p.veil(c, item.face);  // not offered by this operation
                break;
            }
            case MjControl::Arm: p.lamp(c, item.face, item.legend, armed ? Lamp::Amber : Lamp::Off, art); break;
            case MjControl::Action: {
                if (k.index == disengage_all) {  // the touch screen's red DISENGAGE: only while an autopilot runs
                    if (!art && any_engaged) {
                        p.lamp(c, item.face, item.legend, Lamp::Off, true);
                        p.lamp(c, item.face, item.legend, Lamp::Red, false);
                    }
                    break;
                }
                // An action that starts something is lit green while the report says it runs (white while armed);
                // the timed launches are never green (MjActionInfo::lit), ABORT TIMED LAUNCH amber while a countdown runs.
                Lamp lit = Lamp::Off;
                if (k.index >= 0 && k.index < int(mj_actions().size())) {
                    const MjActionInfo& a = mj_actions()[size_t(k.index)];
                    const std::optional<double> v = mj && *a.confirm ? mj->number(a.confirm) : std::nullopt;
                    const bool on = a.lit && a.arm && a.expect != 0 && v && *v == a.expect;
                    if (on) lit = Lamp::Green;
                    else if (a.arm && armed && a.expect != 0 && std::string(a.confirm) != "translatron.mode") lit = Lamp::White;
                }
                if (k.index == int(MjAction::AbortTimedLaunch) && mj && mj->number("ascent.t_minus").value_or(0) > 0)
                    lit = Lamp::Amber;
                p.lamp(c, item.face, item.legend, lit, art);
                break;
            }
            case MjControl::Minus:
            case MjControl::Plus: {  // S-021: a 3.0u legend on the larger key
                struct Base {
                    CockpitPainter& p;
                    ~Base() { p.legend_base = 0; }
                } base{p};
                p.legend_base = 3.0f;
                p.lamp(c, item.face, "", Lamp::Off, art);
                // Visual QA CL-11: a font's "-" was ~5x3 px in a 95 px key. Drawn bars instead, 40 % of the key.
                const Rect g = stepper_glyph(item.face);
                c.fill_rect(float(g.x), float(g.y), float(g.w), float(g.h), p.key_ink());
                if (k.kind == MjControl::Plus) {
                    const Rect v = Rect::f(g.centerx() - g.h / 2.0, g.centery() - g.w / 2.0, g.h, g.w);
                    c.fill_rect(float(v.x), float(v.y), float(v.w), float(v.h), p.key_ink());
                }
                break;
            }
            default: p.lamp(c, item.face, item.legend, Lamp::Off, art); break;
        }
        // Without MechJeb data the page's controls cannot act: veiled, with no value behind them.
        const bool setting = k.kind != MjControl::Tab && k.kind != MjControl::Back && k.kind != MjControl::Module &&
                             k.kind != MjControl::Sheet && !(k.kind == MjControl::Action && k.index == disengage_all);
        if (!art && setting && !mj) p.veil(c, item.face);
        else if (!art && mj && (k.kind == MjControl::Value || k.kind == MjControl::Flag) && !mj->has(k.key))
            p.veil(c, item.face);  // this MechJeb has no such setting
    }

    for (const MjReadout& r : l.readouts) {
        if (r.kind != MjReadout::Number) {
            if (art || !mj) continue;
            std::string text;
            Color ink = p.ink();
            if (r.kind == MjReadout::Text || r.kind == MjReadout::Plain) {
                text = mj->text(r.key).value_or("");
                if (r.kind == MjReadout::Text) text = upper(text);
                if (text.empty() && !r.none.empty() && !mj->has(r.key)) text = r.none, ink = p.dim_ink();
            } else if (r.kind == MjReadout::Orbit) {  // "PE x AP", as MechJeb's planner
                const auto pe = mj->number(r.key), ap = mj->number(r.key2);
                if (pe && ap) text = fmt::distance(*pe) + "  x  " + fmt::distance(*ap);
            } else if (r.kind == MjReadout::Duration) {
                if (const auto t = mj->number(r.key)) text = fmt::duration(std::max(0.0, *t));
            } else if (r.kind == MjReadout::Angle) {  // MechJeb: "6.00º"
                if (const auto a = mj->number(r.key)) text = fmt::str("%.2f\xC2\xB0", *a);
            } else if (r.kind == MjReadout::Distance) {
                if (const auto m = mj->number(r.key)) text = fmt::distance(*m);
            } else {
                text = mj_rendezvous_message(*mj), ink = p.lamp_color(Lamp::Amber);
            }
            // values in the right value column, like the numbers' windows (visual QA CL-15); the message across
            const bool across = r.kind == MjReadout::Message;
            if (!text.empty())
                p.text(c, shorten_to(p, c, text, 1.6f, r.face.w), 1.6f, ink, across ? r.face.x : r.face.right(),
                       r.face.centery(), across ? Anchor::MidLeft : Anchor::MidRight, r.face.w);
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
                if (std::isfinite(values[i])) text = fmt::str("%.1f", std::clamp(values[i], -99999.0, 999999.0));
            }
            // one pattern for the four windows: equal widths and left edges (visual QA AP-04: 80.0 vs 26)
            p.readout(c, l.flight[size_t(i)], "888888.8", text, art);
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
                if (t > 0) status += "  \xC2\xB7  " + fmt::countdown(std::ceil(t));  // "T-0:12" (P2 m:ss rule)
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

    // The touch screen without MechJeb data: one clear sentence over the page (user-approved, 2026-12-05).
    if (!art && portrait && !mj && l.message.w > 0) {
        std::string head = "NO MECHJEB DATA", sub = s.mechjeb_problem.empty() ? "WAITING FOR THE GAME" : upper(s.mechjeb_problem);
        if (s.mechjeb && s.mechjeb->status == MechJebReport::Status::Missing)
            head = "MECHJEB IS NOT INSTALLED", sub = "INSTALL MECHJEB 2 IN THE GAME TO USE THESE MODULES";
        else if (s.mechjeb && s.mechjeb->status == MechJebReport::Status::NoCore)
            head = "MECHJEB NOT ON THIS VESSEL", sub = "THIS VESSEL HAS NO MECHJEB PART OR CORE";
        else if (s.mechjeb && s.mechjeb->status == MechJebReport::Status::Error)
            head = "MECHJEB ERROR", sub = upper(s.mechjeb->error);
        // the whole page below the bar: nothing under it can act without MechJeb
        const Rect box = l.message;
        c.rounded_rect(box, float(.8 * u), p.well());
        c.layout_box({Canvas::LayoutBox::Cover, box, {}, {}, ""});
        p.frame(c, box, "MECHJEB");
        const double cy = box.y + std::min(box.h * .4, 40 * u);
        p.text(c, head, 3.4f, p.lamp_color(Lamp::Amber), box.centerx(), cy, Anchor::Center, box.w - 4 * u);
        p.text(c, shorten_to(p, c, sub, 1.9f, box.w - 4 * u), 1.9f, p.ink(), box.centerx(), cy + 6 * u, Anchor::Center,
               box.w - 4 * u);
    }

    if (!in) return;
    for (const MjItem& item : l.items)
        if (!(item.ctl.kind == MjControl::Action && item.ctl.index == disengage_all && !any_engaged))
            p.feedback(c, item.face, in->feedback(item.ctl.id(), now), now);

    // The keypad overlay, on top of everything (live pass only).
    const Keypad& pad = in->keypad();
    if (!pad.is_open()) return;
    const KeypadLayout k = keypad_layout(c);
    const MjField* f = mj_field(pad.key());
    c.rounded_rect(Rect(0, l.ribbon.ribbon.bottom(), c.w, c.h - l.ribbon.ribbon.bottom()), 0, Color{0, 0, 0, 120});
    c.rounded_rect(k.rect.inflate(2 * u, 2 * u), float(.8 * u), p.well());  // one unit around the frame
    c.layout_box({Canvas::LayoutBox::Cover, Rect(0, l.ribbon.ribbon.bottom(), c.w, c.h - l.ribbon.ribbon.bottom()), {}, {}, ""});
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
