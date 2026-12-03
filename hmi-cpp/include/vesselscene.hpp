// The VESSEL flight scene (user, 2026-12-03): the VESSEL panel's side view full size, reached like every flight
// scene with Ctrl+"+" / Ctrl+"-", its ribbon tab or the game PC's numpad * and / (between ORBIT and CONTRACTS).
// The shaded side view (Display::vessel_contents, the skin's own VesselStyle) with FUEL / HEAT buttons (also
// Ctrl+0 / numpad 0), and a data column: parts, tanks, the hottest part, mass and thrust, every resource with a
// bar, the current stage and the total delta-v. One layout for every skin, drawn with its CockpitPainter.
#pragma once

#include <functional>
#include <optional>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"

namespace ksphmi {

struct VesselSceneLayout {
    RibbonLayout ribbon;
    Rect view, data, fuel, heat, key, drawing;
};
VesselSceneLayout vessel_scene_layout(const Canvas& c);

/// What a click on the VESSEL scene hits: a ribbon tab (its FlightScene index) or the FUEL / HEAT buttons.
struct VesselHit {
    enum Kind { Tab, Fuel, Heat } kind = Tab;
    int index = 0;
};
std::optional<VesselHit> vessel_scene_hit(const VesselSceneLayout& l, int x, int y);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, unlit buttons, key cap) or the live pass
/// (lit tab and button, the side view through `draw_vessel`, the data column). `heat`: HEAT is shown.
void paint_vessel_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, bool heat,
                        const std::function<void(const Rect&)>& draw_vessel);

}  // namespace ksphmi
