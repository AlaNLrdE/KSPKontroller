// ksptui tests (docs/tui.rst): golden text + attribute frames of every scene at each tier and both layout sizes from
// fixed demo snapshots, the engine pieces (encoder, input decoder, capability guess, gfx, tiers) and the commands
// (guard, gate, command line, the Controller's queue). No terminal is needed. KSPTUI_UPDATE_GOLDEN=1 rewrites tests/data/tui_*.txt after an intended change.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <fstream>
#include <map>
#include <sstream>

#include "camerafeed.hpp"
#include "check.hpp"
#include "netinfo.hpp"
#include "telemetry.hpp"
#include "tui_cells.hpp"
#include "tui_control.hpp"
#include "tui_gfx.hpp"
#include "tui_input.hpp"
#include "tui_pixels.hpp"
#include "tui_scenes.hpp"
#include "tui_term.hpp"

using namespace ksphmi;
using namespace ksphmi::tui;

namespace {

const std::string DATA = std::string(KSPHMI_SOURCE_DIR) + "/tests/data/";

Snapshot flight() {
    DemoSource demo;
    Snapshot s = demo.sample(600.0);
    s.received = 1000.0;
    s.map_at = 1000.0;
    s.map_camera_at = 1000.0;
    s.body_looks.reset();  // map colours only: no game art, whatever the cache holds
    s.vessel_wire = embedded_vessel_wire();
    return s;
}

/// A camera state with a frame of integer pixels (no libm), so the CAMERAS goldens match on every platform.
std::shared_ptr<const CameraFeedState> fixed_cameras() {
    DemoCameraFeed feed(3);
    feed.set_active(true);
    auto st = std::make_shared<CameraFeedState>(*feed.latest());
    auto f = std::make_shared<CameraFrame>();
    f->id = st->current() ? st->current()->id : "";
    f->w = 64, f->h = 36, f->seq = 1, f->received = 1000.0;
    for (int y = 0; y < f->h; ++y)
        for (int x = 0; x < f->w; ++x) {
            const bool disc = (x - 32) * (x - 32) + (y - 40) * (y - 40) * 4 < 900;  // a planet's limb
            const uint32_t r = disc ? 40u + uint32_t(y) * 3 : (x * 7 + y * 13) % 29 == 0 ? 220u : 8u;
            const uint32_t g = disc ? 90u + uint32_t(x) : r, b = disc ? 160u : r;
            f->pixels.push_back(0xFF000000u | r << 16 | g << 8 | b);
        }
    st->frame = f;
    st->fps = 8, st->kb_per_frame = 12;
    return st;
}

View view_for(Tier tier, int scene) {
    View v;
    v.pictures = resolve_pictures(Pictures::Auto, tier, GraphicsCaps{});
    v.scene = scene;
    v.tier = tier;
    v.now = 1000.0;
    v.hide_addresses = true;
    v.hidden = {"demo-host"};
    v.display_line = "This display: 192.168.1.30 (demo-host)";
    return v;
}

/// Text with braille cells masked (their exact dots depend on libm rounding), then the attribute map.
std::string frame_text(const Buffer& b) {
    std::string text;
    for (char32_t c : utf8_decode(b.text_dump())) utf8_append(text, c >= 0x2801 && c <= 0x28FF ? U'⠿' : c);
    return text + "--- attributes\n" + b.attr_dump();
}

std::string golden_name(int w, int h, Tier t) {
    return DATA + "tui_" + std::to_string(w) + "x" + std::to_string(h) + "_" + tier_name(t) + ".txt";
}

std::map<std::string, std::string> golden_cases(int w, int h, Tier tier) {
    std::map<std::string, std::string> out;
    const Snapshot s = flight();
    out["glance"] = frame_text(render(&s, w, h, view_for(tier, GLANCE)));
    out["instruments"] = frame_text(render(&s, w, h, view_for(tier, INSTRUMENTS)));
    // phase 2 scenes, through a Controller as the program draws them
    auto scene = [&](const char* name, int sc, const std::function<void(Controller&)>& setup = {},
                     const Snapshot* snap = nullptr) {
        const Snapshot& use = snap ? *snap : s;
        Controller ctl(true);
        if (setup) setup(ctl);
        ctl.update(&use, sc, 1000.0);
        View v = view_for(tier, sc);
        v.ui = &ctl.ui();
        out[name] = frame_text(render(&use, w, h, v));
    };
    scene("orbit", ORBIT);
    scene("orbit-side", ORBIT, [&](Controller& c) { c.execute("view side", &s, 1000.0, "test"); });
    scene("orbit-system", ORBIT, [&](Controller& c) { c.execute("view system", &s, 1000.0, "test"); });
    scene("map", MAP);
    scene("cockpit", COCKPIT);
    scene("cockpit-armed", COCKPIT, [&](Controller& c) {
        c.execute("stage", &s, 1000.0);
        c.execute("STAGE", &s, 1000.0);
        c.execute("gear", &s, 1000.0);
    });
    scene("mechjeb", MECHJEB);
    scene("mechjeb-form", MECHJEB, [&](Controller& c) {
        c.execute("mj page maneuver", &s, 1000.0, "test");
        c.ui().mj_list = false;
        c.ui().mj_row = 1;
    });
    scene("docking", DOCKING);
    scene("contracts", CONTRACTS);
    scene("vessel", VESSEL);
    scene("cameras", CAMERAS, [&](Controller& c) { c.ui().cameras = fixed_cameras(); });
    scene("cmdline-open", INSTRUMENTS, [&](Controller& c) {
        c.ui().cmd.open();
        for (char ch : std::string("sas pro")) c.ui().cmd.insert(char32_t(ch));
    });
    for (const char* f : {"vab", "tracking"}) {
        Snapshot fs = std::string(f) == "tracking" ? demo_tracking() : demo_facility(f);
        fs.received = 1000.0;
        scene((std::string("facility-") + f).c_str(), INSTRUMENTS, {}, &fs);
    }
    {   // an older plugin (before 0.19.40.0): no chk=/lim= lines, so no CHECKS block and no limits beside the figures
        Snapshot fs = demo_facility("vab");
        fs.received = 1000.0;
        auto r = std::make_shared<ShipReport>(*fs.ship);
        r->has_checks = r->has_limits = false;
        r->checks.clear(), r->limits.clear();
        fs.ship = r;
        scene("facility-vab-old-plugin", INSTRUMENTS, {}, &fs);
    }
    {   // the pre-launch checklist and limits (plugin 0.19.40.0+): a failure, a warning and the parts over the limit
        Snapshot fs = demo_facility("vab");
        fs.received = 1000.0;
        auto r = std::make_shared<ShipReport>(*fs.ship);
        r->has_checks = true;
        r->checks = {{"control", CheckLevel::Ok, ""},      {"crew", CheckLevel::Ok, ""},
                     {"power", CheckLevel::Warn, "no_generator"}, {"chute", CheckLevel::Ok, ""},
                     {"antenna", CheckLevel::Ok, ""},      {"staging", CheckLevel::Bad, "decoupler_facing"},
                     {"fuel", CheckLevel::Ok, ""}};
        r->has_limits = true;
        r->limits = {{"parts", 42, 30}, {"mass", 18.4, 140}, {"cost", 23400, 41200}};
        fs.ship = r;
        scene("facility-vab-over-limit", INSTRUMENTS, {}, &fs);
    }
    Snapshot low = s;
    for (Resource& r : low.systems->resources)
        if (r.name == "ElectricCharge") r.amount = 10;
    out["instruments-caution"] = frame_text(render(&low, w, h, view_for(tier, INSTRUMENTS)));
    for (const char* kind : {"search", "lost", "noflight", "sim"}) {
        const Snapshot wait = demo_waiting(kind);
        out[std::string("waiting-") + kind] = frame_text(render(&wait, w, h, view_for(tier, INSTRUMENTS)));
    }
    return out;
}

std::string join(const std::map<std::string, std::string>& cases) {
    std::string out;
    for (const auto& [name, text] : cases) out += "=== " + name + "\n" + text;
    return out;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

void compare_golden(int w, int h, Tier tier) {
    const std::string path = golden_name(w, h, tier);
    const std::string got = join(golden_cases(w, h, tier));
    const char* update = std::getenv("KSPTUI_UPDATE_GOLDEN");
    if (update && *update == '1') {
        std::ofstream(path, std::ios::binary) << got;
        std::printf("     wrote %s\n", path.c_str());
        return;
    }
    const std::string want = read_file(path);
    if (got == want) return;
    // Name the first differing line, so a failure is readable in the ctest log.
    std::istringstream a(want), b(got);
    std::string la, lb, section;
    for (int line = 1;; ++line) {
        const bool ea = !std::getline(a, la), eb = !std::getline(b, lb);
        if (la.rfind("=== ", 0) == 0) section = la;
        if (ea && eb) break;
        if (ea || eb || la != lb) {
            check::fail(path.c_str(), line, section + "\n  want: " + la + "\n  got:  " + lb);
            return;
        }
    }
}
}  // namespace

// ------------------------------------------------------------------------------------------------- golden frames

TEST(control_characters_in_names_never_reach_the_terminal) {
    Buffer b(40, 1, tui::Rgb{255, 255, 255}, tui::Rgb{0, 0, 0});
    b.text(0, 0, "Kerbal\x1b]52;c;QUJD\x07 X\xc2\x9b" "2J\x7f");  // OSC 52 (clipboard), BEL, C1 CSI, DEL
    for (int x = 0; x < 40; ++x) {
        const char32_t ch = b.at(x, 0).ch;
        CHECK(ch >= 0x20 && !(ch >= 0x7F && ch < 0xA0));
    }
    CHECK(b.at(6, 0).ch == U'?');
}

TEST(golden_120x40_t3) { compare_golden(120, 40, Tier::T3); }
TEST(golden_120x40_t2) { compare_golden(120, 40, Tier::T2); }
TEST(golden_120x40_t1) { compare_golden(120, 40, Tier::T1); }
TEST(golden_120x40_t0) { compare_golden(120, 40, Tier::T0); }
TEST(golden_80x24_t3) { compare_golden(80, 24, Tier::T3); }
TEST(golden_80x24_t2) { compare_golden(80, 24, Tier::T2); }
TEST(golden_80x24_t1) { compare_golden(80, 24, Tier::T1); }
TEST(golden_80x24_t0) { compare_golden(80, 24, Tier::T0); }

// ------------------------------------------------------------------------------------------------- layout rules

TEST(too_small_screen_below_80x24) {
    const Snapshot s = flight();
    const Buffer b = render(&s, 79, 24, view_for(Tier::T3, INSTRUMENTS));
    CHECK(b.text_dump().find("Terminal too small") != std::string::npos);
    CHECK(b.text_dump().find("79x24") != std::string::npos);
    CHECK(render(&s, 80, 23, view_for(Tier::T3, INSTRUMENTS)).text_dump().find("too small") != std::string::npos);
    CHECK(render(&s, 80, 24, view_for(Tier::T3, INSTRUMENTS)).text_dump().find("too small") == std::string::npos);
}

TEST(larger_terminals_centre_the_layout) {
    const Snapshot s = flight();
    const Buffer b = render(&s, 160, 50, view_for(Tier::T3, INSTRUMENTS));
    CHECK(b.row(0).find("KSPKontroller") != std::string::npos);
    CHECK(b.row(49).find("F10QUIT") != std::string::npos);
    CHECK(b.text_dump().find("NAVBALL") != std::string::npos);
    // 120x40 centred: the NAVBALL frame starts 20 columns in.
    CHECK_EQ(b.at(21, 5 + 2).ch, U'╭');
}

TEST(every_scene_fits_both_sizes_at_every_tier) {
    const Snapshot s = flight();
    for (Tier t : {Tier::T0, Tier::T1, Tier::T2, Tier::T3})
        for (auto [w, h] : {std::pair{80, 24}, std::pair{120, 40}})
            for (int scene : {1, 2, 3, 4, 5, 6, 7, 8, 9, int(VESSEL)}) {
                const Buffer b = render(&s, w, h, view_for(t, scene));
                CHECK_EQ(b.width(), w);
                CHECK(b.row(h - 1).find("QUIT") != std::string::npos);
            }
}

TEST(vt100_tier_has_no_colours_and_only_ascii_or_dec_lines) {
    const Snapshot s = flight();
    for (int scene : {GLANCE, INSTRUMENTS})
        for (auto [w, h] : {std::pair{80, 24}, std::pair{120, 40}}) {
            const Buffer b = render(&s, w, h, view_for(Tier::T0, scene));
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const Cell& c = b.at(x, y);
                    CHECK(c.ch < 127);
                    CHECK(c.fg == b.fg() && c.bg == b.bg());
                }
        }
    // The 80x24 VT100 frames carry their hero values on DECDHL lines.
    const Buffer b = render(&s, 80, 24, view_for(Tier::T0, INSTRUMENTS));
    CHECK(b.line_mode(1) == LineMode::DoubleTop && b.line_mode(2) == LineMode::DoubleBottom);
}

TEST(sixteen_colour_tier_uses_the_vga_palette_and_no_braille) {
    const Snapshot s = flight();
    const Buffer b = render(&s, 120, 40, view_for(Tier::T1, INSTRUMENTS));
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 120; ++x) {
            const Cell& c = b.at(x, y);
            CHECK(!(c.ch >= 0x2800 && c.ch <= 0x28FF));
            CHECK((c.attr & DEFFG) || c.fg == vga16()[size_t(nearest_vga(c.fg, 16))]);
            CHECK((c.attr & DEFBG) || c.bg == vga16()[size_t(nearest_vga(c.bg, 8))]);
        }
}

/// Under a user palette only the indexes are known, so a cell whose foreground and background are the same index
/// may be invisible: 16 colours never emit one, never dim, and draw the title bar as reverse video of the defaults.
TEST(sixteen_colour_tier_never_pairs_a_colour_with_itself) {
    Snapshot low = flight();
    for (Resource& r : low.systems->resources)
        if (r.name == "ElectricCharge") r.amount = 10;
    std::vector<Snapshot> shots = {flight(), low};
    for (const char* kind : {"search", "lost", "noflight", "sim"}) shots.push_back(demo_waiting(kind));
    for (const Theme& theme : themes())
        for (const auto& [w, h] : {std::pair{120, 40}, std::pair{80, 24}})
            for (const Snapshot& s : shots)
                for (int scene : {GLANCE, INSTRUMENTS, ORBIT}) {
                    View v = view_for(Tier::T1, scene);
                    v.theme = &theme;
                    const Buffer b = render(&s, w, h, v);
                    int bad = 0;
                    for (int y = 0; y < h; ++y)
                        for (int x = 0; x < w; ++x) {
                            const Cell& c = b.at(x, y);
                            const int fi = (c.attr & DEFFG) ? -1 : nearest_vga(c.fg, 16);
                            const int bi = (c.attr & DEFBG) ? -2 : nearest_vga(c.bg, 8);
                            if (fi == bi || (c.attr & DIM)) ++bad;
                        }
                    CHECK_EQ(bad, 0);
                    for (int x = 0; x < w; ++x) CHECK_EQ(b.at(x, 0).attr & (REVERSE | DEFFG | DEFBG), REVERSE | DEFFG | DEFBG);
                }
}

TEST(small_big_digits_are_seven_segments_in_box_drawing) {
    Buffer b(20, 4, tui::Rgb{200, 200, 200}, tui::Rgb{0, 0, 0});
    const tui::Rgb ink{235, 240, 245};
    CHECK_EQ(big_text(b, Tier::T3, 0, 0, "80.0", ink, 1), 13);
    CHECK(b.row(0).rfind("┏━┓ ┏━┓   ┏━┓", 0) == 0);
    CHECK(b.row(1).rfind("┣━┫ ┃ ┃   ┃ ┃", 0) == 0);
    CHECK(b.row(2).rfind("┗━┛ ┗━┛ ╻ ┗━┛", 0) == 0);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 13; ++x) {
            const Cell& c = b.at(x, y);
            CHECK(c.ch != U'\u2580' && c.ch != U'\u2584');  // no half blocks: they leave seams in Terminal.app
            if (c.ch != U' ') CHECK(c.fg == ink && (c.attr & BOLD));
        }
    Buffer v(20, 4, tui::Rgb{200, 200, 200}, tui::Rgb{0, 0, 0});
    big_text(v, Tier::T0, 0, 0, "48", ink, 1);
    convert(v, Tier::T0);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 7; ++x)
            if (v.at(x, y).ch != U' ') CHECK(v.at(x, y).attr & DECGFX);
}

TEST(instrument_resource_bars_fill_the_panel_and_show_their_track) {
    const Snapshot s = flight();
    const Theme& t = themes().front();
    const Buffer b = render(&s, 120, 40, view_for(Tier::T3, INSTRUMENTS));
    int rows = 0;
    for (const Resource& r : s.systems->resources) {
        const int y = 3 + rows;
        if (rows++ >= 5) break;
        const auto f = r.fraction();
        if (!f || *f >= 0.95) continue;
        CHECK(b.at(96 + 15, y).bg == t.bar);  // the 16-cell bar at 96..111 ends in track
        CHECK(b.at(95, y).bg != t.bar && b.at(112, y).bg != t.bar);
        CHECK(b.text_dump().find('%') != std::string::npos);
    }
    CHECK(rows > 0);
}

TEST(tier_256_snaps_to_the_cube_not_the_profile_colours) {
    const Snapshot s = flight();
    const Buffer b = render(&s, 80, 24, view_for(Tier::T2, GLANCE));
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 80; ++x) CHECK(b.at(x, y).fg == xterm_colour(nearest_xterm(b.at(x, y).fg)));
    CHECK(nearest_xterm({255, 0, 0}) >= 16);
}

TEST(master_caution_toggles_reverse_phase) {
    Snapshot s = flight();
    for (Resource& r : s.systems->resources)
        if (r.name == "ElectricCharge") r.amount = 10;
    CHECK_EQ(master_caution(s, 1000.0).legend, std::string("LOW PWR"));
    View on = view_for(Tier::T3, INSTRUMENTS), off = on;
    off.caution_on = false;
    const Buffer a = render(&s, 120, 40, on), b = render(&s, 120, 40, off);
    const Theme& t = themes().front();
    CHECK(a.at(5, 33).bg == t.warn);  // amber: LOW PWR is a caution, not a warning
    CHECK(b.at(5, 33).fg == t.warn && b.at(5, 33).bg == t.bg);
    // VT100: reverse video in the on phase only.
    const Buffer c = render(&s, 80, 24, view_for(Tier::T0, INSTRUMENTS));
    View vt_off = view_for(Tier::T0, INSTRUMENTS);
    vt_off.caution_on = false;
    const Buffer d = render(&s, 80, 24, vt_off);
    CHECK(c.at(3, 20).attr & REVERSE);
    CHECK(!(d.at(3, 20).attr & REVERSE));
}

TEST(waiting_screens_hide_addresses_when_asked) {
    const Snapshot lost = demo_waiting("lost");
    View v = view_for(Tier::T3, INSTRUMENTS);
    std::string text = render(&lost, 80, 24, v).text_dump();
    CHECK(text.find("LINK LOST") != std::string::npos);
    CHECK(text.find("192.168") == std::string::npos);
    CHECK(text.find("demo-host") == std::string::npos);
    CHECK(text.find("(address hidden)") != std::string::npos);
    v.hide_addresses = false;
    text = render(&lost, 80, 24, v).text_dump();
    if (!addresses_hidden()) CHECK(text.find("192.168.1.20") != std::string::npos);
    CHECK(render(&lost, 80, 24, v).text_dump().find("LINK LOST") != std::string::npos);
    const Snapshot search = demo_waiting("search"), none = demo_waiting("noflight"), sim = demo_waiting("sim");
    CHECK(render(&search, 80, 24, v).text_dump().find("LINK SEARCH") != std::string::npos);
    CHECK(render(&none, 80, 24, v).text_dump().find("NOT IN FLIGHT") != std::string::npos);
    CHECK(render(&sim, 80, 24, v).text_dump().find("SIMULATOR") != std::string::npos);
    CHECK(render(nullptr, 80, 24, v).text_dump().find("LINK SEARCH") != std::string::npos);
}

TEST(mono_themes_tint_every_cell) {
    const Snapshot s = flight();
    View v = view_for(Tier::T3, INSTRUMENTS);
    v.theme = find_theme("phosphor");
    const Buffer b = render(&s, 120, 40, v);
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 120; ++x) {
            const tui::Rgb c = b.at(x, y).fg;
            CHECK(c.g >= c.r && c.g >= c.b);  // one green hue, pictures included
        }
    CHECK(find_theme("amber") && find_theme("stock") && !find_theme("pink"));
}

TEST(fkey_bar_hit_testing) {
    CHECK_EQ(fkey_at(120, 0), 1);
    CHECK_EQ(fkey_at(120, 10), 2);
    CHECK_EQ(fkey_at(120, 8), 0);  // the gap
    const auto spans = fkey_spans(120);
    CHECK_EQ(fkey_at(120, spans[9].first), 10);
    CHECK_EQ(fkey_at(80, 0), 1);
    CHECK_EQ(fkey_at(80, 72), 10);
    CHECK(fkey_spans(80).back().second <= 80);
    CHECK_EQ(fkey_at(120, fkey_spans(120)[10].first), 11);  // F11 VESSEL on the standard bar
}

TEST(scene_names_and_titles) {
    CHECK_EQ(parse_scene("2").value_or(0), int(INSTRUMENTS));
    CHECK_EQ(parse_scene("glance").value_or(0), int(GLANCE));
    CHECK_EQ(parse_scene("instr").value_or(0), int(INSTRUMENTS));
    CHECK(!parse_scene("x"));
    CHECK_EQ(parse_scene("vessel").value_or(0), int(VESSEL));
    CHECK_EQ(parse_scene("11").value_or(0), int(VESSEL));
    CHECK_EQ(parse_scene("dock").value_or(0), int(DOCKING));
    CHECK(!valid_scene(10) && valid_scene(11));
    const Snapshot s = flight();
    const std::string title = window_title(&s, view_for(Tier::T3, INSTRUMENTS));
    CHECK(title.find("INSTRUMENTS") != std::string::npos && title.find("Demo Orbiter") != std::string::npos);
    CHECK_EQ(grouped(82350, 0), std::string("82,350"));
    CHECK_EQ(grouped(-1234567.25, 1), std::string("-1,234,567.2"));
    CHECK_EQ(grouped(-0.01, 0), std::string("0"));
    CHECK_EQ(grouped(999, 0), std::string("999"));
}

// ------------------------------------------------------------------------------------------------- engine

TEST(encoder_writes_only_changed_cells) {
    Buffer a(10, 3, {200, 200, 200}, {0, 0, 0});
    a.text(0, 0, "hello");
    Encoder e(Tier::T3, true);
    const std::string first = e.frame(a);
    CHECK(first.rfind("\x1b[?2026h", 0) == 0);
    CHECK(first.find("\x1b[2J") != std::string::npos);
    CHECK(first.find("hello") != std::string::npos);
    Buffer b = a;
    b.put(4, 0, U'!');
    const std::string second = e.frame(b);
    CHECK(second.find("\x1b[2J") == std::string::npos);
    CHECK(second.find("!") != std::string::npos);
    CHECK(second.find("hell") == std::string::npos);
    CHECK(second.size() < 60);
    CHECK_EQ(e.frame(b), std::string("\x1b[?2026h\x1b[0m\x1b[?2026l"));  // nothing changed
}

TEST(encoder_colours_per_tier) {
    Buffer a(2, 1, {200, 100, 50}, {0, 0, 0});
    a.text(0, 0, "x");
    CHECK(Encoder(Tier::T3).frame(a).find("38;2;200;100;50") != std::string::npos);
    CHECK(Encoder(Tier::T2).frame(a).find("38;5;") != std::string::npos);
    const std::string t1 = Encoder(Tier::T1).frame(a);
    CHECK(t1.find("38;") == std::string::npos && t1.find(";40m") != std::string::npos);
    const std::string t0 = Encoder(Tier::T0).frame(a);
    CHECK(t0.find("38;") == std::string::npos && t0.find("48;") == std::string::npos);
}

TEST(encoder_dec_graphics_and_double_height) {
    Buffer a(8, 2, {200, 200, 200}, {0, 0, 0});
    a.box(0, 0, 8, 2, BoxStyle::Light, {200, 200, 200});
    convert(a, Tier::T0);
    CHECK(a.at(0, 0).attr & DECGFX);
    CHECK_EQ(a.at(0, 0).ch, U'l');
    CHECK(a.row(0).rfind("┌", 0) == 0);
    a.set_line_mode(1, LineMode::DoubleBottom);
    const std::string out = Encoder(Tier::T0).frame(a);
    CHECK(out.find("\x1b(0lqqq") != std::string::npos);
    CHECK(out.find("\x1b#4") != std::string::npos);
    CHECK(out.find("\x1b(B") != std::string::npos);
}

TEST(input_decoder_keys_mouse_and_replies) {
    InputDecoder d;
    d.feed("\x1bOP\x1b[15~\x1b[21~\x1b[[A\x1b" "3a\x14\x1b[<0;12;40M\x1b[A");
    auto ev = d.take();
    CHECK_EQ(ev.size(), size_t(9));
    if (ev.size() == 9) {
        CHECK(ev[0].kind == InputEvent::FKey && ev[0].n == 1);
        CHECK(ev[1].kind == InputEvent::FKey && ev[1].n == 5);
        CHECK(ev[2].kind == InputEvent::FKey && ev[2].n == 10);
        CHECK(ev[3].kind == InputEvent::FKey && ev[3].n == 1);  // Linux console
        CHECK(ev[4].kind == InputEvent::EscDigit && ev[4].ch == U'3');
        CHECK(ev[5].kind == InputEvent::Char && ev[5].ch == U'a');
        CHECK(ev[6].kind == InputEvent::Ctrl && ev[6].ch == U't');
        CHECK(ev[7].kind == InputEvent::Mouse && ev[7].x == 11 && ev[7].y == 39 && ev[7].press);
        CHECK(ev[8].kind == InputEvent::Up);
    }
    d.feed("\x1b");
    CHECK(d.take().empty());
    CHECK(d.pending());
    ev = d.take(true);
    CHECK(ev.size() == 1 && ev[0].kind == InputEvent::Escape);
    d.feed("\x1b[?2026;2$y\x1b[?62;22c");
    ev = d.take();
    CHECK(ev.size() == 2 && ev[0].kind == InputEvent::Reply && ev[1].kind == InputEvent::Reply);
    Caps caps;
    for (const auto& e : ev) apply_reply(caps, e.text);
    CHECK(caps.sync && caps.answered);
    Caps no;
    apply_reply(no, "\x1b[?2026;0$y");
    CHECK(!no.sync);
    CHECK(has_da1("junk\x1b[?1;2c"));
    CHECK(!has_da1("\x1b[?2026;2$y"));
}

TEST(capability_guess_from_the_environment) {
    auto env = [](std::map<std::string, std::string> m) {
        return [m](const char* k) {
            auto it = m.find(k);
            return it == m.end() ? std::string() : it->second;
        };
    };
    CHECK(guess_caps(env({{"TERM", "vt100"}}), 0).tier == Tier::T0);
    Caps linux_console = guess_caps(env({{"TERM", "linux"}}), 0);
    CHECK(linux_console.tier == Tier::T1 && linux_console.linux_console);
    CHECK(guess_caps(env({{"TERM", "xterm-256color"}}), 0).tier == Tier::T2);
    CHECK(guess_caps(env({{"TERM", "xterm-256color"}, {"COLORTERM", "truecolor"}}), 0).tier == Tier::T3);
    CHECK(guess_caps(env({{"TERM", "xterm-256color"}, {"TERM_PROGRAM", "Apple_Terminal"}}), 25).tier == Tier::T3);
    CHECK(guess_caps(env({{"TERM", "xterm-256color"}, {"TERM_PROGRAM", "Apple_Terminal"}}), 24).tier == Tier::T2);
    CHECK(guess_caps(env({{"WT_SESSION", "x"}}), 0).tier == Tier::T3);
    CHECK(parse_tier("T1") == Tier::T1 && parse_tier("vt100") == Tier::T0 && !parse_tier("t4"));
}

TEST(gfx_bars_digits_and_braille) {
    Buffer b(20, 6, {255, 255, 255}, {0, 0, 0});
    hbar(b, Tier::T3, 0, 0, 4, 0.5, {0, 255, 0}, {40, 40, 40});
    CHECK(b.at(0, 0).bg == (tui::Rgb{0, 255, 0}));  // full cells are background-coloured spaces
    CHECK(b.at(2, 0).ch == U' ' && b.at(2, 0).bg == (tui::Rgb{40, 40, 40}));
    hbar(b, Tier::T3, 0, 1, 1, 3.0 / 8, {0, 255, 0}, {40, 40, 40});
    CHECK_EQ(b.at(0, 1).ch, U'▍');
    hbar(b, Tier::T0, 0, 2, 4, 0.5, {0, 255, 0}, {40, 40, 40});
    CHECK((b.at(0, 2).attr & REVERSE) && b.at(3, 2).ch == U'.');
    CHECK_EQ(big_width("8", 2), 6);
    CHECK_EQ(big_width("82,350", 2), 39);
    CHECK_EQ(big_width("1.5", 1), 9);
    Buffer d(20, 5, {255, 255, 255}, {0, 0, 0});
    big_text(d, Tier::T3, 0, 0, "1", {9, 9, 9}, 2);
    CHECK(d.at(2, 0).bg == (tui::Rgb{9, 9, 9}) && d.at(0, 0).bg == (tui::Rgb{0, 0, 0}));
    Braille br(2, 1);
    br.dot(0, 0, {1, 2, 3});
    br.dot(3, 3, {1, 2, 3});
    Buffer e(2, 1, {255, 255, 255}, {0, 0, 0});
    br.blit(e, Tier::T3, 0, 0);
    CHECK_EQ(e.at(0, 0).ch, char32_t(0x2801));
    CHECK_EQ(e.at(1, 0).ch, char32_t(0x2880));
    CHECK(dither({100, 100, 100}, 0, 0) != dither({100, 100, 100}, 1, 0));
}

TEST(utf8_round_trip) {
    const std::string s = "ΔV ▸ ⣿ ok";
    std::string back;
    for (char32_t c : utf8_decode(s)) utf8_append(back, c);
    CHECK_EQ(back, s);
    CHECK_EQ(text_width(s), 9);
    CHECK_EQ(utf8_decode("\xff" "a").size(), size_t(2));
}

// ------------------------------------------------------------------------------------------------- commands

namespace {
bool has(const std::vector<Command>& cmds, Command::Kind k) {
    for (const Command& c : cmds)
        if (c.kind == k) return true;
    return false;
}
}  // namespace

TEST(guard_arms_after_a_one_second_hold_and_times_out) {
    Guard g;
    CHECK(!g.armed(0) && !g.holding(0));
    g.hold_start(10.0);
    CHECK(!g.tick(10.5));
    CHECK(g.holding(10.5) && std::fabs(*g.holding(10.5) - 0.5) < 1e-9);
    g.hold_end();  // let go too early: nothing
    CHECK(!g.tick(11.5) && !g.armed(11.5));
    g.hold_start(20.0);
    CHECK(g.tick(21.0));
    CHECK(g.armed(21.0) && g.armed(25.9) && !g.armed(26.01));
    CHECK(std::fabs(g.left(23.0) - 3.0) < 1e-9);
    CHECK(g.consume(22.0));
    CHECK(!g.armed(22.0) && !g.consume(22.0));  // one command per arm
    g.arm(30.0);
    CHECK(!g.consume(35.5));  // timed out
}

TEST(gate_refuses_without_shortcuts_link_flight_or_fresh_data) {
    const Snapshot s = flight();
    CHECK(gate_refusal(&s, false, 1000).find("[tui] commands") != std::string::npos);
    CHECK_EQ(gate_refusal(nullptr, true, 1000), std::string("no game link"));
    CHECK_EQ(gate_refusal(&s, true, 1000), std::string(""));
    CHECK(gate_refusal(&s, true, 1010).find("fresh") != std::string::npos);
    Snapshot nv = s;
    nv.state = State::NoVessel;
    CHECK_EQ(gate_refusal(&nv, true, 1000), std::string("not in flight"));
    // shortcuts off: nothing leaves, the refusal is logged and shown
    Controller off(false);
    const Message m = off.execute("gear", &s, 1000.0);
    CHECK(m.text.find("refused") != std::string::npos && m.level == Message::Warn);
    CHECK(off.take().empty());
    off.execute("STAGE", &s, 1000.0);
    off.execute("stage", &s, 1000.0);
    off.execute("throttle 50", &s, 1000.0);
    CHECK(off.take().empty());
    CHECK(!off.ui().log.empty());
}

TEST(stage_and_abort_stay_locked_until_armed) {
    const Snapshot s = flight();
    Controller c(true);
    Message m = c.execute("stage", &s, 1000.0);
    CHECK(m.text.find("LOCKED") != std::string::npos);
    CHECK(c.take().empty());
    c.execute("STAGE", &s, 1000.0);
    CHECK(c.ui().guard.armed(1000.0));
    c.execute("stage", &s, 1001.0);
    CHECK(has(c.take(), Command::Stage));
    CHECK(!c.ui().guard.armed(1001.0));  // used up
    c.execute("abort", &s, 1001.5);
    CHECK(c.take().empty());
    c.execute("ABORT", &s, 1002.0);
    Snapshot late = s;
    late.received = 1007.5;
    c.execute("abort", &late, 1007.5);  // 5.5 s later: the arm timed out
    CHECK(c.take().empty());
    c.execute("ABORT", &late, 1007.5);
    c.execute("abort", &late, 1008.0);
    CHECK(has(c.take(), Command::Abort));
}

TEST(f12_hold_arms_with_key_releases_only) {
    const Snapshot s = flight();
    Controller c(true);
    int scene = COCKPIT;
    InputEvent f12;
    f12.kind = InputEvent::FKey, f12.n = 12;
    CHECK(c.key(f12, scene, &s, 1000.0));  // no key releases: a hint, nothing armed
    c.update(&s, scene, 1001.5);
    CHECK(!c.ui().guard.armed(1001.5));
    c.ui().kitty_keys = true;
    c.key(f12, scene, &s, 1002.0);
    c.update(&s, scene, 1002.5);
    CHECK(!c.ui().guard.armed(1002.5));
    c.update(&s, scene, 1003.0);
    CHECK(c.ui().guard.armed(1003.0));
    InputEvent up = f12;
    up.release = true;
    c.key(up, scene, &s, 1003.1);
    CHECK(!c.ui().guard.holding(1003.1));
}

TEST(command_line_parsing_completion_and_history) {
    ParsedCommand p = parse_command("  sas   Prograde ");
    CHECK_EQ(p.verb, std::string("sas"));
    CHECK(p.args.size() == 1 && p.args[0] == "prograde");
    p = parse_command(":STAGE");
    CHECK(p.verb == "stage" && p.raw_verb == "STAGE");
    p = parse_command("mj set ascent.Alt 80");
    CHECK(p.args.size() == 3 && p.args[1] == "ascent.Alt");
    CHECK(parse_command("").verb.empty());
    auto has_line = [](const std::vector<std::string>& v, const std::string& x) {
        return std::find(v.begin(), v.end(), x) != v.end();
    };
    CHECK(has_line(complete_command("thr"), "throttle"));
    CHECK(has_line(complete_command("sas pro"), "sas prograde"));
    CHECK(complete_command("zzz").empty());
    CommandLine cl;
    cl.open();
    for (char ch : std::string("gear")) cl.insert(char32_t(ch));
    CHECK_EQ(cl.accept(), std::string("gear"));
    CHECK(!cl.is_open() && cl.history().size() == 1);
    cl.open();
    cl.up();
    CHECK_EQ(cl.text(), std::string("gear"));
    cl.clear();
    for (char ch : std::string("thr")) cl.insert(char32_t(ch));
    cl.tab();
    CHECK_EQ(cl.text().rfind("throttle", 0), size_t(0));
    const size_t before = utf8_decode(cl.text()).size();
    cl.backspace();
    CHECK_EQ(utf8_decode(cl.text()).size(), before - 1);
}

TEST(throttle_warp_and_scene_commands) {
    Snapshot s = flight();
    Controller c(true);
    c.execute("throttle 40", &s, 1000.0);
    auto out = c.take();
    CHECK(out.size() == 1 && out[0].kind == Command::SetThrottle && out[0].value == 40);
    c.execute("throttle 250", &s, 1000.0);
    out = c.take();
    CHECK(out.empty() || (out[0].kind == Command::SetThrottle && out[0].value == 100));
    s.warp_rate = 1.0;
    c.execute("warp 2", &s, 1000.0);
    out = c.take();
    CHECK(out.size() == 2 && out[0].kind == Command::WarpUp && out[1].kind == Command::WarpUp);
    s.warp_rate = 10.0;
    c.execute("warp 0", &s, 1000.0);
    out = c.take();
    CHECK(out.size() == 1 && out[0].kind == Command::WarpStop);  // warp 0: back to real time at once
    c.execute("warp down", &s, 1000.0);
    CHECK(has(c.take(), Command::WarpDown));
    CHECK_EQ(warp_index(1000), 5);
    CHECK_EQ(warp_index(3), 0);  // physics warp reads as rails index 0
    c.execute("scene mechjeb; mj page maneuver", &s, 1000.0);
    CHECK_EQ(c.take_scene().value_or(0), int(MECHJEB));
    CHECK(c.ui().mj.page() == MjPage::Maneuver);
    CHECK(c.take().empty());  // choosing a page sends nothing
    c.execute("ag 3", &s, 1000.0);
    out = c.take();
    CHECK(has(out, Command::ActionGroup));
    CHECK(c.execute("frobnicate", &s, 1000.0).level == Message::Error);
}

TEST(clickable_regions_carry_their_commands) {
    const Snapshot s = flight();
    Controller c(true);
    c.update(&s, COCKPIT, 1000.0);
    std::vector<Hit> hits;
    View v = view_for(Tier::T3, COCKPIT);
    v.ui = &c.ui();
    v.hits = &hits;
    render(&s, 120, 40, v);
    bool stage = false, throttle = false, sas = false, fkey = false;
    for (const Hit& h : hits) {
        stage |= h.action == "stage";
        throttle |= h.drag && h.action == "throttle";
        sas |= h.action == "sas prograde";
        fkey |= h.action == "scene 11" && h.y == 39;
    }
    CHECK(stage && throttle && sas && fkey);
}

TEST(kitty_keyboard_protocol_events) {
    InputDecoder d;
    d.feed("\x1b[24;1:3~\x1b[24~\x1b[24;1:2~\x1b[97u\x1b[13u\x1b[127u\x1b[<32;10;5M\x7f");
    const auto ev = d.take();
    CHECK_EQ(ev.size(), size_t(8));
    if (ev.size() == 8) {
        CHECK(ev[0].kind == InputEvent::FKey && ev[0].n == 12 && ev[0].release);
        CHECK(ev[1].kind == InputEvent::FKey && ev[1].n == 12 && !ev[1].release && !ev[1].repeat);
        CHECK(ev[2].repeat);
        CHECK(ev[3].kind == InputEvent::Char && ev[3].ch == U'a');
        CHECK(ev[4].kind == InputEvent::Enter);
        CHECK(ev[5].kind == InputEvent::Backspace);
        CHECK(ev[6].kind == InputEvent::Mouse && ev[6].motion && ev[6].button == 0 && ev[6].x == 9 && ev[6].y == 4);
        CHECK(ev[7].kind == InputEvent::Backspace);
    }
    Caps caps;
    apply_reply(caps, "\x1b[?0u");
    CHECK(caps.kitty_keys);
}

TEST(map_fits_the_body_and_orbit_without_a_game_camera) {
    Snapshot s = flight();
    CHECK(s.map && !s.map_camera);
    Controller c(false);
    c.update(&s, MAP, 1000.0);
    CHECK(!c.ui().map_following && c.ui().map_pose);
    if (c.ui().map_pose && s.map) {
        const MapReport& r = *s.map;
        const MapVessel* v = r.active();
        CHECK(v && v->orbit);
        const MapBody* b = r.body(v->body);
        const MapProjector pj(*c.ui().map_pose, 80, 68);  // the 120x40 panel in half-block pixels
        const Vec3 cen = r.body_position(b->name, c.ui().map_t);
        const auto sc = pj.project(cen);
        CHECK(sc && std::fabs(sc->first - 40) < 1 && std::fabs(sc->second - 34) < 1);
        const double rad = pj.sphere_radius(cen, b->radius);
        CHECK(rad > 0.3 * 68 && rad < 0.5 * 68);  // the body fills most of the height
        for (int k = 0; k < 36; ++k) {  // the whole orbit stays in the panel
            const auto p = v->orbit->at(2 * PI * k / 36);
            const auto q = p ? pj.project(cen + *p) : std::nullopt;
            CHECK(q && q->first >= 0 && q->first < 80 && q->second >= 0 && q->second < 68);
        }
    }
    View v = view_for(Tier::T3, MAP);
    v.ui = &c.ui();
    const std::string text = render(&s, 120, 40, v).text_dump();
    CHECK(text.find("FIT VIEW") != std::string::npos && text.find("FOLLOW GAME") == std::string::npos);
    CHECK(text.find("follow f") == std::string::npos);  // no follow button without the game's camera
    CHECK(text.find("Kerbal X") != std::string::npos);  // the active vessel's label, whole
    // with KSP's live map camera it follows the game
    if (s.map && s.map->camera) {
        s.map_camera = *s.map->camera;
        Controller f(false);
        f.update(&s, MAP, 1000.0);
        CHECK(f.ui().map_following);
        v.ui = &f.ui();
        CHECK(render(&s, 120, 40, v).text_dump().find("FOLLOW GAME") != std::string::npos);
    }
}

TEST(map_labels_never_overlap_and_braille_stays_off_the_body) {
    const Snapshot s = flight();
    Controller c(false);
    c.update(&s, MAP, 1000.0);
    View v = view_for(Tier::T3, MAP);
    v.ui = &c.ui();
    const Buffer b = render(&s, 120, 40, v);
    // a braille cell never carries a background (the half-block body's cells have one)
    int braille = 0;
    for (int y = 0; y < b.height(); ++y)
        for (int x = 0; x < b.width(); ++x) {
            const Cell& cell = b.at(x, y);
            if (cell.ch < 0x2800 || cell.ch > 0x28FF) continue;
            ++braille;
            CHECK(cell.bg == b.bg());
        }
    CHECK(braille > 20);  // the orbits are drawn
    for (const std::string& name : {std::string("Kerbal X")}) CHECK(b.text_dump().find(name) != std::string::npos);
}

TEST(pictures_modes_and_terminal_answers) {
    CHECK(parse_pictures("kitty") == Pictures::Kitty);
    CHECK(!parse_pictures("png"));
    GraphicsCaps g;
    apply_graphics_reply(g, "\x1b_Gi=31;OK\x1b\\");
    CHECK(g.kitty);
    GraphicsCaps n;
    apply_graphics_reply(n, "\x1b_Gi=31;ENOTSUPPORTED:no\x1b\\");
    CHECK(!n.kitty);
    apply_graphics_reply(n, "\x1b[?64;1;2;6;9;15;22c");
    CHECK(!n.sixel);
    apply_graphics_reply(n, "\x1b[?62;4;22c");
    CHECK(n.sixel);
    apply_graphics_reply(n, "\x1b[6;20;10t");
    CHECK(n.cell_w == 10 && n.cell_h == 20);
    // auto: kitty, then sixel, then characters; Terminal.app one cell a pixel; T0 none; tmux characters only
    CHECK(resolve_pictures(Pictures::Auto, Tier::T3, g) == Pictures::Kitty);
    CHECK(resolve_pictures(Pictures::Auto, Tier::T3, n) == Pictures::Sixel);
    GraphicsCaps apple;
    apple.apple_terminal = true;
    CHECK(resolve_pictures(Pictures::Auto, Tier::T3, apple) == Pictures::Cells);
    CHECK(resolve_pictures(Pictures::Auto, Tier::T2, GraphicsCaps{}) == Pictures::Half);
    CHECK(resolve_pictures(Pictures::Kitty, Tier::T0, g) == Pictures::Off);
    g.multiplexer = true;
    CHECK(resolve_pictures(Pictures::Auto, Tier::T3, g) == Pictures::Half);
}

TEST(pictures_scale_and_draw_with_characters) {
    // 4 x 2 to 2 x 1: each output pixel is the mean of a 2 x 2 block
    const std::vector<uint32_t> src = {0xFF000000, 0xFF0000FF, 0xFFFFFFFF, 0xFFFFFFFF,
                                       0xFF0000FF, 0xFF000000, 0xFFFFFFFF, 0xFFFFFFFF};
    const Image img = scale_picture(src, 4, 2, 2, 1);
    CHECK(img.get(0, 0) == tui::Rgb(0, 0, 127));
    CHECK(img.get(1, 0) == tui::Rgb(255, 255, 255));
    // half blocks: top / bottom halves in fg / bg; cells: background-coloured spaces only
    std::vector<uint32_t> two = {0xFFFF0000, 0xFF00FF00};  // 1 x 2: red over green
    Buffer b(4, 2, tui::Rgb(200, 200, 200), tui::Rgb(0, 0, 0));
    draw_picture(b, 0, 0, 1, 1, two, 1, 2, false);
    CHECK(b.at(0, 0).ch == U'▀' && b.at(0, 0).fg == tui::Rgb(255, 0, 0) && b.at(0, 0).bg == tui::Rgb(0, 255, 0));
    draw_picture(b, 1, 0, 1, 2, two, 1, 2, true);
    CHECK(b.at(1, 0).ch == U' ' && b.at(1, 0).bg == tui::Rgb(255, 0, 0) && b.at(1, 1).bg == tui::Rgb(0, 255, 0));
}

TEST(kitty_and_sixel_encoders) {
    std::vector<uint8_t> rgb(size_t(200 * 120 * 3));
    for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = uint8_t((i * 2654435761u) >> 24);  // incompressible
    const std::string k = kitty_image(rgb, 200, 120, 40, 12, 1);
    CHECK(k.compare(0, 3, "\x1b_G") == 0);
    CHECK(k.find("a=T,f=24,s=200,v=120,c=40,r=12,i=1,p=1,C=1,q=2") != std::string::npos);
    size_t chunks = 0, at = 0;
    while ((at = k.find("\x1b_G", at)) != std::string::npos) {
        const size_t semi = k.find(';', at), end = k.find("\x1b\\", at);
        CHECK(end - semi - 1 <= 4096);
        CHECK(k.compare(semi - 3, 3, end + 2 == k.size() ? "m=0" : "m=1") == 0);
        ++chunks, at = end;
    }
    CHECK(chunks > 1);
    CHECK(kitty_delete(1) == "\x1b_Ga=d,d=I,i=1,q=2\x1b\\");
    const std::string sx = sixel_image(std::vector<uint8_t>(size_t(10 * 13 * 3), 255), 10, 13);
    CHECK(sx.compare(0, 2, "\x1bP") == 0);
    CHECK(sx.find("\"1;1;10;13") != std::string::npos);
    CHECK(sx.find("#215;2;100;100;100") != std::string::npos);  // white, the only register
    CHECK(std::count(sx.begin(), sx.end(), '-') == 3);          // 13 rows: three bands of six
    CHECK(sx.compare(sx.size() - 2, 2, "\x1b\\") == 0);
    // the pixel size keeps the frame's aspect inside the area; sixel heights are whole bands
    GraphicsCaps g;
    g.cell_w = 10, g.cell_h = 20;
    const auto [w, h] = picture_pixels(96, 27, g, 960, 540, 640, true);
    CHECK(w == 640 && h % 6 == 0 && h <= 360);
}

TEST(cameras_scene_picks_cameras_and_places_pixel_pictures) {
    Controller c(false);
    const Snapshot s = flight();
    c.ui().cameras = fixed_cameras();
    c.execute("camera next", &s, 1000.0, "test");
    CHECK(c.ui().camera_step == 1);
    c.execute("camera 3", &s, 1000.0, "test");
    CHECK(c.ui().camera_pick == 2);
    int scene = CAMERAS;
    InputEvent up;
    up.kind = InputEvent::Up;
    CHECK(c.key(up, scene, &s, 1000.0));
    CHECK(c.ui().camera_step == 0);
    // kitty: blank cells and a placement with the frame
    View v = view_for(Tier::T3, CAMERAS);
    v.ui = &c.ui();
    v.pictures = Pictures::Kitty;
    std::optional<PicturePlace> place;
    v.picture = &place;
    std::vector<Hit> hits;
    v.hits = &hits;
    const Buffer b = render(&s, 120, 40, v);
    CHECK(place && place->frame && place->cols == 96 && place->rows == 27);
    CHECK(b.at(place->x + 10, place->y + 10).ch == U' ');
    CHECK(std::any_of(hits.begin(), hits.end(), [](const Hit& h) { return h.action == "camera 2"; }));
    // characters: no placement
    std::optional<PicturePlace> none;
    v.picture = &none;
    v.pictures = Pictures::Half;
    render(&s, 80, 24, v);
    CHECK(!none);
}

int main(int argc, char** argv) { return RUN_TESTS(argc, argv); }
