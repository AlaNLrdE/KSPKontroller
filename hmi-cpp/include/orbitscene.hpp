// The ORBIT flight scene: the orbit view full screen (the same drawing as the ORBIT panel, with detail on), a data
// column beside it and the SIDE VIEW / SYSTEM buttons (also Ctrl+8 / Ctrl+9). One layout for every skin; the
// composition asks the skin's CockpitPainter for frames, lamps and lettering, and the skin's own ORBIT drawing
// (planet material, label lettering) for the view.
#pragma once

#include <functional>
#include <optional>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"

namespace ksphmi {

class Display;

struct OrbitSceneLayout {
    RibbonLayout ribbon;
    Rect view, data, side, system, side_key, system_key;
};
OrbitSceneLayout orbit_scene_layout(const Canvas& c);

/// What a click on the ORBIT scene hits: a ribbon tab (its FlightScene index) or a view button.
struct OrbitHit {
    enum Kind { Tab, Side, System } kind = Tab;
    int index = 0;
};
std::optional<OrbitHit> orbit_scene_hit(const OrbitSceneLayout& l, int x, int y);

/// Draw the scene below the skin's header: the art pass (frames, unlit lamps, key caps) or the live pass (lit
/// tab and lamps, the orbit through `draw_orbit` with Display::orbit_detail on, the data column).
void paint_orbit_scene(Canvas& c, bool art, const Snapshot& s, Display& d, CockpitPainter& p,
                       const std::function<void(const Rect&)>& draw_orbit);

}  // namespace ksphmi
