// Two displays from one ksphmi process (docs/hmi.rst "Two displays"): a portrait touch screen (COCKPIT, MECHJEB and
// a control strip that runs the other screen) and a portrait main screen (every other scene). Pure logic, no SDL:
// rotation between the landscape panel and the portrait canvas, the portrait layout, per-screen scene lists, the
// control strip's buttons and picker, and the choice of the SDL display for a DRM connector. main.cpp does the SDL.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cockpitinput.hpp"
#include "touchinput.hpp"

namespace ksphmi {

/// One screen of a two-display setup: [display.touch] / [display.main] in the settings.
struct ScreenSettings {
    std::string connector;   ///< DRM connector (HDMI-A-1, HDMI-A-2) or an SDL display index ("0", "1")
    int rotation = 90;       ///< 0, 90 or 270: degrees clockwise the picture turns on the panel (portrait mounting)
    double scale = 1.0;      ///< render scale of the scene (0.25-1): fewer pixels drawn, the GPU upscales them
    int idle_fps = 0;        ///< full redraws per second while nothing on it changes (0 = [display] fps)
    std::string scenes;      ///< comma-separated flight scenes this screen shows
    std::string size;        ///< panel size WxH (landscape) for off-screen frames and desktop windows
};

/// [display] dual and both screens' settings.
struct DualSettings {
    /// auto: two screens when both connectors are connected on the Pi (KMSDRM); on: always (desktop: two windows);
    /// off: one screen as before, whatever is connected.
    std::string mode = "auto";
    ScreenSettings touch{"HDMI-A-1", 90, 1.0, 10, "cockpit,mechjeb", "1920x1080"};
    ScreenSettings main{"HDMI-A-2", 90, 1.0, 0, "", "2520x1680"};
};

/// An integer rectangle (canvas pixels) without SDL; Canvas's Rect converts from it.
struct Box {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return w > 0 && h > 0 && px >= x && py >= y && px < x + w && py < y + h; }
    bool operator==(const Box& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

/// SDL_RenderCopyEx's destination for a canvas rectangle: the unrotated rectangle (panel pixels) whose centre is the
/// rectangle's centre on the panel; turned by `rotation` degrees clockwise about its centre it covers the rectangle.
struct RotatedRect {
    double x = 0, y = 0, w = 0, h = 0;
};
RotatedRect panel_dest(const Box& canvas_rect, int pw, int ph, int rotation);

/// Where things go on one screen's canvas (canvas pixels, before the render scale).
struct ScreenLayout {
    int w = 0, h = 0;  ///< the canvas (portrait for 90 / 270)
    Box scene;         ///< the scene: a landscape layout fitted across the width, or (portrait) all above the strip
    Box strip;         ///< the control strip (touch screen only; empty otherwise)
    Box status;        ///< D-002: the touch status bar across the top (portrait flight only; empty otherwise)
    Box picker;        ///< where the scene picker opens (over the scene and the space above the strip)
    int scene_px_w = 0, scene_px_h = 0;  ///< the scene's render target: scene * scale, at least 1 x 1
};

/// Height of the control strip for a canvas of `w` x `h`: at least 150 px (buttons >= 90 px, ~12 mm on the 15.6 in).
int strip_height(int w, int h);

/// Height of the touch screen's status bar (D-002, caution and link lamp) for a canvas of `w` x `h`: 60 px on the
/// 1080x1920 canvas, at least 48.
int status_bar_height(int w, int h);

/// The layout for a panel of pw x ph turned by `rotation`, with a control strip or not. The scene keeps the panel's
/// own landscape aspect (what the landscape layouts were made for), across the full canvas width, centred in the
/// space above the strip; with `portrait_scene` on a portrait canvas (the touch screen's COCKPIT and MECHJEB, which
/// have portrait layouts) it fills the canvas between the status bar (top, D-002) and the strip instead.
ScreenLayout screen_layout(int pw, int ph, int rotation, double scale, bool strip, bool portrait_scene = false);

/// The scenes a setting lists ("cockpit,mechjeb"), in FlightScene order, unknown names skipped (named in `unknown`).
std::vector<FlightScene> parse_scene_list(const std::string& list, std::vector<std::string>* unknown = nullptr);
/// Every flight scene that is not in `other`.
std::vector<FlightScene> scenes_except(const std::vector<FlightScene>& other);
bool has_scene(const std::vector<FlightScene>& list, FlightScene s);
/// `s` moved by `step` within `list` (wrapping); a scene not in the list starts from the list's first.
FlightScene step_in(const std::vector<FlightScene>& list, FlightScene s, int step);
/// The scene a screen starts on: `want` when it is in `list`, else the list's first (Instruments for an empty list).
FlightScene first_scene(const std::vector<FlightScene>& list, FlightScene want);

/// The touch screen's control strip and the picker of the main screen's scenes (canvas pixels).
class ControlStrip {
public:
    enum class Button { Prev, Name, Next, Cockpit, MechJeb };
    static constexpr int BUTTONS = 5;
    struct Action {
        enum Kind { None, Prev, Next, OpenPicker, ClosePicker, Pick, Touch } kind = None;
        FlightScene scene = FlightScene::Instruments;  ///< Pick: the main screen's new scene; Touch: the touch screen's
    };

    /// Lay out the buttons in `strip` and the picker rows (one per main scene) in `picker`.
    void layout(const Box& strip, const Box& picker, const std::vector<FlightScene>& main_scenes);
    const Box& button(Button b) const { return buttons_[static_cast<int>(b)]; }
    const Box& strip() const { return strip_; }
    const Box& picker() const { return picker_; }
    const std::vector<Box>& rows() const { return rows_; }
    const std::vector<FlightScene>& scenes() const { return scenes_; }

    bool picker_open() const { return picker_open_; }
    void set_picker_open(bool open) { picker_open_ = open; }

    /// What a press at canvas (x, y) does. With the picker open, a row picks its scene and any other press closes
    /// it (nothing else acts); otherwise the strip's buttons (None between them). nullopt: not on the strip, the
    /// scene under it handles the press.
    std::optional<Action> hit(int x, int y) const;

private:
    Box strip_, picker_;
    Box buttons_[BUTTONS];
    std::vector<Box> rows_;
    std::vector<FlightScene> scenes_;
    bool picker_open_ = false;
};

/// A DRM connector as /sys/class/drm shows it (card0-HDMI-A-1: name HDMI-A-1).
struct DrmConnector {
    std::string card, name;
    int id = -1;                          ///< connector_id (-1 when the kernel has no such file)
    bool connected = false;
    std::vector<std::pair<int, int>> modes;  ///< the modes file, preferred first
};

/// Read every connector under `root` (default /sys/class/drm). Empty off Linux or without DRM.
std::vector<DrmConnector> read_drm_connectors(const std::string& root = "/sys/class/drm");

/// The connected connectors (with modes) of the first card that has any, in SDL KMSDRM's display order
/// (drmModeGetResources lists connectors by id).
std::vector<DrmConnector> connected_in_sdl_order(const std::vector<DrmConnector>& all);

/// The SDL display index for `want` (a connector name, or a plain display index) given the connected connectors in
/// SDL order and each SDL display's desktop size. A connector's position is checked against the sizes: when that
/// display's size is not one of the connector's modes, the one display whose size is the connector's preferred mode
/// wins. -1 when nothing fits; `why` says how it was chosen.
int pick_display(const std::string& want, const std::vector<DrmConnector>& connected,
                 const std::vector<std::pair<int, int>>& display_sizes, std::string* why = nullptr);

/// "1920x1080" -> {1920, 1080}; nullopt for anything else.
std::optional<std::pair<int, int>> parse_size(const std::string& text);

}  // namespace ksphmi
