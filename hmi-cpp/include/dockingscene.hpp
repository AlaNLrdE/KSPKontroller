// The DOCKING flight scene (user, 2026-12-04): a docking port alignment indicator in the concept of NavyFish's DPAI
// mod (not its code or art), between ORBIT and VESSEL in the Ctrl+"+" / Ctrl+"-" cycle, its ribbon tab or the game
// PC's numpad * and /. An ALIGNMENT well, seen out of the own port: the target port's lateral offset on a crosshair
// whose scale follows it (1, 2, 5, 10 ... m), its drift over the next 10 s, the alignment marker (where to steer the
// port to face the target head on, 20 degrees full scale) and the roll index on the rim. Beside it the PORTS in use
// (KSP's "Control From Here" port, else the first port facing the target; the targeted port, else the target
// vessel's nearest free port, else its centre of mass), the APPROACH (distance, closure against the safe speed,
// lateral offsets and drift), the ALIGNMENT errors and lamps (ALIGNED, ON AXIS, ROLL OK, DOCKED; TOO FAST apart). The ports
// are chosen in KSP (no plugin command picks them); the scene shows which ones it uses. Read only. One layout for
// every skin, drawn with its CockpitPainter.
#pragma once

#include <array>
#include <optional>
#include <string>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"

namespace ksphmi {

struct DockingSceneLayout {
    RibbonLayout ribbon;
    Rect view, well, ports, approach, alignment;
    std::array<Rect, 5> lamps{};  ///< ALIGNED, ON AXIS, ROLL OK, DOCKED, then TOO FAST after a 2u gap (R-032)
};
DockingSceneLayout docking_scene_layout(const Canvas& c);

/// What a click on the DOCKING scene hits: a ribbon tab (its FlightScene index).
struct DockingHit {
    int index = 0;
};
std::optional<DockingHit> docking_scene_hit(const DockingSceneLayout& l, int x, int y);

/// "12.3 m", "0.42 m", "1.25 km"; signed with `sign` ("+0.30 m"); "--" when not finite.
std::string docking_metres(double m, bool sign = false);
/// Why the well shows no indicator (empty when it does): the headline and a hint below it.
struct DockingNotice {
    std::string headline, hint;
};
DockingNotice docking_notice(const Snapshot& s);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, well, captions, unlit lamps) or the live
/// pass (lit tab and lamps, the indicator, the values).
void paint_docking_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p);

}  // namespace ksphmi
