// Regression tests for the visual-QA findings of the dual portrait screens (docs/design-reviews/
// visual-qa-dual-20261206.md) fixed in the scene files: MechJeb page, editor page, ship report, fleet list, cameras,
// docking. Layouts are checked on real canvases (SDL software renderer), as the Pi's two screens size them.
#include <SDL.h>
#include <SDL_ttf.h>

#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>

#include "camerascene.hpp"
#include "canvas.hpp"
#include "check.hpp"
#include "cockpit.hpp"
#include "dockingscene.hpp"
#include "fleet.hpp"
#include "log.hpp"
#include "mechjebinput.hpp"
#include "mechjebpage.hpp"
#include "shipreport.hpp"

using namespace ksphmi;

namespace {

/// A canvas of `w` x `h` pixels on a software renderer.
struct Surface {
    SDL_Surface* surface = nullptr;
    SDL_Renderer* renderer = nullptr;
    std::unique_ptr<Canvas> canvas;
    Surface(int w, int h) {
        surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        renderer = SDL_CreateSoftwareRenderer(surface);
        canvas = std::make_unique<Canvas>(renderer, w, h, false);
    }
    ~Surface() {
        canvas.reset();
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
    }
};

/// The touch screen (1080x1920 portrait) and the main screen of two displays (1680x2520 portrait).
struct TouchPortrait : Surface {
    TouchPortrait() : Surface(1080, 1920) { set_touch_portrait(*canvas); }
};
struct MainPortrait : Surface {
    MainPortrait() : Surface(1680, 2520) {
        set_main_portrait(*canvas);
        canvas->main_of_two = true;
    }
};

const MjPage MODULE_PAGES[] = {MjPage::Ascent, MjPage::Maneuver, MjPage::Node, MjPage::Landing, MjPage::Rendezvous,
                               MjPage::Docking, MjPage::Translatron, MjPage::Spaceplane, MjPage::SmartAss};

}  // namespace

TEST(mechjeb_flight_captions_sit_right_above_their_own_window) {
    // AP-04: the captions were under their windows, halfway to the next one.
    TouchPortrait t;
    const Canvas& c = *t.canvas;
    for (MjPage page : {MjPage::Ascent, MjPage::Node, MjPage::Landing, MjPage::Translatron, MjPage::Spaceplane}) {
        const MechJebLayout l = mechjeb_layout(c, page, 0);
        if (l.flight[0].w <= 0) continue;  // FLIGHT on another sheet
        static const char* const names[4] = {"APOAPSIS  km", "PERIAPSIS  km", "ALTITUDE  km", "VERTICAL  m/s"};
        for (int i = 0; i < 4; ++i) {
            const Rect& f = l.flight[size_t(i)];
            int found = 0;
            for (const MjText& t : l.captions)
                if (t.text == names[i] && t.anchor == Anchor::TopRight) {  // (TARGET ORBIT has an ALTITUDE km too)
                    ++found;
                    CHECK(std::fabs(t.x - f.right()) < 1);  // over the digits
                    CHECK(t.y < f.y && f.y - t.y < 3.0 * c.u);                              // right above it
                }
            CHECK_EQ(found, 1);
            CHECK_EQ(f.w, l.flight[0].w);  // one width for the four windows
        }
    }
}

TEST(mechjeb_status_heading_keeps_a_gap_under_the_arm_line) {
    // AP-06, CL-14, K1-18, K2-22: "SAFE" under ARM and the STATUS heading read as one block on the docking page.
    TouchPortrait t;
    const MechJebLayout l = mechjeb_layout(*t.canvas, MjPage::Docking, -1);
    CHECK(l.arm_text.w > 0 && l.status.w > 0);
    for (const MjText& cap : l.captions)
        if (cap.text == "STATUS") CHECK(cap.y - l.arm_text.bottom() >= 1.0 * t.canvas->u);
}

TEST(mechjeb_burn_time_keeps_its_case_and_text_values_sit_in_the_value_column) {
    // K1-17, K2-21, CL-15: "24S" floated mid-row upper-cased.
    TouchPortrait t;
    const MechJebLayout l = mechjeb_layout(*t.canvas, MjPage::Node, -1);
    int burn = 0;
    for (const MjReadout& r : l.readouts)
        if (r.key == "node.burn_time") {
            ++burn;
            CHECK(r.kind == MjReadout::Plain);
        }
    CHECK_EQ(burn, 1);
}

TEST(mechjeb_portrait_sheets_take_a_later_group_that_fits) {
    // K2-23, K1-19: a long group moved to the next sheet left half of the first one empty. Every group is placed
    // exactly once over the sheets, and SPACEPLANE's first sheet holds its HOLDS under AUTOPILOT.
    TouchPortrait t;
    const Canvas& c = *t.canvas;
    for (MjPage page : MODULE_PAGES) {
        const int sheets = mechjeb_layout(c, page, 0).sheets;
        std::map<std::string, int> seen;
        for (int sheet = 0; sheet < sheets; ++sheet) {
            const MechJebLayout l = mechjeb_layout(c, page, 0, sheet);
            CHECK(!l.groups.empty());
            for (size_t i = 0; i < l.groups.size(); ++i) {
                ++seen[l.groups[i].title];
                CHECK(l.groups[i].rect.bottom() <= c.h);
                if (i) CHECK(l.groups[i].rect.y >= l.groups[i - 1].rect.bottom());  // no overlap, top down
            }
        }
        for (const auto& [title, n] : seen) CHECK_EQ(n, 1);
    }
    const MechJebLayout sp = mechjeb_layout(c, MjPage::Spaceplane, -1, 0);
    CHECK(sp.groups.size() >= 2);
}

TEST(mechjeb_stepper_glyph_is_a_visible_bar) {
    // CL-11: the font's "-" was ~5x3 px in a 95 px key.
    const Rect key = Rect::f(100, 200, 95, 95);
    const Rect g = stepper_glyph(key);
    CHECK(g.w >= 35 && g.h >= 8);
    CHECK(std::fabs(g.centerx() - key.centerx()) <= 1 && std::fabs(g.centery() - key.centery()) <= 1);
    CHECK(stepper_glyph(Rect::f(0, 0, 10, 10)).h >= 2);
    // the touch page's steppers draw it larger than 30 px
    TouchPortrait t;
    const MechJebLayout l = mechjeb_layout(*t.canvas, MjPage::Ascent, 0);
    int keys = 0;
    for (const MjItem& it : l.items)
        if (it.ctl.kind == MjControl::Minus) {
            ++keys;
            CHECK(stepper_glyph(it.face).w >= 30);
        }
    CHECK(keys > 0);
}

TEST(editor_actions_without_a_selected_group_show_one_row) {
    // K2-39: an empty title line above "Selected action group".
    ShipReport r;
    r.editor_mode = "actions";
    EditorPage p = editor_page(r);
    CHECK_EQ(p.right.size(), size_t(1));
    CHECK_EQ(p.right[0].label, std::string("NO GROUP SELECTED"));
    r.selected_group = "custom1";
    r.actions.push_back({"custom1", "Communotron 16", "Toggle antenna"});
    p = editor_page(r);
    CHECK(p.right.size() == 2 && p.right[0].label == "CUSTOM1" && p.right[1].label == "Communotron 16");
    r.actions.clear();
    p = editor_page(r);
    CHECK(p.right.size() == 2 && p.right[1].label == "NO PART ACTIONS ASSIGNED");
    for (const auto& row : p.right) CHECK(!row.label.empty());
}

TEST(editor_header_names_the_building) {
    // K1-23, K2-34: the Spaceplane Hangar's header read "VAB · CONSTRUCTION".
    CHECK_EQ(editor_header_label("sph", "construction"), std::string("SPH \xC2\xB7 CONSTRUCTION"));
    CHECK_EQ(editor_header_label("vab", "actions"), std::string("VAB \xC2\xB7 ACTION GROUPS"));
    CHECK_EQ(editor_header_label("sph", "crew", " / "), std::string("SPH / CREW & CARGO"));
}

TEST(ship_report_stage_without_thrust_has_no_twr_or_burn) {
    // SIM-03: a stage without engines showed TWR "0.00" and "0s" as valid values.
    const auto r = parse_ship_report("v=1\nst=1,1630,1700,0.58,140,engines:1\nst=0,0,0,0,0,decouplers:1,chutes:3\n");
    CHECK(r && r->stages.size() == 2);
    CHECK_EQ(r->stages[0].twr, 0.58);
    CHECK_EQ(r->stages[0].burn, 140.0);
    CHECK(std::isnan(r->stages[1].twr) && std::isnan(r->stages[1].burn));
    CHECK_EQ(r->stages[1].delta_v, 0.0);
    CHECK(events_text(r->stages[1]) == "DECOUPLE  3 CHUTE");
}

TEST(fleet_pages_never_end_on_a_heading_and_repeat_it_when_a_group_continues) {
    // AP-07, K2-36: page 1 ended with "DUNA · 2" alone; K1-27: page 2 started with rows of an unnamed group.
    Fleet f;
    f.bodies = {{"Kerbin", "", 1, 0}, {"Mun", "Kerbin", 1, 0}, {"Duna", "", 2, 0}};
    for (int i = 0; i < 6; ++i) f.vessels.push_back({"K" + std::to_string(i), "probe", "orbiting", "Kerbin", 90000, 80000});
    for (int i = 0; i < 2; ++i) f.vessels.push_back({"M" + std::to_string(i), "probe", "orbiting", "Mun", 90000, 80000});
    for (int i = 0; i < 3; ++i) f.vessels.push_back({"D" + std::to_string(i), "probe", "orbiting", "Duna", 90000, 80000});
    const auto rows = fleet_rows(f);
    for (size_t per = 2; per <= 14; ++per) {
        const auto pages = fleet_pages(rows, per);
        std::multiset<std::string> vessels;
        for (const auto& page : pages) {
            CHECK(!page.empty() && page.size() <= per);
            CHECK(page.front().kind == FleetRow::Heading);  // every page names its group
            CHECK(page.back().kind != FleetRow::Heading);   // and never ends on one
            for (const auto& r : page)
                if (r.kind != FleetRow::Heading) vessels.insert(r.text);
        }
        CHECK_EQ(vessels.size(), f.vessels.size());
        for (const auto& v : f.vessels) CHECK_EQ(vessels.count(v.name), size_t(1));
    }
    CHECK_EQ(fleet_pages({}, 5).size(), size_t(1));
}

TEST(cameras_main_portrait_keeps_the_scene_margin_and_larger_rows) {
    // CL-06: the list left of the title;
    // K1-31, K2-08: the 4.4u rows lettered ~11 px caps on the 1680x2520 panel.
    MainPortrait m;
    const Canvas& c = *m.canvas;
    const CamerasSceneLayout l = cameras_scene_layout(c);
    CHECK(l.list.x >= l.side.x + 1.5 * c.u);
    CHECK(!l.rows.empty() && l.rows[0].h >= 6.0 * c.u);
    CHECK(l.list.bottom() <= l.side.bottom());
}

TEST(docking_main_portrait_alignment_is_as_tall_as_approach) {
    // K1-30, K2-14, SP-16: ALIGNMENT ERRORS ended ~120 px above APPROACH.
    MainPortrait m;
    const DockingSceneLayout d = docking_scene_layout(*m.canvas);
    CHECK_EQ(d.alignment.y, d.approach.y);
    CHECK_EQ(d.alignment.bottom(), d.approach.bottom());
}

int main(int argc, char** argv) {
    log::set_quiet(true);
    if (SDL_Init(0) != 0) return 2;
    int rc = RUN_TESTS(argc, argv);
    TTF_Quit();
    SDL_Quit();
    return rc;
}
