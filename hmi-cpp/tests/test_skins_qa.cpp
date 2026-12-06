// Regression tests for the Apollo and Steampunk fixes of the dual-screen visual QA (docs/design-reviews/
// visual-qa-dual-20261206.md: SP-01, SP-02, SP-03, SP-06, SP-08, T-01, T-02, W-01, W-02, W-05; then the rows left
// for the shared files: AP-01, AP-03, AP-16, AP-17, SP-19, SP-26, K1-04, K1-06, K1-13, K1-15, CL-16, SIM-01, CL-03).
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "check.hpp"
#include "cockpit.hpp"
#include "cockpitinput.hpp"
#include "config.hpp"
#include "display.hpp"
#include "dualscreen.hpp"
#include "log.hpp"
#include "facilitytouch.hpp"
#include "fmt.hpp"
#include "controlstrip.hpp"
#include "shipreport.hpp"
#include "telemetry.hpp"
#include "touchstatus.hpp"

using namespace ksphmi;

namespace {

struct Screen {
    SDL_Surface* surface = nullptr;
    SDL_Renderer* renderer = nullptr;
    std::unique_ptr<Canvas> canvas;
    std::unique_ptr<Display> display;
    Screen(int w, int h, const std::string& skin) {
        surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        renderer = SDL_CreateSoftwareRenderer(surface);
        canvas = std::make_unique<Canvas>(renderer, w, h, false);
        Config cfg;
        cfg.display.skin = skin;
        display = std::make_unique<Display>(cfg, *canvas);
        display->hold_vessel_spin(30);
        display->set_vessel_render_thread(false);
    }
    ~Screen() {
        display.reset();
        canvas.reset();
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
    }
    uint32_t pixel(int x, int y) const {
        return static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x] & 0xFFFFFF;
    }
};

/// The touch screen's portrait scene canvas (1920x1080 panel turned 90 degrees, strip below), as main.cpp builds it.
struct PortraitTouch {
    ScreenLayout layout;
    Screen screen;
    explicit PortraitTouch(const std::string& skin)
        : layout(screen_layout(1920, 1080, 90, 1.0, true, true)), screen(layout.scene_px_w, layout.scene_px_h, skin) {
        set_touch_portrait(*screen.canvas);
        screen.canvas->scene_mask = (1u << int(FlightScene::Cockpit)) | (1u << int(FlightScene::MechJeb));
    }
};

Snapshot demo(double ut = 0) { return DemoSource().sample(ut); }

/// The text boxes on_text reported inside `area` (Steampunk letters each glyph as its own text).
std::vector<Rect> boxes_in(const std::vector<std::pair<std::string, Rect>>& placed, const Rect& area) {
    std::vector<Rect> out;
    for (const auto& [t, r] : placed)
        if (t != " " && area.contains(r)) out.push_back(r);
    return out;
}

}  // namespace

TEST(steampunk_touch_cockpit_legends_are_readable_and_one_size_per_group) {
    // SP-01 / SP-02 / T-01: STOWED, ARMED, RADIATOR, CARGO BAY were lettered at 7 px beside full-size bulbs in the
    // touch panel's narrow cells (below the census floor with the Mac's glyph widths), each at its own size.
    PortraitTouch t("steampunk");
    Screen& s = t.screen;
    CockpitInput input;
    s.display->set_flight_scene(FlightScene::Cockpit);
    s.display->set_cockpit_input(&input);
    std::vector<std::pair<std::string, Rect>> placed;
    s.canvas->on_text = [&](const std::string& text, const Rect& r) { placed.push_back({text, r}); };
    s.display->draw(demo(30), 1.0);
    s.canvas->on_text = nullptr;
    const CockpitLayout l = cockpit_layout(*s.canvas);
    const double u = s.canvas->u;
    auto check_group = [&](const std::string& name, const Rect& area, double floor_u) {
        const std::vector<Rect> boxes = boxes_in(placed, area);
        if (boxes.size() < 4) {
            check::fail(__FILE__, __LINE__, name + ": legends missing");
            return;
        }
        int least = 1 << 20, most = 0;
        for (const Rect& r : boxes) least = std::min(least, r.h), most = std::max(most, r.h);
        if (least < floor_u * u)
            check::fail(__FILE__, __LINE__, name + ": legend " + std::to_string(least) + " px below " +
                                                std::to_string(floor_u) + "u");
        if (most - least > 1) check::fail(__FILE__, __LINE__, name + ": legends of different sizes");
    };
    int x0 = l.chute_lamps[0].x, y0 = l.chute_lamps[0].y, x1 = l.chute_lamps[0].right(), y1 = l.chute_lamps[0].bottom();
    for (const Rect& r : l.chute_lamps)
        x0 = std::min(x0, r.x), y0 = std::min(y0, r.y), x1 = std::max(x1, r.right()), y1 = std::max(y1, r.bottom());
    check_group("chute states", Rect(x0, y0 - 1, x1 - x0, y1 - y0 + 2), 1.35);
    // the SYSTEMS name lamps: their row across the cells (the legends take the cell's width)
    for (int row = 0; row < 2; ++row) {
        const Ctl first = row ? Ctl::Antennas : Ctl::Gear;
        const Rect& lamp = l.lamp[size_t(first)];
        check_group("systems row " + std::to_string(row + 1),
                    Rect(l.systems.x, lamp.y - 1, l.systems.w, lamp.h + 2), 1.35);
    }
}

TEST(steampunk_descent_countdowns_sit_inside_the_orbit_well_at_every_size) {
    // T-02 / SP-08: on the rail the BURN chip straddled the pipe and at 1260x840 the IMPACT countdown found no room
    // right of the ORBIT plate; now both sit in the well's top band, below the plate, clear of every text.
    for (const auto& size : {std::pair<int, int>{2520, 1680}, {1260, 840}, {1024, 768}}) {
        Screen s(size.first, size.second, "steampunk");
        std::vector<std::pair<std::string, Rect>> placed;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
        s.display->draw(demo_descent(3), monotonic());
        const std::string where = std::to_string(size.first) + "x" + std::to_string(size.second);
        const Rect chip = s.display->descent_chip();
        CHECK(chip.w > 0);
        if (!s.display->last_orbit_rect.contains(chip)) check::fail(__FILE__, __LINE__, where + ": chip off the well");
        bool impact = false, burn = false;
        for (const auto& [t, r] : placed) {
            impact = impact || (t.rfind("IMPACT ", 0) == 0 && t.find(':') != std::string::npos);
            burn = burn || (t.rfind("BURN ", 0) == 0 && t.find(':') != std::string::npos);
            if (!chip.contains(r) && r.collides(chip)) check::fail(__FILE__, __LINE__, where + ": chip covers " + t);
        }
        if (!impact || !burn) check::fail(__FILE__, __LINE__, where + ": a countdown is missing");
    }
}

TEST(steampunk_waiting_lamp_group_is_centred_and_clear_of_its_legend) {
    // W-05 / SP-25: the lamp + WAITING FOR KSP group sat 260 px left of the centre, the bulb's rim on the title.
    for (const auto& size : {std::pair<int, int>{1680, 2520}, {1260, 840}}) {
        Screen s(size.first, size.second, "steampunk");
        if (size.second > size.first) set_main_portrait(*s.canvas), s.canvas->main_of_two = true;
        std::vector<Canvas::LayoutBox> keys;
        std::vector<std::pair<std::string, Rect>> placed;
        s.canvas->on_box = [&](const Canvas::LayoutBox& b) {
            if (b.kind == Canvas::LayoutBox::Key && b.title == "WAITING FOR KSP") keys.push_back(b);
        };
        s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
        s.display->draw(demo_waiting("search"), 100.0);
        if (keys.empty()) {
            check::fail(__FILE__, __LINE__, "no WAITING FOR KSP lamp");
            continue;
        }
        const Rect lamp = keys.back().r;
        CHECK(std::abs(lamp.centerx() - size.first / 2) <= 2);
        // the legend's first glyph starts at least 0.3u right of the bulb's rim (radius 1.18 of the bulb's)
        int first = 1 << 20;
        for (const auto& [t, r] : placed)
            if (lamp.contains(r) && t == "W") first = std::min(first, r.x);
        const double u = s.canvas->u, radius = std::min({lamp.h * .34, lamp.w * .16, 3.2 * u});
        const double rim = lamp.x + .3 * u + 2.36 * radius;
        CHECK(first < (1 << 20));
        CHECK(first >= rim + .3 * u);
    }
}

TEST(steampunk_header_draws_no_aluminium_groove) {
    // SP-03: Apollo's groove (#424445 over #A8ABAB) crossed Steampunk's header as a grey rule, also in the margins.
    Screen s(1680, 2520, "steampunk");
    set_main_portrait(*s.canvas), s.canvas->main_of_two = true;
    s.display->draw(demo(30), 1.0);
    const double u = s.canvas->u;
    for (int y = int(11 * u); y < int(13.5 * u); ++y)
        for (int x : {4, 10, s.surface->w - 6}) {
            const uint32_t p = s.pixel(x, y);
            CHECK(p != 0x424445u && p != 0xA8ABABu);
        }
}

namespace {
double luminance(uint32_t p) {
    auto ch = [](double v) {
        v /= 255;
        return v <= .03928 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
    };
    return .2126 * ch((p >> 16) & 255) + .7152 * ch((p >> 8) & 255) + .0722 * ch(p & 255);
}
void main_screen(Screen& s) { set_main_portrait(*s.canvas), s.canvas->main_of_two = true; }
std::string joined(const std::vector<std::pair<std::string, Rect>>& placed) {
    std::string out;
    for (const auto& [t, r] : placed) out += t;
    return out;
}
}  // namespace

TEST(apollo_vessel_mini_panel_rows_stay_on_its_screen) {
    // AP-01 / AP-03: the MONOPROPELLANT bar ran over the bezel; the labels read about 10 px.
    Screen s(1680, 2520, "apollo");
    main_screen(s);
    std::vector<Rect> frames;
    std::vector<std::pair<std::string, Rect>> placed;
    s.canvas->on_box = [&](const Canvas::LayoutBox& b) {
        if (b.kind == Canvas::LayoutBox::Frame && b.title == "VESSEL") frames.push_back(b.r);
    };
    s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
    s.display->draw(demo(30), 1.0);
    if (frames.empty()) {
        check::fail(__FILE__, __LINE__, "no VESSEL frame");
        return;
    }
    const Rect v = frames.back();
    const double u = s.canvas->u;
    bool found = false;
    for (const auto& [t, r] : placed)
        if (t == "MONOPROPELLANT" && v.contains(r)) {
            found = true;
            // its bar (at least 1.2u) below the label, all above the screen's bottom edge (1.1u + 0.8u margin)
            CHECK(r.bottom() + 1.2 * u <= v.bottom() - 1.9 * u);
            if (r.h < 1.4 * u) check::fail(__FILE__, __LINE__, "label " + std::to_string(r.h / u) + "u");
        }
    CHECK(found);
}

TEST(simulator_badge_sits_in_the_skin_header_slot_in_its_face) {
    // AP-17 / SP-26 / W-03: the plain-sans badge sat across Steampunk's brass plates and above Apollo's lamp rows.
    for (const std::string skin : {"apollo", "steampunk"}) {
        Screen s(1680, 2520, skin);
        main_screen(s);
        std::vector<Rect> badge;
        std::vector<std::string> faces;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) {
            if (t == "SIMULATOR") badge.push_back(r), faces.push_back(s.canvas->font_path());
        };
        s.display->draw(demo_waiting("sim"), 100.0);
        if (badge.empty()) {
            check::fail(__FILE__, __LINE__, skin + ": no badge");
            continue;
        }
        const double u = s.canvas->u, cy = badge.back().centery();
        CHECK_EQ(faces.back(), skin_typeface(skin));
        if (skin == "steampunk") {
            CHECK(cy > 6.7 * u && cy < 11.7 * u);  // the lamp band, not the plates above it
        } else {
            CHECK(cy > 1.5 * u && cy < 5.1 * u);  // the first lamp row
            CHECK(badge.back().x > 32 * u);       // right of the name plate
        }
    }
}

TEST(touch_chrome_takes_the_skin_face_and_colours) {
    // K1-06 / K2-42 / AP-22 / SP-28: the status bar and the strip were Classic's navy in the plain sans everywhere.
    for (const std::string skin : {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal"}) {
        const ChromeStyle st = chrome_style(skin);
        CHECK_EQ(st.face, skin_typeface(skin));
        CHECK_EQ(st.face.empty(), skin == "classic");
        Screen s(1080, 1920, skin);
        const std::string before = s.canvas->font_path();
        std::vector<std::string> faces;
        s.canvas->on_text = [&](const std::string&, const Rect&) { faces.push_back(s.canvas->font_path()); };
        TouchStatus ts;
        ts.link = "LIVE";
        ts.vessel = "Kerbal X  \xC2\xB7  ORBITING";
        const Box bar{0, 0, 1080, 60};
        paint_touch_status(*s.canvas, bar, ts, st);
        s.canvas->flush();
        CHECK_EQ(s.pixel(1079, 30), (uint32_t(st.bg.r) << 16) | (uint32_t(st.bg.g) << 8) | st.bg.b);
        CHECK(!faces.empty());
        for (const auto& f : faces) CHECK_EQ(f, st.face.empty() ? before : st.face);
        CHECK_EQ(s.canvas->font_path(), before);  // the face is restored
    }
}

TEST(facility_keys_that_cannot_act_keep_readable_legends) {
    // CL-16 / AP-13 / K1-28 / K2-28 / SP-20: the veil left the legends at about 3:1.
    for (const std::string skin : {"classic", "ksp1", "ksp2"}) {
        PortraitTouch t(skin);
        Screen& s = t.screen;
        s.display->draw(demo_facility("tracking_station"), 1.0);
        const TouchPanelLayout l = touch_panel_layout(*s.canvas, TouchPanel::Ksc);
        for (const TouchButton& b : l.buttons) {
            if (b.key != TouchKey::Vab) continue;
            std::vector<double> lum;
            for (int y = b.r.y + b.r.h / 4; y < b.r.bottom() - b.r.h / 4; ++y)
                for (int x = b.r.x + b.r.w / 8; x < b.r.right() - b.r.w / 8; ++x) lum.push_back(luminance(s.pixel(x, y)));
            std::sort(lum.begin(), lum.end());
            const double face = lum[lum.size() / 2], ink = lum.back();
            const double ratio = (ink + .05) / (face + .05);
            if (ratio < 4.5) check::fail(__FILE__, __LINE__, skin + ": VAB legend at " + std::to_string(ratio) + ":1");
        }
    }
}

TEST(touch_status_panel_centres_its_block_and_names_the_reply) {
    // K1-04 / K2-45: the STATUS block sat in the panel's top half, GAME REPLY was an empty frame.
    PortraitTouch t("ksp1");
    const TouchPanelLayout l = touch_panel_layout(*t.screen.canvas, TouchPanel::Status);
    const double u = t.screen.canvas->u;
    const double above = l.state_lamp.y - l.info.y, below = l.info.bottom() - (l.state_lamp.y + 44.5 * u);
    CHECK(std::abs(above - below) <= 1.5 * u);
    std::vector<std::string> texts;
    t.screen.canvas->on_text = [&](const std::string& s, const Rect&) { texts.push_back(s); };
    t.screen.display->draw(demo_waiting("search"), 1.0);
    CHECK(std::find(texts.begin(), texts.end(), "NOTHING ASKED OF KSP YET") != texts.end());
}

TEST(kerbal_card_shows_a_face_behind_the_visor) {
    // K1-13 / K2-26 / SP-17: the portrait was an empty rounded rectangle in a circle.
    Screen s(1680, 2520, "ksp1");
    main_screen(s);
    s.display->draw(demo_eva(30), 1.0);
    int skin = 0;
    for (int y = 0; y < s.surface->h; y += 2)
        for (int x = 0; x < s.surface->w; x += 2) skin += s.pixel(x, y) == 0x76BA4Au;
    CHECK(skin > 50);
}

TEST(cockpit_readouts_without_a_value_read_dashes) {
    // K1-15 / SP-18: on EVA the TIME WARP and NEXT STAGE windows were empty boxes.
    PortraitTouch t("ksp1");
    Screen& s = t.screen;
    CockpitInput input;
    s.display->set_flight_scene(FlightScene::Cockpit);
    s.display->set_cockpit_input(&input);
    std::vector<std::pair<std::string, Rect>> placed;
    s.canvas->on_text = [&](const std::string& x, const Rect& r) { placed.push_back({x, r}); };
    s.canvas->on_segments = [&](const std::string& x, const Rect& r) { placed.push_back({x, r}); };
    Snapshot snap = demo_eva(30);
    if (snap.cockpit) snap.cockpit->warp_rate.reset();
    s.display->draw(snap, 1.0);
    const CockpitLayout l = cockpit_layout(*s.canvas);
    bool dashes = false;
    for (const auto& [x, r] : placed)
        if (r.collides(l.warp_readout) && x.find("--") != std::string::npos) dashes = true;
    CHECK(dashes);
}

TEST(apollo_waiting_screen_says_link_lost_in_red_and_the_real_port) {
    // AP-16: the banner read WAITING FOR KSP (amber) while the touch screen said LINK LOST. AP-18: PORT 50000 with
    // the simulator on 50010.
    Screen s(1680, 2520, "apollo");
    main_screen(s);
    std::vector<std::pair<std::string, Rect>> placed;
    s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
    // the lamp is engraved in the cached art: its canvas reports the key (on_box)
    std::vector<std::string> keys;
    s.canvas->on_box = [&](const Canvas::LayoutBox& b) {
        if (b.kind == Canvas::LayoutBox::Key) keys.push_back(b.title);
    };
    s.display->draw(demo_waiting("lost"), 100.0);
    CHECK(std::find(keys.begin(), keys.end(), "LINK LOST") != keys.end());
    CHECK(std::find(keys.begin(), keys.end(), "WAITING FOR KSP") == keys.end());
    placed.clear();
    s.display->draw(demo_waiting("sim"), 100.0);
    const std::string all = joined(placed);
    CHECK(all.find("50010") != std::string::npos);
    CHECK(all.find("PORT 50000") == std::string::npos);
}

TEST(steampunk_clock_plate_shows_the_game_date_outside_flight) {
    // SP-19 / SIM-07: UNIVERSAL TIME read "--" in every facility although the fleet report has the date.
    Screen s(1680, 2520, "steampunk");
    main_screen(s);
    const Snapshot snap = demo_tracking(30);
    if (!snap.fleet) {
        check::fail(__FILE__, __LINE__, "demo tracking without a fleet report");
        return;
    }
    std::vector<std::pair<std::string, Rect>> placed;
    s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
    s.display->draw(snap, 1.0);
    CHECK(joined(placed).find(fmt::clock(snap.fleet->ut)) != std::string::npos);
}

TEST(demo_vab_stages_say_what_they_fire) {
    // AP-14 / SP-21 / CL-18: the FIRES column had a header and no values.
    const Snapshot s = demo_facility("vab");
    if (!s.ship) {
        check::fail(__FILE__, __LINE__, "no ship");
        return;
    }
    for (const auto& st : s.ship->stages) CHECK(!events_text(st).empty());
}

TEST(orbit_pins_and_time_ticks_keep_clear_of_the_vessel_and_each_other) {
    // SIM-01 / CL-02 / K1-08 / K2-03: the vessel at periapsis covered the Pe pin. CL-03 / K1-07 / K2-12 / SP-10 /
    // AP-11: the time ticks' labels sat under the Ap pin and on the orbit line.
    for (bool side : {false, true}) {
        Screen s(1680, 2520, "classic");
        main_screen(s);
        s.display->set_flight_scene(FlightScene::Orbit);
        s.display->orbit_side = side;
        std::vector<std::pair<std::string, Rect>> placed;
        s.canvas->on_text = [&](const std::string& t, const Rect& r) { placed.push_back({t, r}); };
        s.display->draw(demo(30), 1.0);
        s.display->draw(demo(30), 1.5);
        const double u = s.canvas->u;
        std::vector<Rect> pins, ticks;
        for (const auto& [t, r] : placed) {
            if (t == "Ap" || t == "Pe") pins.push_back(r);
            if (t.size() > 1 && t[0] == '+' && t.back() == 'm') ticks.push_back(r);
        }
        CHECK(!pins.empty());
        for (const Rect& tk : ticks)
            for (const Rect& p : pins) CHECK(!tk.collides(p));
        if (!side && s.display->last_vessel_marker) {
            const Pt v = *s.display->last_vessel_marker;
            const double k = 1.25 * 1.55 * u;
            const Rect icon = Rect::f(v.x - k, v.y - k, 2 * k, 2 * k);
            for (const Rect& p : pins) CHECK(!p.collides(icon));
        }
    }
}

int main(int argc, char** argv) {
    log::set_quiet(true);
    if (SDL_Init(0) != 0) return 2;
    const std::string no_looks = check::make_temp_dir("ksphmi-no-looks");
    check::set_env("KSPHMI_LOOK_CACHE", no_looks);
    int rc = RUN_TESTS(argc, argv);
    check::remove_dir(no_looks);
    TTF_Quit();
    SDL_Quit();
    return rc;
}
