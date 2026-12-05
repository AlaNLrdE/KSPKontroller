// Upcoming flight events (apsides, maneuver node, atmosphere entry, surface, SOI changes, closest approach),
// computed from one telemetry sample for the NEXT EVENTS panel.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "model.hpp"

namespace ksphmi {

struct FlightEvent {
    std::string label;   ///< "APOAPSIS", "SOI MUN", ...
    double seconds = 0;  ///< from now, >= 0
    std::string detail;  ///< "28874.1 km", "dv 312.0 m/s  burn 38s", ...
    bool planned = false;  ///< on the post-maneuver orbit
    bool warning = false;  ///< atmosphere entry or reaching the surface
};

/// Seconds until the vessel, now above `radius` (from the body's centre), comes down through it on its current
/// conic (no drag, no terrain). Empty when the orbit never reaches that radius, the vessel is not above it or the
/// sample lacks the orbit (period for closed orbits, `mu` for open ones).
std::optional<double> seconds_to_radius(const Snapshot& s, double radius);

/// The events still ahead, soonest first. Times come from the sample; nothing is remembered between samples.
std::vector<FlightEvent> flight_events(const Snapshot& s);

/// Style review S-022: a kerbal on EVA with no upcoming event. Every skin with a NEXT EVENTS list collapses it to its
/// title and one line and moves the KERBAL card into the freed left-column space; ORBIT takes the card's old place.
bool eva_card_left(const Snapshot& s);

}  // namespace ksphmi
