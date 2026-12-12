// ksptui layout, themes and scenes (docs/tui.rst "Scenes"): the status bar, the F-key bar, the 80x24 compact and
// 120x40 standard layouts, every flight scene, the facility screens (VAB / SPH report, Tracking Station), the waiting
// screens (LINK SEARCH / LINK LOST / NOT IN FLIGHT), the command line and the "terminal too small" screen.
//
// render() is pure: a Snapshot, a View and the interactive state (Ui, tui_control.hpp) in, a finished Buffer out
// (drawn, tinted for the mono themes, converted to the tier) plus the clickable regions, so tests compare scenes
// without a terminal. Scenes never send anything: a click runs the region's command line through the Controller.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "model.hpp"
#include "tui_cells.hpp"
#include "tui_pixels.hpp"

namespace ksphmi {
struct CameraFrame;  // camerafeed.hpp
}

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

/// Scenes on F1..F9 and F11 (F10 quits): the scene number is its F-key.
enum Scene { GLANCE = 1, INSTRUMENTS, ORBIT, MAP, COCKPIT, MECHJEB, DOCKING, CONTRACTS, CAMERAS, VESSEL = 11 };
constexpr int SCENE_COUNT = 9;  ///< F1..F9; VESSEL is F11
/// True for a scene number (1-9, 11).
inline bool valid_scene(int scene) { return (scene >= 1 && scene <= SCENE_COUNT) || scene == VESSEL; }
/// "GLANCE", "INSTRUMENTS", ...
const char* scene_name(int scene);
/// A scene by number (1-9, 11) or name (any case, "instr" / "instruments"); nullopt otherwise.
std::optional<int> parse_scene(const std::string& text);

/// Minimum size every scene fits, and the size of the standard layout.
constexpr int MIN_W = 80, MIN_H = 24, STD_W = 120, STD_H = 40;

struct Ui;  // tui_control.hpp

/// A clickable region of the last frame: a click runs `action` (a command line) through the Controller. `drag`:
/// the throttle bar, whose action gets the percent of the click's column between x and x + w - 1 appended.
struct Hit {
    int x = 0, y = 0, w = 0;
    std::string action;
    bool drag = false;
};

/// Where the CAMERAS scene wants a pixel picture (kitty / sixel): the program sends it after the frame's cells, which
/// are blank there. Absolute cells.
struct PicturePlace {
    int x = 0, y = 0, cols = 0, rows = 0;
    std::shared_ptr<const CameraFrame> frame;
};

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
    double atmosphere_dv = 1200;      ///< [vab] atmosphere_dv: the change readout's mission delta-v
    TwrLimits twr;                    ///< [vab] TWR thresholds: the change readout's launch TWR tone
    const Ui* ui = nullptr;           ///< the interactive state (null: commands off, nothing open)
    std::vector<Hit>* hits = nullptr; ///< filled with the frame's clickable regions when set
    Pictures pictures = Pictures::Half;  ///< how CAMERAS draws frames (resolved: never Auto)
    std::optional<PicturePlace>* picture = nullptr;  ///< set by CAMERAS when a pixel protocol should draw a frame
};

/// The whole screen for `s` (nullptr = no sample yet) at w x h.
Buffer render(const Snapshot* s, int w, int h, const View& v);

/// The F-key bar's segments at width w: {first column, column after} for F1..F10, and F11 (VESSEL) when the
/// standard bar has room.
std::vector<std::pair<int, int>> fkey_spans(int w);
/// The key 1..11 whose segment holds column x, 0 for none.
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
