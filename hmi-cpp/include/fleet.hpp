// The Tracking Station's fleet list, without drawing (tracking.cpp draws it): row order and number format.
#pragma once

#include <string>
#include <vector>

#include "model.hpp"

namespace ksphmi {

/// The Tracking Station with a fleet to show (otherwise the skin draws its static cards).
inline bool tracking_shown(const Snapshot& s) {
    return s.state == State::NoVessel && s.scene == "tracking_station" && s.fleet != nullptr;
}

/// One line of the fleet list: a body heading ("KERBIN", count), an alert or a vessel.
struct FleetRow {
    enum Kind { Heading, Alert, Vessel } kind = Vessel;
    std::string text;              ///< heading or vessel name
    const FleetVessel* vessel = nullptr;
    int count = 0;                 ///< heading: vessels at that body
};
/// The fleet list in display order: COMING DOWN (decaying vessels) first, then one group per body in the order of
/// the planets (each planet followed by its moons), Kerbol's own vessels last; crewed vessels first in a group.
std::vector<FleetRow> fleet_rows(const Fleet& f);
/// fleet_rows split into pages of at most `per_page` rows (at least 2): no page ends with a group heading, and a page
/// that starts inside a group begins with that group's heading again.
std::vector<std::vector<FleetRow>> fleet_pages(const std::vector<FleetRow>& rows, size_t per_page);

/// A whole number with thousands separators for the program strip ("2,087,801").
std::string program_value(double v);

/// Debris or a derelict: drawn dimmed and listed last in its group.
bool dimmed(const FleetVessel& v);

}  // namespace ksphmi
