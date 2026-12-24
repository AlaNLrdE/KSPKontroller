// The SCANSAT flight scene's data (user, 2026-12-12: "a Scansat screen with all of its features to discover points of
// interest in the map ... the map rendered in the HMI screen, similar to how Scan sat map is displayed in game"), as
// KSPSerialIO.Hmi's KSPHMIFlight reads SCANsat (format v1, docs/hmi.rst "SCANSAT scene"; the shared fixtures
// tests/data/scansat_report_v1.txt and scansat_site_v1.txt):
//   ScansatReport()        v1 scansat state=ok|missing|nobody|error:TEXT version= body= ut=
//                          vessel / coverage / legend / resource / scanner / anomaly / waypoint lines
//   ScansatSite(lat, lon)  v1 site lat= lon= covered=a,b [elevation=] [slope=] [biome=] [resource=NAME:PERCENT]
//   ScansatMap(request)    v1 pending progress= | v1 map hash= width= height= bytes= projection= scale= lon_offset=
//                          lat_offset= | v1 none reason=
//   ScansatMapPart(hash, offset)   GameArtPart's "v1 hash total offset base64"
//   ScansatAction(command) "target.set LAT LON" / "target.clear" -> ok | off | unavailable | invalid
// The map is SCANsat's own picture (the plugin has SCANsat draw it, as it does for cockpit screens), so it looks as
// in game in every skin; the HMI draws only the overlays (vessel, anomalies, waypoints, cursor) on it, placed with
// SCANsat's projections (ported below). Text values are percent-encoded UTF-8; unknown words and lines are ignored.
// Pure logic (no SDL).
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ksphmi {

/// SCANsat's data types, in its bit order (SCANtype): the report's coverage order.
enum class ScanType { AltLo, AltHi, VisualLo, Biome, Anomaly, AnomalyDetail, VisualHi, ResourceLo, ResourceHi };
constexpr int SCAN_TYPES = 9;
/// The report's word for each type ("alt_lo", ...).
const char* scan_type_word(ScanType t);
/// The short label the scene shows ("ALT LO", ...).
const char* scan_type_label(ScanType t);
constexpr uint32_t scan_bit(ScanType t) { return 1u << static_cast<int>(t); }
/// "alt_lo,biome" (or "-") to SCANtype bits; unknown words are skipped.
uint32_t parse_scan_types(const std::string& list);

struct ScansatScanner {
    enum class State { Off, TooLow, TooHigh, Ok, Ideal, Dark };
    std::string name;
    uint32_t types = 0;
    double fov = 0, min = 0, best = 0, max = 0;
    State state = State::Off;
    bool needs_light = false;
};
const char* scanner_state_label(ScansatScanner::State s);

struct ScansatAnomaly {
    std::string name;  ///< "" until an anomaly detail scan identified it
    double lat = 0, lon = 0;
    bool identified = false;
};

struct ScansatWaypoint {
    std::string name;
    double lat = 0, lon = 0;
    bool target = false;  ///< SCANsat's landing target
};

struct ScansatResource {
    std::string name, display;
};

struct ScansatReport {
    enum class Status { Ok, Missing, NoBody, Error };
    Status status = Status::Ok;
    std::string error, version, body;
    double ut = 0;
    bool has_vessel = false;
    std::string vessel;
    double lat = 0, lon = 0, alt = 0;
    /// Percent of the body scanned per type (NaN: unknown).
    std::array<double, SCAN_TYPES> coverage{};
    /// The body's altimetry colours (SCANsat's terrain config and palette); empty colours = no legend.
    double legend_min = 0, legend_max = 0;
    std::optional<double> legend_clamp;
    std::vector<uint32_t> legend_colors;  ///< 0xRRGGBB, low to high
    std::vector<ScansatResource> resources;
    std::vector<ScansatScanner> scanners;
    std::vector<ScansatAnomaly> anomalies;
    std::vector<ScansatWaypoint> waypoints;

    bool ok() const { return status == Status::Ok; }
    double covered(ScanType t) const { return coverage[static_cast<size_t>(t)]; }
    /// The landing target among the waypoints, or null.
    const ScansatWaypoint* target() const;
};

/// Nothing (and why, in `error`) when the first line is not "v1 scansat state=...".
std::optional<ScansatReport> parse_scansat_report(const std::string& text, std::string* error = nullptr);

struct ScansatSite {
    double lat = 0, lon = 0;
    uint32_t covered = 0;
    std::optional<double> elevation, slope, resource_percent;
    std::string biome, resource;
    bool has(ScanType t) const { return (covered & scan_bit(t)) != 0; }
};
std::optional<ScansatSite> parse_scansat_site(const std::string& text, std::string* error = nullptr);

enum class ScansatMapType { Altimetry, Slope, Biome, Visual };
enum class ScansatProjection { Rect, Kavrayskiy, Polar };
const char* map_type_word(ScansatMapType t);
const char* map_type_label(ScansatMapType t);
const char* projection_word(ScansatProjection p);
const char* projection_label(ScansatProjection p);

/// What the scene asks SCANsat to draw (KSPHMIFlight.ScansatMap's request).
struct ScansatMapRequest {
    std::string body;
    ScansatMapType type = ScansatMapType::Altimetry;
    ScansatProjection projection = ScansatProjection::Rect;
    int width = 720, height = 360;
    bool color = true;
    std::string resource;  ///< "" = no resource overlay
    double lat = 0, lon = 0, zoom = 1;
    /// The request text (also the plugin's cache key, so equal requests are equal strings).
    std::string text() const;
    bool operator==(const ScansatMapRequest& o) const { return text() == o.text(); }
};

/// What the SCANSAT scene wants read (display thread -> Source::set_scansat): while `shown`, the report every second,
/// the main map and the zoom inset SCANsat should draw (none = not wanted) and the readout of one point of the body
/// (`site`, the selected point of interest or the cursor). Hidden, the report is still read every few seconds, so
/// the scene's tab appears only when SCANsat is installed.
struct ScansatWants {
    bool shown = false;
    std::optional<ScansatMapRequest> map, zoom;
    bool site = false;
    double site_lat = 0, site_lon = 0;
    bool operator==(const ScansatWants& o) const {
        return shown == o.shown && map == o.map && zoom == o.zoom && site == o.site &&
               (!site || (site_lat == o.site_lat && site_lon == o.site_lon));
    }
    bool operator!=(const ScansatWants& o) const { return !(*this == o); }
};

struct ScansatMapReply {
    enum class Kind { Pending, Ready, None };
    Kind kind = Kind::None;
    double progress = 0;
    std::string hash, reason;
    int width = 0, height = 0;
    size_t bytes = 0;
    ScansatProjection projection = ScansatProjection::Rect;
    double scale = 0, lon_offset = 0, lat_offset = 0;
};
std::optional<ScansatMapReply> parse_scansat_map_reply(const std::string& text);

/// SCANsat's projections (SCANmap.projectLongitude / projectLatitude and their inverses), degrees.
double scansat_project_lon(ScansatProjection p, double lon, double lat);
double scansat_project_lat(ScansatProjection p, double lon, double lat);
double scansat_unproject_lon(ScansatProjection p, double x, double y);
double scansat_unproject_lat(ScansatProjection p, double x, double y);

/// A finished map: SCANsat's picture (opaque ARGB, rows top first) and its framing (SCANmap: column i is projected
/// longitude i / scale - 180 + lon_offset, row r from the bottom projected latitude r / scale - 90 + lat_offset).
struct ScansatMap {
    std::string request;  ///< ScansatMapRequest::text() it answers
    std::string hash;
    int width = 0, height = 0;
    std::vector<uint32_t> argb;
    ScansatProjection projection = ScansatProjection::Rect;
    double scale = 2, lon_offset = 0, lat_offset = 0;
    /// Where a point of the body lies on the map, pixels from the top left; false when it is off the map (or on the
    /// far side of a polar map's hemisphere).
    bool to_pixel(double lat, double lon, double& x, double& y) const;
    /// The point of the body under a pixel; false off the projection's shape.
    bool to_body(double x, double y, double& lat, double& lon) const;
};

/// The map from the plugin's PNG; null (and why) when it does not decode or does not match `reply`.
std::shared_ptr<const ScansatMap> make_scansat_map(const ScansatMapReply& reply, const std::string& request,
                                                   const std::vector<uint8_t>& png, std::string* why = nullptr);

/// "target.set LAT LON" / "target.clear" (KSPHMIFlight.ScansatAction).
std::string scansat_target_command(double lat, double lon);
std::string scansat_clear_command();

/// The demo source's report (the shared fixture's values) and a synthetic map drawn as SCANsat draws one (its
/// default terrain palette, grey where nothing was scanned, its dotted grid): never game data.
ScansatReport demo_scansat_report();
std::shared_ptr<const ScansatMap> demo_scansat_map(const ScansatMapRequest& request);
/// The demo's site readout for a point (synthetic terrain, the demo's coverage).
ScansatSite demo_scansat_site(double lat, double lon);

/// The points of interest the scene steps through with PREV / NEXT: anomalies (identified first), then waypoints.
struct ScansatPoi {
    enum class Kind { Anomaly, Waypoint, Target };
    Kind kind = Kind::Anomaly;
    std::string name;  ///< "" for an anomaly not yet identified
    double lat = 0, lon = 0;
    bool identified = false;
};
std::vector<ScansatPoi> scansat_pois(const ScansatReport& r);
/// Great-circle distance in degrees.
double scansat_arc_degrees(double lat1, double lon1, double lat2, double lon2);

}  // namespace ksphmi
