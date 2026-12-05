#include "docking.hpp"

#include <algorithm>
#include <cmath>

namespace ksphmi {
namespace {

constexpr double DEG = 180.0 / PI;

bool finite(const Vec3& v) { return v.finite(); }
double length(const Vec3& v) { return std::sqrt(dot(v, v)); }

}  // namespace

double docking_speed_limit(double distance) {
    if (!std::isfinite(distance)) return 0.2;
    return std::min(5.0, std::max(0.2, distance / 10));
}

double docking_scale(double offset) {
    const double want = std::isfinite(offset) ? std::fabs(offset) * 1.15 : 0;
    if (want <= .5) return .5;
    for (double decade = 1; decade < 1e9; decade *= 10)
        for (double step : {1.0, 2.0, 5.0})
            if (step * decade >= want) return step * decade;
    return 1e9;
}

std::optional<DockingSolution> solve_docking(const Docking& d) {
    if (!d.geometry || !finite(d.position) || !finite(d.velocity)) return std::nullopt;
    DockingSolution s;
    const Vec3& p = d.position;
    const Vec3& v = d.velocity;
    s.distance = length(p);
    s.axial = p.y;
    s.x = p.x, s.y = -p.z;  // on screen: right is +x, up is -z (z points out of the port's bottom)
    s.closure = s.distance > 1e-6 ? -dot(p, v) / s.distance : -v.y;
    s.vx = v.x, s.vy = -v.z;
    if (d.facing && finite(*d.facing)) {
        if (const auto f = unit(*d.facing)) {
            // Head on, the target port faces straight back at us: its axis reversed is our +y.
            const Vec3 a = -*f;
            s.yaw = std::atan2(a.x, a.y) * DEG;
            s.pitch = std::atan2(-a.z, a.y) * DEG;
            // Where the own port sits relative to the target port's axis (the approach cone).
            const Vec3 q = -p;
            const double along = dot(q, *f);
            const double off = length(q - *f * along);
            s.cone = std::atan2(off, along) * DEG;
            s.off_axis = off;
            s.aligned = std::fabs(*s.yaw) < DOCKING_ALIGN_DEGREES && std::fabs(*s.pitch) < DOCKING_ALIGN_DEGREES;
            s.on_axis = along > 0 && (*s.cone < DOCKING_CONE_DEGREES || off < DOCKING_AXIS_METRES);
        }
    }
    if (d.bottom && finite(*d.bottom) && s.yaw) {
        // The target port's top (-z) seen along our axis, against ours (0, 0, -1): positive when it lies to the right.
        const Vec3 up = -*d.bottom;
        if (std::hypot(up.x, up.z) > 1e-6) s.roll = std::atan2(up.x, -up.z) * DEG;
    }
    s.speed_limit = docking_speed_limit(s.distance);
    s.too_fast = s.closure > s.speed_limit;
    for (double value : {s.distance, s.closure, s.vx, s.vy})
        if (!std::isfinite(value)) return std::nullopt;
    return s;
}

Docking demo_docking(double t, double cycle) {
    // An approach clock: 135 s closing from 60 m, then docked; the loop starts 50 s in, mid approach.
    const double approach = std::max(10.0, cycle * .9);
    double tau = std::fmod(t + cycle / 3, cycle);
    if (tau < 0) tau += cycle;
    Docking d;
    d.own_name = "Clamp-O-Tron Docking Port";
    d.own_controlling = true;
    d.own_ports = 2;
    d.target = Docking::Target::Port;
    d.target_name = "Clamp-O-Tron Docking Port";
    d.target_vessel = "Demo Station";
    if (tau >= approach) {
        d.own_state = "docked", d.target_state = "docked";
        d.docked_to = d.target_name;
        return d;
    }
    d.own_state = "ready", d.target_state = "ready";
    auto position = [&](double k) {
        const double s = std::max(0.0, 1 - k / approach);
        const double lateral = std::pow(s, 1.4);
        return Vec3{2.4 * lateral * std::cos(.09 * k), 60 * std::pow(s, 1.6),
                    -(1.5 * lateral * std::sin(.07 * k) + .3 * s)};
    };
    const double h = .05;
    d.geometry = true;
    d.position = position(tau);
    d.velocity = (position(tau + h) - position(tau - h)) * (1 / (2 * h));
    const double s = 1 - tau / approach;
    const double yaw = 7 * s * std::cos(.05 * tau) / DEG, pitch = -5 * s * std::sin(.06 * tau + .5) / DEG;
    const double roll = 25 * std::pow(s, 1.2) / DEG;
    d.facing = Vec3{-std::sin(yaw) * std::cos(pitch), -std::cos(yaw) * std::cos(pitch), std::sin(pitch)};
    d.bottom = Vec3{-std::sin(roll), 0, std::cos(roll)};
    return d;
}

}  // namespace ksphmi
