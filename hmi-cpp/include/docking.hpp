// The DOCKING flight scene's data and geometry (user, 2026-12-04): the concept of NavyFish's Docking Port Alignment
// Indicator (lateral offset crosshair, angular misalignment, roll, distance, closure speed, drift, approach cone),
// drawn in our own skins and computed here from what kRPC reports, read only.
//
// Frames: kRPC's DockingPort.ReferenceFrame of the vessel's own port (x to the port's right, y out of the port, z out
// of its bottom; the vessel's own ReferenceFrame, same axes, when it has no usable port). Everything the telemetry
// thread reads is the target expressed in that frame, so the screen never needs KSP's world axes. On screen, right is
// +x and up is -z (looking out of the port).
#pragma once

#include <optional>
#include <string>

#include "vec.hpp"

namespace ksphmi {

/// One sample of the docking geometry (Snapshot::docking, KSP 1 kRPC, read while the DOCKING scene shows).
struct Docking {
    /// What the game has targeted: nothing, a body, a docking port, or a vessel (then its nearest free port is used,
    /// `TargetKind::Vessel` when it has none: its centre of mass, without an axis to align with).
    enum class Target { None, Body, Port, VesselPort, Vessel };
    Target target = Target::None;
    std::string own_name;       ///< the own port's part title; "" when the vessel has no docking port
    bool own_controlling = false;  ///< the own port is the "control from here" part (else the first port facing the target)
    int own_ports = 0;          ///< docking ports on the vessel
    std::string own_state;      ///< kRPC DockingPortState: ready, docked, docking, undocking, shielded, moving ("" = no port)
    std::string docked_to;      ///< own port docked: the title of the part it holds
    std::string target_name;    ///< the target port's part title, or the vessel's / body's name
    std::string target_vessel;  ///< the vessel the target port belongs to
    std::string target_state;   ///< the target port's DockingPortState ("" for a vessel or a body)
    /// The target port (or the target vessel's centre of mass) relative to the own port, in the own port's frame.
    bool geometry = false;
    Vec3 position, velocity;
    std::optional<Vec3> facing;  ///< the target port's facing direction (its y axis) in the own frame
    std::optional<Vec3> bottom;  ///< the target port's z axis (out of its bottom) in the own frame: its roll
};

/// What the DOCKING scene shows, solved from one Docking sample.
struct DockingSolution {
    double distance = 0;   ///< port to port, m
    double axial = 0;      ///< along the own port's axis, m (negative: the target is behind the port)
    double x = 0, y = 0;   ///< lateral offset of the target on screen (right, up), m
    double closure = 0;    ///< range rate, m/s, positive while closing
    double vx = 0, vy = 0; ///< lateral drift of the target on screen (right, up), m/s
    /// Where to steer the own port to face the target port head on (degrees, right / up), and the roll that brings
    /// the two ports' tops together (degrees, positive: roll right). Empty for a vessel's centre of mass.
    std::optional<double> yaw, pitch, roll;
    /// The own port off the target port's axis: angle (degrees) and distance from that axis (m). Empty without an axis.
    std::optional<double> cone, off_axis;
    double speed_limit = 0;  ///< the highest safe closing speed at this distance
    bool aligned = false;    ///< facing within ALIGN_DEGREES
    bool on_axis = false;    ///< inside the approach cone (or within AXIS_METRES of the axis)
    bool too_fast = false;   ///< closing faster than speed_limit
};

constexpr double DOCKING_ALIGN_DEGREES = 2.0;   ///< "ALIGNED": pitch and yaw errors both under this
constexpr double DOCKING_CONE_DEGREES = 3.0;    ///< "ON AXIS": inside this cone around the target port's axis ...
constexpr double DOCKING_AXIS_METRES = 0.15;    ///< ... or this close to the axis (the last metres)
constexpr double DOCKING_ROLL_DEGREES = 5.0;    ///< roll is shown good under this

/// The highest safe closing speed at `distance` m: a tenth of the distance per second, between 0.2 and 5 m/s.
double docking_speed_limit(double distance);
/// The crosshair's full scale for a lateral offset of `offset` m: the smallest of 0.5, 1, 2, 5, 10, 20, 50 ... m that
/// holds it with a little room.
double docking_scale(double offset);
/// Solve one sample; nothing without geometry or with a non-finite value.
std::optional<DockingSolution> solve_docking(const Docking& d);

/// A synthetic approach for --demo, kspsim and the tests: a port 60 m ahead closing over 90 % of each `cycle`-second
/// loop with lateral offsets, pitch / yaw and roll errors that shrink, then docked; `t` seconds of the approach clock
/// (the loop starts a third of the way in, mid approach).
Docking demo_docking(double t, double cycle = 150);

}  // namespace ksphmi
