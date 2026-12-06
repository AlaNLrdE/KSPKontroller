// ksptui tests (docs/tui.rst): golden text + attribute frames of every phase 1 scene at each tier and both layout
// sizes from fixed demo snapshots, plus the engine pieces (encoder, input decoder, capability guess, gfx, tiers).
// No terminal is needed. KSPTUI_UPDATE_GOLDEN=1 rewrites tests/data/tui_*.txt after an intended change.
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "check.hpp"
#include "netinfo.hpp"
#include "telemetry.hpp"
#include "tui_cells.hpp"
#include "tui_gfx.hpp"
#include "tui_input.hpp"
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
    return s;
}

View view_for(Tier tier, int scene) {
    View v;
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
    out["placeholder-orbit"] = frame_text(render(&s, w, h, view_for(tier, ORBIT)));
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
            for (int scene = 1; scene <= SCENE_COUNT; ++scene) {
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
}

TEST(scene_names_and_titles) {
    CHECK_EQ(parse_scene("2").value_or(0), int(INSTRUMENTS));
    CHECK_EQ(parse_scene("glance").value_or(0), int(GLANCE));
    CHECK_EQ(parse_scene("instr").value_or(0), int(INSTRUMENTS));
    CHECK(!parse_scene("x"));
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

int main(int argc, char** argv) { return RUN_TESTS(argc, argv); }
