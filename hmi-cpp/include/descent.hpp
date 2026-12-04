// The DESCENT view's numbers (user, 2026-12-02): where and when the active vessel comes down, how fast, and when to
// light the engines to stop just above the ground. The ground path comes from KSPSerialIO.Hmi's KSPHMIFlight.Descent
// (real terrain, the body's rotation, land or water, the biome, MechJeb's drag prediction when it runs); without it
// (an older plugin, KSP 2) the conic to sea level stands in. Nothing here models drag unless MechJeb supplies it.
// Pure logic (no SDL): the ORBIT panel and the ORBIT scene draw it (descentview.cpp).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ksphmi {

struct Snapshot;

/// One point of the path from now to the impact.
struct DescentSample {
    double time = 0;        ///< seconds from now
    double range = 0;       ///< ground distance from the point under the vessel now, m
    double altitude = 0;    ///< above sea level, m
    double ground = 0;      ///< terrain under it (sea level over water), m
    double lat = 0, lon = 0;  ///< degrees; meaningful only when DescentReport::located
};

/// A landmark the plugin lists for the ground map: the Space Center, another launch site or a contract waypoint.
struct DescentSite {
    std::string kind;   ///< ksc, site, waypoint (others: drawn as a site)
    double lat = 0, lon = 0;
    std::string name;
};

/// KSPHMIFlight.Descent, format v1 (docs/hmi.rst "DESCENT view").
struct DescentReport {
    double in = 0;                     ///< seconds to the impact
    double lat = 0, lon = 0, ground = 0;
    bool water = false, ocean = false;
    std::string biome;
    std::optional<double> speed, down;          ///< impact speed over the ground and its downward part, m/s
    std::optional<double> radar, elevation;     ///< the vessel's height over the ground, the ground under it, m
    std::optional<double> g, mass, thrust;      ///< at the impact (m/s^2), kg, N (running engines, full throttle)
    std::optional<double> range;                ///< ground distance to the impact, m
    std::optional<double> mj_in, mj_lat, mj_lon;  ///< MechJeb's landing (with drag), when its predictions run
    std::optional<double> slope;                ///< the ground's slope at the site, degrees (on land, 0.19.12.0)
    std::optional<double> depth;                ///< the sea's depth at a splashdown, m (0.19.12.0)
    std::optional<uint32_t> terrain;            ///< the body's terrain signature: KSPHMIFlight.TerrainTile serves it
    std::vector<DescentSite> sites;             ///< launch sites and contract waypoints on the body
    std::vector<DescentSample> profile;
};
/// Parse the plugin's text; nothing for "v1 none", another version or a malformed report.
std::optional<DescentReport> parse_descent(const std::string& text);

/// The suicide burn: full thrust straight against the fall, constant mass, no drag.
struct SuicideBurn {
    double twr = 0;                    ///< thrust to weight at the impact site
    bool possible = false;             ///< twr > 1
    double height = 0;                 ///< above the ground where it must start, m
    std::optional<double> in;          ///< seconds until then (negative: already late)
    double duration = 0;               ///< seconds of burn
};

/// What the DESCENT view shows.
struct Descent {
    bool terrain = false;              ///< the plugin's path over the real ground (else the conic to sea level)
    double impact_in = 0;              ///< seconds
    std::optional<double> impact_speed, impact_down;
    bool located = false;              ///< lat / lon known
    double lat = 0, lon = 0;
    double ground = 0;                 ///< impact site height, m
    std::optional<bool> water;         ///< empty: unknown
    std::string biome;
    std::optional<double> radar;       ///< the vessel's height over the ground (or sea), m
    std::optional<double> range;       ///< to the impact, m
    std::optional<double> atmosphere_in;   ///< seconds to the atmosphere's edge, when it is ahead
    bool in_atmosphere = false;        ///< any of the path inside the atmosphere: drag will shorten it
    std::optional<SuicideBurn> burn;
    std::optional<double> drag_in;     ///< MechJeb's landing (with drag)
    std::optional<double> drag_lat, drag_lon;
    std::optional<double> slope, depth;   ///< at the site (DescentReport)
    std::vector<DescentSample> profile;
};

/// The site's name for the badge and the readouts: the biome, and "WATER" (or "WATER, <biome> biome" when KSP's
/// coarse biome map still says land there, as Kerbin's Grasslands at a coastal inlet: 2026-12-04) for a splashdown.
std::string descent_site_name(const Descent& d);
/// "1.33°N 60.57°E" (two decimals, longitude wrapped to +/-180).
std::string descent_latlon(double lat, double lon);
/// The slope verdict: 0 gentle (under 10 degrees), 1 rough (10-20), 2 steep (20 and more).
int slope_level(double degrees);

/// The DESCENT view's data for this snapshot, or nothing when the vessel is not coming down. `active`: whether the
/// view was showing on the previous frame. It opens when the path meets the ground and the vessel falls (vertical
/// speed below -1 m/s), so a launch on its way up keeps the orbit view, and it stays open through a hover (up to
/// +15 m/s) until the vessel is on the ground or the path clears the ground.
std::optional<Descent> descent(const Snapshot& s, bool active);

/// The suicide burn for an impact at `speed` m/s with `thrust` N, `mass` kg and gravity `g` (`in` left empty).
std::optional<SuicideBurn> suicide_burn(double speed, double thrust, double mass, double g);

}  // namespace ksphmi
