// What the SCANSAT flight scene shows and asks for (scansat.hpp has the data): the map's type, projection, colour
// and resource overlay, the overlays drawn on it, the zoom inset's focus (a point of interest, the vessel or a point
// picked on the map), its zoom and pan, the vessel's track while the scene runs and SET TARGET's last answer. The
// display thread owns one, shared by both screens (Display::set_scansat_control, as MAP VIEW's MapControl); the scene's buttons, the touch sheet's and the keys all change it through
// apply(), and wants() turns it into the requests the telemetry thread sends (Source::set_scansat). Pure logic (no
// SDL), so the scene's behaviour is tested without a screen.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "model.hpp"
#include "scansat.hpp"

namespace ksphmi {

/// Whether the SCANSAT scene is offered (its ribbon tab, the Ctrl+"+" / Ctrl+"-" cycle, the touch screen's lists):
/// SCANsat's report came and says SCANsat is installed (KSP 2 and a plugin without SCANsat support send none).
bool scansat_available(const Snapshot& s);

/// One row of the POINTS OF INTEREST list: the point and how far and which way it is from the vessel.
struct ScansatPoiRow {
    ScansatPoi poi;
    std::optional<double> distance;  ///< metres over the surface (needs the vessel and the body's radius)
    std::optional<double> bearing;   ///< degrees from north, 0..360
    std::string label;               ///< the name, or "UNKNOWN ANOMALY"
    std::string state;               ///< "IDENTIFIED", "DETECTED", "WAYPOINT", "TARGET"
};

/// The list in the order the scene shows it: nearest first when the vessel is on the report's body, else the
/// report's order (identified anomalies, the others, waypoints). `radius`: the body's radius in metres (0: unknown).
std::vector<ScansatPoiRow> scansat_poi_rows(const ScansatReport& r, double radius);

/// "248 km", "1,210 km", "850 m", "--".
std::string scansat_distance(std::optional<double> metres);
/// "12.6 N  64.2 W".
std::string scansat_latlon(double lat, double lon);

/// What a press on the scene (or its touch sheet) does.
struct ScansatHit {
    enum Kind {
        Tab,         ///< a ribbon tab: `index` is the FlightScene
        Type,        ///< ALTIMETRY / SLOPE / BIOME / VISUAL: `index` is the ScansatMapType
        Projection,  ///< RECT / KAV-VII / POLAR: `index` is the ScansatProjection
        Resource,    ///< ORE (the report's first resource) on or off
        Colour,      ///< COLOUR on or off (SCANsat's grey scale)
        Overlay,     ///< TRACK / SITES / WAYPOINTS: `index` 0, 1, 2
        MapPoint,    ///< a press on the map: the point `lat`, `lon` becomes the zoom's focus
        Poi,         ///< a row of the list: `lat`, `lon` of its point
        Prev, Next,  ///< the previous / next point of interest in the list's order
        Vessel,      ///< the zoom follows the vessel
        Target,      ///< SET TARGET on the focus, or CLEAR TARGET when the focus is the target
        ZoomIn, ZoomOut,
        Pan,  ///< the zoom's centre moves by (`dx`, `dy`) quarter widths (dy -1 north)
    } kind = Tab;
    int index = 0;
    double lat = 0, lon = 0;
    int dx = 0, dy = 0;
};

class ScansatControl {
public:
    static constexpr int ZOOMS = 5;
    static constexpr double ZOOM_LEVELS[ZOOMS] = {5, 10, 20, 40, 80};
    static constexpr size_t TRACK_POINTS = 600;

    ScansatMapType type = ScansatMapType::Altimetry;
    ScansatProjection projection = ScansatProjection::Rect;
    bool colour = true, resource = false;
    bool track = true, sites = true, waypoints = true;

    enum class Focus { Poi, Vessel, Point };
    Focus focus = Focus::Poi;

    /// Press on the scene; `r` is the report shown (null: none yet). Returns the command to send for SET / CLEAR
    /// TARGET (Command::ScansatAction's text), empty otherwise.
    std::string apply(const ScansatHit& hit, const ScansatReport* r, double radius = 0);

    /// The zoom's focus and centre on the report's body: the point of interest (the first in the list until one is
    /// picked), the vessel or the picked point, then the pan. Nothing without a report or anything to focus on.
    struct Centre {
        double lat = 0, lon = 0;  ///< the zoom's centre (focus plus pan)
        double focus_lat = 0, focus_lon = 0;
        std::string name;  ///< "CRATER PYRAMID", "SURVEY ONE", "12.6 N  64.2 W"
        std::string locked;  ///< "POINT OF INTEREST", "VESSEL", "MAP POINT"
        bool target = false;  ///< the focus is SCANsat's landing target
    };
    std::optional<Centre> centre(const ScansatReport* r, double radius = 0) const;
    double zoom() const { return ZOOM_LEVELS[zoom_]; }
    int zoom_step() const { return zoom_; }

    /// What to read while the scene is `shown`: the main map (`map_w` x `map_h` pixels), the zoom inset (`zoom_w` x
    /// `zoom_h`) and the focus's site readout. The vessel's centre is held on a grid of a sixteenth of the zoom's
    /// width, so a moving vessel asks SCANsat for a new inset only now and then.
    ScansatWants wants(const ScansatReport* r, bool shown, int map_w = 720, int map_h = 360, int zoom_w = 480,
                       int zoom_h = 240) const;

    /// Remember where the vessel was (TRACK): a point when it moved a quarter degree, cleared on another body.
    void note(const ScansatReport& r);
    const std::vector<std::pair<double, double>>& track_points() const { return track_; }

    /// The resource ORE stands for: the report's first one ("" when it lists none).
    static std::string resource_name(const ScansatReport* r);
    /// The coverage that the map's type shows, percent (NaN when unknown).
    double type_coverage(const ScansatReport& r) const;

    /// Everything the scene's lamps show, as one string (the touch sheet repaints when it changes).
    std::string key() const;

    /// Note the plugin's answer to a SCANsat command (Snapshot::scansat_reply): a new one (its seq) is shown for
    /// a few seconds.
    void hear(const std::optional<ScansatReply>& reply, double now);
    /// The answer heard within the last `seconds`, else nothing.
    std::optional<ScansatReply> answer(double now, double seconds = 6) const;

private:
    int zoom_ = 2;  ///< 20X
    std::optional<std::pair<double, double>> poi_;    ///< the picked point of interest
    std::optional<std::pair<double, double>> point_;  ///< the picked map point
    double pan_lat_ = 0, pan_lon_ = 0;
    std::string track_body_;
    std::vector<std::pair<double, double>> track_;  ///< (lat, lon), oldest first
    std::optional<ScansatReply> heard_;
    double heard_at_ = -1e9;
};

}  // namespace ksphmi
