// Telemetry data model (ports of the dataclasses in navigation.py, systems.py, orbitview.py and telemetry.py).
// Distances in metres, speeds in m/s, times in seconds, angles as documented per field.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bodylooks.hpp"
#include "descent.hpp"
#include "docking.hpp"
#include "gameart.hpp"
#include "contracts.hpp"
#include "mechjeb.hpp"
#include "mapview.hpp"
#include "scansat.hpp"
#include "shipreport.hpp"
#include "vec.hpp"
#include "vesselmodel.hpp"
#include "vesselview.hpp"
#include "vesselwire.hpp"

namespace ksphmi {

// ------------------------------------------------------------------------------------------- navigation
struct TerrainSet;

struct Navigation {
    Quat rotation{0, 0, 0, 1};
    double pitch = 0, heading = 0, roll = 0;
    std::string speed_mode = "orbit";
    std::optional<double> speed;
    std::optional<Vec3> prograde, normal, radial, target, maneuver;
    bool sas = false;
    std::string sas_mode = "stability_assist";
    bool rcs = false;
    double throttle = 0, g_force = 0;
    std::optional<double> node_dv, node_remaining, node_time, burn_seconds;
    /// A kerbal on EVA: there is no SAS, RCS, throttle or maneuver node to show (the sas, rcs and throttle values
    /// above mean nothing), and the attitude is the kerbal's facing, head up (KrpcSource re-bases kRPC's).
    bool eva = false;
    /// The vessel's mass (kg) and the full-throttle thrust of its running engines here and now (N), kRPC; empty
    /// for a kerbal or when the source has none.
    std::optional<double> mass, thrust;
};

// ------------------------------------------------------------------------------------------- systems
inline const std::array<const char*, 6> RESOURCE_NAMES = {"ElectricCharge", "LiquidFuel", "Oxidizer",
                                                          "MonoPropellant", "SolidFuel",  "XenonGas"};
inline const std::array<const char*, 6> RESOURCE_LABELS = {"ELECTRICITY", "LIQUID FUEL", "OXIDIZER",
                                                           "MONOPROPELLANT", "SOLID FUEL", "XENON GAS"};

/// Vessel total in KSP units. 0 capacity = not installed, 0 amount = empty, missing = unknown.
struct Resource {
    std::string name;
    std::optional<double> amount, capacity;
    std::optional<double> fraction() const {
        if (!amount || !capacity || *capacity <= 0) return std::nullopt;
        if (!std::isfinite(*amount) || !std::isfinite(*capacity)) return std::nullopt;
        return std::max(0.0, std::min(1.0, *amount / *capacity));
    }
};

struct Stage {
    Stage() = default;
    Stage(int n, std::optional<int> p = {}, std::optional<double> dv = {}) : number(n), parts(p), delta_v(dv) {}
    int number = 0;
    std::optional<int> parts;
    std::optional<double> delta_v;
    // Burn performance (kRPC; KSP 2 Redux sends none of it).
    std::optional<double> twr;         ///< in the current gravity and atmosphere
    std::optional<double> burn_time;   ///< seconds
    std::optional<double> thrust;      ///< N
    std::optional<double> isp;         ///< s
    std::optional<double> start_mass;  ///< kg
    std::optional<double> end_mass;    ///< kg, when this stage's propellant is spent
};

/// Vessel totals and the read-only activation-stage queue.
struct Systems {
    /// Resource totals by the game's own names, only those the vessel has (KSP 2 Redux, and a kerbal on EVA:
    /// its jetpack's EVA Propellant); false = the six KSP 1 slots.
    bool native_resources = false;
    std::optional<int> current_stage;
    std::vector<Resource> resources;
    std::vector<Stage> stages;
};

/// The kerbal on EVA (the VESSEL panel's kerbal card): its name is the vessel's.
struct Kerbal {
    std::string trait;         ///< "Pilot", "Engineer", "Scientist", "Tourist"...; "" = unknown
    std::optional<int> level;  ///< experience level 0..5 (from kRPC's experience points); empty = unknown
};

/// KSP's experience level for experience points: 2, 8, 16, 32 and 64 points reach levels 1 to 5.
inline std::optional<int> experience_level(double points) {
    if (!std::isfinite(points) || points < 0) return std::nullopt;
    int level = 0;
    for (double need : {2.0, 8.0, 16.0, 32.0, 64.0})
        if (points >= need) ++level;
    return level;
}

// ------------------------------------------------------------------------------------------- cockpit panel
/// The switches of the cockpit panel scene, in its order.
enum class CockpitSwitch { ReactionWheels, Gear, Lights, Brakes, SolarPanels, Antennas, Radiators, CargoBays, Intakes };
constexpr int COCKPIT_SWITCHES = 9;

/// One switch as the game reports it. `on` empty = unknown; `fitted` false = the vessel has no such part (shown
/// grey, never as OFF), empty = unknown.
struct SwitchState {
    std::optional<bool> on, fitted;
};

/// ParachuteState values (kRPC): a bit per state any parachute is in.
enum ChuteState { CHUTE_STOWED, CHUTE_ARMED, CHUTE_SEMI_DEPLOYED, CHUTE_DEPLOYED, CHUTE_CUT, CHUTE_STATES };

/// What only the cockpit panel scene shows, read over kRPC while that scene is visible (telemetry.cpp
/// CockpitStreams). Every value is optional: a failing stream blanks its control, never the panel.
struct Cockpit {
    std::array<SwitchState, COCKPIT_SWITCHES> switches{};
    std::array<std::optional<bool>, 10> groups{};  ///< custom action groups 1-10 ([9] = group 10)
    std::optional<bool> abort, stage_lock;
    std::optional<int> chutes;           ///< parachute parts; 0 = none fitted
    unsigned chute_states = 0;           ///< bit (1 << ChuteState) per state of any parachute
    std::optional<int> chute_safety;     ///< worst kRPC ParachuteSafeState of the stowed/armed ones (0 safe, 1 risky, 2 unsafe)
    /// Part titles the next stage activates, with their counts, in part order; empty with `next_known` = nothing.
    std::vector<std::pair<std::string, int>> next_stage;
    bool next_known = false;
    std::optional<double> warp_rate;  ///< current time warp multiplier (1 = real time)
    const SwitchState& at(CockpitSwitch s) const { return switches[static_cast<size_t>(s)]; }
    SwitchState& at(CockpitSwitch s) { return switches[static_cast<size_t>(s)]; }
};

// ------------------------------------------------------------------------------------------- MechJeb scene
/// The plugin's reply to the last MechJebSet / MechJebAction the HMI sent ("ok", "unknown key", "read only",
/// "invalid value", "unavailable" or a kRPC error); `seq` grows with every reply.
struct MechJebReply {
    uint32_t seq = 0;
    std::string target;  ///< the key or action it answers
    std::string reply;
};

/// The plugin's reply to the last SCANsat action the HMI sent (KSPHMIFlight.ScansatAction: "ok", "off" while the
/// plugin's HmiScansatTarget setting is 0, "unavailable", "invalid" or a kRPC error); `seq` grows with every reply.
struct ScansatReply {
    uint32_t seq = 0;
    std::string command;
    std::string reply;
};

/// KSPSerialIO's reply to the last facility command (Command::GoFacility, UDP 50002 "KSPHMI/1 GO"): status ok,
/// disabled, invalid, refused, busy, unsaved, failed, or no_reply (nothing came back); `seq` grows with every reply.
struct FacilityReply {
    uint32_t seq = 0;
    std::string target, status, reason;
};

// ------------------------------------------------------------------------------------------- orbit view
struct Axes {
    Vec3 x{1, 0, 0}, y{0, 0, 1};
};

/// Choose a fixed inertial view plane once per vessel/body, never from the eccentricity vector.
Axes view_axes(const Vec3& position, const Vec3& velocity);

struct Conic {
    double p = 0, eccentricity = 0;
    Vec3 peri_direction, transverse;
    double periapsis() const { return p / (1 + eccentricity); }
    std::optional<double> apoapsis() const {
        if (eccentricity < 1) return p / (1 - eccentricity);
        return std::nullopt;
    }
    std::optional<Vec3> position(double anomaly) const;
};

/// Measured position/velocity in the body's non-rotating frame, plus the fixed view axes.
struct OrbitState {
    Vec3 position, velocity;
    double mu = 0;
    Axes axes;
    Point2 project(const Vec3& v) const { return {dot(v, axes.x), dot(v, axes.y)}; }
    /// The marker is always the measured Cartesian position. Never reconstruct it from true anomaly:
    /// periapsis is ill-conditioned in circular orbits (RCS impulses flip it).
    Point2 vessel_point() const { return project(position); }
    std::optional<Conic> conic() const;
};

/// The orbit that results from the next maneuver node (kRPC Node.orbit), as the post-burn state at the node's UT
/// in the same body non-rotating frame as OrbitState, so it shares the view axes. Recomputed only when the node
/// changes (and every few seconds while it exists), never per frame; unchanged values stay bit-identical, which
/// keeps the display's dashed-line cache valid.
struct ManeuverOrbit {
    Vec3 position, velocity;  ///< post-burn state at the burn point
    double ut = 0;
    double soi = 0;  ///< sphere of influence radius of the body; <= 0 or non-finite = unbounded
    std::optional<Conic> conic(const OrbitState& frame) const {
        return OrbitState{position, velocity, frame.mu, frame.axes}.conic();
    }
};

/// Where a conic is drawn: the true-anomaly interval from `from` to `to` (radians, increasing = direction of
/// motion). `closed` when it is the whole ellipse inside `limit`.
struct ConicSpan {
    double from = 0, to = 0;
    bool closed = false;
};

/// The part of a conic to draw inside radius `limit` (<= 0 or non-finite = unbounded): the whole ellipse when its
/// apoapsis fits, otherwise from `start` (the burn point's true anomaly) forward to the limit or the asymptote,
/// as KSP draws a patch that leaves the sphere of influence. Nothing when `start` is already outside the limit.
std::optional<ConicSpan> conic_span(const Conic& conic, double start, double limit);

/// True anomaly of a position on a conic.
double anomaly_of(const Conic& conic, const Vec3& position);

/// Sample a span into projected points (metres in the view plane); a closed span returns an open list whose last
/// point equals the first.
std::vector<Point2> conic_track(const Conic& conic, const ConicSpan& span, const Axes& axes, int samples);

/// True when `anomaly` (any turn) lies inside the span.
bool span_contains(const ConicSpan& span, double anomaly);

/// `span` ended at the first point `end` (a sphere of influence entry) after `start` in the direction of motion. A
/// closed span becomes the open arc from `start` to `end`; an open one keeps its start and stops at `end` when that
/// comes first.
ConicSpan span_until(const Conic& conic, const ConicSpan& span, double start, const Vec3& end);

/// The target (SpaceCenter.TargetVessel or TargetBody) when it orbits the active vessel's body: its state now in the
/// same body non-rotating frame as OrbitState, so its conic shares the view axes. Read about once a second.
struct TargetOrbit {
    std::string name;
    bool body = false;    ///< a celestial body (drawn as a disc), else a vessel
    Vec3 position, velocity;
    double radius = 0;    ///< body equatorial radius; 0 for a vessel
    std::optional<Conic> conic(const OrbitState& frame) const {
        return OrbitState{position, velocity, frame.mu, frame.axes}.conic();
    }
};

/// A body orbiting the current one (a moon, or a planet around the Sun), for ORBIT's context: its state now in the
/// OrbitState frame, so its conic shares the view axes (it orbits with the frame's mu). Read every couple of seconds.
struct SystemBody {
    std::string name;
    double radius = 0, soi = 0;
    Vec3 position, velocity;
    std::optional<Conic> conic(const OrbitState& frame) const {
        return OrbitState{position, velocity, frame.mu, frame.axes}.conic();
    }
};

/// The numpad remote's counts (KSPHMIFlight.RemoteKeys, format v1), running since KSP started.
struct RemoteKeys {
    int steps = 0;                          ///< * presses minus / presses: flight scene forward / back
    std::optional<int> side, system, vessel;  ///< numpad 8 / 9 / 0 (empty: KSPSerialIO.Hmi 0.19.8.2, SceneSteps only)
    /// Numpad 1-5 choose the skin (0.19.9.0): the last one pressed (1 Classic .. 5 KSP2, 0 none yet) and how many
    /// such presses so far; empty from an older plugin.
    std::optional<int> skin, skins;
    /// Numpad 6 / 7 (0.19.14.0): the MAP VIEW scene's FOLLOW GAME / FREE toggle and focus step; empty from an older plugin.
    std::optional<int> map, focus;
    /// Numpad "." (0.19.15.0): the VESSEL drawing's REAL mode and back; empty from an older plugin.
    std::optional<int> real;
    /// Numpad Enter (0.19.17.0): the VESSEL 3D switch (Ctrl+7 outside MAP VIEW); empty from an older plugin.
    std::optional<int> view;
};

// ---- the Tracking Station (tracking.cpp draws it, FleetPoller reads it) ----
/// One vessel of the save, as kRPC lists every vessel without loading it.
struct FleetVessel {
    std::string name;
    std::string type;       ///< kRPC VesselType name ("relay", "ship", ...)
    std::string situation;  ///< kRPC VesselSituation name ("orbiting", "landed", ...)
    std::string body;       ///< the body it orbits (Kerbol for the Sun)
    double apoapsis = 0, periapsis = 0;  ///< altitudes above that body's sea level, m
    double atmosphere = 0;               ///< that body's atmosphere depth, m (0 = none)
    int crew = 0;
    /// Still in flight with its periapsis inside the atmosphere or under the surface: it is coming down.
    bool decaying() const {
        const bool aloft = situation == "orbiting" || situation == "sub_orbital" || situation == "escaping";
        return aloft && (periapsis < 0 || (atmosphere > 0 && periapsis < atmosphere));
    }
};
/// A planet of the star (or a moon of a planet), for the Tracking Station map.
struct FleetBody {
    std::string name;
    std::string parent;          ///< "" for a planet
    double distance = 0;         ///< from its parent, m (planets: from Kerbol)
    double angle = 0;            ///< its longitude around Kerbol in the ecliptic, radians (planets)
};
/// An active contract as kRPC's Contract class tells it (the VAB / SPH touch panel lists them): only what the game
/// answered, never a guessed value.
struct FleetContract {
    std::string title;
    std::optional<double> deadline;                    ///< UT it must be done by (Contract.DateDeadline; none when 0)
    std::optional<double> funds, reputation, science;  ///< completion rewards (0 is left out)
    std::string requirement;  ///< its first open, required parameter (ContractParameter.Title), "" when none
};
/// The space program, read in the Tracking Station every few seconds.
struct Fleet {
    double ut = 0;
    std::optional<double> funds, science, reputation;  ///< career only (science: career and science modes)
    std::optional<int> contracts;                      ///< active contracts (career)
    std::vector<std::string> contract_titles;          ///< their titles (kRPC Contract.Title), when the game answers
    std::vector<FleetContract> contract_list;          ///< the same contracts with their details, when the game answers
    std::vector<FleetVessel> vessels;                  ///< as KSP lists them
    std::vector<FleetBody> bodies;                     ///< Kerbol's planets nearest first, then their moons
    /// The planet a body belongs to: itself for a planet, its parent for a moon; "" for Kerbol or an unknown name.
    std::string planet_of(const std::string& body) const {
        for (const FleetBody& b : bodies)
            if (b.name == body) return b.parent.empty() ? b.name : b.parent;
        return "";
    }
};

// ---- orbit arithmetic for ORBIT's markers (orbitview.cpp) ----
/// Mean motion (rad/s) of a conic around `mu`: elliptic n = sqrt(mu / a^3), open n = sqrt(mu / -a^3).
std::optional<double> mean_motion(const Conic& c, double mu);
/// The true anomaly `dt` seconds after true anomaly `from` (dt may be negative); nothing past an open conic's
/// asymptote or without a usable conic.
std::optional<double> anomaly_after(const Conic& c, double mu, double from, double dt);
/// Seconds from true anomaly `from` forward to `to` (elliptic: within one period; open: negative when `to` is
/// behind).
std::optional<double> seconds_between(const Conic& c, double mu, double from, double to);
/// The inbound crossing of radius `r` (true anomaly, before periapsis); nothing when the conic never reaches it.
std::optional<double> inbound_anomaly(const Conic& c, double r);
/// Ascending / descending nodes of the orbit (r, v) relative to the plane of (target_r, target_v): the true
/// anomalies on `c` where it crosses that plane northward (AN) and southward (DN), and the relative inclination.
/// The vectors are in a kRPC (left-handed) frame; KSP 2 Redux's handedness is unverified, so ORBIT hides AN/DN there.
struct RelativeNodes {
    double an = 0, dn = 0, inclination = 0;  ///< radians
};
std::optional<RelativeNodes> relative_nodes(const Conic& c, const Vec3& r, const Vec3& v, const Vec3& target_r,
                                            const Vec3& target_v);
/// Phase angle from the vessel to the target, measured in the vessel's orbital plane in its direction of motion
/// (0..2 pi: how far ahead the target is).
std::optional<double> phase_angle(const Vec3& r, const Vec3& v, const Vec3& target_r);

/// KSP's two closest approach markers: where the vessel (on the post-maneuver orbit when a node exists) and the
/// target are at the time of closest approach (kRPC Orbit.NextClosestApproach), in the OrbitState frame.
struct ClosestApproach {
    double ut = 0;
    bool planned = false;  ///< on the post-maneuver orbit
    Vec3 vessel, target;
    double distance() const {
        Vec3 d = target - vessel;
        return std::sqrt(dot(d, d));
    }
};

/// A sphere of influence entry into a moon of the current body (Orbit.NextOrbit), on the current orbit or on the
/// post-maneuver orbit. As in KSP's map view, the patch is drawn around the moon's position at the entry time.
struct Encounter {
    std::string body;
    double radius = 0, mu = 0, soi = 0;
    double ut = 0;            ///< sphere of influence entry
    bool planned = false;     ///< on the post-maneuver orbit
    Vec3 center;              ///< the moon at `ut`, in the OrbitState frame
    Vec3 position, velocity;  ///< the vessel relative to the moon at `ut` (same axes)
    Vec3 entry() const { return center + position; }
    std::optional<Conic> conic() const;
    /// The arc inside the moon's sphere of influence: from the entry to the exit, or the whole ellipse once captured.
    std::optional<ConicSpan> span() const;
    /// Where the patch leaves the sphere of influence, relative to the moon; nothing when it stays inside.
    std::optional<Vec3> exit() const;
    /// Periapsis altitude above the moon's surface (negative: impact).
    std::optional<double> periapsis_altitude() const;
};

/// Cut a polyline into dashes of `dash` length separated by `gap`, measured along the line so the pattern keeps a
/// constant length on screen. Each dash is a short polyline. `phase` offsets the pattern start.
std::vector<std::vector<Point2>> dash_polyline(const std::vector<Point2>& points, double dash, double gap,
                                               double phase = 0);

// ------------------------------------------------------------------------------------------- snapshot
enum class State { Connecting, NoVessel, Flight };

/// One sample of the active vessel; immutable once published.
struct Snapshot {
    State state = State::Connecting;
    std::string detail;  ///< why we are not in FLIGHT, shown on the waiting screen
    std::string scene;   ///< KSPSerialIO scene context, empty if unavailable
    std::string server;  ///< current endpoint, including a server found after DHCP changes
    std::string skin;    ///< HMI look requested by the context reply (the simulator), "" = the [display] setting
    std::string game;    ///< "ksp1" (kRPC answered) or "ksp2" (KSP2 Redux UDP answered); "" before any game
    /// "" = the game; "SIMULATOR" while the Pi screen follows kspsim (sourceswitch.hpp): every skin shows a badge.
    std::string source_label;
    std::string vessel, situation, body;
    double body_radius = 0, atmosphere_depth = 0, ut = 0, altitude = 0;
    double apoapsis = 0, periapsis = 0, time_to_apoapsis = 0, time_to_periapsis = 0;
    double inclination = 0;  ///< degrees
    double eccentricity = 0, period = 0, semi_major_axis = 0;
    double true_anomaly = 0;  ///< radians, 0 at periapsis
    std::optional<double> warp_rate;  ///< time warp multiplier in flight (kRPC); empty when the source has none
    double orbital_speed = 0, surface_speed = 0, vertical_speed = 0;
    std::optional<Navigation> nav;
    std::optional<Systems> systems;
    std::optional<OrbitState> orbit_state;
    std::optional<ManeuverOrbit> maneuver_orbit;  ///< only with a node in the current sphere of influence
    std::optional<TargetOrbit> target_orbit;      ///< only when the target orbits the same body (KSP 1 kRPC)
    std::optional<ClosestApproach> approach;      ///< closest approach to that target
    std::vector<Encounter> encounters;            ///< moon SOI entries: current orbit and/or planned orbit
    std::vector<SystemBody> satellites;           ///< the current body's moons (planets around the Sun), kRPC
    std::optional<Vec3> sun_direction;            ///< unit vector to the Sun in the OrbitState frame (not around the Sun)
    std::string vessel_type;                      ///< kRPC VesselType name ("ship", "probe", ...); "" = unknown
    /// A kerbal on EVA: no staging, no vessel side view, no SAS / RCS / throttle / maneuver node (see Navigation::eva).
    bool eva() const { return vessel_type == "eva"; }
    /// On the ground (landed, splashed or on the launch pad), a ship or a kerbal: its "orbit" is a ballistic arc
    /// through the planet, so periapsis cautions and orbital countdowns mean nothing. Accepts kRPC's snake_case and
    /// KSP 2's PascalCase names.
    bool on_ground() const {
        std::string n;
        for (char ch : situation)
            if (ch != '_' && ch != '-' && ch != ' ') n += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return n == "landed" || n == "splashed" || n == "prelaunch";
    }
    std::optional<Kerbal> kerbal;
    /// In flight, the numpad remote (KSPSerialIO.Hmi NumpadRemoteKeys): KSP's running counts of the remote keys.
    /// The HMI acts on the change of each count between samples. Empty with an older plugin.
    std::optional<RemoteKeys> remote_keys;
    /// Flight and Tracking Station: the bodies' real looks (KSPHMIBodies), by game body name; null without the service.
    std::shared_ptr<const BodyLooks> body_looks;
    /// Flight only: detail looks of the bodies MAP VIEW draws large (KSPHMIBodies.DetailPart); null without them.
    std::shared_ptr<const BodyDetails> body_details;
    /// Flight only: reliefs (global height maps) of the bodies MAP VIEW draws large (KSPHMIBodies.Relief).
    std::shared_ptr<const BodyReliefs> body_reliefs;
    /// Flight only: the EVE cloud layers KSP's map view draws (KSPHMIBodies.Clouds); null without EVE data.
    std::shared_ptr<const CloudReport> body_clouds;
    /// Flight: the game's own icons (KSPHMIBodies.GameArt, plugin 0.19.23.0) for the KSP1 Stock skin; null without them.
    std::shared_ptr<const GameArt> game_art;
    /// Tracking Station only: the fleet and the program (FleetPoller); null elsewhere or when kRPC cannot list it.
    std::shared_ptr<const Fleet> fleet;                 ///< EVA only: the kerbal's trait and level (kRPC CrewMember)
    /// Flight only: KSPHMIFlight.Descent, asked for while the path may meet the ground (descent.hpp). `descent_known`:
    /// the plugin answered (a null report then means the path clears the ground); false with an older plugin or
    /// KSP 2, when the conic to sea level stands in. `descent_at`: monotonic seconds when it was read.
    std::shared_ptr<const DescentReport> descent;
    bool descent_known = false;
    double descent_at = 0;
    /// Flight only: the DESCENT ground map's terrain tiles (TerrainPoller, KSPHMIFlight.TerrainTile); null without.
    std::shared_ptr<const TerrainSet> terrain;
    /// VAB scene only: the editor ship report (KSPHMI kRPC service); null = unavailable, the static cards are shown.
    std::shared_ptr<const ShipReport> ship;
    /// VAB scene only: what the last edit did to the ship, for SHIP_CHANGE_SECONDS after it (ShipChangeTracker, set by
    /// Source::publish for every source); null otherwise. Drawn live over each skin's VAB screen (docs/hmi.rst "Change readout").
    std::shared_ptr<const ShipChange> ship_change;
    /// Flight only: the VESSEL panel's side view with fuel and heat (KSPHMIFlight); null = unavailable.
    std::shared_ptr<const VesselView> vessel_view;
    /// Flight only: the VESSEL wireframe with its live state (KSPHMIFlight.VesselWire, plugin 0.19.10.0 or newer);
    /// null = unavailable, then vessel_view (the older side view) is drawn instead.
    std::shared_ptr<const VesselWire> vessel_wire;
    /// Flight only: the real vessel in 3D (KSPHMIFlight.VesselModel, plugin 0.19.13.0 or newer), complete and for the
    /// same revision as vessel_wire when set; null = the wireframe is drawn.
    std::shared_ptr<const VesselModel> vessel_model;
    /// Flight only, while the cockpit panel scene is shown: switch states, parachutes, next stage (kRPC).
    std::optional<Cockpit> cockpit;
    /// Flight only, while the MechJeb scene is shown: KSPHMIFlight.MechJebReport (null = no data: an older plugin,
    /// the scene just opened, a kRPC error); `mechjeb_problem` says why.
    std::shared_ptr<const MechJebReport> mechjeb;
    std::string mechjeb_problem;
    /// Flight only (every flight scene, user 2026-12-04): KSPHMIFlight.Contracts (contracts.hpp; null = no data yet,
    /// an older plugin or a kRPC error); `contracts_problem` says why.
    std::shared_ptr<const ContractsReport> contracts;
    std::string contracts_problem;
    /// The newest contract events of this source (ContractWatcher::recent(), rising sequence numbers): the Display
    /// queues the ones it has not seen as popups. Null before the first.
    std::shared_ptr<const std::vector<ContractEvent>> contract_events;
    /// Flight only, while the MAP VIEW scene is shown: KSPHMIFlight.MapView (mapview.hpp; null = no data yet, an older
    /// plugin or a kRPC error, `map_problem` says why; the scene then draws map_from_snapshot()). `map_at`: monotonic
    /// seconds when that report arrived (the HMI propagates from its UT). `map_camera`: KSPHMIFlight.MapCamera,
    /// read every sample, newer than the report's camera; `map_camera_at` when it arrived.
    std::shared_ptr<const MapReport> map;
    std::string map_problem;
    double map_at = 0;
    std::optional<MapCamera> map_camera;
    double map_camera_at = 0;
    /// Flight only, while the DOCKING scene is shown (KSP 1 kRPC, docking.hpp): the own and target ports and the
    /// target in the own port's frame; empty = no data yet, `docking_problem` says why when kRPC refused it.
    std::optional<Docking> docking;
    std::string docking_problem;
    /// Flight only (KSP 1 kRPC, scansat.hpp): KSPHMIFlight.ScansatReport, read every few seconds in every flight scene
    /// and every second while the SCANSAT scene is shown (null = no data: an older plugin, a kRPC error; a report with
    /// status Missing = SCANsat is not installed, and the scene's tab is hidden); `scansat_problem` says why.
    std::shared_ptr<const ScansatReport> scansat;
    std::string scansat_problem;
    /// While the SCANSAT scene is shown: the last maps SCANsat drew for ScansatWants::map / zoom (kept while a newer
    /// one renders; null before the first), how far the one rendering is (0-1; -1 = none rendering) and why there is
    /// none (the plugin's "none" reason or a kRPC error).
    std::shared_ptr<const ScansatMap> scansat_map, scansat_zoom;
    double scansat_map_progress = -1, scansat_zoom_progress = -1;
    std::string scansat_map_problem;
    /// The readout of ScansatWants' site (empty = none asked or none yet).
    std::optional<ScansatSite> scansat_site;
    std::optional<ScansatReply> scansat_reply;
    std::optional<MechJebReply> mechjeb_reply;
    std::optional<FacilityReply> facility_reply;
    double received = 0;  ///< monotonic seconds when the sample was taken
    /// Connecting after this source had a game link (R-007): the header says LINK LOST in red rather than SEARCHING
    /// in amber. Set by Source::publish; a fresh source (start-up, a switch to the simulator) starts searching.
    bool link_lost = false;
};

/// True when a FLIGHT snapshot has not been refreshed for `limit` seconds (frozen game, stalled link).
inline bool stale(const Snapshot& s, double now, double limit = 3.0) {
    return s.state == State::Flight && now - s.received > limit;
}

/// Monotonic clock in seconds.
double monotonic();

}  // namespace ksphmi
