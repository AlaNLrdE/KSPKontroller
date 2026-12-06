// Regressions of the dual-screen visual QA of 2026-12-06 (docs/design-reviews/visual-qa-dual-20261206.md) whose
// drawing code is in the shared files: display.cpp (Classic, waiting screens), facilitytouch.cpp, netinfo.cpp,
// canvas.cpp. Drawn off-screen with SDL's software renderer, like test_render.cpp.
#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "canvas.hpp"
#include "check.hpp"
#include "config.hpp"
#include "display.hpp"
#include "facilitytouch.hpp"
#include "log.hpp"
#include "netinfo.hpp"

using namespace ksphmi;

namespace {

struct Surface {
    Surface(int w, int h, bool antialias = false) {
        surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
        renderer = SDL_CreateSoftwareRenderer(surface);
        canvas = std::make_unique<Canvas>(renderer, w, h, antialias);
    }
    ~Surface() {
        canvas.reset();
        SDL_DestroyRenderer(renderer);
        SDL_FreeSurface(surface);
    }
    uint32_t pixel(int x, int y) const {
        return static_cast<const uint32_t*>(surface->pixels)[y * (surface->pitch / 4) + x] & 0xFFFFFF;
    }
    SDL_Surface* surface;
    SDL_Renderer* renderer;
    std::unique_ptr<Canvas> canvas;
};

}  // namespace

TEST(address_hidden_build_hides_the_link_details_on_the_touch_status_panel) {
    // CL-13, K1-05, K2-43, SP-27, AP-15, SIM-05: the main screen hid the address, the touch panel printed it.
    add_hidden_name("gamepc.lan");
    Snapshot s;
    s.state = State::Connecting;
    s.server = "kRPC gamepc.lan:50000";
    s.detail = "kRPC at 192.168.1.20:50000: connection refused";
    const auto hidden = touch_status_lines(s, true);
    for (const auto& line : hidden) {
        CHECK(line.find("192.168.1.20") == std::string::npos);
        CHECK(line.find("gamepc.lan") == std::string::npos);
    }
    CHECK_EQ(hidden[0], std::string("kRPC (address hidden):50000"));
    CHECK_EQ(hidden[1], std::string("kRPC at (address hidden):50000: connection refused"));
    const auto shown = touch_status_lines(s, false);
    CHECK_EQ(shown[0], s.server);
    CHECK_EQ(shown[1], s.detail);
    // The build's own setting decides by default.
    CHECK_EQ(touch_status_lines(s)[1] == s.detail, !addresses_hidden());
}

TEST(touch_status_panel_names_the_simulator_when_it_is_the_source) {
    // CL-21: the main screen said it follows kspsim, the touch screen "WAITING FOR KSP ON THE GAME PC".
    Snapshot s;
    s.state = State::Connecting;
    const auto game = touch_status_lines(s, false);
    CHECK(std::find(game.begin(), game.end(), std::string("WAITING FOR KSP ON THE GAME PC")) != game.end());
    s.source_label = "SIMULATOR";
    for (const auto& line : touch_status_lines(s, false)) CHECK(line.find("GAME PC") == std::string::npos);
}

TEST(rounded_rect_rounds_all_four_corners) {
    // CL-20: the SIMULATOR badge's top-left corner came out square with a stray tick.
    for (bool aa : {false, true}) {
        Surface s(200, 120, aa);
        s.canvas->clear(Color{0, 0, 0});
        const Rect r = Rect::f(40, 30, 120, 50);
        s.canvas->rounded_rect(r, 12, Color{255, 176, 40});
        s.canvas->flush();
        const uint32_t amber = 0xFFB028;
        // Each corner pixel is background, the centre and each edge's middle are filled.
        CHECK(s.pixel(40, 30) != amber);
        CHECK(s.pixel(159, 30) != amber);
        CHECK(s.pixel(40, 79) != amber);
        CHECK(s.pixel(159, 79) != amber);
        CHECK_EQ(s.pixel(100, 55), amber);
        CHECK_EQ(s.pixel(41, 55), amber);
        CHECK_EQ(s.pixel(158, 55), amber);
        CHECK_EQ(s.pixel(100, 31), amber);
        // Nothing outside the box.
        CHECK_EQ(s.pixel(38, 55), 0u);
        CHECK_EQ(s.pixel(100, 28), 0u);
    }
}

TEST(rounded_rect_side_edges_have_no_gap_next_to_the_corners) {
    // CL-20: the SIMULATOR badge (a dark rounded backing, then the amber rounded box) showed a square top-left
    // corner with a dark tick: the software rasteriser left the row above the corner fan's centre open.
    Surface s(400, 120, false);
    const Color bg{10, 12, 18};
    s.canvas->clear(bg);
    const double u = 15.700935;  // the main portrait canvas
    const Rect box = Rect::f(100.3, 15.7, 210.6, 40.2), back = box.inflate(0.5 * u, 0.5 * u);
    s.canvas->rounded_rect(back, static_cast<float>(0.9 * u), Color{30, 18, 0, 255});
    s.canvas->rounded_rect(box, static_cast<float>(0.8 * u), Color{255, 176, 40, 255});
    s.canvas->flush();
    const int rb = int(std::floor(0.9 * u)), ra = int(std::floor(0.8 * u));
    // From the row above each corner fan's centre (an arc there is less than a pixel from the edge).
    for (int y = back.y + rb - 1; y < back.bottom() - rb; ++y)
        for (int x = back.x + 1; x < box.x; ++x) CHECK_EQ(s.pixel(x, y), 0x1E1200u);  // the backing's left edge
    for (int y = box.y + ra - 1; y < box.bottom() - ra; ++y)
        for (int x = box.x + 1; x < box.x + ra; ++x) CHECK_EQ(s.pixel(x, y), 0xFFB028u);  // the box's left edge
    for (int y = box.y + ra - 1; y < box.bottom() - ra; ++y)
        for (int x = box.right() - ra; x < box.right() - 1; ++x) CHECK_EQ(s.pixel(x, y), 0xFFB028u);
}

TEST(classic_waiting_screens_carry_the_title_and_their_state) {
    // CL-20: the waiting screens' header was empty (facility screens say KSP KONTROLLER).
    Surface s(1920, 1080);
    Config cfg;
    cfg.display.skin = "classic";
    Display d(cfg, *s.canvas);
    std::vector<std::string> texts;
    s.canvas->on_text = [&](const std::string& t, const Rect&) { texts.push_back(t); };
    auto shows = [&](const std::string& t) { return std::find(texts.begin(), texts.end(), t) != texts.end(); };
    Snapshot snap;
    snap.state = State::Connecting;
    d.draw(snap, 1);
    CHECK(shows("KSP KONTROLLER"));
    CHECK(shows("LINK SEARCH"));
    texts.clear();
    snap.link_lost = true;
    d.draw(snap, 2);
    CHECK(shows("LINK LOST"));
    texts.clear();
    snap.state = State::NoVessel, snap.link_lost = false;
    d.draw(snap, 3);
    CHECK(shows("KSP KONTROLLER"));
    CHECK(shows("NOT IN FLIGHT"));
    s.canvas->on_text = nullptr;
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
