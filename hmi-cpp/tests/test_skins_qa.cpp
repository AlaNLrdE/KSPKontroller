// Regression tests for the Apollo and Steampunk fixes of the dual-screen visual QA (docs/design-reviews/
// visual-qa-dual-20261206.md: SP-01, SP-02, SP-03, SP-06, SP-08, T-01, T-02, W-01, W-02, W-05).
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
#include "telemetry.hpp"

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
