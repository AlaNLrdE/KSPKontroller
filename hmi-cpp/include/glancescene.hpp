// The GLANCE flight scene (style review S-031, owner Q2: the 10th scene, appended last; "<" from INSTRUMENTS wraps
// to it): the five to eight numbers a player reads at a distance during ascent, burns and landings, at HERO /
// CRITICAL sizes that INSTRUMENTS' approved layout cannot give them. Same data as INSTRUMENTS, nothing new: the top
// caution (+N) across the top on its colour, the next event with an m:ss countdown, altitude and vertical speed,
// apoapsis / periapsis / stage delta-v with their countdowns, the throttle, the lowest resource with its LOW / CRIT
// word and the SAS mode. One layout for every skin, drawn with its CockpitPainter; read only.
#pragma once

#include <optional>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "model.hpp"

namespace ksphmi {

struct GlanceSceneLayout {
    RibbonLayout ribbon;
    Rect caution, event, height, apsis[3], throttle, resource, sas;
};
GlanceSceneLayout glance_scene_layout(const Canvas& c);

/// What a click on GLANCE hits: a ribbon tab (its FlightScene index).
struct GlanceHit {
    int index = 0;
};
std::optional<GlanceHit> glance_scene_hit(const GlanceSceneLayout& l, int x, int y);

/// Draw the scene below the skin's header: the art pass (ribbon, frames, captions) or the live pass (lit tab, values)
/// at `now` (the caution flags' staleness).
void paint_glance_scene(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now);

}  // namespace ksphmi
