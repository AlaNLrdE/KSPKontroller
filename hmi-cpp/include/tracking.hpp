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

/// The SPACE PROGRAM strip's height on the main screen's portrait canvas (its cells in two rows), in units; 10u else.
constexpr double PROGRAM_STRIP_PORTRAIT_U = 16.4;
/// Where a facility screen's panels go on the main screen's portrait canvas (two displays), below the skin's title:
/// the SPACE PROGRAM strip, the building's data and the checklist, each across the width.
struct FacilityPortrait {
    Rect strip, data, checklist;
};
/// `top`: the strip's top (below the title); `margin` either side; `checklist_h`: the skin's stacked checklist cards
/// (a frame or their title included). The checklist ends 6u above the foot (the skin's footer line), the data takes
/// the height between the strip and the checklist.
FacilityPortrait facility_portrait(const Canvas& c, double top, double margin, double checklist_h);

/// The SPACE PROGRAM strip in `r` (style review S-029: the Tracking Station's, reused on every facility screen):
/// the frame in the art pass; live, a label / value cell per figure the fleet report holds (date, funds, science,
/// reputation, contracts, vessels, crew in flight), or one dim line when no report came (nothing looks like a value).
void paint_program_strip(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const Rect& r);

/// The building's own data in `r` (style review S-029, the left half of a facility screen under the strip), from the
/// same fleet report: Space Center the fleet in flight per body (and what is coming down), Mission Control the active
/// contracts (titles), Astronaut Complex the crewed vessels, R&D the science, Administration funds and reputation,
/// VAB / SPH the vessels / aircraft in flight. What the game does not send outside flight is named in one dim line
/// (owner Q3: nothing invented). The frame and its title in the art pass, the rest live.
void paint_facility_data(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, const Rect& r);
/// The panel's title for a facility scene ("ACTIVE CONTRACTS", ...).
std::string facility_data_title(const std::string& scene);

/// Draw the scene below the skin's header: the art pass (frames) or the live pass (everything else; `now` turns the
/// radar sweep and pages the fleet list).
void paint_tracking_station(Canvas& c, bool art, const Snapshot& s, CockpitPainter& p, double now, double top);

}  // namespace ksphmi
