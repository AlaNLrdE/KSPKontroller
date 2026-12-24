// The MAP VIEW flight scene's data and camera (user, 2026-12-04): what KSP's map view shows, from KSPSerialIO.Hmi's
// KSPHMIFlight.MapView (format v1, docs/hmi.rst "MAP VIEW scene"; the shared fixture tests/data/map_view_v1.txt):
// bodies with their orbits, rotation and texture mapping, the active vessel's patched conics and flight plan in
// KSP's colours, maneuver nodes, the target, other vessels and KSP's map camera. Every vector is in KSP's inertial
// frame (right-handed, z north). The HMI propagates every conic itself between reports, so motion stays smooth at
// the frame rate. With an older plugin, map_from_snapshot() builds a reduced report from what kRPC gives.
// MapControl is the HMI's own camera: FOLLOW GAME (KSP's PlanetariumCamera, smoothed) or FREE (orbit the focus
// with drag / wheel / pinch). Pure logic (no SDL).
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "vec.hpp"

namespace ksphmi {

struct Snapshot;

/// An RGB colour of the report (KSP's orbit and patch colours).
struct MapRgb {
    uint8_t r = 255, g = 255, b = 255;
    bool operator==(const MapRgb& o) const { return r == o.r && g == o.g && b == o.b; }
};

/// A KSP Orbit in the inertial frame: elements, and the plane (p towards periapsis, q 90 degrees ahead).
struct MapOrbit {
    std::string body;  ///< reference body
    double sma = 0, ecc = 0, inc = 0, lan = 0, argpe = 0;  ///< metres (negative: hyperbolic), degrees
    double mna = 0, epoch = 0;                             ///< mean anomaly (rad) at epoch (UT)
    Vec3 p{1, 0, 0}, q{0, 1, 0};
    bool usable() const;
    /// Semi-latus rectum (positive for every conic).
    double semi_latus() const { return sma * (1 - ecc * ecc); }
    double periapsis() const { return semi_latus() / (1 + ecc); }
    /// Apoapsis radius; nothing for an open conic.
    std::optional<double> apoapsis() const;
    std::optional<double> period(double mu) const;
    /// True anomaly at `ut` around a body of `mu`; nothing past an open conic's asymptote or without a usable orbit.
    std::optional<double> anomaly_at(double mu, double ut) const;
    /// Position relative to the body at true anomaly `nu`; nothing where an open conic does not reach.
    std::optional<Vec3> at(double nu) const;
    std::optional<Vec3> position(double mu, double ut) const;
    /// The first UT at or after `after` when it passes true anomaly `nu` (open conics: the only one, if after).
    std::optional<double> time_of(double mu, double nu, double after) const;
    /// A conic from a state vector at `ut` (the kRPC fallback, tests).
    static std::optional<MapOrbit> from_state(const std::string& body, double mu, const Vec3& r, const Vec3& v, double ut);
};

struct MapBody {
    std::string name, parent;  ///< parent "" for the Sun
    double radius = 0, mu = 0, soi = 0, atmosphere = 0;
    MapRgb color;
    double spin = 0;           ///< rad/s eastwards
    Vec3 north{0, 0, 1}, lon0{1, 0, 0}, lon90{0, 1, 0};  ///< at the report's UT
    std::optional<double> u0, u90;                        ///< texture u at longitude 0 / 90
    Vec3 pos;                  ///< relative to the Sun at the report's UT
    bool orbit_shown = false;
    /// KSP's OrbitRendererBase lower/upperCamVsSmaRatio: the orbit line shows only while the camera's distance
    /// from its pivot over |sma| lies between them (the report's fade=, else KSP's defaults).
    double fade_lower = .03, fade_upper = 25;
    std::optional<MapOrbit> orbit;
    int parent_index = -1;     ///< index in MapReport::bodies (parse fills it)
    /// The surface direction of (latitude, longitude) in radians, `dt` seconds after the report.
    Vec3 surface(double lat, double lon, double dt) const;
    /// The directions of longitude 0 and 90 on the equator `dt` seconds after the report (turned with the body):
    /// surface(lat, lon) = (a cos lon + b sin lon) cos lat + north sin lat.
    void axes(double dt, Vec3* a, Vec3* b) const;
};

struct MapVessel {
    std::string name, type, situation, body;
    bool active = false, target = false, shown = true, orbit_shown = false, fixed = false;
    double fade_lower = .03, fade_upper = 25;  ///< as MapBody's
    MapRgb color;
    Vec3 pos;  ///< relative to its body at the report's UT
    std::optional<MapOrbit> orbit;
};

/// A map marker fixed to a body (plugin 0.19.23.0, `site` lines): a launch site, the runway, KSC or a contract /
/// custom waypoint, at latitude / longitude (degrees) and altitude above the radius (m).
struct MapSite {
    std::string kind = "waypoint", icon, name, body;  ///< kind: launch_site, runway, ksc, waypoint; icon: the waypoint id
    double lat = 0, lon = 0, alt = 0;
    MapRgb color{255, 255, 255};
    bool shown = true, surface = true;
};

struct MapPatch {
    bool plan = false;  ///< after a maneuver node
    int index = 0;
    double start = 0;
    std::optional<double> end, approach;
    std::string from = "initial", to = "final";
    MapRgb color;
    bool dashed = false;
    MapOrbit orbit;
    /// When KSP draws this patch's reference body (its ghost) for a patch drawn RELATIVE to the body's parent: at
    /// the patch's periapsis (PatchRendering UTcb = UTpe, Trajectory.GetRefBodyPosRelative), the periapsis before
    /// the end for a closed patch that is not FINAL and reaches its next one only after it; the start when there is
    /// none (an unusable orbit). Not the sphere-of-influence entry: the ghost sits where the flyby bends round it.
    double ghost_ut(double mu) const;
};

struct MapNode {
    int index = 0;
    double ut = 0;
    Vec3 dv;  ///< prograde, normal, radial (m/s)
    double magnitude() const { return std::sqrt(dot(dv, dv)); }
};

/// KSP's map camera (PlanetariumCamera) as the plugin reads it.
struct MapCamera {
    std::string focus, kind = "other";
    bool map = false;  ///< the game shows its map view now
    /// Outside the map (map = 0): eye, forward and up are the framing KSP's map view would open with now
    /// (framing=map, plugin 0.19.16.0); an older plugin sends the flight camera's there instead.
    bool framing = false;
    double fov = 60, distance = 0, heading = 0, pitch = 0;
    Vec3 pivot;        ///< relative to the Sun
    Vec3 eye;          ///< relative to the pivot
    Vec3 forward{1, 0, 0}, up{0, 0, 1};
};

struct MapReport {
    uint32_t rev = 0;
    double ut = 0, warp = 1;
    bool paused = false;
    std::string scene, sun;
    int filter = -1;
    double build_ms = 0;
    std::vector<MapRgb> patch_colors, target_colors;
    std::optional<MapCamera> camera;
    std::vector<MapBody> bodies;
    std::vector<MapVessel> vessels;
    std::vector<MapSite> sites;  ///< launch sites, KSC, waypoints (empty with a plugin before 0.19.23.0)
    std::vector<MapPatch> patches;
    std::vector<MapNode> nodes;
    std::string target_kind, target_name;
    /// "plugin" (KSPHMIFlight.MapView) or "krpc" (map_from_snapshot: the current orbit, moons, node and target only).
    std::string source = "plugin";
    /// Unit vector towards the Sun when the Sun is not among the bodies (the kRPC fallback); lights the spheres.
    std::optional<Vec3> sun_direction;

    const MapBody* body(const std::string& name) const;
    int body_index(const std::string& name) const;
    const MapVessel* active() const;
    const MapVessel* target_vessel() const;
    /// A body's position relative to the Sun at `ut` (its orbit and its parents' propagated; the reported one when
    /// it has no orbit).
    Vec3 body_position(int index, double ut) const;
    Vec3 body_position(const std::string& name, double ut) const;
    /// A vessel's position relative to the Sun at `ut` (orbit propagated, or turning with its body when fixed).
    Vec3 vessel_position(const MapVessel& v, double ut) const;
    /// A site's position relative to the Sun at `ut` (turning with its body); nothing when its body is unknown.
    std::optional<Vec3> site_position(const MapSite& x, double ut) const;
};

/// KSPHMIFlight.MapView text, format v1; nothing (with `why`) when it is not v1 or a line is malformed.
std::optional<MapReport> parse_map_report(const std::string& text, std::string* why = nullptr);
/// KSPHMIFlight.MapCamera text ("v=1 ut=UT" then a camera line, or camera=-); `ut` receives the time.
std::optional<MapCamera> parse_map_camera(const std::string& text, double* ut = nullptr);
/// "RRGGBB" to a colour (white when malformed).
MapRgb map_rgb(const std::string& hex);

/// What an older plugin leaves (no KSPHMIFlight.MapView): the current body (and the Sun's direction), its moons,
/// the vessel's orbit, the maneuver node's orbit and the target, from the kRPC snapshot, converted from kRPC's
/// left-handed body frame (y north). source = "krpc". Empty bodies when the snapshot has no orbit.
MapReport map_from_snapshot(const Snapshot& s);

/// The shared fixture (tests/data/map_view_v1.txt, embedded in mapview_fixture.cpp): the --demo map.
std::string_view demo_map_text();
std::shared_ptr<const MapReport> demo_map_report();
/// Replace the --demo map with this report text (--map-report FILE: a saved KSPHMIFlight.MapView, screenshots);
/// false (the fixture kept) when it does not parse, with `why`.
bool set_demo_map_text(const std::string& text, std::string* why = nullptr);

/// A camera pose: eye position (relative to the Sun), unit forward and up, vertical field of view.
struct MapPose {
    Vec3 eye, forward{1, 0, 0}, up{0, 0, 1};
    double fov = 60;  ///< degrees
    Vec3 pivot;       ///< what it orbits
};

/// The HMI's camera: FOLLOW GAME mirrors KSP's map camera (smoothed between samples), FREE orbits the chosen focus
/// at the user's yaw, pitch and distance. Dragging in FOLLOW GAME takes over from the game's view (FREE).
class MapControl {
public:
    enum class Mode { Follow, Free };
    enum class Focus { Vessel, Body, Target };
    static constexpr double DEFAULT_PITCH = 0.61;  ///< 35 degrees above the equator, like KSP's map on entry
    /// Metres per scaled-space unit in the stock game (ScaledSpace.ScaleFactor): MapCamera::distance's unit.
    static constexpr double STOCK_SCALED_SPACE = 6000;
    Mode mode() const { return mode_; }
    Focus focus() const { return focus_; }
    void toggle_mode();
    void set_mode(Mode m);
    void next_focus();
    /// Rotate by a drag of (dx, dy) pixels on a view `height` pixels tall: a full height turns 180 degrees.
    void drag(double dx, double dy, double height);
    /// Zoom by `factor` (> 1 closer); a wheel notch is 1.15.
    void zoom(double factor);
    /// Forget the user's angles and distance (the next pose fits the focus again).
    void reset();
    /// FREE at these angles (radians) around `focus`; `distance` <= 0 fits the focus (--map-camera, tests).
    void set_free(double yaw, double pitch, double distance, Focus focus);
    /// "follow" or "free[,YAW,PITCH[,DISTANCE_KM[,vessel|body|target]]]" (degrees); false when malformed.
    bool configure(const std::string& spec);
    double yaw() const { return yaw_; }
    double pitch() const { return pitch_; }
    /// The distance of the FREE camera, 0 until the first pose fitted it.
    double distance() const { return distance_; }
    /// The focus point at `t` (relative to the Sun) and its name.
    std::pair<Vec3, std::string> focus_point(const MapReport& r, double t) const;
    /// The pose to draw at monotonic `now` and game time `t`. `game` is KSP's camera (null: none): FOLLOW GAME uses
    /// it moved with its pivot, FREE falls back to it never. Smoothing uses `now`; call once per frame.
    MapPose pose(const MapReport& r, double t, const MapCamera* game, double now);
    /// Whether the last pose followed KSP's camera.
    bool following() const { return following_; }

private:
    Mode mode_ = Mode::Follow;
    Focus focus_ = Focus::Vessel;
    double yaw_ = -1.0, pitch_ = DEFAULT_PITCH, distance_ = 0;
    bool fitted_ = false, following_ = false;
    std::string fitted_for_;
    MapPose last_;
    bool have_last_ = false;
    double last_now_ = 0;
    void take_over();
};

/// The default FREE distance for focus `name` at `t`: the vessel's current patch (up to its sphere of influence)
/// or the body and its moons fill about 80 % of the view.
double map_fit_distance(const MapReport& r, const std::string& focus_kind, const Vec3& focus, double t, double fov_deg);

/// The colour MAP VIEW draws a body in while it has no colour map (no look from the game yet, user 2026-12-05: the
/// Mun was black on the black sky): the game's map colour `c`, else (black, unknown) the look's `average` when
/// given, else a moon grey; lifted to a luminance of at least 90 / 255, hue kept, so it never vanishes. A real look
/// arriving later replaces it (the texture cache is keyed by the look's hash).
MapRgb visible_body_color(const MapRgb& c, const uint8_t* average = nullptr);

/// Where a cluster pin (its tip at `tip`, box `w` x `h` above the tip) goes so it leaves the centre of the focused
/// body's disc (`centre`, screen radius `radius`) clear (user 2026-12-05, "MUN ·5" over the Mun): unchanged when its
/// box keeps out of the protected circle (the disc up to 4 units, `u` pixels each, plus a margin); else lifted
/// straight up until the box sits above that circle, or put below it when `top` (the view's top edge) leaves no room.
Point2 pin_clear_of_disc(Point2 tip, double w, double h, Point2 centre, double radius, double u, double top);

/// Perspective projection of a pose onto a w x h view (origin top left): nothing behind the near plane.
struct MapProjector {
    Vec3 eye, forward, up, right;
    double f = 1, cx = 0, cy = 0, near_plane = 1;
    MapProjector(const MapPose& pose, double w, double h, double x0 = 0, double y0 = 0);
    /// Screen point of `p` (relative to the Sun) and its depth along the view axis.
    std::optional<Point2> project(const Vec3& p, double* depth = nullptr) const;
    /// Screen radius of a sphere of `radius` at `center` (0 when the eye is inside it or it is behind).
    double sphere_radius(const Vec3& center, double radius) const;
    /// True when the sphere hides `p` from the eye.
    bool hidden_by(const Vec3& p, const Vec3& center, double radius) const;
};

}  // namespace ksphmi
