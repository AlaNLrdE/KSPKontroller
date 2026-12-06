// ksptui layout, themes and scenes (docs/tui.rst "Scenes"): the status bar, the F-key bar, the 80x24 compact and
// 120x40 standard layouts, GLANCE, INSTRUMENTS, the waiting screens (LINK SEARCH / LINK LOST / NOT IN FLIGHT), the
// phase 2 placeholders and the "terminal too small" screen. Phase 1 is read-only: nothing here sends a command.
//
// render() is pure: a Snapshot and a View in, a finished Buffer out (drawn, tinted for the mono themes, converted to
// the tier), so tests compare scenes without a terminal.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "model.hpp"
#include "tui_cells.hpp"

namespace ksphmi::tui {

struct Theme {
    const char* name;
    Rgb bg, fg, dim, frame, title, acc, good, warn, bad, hero, bar, sel;
    bool mono;  ///< one hue: the finished frame is tinted, pictures included
};

/// stock (blue-grey), phosphor (green), amber; Ctrl+T cycles in this order.
const std::vector<Theme>& themes();
/// The theme of that name, or nullptr.
const Theme* find_theme(const std::string& name);

/// Scenes on F1..F9 (F10 quits). Phase 1 draws GLANCE and INSTRUMENTS; the rest show a placeholder.
enum Scene { GLANCE = 1, INSTRUMENTS, ORBIT, MAP, COCKPIT, MECHJEB, DOCKING, CONTRACTS, CAMERAS };
constexpr int SCENE_COUNT = 9;
/// "GLANCE", "INSTRUMENTS", ...
const char* scene_name(int scene);
/// A scene by number (1-9) or name (any case, "instr" / "instruments"); nullopt otherwise.
std::optional<int> parse_scene(const std::string& text);

/// Minimum size every scene fits, and the size of the standard layout.
constexpr int MIN_W = 80, MIN_H = 24, STD_W = 120, STD_H = 40;

struct View {
    int scene = INSTRUMENTS;
    const Theme* theme = nullptr;  ///< nullptr: stock
    Tier tier = Tier::T3;
    double now = 0;           ///< monotonic seconds, for stale data and the link status
    bool caution_on = true;   ///< the master caution's reverse-video phase (1 Hz; always true with --no-motion)
    int spinner = 0;          ///< the waiting screens' spinner frame
    bool hide_addresses = false;          ///< no IP address or host name on screen (or KSPHMI_HIDE_ADDRESSES)
    std::vector<std::string> hidden;      ///< host names hidden besides dotted addresses (the configured kRPC host)
    std::string display_line;             ///< NetInfo's "This display: ..." line ("" = not shown)
    std::vector<double> ec_history;       ///< ElectricCharge amount, one sample a second, oldest first
    int day_hours = 6;
};

/// The whole screen for `s` (nullptr = no sample yet) at w x h.
Buffer render(const Snapshot* s, int w, int h, const View& v);

/// The F-key bar's segments at width w: {first column, column after} for F1..F10.
std::vector<std::pair<int, int>> fkey_spans(int w);
/// The key 1..10 whose segment holds column x, 0 for none.
int fkey_at(int w, int x);

/// The active master caution: empty legend when none.
struct CautionLine {
    std::string legend;  ///< "LOW PWR +1"
    std::string hint;    ///< what it means
    bool red = false;
};
CautionLine master_caution(const Snapshot& s, double now);

/// The window title (OSC 0): "ksptui - INSTRUMENTS - Demo Orbiter - ALT 82.4 km".
std::string window_title(const Snapshot* s, const View& v);

/// 1234567.8 -> "1,234,568" (decimals 0) or "1,234,567.8" (decimals 1).
std::string grouped(double v, int decimals);

}  // namespace ksphmi::tui
