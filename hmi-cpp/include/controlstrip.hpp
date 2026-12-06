// The touch screen's control strip and scene picker (dualscreen.hpp ControlStrip), painted with the Canvas.
#pragma once

#include "canvas.hpp"
#include "dualscreen.hpp"
#include "touchstatus.hpp"

namespace ksphmi {

/// What the strip shows: the main screen's scene and the touch screen's.
struct StripView {
    FlightScene main_scene = FlightScene::Instruments;
    FlightScene touch_scene = FlightScene::Cockpit;
};

/// The title a scene shows on the strip and in the picker ("MAP VIEW", "INSTRUMENTS").
std::string strip_scene_title(FlightScene s);

/// Paint the strip and, when open, the picker over a transparent overlay the size of the touch canvas, in the skin's
/// chrome (default: Classic's).
void paint_control_strip(Canvas& c, const ControlStrip& strip, const StripView& view,
                         const ChromeStyle& style = chrome_style(""));

inline Rect to_rect(const Box& b) { return {b.x, b.y, b.w, b.h}; }

}  // namespace ksphmi
