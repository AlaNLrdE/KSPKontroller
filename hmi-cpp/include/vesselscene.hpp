// The VESSEL flight scene (user, 2026-12-03): the VESSEL panel's side view full size, reached like every flight
// scene with Ctrl+"+" / Ctrl+"-", its ribbon tab or the game PC's numpad * and / (between ORBIT and CONTRACTS).
// The spinning Vessel Viewer wireframe (Display::vessel_contents; the older shaded side view with a plugin before
// 0.19.10.0) with REAL / WIRE / FUEL / HEAT / STAGE / STATE buttons (also Ctrl+0 / numpad 0, which step through them), and a data
// column: parts, tanks, the hottest part, mass and thrust, every resource with a bar, the current stage and the
// total delta-v. One layout for every skin, drawn with its CockpitPainter.
#pragma once

#include <functional>
#include <optional>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"
#include "vesselwire.hpp"

namespace ksphmi {

struct VesselSceneLayout {
    RibbonLayout ribbon;
    Rect view, data, key, drawing;
    std::array<Rect, VESSEL_MODES> modes;  ///< REAL, WIRE, FUEL, HEAT, STAGE, STATE buttons (VesselMode order)
    Rect view3d;  ///< the 3D / wireframe switch (lit: 3D)
};
VesselSceneLayout vessel_scene_layout(const Canvas& c);

/// What a click on the VESSEL scene hits: a ribbon tab (its FlightScene index), a mode button (its VesselMode) or the
/// 3D switch (View).
struct VesselHit {
    enum Kind { Tab, Mode, View } kind = Tab;
    int index = 0;
};
std::optional<VesselHit> vessel_scene_hit(const VesselSceneLayout& l, int x, int y);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, unlit buttons, key cap) or the live pass
/// (lit tab and button, the drawing through `draw_vessel`, the data column). `mode`: the lit button. `view_3d`: the 3D
/// switch's lamp (nullopt: no 3D view to offer, the switch stays dark).
void paint_vessel_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, VesselMode mode,
                        const std::function<void(const Rect&)>& draw_vessel, std::optional<bool> view_3d = std::nullopt);

}  // namespace ksphmi
