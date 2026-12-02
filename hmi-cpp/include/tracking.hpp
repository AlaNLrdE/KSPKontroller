// The Tracking Station screen: the program strip (clock, funds, science, reputation, contracts, fleet), a radar map
// of the Kerbol system with the fleet counted at each planet, and the fleet list grouped by body with the vessels
// coming down listed first. One layout for every skin; the composition asks the skin's CockpitPainter for frames,
// lettering and colours. Drawn only when Snapshot::fleet is there (KSP 1 over kRPC); otherwise the skin keeps its
// static cards.
#pragma once

#include <string>
#include <vector>

#include "canvas.hpp"
#include "cockpit.hpp"
#include "fleet.hpp"
#include "model.hpp"

namespace ksphmi {

struct TrackingLayout {
    Rect status, map, fleet;
};
/// `top`: where the skin's header ends.
TrackingLayout tracking_layout(const Canvas& c, double top);

/// Draw the scene below the skin's header: the art pass (frames) or the live pass (everything else; `now` turns the
/// radar sweep and pages the fleet list).
void paint_tracking_station(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now, double top);

}  // namespace ksphmi
