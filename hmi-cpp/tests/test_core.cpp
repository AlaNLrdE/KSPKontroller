// Pure-logic tests (formatting, attitude, orbit geometry, resources, scenes,
// discovery, config, kRPC client, reconnect). No display, no game.
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <cstring>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <random>
#include <thread>

#ifdef KSPHMI_HAVE_ZLIB
#include <zlib.h>
#endif

#include "bootstate.hpp"
#include "camerafeed.hpp"
#include "cautions.hpp"
#include "bodylooks.hpp"
#include "check.hpp"
#include "cockpitinput.hpp"
#include "descent.hpp"
#include "docking.hpp"
#include "config.hpp"
#include "contracts.hpp"
#include "endpoint.hpp"
#include "events.hpp"
#include "fake_krpc.hpp"
#include "gameart.hpp"
#include "sourceswitch.hpp"
#include "touchinput.hpp"
#include "dualscreen.hpp"
#include "fmt.hpp"
#include "gauges.hpp"
#include "keyboard.hpp"
#include "krpc.hpp"
#include "log.hpp"
#include "mechjeb.hpp"
#include "mechjebinput.hpp"
#include "model.hpp"
#include "navmath.hpp"
#include "net.hpp"
#include "netinfo.hpp"
#include "pb.hpp"
#include "resource_ui.hpp"
#include "scansat.hpp"
#include "scansatcontrol.hpp"
#include "scenes.hpp"
#include "shipreport.hpp"
#include "telemetry.hpp"
#include "terrain.hpp"
#include "fleet.hpp"
#include "vesselview.hpp"

using namespace ksphmi;

// ------------------------------------------------------------------------------------------- fmt
TEST(redact_addresses_hides_ipv4_and_host_names_only) {
    CHECK_EQ(redact_addresses("kRPC 192.168.1.20:50000"), std::string("kRPC (address hidden):50000"));
    CHECK_EQ(redact_addresses("This display: 10.0.0.3 (KspPi), also 172.16.4.1", {"ksppi"}),
             std::string("This display: (address hidden) ((address hidden)), also (address hidden)"));
    CHECK_EQ(redact_addresses("kRPC kspPC.local:50000", {"kspPC.local"}), std::string("kRPC (address hidden):50000"));
    // Versions, times and longer dotted runs are not addresses.
    CHECK_EQ(redact_addresses("build 0.19.32.0.1  T+ 00:21.7  1.2.3"), std::string("build 0.19.32.0.1  T+ 00:21.7  1.2.3"));
    CHECK_EQ(redact_addresses("v1234.1.1.1"), std::string("v1234.1.1.1"));
    CHECK_EQ(shown_address("10.0.0.3") == "10.0.0.3", !addresses_hidden());
}

TEST(format_distance) {
    CHECK_EQ(fmt::distance(950), "950 m");
    CHECK_EQ(fmt::distance(80000), "80.0 km");
    CHECK_EQ(fmt::distance(-12400), "-12.4 km");
    CHECK_EQ(fmt::distance(12400000), "12.40 Mm");
    CHECK_EQ(fmt::distance(NAN), "--");
    CHECK_EQ(fmt::distance(-0.3), "0 m");  // no "-0 m" flicker on the pad
    CHECK_EQ(fmt::distance(-40000040), "-40.00 Mm");
    CHECK_EQ(fmt::speed(-0.04), "0.0 m/s");
    CHECK_EQ(fmt::distance(2e10), "20.00 Gm");
    CHECK_EQ(fmt::speed(12345), "12.35 km/s");
}

TEST(format_odometer_changes_unit_instead_of_saturating) {
    auto reads = [](double m, const char* digits, const char* unit) {
        const fmt::Odometer o = fmt::odometer(m, 7);
        CHECK_EQ(o.digits, std::string(digits));
        CHECK_EQ(o.unit, std::string(unit));
    };
    reads(0, "0000000", "m");
    reads(-35, "0000000", "m");
    reads(75000, "0075000", "m");
    reads(9999999, "9999999", "m");
    reads(9999999.6, "0010000", "km");  // rounding to 10^7 m moves to km, never 8 digits
    reads(15000000, "0015000", "km");   // the reported bug: high Kerbin orbit, was pinned at 9999999 m
    reads(28874100, "0028874", "km");
    reads(2e9, "2000000", "km");
    reads(2e10, "0020000", "Mm");
    reads(1e30, "9999999", "Gm");       // only absurd values saturate
    reads(NAN, "-------", "m");
}

namespace events_test {
constexpr double EV_R = 600000, EV_MU = 3.5316e12, EV_TAU = 6.283185307179586;
// A Kerbin orbit from its apsides (altitudes) with the vessel at true anomaly nu (radians).
Snapshot orbit(double ap, double pe, double nu) {
    Snapshot s;
    s.state = State::Flight;
    s.body = "Kerbin";
    s.body_radius = EV_R;
    s.atmosphere_depth = 70000;
    s.ut = 1000;
    const double ra = EV_R + ap, rp = EV_R + pe;
    s.semi_major_axis = (ra + rp) / 2;
    s.eccentricity = (ra - rp) / (ra + rp);
    s.period = EV_TAU * std::sqrt(std::pow(s.semi_major_axis, 3) / EV_MU);
    s.apoapsis = ap;
    s.periapsis = pe;
    s.true_anomaly = nu;
    const double p = s.semi_major_axis * (1 - s.eccentricity * s.eccentricity);
    s.altitude = p / (1 + s.eccentricity * std::cos(nu)) - EV_R;
    return s;
}
// Independent check: radius after dt seconds by solving Kepler's equation (Newton) on the same ellipse.
double radius_after(const Snapshot& s, double dt) {
    const double e = s.eccentricity, nu = s.true_anomaly;
    const double E0 = 2 * std::atan2(std::sqrt(1 - e) * std::sin(nu / 2), std::sqrt(1 + e) * std::cos(nu / 2));
    const double M = E0 - e * std::sin(E0) + EV_TAU / s.period * dt;
    double E = M;
    for (int i = 0; i < 50; ++i) E -= (E - e * std::sin(E) - M) / (1 - e * std::cos(E));
    return s.semi_major_axis * (1 - e * std::cos(E));
}
const FlightEvent* find(const std::vector<FlightEvent>& list, const std::string& label) {
    for (const auto& e : list)
        if (e.label == label) return &e;
    return nullptr;
}
}  // namespace events_test

TEST(orbit_time_and_node_arithmetic) {
    const double mu = 3.5316e12;
    // Elliptic: 700 x 2000 km radius around Kerbin's mu, vessel at periapsis.
    OrbitState st;
    st.mu = mu;
    const double rp = 700000, ra = 2000000, a = (rp + ra) / 2;
    st.position = {rp, 0, 0};
    st.velocity = {0, 0, std::sqrt(mu * (2 / rp - 1 / a))};
    const auto c = st.conic();
    CHECK(c.has_value());
    const double period = 2 * PI * std::sqrt(a * a * a / mu);
    const auto half = anomaly_after(*c, mu, 0, period / 2);
    CHECK(half && std::fabs(std::fabs(*half) - PI) < 1e-6);  // apoapsis after half a period
    const auto t = seconds_between(*c, mu, 0, PI);
    CHECK(t && std::fabs(*t - period / 2) < 1e-3);
    const auto q = anomaly_after(*c, mu, 0, period * .2);
    CHECK(q && std::fabs(*seconds_between(*c, mu, 0, *q) - period * .2) < 1e-3);
    const auto back = anomaly_after(*c, mu, 0, -period * .1);  // negative time goes backwards
    CHECK(back && *back < 0);
    // Inbound crossing of 1000 km: radius matches and it lies before periapsis.
    const auto in = inbound_anomaly(*c, 1000000);
    CHECK(in && *in < 0 && std::fabs(std::sqrt(dot(*c->position(*in), *c->position(*in))) - 1000000) < 1e-3);
    CHECK(!inbound_anomaly(*c, 3000000));
    // Hyperbolic: time is monotonic and consistent with the inverse.
    OrbitState h = st;
    h.velocity = {0, 0, std::sqrt(2 * mu / rp) * 1.2};
    const auto hc = h.conic();
    CHECK(hc && hc->eccentricity > 1);
    const auto later = anomaly_after(*hc, mu, 0, 3600);
    CHECK(later && *later > 0 && std::fabs(*seconds_between(*hc, mu, 0, *later) - 3600) < 1e-3);
    // A target plane tilted 10 degrees about the x axis: nodes on +-x, vessel climbs through it at +x? check sign.
    const double inc = 10 * PI / 180;
    const Vec3 tr{0, 0, 1000000}, tv{-1000 * std::cos(inc), -1000 * std::sin(inc), 0};
    const auto nodes = relative_nodes(*c, st.position, st.velocity, tr, tv);
    CHECK(nodes && std::fabs(nodes->inclination - inc) < 1e-9);
    CHECK(std::fabs(std::fabs(nodes->an - nodes->dn) - PI) < 1e-9);
    // kRPC frames are left-handed: r x v computed here is minus the physical normal, so at the AN the vessel moves
    // to the negative side of the computed target normal (physically: north of the target plane).
    const auto n2 = unit(cross(tr, tv));
    const auto ahead = anomaly_after(*c, mu, nodes->an, 1);
    CHECK(ahead && dot(*n2, *c->position(*ahead)) < 0);
    CHECK(!relative_nodes(*c, st.position, st.velocity, st.position * 2.0, st.velocity));  // coplanar
    // Phase: a target 90 degrees ahead in the direction of motion.
    const auto phase = phase_angle(st.position, st.velocity, Vec3{0, 0, 1500000});
    CHECK(phase && std::fabs(*phase - PI / 2) < 1e-9);
    const auto behind = phase_angle(st.position, st.velocity, Vec3{0, 0, -1500000});
    CHECK(behind && std::fabs(*behind - 3 * PI / 2) < 1e-9);
}

TEST(events_high_orbit_lists_apsides_soonest_first) {
    using namespace events_test;
    Snapshot s = orbit(28874100, 22137600, 2.0);
    s.time_to_apoapsis = 3000;
    s.time_to_periapsis = 9000;
    const auto list = flight_events(s);
    CHECK_EQ(list.size(), size_t(2));
    CHECK_EQ(list[0].label, std::string("APOAPSIS"));
    CHECK_EQ(list[0].detail, std::string("28.87 Mm"));
    CHECK_EQ(list[1].label, std::string("PERIAPSIS"));
    CHECK(!find(list, "ATMOSPHERE") && !find(list, "SURFACE"));  // never comes down
}

TEST(events_suborbital_arc_gives_atmosphere_then_surface_not_periapsis) {
    using namespace events_test;
    Snapshot s = orbit(100000, -200000, 3.14159);  // at apoapsis, coming down
    s.time_to_apoapsis = 0.5;
    s.time_to_periapsis = 600;
    const auto atmo = seconds_to_radius(s, EV_R + 70000);
    const auto ground = seconds_to_radius(s, EV_R);
    CHECK(atmo && ground && *atmo > 0 && *ground > *atmo);
    CHECK(std::fabs(radius_after(s, *atmo) - (EV_R + 70000)) < 1);
    CHECK(std::fabs(radius_after(s, *ground) - EV_R) < 1);
    const auto list = flight_events(s);
    CHECK(find(list, "ATMOSPHERE") && find(list, "ATMOSPHERE")->warning);
    CHECK(find(list, "SURFACE") && find(list, "SURFACE")->warning);
    CHECK(!find(list, "PERIAPSIS"));  // under the surface: never reached
    CHECK(!seconds_to_radius(s, EV_R + 200000));  // above the apoapsis: never crossed
    Snapshot low = s;
    low.altitude = 50000;  // already inside the atmosphere: no entry, still the surface
    CHECK(!seconds_to_radius(low, EV_R + 70000));
}

TEST(events_escape_trajectory_only_inbound) {
    using namespace events_test;
    Snapshot s;
    s.body_radius = EV_R;
    s.eccentricity = 1.5;
    s.semi_major_axis = -400000;  // periapsis radius a(1-e) = 200 km: under the surface
    s.orbit_state = OrbitState{};
    s.orbit_state->mu = EV_MU;
    const double p = s.semi_major_axis * (1 - 1.5 * 1.5);
    s.true_anomaly = -2.0;  // inbound, 1330 km from the centre
    s.altitude = p / (1 + 1.5 * std::cos(-2.0)) - EV_R;
    const auto in = seconds_to_radius(s, EV_R);
    CHECK(in && *in > 0);
    s.true_anomaly = 2.0;  // outbound, same radius: already leaving
    CHECK(!seconds_to_radius(s, EV_R));
    s.orbit_state.reset();  // no mu: no time for an open orbit
    s.true_anomaly = -2.0;
    CHECK(!seconds_to_radius(s, EV_R));
}

TEST(events_near_simultaneous_keep_a_fixed_order) {
    using namespace events_test;
    // A node on the apoapsis: the two times jitter around each other between samples.
    for (double jitter : {-0.4, 0.0, 0.4}) {
        Snapshot s = orbit(250000, 150000, 2.0);
        s.time_to_apoapsis = 650;
        s.time_to_periapsis = 1850;
        Navigation nav;
        nav.node_time = 650 + jitter;
        s.nav = nav;
        const auto list = flight_events(s);
        CHECK(list.size() >= size_t(3));
        CHECK_EQ(list[0].label, std::string("MANEUVER"));
        CHECK_EQ(list[1].label, std::string("APOAPSIS"));
        CHECK_EQ(list[2].label, std::string("PERIAPSIS"));
    }
    // Clearly apart, time order wins.
    Snapshot s = orbit(250000, 150000, 2.0);
    s.time_to_apoapsis = 600;
    s.time_to_periapsis = 1850;
    Navigation nav;
    nav.node_time = 700;
    s.nav = nav;
    const auto list = flight_events(s);
    CHECK_EQ(list[0].label, std::string("APOAPSIS"));
    CHECK_EQ(list[1].label, std::string("MANEUVER"));
}

TEST(events_node_soi_and_approach_from_ut) {
    using namespace events_test;
    Snapshot s = orbit(250000, 90000, 1.0);
    s.time_to_apoapsis = 1200;
    s.time_to_periapsis = 2400;
    s.nav = Navigation{};
    s.nav->node_time = 300;
    s.nav->node_dv = 312;
    s.nav->burn_seconds = 38;
    Encounter mun;
    mun.body = "Mun";
    mun.ut = s.ut + 50000;
    mun.planned = true;
    s.encounters.push_back(mun);
    Encounter past = mun;
    past.ut = s.ut - 10;  // already behind: dropped
    s.encounters.push_back(past);
    s.approach = ClosestApproach{s.ut + 1800, false, {0, 0, 0}, {1500, 0, 0}};
    s.target_orbit = TargetOrbit{};
    s.target_orbit->name = "Kerbin Beacon 3";
    const auto list = flight_events(s);
    CHECK_EQ(list.size(), size_t(5));
    CHECK_EQ(list[0].label, std::string("MANEUVER"));
    CHECK_EQ(list[0].detail, std::string("dv 312.0 m/s  burn 38s"));
    CHECK_EQ(list[1].label, std::string("APOAPSIS"));
    CHECK_EQ(list[2].label, std::string("CLOSEST"));
    CHECK_EQ(list[2].seconds, 1800.0);
    CHECK_EQ(list[2].detail, std::string("1500 m  Kerbin Beacon 3"));
    CHECK_EQ(list[3].label, std::string("PERIAPSIS"));
    CHECK_EQ(list[4].label, std::string("SOI MUN"));
    CHECK(list[4].planned);
    s.nav->node_time = -5;  // node passed
    CHECK(!find(flight_events(s), "MANEUVER"));
}

TEST(format_duration_uses_kerbin_days) {
    CHECK_EQ(fmt::duration(45), "45s");
    CHECK_EQ(fmt::duration(723), "12m 03s");
    CHECK_EQ(fmt::duration(7500), "2h 05m");
    CHECK_EQ(fmt::duration(6 * 3600 * 3 + 3600 * 4), "3d 4h");
    CHECK_EQ(fmt::duration(25 * 3600, 24), "1d 1h");
    CHECK_EQ(fmt::duration(INFINITY), "--");
    CHECK_EQ(fmt::duration(-90), "-1m 30s");
    CHECK_EQ(fmt::duration(2.5), "2s");  // Python round(): half to even
}

TEST(format_countdown_as_minutes_and_seconds) {
    CHECK_EQ(fmt::mmss(65), "1:05");
    CHECK_EQ(fmt::mmss(5), "0:05");
    CHECK_EQ(fmt::mmss(600), "10:00");
    CHECK_EQ(fmt::mmss(3723), "1:02:03");
    CHECK_EQ(fmt::mmss(59.6), "1:00");
    CHECK_EQ(fmt::mmss(-3), "0:00");
    CHECK_EQ(fmt::mmss(NAN), "--");
    // the hour boundary (ORBIT data column, NEXT EVENTS, DESCENT chips; owner 2026-12-05)
    CHECK_EQ(fmt::mmss(3599), "59:59");
    CHECK_EQ(fmt::mmss(3599.4), "59:59");
    CHECK_EQ(fmt::mmss(3599.5), "1:00:00");  // rounds to the second first
    CHECK_EQ(fmt::mmss(3600), "1:00:00");
    CHECK_EQ(fmt::mmss(3601), "1:00:01");
    CHECK_EQ(fmt::mmss(36000), "10:00:00");
    CHECK_EQ(fmt::mmss(30 * 3600 + 5), "30:00:05");  // hours do not wrap into (6 h) days
    CHECK_EQ(fmt::mmss(0), "0:00");
    CHECK_EQ(fmt::mmss(-0.0), "0:00");
    CHECK_EQ(fmt::mmss(-0.4), "0:00");
    CHECK_EQ(fmt::mmss(-3600), "0:00");
    CHECK_EQ(fmt::mmss(INFINITY), "--");
    CHECK_EQ(fmt::countdown(3599), "T-59:59");
    CHECK_EQ(fmt::countdown(3600), "T-1:00:00");
    CHECK_EQ(fmt::countdown(65), "T-1:05");
    CHECK_EQ(fmt::countdown(0), "T-0:00");
    CHECK_EQ(fmt::countdown(-1), "--");  // already past
    CHECK_EQ(fmt::countdown(NAN), "--");
}

TEST(format_clock_and_situation) {
    CHECK_EQ(fmt::clock(0), "Y1 D001 00:00:00");
    CHECK_EQ(fmt::clock(6 * 3600 * 426 + 6 * 3600 + 61), "Y2 D002 00:01:01");
    CHECK_EQ(fmt::clock(-1), "--");
    CHECK_EQ(fmt::situation("sub_orbital"), "Sub-orbital");
    CHECK_EQ(fmt::situation("orbiting"), "Orbiting");
    CHECK_EQ(fmt::body("Sun"), "Kerbol");  // KSP 1's internal name for its star
    CHECK_EQ(fmt::body("Kerbin"), "Kerbin");
    CHECK_EQ(destination_label("sun"), "KERBOL");
    CHECK_EQ(fmt::situation("pre_launch"), "Pre-launch");
    CHECK_EQ(fmt::degrees(2.5), "2.50\xC2\xB0");
}

TEST(format_clock_rejects_unrepresentable_times) {
    const double limit = std::ldexp(1.0, std::numeric_limits<long long>::digits);
    for (double ut : {1e100, std::numeric_limits<double>::max(), limit,
                      std::nextafter(limit, INFINITY), static_cast<double>(std::numeric_limits<long long>::max()),
                      double(INFINITY), double(-INFINITY), double(NAN), -1.0})
        CHECK_EQ(fmt::clock(ut), "--");
    CHECK(fmt::clock(std::nextafter(limit, 0.0)) != "--");
    CHECK_EQ(fmt::clock(61.9), "Y1 D001 00:01:01");
}

// ------------------------------------------------------------------------------------------- Kepler / demo
TEST(kepler_circular_orbit) {
    double a = KERBIN_RADIUS + 100000;
    auto k = kepler_state(a, 0.0, KERBIN_MU, 1.0);
    CHECK_NEAR(k.radius, a, 1e-6);
    CHECK_NEAR(k.true_anomaly, 1.0, 1e-7);
    CHECK_NEAR(k.speed, std::sqrt(KERBIN_MU / a), 1e-7);
    CHECK_NEAR(k.radial_speed, 0.0, 1e-7);
}

TEST(kepler_apsides_and_high_eccentricity) {
    double a = 765000, e = 0.11;
    auto pe = kepler_state(a, e, KERBIN_MU, 0.0), ap = kepler_state(a, e, KERBIN_MU, PI);
    CHECK_NEAR(pe.radius, a * (1 - e), 1e-3);
    CHECK_NEAR(ap.radius, a * (1 + e), 1e-3);
    CHECK_NEAR(ap.true_anomaly, PI, 1e-9);
    CHECK(pe.speed > ap.speed);
    for (double m : {0.01, 1.0, 3.0, 6.0}) {
        double r = kepler_state(10e6, 0.97, KERBIN_MU, m).radius;
        CHECK(10e6 * 0.03 - 1 <= r && r <= 10e6 * 1.97 + 1);
    }
}

TEST(demo_sample_is_consistent) {
    DemoSource src;
    Snapshot s = src.sample(0.0);  // at periapsis
    CHECK(s.state == State::Flight);
    CHECK_NEAR(s.periapsis, 80000, 1e-3);
    CHECK_NEAR(s.apoapsis, 250000, 1e-3);
    CHECK_NEAR(s.altitude, s.periapsis, 1e-3);
    CHECK_NEAR(s.time_to_apoapsis, s.period / 2, 1e-3);
    Snapshot later = src.sample(s.period / 4);
    CHECK(later.vertical_speed > 0);  // climbing towards apoapsis
    CHECK(later.time_to_apoapsis < s.time_to_apoapsis);
    CHECK(s.nav && s.systems && s.orbit_state);
}

TEST(stale_only_in_flight) {
    double now = monotonic();
    Snapshot f;
    f.state = State::Flight;
    f.received = now;
    CHECK(!stale(f, now + 1));
    CHECK(stale(f, now + 5));
    CHECK(!stale(Snapshot{}, now + 100));  // not in flight: nothing to go stale
}

// ------------------------------------------------------------------------------------------- attitude
static void check_vector(const Vec3& a, const Vec3& b) {
    CHECK_NEAR(a.x, b.x, 1e-6);
    CHECK_NEAR(a.y, b.y, 1e-6);
    CHECK_NEAR(a.z, b.z, 1e-6);
}

TEST(attitude_slerp_and_navball_smoothing) {
    Quat a = attitude(0, 0, 0), b = attitude(0, 90, 0);
    CHECK_NEAR(angle_between(a, b), 90, 1e-6);
    CHECK_NEAR(angle_between(a, slerp(a, b, 0.5)), 45, 1e-6);
    CHECK_NEAR(angle_between(slerp(a, b, 0), a), 0, 1e-6);
    CHECK_NEAR(angle_between(slerp(a, b, 1), b), 0, 1e-6);
    Quat neg{-b.x, -b.y, -b.z, -b.w};  // same attitude, opposite sign: still the short 45 degree way
    CHECK_NEAR(angle_between(a, slerp(a, neg, 0.5)), 45, 1e-6);
}

TEST(attitude_compass_pitch_roll_and_poles) {
    check_vector(basis(attitude(0, 0, 0)).forward, {0, 1, 0});
    check_vector(basis(attitude(0, 90, 0)).forward, {0, 0, 1});
    check_vector(basis(attitude(90, 45, 120)).forward, {1, 0, 0});
    check_vector(basis(attitude(-90, 45, -120)).forward, {-1, 0, 0});
    check_vector(basis(attitude(0, 90, 90)).right, {-1, 0, 0});
    for (double pitch : {-90, -45, 0, 45, 90})
        for (double roll : {-180, -90, 0, 90, 180}) {
            Basis b = basis(attitude(pitch, 125, roll));
            CHECK_NEAR(dot(b.right, b.forward), 0, 1e-7);
            CHECK_NEAR(dot(b.up, b.forward), 0, 1e-7);
            for (const Vec3& axis : {b.right, b.forward, b.up}) CHECK_NEAR(dot(axis, axis), 1, 1e-7);
        }
}

TEST(krpc_rotation_axes_match_observed_flight_direction) {
    // Paired read-only Flight.rotation / Flight.direction sample from real kRPC.
    Quat q{-.2744391398, -.6535272784, -.6527750457, -.2673387262};
    check_vector(basis(q).forward, {.0096828239, -.0028641836, .9999490184});
}

TEST(euler_angles_invert_attitude_and_quaternions_compose) {
    for (double pitch : {-80.0, -30.0, 0.0, 12.5, 60.0})
        for (double heading : {0.0, 45.0, 125.0, 270.0, 359.0})
            for (double roll : {-170.0, -25.0, 0.0, 90.0}) {
                const Euler e = euler(attitude(pitch, heading, roll));
                CHECK_NEAR(e.pitch, pitch, 1e-6);
                CHECK_NEAR(std::fmod(e.heading - heading + 540, 360) - 180, 0, 1e-6);
                CHECK_NEAR(e.roll, roll, 1e-6);
            }
    const Quat a = attitude(10, 20, 30), b = attitude(-40, 200, 5);
    for (const Vec3& v : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{.3, -.4, .87}})
        check_vector(rotate(a * b, v), rotate(a, rotate(b, v)));
}

TEST(kerbal_on_eva_reads_level_where_krpc_reads_its_head_up) {
    // kRPC's vessel axes on a kerbal: the nose is the head, the belly the face. A kerbal standing on the ground and
    // looking east therefore reads pitch +90 from kRPC; re-based, it is level, heading 90, no roll.
    const double h = std::sqrt(.5);
    const Quat level = attitude(0, 90, 0);
    const Quat krpc = level * Quat{-h, 0, 0, h};  // the inverse quarter turn of kerbal_attitude
    check_vector(basis(krpc).forward, {1, 0, 0});           // the head points up
    check_vector(rotate(krpc, {0, 0, 1}), {0, 0, 1});       // the face (kRPC's belly) looks east
    CHECK_NEAR(euler(krpc).pitch, 90, 1e-6);
    const Euler e = euler(kerbal_attitude(krpc));
    CHECK_NEAR(e.pitch, 0, 1e-6);
    CHECK_NEAR(e.heading, 90, 1e-6);
    CHECK_NEAR(e.roll, 0, 1e-6);
    // Leaning forward 20 degrees (walking downhill) pitches the face down.
    CHECK_NEAR(euler(kerbal_attitude(attitude(-20, 90, 0) * Quat{-h, 0, 0, h})).pitch, -20, 1e-6);
}

TEST(kerbal_experience_levels) {
    CHECK_EQ(*experience_level(0), 0);
    CHECK_EQ(*experience_level(1.99), 0);
    CHECK_EQ(*experience_level(2), 1);
    CHECK_EQ(*experience_level(15.9), 2);
    CHECK_EQ(*experience_level(38.25), 4);  // Alan Kerman, live game 2026-12-01
    CHECK_EQ(*experience_level(64), 5);
    CHECK_EQ(*experience_level(1000), 5);
    CHECK(!experience_level(-1));
    CHECK(!experience_level(std::nan("")));
}

TEST(eva_demo_is_a_kerbal_without_craft_controls) {
    const Snapshot s = demo_eva(12);
    CHECK(s.eva());
    CHECK(s.on_ground());
    CHECK(s.kerbal && s.kerbal->trait == "Pilot" && s.kerbal->level == 4);
    CHECK(s.nav && s.nav->eva && !s.nav->sas && !s.nav->rcs && !s.nav->node_dv && !s.nav->node_time);
    CHECK(s.systems && s.systems->native_resources && s.systems->stages.empty() && !s.systems->current_stage);
    CHECK(!s.vessel_view && !s.cockpit && !s.mechjeb);
    // Standing on Duna: no apsis, atmosphere or "impact" countdowns, although its arc dips under the surface.
    CHECK(s.periapsis < 0);
    CHECK(flight_events(s).empty());
    Snapshot flying = s;
    flying.situation = "flying";  // jumped off a cliff with the jetpack: the arc is real again
    CHECK(!flight_events(flying).empty());
    // A landed ship has the same arc: no cautions or countdowns either (kRPC or KSP 2 spelling).
    Snapshot ship = demo_eva(12);
    ship.vessel_type = "ship";
    CHECK(ship.on_ground() && flight_events(ship).empty());
    for (const char* name : {"Landed", "PreLaunch", "pre_launch", "Splashed"}) {
        ship.situation = name;
        CHECK(ship.on_ground());
    }
    ship.situation = "sub_orbital";
    CHECK(!ship.on_ground());
}

TEST(invalid_vectors_and_burn_estimate) {
    CHECK(!unit({0, 0, 0}));
    CHECK(!unit({NAN, 0, 0}));
    bool threw = false;
    try {
        basis(Quat{0, 0, 0, 0});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!burn_time(100, 1000, 0, 300));
    CHECK(!burn_time(INFINITY, 1000, 100, 300));
    CHECK_NEAR(*burn_time(.01, 1000, 100, 300), .1, 1e-5);  // small dv: dv / acceleration
    CHECK(*burn_time(1000, 1000, 100, 300) < 10000);
}

TEST(navball_labels_visible_during_roll_and_fade_smoothly_at_limb) {
    for (int roll = -180; roll <= 180; ++roll) {
        auto p = label_projection(5, 90, basis(attitude(0, 90, roll)));
        CHECK(p.has_value());
        if (p) CHECK_EQ(p->alpha, 255);
    }
    std::vector<int> alphas;
    for (int step = 0; step <= 360; ++step) {
        auto p = label_projection(5, 0, basis(attitude(0, step / 4.0, 0)));
        alphas.push_back(p ? p->alpha : 0);
    }
    int partial = 0;
    for (int a : alphas) partial += 0 < a && a < 255;
    CHECK(partial > 20);
    for (size_t i = 1; i < alphas.size(); ++i) CHECK(0 <= alphas[i - 1] - alphas[i] && alphas[i - 1] - alphas[i] <= 9);
}

TEST(front_polygon_clips_to_visible_hemisphere) {
    auto out = front_polygon({{0, 0, 1}, {1, 0, -1}, {0, 1, 1}});
    CHECK_EQ(out.size(), size_t(4));
    for (const Vec3& v : out) CHECK(v.z >= -1e-12);
    CHECK(front_polygon({{0, 0, -1}, {1, 0, -1}, {0, 1, -1}}).empty());
}

// ------------------------------------------------------------------------------------------- orbit view
TEST(rcs_can_flip_periapsis_without_moving_the_vessel) {
    double mu = 3.5316e12, radius = 700000, speed = std::sqrt(mu / radius);
    Axes axes = view_axes({radius, 0, 0}, {0, 0, speed});
    OrbitState before{{radius, 0, 0}, {0, 0, speed + .05}, mu, axes};
    OrbitState after = before;
    after.velocity = {0, 0, speed - .05};
    CHECK(dot(before.conic()->peri_direction, after.conic()->peri_direction) < -.99);
    CHECK(before.vessel_point() == after.vessel_point());
    CHECK_NEAR(before.vessel_point().first, radius, 1e-9);
    CHECK_NEAR(before.vessel_point().second, 0, 1e-9);
}

TEST(circular_and_inclined_orbits_have_stable_axes) {
    double mu = 3.5316e12, radius = 700000, v = std::sqrt(mu / radius);
    for (const Vec3& velocity : {Vec3{0, 0, v}, Vec3{0, v, 0}}) {
        OrbitState state{{radius, 0, 0}, velocity, mu, view_axes({radius, 0, 0}, velocity)};
        auto c = state.conic();
        CHECK(c.has_value());
        CHECK_NEAR(c->eccentricity, 0, 1e-7);
        CHECK_NEAR(c->periapsis(), radius, 1e-3);
        CHECK_NEAR(*c->apoapsis(), radius, 1e-3);
        CHECK_NEAR(state.vessel_point().first, radius, 1e-9);
        CHECK_NEAR(state.vessel_point().second, 0, 1e-9);
    }
    OrbitState hyper{{280000, 0, 0}, {0, 0, std::sqrt(6.5e10 * 2.5 / 280000)}, 6.5e10, Axes{}};
    CHECK(!hyper.conic()->apoapsis());
    CHECK(!hyper.conic()->position(PI));  // beyond the asymptote
}

// ------------------------------------------------------------------------------------------- maneuver orbit
TEST(maneuver_conic_passes_through_the_node_and_follows_the_burn) {
    double rp = KERBIN_RADIUS + 80000, ra = KERBIN_RADIUS + 250000, a = (rp + ra) / 2, e = (ra - rp) / (ra + rp);
    OrbitState frame{{rp, 0, 0}, {0, 0, std::sqrt(KERBIN_MU * (2 / rp - 1 / a))}, KERBIN_MU, Axes{}};
    Conic current = *frame.conic();
    // No burn: the same conic as the current orbit; the node lies on it at its own true anomaly.
    ManeuverOrbit none = demo_maneuver(a, e, KERBIN_MU, 2.3, 0);
    Conic same = *none.conic(frame);
    CHECK_NEAR(same.eccentricity, current.eccentricity, 1e-9);
    CHECK_NEAR(same.p, current.p, 1e-3);
    CHECK_NEAR(anomaly_of(same, none.position), 2.3, 1e-9);
    // Prograde raises the opposite apsis; the node stays on the new conic.
    ManeuverOrbit burn = demo_maneuver(a, e, KERBIN_MU, 2.3, 300);
    Conic next = *burn.conic(frame);
    CHECK(*next.apoapsis() > ra + 100000);
    auto on = next.position(anomaly_of(next, burn.position));
    CHECK(on.has_value());
    if (on) CHECK(std::sqrt(dot(*on - burn.position, *on - burn.position)) < 1e-3);
    // An escape burn is open: no apoapsis.
    CHECK(!demo_maneuver(a, e, KERBIN_MU, 0, 1200).conic(frame)->apoapsis());
}

TEST(conic_span_stops_at_the_sphere_of_influence) {
    Conic ellipse{1e6 * (1 - .25), .5, {1, 0, 0}, {0, 1, 0}};  // a = 1e6: rp 5e5, ra 1.5e6
    auto closed = conic_span(ellipse, 1.0, 2e6);
    CHECK(closed && closed->closed);
    CHECK(conic_span(ellipse, 1.0, 0)->closed);  // unknown sphere of influence: unbounded
    auto open = conic_span(ellipse, 1.0, 1e6);   // apoapsis beyond the limit: from the node to the boundary
    CHECK(open && !open->closed);
    if (open) {
        CHECK_NEAR(open->from, 1.0, 1e-12);
        CHECK_NEAR(std::sqrt(dot(*ellipse.position(open->to), *ellipse.position(open->to))), 1e6, 1e-3);
    }
    CHECK(!conic_span(ellipse, 3.0, 1e6));  // the node itself outside the limit
    CHECK(!conic_span(ellipse, 0, 4e5));    // periapsis beyond the limit

    Conic hyperbola{1e6, 2, {1, 0, 0}, {0, 1, 0}};
    auto free = conic_span(hyperbola, -0.5, 0);
    CHECK(free && !free->closed && free->to < std::acos(-.5) && free->to > std::acos(-.5) - 1e-3);
    auto soi = conic_span(hyperbola, -0.5, 5e6);
    CHECK(soi && soi->to < free->to);
    if (soi) CHECK_NEAR(std::sqrt(dot(*hyperbola.position(soi->to), *hyperbola.position(soi->to))), 5e6, 1e-2);
    CHECK(!conic_span(Conic{0, 0, {1, 0, 0}, {0, 1, 0}}, 0, 0));  // degenerate

    Axes axes;  // default x/z view plane: a conic in the x/y plane projects onto its x axis, still bounded
    auto track = conic_track(ellipse, *closed, Axes{{1, 0, 0}, {0, 1, 0}}, 100);
    CHECK_EQ(track.size(), size_t(101));
    CHECK(track.front() == track.back());
    for (const auto& p : conic_track(hyperbola, *soi, axes, 200)) CHECK(std::hypot(p.first, p.second) <= 5e6 + 1);
}

TEST(span_until_ends_at_the_entry_in_the_direction_of_motion) {
    const double r = 1e6, v = std::sqrt(KERBIN_MU / r);
    OrbitState state{{r, 0, 0}, {0, 0, v}, KERBIN_MU, {}};
    auto circle = state.conic();
    CHECK(circle.has_value());
    if (!circle) return;
    double start = anomaly_of(*circle, state.position);
    // A quarter turn ahead: the vessel moves towards +z.
    ConicSpan quarter = span_until(*circle, ConicSpan{-PI, PI, true}, start, Vec3{0, 0, r});
    CHECK(!quarter.closed);
    CHECK_NEAR(quarter.to - quarter.from, PI / 2, 1e-9);
    CHECK(span_contains(quarter, start + .1) && span_contains(quarter, start + 2 * PI + .1));
    CHECK(!span_contains(quarter, start - .1) && !span_contains(quarter, start + 2));
    CHECK(span_contains(ConicSpan{-PI, PI, true}, 123.0));
    // Three quarters: the end behind the start is reached going forwards, never backwards.
    ConicSpan most = span_until(*circle, ConicSpan{-PI, PI, true}, start, Vec3{0, 0, -r});
    CHECK_NEAR(most.to - most.from, 3 * PI / 2, 1e-9);
    // An open span keeps its start and stops at whichever comes first.
    Conic flat{1e6, .5, {1, 0, 0}, {0, 0, 1}};
    ConicSpan open{-1, 1, false};
    CHECK_NEAR(span_until(flat, open, -1, *flat.position(.5)).to, .5, 1e-12);
    CHECK_NEAR(span_until(flat, open, -1, *flat.position(2)).to, 1, 1e-12);
    CHECK_NEAR(span_until(flat, open, -1, *flat.position(2)).from, -1, 1e-12);
}

namespace {
/// A flyby of Ike as the live game showed it (2026-11-16): hyperbolic, periapsis `rp`, entering at the sphere.
Encounter ike_flyby(double rp, double e) {
    Encounter x;
    x.body = "Ike", x.radius = 130000, x.mu = 1.8568369e10, x.soi = 1049598.5;
    const double p = rp * (1 + e), nu = -std::acos((p / x.soi - 1) / e), h = std::sqrt(x.mu * p);
    const double vr = x.mu / h * e * std::sin(nu), vt = x.mu / h * (1 + e * std::cos(nu));
    const Vec3 P{1, 0, 0}, T{0, 0, 1};
    x.position = (P * std::cos(nu) + T * std::sin(nu)) * x.soi;
    x.velocity = (P * std::cos(nu) + T * std::sin(nu)) * vr + (T * std::cos(nu) - P * std::sin(nu)) * vt;
    x.center = {3.2e6, 0, 0};
    return x;
}
}  // namespace

TEST(encounter_patch_enters_and_leaves_the_sphere_of_influence) {
    Encounter flyby = ike_flyby(130000 + 27781, 1.195);
    auto conic = flyby.conic();
    auto span = flyby.span();
    CHECK(conic && span && !span->closed);
    if (!conic || !span) return;
    CHECK_NEAR(conic->eccentricity, 1.195, 1e-6);
    CHECK_NEAR(flyby.periapsis_altitude().value_or(0), 27781, 1e-3);
    CHECK(span_contains(*span, 0));  // the periapsis lies between entry and exit
    CHECK_NEAR(span->from, anomaly_of(*conic, flyby.position), 1e-12);
    auto out = flyby.exit();
    CHECK(out.has_value());
    if (out) CHECK_NEAR(std::sqrt(dot(*out, *out)), flyby.soi, 3);
    CHECK_NEAR(flyby.entry().x, 3.2e6 + flyby.position.x, 1e-6);
    // Captured (after a capture burn, well inside the sphere): the whole ellipse and no exit.
    Encounter captured = flyby;
    captured.position = {.5 * captured.soi, 0, 0}, captured.velocity = {0, 0, std::sqrt(captured.mu / (.5 * captured.soi))};
    CHECK(captured.span() && captured.span()->closed);
    CHECK(!captured.exit());
    // Impact: a periapsis below the surface reads negative.
    CHECK(ike_flyby(100000, 1.3).periapsis_altitude().value_or(1) < 0);
    // Live Ike encounter (2026-11-16): kRPC put the entry 18 m outside the 1,049,599 m sphere; it must still draw.
    Encounter live = flyby;
    live.soi = 1049599;
    live.position = live.position * (1049617 / std::sqrt(dot(live.position, live.position)));
    CHECK(live.span().has_value());
    Encounter broken = flyby;
    broken.mu = 0;
    CHECK(!broken.conic() && !broken.span() && !broken.exit());
}

TEST(dashes_keep_their_length_along_corners) {
    auto length = [](const std::vector<Point2>& d) {
        double l = 0;
        for (size_t i = 1; i < d.size(); ++i) l += std::hypot(d[i].first - d[i - 1].first, d[i].second - d[i - 1].second);
        return l;
    };
    auto straight = dash_polyline({{0, 0}, {10, 0}}, 1, 1);
    CHECK_EQ(straight.size(), size_t(5));
    for (const auto& d : straight) CHECK_NEAR(length(d), 1, 1e-9);
    CHECK_NEAR(straight[1].front().first, 2, 1e-9);
    // A dash across a corner keeps the corner vertex and its full length.
    auto corner = dash_polyline({{0, 0}, {2.5, 0}, {2.5, 10}}, 1, 1);
    CHECK(corner.size() >= 6);
    for (size_t i = 0; i + 1 < corner.size(); ++i) CHECK_NEAR(length(corner[i]), 1, 1e-9);
    CHECK_EQ(corner[1].size(), size_t(3));
    // The pattern phase and degenerate inputs.
    auto shifted = dash_polyline({{0, 0}, {10, 0}}, 1, 1, 1.5);
    CHECK(!shifted.empty() && std::fabs(shifted[0].front().first - .5) < 1e-9);
    CHECK(dash_polyline({{0, 0}}, 1, 1).empty());
    CHECK(dash_polyline({{0, 0}, {1, 1}}, 0, 1).empty());
    CHECK(dash_polyline({{0, 0}, {0, 0}, {0, 0}}, 1, 1).empty());
    CHECK_EQ(dash_polyline({{0, 0}, {5, 0}}, 1, 0).size(), size_t(5));  // no gap: abutting dashes, a solid line
}

// ------------------------------------------------------------------------------------------- resources
TEST(resource_empty_missing_and_unknown_are_distinct) {
    CHECK((Resource{"ElectricCharge", 0.0, 100.0}.fraction()) == std::optional<double>(0));
    CHECK(!(Resource{"ElectricCharge", 0.0, 0.0}.fraction()));
    CHECK(!(Resource{"ElectricCharge", std::nullopt, std::nullopt}.fraction()));
    CHECK(!(Resource{"ElectricCharge", NAN, 100.0}.fraction()));
    CHECK((Resource{"ElectricCharge", 125.0, 100.0}.fraction()) == std::optional<double>(1));
    CHECK((Resource{"ElectricCharge", -1.0, 100.0}.fraction()) == std::optional<double>(0));
}

// ------------------------------------------------------------------------------------------- scenes
TEST(scene_context_accepts_only_versioned_known_scenes) {
    for (const auto& v : views()) CHECK_EQ(parse_context(std::string("KSPHMI/1 ") + v.key), std::string(v.key));
    for (const char* reply : {"", "KSPHMI/2 vab", "KSPHMI/1 unknown", "\xff", "KSPHMI/1"})
        CHECK_EQ(parse_context(reply), "");
    CHECK_EQ(views().size(), size_t(8));
    CHECK(find_view("vab") && !find_view("flight"));
}

TEST(scene_context_carries_an_optional_skin) {
    Context c = parse_context_reply("KSPHMI/1 vab skin=apollo");
    CHECK_EQ(c.scene, "vab");
    CHECK_EQ(c.skin, "apollo");
    CHECK_EQ(parse_context("KSPHMI/1 vab skin=apollo"), "vab");
    c = parse_context_reply("KSPHMI/1 flight skin=classic");  // flight is no facility view, the skin still counts
    CHECK_EQ(c.scene, "");
    CHECK_EQ(c.skin, "classic");
    CHECK_EQ(parse_context_reply("KSPHMI/1 vab").skin, "");  // KSPSerialIO: no field, the config decides
    for (const char* reply : {"KSPHMI/2 vab skin=apollo", "KSPHMI/1 vab skin=", "KSPHMI/1 vab skin=a;b", "skin=apollo"})
        CHECK_EQ(parse_context_reply(reply).skin, "");
}

TEST(facility_command_request_and_reply_text) {
    CHECK_EQ(go_request(17, "vab", false), "KSPHMI/1 GO 17 vab");
    CHECK_EQ(go_request(4294967295u, "space_center", true), "KSPHMI/1 GO 4294967295 space_center confirm");
    auto r = parse_go_reply("KSPHMI/1 GO 17 busy locked", 17);
    CHECK(r && r->status == "busy" && r->reason == "locked");
    r = parse_go_reply("KSPHMI/1 GO 17 ok", 17);
    CHECK(r && r->status == "ok" && r->reason.empty());
    for (const char* bad : {"KSPHMI/1 GO 18 ok", "KSPHMI/1 GO 17 ", "KSPHMI/1 GO 17 OK", "KSPHMI/1 GO 17 ok ",
                            "KSPHMI/1 GO 17 ok two words", "KSPHMI/1 vab", "KSPHMI/1 GO 170 ok"})
        CHECK(!parse_go_reply(bad, 17));
}

TEST(facility_command_waits_for_the_reply_to_its_own_nonce) {
    // A loopback stand-in for KSPSerialIO's port: first a stale reply (another nonce), then the right one.
    net::Fd server(net::open_socket(SOCK_DGRAM));
    auto any = net::resolve_ipv4("127.0.0.1", 0);
    CHECK(server && any && ::bind(server.get(), reinterpret_cast<const sockaddr*>(&*any), sizeof *any) == 0);
    sockaddr_in bound{};
    CHECK(net::local_address(server.get(), bound));
    const int port = ntohs(bound.sin_port);
    std::string asked;
    std::thread game([&] {
        net::set_timeout(server.get(), 2.0);
        char buf[256];
        sockaddr_in peer{};
        const long n = net::recv_from(server.get(), buf, sizeof buf, &peer);
        if (n <= 0) return;
        asked.assign(buf, size_t(n));
        for (const char* reply : {"KSPHMI/1 GO 6 ok", "KSPHMI/1 GO 7 unsaved"})
            net::send_to(server.get(), reply, std::strlen(reply), peer);
    });
    const auto r = send_go("127.0.0.1", port, 7, "space_center", false, 1.5);
    game.join();
    CHECK_EQ(asked, "KSPHMI/1 GO 7 space_center");
    CHECK(r && r->status == "unsaved");
    CHECK(!send_go("127.0.0.1", port, 8, "vab", false, .2));  // nobody answers: nullopt, never a hang
}

TEST(discovery_accepts_only_local_peers) {
    for (const char* a : {"127.0.0.1", "192.168.100.10", "10.0.0.5", "172.16.1.1", "169.254.3.4"}) CHECK(is_local(a));
    for (const char* a : {"8.8.8.8", "1.1.1.1", "not-an-ip", "192.168.1", "192.168.001.1", "1.2.3.4.5", "256.1.1.1"})
        CHECK(!is_local(a));
}

TEST(discovery_uses_scene_protocol_and_ignores_unrelated_replies) {
    net::socket_t server = net::open_socket(SOCK_DGRAM);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(server, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t len = sizeof a;
    getsockname(server, reinterpret_cast<sockaddr*>(&a), &len);
    int port = ntohs(a.sin_port);
    std::string request;
    std::thread responder([&] {
        char buf[256];
        sockaddr_in peer{};
        socklen_t plen = sizeof peer;
        long n = recvfrom(server, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&peer), &plen);
        if (n > 0) request.assign(buf, static_cast<size_t>(n));
        for (const char* reply : {"unrelated packet", "KSPHMI/1 mainmenu"})
            sendto(server, reply, std::strlen(reply), 0, reinterpret_cast<sockaddr*>(&peer), plen);
    });
    CHECK_EQ(discover(port, 0.5, {"127.0.0.1"}), "127.0.0.1");
    responder.join();
    CHECK_EQ(request, "KSPHMI/1");
    CHECK_EQ(discover(port, 0.02, {"127.0.0.1"}), "");
    net::close_socket(server);
}

TEST(read_context_is_bounded_without_a_server) {
    double t0 = monotonic();
    CHECK_EQ(read_context("127.0.0.1", 9), "");
    CHECK(monotonic() - t0 < 1.0);
}

// ------------------------------------------------------------------------------------------- netinfo
TEST(netinfo_line_names_this_machine) {
    NetInfo info("127.0.0.1");
    std::string line = info.line();
    CHECK(line.rfind("This display: ", 0) == 0);
    if (addresses_hidden()) {
        CHECK_EQ(line, std::string("This display: network address hidden (build option)"));
        CHECK(line.find(net::host_name()) == std::string::npos);
        return;
    }
    CHECK(line.find(net::host_name()) != std::string::npos);
    CHECK_EQ(route_address("127.0.0.1"), "127.0.0.1");
    CHECK_EQ(route_address("not a host name"), "");
    double end = monotonic() + 2;
    while (monotonic() < end && line.find("looking up") != std::string::npos) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        line = info.line();
    }
    CHECK(line.find("looking up") == std::string::npos);
    CHECK(line.find("This display: 127.") == std::string::npos);
}

TEST(netinfo_slow_query_does_not_block_cached_reads_or_destruction) {
    if (addresses_hidden()) return;  // line() is a fixed text in that build: no query result is ever shown
    struct Gate {
        std::mutex mutex;
        std::condition_variable wake;
        bool entered = false, released = false, finished = false;
    };
    auto gate = std::make_shared<Gate>();
    auto query = [gate](const std::string&) {
        std::unique_lock<std::mutex> lock(gate->mutex);
        gate->entered = true;
        gate->wake.notify_all();
        gate->wake.wait(lock, [&] { return gate->released; });
        gate->finished = true;
        gate->wake.notify_all();
        return std::string("This display: 10.0.0.42 (resolved)");
    };
    auto info = std::make_unique<NetInfo>("slow.example", 15, query);
    {
        std::unique_lock<std::mutex> lock(gate->mutex);
        CHECK(gate->wake.wait_for(lock, std::chrono::seconds(2), [&] { return gate->entered; }));
    }
    double start = monotonic();
    for (int i = 0; i < 100; ++i) CHECK(info->line().find("looking up") != std::string::npos);
    CHECK(monotonic() - start < 1);
    {
        std::lock_guard<std::mutex> lock(gate->mutex);
        gate->released = true;
        gate->wake.notify_all();
    }
    double end = monotonic() + 2;
    while (monotonic() < end && info->line().find("resolved") == std::string::npos)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK_EQ(info->line(), "This display: 10.0.0.42 (resolved)");
    info.reset();
    {
        std::lock_guard<std::mutex> lock(gate->mutex);
        gate->entered = gate->released = gate->finished = false;
    }
    info = std::make_unique<NetInfo>("slow.example", 15, query);
    {
        std::unique_lock<std::mutex> lock(gate->mutex);
        CHECK(gate->wake.wait_for(lock, std::chrono::seconds(2), [&] { return gate->entered; }));
    }
    start = monotonic();
    info.reset();  // DNS is still blocked; its worker must not retain or block the display
    CHECK(monotonic() - start < 1);
    {
        std::unique_lock<std::mutex> lock(gate->mutex);
        gate->released = true;
        gate->wake.notify_all();
        CHECK(gate->wake.wait_for(lock, std::chrono::seconds(2), [&] { return gate->finished; }));
    }
}

// ------------------------------------------------------------------------------------------- config
TEST(config_layers_and_environment) {
    const std::string dir = check::make_temp_dir("ksphmi-test");
    CHECK(!dir.empty());
    std::string app = dir, local = app + "/local.toml";
    std::ofstream(app + "/config.toml") << "source = \"krpc\"  # comment\n[krpc]\naddress = 'pc'\nrate_hz = 10\n"
                                           "[display]\nfps = 10\nlayer_cache = \"on\"\n[format]\nday_hours = 6\n";
    std::ofstream(local) << "[display]\nfps = 5\n";
    check::set_env("KSPHMI_APP_DIR", app);
    check::set_env("KSPHMI_LOCAL_CONFIG", local);
    check::set_env("KSPHMI_KRPC_ADDRESS", "10.0.0.9");
    Config cfg = load_config();
    check::unset_env("KSPHMI_APP_DIR");
    check::unset_env("KSPHMI_LOCAL_CONFIG");
    check::unset_env("KSPHMI_KRPC_ADDRESS");
    CHECK_EQ(cfg.display.fps, 5);
    CHECK_EQ(cfg.display.layer_cache, "on");  // untouched keys keep config.toml / defaults
    CHECK_EQ(cfg.krpc.address, "10.0.0.9");
    CHECK_EQ(cfg.krpc.rpc_port, 50000);
    CHECK_EQ(cfg.loaded.size(), size_t(2));
    Config only = load_config(local);  // --config: that file only
    CHECK_EQ(only.display.fps, 5);
    CHECK_EQ(only.krpc.address, "localhost");
    std::remove((app + "/config.toml").c_str());
    std::remove(local.c_str());
    check::remove_dir(dir);
}

TEST(hmi_ctrl_shortcuts_are_off_by_default_and_ksp_keys_stay) {
    Config cfg;
    CHECK(!cfg.input.hmi_shortcuts);  // user, 2026-12-05: the touch screen runs the scenes
    CHECK(!cfg.tui.commands);  // ksptui's commands: their own key, off by default
    apply_toml(cfg, parse_toml("[input]\nhmi_shortcuts = true\n"));
    CHECK(cfg.input.hmi_shortcuts);
    CHECK(!cfg.tui.commands);  // the HMI's Ctrl shortcuts never turn on the terminal's commands
    {
        Config t = cfg;
        apply_toml(t, parse_toml("[tui]\ncommands = true\n"));
        CHECK(t.tui.commands);
    }
    Keyboard kb;  // the default: shortcuts off
    CHECK(!kb.hmi_shortcuts());
    KeyEvent ctrl{Key::LeftCtrl, -1, true};
    kb.down(ctrl, 0);
    for (int d = 0; d <= 9; ++d) {
        const KeyResult r = kb.down(KeyEvent{Key::Digit, d, true}, 0.01);
        CHECK(r.skin.empty() && !r.vessel_mode && !r.vessel_view && !r.map_follow && !r.map_focus && !r.orbit_side &&
              !r.orbit_system && r.commands.empty());
    }
    for (Key k : {Key::Plus, Key::Minus, Key::Period, Key::M}) {
        const KeyResult r = kb.down(KeyEvent{k, -1, true}, 0.02);
        CHECK(!r.flight_scene && !r.vessel_real && !r.toggle_mute && r.commands.empty());
        kb.up(KeyEvent{k, -1, true}, 0.03);
    }
    CHECK_EQ(kb.held(1.0).throttle, 0);  // an ignored chord still never ramps the throttle down
    kb.up(ctrl, 1.0);
    const KeyResult t = kb.down(KeyEvent{Key::T}, 2);  // KSP's flight keys still go to the game
    CHECK(t.commands.size() == 1 && t.commands[0] == Command{Command::ToggleSas});
    const KeyResult m = kb.down(KeyEvent{Key::M}, 2);
    CHECK(m.commands.size() == 1 && m.commands[0] == Command{Command::ToggleMap});
    const KeyResult one = kb.down(KeyEvent{Key::Digit, 1}, 2);
    CHECK(one.commands.size() == 1 && one.commands[0] == (Command{Command::ActionGroup, 1}));
}

TEST(ctrl_numpad_one_to_eight_choose_every_skin_with_the_shortcuts_on_or_off) {
    // user, 2026-12-11: "Re-enable the key combination of Ctrl + numpad (0 to n) to change skins"
    const char* const want[] = {"classic", "apollo", "steampunk", "ksp1", "ksp2", "terminal", "bit8", "bit16"};
    for (bool shortcuts : {false, true}) {
        Keyboard kb{shortcuts};
        KeyEvent ctrl{Key::LeftCtrl, -1, true};
        kb.down(ctrl, 0);
        for (int d = 1; d <= 8; ++d) {
            KeyEvent e{Key::Digit, d, true};
            e.keypad = true;
            const KeyResult r = kb.down(e, 0.01);
            CHECK_EQ(r.skin, std::string(want[d - 1]));
            CHECK(r.commands.empty() && !r.map_follow && !r.map_focus && !r.orbit_side && !r.vessel_view);
        }
        for (int d : {0, 9}) {  // numpad 0 and 9: no skin, and nothing else while the shortcuts are off
            KeyEvent e{Key::Digit, d, true};
            e.keypad = true;
            const KeyResult r = kb.down(e, 0.02);
            CHECK(r.skin.empty() && r.commands.empty());
        }
        CHECK_EQ(kb.held(1.0).throttle, 0);  // the chord never ramps the throttle down
        kb.up(ctrl, 1.0);
        KeyEvent plain{Key::Digit, 3};
        plain.keypad = true;  // numpad 3 alone stays KSP's (an action group key, as before)
        const KeyResult p = kb.down(plain, 2);
        CHECK(p.skin.empty() && p.commands.size() == 1);
    }
    Keyboard on{true};  // the main row's Ctrl+6..9 keep their views
    CHECK(on.down(KeyEvent{Key::Digit, 6, true}, 0).map_follow);
    CHECK(on.down(KeyEvent{Key::Digit, 8, true}, 0).orbit_side);
    CHECK(std::size(KEYPAD_SKINS) == 8);
}

TEST(ctrl_m_mutes_the_hmi_and_plain_m_stays_the_map_key) {
    Keyboard kb{true};  // the HMI shortcuts on ([input] hmi_shortcuts = true)
    KeyEvent ctrl{Key::LeftCtrl, -1, true}, ctrl_m{Key::M, -1, true}, m{Key::M};
    kb.down(ctrl, 0);
    KeyResult r = kb.down(ctrl_m, 0.01);
    CHECK(r.toggle_mute);
    CHECK(r.commands.empty());  // consumed by the HMI: never KSP's map view
    kb.up(ctrl_m, 0.02);
    CHECK_EQ(kb.held(1.0).throttle, 0);  // a Ctrl+M chord never ramps the throttle down
    kb.up(ctrl, 1.0);
    r = kb.down(m, 2);
    CHECK(!r.toggle_mute);
    CHECK(r.commands.size() == 1 && r.commands[0] == Command{Command::ToggleMap});
}

TEST(config_integer_fields_reject_invalid_conversions) {
    for (const char* key : {"display.fps", "krpc.rpc_port", "krpc.stream_port"}) {
        for (const char* value : {"1e100", "-1e100", "inf", "-inf", "nan", "1.5", "-0.5",
                                 "2147483648", "-2147483649"}) {
            Config cfg;
            bool rejected = false;
            try {
                const std::string name(key);
                const size_t dot = name.find('.');
                apply_toml(cfg, parse_toml("[" + name.substr(0, dot) + "]\n" + name.substr(dot + 1) + " = " + value));
            } catch (const std::runtime_error& e) {
                rejected = std::string(e.what()).find(std::string(key) + " must be an integer within the int range") == 0;
            }
            CHECK(rejected);
        }
    }
    for (int value : {std::numeric_limits<int>::min(), -1, 0, 60, std::numeric_limits<int>::max()}) {
        Config cfg;
        apply_toml(cfg, parse_toml("[krpc]\nrpc_port = " + std::to_string(value)));
        CHECK_EQ(cfg.krpc.rpc_port, value);
    }
    Config cfg;
    apply_toml(cfg, parse_toml("[display]\nfps = 60.0"));
    CHECK_EQ(cfg.display.fps, 60);
    const std::string dir = check::make_temp_dir("ksphmi-int");
    CHECK(!dir.empty());
    const std::string path = dir + "/invalid.toml";
    std::ofstream(path) << "[display]\nfps = 1e100\n";
    bool descriptive = false;
    try {
        load_config(path);
    } catch (const std::runtime_error& e) {
        descriptive = std::string(e.what()).find(path + ": display.fps must be an integer within the int range") == 0;
    }
    CHECK(descriptive);
    std::remove(path.c_str());
    check::remove_dir(dir);
}

TEST(config_monitor_picks_the_secondary_display) {
    CHECK_EQ(Config{}.display.monitor, std::string("auto"));
    CHECK_EQ(monitor_index("auto", 0), 0);  // SDL error or no display
    CHECK_EQ(monitor_index("auto", 1), 0);  // the Pi, or a PC with one monitor
    CHECK_EQ(monitor_index("auto", 2), 1);  // the game keeps display 0
    CHECK_EQ(monitor_index("auto", 3), 2);
    CHECK_EQ(monitor_index("0", 2), 0);
    CHECK_EQ(monitor_index("1", 3), 1);
    CHECK_EQ(monitor_index("5", 2), 0);  // unplugged monitor: back to the primary one
    for (const char* bad : {"", "-1", "1.5", "123", "second", "AUTO"}) CHECK(!valid_monitor(bad));
    Config cfg;
    apply_toml(cfg, parse_toml("[display]\nmonitor = \"1\""));
    CHECK_EQ(cfg.display.monitor, std::string("1"));
    bool rejected = false;
    try {
        apply_toml(cfg, parse_toml("[display]\nmonitor = \"left\""));
    } catch (const std::runtime_error& e) {
        rejected = std::string(e.what()).find("display.monitor must be") != std::string::npos;
    }
    CHECK(rejected);
}

TEST(config_day_hours_requires_a_positive_representable_integer) {
    for (const char* value : {"0", "-1", "0.5", "6.5", "inf", "-inf", "nan", "2147483648", "1e300"}) {
        Config cfg;
        bool rejected = false;
        try {
            apply_toml(cfg, parse_toml(std::string("[format]\nday_hours = ") + value));
        } catch (const std::runtime_error& e) {
            rejected = std::string(e.what()).find("format.day_hours must be a positive integer") != std::string::npos;
        }
        CHECK(rejected);
        CHECK_EQ(cfg.format.day_hours, 6);  // invalid input never reaches the integer conversion
    }
    for (int hours : {1, 6, 24, 2147483647}) {
        Config cfg;
        apply_toml(cfg, parse_toml("[format]\nday_hours = " + std::to_string(hours)));
        CHECK_EQ(cfg.format.day_hours, hours);
        CHECK_EQ(fmt::duration(static_cast<double>(hours) * 3600, hours), "1d 0h");
        CHECK_EQ(fmt::clock(static_cast<double>(hours) * 3600, hours), "Y1 D002 00:00:00");
    }
    const std::string dir = check::make_temp_dir("ksphmi-config");
    CHECK(!dir.empty());
    const std::string path = dir + "/invalid.toml";
    std::ofstream(path) << "[format]\nday_hours = 0\n";
    bool descriptive = false;
    try {
        load_config(path);
    } catch (const std::runtime_error& e) {
        descriptive = std::string(e.what()).find(path + ": format.day_hours must be a positive integer") == 0;
    }
    CHECK(descriptive);
    std::remove(path.c_str());
    check::remove_dir(dir);
}

TEST(toml_subset_and_errors) {
    auto v = parse_toml("a = 1_000\n[t]\nb = \"x # y\"  # c\nc = false\nd = -2.5\n");
    CHECK_EQ(v["a"], "1000");
    CHECK_EQ(v["t.b"], "x # y");
    CHECK_EQ(v["t.c"], "false");
    CHECK_EQ(v["t.d"], "-2.5");
    for (const char* bad : {"a = [1, 2]\n", "[[x]]\n", "a = \"open\n", "= 3\n", "a = nope\n"}) {
        bool threw = false;
        try {
            parse_toml(bad);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
    }
    // the real settings file parses
    Config cfg;
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/config.toml");
    std::stringstream buf;
    buf << in.rdbuf();
    apply_toml(cfg, parse_toml(buf.str()));
    CHECK_EQ(cfg.krpc.rpc_port, 50000);
    CHECK_EQ(cfg.display.output, "sdl");
}

// ------------------------------------------------------------------------------------------- protobuf / kRPC
TEST(protobuf_values_round_trip) {
    CHECK_EQ(pb::varint(300), std::string("\xAC\x02"));
    CHECK_EQ(pb::enc_sint32(-1), std::string("\x01"));
    CHECK_EQ(pb::enc_sint32(5), std::string("\x0A"));
    for (int v : {0, 1, -1, 7, -300, 2147483647, -2147483647 - 1}) CHECK_EQ(pb::dec_sint32(pb::enc_sint32(v)), v);
    CHECK_EQ(pb::dec_double(pb::enc_double(-1.25)), -1.25);
    CHECK_EQ(pb::dec_float(pb::enc_float(3.5f)), 3.5f);
    CHECK_EQ(pb::dec_string(pb::enc_string("Kerbin \xC2\xB7")), "Kerbin \xC2\xB7");
    CHECK_EQ(pb::dec_object(pb::enc_object(123456789012ULL)), 123456789012ULL);
    auto t = pb::dec_tuple(pb::enc_tuple({1, -2, 3.5}));
    CHECK(t == (std::vector<double>{1, -2, 3.5}));
    bool threw = false;
    try {
        pb::dec_double("abc");
    } catch (const pb::DecodeError&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(krpc_client_calls_errors_nulls_and_streams) {
    FakeServer server([](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (proc == "get_UT") return {pb::enc_double(1234.5)};
        if (proc == "get_ActiveVessel") return {"", true};
        if (proc == "Vessel_get_Name") return {pb::enc_string("Probe " + std::to_string(pb::dec_object(args.at(0))))};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    CHECK_EQ(pb::dec_double(c.invoke(krpc::sc("get_UT")).data), 1234.5);
    CHECK(c.invoke(krpc::sc("get_ActiveVessel")).null);
    CHECK_EQ(pb::dec_string(c.invoke(krpc::sc("Vessel_get_Name", {pb::enc_object(7)})).data), "Probe 7");
    bool rpc_error = false;
    try {
        c.invoke(krpc::sc("Nope"));
    } catch (const krpc::RpcError& e) {
        rpc_error = std::string(e.what()) == "no such procedure Nope";
    }
    CHECK(rpc_error);
    uint64_t ut = c.add_stream(krpc::sc("get_UT"), 10);
    uint64_t bad = c.add_stream(krpc::sc("Nope"), 10);
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);
    rpc_error = false;
    try {
        c.stream(bad);
    } catch (const krpc::RpcError&) {
        rpc_error = true;
    }
    CHECK(rpc_error);
    c.remove_stream(ut);
}

TEST(vessel_view_text_round_trips_and_rejects_bad_input) {
    VesselView demo = demo_vessel_view(0);
    demo.revision = 7;
    auto shape = parse_vessel_shape(format_vessel_shape(demo));
    CHECK(shape.has_value());
    CHECK_EQ(shape->revision, 7u);
    CHECK_EQ(shape->parts.size(), demo.parts.size());
    CHECK_EQ(shape->parts[0].fuel, -1);  // a shape carries no state
    CHECK(apply_vessel_state(*shape, format_vessel_state(demo)));
    for (size_t i = 0; i < demo.parts.size(); ++i) {
        CHECK_EQ(shape->parts[i].fuel, demo.parts[i].fuel);
        CHECK_EQ(shape->parts[i].heat, demo.parts[i].heat);
    }
    CHECK(!apply_vessel_state(*shape, "v=1 rev=8\ns=" + std::string("0:0")));  // another revision
    CHECK(!apply_vessel_state(*shape, "v=1 rev=7\ns=0:0"));                       // wrong part count
    VesselView one;
    one.revision = 3;
    one.parts.push_back(VesselPart{{{0, 0}, {1, 0}, {0, 1}}, 0, -1, 0});
    CHECK(apply_vessel_state(one, "v=1 rev=3\ns=250:-5"));  // clamped
    CHECK_EQ(one.parts[0].fuel, 100);
    CHECK_EQ(one.parts[0].heat, 0);
    CHECK(parse_vessel_shape("v=1 rev=0 parts=0\n").has_value());  // no vessel
    for (const char* bad : {"", "v=2 rev=1 parts=0", "v=1 rev=1 parts=1", "v=1 rev=1 parts=1\np=0,0:0,1:0",
                            "v=1 rev=1 parts=1\np=0,0:0,1:0,x:1", "v=1 rev=-1 parts=0", "v=1 rev=1 parts=1\nq=0,0:0,1:0,1:1"})
        CHECK(!parse_vessel_shape(bad).has_value());
    // The fixture the plugin's formatter and kspsim share
    std::ifstream shape_in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/vessel_shape_v1.txt");
    std::ifstream state_in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/vessel_state_v1.txt");
    std::stringstream shape_text, state_text;
    shape_text << shape_in.rdbuf();
    state_text << state_in.rdbuf();
    auto fixture = parse_vessel_shape(shape_text.str());
    CHECK(fixture.has_value());
    if (fixture) {
        CHECK(apply_vessel_state(*fixture, state_text.str()));
        CHECK_EQ(fixture->parts.size(), size_t(3));
        CHECK_EQ(fixture->parts[1].fuel, 48);
        CHECK_EQ(fixture->parts[2].heat, 93);
    }
}

TEST(vessel_view_draw_order_and_fuel_clip) {
    VesselView v;
    v.parts.push_back(VesselPart{{{0, 0}, {1, 0}, {0, 1}}, 0.5, -1, 0});
    v.parts.push_back(VesselPart{{{0, 0}, {1, 0}, {0, 1}}, 2.0, -1, 0});
    v.parts.push_back(VesselPart{{{0, 0}, {1, 0}, {0, 1}}, 0.5, -1, 0});
    const auto order = vessel_draw_order(v);
    CHECK(order == (std::vector<size_t>{1, 0, 2}));  // farthest first, ties in shape order
    const std::vector<Point2> square{{0, 0}, {10, 0}, {10, 10}, {0, 10}};  // screen y down
    auto lower = clip_below(square, 4);
    CHECK_EQ(lower.size(), size_t(4));
    for (const Point2& p : lower) CHECK(p.second >= 4);
    CHECK(clip_below(square, 11).empty());
    CHECK_EQ(clip_below(square, -1).size(), size_t(4));
    // The shaded side view's vertical strips: inside the band, and the strips together cover the polygon.
    const std::vector<Point2> diamond{{5, 0}, {10, 5}, {5, 10}, {0, 5}};
    double area = 0;
    for (int i = 0; i < 4; ++i) {
        const auto strip = clip_between_x(diamond, i * 2.5, (i + 1) * 2.5);
        CHECK(strip.size() >= 3);
        for (const Point2& p : strip) CHECK(p.first >= i * 2.5 - 1e-9 && p.first <= (i + 1) * 2.5 + 1e-9);
        for (size_t k = 0; k < strip.size(); ++k) {
            const Point2& a = strip[k];
            const Point2& b = strip[(k + 1) % strip.size()];
            area += a.first * b.second - b.first * a.second;
        }
    }
    CHECK_NEAR(std::fabs(area) / 2, 50.0, 1e-9);  // the diamond's area
    CHECK(clip_between_x(diamond, 11, 12).empty());
    CHECK(clip_between_x(diamond, 3, 3).empty());
}

TEST(vessel_view_poller_fetches_the_shape_only_on_a_new_revision) {
    std::mutex m;
    int shape_calls = 0, state_calls = 0;
    uint32_t revision = 1;
    bool missing = false;
    VesselView base = demo_vessel_view(0);
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        std::lock_guard<std::mutex> lock(m);
        if (missing) return {"", false, "Procedure \"VesselState\" not found, in service \"KSPHMIFlight\""};
        VesselView v = base;
        v.revision = revision;
        if (proc == "VesselState") return ++state_calls, FakeResult{pb::enc_string(format_vessel_state(v))};
        if (proc == "VesselShape") return ++shape_calls, FakeResult{pb::enc_string(format_vessel_shape(v))};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    VesselViewPoller poller(0.5, 5.0);
    auto view = poller.poll(c, 0);
    CHECK(view && view->parts.size() == base.parts.size());
    CHECK_EQ(view->parts[3].fuel, base.parts[3].fuel);
    CHECK(poller.poll(c, 0.2) == view);  // within the period: no call
    poller.poll(c, 1.0);
    poller.poll(c, 2.0);
    CHECK_EQ(poller.shape_fetches, 1);  // same revision: state only
    {
        std::lock_guard<std::mutex> lock(m);
        revision = 2;  // staging: new shape
    }
    poller.poll(c, 3.0);
    CHECK_EQ(poller.shape_fetches, 2);
    {
        std::lock_guard<std::mutex> lock(m);
        missing = true;  // KSPSerialIO.Hmi.dll older than 0.19.7.0
    }
    CHECK(!poller.poll(c, 4.0));
    CHECK(!poller.poll(c, 5.0));  // retried only after 5 s
    {
        std::lock_guard<std::mutex> lock(m);
        missing = false;
    }
    CHECK(poller.poll(c, 9.1) != nullptr);
}

namespace {
std::string read_data(const char* name) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + name, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}
}  // namespace

TEST(vessel_wire_fixture_parses_and_is_the_demo_vessel) {
    const std::string geometry = read_data("vessel_wire_v1.txt"), state = read_data("vessel_wire_state_v1.txt");
    CHECK(!geometry.empty() && geometry == std::string(demo_vessel_wire_text()));  // copy both files into
    CHECK(!state.empty() && state == std::string(demo_vessel_wire_state_text()));  // src/vesselwire_fixture.cpp
    auto w = parse_vessel_wire(geometry);
    CHECK(w.has_value());
    if (!w) return;
    CHECK_EQ(w->revision, 12u);
    CHECK_EQ(w->stages, 6);
    CHECK_EQ(w->parts.size(), size_t(18));
    CHECK_EQ(w->engines.size(), size_t(4));
    CHECK(w->parts[10].root && !w->parts[0].root);
    CHECK_EQ(w->parts[11].stage, 0);
    CHECK_EQ(w->engines[2].kind, 'S');
    CHECK(std::fabs(w->engines[0].dir[1] + 1) < 1e-6);
    size_t edges = 0;
    for (const WirePart& p : w->parts) {
        CHECK_EQ(p.first_edge, uint32_t(edges));
        edges += p.edges;
    }
    CHECK_EQ(edges, w->edges.size());
    for (const auto& e : w->edges) CHECK(e[0] < w->points.size() && e[1] < w->points.size());
    CHECK(w->radius > 1.5f && w->radius < 1.8f);       // the boosters 1.25 m out, 0.4 m wide
    CHECK(std::fabs(w->half_height - 5.25f) < .01f);    // 0 .. 10.5 m
    CHECK(w->parts[0].fuel == -1 && !w->com_known);     // geometry only: no state yet
    CHECK(apply_vessel_wire_state(*w, state));
    CHECK_EQ(w->parts[1].fuel, 640);
    CHECK_EQ(w->parts[12].heat, 850);
    CHECK_EQ(w->parts[14].state, 'd');
    CHECK_EQ(w->engines[0].thrust, 850);
    CHECK_EQ(w->engines[1].offset, 71);
    CHECK(w->com_known && std::fabs(w->com[1] + 5.5f) < 1e-4f);
    auto embedded = embedded_vessel_wire();
    CHECK(embedded && embedded == embedded_vessel_wire() && embedded->engines[2].thrust == 1000);  // parsed once
    // The --demo vessel: the stock Kerbal X (tools/craft_wire.py), launching on its first stage.
    auto demo = demo_vessel_wire();
    CHECK(demo && demo == demo_vessel_wire() && demo != embedded);
    if (demo) {
        CHECK_EQ(demo->parts.size(), size_t(64));
        CHECK_EQ(demo->engines.size(), size_t(8));
        CHECK(demo->edges.size() > 10000 && demo->edges.size() <= 16000 + 64 * 24);
        CHECK(demo->com_known && demo->parts[0].root);
        int firing = 0;
        for (const WireEngine& g : demo->engines) firing += g.thrust > 10;
        CHECK_EQ(firing, 7);
    }
    // A state for another revision, part or engine count is refused and changes nothing.
    VesselWire copy = *w;
    CHECK(!apply_vessel_wire_state(copy, "v=1 rev=13 parts=18 engines=4\ns=\ng=\n"));
    CHECK(!apply_vessel_wire_state(copy, "v=1 rev=12 parts=17 engines=4\ns=\ng=\n"));
    CHECK(!apply_vessel_wire_state(copy, "v=1 rev=12 parts=18 engines=4\ns=1:1:i\ng=0:0,0:0,0:0,0:0\n"));
    CHECK_EQ(copy.parts[1].fuel, 640);
    // Clamping, an empty vessel, and text that must not parse.
    auto one = parse_vessel_wire("v=1 rev=3 parts=1 stages=1\np=-2,0\nx=0:0:0,100:0:0\ne=0:1\nq=ignored\n");
    CHECK(one && one->edges.size() == 1 && one->parts[0].stage == -2);
    CHECK(one && apply_vessel_wire_state(*one, "v=1 rev=3 parts=1 engines=0\ns=5000:-3:x\ng=\nc=0:0:0\n"));
    CHECK(one && one->parts[0].fuel == 1000 && one->parts[0].heat == 0);
    auto none = parse_vessel_wire("v=1 rev=0 parts=0 stages=1\n");
    CHECK(none && none->parts.empty());
    CHECK(none && apply_vessel_wire_state(*none, "v=1 rev=0 parts=0 engines=0\ns=\ng=\nc=0:0:0\n") && !none->com_known);
    for (const char* bad : {"", "v=2 rev=1 parts=0 stages=1", "v=1 rev=1 parts=1 stages=1",
                            "v=1 rev=1 parts=1 stages=1\np=0,0\nx=0:0:0\ne=0:1\n", "v=1 rev=1 parts=1 stages=1\np=0,2\n",
                            "v=1 rev=1 parts=1 stages=1\np=0,0\nx=0:0\n", "v=1 rev=1 parts=1 stages=1\np=0,0\nx=0.5:0:0\n",
                            "v=1 rev=1 parts=1 stages=1\np=0,0\ng=0:0:0:0:-1000:0\n", "v=1 rev=1 parts=0\n"})
        CHECK(!parse_vessel_wire(bad).has_value());
    // Edges index only their own part's points.
    CHECK(!parse_vessel_wire("v=1 rev=1 parts=2 stages=1\np=0,0\nx=0:0:0,1:1:1\ne=0:1\np=0,0\nx=2:2:2\ne=0:1\n"));
}

TEST(vessel_wire_colours_follow_vessel_viewer) {
    CHECK(vv_fuel_color(-1) == (Rgb{51, 51, 51}));
    // S-024: monotonic-lightness ramps (empty dark, full bright; black-body heat).
    CHECK(vv_fuel_color(0) == (Rgb{27, 42, 94}));
    CHECK(vv_fuel_color(1000) == (Rgb{255, 247, 168}));
    CHECK(vv_fuel_color(400) == (Rgb{46, 143, 208}));
    CHECK(vv_heat_color(0) == (Rgb{42, 10, 4}));
    CHECK(vv_heat_color(1000) == (Rgb{255, 244, 208}));
    CHECK(vv_heat_color(600) == (Rgb{255, 140, 0}));
    {
        auto luma = [](Rgb c) { return .2126 * c.r + .7152 * c.g + .0722 * c.b; };
        for (int p = 0; p < 1000; p += 10) {
            CHECK(luma(vv_fuel_color(p + 10)) >= luma(vv_fuel_color(p)));
            CHECK(luma(vv_heat_color(p + 10)) >= luma(vv_heat_color(p)));
        }
    }
    CHECK(vv_state_color(true, 'a') == (Rgb{255, 0, 255}));
    CHECK(vv_state_color(false, 'a') == (Rgb{0, 0, 255}) && vv_state_color(false, 'd') == (Rgb{255, 0, 0}));
    CHECK(vv_state_color(false, 'x') == (Rgb{128, 128, 128}) && vv_state_color(false, 'i') == (Rgb{0, 255, 0}));
    CHECK(vv_state_color(false, 'o') == (Rgb{255, 0, 0}));
    CHECK(vv_engine_color('L') == (Rgb{255, 128, 0}) && vv_engine_color('S') == (Rgb{255, 26, 26}));
    CHECK(vv_engine_color('A') == (Rgb{230, 179, 204}) && vv_engine_color('X') == (Rgb{0, 128, 255}));
    CHECK(vv_engine_color('M') == (Rgb{230, 230, 230}) && vv_engine_color('?') == (Rgb{255, 0, 255}));
    WirePart p;
    p.stage = 7;
    p.state = 'a';
    CHECK(vv_part_color(p, VesselMode::State) == (Rgb{0, 0, 255}));
    CHECK_EQ(VESSEL_MODES, 5);  // the STAGE colours went (user, 2026-12-04): REAL WIRE FUEL HEAT STATE
    CHECK_EQ(std::string(vessel_mode_name(step_vessel_mode(VesselMode::State, 1))), "REAL");  // REAL comes first
    CHECK_EQ(std::string(vessel_mode_name(step_vessel_mode(VesselMode::Real, 1))), "WIRE");
    CHECK_EQ(std::string(vessel_mode_name(step_vessel_mode(VesselMode::Wire, 1))), "FUEL");
    CHECK_EQ(std::string(vessel_mode_name(step_vessel_mode(VesselMode::Real, -1))), "STATE");
    CHECK(step_vessel_mode(VesselMode::Heat, 1) == VesselMode::State);
    CHECK(step_vessel_mode(VesselMode::Heat, 7) == VesselMode::Real);  // 3 + 7 = 10, mod 5
    CHECK(vv_part_color(p, VesselMode::Real) == vv_real_color());  // neutral lines in the wireframe
    CHECK(vv_part_color(p, VesselMode::Wire) == vv_real_color());
    // --vessel-mode names, any case; the old "stage" is not one (main logs a warning and starts on REAL).
    CHECK(parse_vessel_mode("heat") == VesselMode::Heat && parse_vessel_mode("STATE") == VesselMode::State);
    CHECK(parse_vessel_mode("Real") == VesselMode::Real && parse_vessel_mode("wire") == VesselMode::Wire);
    CHECK(!parse_vessel_mode("stage") && !parse_vessel_mode("") && !parse_vessel_mode("fuelx"));
}

TEST(vessel_wire_projection_spins_without_changing_size) {
    auto w = demo_vessel_wire();
    CHECK(w != nullptr);
    if (!w) return;
    double scale = 0;
    for (double spin : {0.0, 37.0, 90.0, 211.0}) {
        const WireProjection p = fit_vessel_wire(*w, 10, 20, 300, 500, spin);
        if (scale == 0) scale = p.scale;
        CHECK(std::fabs(p.scale - scale) < 1e-9);  // never pumps while it turns
        for (const Vec3f& q : w->points) {         // and everything stays inside
            const Point2 s = p(q[0], q[1], q[2]);
            CHECK(s.first >= 10 && s.first <= 310 && s.second >= 20 && s.second <= 520);
        }
    }
    // Spin 0, tilt -15 degrees: the nose (top) projects above the engines, x stays x.
    const WireProjection p = fit_vessel_wire(*w, 0, 0, 300, 500, 0);
    CHECK(p(0, 1, 0).second < p(0, -9, 0).second);
    CHECK(p(1, 0, 0).first > p(0, 0, 0).first);
    // A quarter turn about y moves +x towards +z (Unity's Euler(0, 90, 0) maps x to -z): x on screen comes from z.
    const WireProjection q = fit_vessel_wire(*w, 0, 0, 300, 500, 90);
    CHECK(std::fabs(q(0, 0, 1).first - q(0, 0, 0).first - q.scale) < 1e-6);
}

TEST(vessel_wire_raster_draws_clipped_one_pixel_lines) {
    WireRaster r;
    r.resize(20, 10);
    CHECK_EQ(r.at(5, 5), 0xFF000000u);
    r.line(-10, 5, 30, 5, 0xFFFF0000u);  // clipped both ends
    for (int x = 0; x < 20; ++x) CHECK_EQ(r.at(x, 5), 0xFFFF0000u);
    CHECK_EQ(r.at(5, 4), 0xFF000000u);   // one pixel thick
    r.line(0, 0, 19, 9, 0xFF00FF00u);    // a diagonal touches both corners
    CHECK(r.at(0, 0) == 0xFF00FF00u && r.at(19, 9) == 0xFF00FF00u);
    r.line(-5, -5, -1, -1, 0xFFFFFFFFu);  // entirely outside
    r.line(std::nan(""), 0, 5, 5, 0xFFFFFFFFu);
    r.fill_rect(18, 8, 10, 10, 0xFF0000FFu);
    CHECK(r.at(19, 9) == 0xFF0000FFu);
    // The demo vessel in every mode draws every edge plus cones and the marker; the colours follow the mode.
    auto w = embedded_vessel_wire();
    if (!w) return;
    WireRaster big;
    big.resize(400, 600);
    for (int m = 0; m < VESSEL_MODES; ++m) {
        const size_t lines = draw_vessel_wire(big, *w, static_cast<VesselMode>(m), 30, .25, 6);
        CHECK_EQ(lines, w->edges.size() + 3 * 12 + 8);  // three firing engines (12 lines each), the CoM marker
    }
    size_t magenta = 0;
    for (int y = 0; y < 600; ++y)
        for (int x = 0; x < 400; ++x) magenta += big.at(x, y) == 0xFFFF00FFu;
    CHECK(magenta > 20);  // STATE: the root pod (and the CoM marker) in magenta
}

TEST(vessel_wire_raster_cost_for_the_edge_budget) {
    // The plugin's vessel budget (VesselWireFormat.VesselEdgeBudget = 16000 edges) on a 700 x 900 raster: the time
    // goes into the bench log for docs/hmi.rst; the Pi is several times slower than the PC.
    // A mesh-like vessel: 30 rings of 300 points up a 15 m, 4 m wide stack, edges to the ring and row neighbours.
    VesselWire w;
    w.parts.push_back(WirePart{});
    for (int i = 0; i < 9000; ++i) {
        const double a = (i % 300) * 2 * PI / 300, h = (i / 300) * .5;
        w.points.push_back({float(std::cos(a) * 2), float(h), float(std::sin(a) * 2)});
    }
    for (uint32_t i = 0; i < 8000; ++i) w.edges.push_back({i, i % 300 == 299 ? i - 299 : i + 1}), w.edges.push_back({i, i + 300});
    w.parts[0].edges = 16000;
    w.radius = 2, w.half_height = 7.5, w.cy = 7.5;
    WireRaster r;
    r.resize(700, 900);
    const auto t0 = std::chrono::steady_clock::now();
    const int runs = 10;
    for (int i = 0; i < runs; ++i) draw_vessel_wire(r, w, VesselMode::Fuel, i * 10.0, 0, 6);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / runs;
    std::printf("VESSEL_WIRE_RASTER_MS %.2f (16000 edges, 700x900)\n", ms);
    CHECK(ms < 200);
    if (auto kx = demo_vessel_wire()) {  // the Kerbal X demo on a 1920x1080 VESSEL scene's drawing
        WireRaster big;
        big.resize(1100, 830);
        const auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < runs; ++i) draw_vessel_wire(big, *kx, VesselMode::State, i * 10.0, 0, 6);
        const double kms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count() / runs;
        std::printf("VESSEL_WIRE_RASTER_MS %.2f (Kerbal X, %zu edges, 1100x830)\n", kms, kx->edges.size());
        CHECK(kms < 200);
    }
}

TEST(vessel_wire_poller_fetches_the_geometry_only_on_a_new_revision) {
    std::mutex m;
    int geometry_calls = 0;
    std::string revision = "12";
    bool missing = false;
    const std::string geometry(demo_vessel_wire_text()), state(demo_vessel_wire_state_text());
    auto with_rev = [&](std::string text) { return text.replace(text.find("rev=12"), 6, "rev=" + revision); };
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        std::lock_guard<std::mutex> lock(m);
        if (missing) return {"", false, "Procedure \"VesselWireState\" not found, in service \"KSPHMIFlight\""};
        if (proc == "VesselWireState") return FakeResult{pb::enc_string(with_rev(state))};
        if (proc == "VesselWire") return ++geometry_calls, FakeResult{pb::enc_string(with_rev(geometry))};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    VesselWirePoller poller(0.5, 5.0);
    auto wire = poller.poll(c, 0);
    CHECK(wire && wire->parts.size() == 18 && wire->engines[0].thrust == 850 && wire->com_known);
    CHECK(poller.poll(c, 0.2) == wire);  // within the period: no call
    poller.poll(c, 1.0);
    poller.poll(c, 2.0);
    CHECK_EQ(poller.geometry_fetches, 1);  // same revision: state only
    {
        std::lock_guard<std::mutex> lock(m);
        revision = "13";  // staging, or the plugin's settle re-measure: new geometry
    }
    CHECK(poller.poll(c, 3.0) && poller.poll(c, 3.0)->revision == 13);
    CHECK_EQ(poller.geometry_fetches, 2);
    {
        std::lock_guard<std::mutex> lock(m);
        missing = true;  // KSPSerialIO.Hmi.dll older than 0.19.10.0: the caller falls back to the side view
    }
    CHECK(!poller.poll(c, 4.0) && !poller.problem().empty());
    CHECK(!poller.poll(c, 5.0));  // retried only after 5 s
    {
        std::lock_guard<std::mutex> lock(m);
        missing = false;
    }
    CHECK(poller.poll(c, 9.1) != nullptr && poller.problem().empty());
}

TEST(vessel_model_fixture_parses_with_checked_keys) {
    CHECK_EQ(fnv64_hex(""), std::string("cbf29ce484222325"));
    CHECK_EQ(fnv64_hex("a"), std::string("af63dc4c8601ec8c"));
    const std::string text = read_data("vessel_model_v1.txt");  // written by the plugin's VesselModelFormat
    auto model = parse_model_bundle(text);
    CHECK(model.has_value());
    if (!model) return;
    CHECK_EQ(model->revision(), 12u);
    CHECK_EQ(model->manifest.parts, 18);
    CHECK_EQ(model->manifest.instances.size(), size_t(18));
    CHECK_EQ(model->textures.size(), size_t(2));
    CHECK(model->meshes.size() < 18);  // the boosters share their meshes
    CHECK_EQ(model->manifest.instances[12].mesh, model->manifest.instances[15].mesh);
    CHECK(std::fabs(model->manifest.instances[0].m[10] + 9.4f) < 1e-4f);  // translation in metres
    CHECK_EQ(model->manifest.instances[3].materials[0].texture, std::string("-"));
    CHECK(model->manifest.instances[3].materials[0].color == (Rgb{0xC0, 0x40, 0x20}));
    for (const auto& [key, tex] : model->textures) CHECK(tex->w == 16 && tex->h == 16 && tex->argb.size() == 256);
    for (const auto& [key, mesh] : model->meshes) {
        CHECK(mesh->nrm.size() == mesh->pos.size() && mesh->uv.size() == mesh->pos.size() && mesh->triangles() > 0);
        for (const auto& n : mesh->nrm) CHECK(std::fabs(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] - 1) < 1e-3f);
    }
    // A changed byte breaks the key: the text is refused (a corrupt disk cache entry is fetched again).
    const size_t at = text.find("v=1 mesh=");
    std::string mesh_text = text.substr(at, text.find("\nv=1 ", at) + 1 - at), bad = mesh_text;
    CHECK(parse_model_mesh(mesh_text).has_value());
    bad[bad.find("p=") + 3] = bad[bad.find("p=") + 3] == '1' ? '2' : '1';
    CHECK(!parse_model_mesh(bad).has_value());
    CHECK(!parse_model_manifest("v=1 rev=1 parts=1 instances=1\ni=1,0123456789abcdef,1:0:0:0:1:0:0:0:1,0:0:0,-/ffffff\n"));  // part
    CHECK(!parse_model_manifest("v=1 rev=1 parts=1 instances=2\ni=0,0123456789abcdef,1:0:0:0:1:0:0:0:1,0:0:0,-/ffffff\n"));  // count
    auto empty = parse_model_manifest("v=1 rev=5 parts=0 instances=0 meshes=0 textures=0 tris=0\n");
    CHECK(empty && empty->revision == 5 && empty->instances.empty());
    // The --demo model: the synthetic Kerbal X (tools/vessel_model_fixture.py), the demo wireframe's revision and parts.
    auto demo = demo_vessel_model();
    auto wire = demo_vessel_wire();
    CHECK(demo && wire && demo == demo_vessel_model());
    if (demo && wire) CHECK(demo->revision() == wire->revision && size_t(demo->manifest.parts) == wire->parts.size());
}

TEST(vessel_model_bmp_decoding) {
    // 2 x 2, bottom-up: bottom row red, green; top row blue, white (rows padded to 8 bytes).
    std::string bmp(54 + 16, '\0');
    auto le = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) bmp[at + size_t(i)] = char(v >> (8 * i)); };
    bmp[0] = 'B', bmp[1] = 'M';
    le(2, 70), le(10, 54), le(14, 40), le(18, 2), le(22, 2);
    bmp[26] = 1, bmp[28] = 24;
    const unsigned char px[16] = {0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0};
    for (int i = 0; i < 16; ++i) bmp[54 + size_t(i)] = char(px[i]);
    auto t = decode_bmp(bmp);
    CHECK(t && t->w == 2 && t->h == 2);
    if (t) CHECK(t->argb[0] == 0xFF0000FFu && t->argb[1] == 0xFFFFFFFFu && t->argb[2] == 0xFFFF0000u && t->argb[3] == 0xFF00FF00u);
    CHECK(!decode_bmp(bmp.substr(0, 60)));  // truncated
}

TEST(vessel_model_geometry_culls_back_faces_and_sorts_far_first) {
    // A unit cube wound as Unity's front faces (Cross(b - a, c - a) outward) seen from the side: three faces visible.
    std::string body = "b=-500000:-500000:-500000:500000:500000:500000\np=";
    const int c[8][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}};
    for (int i = 0; i < 8; ++i) body += fmt::str("%s%d:%d:%d", i ? "," : "", c[i][0] * 65535, c[i][1] * 65535, c[i][2] * 65535);
    body += "\nn=\nu=\nt=";
    // Faces (outward normal = Cross(b - a, c - a)): -z, +z, -y, +y, -x, +x.
    const int f[12][3] = {{0, 2, 1}, {1, 2, 3}, {4, 5, 6}, {5, 7, 6}, {0, 1, 4}, {1, 5, 4},
                          {2, 6, 3}, {3, 6, 7}, {0, 4, 2}, {2, 4, 6}, {1, 3, 5}, {3, 7, 5}};
    for (int i = 0; i < 12; ++i) body += fmt::str("%s%d:%d:%d", i ? "," : "", f[i][0], f[i][1], f[i][2]);
    body += "\n";
    const std::string key = fnv64_hex(body);
    auto mesh = parse_model_mesh("v=1 mesh=" + key + " verts=8 tris=12 subs=1\n" + body);
    CHECK(mesh.has_value());
    if (!mesh) return;
    VesselModel model;
    model.manifest.revision = 1, model.manifest.parts = 1;
    ModelInstance inst;
    inst.mesh = key;
    inst.materials.push_back(ModelMaterial{"-", Rgb{200, 200, 200}});
    model.manifest.instances.push_back(inst);
    model.meshes[key] = std::make_shared<const ModelMesh>(*mesh);
    const ModelGeometry g = build_model_geometry(model);
    CHECK_EQ(g.tris.size(), size_t(36));
    CHECK_EQ(g.atlas_size, 128);  // one white cell
    VesselWire wire;
    wire.parts.push_back(WirePart{});
    wire.radius = 1, wire.half_height = 1;
    ModelFrame frame;
    for (double spin : {0.0, 30.0, 135.0}) {
        project_model(g, wire, VesselMode::Fuel, fit_vessel_wire(wire, 0, 0, 200, 200, spin), frame);
        // Seen from above at an angle: the top and one or two sides; never more than three faces.
        CHECK(frame.indices.size() >= 6 * 2 && frame.indices.size() <= 6 * 3);
        CHECK_EQ(frame.culled + frame.indices.size() / 3, size_t(12));
    }
    // The top face (+y) is lit and visible from above.
    project_model(g, wire, VesselMode::Fuel, fit_vessel_wire(wire, 0, 0, 200, 200, 0), frame);
    bool top = false;
    for (size_t i = 0; i + 2 < frame.indices.size(); i += 3)
        top |= frame.indices[i] >= 0 && g.pos[size_t(frame.indices[i])][1] > .4f && g.pos[size_t(frame.indices[i + 1])][1] > .4f &&
               g.pos[size_t(frame.indices[i + 2])][1] > .4f;
    CHECK(top);
    // A mirrored placement (negative determinant) keeps the outside facing out.
    model.manifest.instances[0].m = {-1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    const ModelGeometry mirrored = build_model_geometry(model);
    project_model(mirrored, wire, VesselMode::Fuel, fit_vessel_wire(wire, 0, 0, 200, 200, 30), frame);
    CHECK(frame.indices.size() >= 6 * 2 && frame.indices.size() <= 6 * 3);
}

TEST(vessel_model_sorts_by_the_nearest_corner) {
    // A tank's near wall (one tall quad facing the viewer on -z) and a small piece of its interior behind it near the
    // top (a dome seen through the open top): seen from above, the interior's centre is nearer than the wall's (it is
    // higher), so a sort by centres drew it over the wall (a live tank, 2026-12-04); the wall's top corners are nearer
    // still, so it must be drawn last.
    const std::string body = "b=-500000:-1500000:-1000000:500000:1500000:-900000\n"
                             "p=0:0:0,0:65535:0,65535:0:0,65535:65535:0,26214:63350:65535,26214:64443:65535,39321:63350:65535\n"
                             "n=\nu=\nt=0:1:2,2:1:3,4:5:6\n";
    const std::string key = fnv64_hex(body);
    auto mesh = parse_model_mesh("v=1 mesh=" + key + " verts=7 tris=3 subs=1\n" + body);
    CHECK(mesh.has_value());
    if (!mesh) return;
    VesselModel model;
    model.manifest.revision = 1, model.manifest.parts = 1;
    ModelInstance inst;
    inst.mesh = key;
    inst.materials.push_back(ModelMaterial{});
    model.manifest.instances.push_back(inst);
    model.meshes[key] = std::make_shared<const ModelMesh>(*mesh);
    const ModelGeometry g = build_model_geometry(model);
    VesselWire wire;
    wire.parts.push_back(WirePart{});
    wire.radius = 1, wire.half_height = 1.5;
    const WireProjection proj = fit_vessel_wire(wire, 0, 0, 300, 400, 0);
    auto depth = [&](const Vec3f& p) {  // project_model's view depth
        const double dx = p[0] - proj.cx, dy = p[1] - proj.cy, dz = p[2] - proj.cz, z1 = -dx * proj.sn + dz * proj.cs;
        return dy * proj.st + z1 * proj.ct;
    };
    auto centre = [&](size_t t) { return (depth(g.pos[g.tris[t]]) + depth(g.pos[g.tris[t + 1]]) + depth(g.pos[g.tris[t + 2]])) / 3; };
    CHECK(centre(6) < centre(0) && centre(6) < centre(3));  // the case: the interior's centre is the nearer one
    ModelFrame frame;
    project_model(g, wire, VesselMode::Real, proj, frame);
    CHECK_EQ(frame.indices.size(), size_t(9));
    CHECK(frame.indices.size() == 9 && frame.indices[0] == int(g.tris[6]));  // the interior first, under the wall
}

TEST(vessel_model_depth_buffer_resolves_interpenetrating_quads) {
    // Two quads over the same 40 x 20 pixels that pass through each other halfway: red is nearer on the left, green on
    // the right (a shell around another part, an interstage through an engine mount). No drawing order is right for
    // both halves (the painter's sort), the z-buffer is right per pixel, whichever comes first.
    auto quad = [](ModelFrame& f, float z_left, float z_right, uint8_t r, uint8_t g, bool front) {
        const int base = int(f.verts.size());
        const float xs[4] = {0, 40, 40, 0}, ys[4] = {0, 0, 20, 20};
        for (int k = 0; k < 4; ++k) {
            f.verts.push_back(ModelVertex{xs[k], ys[k], r, g, 0, 255, .5f, .5f});
            f.z.push_back(xs[k] < 1 ? z_left : z_right);
            f.back.push_back({uint8_t(r / 2), uint8_t(g / 2), 0});
        }
        // Clockwise on screen with y down (Unity's front face) or the other way round (seen from behind).
        const int order[6] = {0, 1, 2, 0, 2, 3}, reversed[6] = {0, 2, 1, 0, 3, 2};
        for (int k = 0; k < 6; ++k) f.indices.push_back(base + (front ? order[k] : reversed[k]));
    };
    for (bool red_first : {true, false}) {
        ModelFrame f;
        f.depth_buffered = true;
        if (red_first) quad(f, 0, 10, 255, 0, true), quad(f, 10, 0, 0, 255, true);
        else quad(f, 10, 0, 0, 255, true), quad(f, 0, 10, 255, 0, true);
        ModelRaster r;
        r.resize(40, 20);
        rasterize_model(f, nullptr, 0, r);
        CHECK_EQ(r.color[size_t(10 * 40 + 5)], 0xFFFF0000u);   // left: red is nearer
        CHECK_EQ(r.color[size_t(10 * 40 + 34)], 0xFF00FF00u);  // right: green is nearer
        CHECK(r.drawn.x0 == 0 && r.drawn.y0 == 0 && r.drawn.x1 == 40 && r.drawn.y1 == 20);
        CHECK_EQ(r.pixels <= size_t(2 * 40 * 20), true);
    }
    // Every pixel of a quad (two triangles sharing a diagonal) is drawn exactly once: no cracks, no double edges.
    {
        ModelFrame f;
        f.depth_buffered = true;
        quad(f, 5, 5, 200, 200, true);
        ModelRaster r;
        r.resize(64, 32);
        rasterize_model(f, nullptr, 0, r);
        CHECK_EQ(r.pixels, size_t(40 * 20));
        // Drawn again somewhere else: the old rectangle is cleared and both are uploaded.
        for (auto& v : f.verts) v.x += 10;
        r.dirty = {};
        rasterize_model(f, nullptr, 0, r);
        CHECK_EQ(r.color[size_t(5 * 64 + 2)], 0xFF000000u);
        CHECK(r.dirty.x0 == 0 && r.dirty.x1 == 50 && r.drawn.x0 == 10);
    }
    // A panel seen from behind at the same depth as a front face loses (a two-sided panel never z-fights), and on its
    // own it is drawn with its colours lit from behind.
    {
        ModelFrame f;
        f.depth_buffered = true;
        quad(f, 5, 5, 0, 200, false);  // first, so only the bias can let the front face win
        quad(f, 5, 5, 200, 0, true);
        ModelRaster r;
        r.resize(40, 20);
        rasterize_model(f, nullptr, 0, r);
        CHECK_EQ(r.color[size_t(10 * 40 + 20)], 0xFFC80000u);
        ModelFrame b;
        b.depth_buffered = true;
        quad(b, 5, 5, 0, 200, false);
        rasterize_model(b, nullptr, 0, r);
        CHECK_EQ(r.color[size_t(10 * 40 + 20)], 0xFF006400u);
    }
}

TEST(vessel_model_depth_buffered_frames_keep_back_faces_lit_from_inside) {
    // One single-sided quad (a fairing panel) facing away from the viewer: the painter's frame culls it (seen from
    // inside it vanished or, behind other parts, left holes), the depth-buffered frame keeps it with a lit back colour.
    const std::string body = "b=-500000:-500000:0:500000:500000:0\np=0:0:0,0:65535:0,65535:0:0,65535:65535:0\n"
                             "n=0:0:127,0:0:127,0:0:127,0:0:127\nu=\nt=0:1:2,2:1:3\n";
    const std::string key = fnv64_hex(body);
    auto mesh = parse_model_mesh("v=1 mesh=" + key + " verts=4 tris=2 subs=1\n" + body);
    CHECK(mesh.has_value());
    if (!mesh) return;
    VesselModel model;
    model.manifest.revision = 1, model.manifest.parts = 1;
    ModelInstance inst;
    inst.mesh = key;
    inst.materials.push_back(ModelMaterial{"-", Rgb{255, 255, 255}});
    model.manifest.instances.push_back(inst);
    model.meshes[key] = std::make_shared<const ModelMesh>(*mesh);
    const ModelGeometry g = build_model_geometry(model);
    VesselWire wire;
    wire.parts.push_back(WirePart{});
    wire.radius = 1, wire.half_height = 1;
    const WireProjection proj = fit_vessel_wire(wire, 0, 0, 100, 100, 0);
    ModelFrame painter, depth;
    project_model(g, wire, VesselMode::Real, proj, painter);
    project_model(g, wire, VesselMode::Real, proj, depth, true);
    // Which side faces the viewer depends on the quad's winding: exactly one of front / back drew it in the painter's.
    const bool culled = painter.indices.empty();
    CHECK_EQ(depth.indices.size(), size_t(6));
    CHECK(depth.depth_buffered && depth.z.size() == depth.verts.size() && depth.back.size() == depth.verts.size());
    ModelRaster r;
    r.resize(100, 100);
    rasterize_model(depth, g.atlas.data(), g.atlas_size, r);
    CHECK(r.pixels > 500);
    if (culled) {  // seen from behind: drawn, and not black
        const uint32_t c = r.color[size_t(r.drawn.y0 + r.drawn.y1) / 2 * 100 + size_t(r.drawn.x0 + r.drawn.x1) / 2];
        CHECK((c & 0xFF) > 60);
    }
    // Front and back colours are the two sides' lighting: they differ (the light is not edge-on).
    bool differs = false;
    for (size_t i = 0; i < depth.verts.size(); ++i) differs |= depth.verts[i].r != depth.back[i][0];
    CHECK(differs);
}

TEST(vessel_model_cuts_triangles_across_texture_repeats) {
    // KSP tiles textures (UV past 1); one atlas cell cannot repeat, so a triangle across u = 1 or v = 1 is cut along it
    // and each piece samples its own repeat of the cell: no piece may span the cell edge to edge (the old clamp
    // smeared the cell's last column over the whole rest of the triangle).
    const std::string body = "b=0:0:0:1000000:1000000:0\np=0:0:0,65535:0:0,0:65535:0\nn=0:0:-127,0:0:-127,0:0:-127\n"
                             "u=2048:0,10240:0,2048:6144\nt=0:2:1\n";  // u 0.5 .. 2.5 across, v 0 .. 1.5 up
    const std::string key = fnv64_hex(body);
    auto mesh = parse_model_mesh("v=1 mesh=" + key + " verts=3 tris=1 subs=1\n" + body);
    CHECK(mesh.has_value());
    if (!mesh) return;
    VesselModel model;
    model.manifest.revision = 1, model.manifest.parts = 1;
    ModelInstance inst;
    inst.mesh = key;
    inst.materials.push_back(ModelMaterial{"00000000000000aa", Rgb{255, 255, 255}});
    model.manifest.instances.push_back(inst);
    model.meshes[key] = std::make_shared<const ModelMesh>(*mesh);
    ModelTexture t;
    t.key = "00000000000000aa", t.w = t.h = 4, t.argb.assign(16, 0xFF336699u);
    model.textures[t.key] = std::make_shared<const ModelTexture>(t);
    const ModelGeometry g = build_model_geometry(model);
    CHECK(g.cut_triangles >= 4 && g.tris.size() / 3 >= 4);
    // Every piece's UVs lie inside cell 1 and no piece spans more than one repeat.
    const float cell0 = float(g.atlas_cell) / float(g.atlas_size);
    double area = 0;
    for (size_t i = 0; i + 2 < g.tris.size(); i += 3) {
        float u0 = 1, u1 = 0;
        for (int k = 0; k < 3; ++k) {
            const auto& uv = g.uv[g.tris[i + size_t(k)]];
            CHECK(uv[0] >= cell0 - 1e-6f && uv[0] <= 2 * cell0 + 1e-6f && uv[1] >= 0 && uv[1] <= cell0 + 1e-6f);
            u0 = std::min(u0, uv[0]), u1 = std::max(u1, uv[0]);
        }
        CHECK(u1 - u0 <= cell0 + 1e-5f);
        const Vec3f &a = g.pos[g.tris[i]], &b = g.pos[g.tris[i + 1]], &c = g.pos[g.tris[i + 2]];
        area += std::fabs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 2;
    }
    CHECK(std::fabs(area - .5) < 1e-3);  // the pieces cover the triangle exactly (1 m right triangle)
    // Winding kept: the pieces turn the same way as the triangle (0, 2, 1), clockwise in x / y.
    for (size_t i = 0; i + 2 < g.tris.size(); i += 3) {
        const Vec3f &a = g.pos[g.tris[i]], &b = g.pos[g.tris[i + 1]], &c = g.pos[g.tris[i + 2]];
        CHECK((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) < 0);
    }
}

TEST(vessel_model_tints_and_atlas) {
    auto model = parse_model_bundle(read_data("vessel_model_v1.txt"));
    auto wire = parse_vessel_wire(read_data("vessel_wire_v1.txt"));
    CHECK(model && wire && apply_vessel_wire_state(*wire, read_data("vessel_wire_state_v1.txt")));
    if (!model || !wire) return;
    const ModelGeometry g = build_model_geometry(*model);
    CHECK_EQ(g.textures, size_t(2));
    CHECK(g.atlas_size >= 2 * g.atlas_cell && g.atlas.size() == size_t(g.atlas_size) * size_t(g.atlas_size));
    for (const auto& uv : g.uv) CHECK(uv[0] > 0 && uv[0] < 1 && uv[1] > 0 && uv[1] < 1);
    CHECK(model_tint(Rgb{255, 0, 0}) == (Rgb{255, 77, 77}));
    ModelFrame fuel, heat, real;
    const auto proj = fit_vessel_wire(*wire, 0, 0, 400, 600, 20);
    project_model(g, *wire, VesselMode::Fuel, proj, fuel);
    project_model(g, *wire, VesselMode::Heat, proj, heat);
    project_model(g, *wire, VesselMode::Real, proj, real);
    CHECK(!fuel.indices.empty() && fuel.indices == heat.indices && real.indices == fuel.indices);  // same view, other colours
    bool differs = false;
    for (size_t i = 0; i < fuel.verts.size(); ++i) differs |= fuel.verts[i].g != heat.verts[i].g;
    CHECK(differs);
    // REAL: the material colour times the light only, so grey materials stay grey (no tint).
    bool grey = true;
    for (size_t i = 0; i < real.verts.size(); ++i)
        if (g.base[i].r == g.base[i].g && g.base[i].g == g.base[i].b) grey &= real.verts[i].r == real.verts[i].g && real.verts[i].g == real.verts[i].b;
    CHECK(grey);
    for (const auto& v : fuel.verts) CHECK(v.x > -1 && v.x < 401 && v.y > -1 && v.y < 601);
}

TEST(vessel_model_projection_cost_for_the_triangle_budget) {
    // The plugin's vessel budget (VesselModelFormat.VesselTriangleBudget = 60000) and the Kerbal X demo: the time per
    // projection (transform, light, cull, sort) goes into the bench log for docs/hmi.rst.
    VesselModel big;
    big.manifest.revision = 1, big.manifest.parts = 1;
    std::string body = "b=-2000000:0:-2000000:2000000:15000000:2000000\np=";
    const int ring = 200, rings = 151;  // 200 x 150 quads = 60000 triangles
    for (int r = 0; r < rings; ++r)
        for (int k = 0; k < ring; ++k) {
            const double a = 2 * PI * k / ring;
            body += fmt::str("%s%d:%d:%d", r || k ? "," : "", int(32767.5 + 32767 * std::cos(a)), r * 65535 / (rings - 1),
                             int(32767.5 + 32767 * std::sin(a)));
        }
    body += "\nn=\nu=\nt=";
    bool first = true;
    for (int r = 0; r + 1 < rings; ++r)
        for (int k = 0; k < ring; ++k) {
            const int a = r * ring + k, b = r * ring + (k + 1) % ring, c2 = a + ring, d = b + ring;
            body += fmt::str("%s%d:%d:%d,%d:%d:%d", first ? "" : ",", a, c2, d, a, d, b);
            first = false;
        }
    body += "\n";
    const std::string key = fnv64_hex(body);
    auto mesh = parse_model_mesh(fmt::str("v=1 mesh=%s verts=%d tris=%d subs=1\n", key.c_str(), ring * rings, 2 * ring * (rings - 1)) + body);
    CHECK(mesh.has_value());
    if (!mesh) return;
    ModelInstance inst;
    inst.mesh = key;
    inst.materials.push_back(ModelMaterial{});
    big.manifest.instances.push_back(inst);
    big.meshes[key] = std::make_shared<const ModelMesh>(std::move(*mesh));
    VesselWire w;
    w.parts.push_back(WirePart{});
    w.radius = 2, w.half_height = 7.5, w.cy = 7.5;
    const ModelGeometry g = build_model_geometry(big);
    ModelFrame frame;
    const int runs = 10;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < runs; ++i) project_model(g, w, VesselMode::Fuel, fit_vessel_wire(w, 0, 0, 700, 900, i * 10.0), frame);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / runs;
    std::printf("VESSEL_MODEL_PROJECT_MS %.2f (%zu triangles, %zu drawn)\n", ms, g.tris.size() / 3, frame.indices.size() / 3);
    CHECK(ms < 400);
    if (auto kx = demo_vessel_model(); kx && demo_vessel_wire()) {
        const auto t1 = std::chrono::steady_clock::now();
        const ModelGeometry kg = build_model_geometry(*kx);
        const double build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        const auto t2 = std::chrono::steady_clock::now();
        for (int i = 0; i < runs; ++i)
            project_model(kg, *demo_vessel_wire(), VesselMode::State, fit_vessel_wire(*demo_vessel_wire(), 0, 0, 1100, 830, i * 10.0), frame);
        const double kms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count() / runs;
        std::printf("VESSEL_MODEL_PROJECT_MS %.2f (Kerbal X, %zu triangles, %zu drawn; built in %.1f ms)\n", kms,
                    kg.tris.size() / 3, frame.indices.size() / 3, build_ms);
        // Depth-buffered: projection with two-sided light, then the z-buffer into the Pi's VESSEL plot (1500 x 1170 at
        // 2520 x 1680). KSPHMI_DEMO_VESSEL=<dump dir> measures a dumped live vessel instead of the Kerbal X.
        ModelRaster raster;
        raster.resize(1500, 1170);
        double project_z = 0, raster_ms = 0;
        for (int i = 0; i < runs; ++i) {
            const auto a = std::chrono::steady_clock::now();
            project_model(kg, *demo_vessel_wire(), VesselMode::Real, fit_vessel_wire(*demo_vessel_wire(), 0, 0, 1500, 1170, i * 10.0),
                          frame, true);
            const auto b = std::chrono::steady_clock::now();
            rasterize_model(frame, kg.atlas.data(), kg.atlas_size, raster);
            raster.dirty = {};
            project_z += std::chrono::duration<double, std::milli>(b - a).count();
            raster_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b).count();
        }
        std::printf("VESSEL_MODEL_ZBUFFER_MS project %.2f raster %.2f (1500x1170, %zu triangles, %zu covering, %zu pixels)\n",
                    project_z / runs, raster_ms / runs, kg.tris.size() / 3, raster.triangles, raster.pixels);
        CHECK(raster.pixels > 0);
    }
}

TEST(vessel_model_poller_fetches_missing_keys_once_and_caches_them_on_disk) {
    const std::string bundle = read_data("vessel_model_v1.txt");
    std::map<std::string, std::string> texts;
    std::string manifest;
    for (size_t start = 0; start < bundle.size();) {
        const size_t next = bundle.find("\nv=1 ", start), end = next == std::string::npos ? bundle.size() : next + 1;
        const std::string block = bundle.substr(start, end - start);
        if (manifest.empty()) manifest = block;
        else texts[block.substr(block.find('=', 4) + 1, 16)] = block;
        start = end;
    }
    std::mutex m;
    int calls = 0;
    std::string revision = "12";
    bool missing = false;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        std::lock_guard<std::mutex> lock(m);
        if (missing) return {"", false, "Procedure \"VesselModel\" not found, in service \"KSPHMIFlight\""};
        if (proc == "VesselModel") {
            std::string t = manifest;
            return FakeResult{pb::enc_string(t.replace(t.find("rev=12"), 6, "rev=" + revision))};
        }
        if (proc == "VesselModelMesh" || proc == "VesselModelTexture") {
            ++calls;
            const std::string key = args.empty() || args[0].size() < 2 ? "" : args[0].substr(1);  // one length byte
            const auto it = texts.find(key);
            return FakeResult{pb::enc_string(it == texts.end() ? "" : it->second)};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    const std::string dir = std::string(KSPHMI_SOURCE_DIR) + "/../build/test-model-cache-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::remove_all(dir);
    {
        VesselModelPoller poller(dir, 10.0);
        auto model = poller.poll(c, 0, 12);
        CHECK(model && model->revision() == 12 && model->meshes.size() + model->textures.size() == texts.size());
        CHECK_EQ(calls, int(texts.size()));
        CHECK(poller.poll(c, 1, 12) == model);  // complete for this revision: no call at all
        CHECK_EQ(poller.manifest_fetches, 1);
        CHECK(!poller.poll(c, 2, 13));  // the wireframe moved on, the plugin has not finished: wireframe meanwhile
        CHECK(!poller.poll(c, 2.5, 13));  // asked again only after a second
        CHECK_EQ(poller.manifest_fetches, 2);
        {
            std::lock_guard<std::mutex> lock(m);
            revision = "13";
        }
        auto again = poller.poll(c, 3.1, 13);
        CHECK(again && again->revision() == 13);
        CHECK_EQ(calls, int(texts.size()));  // the same keys: nothing fetched again
    }
    {
        VesselModelPoller fresh(dir, 10.0);  // a restart: everything from the disk cache
        auto model = fresh.poll(c, 0, 13);
        CHECK(model != nullptr);
        CHECK_EQ(calls, int(texts.size()));
        CHECK_EQ(fresh.disk_hits, int(texts.size()));
        std::lock_guard<std::mutex> lock(m);
        missing = true;
    }
    {
        VesselModelPoller old(dir, 10.0);  // an older plugin: no model, retried after 30 s
        CHECK(!old.poll(c, 0, 13) && !old.problem().empty());
        CHECK(!old.poll(c, 10, 13));
        CHECK_EQ(old.manifest_fetches, 1);
    }
    std::filesystem::remove_all(dir);
}

TEST(keyboard_maps_ksp_default_flight_keys) {
    Keyboard kb{true};  // the HMI shortcuts on ([input] hmi_shortcuts = true)
    auto key = [](Key k) { return KeyEvent{k}; };
    auto digit = [](int d, bool ctrl = false, bool alt = false) { return KeyEvent{Key::Digit, d, ctrl, alt}; };
    {  // Ctrl+Shift+1 / 2: the terminal, bit8 and bit16 skins; Ctrl+Shift+4 does nothing
        Keyboard chords{true};
        CHECK_EQ(chords.down(KeyEvent{Key::Digit, 1, true, false, true}, 0).skin, std::string("terminal"));
        CHECK_EQ(chords.down(KeyEvent{Key::Digit, 2, true, false, true}, 0).skin, std::string("bit8"));
        CHECK_EQ(chords.down(KeyEvent{Key::Digit, 3, true, false, true}, 0).skin, std::string("bit16"));
        CHECK(chords.down(KeyEvent{Key::Digit, 4, true, false, true}, 0).skin.empty());
        CHECK_EQ(chords.down(KeyEvent{Key::Digit, 1, true}, 0).skin, std::string("classic"));  // Ctrl+1..5 as before
        CHECK_EQ(chords.down(KeyEvent{Key::Digit, 5, true}, 0).skin, std::string("ksp2"));
    }
    auto only = [](const KeyResult& r, Command c) { return r.commands.size() == 1 && r.commands[0] == c; };
    // One-shot keys, as KSP binds them
    CHECK(only(kb.down(key(Key::T), 0), Command{Command::ToggleSas}));
    CHECK(kb.down(key(Key::T), 0).commands.empty());  // still held: auto-repeat is no new press
    kb.up(key(Key::T), 0);
    CHECK(only(kb.down(key(Key::R), 0), Command{Command::ToggleRcs}));
    CHECK(only(kb.down(key(Key::Z), 0), Command{Command::ThrottleFull}));
    CHECK(only(kb.down(key(Key::X), 0), Command{Command::ThrottleCut}));
    CHECK(only(kb.down(key(Key::Space), 0), Command{Command::Stage}));
    CHECK(only(kb.down(key(Key::Backspace), 0), Command{Command::Abort}));
    CHECK(only(kb.down(key(Key::Period), 0), Command{Command::WarpUp}));
    CHECK(only(kb.down(key(Key::Slash), 0), Command{Command::WarpStop}));
    CHECK(only(kb.down(key(Key::F5), 0), Command{Command::Quicksave}));
    CHECK(only(kb.down(key(Key::M), 0), Command{Command::ToggleMap}));
    // Held B = brakes while held; held F = SAS inverted while held
    CHECK(only(kb.down(key(Key::B), 0), Command{Command::SetBrakes, 1}));
    CHECK(only(kb.up(key(Key::B), 0), Command{Command::SetBrakes, 0}));
    CHECK(only(kb.down(key(Key::F), 0), Command{Command::ToggleSas}));
    CHECK(only(kb.up(key(Key::F), 0), Command{Command::ToggleSas}));
    // Digits: action groups (0 = group 10); Alt+digit SAS modes in the HMI button order; Ctrl+1/2 skins
    CHECK(only(kb.down(digit(1), 0), Command{Command::ActionGroup, 1}));
    CHECK(only(kb.down(digit(0), 0), Command{Command::ActionGroup, 0}));
    CHECK_EQ(command_name(Command{Command::ActionGroup, 0}), "action group 10");
    CHECK(only(kb.down(digit(2, false, true), 0), Command{Command::SasMode, 2}));  // PRO = kRPC Prograde
    CHECK(only(kb.down(digit(0, false, true), 0), Command{Command::SasMode, 1}));  // NODE = kRPC Maneuver
    CHECK(only(kb.down(digit(6, false, true), 0), Command{Command::SasMode, 6}));  // R+ = kRPC Radial
    CHECK_EQ(kb.down(digit(1, true), 0).skin, "classic");
    CHECK_EQ(kb.down(digit(2, true), 0).skin, "apollo");
    CHECK_EQ(kb.down(digit(3, true), 0).skin, "steampunk");
    CHECK_EQ(kb.down(digit(4, true), 0).skin, "ksp1");
    CHECK_EQ(kb.down(digit(5, true), 0).skin, "ksp2");
    CHECK(kb.down(digit(4, true), 0).commands.empty());
    CHECK(kb.down(digit(5, true), 0).commands.empty());
    CHECK(kb.down(digit(3, true), 0).commands.empty());
    CHECK(kb.down(digit(2, true), 0).commands.empty());
    CHECK(kb.down(digit(0, true), 0).vessel_mode);  // Ctrl+0: the next VESSEL mode
    CHECK(kb.down(digit(0, true), 0).commands.empty());
    CHECK(kb.down(key(Key::Escape), 0).quit);
    CHECK(kb.down(key(Key::Q), 0).commands.empty() && !kb.down(key(Key::Q), 0).quit);  // Q is roll left, not quit
    kb.release_all();
    // Axes with KSP's FlightCtrlState signs
    kb.down(key(Key::W), 0), kb.down(key(Key::D), 0), kb.down(key(Key::E), 0);
    kb.down(key(Key::L), 0), kb.down(key(Key::K), 0), kb.down(key(Key::H), 0);
    Held h = kb.held(0);
    CHECK_EQ(h.pitch, -1.f);
    CHECK_EQ(h.yaw, 1.f);
    CHECK_EQ(h.roll, 1.f);
    CHECK_EQ(h.x, -1.f);  // L = translate right
    CHECK_EQ(h.y, 1.f);   // K = translate up (I is down)
    CHECK_EQ(h.z, -1.f);  // H = translate forward
    kb.down(key(Key::S), 0);
    CHECK_EQ(kb.held(0).pitch, 0.f);  // W and S cancel, as in KSP
    CHECK(kb.release_all().commands.empty());
    CHECK(!kb.held(0).axes());
    // Throttle ramp: Shift at once, Ctrl after a short delay, never for a Ctrl+digit chord
    kb.down(key(Key::LeftShift), 0);
    CHECK_EQ(kb.held(0).throttle, 1);
    kb.up(key(Key::LeftShift), 0);
    kb.down(key(Key::LeftCtrl), 10);
    CHECK_EQ(kb.held(10.1).throttle, 0);
    CHECK_EQ(kb.held(10 + Keyboard::CTRL_RAMP_DELAY).throttle, -1);
    kb.up(key(Key::LeftCtrl), 11);
    kb.down(key(Key::LeftCtrl), 20);
    kb.down(digit(1, true), 20.05);
    CHECK_EQ(kb.held(25).throttle, 0);
    kb.up(key(Key::LeftCtrl), 25);
    // F9 quickloads only after being held for a second, once
    kb.down(key(Key::F9), 30);
    CHECK(kb.tick(30.5).commands.empty());
    CHECK(only(kb.tick(31), Command{Command::Quickload}));
    CHECK(kb.tick(32).commands.empty());
    kb.up(key(Key::F9), 32);
    kb.down(key(Key::F9), 40);
    kb.up(key(Key::F9), 40.3);
    CHECK(kb.tick(42).commands.empty());
    // Losing focus releases held brakes and SAS hold
    kb.down(key(Key::B), 50), kb.down(key(Key::F), 50);
    CHECK_EQ(kb.release_all().commands.size(), size_t(2));
}

TEST(keyboard_commands_reach_krpc_like_the_game_keys) {
    std::mutex m;
    std::vector<std::string> calls;
    std::map<std::string, std::string> last_args;  // procedure -> encoded arguments after the object
    bool sas = true, rcs = false, gear = true;
    int warp_mode = 2, rails = 0, physics = 0, max_rails = 7, camera_mode = 0;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        std::lock_guard<std::mutex> lock(m);
        calls.push_back(proc);
        std::string rest;
        for (size_t i = proc.rfind("Control_", 0) == 0 ? 1 : 0; i < args.size(); ++i) rest += args[i];
        last_args[proc] = rest;
        if (proc == "Vessel_get_Control") return {pb::enc_object(42)};
        if (proc == "Control_get_SAS") return {pb::enc_bool(sas)};
        if (proc == "Control_get_RCS") return {pb::enc_bool(rcs)};
        if (proc == "Control_get_Gear") return {pb::enc_bool(gear)};
        if (proc == "Control_set_SAS") return sas = pb::dec_bool(args.at(1)), FakeResult{""};
        if (proc == "Control_set_RCS") return rcs = pb::dec_bool(args.at(1)), FakeResult{""};
        if (proc == "Control_set_Gear") return gear = pb::dec_bool(args.at(1)), FakeResult{""};
        if (proc == "get_WarpMode") return {pb::enc_sint32(warp_mode)};
        if (proc == "get_Camera") return {pb::enc_object(77)};
        if (proc == "Camera_get_Mode") return {pb::enc_sint32(camera_mode)};
        if (proc == "Camera_set_Mode") return camera_mode = pb::dec_sint32(args.at(1)), FakeResult{""};
        if (proc == "get_RailsWarpFactor") return {pb::enc_sint32(rails)};
        if (proc == "get_PhysicsWarpFactor") return {pb::enc_sint32(physics)};
        if (proc == "get_MaximumRailsWarpFactor") return {pb::enc_sint32(max_rails)};
        if (proc == "set_RailsWarpFactor") return rails = pb::dec_sint32(args.at(0)), warp_mode = 0, FakeResult{""};
        if (proc == "set_PhysicsWarpFactor") return physics = pb::dec_sint32(args.at(0)), warp_mode = 1, FakeResult{""};
        for (const char* ok : {"Press", "SetThrottle", "SetAxes", "NudgeThrottle", "Control_set_Brakes",
                               "Control_set_Abort", "Control_ActivateNextStage", "Control_ToggleActionGroup",
                               "Control_set_SASMode", "Quicksave", "Quickload"})
            if (proc == ok) return {""};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    auto args_of = [&](const std::string& proc) {
        std::lock_guard<std::mutex> lock(m);
        return last_args[proc];
    };
    // Flight: one-shot changes through kRPC Control, like the keys and the board's edge toggles
    CHECK_EQ(send_command(c, {Command::ToggleSas}, 7, "flight"), "SAS off");
    CHECK_EQ(send_command(c, {Command::ToggleRcs}, 7, "flight"), "RCS on");
    CHECK_EQ(send_command(c, {Command::ToggleGear}, 7, "flight"), "Gear off");
    CHECK(!sas && rcs && !gear);
    send_command(c, {Command::SetBrakes, 1}, 7, "flight");
    CHECK_EQ(args_of("Control_set_Brakes"), pb::enc_bool(true));
    send_command(c, {Command::ActionGroup, 0}, 7, "flight");
    CHECK_EQ(args_of("Control_ToggleActionGroup"), pb::enc_uint32(0));
    send_command(c, {Command::SasMode, 6}, 7, "flight");
    CHECK_EQ(args_of("Control_set_SASMode"), pb::enc_sint32(6));
    CHECK_EQ(send_command(c, {Command::Stage}, 7, "flight"), "stage");
    // Throttle keys go through the plugin (one-shot), never kRPC's latched Control.Throttle
    send_command(c, {Command::ThrottleFull}, 7, "flight");
    CHECK_EQ(args_of("SetThrottle"), pb::enc_float(1));
    // Time warp: rails where allowed, physics otherwise; physics is stopped through its own factor
    CHECK_EQ(send_command(c, {Command::WarpUp}, 7, "flight"), "time warp rails 1");
    CHECK_EQ(send_command(c, {Command::WarpDown}, 7, "flight"), "time warp rails 0");
    max_rails = 0, warp_mode = 2;
    CHECK_EQ(send_command(c, {Command::WarpUp}, 7, "flight"), "time warp physics 1");
    CHECK_EQ(send_command(c, {Command::WarpUp}, 7, "flight"), "time warp physics 2");
    CHECK_EQ(send_command(c, {Command::WarpStop}, 7, "flight"), "time warp physics 0");
    // M: map view and back, through kRPC's camera mode
    CHECK_EQ(send_command(c, {Command::ToggleMap}, 7, "flight"), "map view");
    CHECK_EQ(camera_mode, 6);
    CHECK_EQ(send_command(c, {Command::ToggleMap}, 7, "flight"), "flight view");
    CHECK_EQ(camera_mode, 0);
    // Held keys: SetAxes with six floats, NudgeThrottle at KSP's rate
    Held h;
    h.pitch = -1, h.z = 1, h.throttle = -1;
    send_held(c, h, 0.1, true);
    CHECK_EQ(args_of("SetAxes"), pb::enc_float(-1) + pb::enc_float(0) + pb::enc_float(0) + pb::enc_float(0) +
                                     pb::enc_float(0) + pb::enc_float(1));
    CHECK_EQ(args_of("NudgeThrottle"), pb::enc_float(float(-KEY_THROTTLE_RATE * 0.1)));
    // VAB: only SAS / RCS, through the board's editor navigation
    CHECK_EQ(send_command(c, {Command::ToggleSas}, 0, "vab"), "SAS pressed in the VAB (next editor screen)");
    CHECK_EQ(args_of("Press"), pb::enc_string("SAS"));
    CHECK_EQ(send_command(c, {Command::ToggleRcs}, 0, "vab"), "RCS pressed in the VAB (previous editor screen)");
    CHECK_EQ(args_of("Press"), pb::enc_string("RCS"));
    // Elsewhere nothing reaches the game
    {
        std::lock_guard<std::mutex> lock(m);
        calls.clear();
    }
    CHECK(send_command(c, {Command::Stage}, 0, "vab").find("ignored") != std::string::npos);
    CHECK(send_command(c, {Command::ToggleSas}, 0, "spacecenter").find("ignored") != std::string::npos);
    {
        std::lock_guard<std::mutex> lock(m);
        CHECK(calls.empty());
    }
}

TEST(krpc_stream_disconnect_overrides_cached_value) {
    FakeServer server([](const std::string&, const std::vector<std::string>&) -> FakeResult {
        return {pb::enc_double(1234.5)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    uint64_t ut = c.add_stream(krpc::sc("get_UT"), 10);
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);
    server.disconnect_stream();
    bool disconnected = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        try {
            c.stream(ut);
        } catch (const krpc::ConnectionError& e) {
            disconnected = std::string(e.what()).find("stream connection lost:") != std::string::npos;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(disconnected);
    CHECK_EQ(pb::dec_double(c.invoke(krpc::sc("get_UT")).data), 1234.5);
}

TEST(krpc_silent_stream_channel_expires_cached_values_while_rpc_stays_alive) {
    FakeServer server([](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (proc == "get_Paused") return {pb::enc_bool(false)};
        return {pb::enc_double(1234.5)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    uint64_t ut = c.add_stream(krpc::sc("get_UT"), 10);
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);
    // Identical values arriving for longer than the idle limit are still live, even without reads.
    std::this_thread::sleep_for(std::chrono::milliseconds(3200));
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);
    server.pause_streams = true;
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);  // a recent cached value remains valid
    std::this_thread::sleep_for(std::chrono::milliseconds(3200));
    CHECK_EQ(pb::dec_double(c.invoke(krpc::sc("get_UT")).data), 1234.5);
    bool expired = false;
    try {
        c.stream(ut);
    } catch (const krpc::ConnectionError& e) {
        expired = std::string(e.what()).find("stream channel inactive") != std::string::npos;
    }
    CHECK(expired);
}

TEST(krpc_silent_stream_channel_stays_alive_while_the_game_is_paused) {
    std::atomic<bool> paused{true};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (proc == "get_Paused") return {pb::enc_bool(paused)};
        return {pb::enc_double(1234.5)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    uint64_t ut = c.add_stream(krpc::sc("get_UT"), 10);
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);
    server.pause_streams = true;  // kRPC sends nothing while the game is paused
    std::this_thread::sleep_for(std::chrono::milliseconds(3200));
    CHECK_EQ(pb::dec_double(c.stream(ut).data), 1234.5);  // paused: still connected
    paused = false;  // unpaused but still silent: a dead channel
    std::this_thread::sleep_for(std::chrono::milliseconds(3200));
    bool expired = false;
    try {
        c.stream(ut);
    } catch (const krpc::ConnectionError& e) {
        expired = std::string(e.what()).find("stream channel inactive") != std::string::npos;
    }
    CHECK(expired);
}

namespace {
// Accepts connections and never answers: like kRPC with maxTimePerUpdate = 0.
struct SilentServer {
    SilentServer() {
        fd = net::open_socket(SOCK_STREAM);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
        listen(fd, 8);
        socklen_t len = sizeof a;
        getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
    }
    ~SilentServer() { net::close_socket(fd); }
    net::socket_t fd;
    int port;
};
}  // namespace

TEST(a_server_that_never_answers_does_not_hang_the_hmi) {
    SilentServer srv;
    KrpcSource::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = o.stream_port = srv.port;
    o.retry_seconds = 0.1;
    o.discovery = false;
    o.tcp_timeout = 0.3;
    o.connect_timeout = 0.5;
    KrpcSource src(o);
    src.start();
    double end = monotonic() + 5;
    while (monotonic() < end && src.latest()->detail.find("no answer to the handshake") == std::string::npos)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(src.latest()->state == State::Connecting);
    CHECK(src.latest()->detail.find("no answer to the handshake") != std::string::npos);
    src.stop();
}

TEST(after_a_timeout_the_late_reply_is_not_taken_for_the_next_answer) {
    FakeServer server([](const std::string& procedure, const std::vector<std::string>&) {
        if (procedure == "First") std::this_thread::sleep_for(std::chrono::milliseconds(600));
        return FakeResult{"reply-" + procedure};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1", o.rpc_port = server.rpc_port, o.stream_port = server.stream_port;
    o.tcp_timeout = 0.3;
    krpc::Client c(o);
    bool timed_out = false, refused = false;
    try {
        c.invoke({"T", "First", {}});
    } catch (const krpc::ConnectionError&) {
        timed_out = true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));  // the reply to First arrives now
    try {
        c.invoke({"T", "Second", {}});
    } catch (const krpc::ConnectionError&) {
        refused = true;
    }
    CHECK(timed_out && refused);
}

namespace {
class ReconnectProbe : public KrpcSource {
public:
    using KrpcSource::KrpcSource;
    int connects = 0, discoveries = 0, sessions = 0;
    void go() { run(); }

protected:
    std::unique_ptr<krpc::Client> connect() override {
        if (++connects == 1) throw krpc::ConnectionError("address changed");
        return KrpcSource::connect();
    }
    std::string discover_server() override {
        ++discoveries;
        return "127.0.0.1";
    }
    void session(krpc::Client&) override {
        ++sessions;
        request_stop();
    }
};
}  // namespace

TEST(reconnect_discovers_server_after_configured_address_fails) {
    FakeServer server([](const std::string&, const std::vector<std::string>&) { return FakeResult{"", true}; });
    KrpcSource::Options o;
    o.address = "old-server.invalid";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    o.retry_seconds = 0.05;
    ReconnectProbe probe(o);
    probe.go();  // on this thread: returns once the session asked to stop
    CHECK_EQ(probe.address(), "127.0.0.1");
    CHECK_EQ(probe.latest()->server, "kRPC 127.0.0.1:" + std::to_string(server.rpc_port));
    CHECK_EQ(probe.discoveries, 1);
    CHECK_EQ(probe.connects, 2);
    CHECK_EQ(probe.sessions, 1);
}

namespace {
// A vessel stationary on the launch pad: kRPC answers InvalidOperationException for the surface speed frame
// ("singular when surface velocity is near zero") and for stage delta-v ("not available").
struct PadServer {
    std::mutex mutex;
    std::map<std::string, int> counts;
    int count(const std::string& proc) {
        std::lock_guard<std::mutex> lock(mutex);
        return counts[proc];
    }
    static std::string list(std::initializer_list<uint64_t> ids) {
        pb::Writer w;
        for (uint64_t id : ids) w.field_bytes(1, pb::enc_object(id));
        return w.out;
    }
    FakeResult answer(const std::string& proc) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++counts[proc];
        }
        static const std::map<std::string, uint64_t> objects = {
            {"get_ActiveVessel", 1}, {"Vessel_get_Orbit", 2}, {"Orbit_get_Body", 3},
            {"CelestialBody_get_ReferenceFrame", 4}, {"Vessel_get_SurfaceReferenceFrame", 4}, {"Vessel_Flight", 5},
            {"Vessel_get_Control", 6}, {"Vessel_get_Parts", 7}, {"Vessel_get_Resources", 8},
            {"CelestialBody_get_NonRotatingReferenceFrame", 11}};
        if (auto it = objects.find(proc); it != objects.end()) return {pb::enc_object(it->second)};
        if (proc == "Vessel_get_SurfaceSpeedReferenceFrame")
            return {"", false, "VesselSurfaceSpeed reference frame is singular when surface velocity is near zero"};
        if (proc == "Stage_get_DeltaV") return {"", false, "Delta-v information is not available for activation stage 1."};
        if (proc.rfind("get_Target", 0) == 0) return {"", true};
        if (proc == "Vessel_get_Name") return {pb::enc_string("Pad")};
        if (proc == "CelestialBody_get_Name") return {pb::enc_string("Kerbin")};
        if (proc == "CelestialBody_get_HasAtmosphere") return {pb::enc_bool(true)};
        if (proc == "CelestialBody_get_EquatorialRadius") return {pb::enc_double(KERBIN_RADIUS)};
        if (proc == "CelestialBody_get_AtmosphereDepth") return {pb::enc_double(KERBIN_ATMOSPHERE)};
        if (proc == "CelestialBody_get_GravitationalParameter") return {pb::enc_double(KERBIN_MU)};
        if (proc == "Vessel_Position") return {pb::enc_tuple({KERBIN_RADIUS, 0, 0})};
        if (proc == "Vessel_Velocity") return {pb::enc_tuple({0, KERBIN_ROTATION_SPEED, 0})};
        if (proc == "Flight_get_Rotation") return {pb::enc_tuple({0, 0, 0, 1})};
        if (proc == "Flight_get_Pitch" || proc == "Flight_get_Heading") return {pb::enc_float(90)};
        if (proc == "Flight_get_Roll" || proc == "Control_get_Throttle") return {pb::enc_float(0)};
        if (proc == "Flight_get_GForce") return {pb::enc_float(1)};
        if (proc == "Vessel_get_Mass") return {pb::enc_float(10000)};
        if (proc == "Vessel_get_AvailableThrust" || proc == "Vessel_get_SpecificImpulse") return {pb::enc_float(0)};
        if (proc == "Vessel_get_Situation" || proc == "Control_get_SASMode") return {pb::enc_sint32(0)};
        if (proc == "Control_get_SpeedMode" || proc == "Control_get_CurrentStage" || proc == "Stage_get_Number")
            return {pb::enc_sint32(1)};
        if (proc == "Control_get_SAS" || proc == "Control_get_RCS") return {pb::enc_bool(false)};
        if (proc == "Control_get_Nodes") return {list({})};
        if (proc == "Vessel_get_Stages") return {list({9})};
        if (proc == "Parts_get_All") return {list({10, 12})};
        if (proc == "Stage_get_Parts") return {list({10})};
        if (proc == "Resources_Amount") return {pb::enc_float(50)};
        if (proc == "Resources_Max") return {pb::enc_float(100)};
        if (proc == "get_UT" || proc.rfind("Flight_get_", 0) == 0 || proc.rfind("Orbit_get_", 0) == 0)
            return {pb::enc_double(proc == "Orbit_get_Eccentricity" ? .9 : 1000)};
        return {"", false, "no such procedure " + proc};
    }
};
}  // namespace

TEST(launch_pad_errors_drop_only_the_failing_values) {
    PadServer pad;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) { return pad.answer(proc); });
    server.fail_add_stream = true;
    KrpcSource::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    o.discovery = false;
    o.retry_seconds = .1;
    KrpcSource src(o);
    src.start();
    double start = monotonic(), end = start + 5;
    auto ready = [&] {
        auto s = src.latest();
        return s->state == State::Flight && s->nav && s->systems && !s->systems->stages.empty();
    };
    while (monotonic() < end && !ready()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(ready());
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));  // many samples at 10 Hz / 2 Hz
    auto snap = src.latest();
    double elapsed = monotonic() - start;
    src.stop();
    CHECK(snap->state == State::Flight);
    CHECK(snap->nav.has_value());  // the attitude survives the singular surface speed frame
    if (snap->nav) {
        CHECK_NEAR(snap->nav->pitch, 90, 1e-6);
        CHECK(!snap->nav->prograde && !snap->nav->speed);
    }
    CHECK(snap->systems.has_value());
    if (snap->systems && !snap->systems->stages.empty()) {
        CHECK(snap->systems->stages[0].parts == 1);
        CHECK(!snap->systems->stages[0].delta_v);  // unknown, not a reason to drop the panel
        CHECK_NEAR(snap->systems->resources[0].fraction().value_or(-1), .5, 1e-9);
    }
    CHECK_EQ(pad.count("Vessel_get_Orbit"), 1);  // the vessel session never restarted
    CHECK(pad.count("Stage_get_Number") <= 2);    // unknown delta-v does not force a stream rebuild
    CHECK(pad.count("Vessel_get_SurfaceSpeedReferenceFrame") <= 2 + static_cast<int>(elapsed / .5));  // retry 0.5 s
}

TEST(eva_kerbal_reads_its_facing_its_own_resources_and_no_craft_controls) {
    // A kerbal standing on the ground looking east: kRPC's nose is its head (pitch +90), its belly its face.
    PadServer pad;
    const double h = std::sqrt(.5);
    const Quat raw = attitude(0, 90, 0) * Quat{-h, 0, 0, h};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) {
        if (proc == "Vessel_get_Type") return FakeResult{pb::enc_sint32(11)};  // VesselType.EVA
        if (proc == "Vessel_get_Situation") return FakeResult{pb::enc_sint32(5)};  // landed
        if (proc == "Vessel_get_Crew") return FakeResult{PadServer::list({20})};
        if (proc == "CrewMember_get_Trait") return FakeResult{pb::enc_string("Pilot")};
        if (proc == "CrewMember_get_Experience") return FakeResult{pb::enc_float(38.25f)};
        if (proc == "Resources_get_Names") {
            pb::Writer w;
            w.field_bytes(1, pb::enc_string("EVA Propellant"));
            return FakeResult{w.out};
        }
        if (proc == "Flight_get_Rotation") return FakeResult{pb::enc_tuple({raw.x, raw.y, raw.z, raw.w})};
        return pad.answer(proc);
    });
    KrpcSource::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    o.discovery = false;
    o.retry_seconds = .1;
    KrpcSource src(o);
    src.start();
    const double end = monotonic() + 5;
    auto ready = [&] {
        auto s = src.latest();
        return s->state == State::Flight && s->nav && s->systems && !s->systems->resources.empty();
    };
    while (monotonic() < end && !ready()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(ready());
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    auto snap = src.latest();
    src.stop();
    CHECK(snap->eva() && snap->on_ground());
    CHECK(snap->kerbal && snap->kerbal->trait == "Pilot" && snap->kerbal->level == 4);
    CHECK(snap->nav && snap->nav->eva);
    if (snap->nav) {
        CHECK_NEAR(snap->nav->pitch, 0, 1e-4);  // level, not kRPC's +90
        CHECK_NEAR(snap->nav->heading, 90, 1e-4);
        CHECK_NEAR(snap->nav->roll, 0, 1e-4);
    }
    CHECK(snap->systems && snap->systems->native_resources && snap->systems->stages.empty());
    if (snap->systems && snap->systems->resources.size() == 1) {
        CHECK_EQ(snap->systems->resources[0].name, std::string("EVA Propellant"));
        CHECK_NEAR(snap->systems->resources[0].fraction().value_or(-1), .5, 1e-9);
    }
    CHECK(!snap->vessel_view);
    // Nothing a kerbal does not have is ever asked for.
    for (const char* proc : {"Control_get_SAS", "Control_get_RCS", "Control_get_Throttle", "Control_get_Nodes",
                             "Vessel_get_Stages", "Control_get_CurrentStage", "Vessel_get_AvailableThrust",
                             "VesselState", "VesselShape"})
        if (pad.count(proc)) check::fail(__FILE__, __LINE__, std::string("asked a kerbal for ") + proc);
}

TEST(stage_delta_v_recovers_after_stream_creation_is_rejected) {
    PadServer pad;
    std::atomic<bool> available{false};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) {
        auto result = pad.answer(proc);
        if (proc == "Stage_get_DeltaV" && available) return FakeResult{pb::enc_float(1250)};
        return result;
    });
    server.fail_add_stream = true;
    KrpcSource::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    o.discovery = false;
    KrpcSource src(o);
    src.start();
    auto ready = [&] {
        auto s = src.latest();
        return s->state == State::Flight && s->systems && !s->systems->stages.empty();
    };
    double end = monotonic() + 5;
    while (monotonic() < end && !ready()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(ready());
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    int rejected = pad.count("Stage_get_DeltaV");
    CHECK(rejected >= 2);
    CHECK(rejected <= 5);  // retry is bounded, not one AddStream per 10 Hz sample
    available = true;  // same stage and parts; KSP has now computed delta-v
    auto recovered = [&] {
        auto s = src.latest();
        return ready() && s->systems && !s->systems->stages.empty() && s->systems->stages[0].delta_v.has_value();
    };
    end = monotonic() + 3;
    while (monotonic() < end && !recovered()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto snapshot = src.latest();
    CHECK(recovered());
    src.stop();
    if (snapshot->systems && !snapshot->systems->stages.empty()) {
        CHECK_NEAR(snapshot->systems->stages[0].delta_v.value_or(-1), 1250, 1e-6);
        CHECK(snapshot->systems->stages[0].parts == 1);
        CHECK_NEAR(snapshot->systems->resources[0].fraction().value_or(-1), .5, 1e-9);
    }
    CHECK_EQ(pad.count("Vessel_get_Orbit"), 1);  // no session restart
    CHECK_EQ(pad.count("Stage_get_Number"), 1);  // no topology rebuild
    CHECK_EQ(pad.count("Vessel_get_Resources"), 1);  // working resource streams remain intact
}

namespace {
/// The pad vessel with one maneuver node; Node.orbit answers in the body's non-rotating frame (object 11).
struct NodeServer : PadServer {
    std::atomic<double> prograde{100};
    std::atomic<bool> broken{false};  ///< Node.orbit raises, as for a node kRPC cannot resolve
    std::atomic<int> frame_errors{0};
    FakeResult node(const std::string& proc, const std::vector<std::string>& args) {
        if (proc == "Control_get_Nodes") return {list({20})};
        if (proc == "Node_get_UT") return {pb::enc_double(5000)};
        if (proc == "Node_get_Prograde") return {pb::enc_double(prograde)};
        if (proc == "Node_get_Normal" || proc == "Node_get_Radial") return {pb::enc_double(0)};
        if (proc == "Node_get_Orbit") {
            {
                std::lock_guard<std::mutex> lock(mutex);
                ++counts[proc];
            }
            if (broken) return {"", false, "Node has no orbit"};
            return {pb::enc_object(21)};
        }
        if (proc == "CelestialBody_get_SphereOfInfluence") return {pb::enc_double(KERBIN_SOI)};
        if (proc == "Orbit_PositionAt" || proc == "Orbit_VelocityAt") {
            std::lock_guard<std::mutex> lock(mutex);
            ++counts[proc];
            if (args.size() != 3 || pb::dec_object(args[2]) != 11 || pb::dec_double(args[1]) != 5000) ++frame_errors;
            if (proc == "Orbit_PositionAt") return {pb::enc_tuple({700000, 0, 0})};
            return {pb::enc_tuple({0, 0, 2245.0 + prograde})};
        }
        return answer(proc);
    }
};
}  // namespace

TEST(maneuver_orbit_is_read_once_per_node_change_and_fails_alone) {
    NodeServer pad;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) { return pad.node(proc, args); });
    KrpcSource::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    o.discovery = false;
    o.retry_seconds = .1;
    KrpcSource src(o);
    src.start();
    auto wait_for = [&](auto ready) {
        double end = monotonic() + 5;
        while (monotonic() < end && !ready()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return ready();
    };
    CHECK(wait_for([&] { return src.latest()->maneuver_orbit.has_value(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));  // ~12 samples, the node unchanged
    auto snap = src.latest();
    CHECK(snap->maneuver_orbit.has_value());
    if (snap->maneuver_orbit) {
        CHECK_NEAR(snap->maneuver_orbit->position.x, 700000, 1e-9);
        CHECK_NEAR(snap->maneuver_orbit->velocity.z, 2345, 1e-9);
        CHECK_NEAR(snap->maneuver_orbit->ut, 5000, 1e-9);
        CHECK_NEAR(snap->maneuver_orbit->soi, KERBIN_SOI, 1e-6);
    }
    CHECK(pad.count("Orbit_PositionAt") <= 2);  // not every sample (10 Hz), at most the 2 s refresh
    CHECK_EQ(pad.frame_errors.load(), 0);       // at the node UT, in the non-rotating frame of the current orbit

    pad.prograde = 300;  // the node was edited: read again
    CHECK(wait_for([&] {
        auto s = src.latest();
        return s->maneuver_orbit && std::fabs(s->maneuver_orbit->velocity.z - 2545) < 1e-9;
    }));

    pad.broken = true;  // a failing node hides the dashed orbit only
    CHECK(wait_for([&] { return !src.latest()->maneuver_orbit.has_value(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    snap = src.latest();
    src.stop();
    CHECK(snap->state == State::Flight && snap->nav.has_value() && !snap->maneuver_orbit);
    CHECK_EQ(pad.count("Vessel_get_Orbit"), 1);  // the vessel session never restarted
}

namespace {
/// The pad vessel with the Mun as its target body and a Mun encounter ahead on the current orbit (object 2).
struct TargetServer : PadServer {
    std::atomic<bool> broken_approach{false};
    void counted(const std::string& proc) {
        std::lock_guard<std::mutex> lock(mutex);
        ++counts[proc];
    }
    FakeResult target(const std::string& proc, const std::vector<std::string>& args) {
        auto id = [&](size_t i) { return args.size() > i ? pb::dec_object(args[i]) : 0; };
        const uint64_t MUN = 30, MUN_ORBIT = 31, NEXT = 41, APPROACH = 50;
        if (proc == "get_TargetBody") return {pb::enc_object(MUN)};
        if (proc == "CelestialBody_get_Orbit") return id(0) == MUN ? FakeResult{pb::enc_object(MUN_ORBIT)} : FakeResult{"", true};
        if (proc == "Orbit_get_Body") return {pb::enc_object(id(0) == NEXT ? MUN : 3)};
        if (id(0) == MUN) {
            if (proc == "CelestialBody_get_Name") return {pb::enc_string("Mun")};
            if (proc == "CelestialBody_get_EquatorialRadius") return {pb::enc_double(200000)};
            if (proc == "CelestialBody_get_GravitationalParameter") return {pb::enc_double(6.5138398e10)};
            if (proc == "CelestialBody_get_SphereOfInfluence") return {pb::enc_double(2429559)};
        }
        if (proc == "CelestialBody_get_SphereOfInfluence") return {pb::enc_double(KERBIN_SOI)};
        if (proc == "Orbit_get_TimeToSOIChange") return {pb::enc_double(id(0) == 2 ? 600 : NAN)};
        if (proc == "Orbit_get_NextOrbit") return id(0) == 2 ? FakeResult{pb::enc_object(NEXT)} : FakeResult{"", true};
        if (proc == "Orbit_PositionAt" || proc == "Orbit_VelocityAt") {
            counted(proc);
            double ut = pb::dec_double(args.at(1));
            bool position = proc == "Orbit_PositionAt";
            if (id(0) == MUN_ORBIT) return {pb::enc_tuple(position ? std::vector<double>{12e6, 0, ut} : std::vector<double>{0, 0, 543})};
            return {pb::enc_tuple(position ? std::vector<double>{11e6, 0, ut} : std::vector<double>{0, 0, 900})};
        }
        if (proc == "Orbit_NextClosestApproach" || proc == "Orbit_TimeOfClosestApproach") {
            counted(proc);
            if (broken_approach) return {"", false, "No closest approach"};
            return {pb::enc_object(APPROACH)};
        }
        if (proc == "ClosestApproach_get_UT") return {pb::enc_double(1234)};
        if (proc == "ClosestApproach_Position") return {pb::enc_tuple({1e6, 0, 0})};
        if (proc == "ClosestApproach_TargetPosition") return {pb::enc_tuple({1e6, 0, 5000})};
        return answer(proc);
    }
};
}  // namespace

TEST(target_orbit_approach_and_encounter_are_read_at_low_rate_and_fail_alone) {
    TargetServer pad;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) { return pad.target(proc, args); });
    KrpcSource::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    o.discovery = false;
    o.retry_seconds = .1;
    KrpcSource src(o);
    src.start();
    auto wait_for = [&](auto ready) {
        double end = monotonic() + 5;
        while (monotonic() < end && !ready()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return ready();
    };
    CHECK(wait_for([&] { auto s = src.latest(); return s->target_orbit && s->approach && !s->encounters.empty(); }));
    int before = pad.count("Orbit_NextClosestApproach");
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));  // ~15 samples at 10 Hz
    auto snap = src.latest();
    CHECK(pad.count("Orbit_NextClosestApproach") - before <= 3);  // about once a second, not every sample
    CHECK(snap->target_orbit.has_value());
    if (snap->target_orbit) {
        CHECK_EQ(snap->target_orbit->name, std::string("Mun"));
        CHECK(snap->target_orbit->body);
        CHECK_NEAR(snap->target_orbit->radius, 200000, 1e-9);
        CHECK_NEAR(snap->target_orbit->position.x, 12e6, 1e-9);
        CHECK_NEAR(snap->target_orbit->position.z, 1000, 1e-9);  // at the current UT
    }
    if (snap->approach) {
        CHECK_NEAR(snap->approach->ut, 1234, 1e-9);
        CHECK_NEAR(snap->approach->distance(), 5000, 1e-6);
        CHECK(!snap->approach->planned);
    }
    CHECK_EQ(snap->encounters.size(), size_t(1));
    if (!snap->encounters.empty()) {
        const Encounter& e = snap->encounters.front();
        CHECK_EQ(e.body, std::string("Mun"));
        CHECK(!e.planned);
        CHECK_NEAR(e.ut, 1600, 1e-9);                  // UT + time to the SOI change
        CHECK_NEAR(e.center.z, 1600, 1e-9);            // the Mun at the entry time
        CHECK_NEAR(e.position.x, 11e6 - 12e6, 1e-9);   // vessel minus Mun
        CHECK_NEAR(e.velocity.z, 900 - 543, 1e-9);
        CHECK_NEAR(e.soi, 2429559, 1e-9);
    }
    pad.broken_approach = true;  // only the closest approach disappears
    CHECK(wait_for([&] { return !src.latest()->approach.has_value(); }));
    snap = src.latest();
    src.stop();
    CHECK(snap->state == State::Flight && snap->target_orbit.has_value() && !snap->encounters.empty());
    CHECK_EQ(pad.count("Vessel_get_Orbit"), 1);  // the vessel session never restarted
}

TEST(gauge_angle_sweeps_the_fuel_gauge_arc_from_e_to_f) {
    const double deg = 180.0 / 3.14159265358979323846;
    CHECK(gauges::SWEEP >= 100 && gauges::SWEEP <= 120);
    CHECK_NEAR(gauges::angle(0) * deg, 90 + gauges::SWEEP / 2, 1e-9);
    CHECK_NEAR(gauges::angle(.5) * deg, 90, 1e-9);
    CHECK_NEAR(gauges::angle(1) * deg, 90 - gauges::SWEEP / 2, 1e-9);
    CHECK_NEAR(gauges::angle(-1), gauges::angle(0), 1e-12);
    CHECK_NEAR(gauges::angle(7), gauges::angle(1), 1e-12);
    auto hub = gauges::pivot(100, 100, 10);
    CHECK_NEAR(hub.first, 100, 1e-9);
    CHECK(hub.second > 100);  // the hub is in the lower half of the face
    auto top = gauges::point(hub.first, hub.second, 5, .5);  // screen y grows downwards: mid-scale straight up
    CHECK_NEAR(top.first, hub.first, 1e-9);
    CHECK_NEAR(top.second, hub.second - 5, 1e-9);
    auto a = gauges::point(0, 0, 1, 0), b = gauges::point(0, 0, 1, 1);
    CHECK(a.first < 0 && b.first > 0 && a.second < 0);  // E left, F right, both above the hub
    CHECK_NEAR(a.second, b.second, 1e-9);
    auto s = gauges::steps(0, .5);
    CHECK(s.front() == 0 && s.back() == .5 && s.size() == 15);
}

TEST(gauge_scale_needle_and_window_stay_on_the_face) {
    auto hub = gauges::pivot(0, 0, 1);
    for (int step = 0; step <= 40; ++step) {
        double f = step / 40.0;
        for (double radius : {gauges::ZONE_OUT, gauges::SCALE, gauges::LETTERS}) {
            auto p = gauges::point(hub.first, hub.second, radius, f);
            CHECK(std::hypot(p.first, p.second) < gauges::FACE);
        }
        for (auto [x, y] : gauges::needle(hub.first, hub.second, 1, f)) CHECK(std::hypot(x, y) < gauges::FACE);
    }
    CHECK(std::hypot(gauges::WINDOW_W / 2, gauges::WINDOW_BOTTOM) < gauges::FACE);
    CHECK(gauges::WINDOW_TOP > gauges::PIVOT);  // the window is under the hub
}

TEST(gauge_sector_closes_between_the_two_radii) {
    auto pts = gauges::sector(0, 0, 10, 8, 0, .5);
    const size_t half = pts.size() / 2;
    CHECK(pts.size() % 2 == 0 && half == gauges::steps(0, .5).size());
    for (size_t i = 0; i < pts.size(); ++i)
        CHECK_NEAR(std::hypot(pts[i].first, pts[i].second), i < half ? 10.0 : 8.0, 1e-9);
    for (size_t i = 0; i < half; ++i) {  // point i and its mirror lie on the same ray from the hub
        auto o = pts[i], in = pts[pts.size() - 1 - i];
        CHECK_NEAR(o.first * in.second - o.second * in.first, 0, 1e-9);
    }
    CHECK_NEAR(pts.front().first, gauges::point(0, 0, 10, 0).first, 1e-12);  // starts at E, outer edge first
}

TEST(gauge_layout_fits_the_panel_at_every_resolution) {
    for (auto [width, height] : {std::pair{1260, 840}, std::pair{1920, 1080}, std::pair{2520, 1680}}) {
        double u = height / 100.0;
        double x = 2.5 * u, y = 58 * u, w = width * .44 - 3.7 * u, h = 20.4 * u, text_h = 4.0 * u, pad = .4 * u;
        for (int count = 1; count <= 6; ++count) {
            auto l = gauges::layout(x, y, w, h, count, text_h, pad);
            CHECK_EQ(l.cells.size(), size_t(count));
            CHECK(l.radius > 3.5 * u);
            for (const auto& c : l.cells) {
                CHECK(c.cx - l.radius >= x - 1e-6 && c.cx + l.radius <= x + w + 1e-6);
                CHECK(c.cy - l.radius >= y - 1e-6);
                CHECK(c.cy + gauges::BELOW_CENTRE * l.radius + text_h <= y + h + 1e-6);
            }
            for (size_t i = 1; i < l.cells.size(); ++i) CHECK(l.cells[i].cx - l.cells[i - 1].cx >= 2 * l.radius - 1e-6);
        }
    }
}

// ------------------------------------------------------------------------------------- boot splash state
namespace ksphmi {
std::ostream& operator<<(std::ostream& o, Step s) { return o << static_cast<int>(s); }
}  // namespace ksphmi

TEST(boot_clock_counts_minutes_seconds_and_tenths) {
    CHECK_EQ(boot_clock(0), std::string("T+ 00:00.0"));
    CHECK_EQ(boot_clock(75.36), std::string("T+ 01:15.3"));
    CHECK_EQ(boot_clock(6000), std::string("T+ 100:00.0"));
    CHECK_EQ(boot_clock(-3), std::string("T+ 00:00.0"));
}

TEST(boot_view_follows_the_boot_stages) {
    BootView v = boot_view(boot_demo_inputs("system", 2520, 1680));
    CHECK_EQ(v.rows[0].step, Step::Done);
    CHECK_EQ(v.rows[1].step, Step::Done);
    CHECK_EQ(v.rows[1].detail, std::string("HDMI 2520x1680 \xC2\xB7 /dev/fb0"));
    CHECK_EQ(v.rows[2].step, Step::Active);
    CHECK_EQ(v.rows[2].detail, std::string("Mounting filesystems"));
    CHECK_EQ(v.rows[3].step, Step::Pending);
    CHECK_EQ(v.rows[4].step, Step::Pending);
    CHECK_NEAR(v.progress, 0.35, 1e-9);
    CHECK_EQ(v.message, std::string("Starting system services"));
    CHECK(!v.failed && !v.done);
    CHECK_EQ(v.clock, std::string("T+ 00:07.8"));

    v = boot_view(boot_demo_inputs("network", 2520, 1680));
    CHECK_EQ(v.rows[2].step, Step::Done);
    CHECK_EQ(v.rows[2].detail, std::string("Filesystems and services up"));
    CHECK_EQ(v.rows[3].step, Step::Active);
    CHECK(v.rows[3].detail.find("waiting for address") != std::string::npos);
    CHECK_NEAR(v.progress, 0.62, 1e-9);
    CHECK_EQ(v.message, std::string("Connecting to the network"));

    v = boot_view(boot_demo_inputs("hmi", 2520, 1680));
    CHECK_EQ(v.rows[3].step, Step::Done);
    CHECK_EQ(v.rows[3].detail, std::string(addresses_hidden() ? "wlan0 (address hidden)" : "wlan0 192.168.1.20"));
    CHECK_EQ(v.rows[4].step, Step::Active);
    CHECK_EQ(v.rows[4].detail, std::string("Starting ksphmi"));
    CHECK_NEAR(v.progress, 0.86, 1e-9);
    CHECK_EQ(v.message, std::string("Launching the flight display"));

    v = boot_view(boot_demo_inputs("ready", 2520, 1680));
    CHECK(v.done && !v.failed);
    CHECK_EQ(v.rows[4].step, Step::Done);
    CHECK_EQ(v.rows[4].detail, std::string("First frame drawn"));
    CHECK_NEAR(v.progress, 1.0, 1e-9);
    CHECK_EQ(v.message, std::string("Orbit reached"));
    CHECK(v.footer.find(addresses_hidden() ? "KSP KONTROLLER" : "ksphmi") == 0);
    CHECK(!addresses_hidden() || v.footer.find("ksphmi") == std::string::npos);
}

TEST(boot_view_gives_up_on_network_and_hmi_without_blocking) {
    BootInputs in = boot_demo_inputs("network", 1920, 1080);
    in.iface.clear();
    in.seconds = NETWORK_GIVE_UP - 0.1;
    CHECK_EQ(boot_view(in).rows[3].step, Step::Active);
    CHECK(boot_view(in).rows[3].detail.find("network") == 0);
    in.seconds = NETWORK_GIVE_UP;
    BootView v = boot_view(in);
    CHECK_EQ(v.rows[3].step, Step::Warn);
    CHECK(v.rows[3].detail.find("offline") != std::string::npos);
    CHECK_EQ(v.rows[4].step, Step::Active);  // the HMI starts without a network
    CHECK_NEAR(v.progress, 0.86, 1e-9);

    in = boot_demo_inputs("hmi", 1920, 1080);
    in.seconds = HMI_GIVE_UP - 0.1;
    CHECK(!boot_view(in).failed);
    in.seconds = HMI_GIVE_UP;
    v = boot_view(in);
    CHECK(v.failed && !v.done);
    CHECK_EQ(v.rows[4].step, Step::Failed);
    CHECK_EQ(v.rows[4].detail, std::string("ksphmi did not start"));
    CHECK(v.message.find(addresses_hidden() ? "ssh this display" : "ssh ksphmi") == 0);
    CHECK(v.message.find("journalctl --user -u ksphmi") != std::string::npos);
    in.ready = true;  // a late HMI still ends the boot normally
    CHECK(boot_view(in).done && !boot_view(in).failed);

    // The system row is never skipped: a network that is up early is shown, the progress waits for the system.
    in = boot_demo_inputs("system", 1920, 1080);
    in.address = "10.0.0.3";
    v = boot_view(in);
    CHECK_EQ(v.rows[3].step, Step::Done);
    CHECK_EQ(v.rows[4].step, Step::Pending);
    CHECK_NEAR(v.progress, 0.35, 1e-9);

    bool threw = false;
    try {
        boot_demo_inputs("nope", 10, 10);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(ready_file_follows_xdg_runtime_dir) {
    const char* old = std::getenv("XDG_RUNTIME_DIR");
    const std::string saved = old ? old : "";
    check::unset_env("XDG_RUNTIME_DIR");
#if defined(_WIN32)
    const std::string fallback = ready_file_path();  // %TEMP%\ksphmi.ready: no systemd runtime directory
    CHECK(fallback.size() > 13 && fallback.compare(fallback.size() - 13, 13, "\\ksphmi.ready") == 0);
#else
    CHECK_EQ(ready_file_path(), "/run/user/" + std::to_string(getuid()) + "/ksphmi.ready");
#endif
    const std::string dir = check::make_temp_dir("ksphmi-ready");
    CHECK(!dir.empty());
    check::set_env("XDG_RUNTIME_DIR", dir);
    CHECK_EQ(ready_file_path(), dir + "/ksphmi.ready");
    CHECK(!file_exists(ready_file_path()));
    CHECK(write_ready_file());
    CHECK(file_exists(ready_file_path()));
    remove_ready_file();
    CHECK(!file_exists(ready_file_path()));
    check::remove_dir(dir);
    if (old) check::set_env("XDG_RUNTIME_DIR", saved);
    else check::unset_env("XDG_RUNTIME_DIR");
}

TEST(boot_probes_answer_without_systemd) {
    CHECK(boot_seconds() > 0);
    CHECK(!hmi_process_running() || true);  // must not crash; the answer depends on the machine
    CHECK(!unit_active("ksphmi-no-such-unit.target"));
    NetInterface n = primary_interface();
    CHECK(n.address.empty() || !n.name.empty());
}

// ------------------------------------------------------------------------------------------- VAB ship report
namespace {
std::string golden_ship_report() {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/ship_report_v1.txt");
    std::stringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

bool rejects(const std::string& text, const std::string& reason) {
    std::string error;
    bool rejected = !parse_ship_report(text, &error);
    if (!rejected || error.find(reason) == std::string::npos)
        check::fail(__FILE__, __LINE__, "'" + text + "' gave '" + error + "', expected '" + reason + "'");
    return rejected;
}
}  // namespace

TEST(ship_report_parses_the_shared_sample) {
    // The same file is the expected output of the plugin's formatter (tools/plugin-shipreport-tests) and of kspsim.
    const std::string text = golden_ship_report();
    CHECK(!text.empty());
    std::string error;
    auto r = parse_ship_report(text, &error);
    CHECK(r.has_value());
    if (!r) return;
    CHECK_EQ(error, "");
    CHECK_EQ(r->revision, 57u);
    CHECK_EQ(r->facility, "vab");
    CHECK_EQ(r->name, "Kerbal X");  // %20 decoded
    CHECK_EQ(r->situation, "kerbin_asl");
    CHECK_EQ(r->situation_label(), "KERBIN \xC2\xB7 SEA LEVEL");
    CHECK_EQ(*r->mass, 18.4);
    CHECK_EQ(*r->dry, 6.1);
    CHECK_EQ(*r->cost, 23400.0);
    CHECK_EQ(*r->funds, 41200.0);
    CHECK_EQ(*r->parts, 42);
    CHECK_EQ(*r->crew, 1);
    CHECK_EQ(*r->seats, 3);
    CHECK_EQ(*r->height, 11.2);
    CHECK_EQ(*r->width, 3.8);
    CHECK_EQ(*r->engines, 5);
    CHECK(!r->delta_v_pending);
    CHECK_EQ(r->stages.size(), size_t(3));
    const StageReport& launch = r->stages.at(0);
    CHECK_EQ(launch.stage, 2);
    CHECK_EQ(launch.delta_v, 1720.0);
    CHECK_EQ(launch.delta_v_vac, 1960.0);
    CHECK_EQ(launch.twr, 1.63);
    CHECK_EQ(launch.burn, 48.0);
    CHECK_EQ(launch.events.size(), size_t(2));
    CHECK_EQ(launch.events.at(0).kind, "engines");
    CHECK_EQ(launch.events.at(0).count, 3);
    CHECK_EQ(launch.events.at(1).kind, "clamps");
    CHECK_EQ(r->stages.at(2).events.size(), size_t(3));
    CHECK_EQ(events_text(launch), "3 ENG  CLAMP");
    CHECK_EQ(events_text(r->stages.at(2)), "ENG  DECOUPLE  CHUTE");
    CHECK_EQ(events_text(StageReport{}), "");
    CHECK_EQ(r->total_delta_v(), 1720.0 + 1890 + 1210);
    CHECK_EQ(r->total_delta_v_vac(), 1960.0 + 2010 + 1340);
    // CRLF line endings and a missing final newline parse the same
    std::string crlf;
    for (char c : text) crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
    auto again = parse_ship_report(crlf.substr(0, crlf.size() - 2));
    CHECK(again && again->stages.size() == 3 && again->name == "Kerbal X");
}

TEST(ship_report_pending_delta_v_and_missing_values) {
    auto r = parse_ship_report("v=1 rev=3 facility=vab name=Probe sit=kerbin_vac\n"
                               "mass=0.53 dry=0.40 cost=nan parts=4 crew=0 seats=0 size=1.2,1.3 engines=1\n"
                               "dv=pending\n");
    CHECK(r.has_value());
    if (!r) return;
    CHECK(r->delta_v_pending);
    CHECK(r->stages.empty());
    CHECK(!r->cost.has_value());   // nan = unknown
    CHECK(!r->funds.has_value());  // no funds field outside career
    CHECK_EQ(r->total_delta_v(), 0.0);
    CHECK_EQ(r->situation_label(), "KERBIN \xC2\xB7 VACUUM");
    // a stage with an unknown TWR still parses; totals skip unknown values
    auto st = parse_ship_report("v=1 rev=4 name=A sit=mun_alt\nst=1,nan,300,nan,10\nst=0,200,250,1.2,5\n");
    CHECK(st && st->stages.size() == 2 && std::isnan(st->stages[0].twr) && st->total_delta_v() == 200);
    CHECK(st && st->situation_label() == "MUN \xC2\xB7 ALTITUDE");
}

TEST(ship_report_rejects_unknown_versions_and_malformed_lines) {
    rejects("", "empty");
    rejects("rev=1 name=x\n", "no version");
    rejects("v=2 rev=1 facility=vab\nst=1,1,1,1,1\n", "unsupported version 2");
    rejects("v=one rev=1\n", "bad v");
    rejects("v=1 rev=-1\n", "bad rev");
    rejects("v=1 rev=1 name=Bad%2\n", "bad name");
    rejects("v=1 rev=1 name=Bad%zz\n", "bad name");
    rejects("v=1 rev=1\nmass=heavy\n", "bad mass");
    rejects("v=1 rev=1\nmass=inf\n", "bad mass");
    rejects("v=1 rev=1\nparts=4.5\n", "bad parts");
    rejects("v=1 rev=1\nsize=12\n", "bad size");
    rejects("v=1 rev=1\nst=1,2,3\n", "bad st");
    rejects("v=1 rev=1\nst=1,2,3,4,5,engines\n", "bad st");
    rejects("v=1 rev=1\nst=1,2,3,4,5,engines:x\n", "bad st");
    rejects("v=1 rev=1\ndv=soon\n", "bad dv");
    rejects("v=1 rev=1\ndv=pending\nst=1,2,3,4,5\n", "pending together");
    rejects("v=1 rev=1  name=double-space\n", "bad group");
    rejects("v=1 rev=1\nnot a group\n", "bad group");
    rejects("v=1 rev=1\nchk=power\n", "bad chk");
    rejects("v=1 rev=1\nchk=power:maybe\n", "bad chk");
    rejects("v=1 rev=1\nchk=Power:ok\n", "bad chk");
    rejects("v=1 rev=1\nchk=power:warn:no%20gen\n", "bad chk");
    rejects("v=1 rev=1\nchk=power:ok\nchk=crew:ok\n", "bad chk");
    rejects("v=1 rev=1\nlim=parts:42\n", "bad lim");
    rejects("v=1 rev=1\nlim=parts:x/30\n", "bad lim");
    rejects("v=1 rev=1\nlim=parts:42/nan\n", "bad lim");
    rejects("v=1 rev=1\nlim=:4/5\n", "bad lim");
    // later phases add line kinds and keys: ignored, not rejected
    auto r = parse_ship_report("v=1 rev=9 name=X future=1\nbal=thrust_deg:0.4\nsph=col_m:-0.6\n");
    CHECK(r && r->revision == 9 && r->name == "X" && r->stages.empty() && !r->has_checks && !r->has_limits);
}

namespace {
ShipReport checklist_report(const std::string& chk, const std::string& lim, const std::string& stages) {
    std::string text = "v=1 rev=3 facility=vab name=X sit=kerbin_asl\nmass=129.10 dry=36.22 cost=62444 funds=41200 parts=73\n";
    if (!chk.empty()) text += "chk=" + chk + "\n";
    if (!lim.empty()) text += "lim=" + lim + "\n";
    text += stages;
    std::string error;
    auto r = parse_ship_report(text, &error);
    if (!r) std::printf("    parse failed: %s\n", error.c_str());
    return r ? *r : ShipReport{};
}
const std::string kGoodStages = "st=3,0,0,0,0,clamps:1\nst=2,1500,1700,1.63,60,engines:3\nst=1,1800,1900,0.92,90\nst=0,0,0,0,0,chutes:1\n";
const std::string kAllOk = "control:ok,crew:ok,power:ok,chute:ok,antenna:ok,staging:ok,fuel:ok";
}  // namespace

TEST(ship_report_parses_the_checklist_and_limit_lines) {
    auto r = parse_ship_report("v=1 rev=4\nchk=control:ok,power:warn:no_generator,chute:bad:no_chute,radar:ok\n"
                               "lim=parts:42/255,mass:18.40/140,height:11.2/-1,cost:23400/41200\n");
    CHECK(r && r->has_checks && r->checks.size() == 4 && r->has_limits && r->limits.size() == 4);
    CHECK(r->checks[1].key == "power" && r->checks[1].level == CheckLevel::Warn && r->checks[1].reason == "no_generator");
    CHECK(r->checks[2].level == CheckLevel::Bad && r->checks[0].reason.empty());
    CHECK(r->limit("mass") && r->limit("mass")->used == 18.4 && r->limit("mass")->limit == 140);
    CHECK(r->limit("height")->none() && !r->limit("height")->over() && !r->limit("width"));
    // the checklist file, read by the plugin format tests, kspsim and this parser
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/ship_report_checklist.txt");
    std::stringstream text;
    text << in.rdbuf();
    std::string error;
    auto f = parse_ship_report(text.str(), &error);
    CHECK(f.has_value());
    if (!f) std::printf("    %s\n", error.c_str());
    else CHECK(f->has_checks && f->checks.size() == 7 && f->has_limits && f->limits.size() == 5);
}

TEST(preflight_checklist_lists_the_checks_in_a_fixed_order_and_judges_twr_here) {
    const TwrLimits twr;
    // the plugin's order does not matter; an unknown check is left out; LIMITS only with a lim= line
    auto items = preflight_checklist(checklist_report("fuel:ok,radar:bad,control:ok,crew:ok,power:warn:no_generator,"
                                                      "chute:ok,antenna:ok,staging:bad:decoupler_facing", "", kGoodStages), twr);
    std::vector<std::string> keys;
    for (const auto& i : items) keys.push_back(i.key);
    CHECK(keys == std::vector<std::string>({"control", "crew", "power", "chute", "antenna", "staging", "fuel", "launch_twr", "upper_twr"}));
    CHECK(items[2].level == CheckLevel::Warn && items[2].reason == "NO GENERATOR" && items[2].label == "POWER");
    CHECK(items[5].level == CheckLevel::Bad && items[5].reason == "DECOUPLER FACING");
    CHECK(items[0].level == CheckLevel::Ok && items[0].reason.empty());
    CHECK(items[7].level == CheckLevel::Ok);                                           // launch 1.63
    CHECK(items[8].level == CheckLevel::Ok);                                           // 0.92 >= 0.8
    CHECK(checklist_summary(items) == "1 WARNING  1 FAIL" && checklist_worst(items) == CheckLevel::Bad);
    auto problems = checklist_problems(items);
    CHECK(problems.size() == 2 && problems[0].key == "staging" && problems[1].key == "power");
    // TWR: launch below the warning, the weakest upper stage named
    auto weak = preflight_checklist(checklist_report(kAllOk, "", "st=2,1500,1700,1.10,60\nst=1,800,900,0.62,90\nst=0,400,450,0.41,30\n"), twr);
    CHECK(weak[7].level == CheckLevel::Warn && weak[7].reason == "TWR 1.10");
    CHECK(weak[8].level == CheckLevel::Warn && weak[8].reason == "0.41 STAGE 0");
    auto grounded = preflight_checklist(checklist_report(kAllOk, "", "st=1,1500,1700,0.80,60\n"), twr);
    CHECK(grounded[7].level == CheckLevel::Bad && grounded[8].level == CheckLevel::Ok);
    CHECK(checklist_summary(weak) == "2 WARNINGS");
    // while KSP computes delta-v the TWR checks wait; no stage with thrust: not judged either
    auto pending = preflight_checklist(checklist_report(kAllOk, "", "dv=pending\n"), twr);
    CHECK(pending[7].level == CheckLevel::Unknown && pending[8].level == CheckLevel::Unknown);
    CHECK(checklist_summary(pending) == "ALL CLEAR");
    CHECK(checklist_summary({}) == "CHECKING" && checklist_worst({}) == CheckLevel::Unknown);
    // an older plugin sends no chk= line: no checklist at all, even with stages to judge
    CHECK(preflight_checklist(checklist_report("", "parts:42/255", kGoodStages), twr).empty());
}

TEST(preflight_checklist_limits_fail_on_the_first_limit_over_and_cost_over_funds) {
    const TwrLimits twr;
    auto ok = preflight_checklist(checklist_report(kAllOk, "parts:73/255,mass:129.1/140,height:20.2/-1,width:5.2/-1,cost:62444/120000", kGoodStages), twr);
    CHECK(ok.size() == 10 && ok[9].key == "limits" && ok[9].level == CheckLevel::Ok && checklist_summary(ok) == "ALL CLEAR");
    auto parts = preflight_checklist(checklist_report(kAllOk, "parts:73/30,mass:129.1/18,cost:62444/120000", kGoodStages), twr);
    CHECK(parts[9].level == CheckLevel::Bad && parts[9].reason == "PARTS 73 / 30");
    auto mass = preflight_checklist(checklist_report(kAllOk, "parts:20/30,mass:129.1/18", kGoodStages), twr);
    CHECK(mass[9].reason == "MASS 129.1 / 18.0 T");
    auto cost = preflight_checklist(checklist_report(kAllOk, "parts:20/30,cost:62444/41200", kGoodStages), twr);
    CHECK(cost[9].level == CheckLevel::Bad && cost[9].reason == "COST OVER FUNDS");
    // the vehicle figures carry their limits
    const ShipReport r = checklist_report(kAllOk, "parts:73/255,mass:129.1/140,height:20.2/-1,cost:62444/1041200", kGoodStages);
    CHECK(limit_suffix(r, "parts") == "/ 255" && limit_suffix(r, "mass") == "/ 140.0 t");
    CHECK(limit_suffix(r, "height") == "" && limit_suffix(r, "width") == "" && limit_suffix(r, "cost") == "/ 1,041,200");
    CHECK(!over_limit(r, "parts") && over_limit(checklist_report(kAllOk, "parts:73/30", kGoodStages), "parts"));
    CHECK(limit_suffix(checklist_report(kAllOk, "", kGoodStages), "parts").empty());
}

TEST(ship_report_twr_levels_follow_the_vab_thresholds) {
    // launch stage = first in firing order with delta-v; the clamp-only stage before it is not judged
    auto twr_report = [](double launch, double upper, double last) {
        return *parse_ship_report(fmt::str("v=1 rev=1\nst=4,0,0,0.00,0,clamps:1\nst=3,1500,1700,%.2f,60\n"
                                           "st=2,1800,1900,%.2f,90\nst=1,900,950,%.2f,40\nst=0,0,0,0.00,0,chutes:1\n",
                                           launch, upper, last));
    };
    const TwrLimits limits;  // 1.0 red / 1.2 amber at launch, 0.8 amber above
    ShipReport r = twr_report(0.99, 0.79, 0.80);
    CHECK_EQ(launch_stage_index(r), 1);
    CHECK(twr_level(r, 0, limits) == TwrLevel::None);  // no delta-v: no thrust to judge
    CHECK(twr_level(r, 1, limits) == TwrLevel::Bad);
    CHECK(twr_level(r, 2, limits) == TwrLevel::Warn);
    CHECK(twr_level(r, 3, limits) == TwrLevel::Ok);    // 0.80 is not below 0.8
    CHECK(twr_level(r, 4, limits) == TwrLevel::None);
    CHECK(twr_level(r, 9, limits) == TwrLevel::None);
    CHECK(launch_twr_level(r, limits) == TwrLevel::Bad);
    CHECK(upper_twr_level(r, limits) == TwrLevel::Warn);
    r = twr_report(1.00, 0.80, 2.5);  // the limits themselves pass the lower bands
    CHECK(launch_twr_level(r, limits) == TwrLevel::Warn);
    CHECK(upper_twr_level(r, limits) == TwrLevel::Ok);
    r = twr_report(1.20, 1.0, 1.0);
    CHECK(launch_twr_level(r, limits) == TwrLevel::Ok);
    // configurable: a stricter pad rule turns the same ship red
    TwrLimits strict{1.3, 1.5, 1.1};
    CHECK(launch_twr_level(r, strict) == TwrLevel::Bad);
    CHECK(upper_twr_level(r, strict) == TwrLevel::Warn);
    // the shared sample: launch 1.63 fine, last stage 0.62 amber; a pending report judges nothing
    auto sample = parse_ship_report(golden_ship_report());
    CHECK(sample && launch_twr_level(*sample, limits) == TwrLevel::Ok && twr_level(*sample, 2, limits) == TwrLevel::Warn);
    sample->delta_v_pending = true;
    CHECK(launch_twr_level(*sample, limits) == TwrLevel::None && upper_twr_level(*sample, limits) == TwrLevel::None);
}

TEST(config_vab_twr_thresholds_are_validated) {
    Config cfg;
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/config.toml");
    std::stringstream buf;
    buf << in.rdbuf();
    apply_toml(cfg, parse_toml(buf.str()));
    CHECK_EQ(cfg.vab.twr.launch_bad, 1.0);
    CHECK_EQ(cfg.vab.twr.launch_warn, 1.2);
    CHECK_EQ(cfg.vab.twr.upper_warn, 0.8);
    apply_toml(cfg, parse_toml("[vab]\nlaunch_twr_min = 1.1\nlaunch_twr_warn = 1.4\nupper_twr_warn = 0.5\n"));
    CHECK_EQ(cfg.vab.twr.launch_bad, 1.1);
    CHECK_EQ(cfg.vab.twr.launch_warn, 1.4);
    CHECK_EQ(cfg.vab.twr.upper_warn, 0.5);
    for (const char* bad : {"[vab]\nlaunch_twr_min = 0\n", "[vab]\nupper_twr_warn = -1\n", "[vab]\nlaunch_twr_warn = \"high\"\n",
                            "[vab]\nupper_twr_warn = 1000\n", "[vab]\nlaunch_twr_min = 2\nlaunch_twr_warn = 1.5\n"}) {
        Config c2 = cfg;
        bool threw = false;
        try {
            apply_toml(c2, parse_toml(bad));
        } catch (const std::runtime_error& e) {
            threw = std::string(e.what()).find("vab.") != std::string::npos;
        }
        CHECK(threw);
        CHECK_EQ(c2.vab.twr.launch_bad, 1.1);  // a rejected file leaves the thresholds as they were
    }
}

TEST(config_vab_destinations_and_target) {
    Config cfg;
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/config.toml");
    std::stringstream buf;
    buf << in.rdbuf();
    apply_toml(cfg, parse_toml(buf.str()));
    CHECK_EQ(cfg.vab.target, "mun_landing");
    CHECK(cfg.vab.destinations.size() >= 4 && static_cast<int>(cfg.vab.destinations.size()) <= MAX_DESTINATIONS);
    std::map<std::string, double> by_key;
    for (const auto& d : cfg.vab.destinations) by_key[d.key] = d.delta_v;
    CHECK_EQ(static_cast<int>(cfg.vab.destinations.size()), MAX_DESTINATIONS);
    CHECK_EQ(cfg.vab.atmosphere_dv, 1200.0);
    // community delta-v map, cumulative from the pad, no aerobraking (config.toml comment, docs/hmi.rst)
    CHECK_EQ(by_key["kerbin_orbit"], 3400.0);
    CHECK_EQ(by_key["mun_orbit"], 4570.0);
    CHECK_EQ(by_key["mun_landing"], 5150.0);
    CHECK_EQ(by_key["minmus_orbit"], 4490.0);
    CHECK_EQ(by_key["minmus_landing"], 4670.0);
    CHECK_EQ(by_key["duna_orbit"], 5090.0);
    CHECK_EQ(by_key["duna_landing"], 6540.0);
    // every body other than Kerbin has an orbit and, except Eve (aerobraking), a landing for the app-driven target
    for (const char* body : {"mun", "minmus", "duna", "ike", "dres"})
        CHECK(by_key.count(std::string(body) + "_orbit") && by_key.count(std::string(body) + "_landing"));
    for (size_t i = 1; i < cfg.vab.destinations.size(); ++i)
        CHECK(cfg.vab.destinations[i - 1].delta_v <= cfg.vab.destinations[i].delta_v);  // sorted for display
    // a local file adds a destination, changes another and picks it as the target
    apply_toml(cfg, parse_toml("[vab]\ntarget = \"duna_landing\"\natmosphere_dv = 900\n[vab.destinations]\n"
                               "duna_landing = 9000\nmun_orbit = 4300\n"));
    CHECK_EQ(cfg.vab.target, "duna_landing");
    CHECK_EQ(cfg.vab.atmosphere_dv, 900.0);
    CHECK_EQ(cfg.vab.destinations.back().key, "duna_landing");
    by_key.clear();
    for (const auto& d : cfg.vab.destinations) by_key[d.key] = d.delta_v;
    CHECK_EQ(by_key["mun_orbit"], 4300.0);
    // dotted table names are parsed part by part
    CHECK_EQ(parse_toml("[ vab . destinations ]\nx = 1\n").count("vab.destinations.x"), size_t(1));
    for (const char* bad : {"[vab]\ntarget = \"nowhere\"\n", "[vab.destinations]\nmoon = 0\n",
                            "[vab.destinations]\nmoon = -5\n", "[vab.destinations]\nmoon = \"far\"\n",
                            "[vab.destinations]\nMoon = 100\n", "[vab.destinations]\nmoon = 1e9\n",
                            "[vab]\natmosphere_dv = -1\n", "[vab]\natmosphere_dv = 100001\n", "[vab]\natmosphere_dv = nan\n",
                            "[vab]\natmosphere_dv = \"low\"\n"}) {
        Config c2 = cfg;
        bool threw = false;
        try {
            apply_toml(c2, parse_toml(bad));
        } catch (const std::runtime_error& e) {
            threw = std::string(e.what()).find("vab.") != std::string::npos;  // the error names the key
        }
        CHECK(threw);
    }
    Config many;
    std::string thirteen = "[vab.destinations]\n";
    for (int i = 0; i <= MAX_DESTINATIONS; ++i) thirteen += "d" + std::to_string(i) + " = " + std::to_string(1000 + i) + "\n";
    bool threw = false;
    try {
        apply_toml(many, parse_toml(thirteen));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(Config().vab.destinations.empty());  // no config: the report shows no destinations, nothing breaks
}

namespace {
std::optional<ShipReport> fixture_report(const std::string& name) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + name);
    std::stringstream buf;
    buf << in.rdbuf();
    return parse_ship_report(buf.str());
}
}  // namespace

// The live Kerbal X (KSP 1.12.5, VAB): the app's total stays KSP's, the mission delta-v counts the ascent at
// Kerbin sea level up to [vab] atmosphere_dv and the upper stages in vacuum.
TEST(mission_delta_v_counts_the_ascent_at_sea_level_and_upper_stages_in_vacuum) {
    auto asl = fixture_report("ship_report_kerbal_x.txt");
    CHECK(asl && asl->has_kerbin_asl && asl->stages.size() == 8);
    CHECK_EQ(asl->total_delta_v(), 4328.0);
    CHECK_EQ(asl->stages.at(5).delta_v_kerbin_asl, 631.0);
    MissionDeltaV m = mission_delta_v(*asl, 1200);
    CHECK_EQ(m.total, 257.0 + 304 + 372 + 2764 + 2452);  // 6149
    CHECK(m.kerbin_asl && m.per_stage.size() == 8 && m.per_stage.at(5) == 2452 && m.per_stage.at(3) == 2764);
    CHECK_EQ(mission_basis(*asl, m), "ASCENT KERBIN ASL, UPPER STAGES VAC");
    CHECK_EQ(events_text(asl->stages.back()), "CHUTE");
    // another body in the app (Duna, vacuum): same mission delta-v from the kasl= line
    auto duna = fixture_report("ship_report_kerbal_x_duna.txt");
    CHECK(duna && duna->total_delta_v() == 6527);  // KSP shows 6528 (it sums unrounded stages)
    CHECK_EQ(mission_delta_v(*duna, 1200).total, 6149.0);
    // an older plugin without kasl=: the app's values stand in for the ascent, and the basis says so
    ShipReport old = *duna;
    old.has_kerbin_asl = false;
    for (auto& st : old.stages) st.delta_v_kerbin_asl = std::numeric_limits<double>::quiet_NaN();
    MissionDeltaV mo = mission_delta_v(old, 1200);
    CHECK(!mo.kerbin_asl && mo.total == 6527);
    CHECK(mission_basis(old, mo).find("NO KERBIN ASL DATA") != std::string::npos);
    // ...but Kerbin sea level in the app is the ascent figure itself
    ShipReport old_asl = *asl;
    old_asl.has_kerbin_asl = false;
    for (auto& st : old_asl.stages) st.delta_v_kerbin_asl = std::numeric_limits<double>::quiet_NaN();
    CHECK(mission_delta_v(old_asl, 1200).kerbin_asl && mission_delta_v(old_asl, 1200).total == 6149);
    // atmosphere_dv 0: every stage in vacuum; huge: everything at sea level (the app's total)
    CHECK_EQ(mission_delta_v(*asl, 0).total, asl->total_delta_v_vac());
    CHECK_EQ(mission_delta_v(*asl, 100000).total, 4328.0);
    // pending: nothing
    ShipReport pending = *asl;
    pending.delta_v_pending = true;
    CHECK_EQ(mission_delta_v(pending, 1200).total, 0.0);
    // malformed kasl= is rejected like any known field
    CHECK(!parse_ship_report("v=1 rev=1\nst=1,1,1,1,1\nkasl=1:x\n"));
    CHECK(!parse_ship_report("v=1 rev=1\nst=1,1,1,1,1\nkasl=12\n"));
}

// The change readout (docs/hmi.rst "Change readout"): an edit is measured from the last settled report to the next one,
// across KSP's dv=pending; a new pending report, another craft or another app situation drop the readout.
TEST(ship_change_tracker_measures_each_edit_between_settled_reports) {
    const auto kx = fixture_report("ship_report_kerbal_x.txt");
    CHECK(kx.has_value());
    auto report = [&](uint32_t rev, const std::function<void(ShipReport&)>& edit = {}) {
        ShipReport r = *kx;
        r.revision = rev;
        if (edit) edit(r);
        return std::make_shared<const ShipReport>(r);
    };
    auto pending = [&](uint32_t rev) {
        return report(rev, [](ShipReport& r) { r.stages.clear(), r.delta_v_pending = true, r.mass = 130.3, r.parts = 76; });
    };
    auto bigger = [](ShipReport& r) { r.stages.at(5).delta_v_vac = 2664, r.mass = 130.3, r.parts = 76; };
    ShipChangeTracker t;
    const auto a = report(4);
    CHECK(!t.update(a, 100));    // the first report: nothing to compare with
    CHECK(!t.update(a, 101));    // the same revision again
    CHECK(!t.update(pending(5), 102));  // KSP recomputes after the edit
    const auto c = report(6, bigger);
    auto change = t.update(c, 103);
    CHECK(change && change->before == a && change->after == c && change->at == 103);
    CHECK(t.update(c, 112.9) == change);  // shown for SHIP_CHANGE_SECONDS...
    CHECK(!t.update(c, 113));             // ...then gone
    // a revision whose figures did not move (crew, action groups, editor page) keeps the readout
    ShipChangeTracker keep;
    keep.update(a, 0), keep.update(c, 1);
    const auto crew = report(7, [&](ShipReport& r) { bigger(r), r.crew = 2, r.editor_mode = "crew"; });
    CHECK(keep.update(crew, 2) && keep.update(crew, 2)->after == c);
    // the next edit is measured from the last settled report, and its pending report hides the old readout
    CHECK(!keep.update(pending(8), 3));
    const auto d = report(9, [&](ShipReport& r) { bigger(r), r.mass = 131.0; });
    CHECK(keep.update(d, 4) && keep.update(d, 4)->before == crew && keep.update(d, 4)->after == d);
    // another craft (name), another app situation, an empty craft or no report: start again without a readout
    ShipChangeTracker other;
    other.update(a, 0);
    CHECK(!other.update(report(5, [&](ShipReport& r) { bigger(r), r.name = "Kerbal Y"; }), 1));
    CHECK(other.update(report(6, [&](ShipReport& r) { bigger(r), r.name = "Kerbal Y", r.parts = 80; }), 2));
    CHECK(!other.update(report(7, [&](ShipReport& r) { r.name = "Kerbal Y", r.situation = "duna_vac"; }), 3));
    CHECK(!other.update(nullptr, 4));
    CHECK(!other.update(report(1, bigger), 5));  // back in the editor: a first report again
    const auto empty = std::make_shared<const ShipReport>(*parse_ship_report(
        "v=1 rev=2 facility=vab name=Kerbal%20X sit=kerbin_asl\nmass=0 dry=0 cost=0 parts=0 crew=0 seats=0 engines=0\ndv=pending\n"));
    CHECK(!other.update(empty, 6));
    CHECK(!other.update(report(3), 7));  // New, then parts again: nothing to compare the first part with
}

TEST(ship_change_items_show_mission_delta_v_launch_twr_mass_and_parts) {
    const auto kx = fixture_report("ship_report_kerbal_x.txt");
    CHECK(kx.has_value());
    auto edited = [&](const std::function<void(ShipReport&)>& edit) {
        auto r = std::make_shared<ShipReport>(*kx);
        edit(*r);
        return std::shared_ptr<const ShipReport>(r);
    };
    const auto before = std::make_shared<const ShipReport>(*kx);
    const TwrLimits limits;  // launch amber below 1.2, red below 1.0
    // a bigger upper tank: +212 m/s in vacuum, heavier, the launch stage now under 1.2
    ShipChange c{before, edited([](ShipReport& r) {
                     r.stages.at(5).delta_v_vac = 2664, r.stages.at(0).twr = 1.15, r.mass = 130.30, r.parts = 76;
                 }), 0};
    auto items = change_items(c, 1200, limits);
    CHECK_EQ(items.size(), size_t(4));
    CHECK_EQ(items.at(0).label, "MISSION DELTA-V");
    CHECK_EQ(items.at(0).value, "+212 m/s");
    CHECK(items.at(0).tone == ChangeTone::Better);
    CHECK_EQ(items.at(1).value, "1.88 TO 1.15");
    CHECK(items.at(1).tone == ChangeTone::Worse);  // Ok -> amber
    CHECK_EQ(items.at(2).value, "+1.20 t");
    CHECK_EQ(items.at(3).value, "+3");
    CHECK_EQ(change_line(items, " / "), "MISSION DELTA-V +212 m/s / LAUNCH TWR 1.88 TO 1.15 / MASS +1.20 t / PARTS +3");
    // the reverse edit: less delta-v is worse, the launch TWR back to Ok is better, the sign never reads "-0"
    std::swap(c.before, c.after);
    items = change_items(c, 1200, limits);
    CHECK_EQ(change_line(items, " / "), "MISSION DELTA-V -212 m/s / LAUNCH TWR 1.15 TO 1.88 / MASS -1.20 t / PARTS -3");
    CHECK(items.at(0).tone == ChangeTone::Worse && items.at(1).tone == ChangeTone::Better);
    // only what moved at the precision shown: a lower-stage sea-level change inside the ascent moves the mission
    // delta-v; a TWR change below 0.005 and a mass change below 0.005 t are not shown
    c = ShipChange{before, edited([](ShipReport& r) {
                       r.stages.at(0).delta_v_kerbin_asl = 300, r.stages.at(0).twr = 1.8801, r.mass = 129.102;
                   }), 0};
    items = change_items(c, 1200, limits);
    CHECK_EQ(items.size(), size_t(1));
    CHECK_EQ(items.at(0).value, "+43 m/s");
    // a launch stage that loses its engines: no TWR any more, nothing lifts off (worse)
    c = ShipChange{before, edited([](ShipReport& r) {
                       for (auto& st : r.stages) st.delta_v = st.delta_v_kerbin_asl = st.delta_v_vac = 0, st.twr = 0;
                   }), 0};
    items = change_items(c, 1200, limits);
    CHECK(items.size() == 2 && items.at(0).value == "-6149 m/s" && items.at(1).value == "1.88 TO --");
    CHECK(items.at(1).tone == ChangeTone::Bad);  // into the red range
    // under 1.0 at launch is red too; from red to amber is better
    c = ShipChange{before, edited([](ShipReport& r) { r.stages.at(0).twr = .95; }), 0};
    CHECK(change_items(c, 1200, limits).at(0).tone == ChangeTone::Bad);
    std::swap(c.before, c.after);
    c.after = edited([](ShipReport& r) { r.stages.at(0).twr = 1.1; });
    CHECK(change_items(c, 1200, limits).at(0).tone == ChangeTone::Better);
    // nothing moved, or a side still pending: no items
    CHECK(change_items(ShipChange{before, before, 0}, 1200, limits).empty());
    CHECK(change_items(ShipChange{before, edited([](ShipReport& r) { r.stages.clear(), r.delta_v_pending = true; }), 0},
                       1200, limits).empty());
    CHECK(change_items(ShipChange{}, 1200, limits).empty());
}

TEST(vab_target_follows_the_delta_v_app_body) {
    std::vector<Destination> d = {{"kerbin_orbit", 3400}, {"mun_orbit", 4570}, {"mun_landing", 5150},
                                  {"duna_orbit", 5090}, {"eve_orbit", 5850}, {"ike_landing", 5330}};
    auto pick = [&](const std::string& sit) {
        ShipReport r;
        r.situation = sit;
        TargetChoice t = choose_target(&r, d, "mun_landing");
        return (t.destination ? t.destination->key : std::string("-")) + (t.from_app ? "@app" : "@config");
    };
    CHECK_EQ(pick("kerbin_asl"), "mun_landing@config");
    CHECK_EQ(pick("kerbin_vac"), "mun_landing@config");
    CHECK_EQ(pick("mun_asl"), "mun_landing@app");
    CHECK_EQ(pick("mun_alt"), "mun_landing@app");
    CHECK_EQ(pick("mun_vac"), "mun_orbit@app");
    CHECK_EQ(pick("duna_vac"), "duna_orbit@app");
    CHECK_EQ(pick("duna_asl"), "duna_orbit@app");  // no duna_landing configured: its orbit
    CHECK_EQ(pick("eve_asl"), "eve_orbit@app");
    CHECK_EQ(pick("ike_vac"), "ike_landing@app");
    CHECK_EQ(pick("jool_vac"), "mun_landing@config");  // nothing for Jool: the configured target
    CHECK_EQ(pick("odd"), "mun_landing@config");
    CHECK(choose_target(nullptr, d, "nowhere").destination == nullptr);
    ShipReport r;
    r.situation = "sun_vac";
    CHECK(r.situation_body() == "sun" && r.situation_mode() == "vac");
    r.situation = "vac";
    CHECK(r.situation_body().empty() && r.situation_mode().empty());
    // an empty craft (New in the editor) is not "calculating"
    auto empty = parse_ship_report("v=1 rev=25 facility=vab name=Untitled%20Space%20Craft sit=kerbin_vac\n"
                                   "mass=0.00 dry=0.00 cost=0 parts=0 crew=0 seats=0 size=0.0,0.0 engines=0\ndv=pending\n");
    CHECK(empty && empty->empty_craft() && empty->delta_v_pending);
    CHECK(!fixture_report("ship_report_kerbal_x.txt")->empty_craft());
}

namespace {
std::string base64(const std::vector<uint8_t>& in) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        uint32_t n = uint32_t(in[i]) << 16 | (i + 1 < in.size() ? uint32_t(in[i + 1]) << 8 : 0) | (i + 2 < in.size() ? in[i + 2] : 0);
        out += A[n >> 18 & 63], out += A[n >> 12 & 63];
        out += i + 1 < in.size() ? A[n >> 6 & 63] : '=';
        out += i + 2 < in.size() ? A[n & 63] : '=';
    }
    return out;
}
// A W x H look: northern half one colour, southern half another.
std::string look_text(int w, int h, std::array<uint8_t, 3> north, std::array<uint8_t, 3> south, const std::string& hash) {
    std::vector<uint8_t> rgb;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < 3; ++k) rgb.push_back(y < h / 2 ? north[size_t(k)] : south[size_t(k)]);
    return "v1 " + std::to_string(w) + " " + std::to_string(h) + " " + hash + " " + base64(rgb);
}
}  // namespace

TEST(body_looks_parse_and_render_a_lit_sphere) {
    CHECK(base64_decode("TWFu") == std::vector<uint8_t>({'M', 'a', 'n'}));
    CHECK(base64_decode("TWE=") == std::vector<uint8_t>({'M', 'a'}));
    CHECK(!base64_decode("TW!u"));
    const auto list = parse_body_look_list("v1 256 128 Duna=0a0b0c0d The%20Mun=11111111");
    CHECK(list && list->size() == 2 && list->at("Duna") == "0a0b0c0d" && list->at("The Mun") == "11111111");
    CHECK(!parse_body_look_list("v2 256 128"));
    CHECK(!parse_body_look(""));
    CHECK(!parse_body_look("v1 4 2 h " + base64({1, 2, 3})));  // wrong size
    const auto look = parse_body_look(look_text(16, 8, {20, 90, 200}, {200, 60, 30}, "cafe0001"));
    CHECK(look && look->width == 16 && look->hash == "cafe0001");
    if (!look) return;
    // The average weighs both halves alike: half ocean blue, half desert red.
    CHECK(std::abs(int(look->average[0]) - 110) <= 2 && std::abs(int(look->average[2]) - 115) <= 2);
    const int n = 64;
    const auto disc = render_body_disc(*look, n);
    auto at = [&](int x, int y) { return disc[size_t(y) * n + x]; };
    auto red = [](uint32_t p) { return int(p >> 16 & 255); };
    auto blue = [](uint32_t p) { return int(p & 255); };
    CHECK(at(0, 0) == 0xff000000u);                        // outside the disc
    CHECK(blue(at(n / 2, n / 4)) > red(at(n / 2, n / 4)));  // north: the ocean
    CHECK(red(at(n / 2, 3 * n / 4)) > blue(at(n / 2, 3 * n / 4)));
    CHECK(blue(at(n / 3, n / 4)) > blue(at(2 * n / 3 + 8, n / 4)));  // lit from the left
}

TEST(body_look_poller_fetches_changed_looks_a_few_at_a_time) {
    std::atomic<uint32_t> revision{1};
    std::atomic<bool> missing{false};
    std::atomic<int> looks{0};
    std::string list = "v1 16 8";
    for (int i = 0; i < 5; ++i) list += " B" + std::to_string(i) + "=0000000" + std::to_string(i);
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (missing) return {"", false, "No such service KSPHMIBodies"};
        if (proc == "Revision") return {pb::enc_uint32(revision)};
        if (proc == "List") return {pb::enc_string(list)};
        if (proc == "Look") {
            ++looks;
            const std::string name = pb::dec_string(args.at(0));
            return {pb::enc_string(look_text(16, 8, {1, 2, 3}, {4, 5, 6}, "0000000" + name.substr(1)))};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    BodyLookPoller poller;
    auto a = poller.poll(c, 0, "B4");
    CHECK(a && a->size() == 3 && a->count("B4"));  // the body we orbit comes first
    auto b = poller.poll(c, .1);
    CHECK(b && b->size() == 5);
    CHECK(poller.poll(c, .2) == b && looks == 5);  // nothing changed: no calls
    list = "v1 16 8 B0=00000000 B1=00000009";      // B1 restyled, the rest gone from the list
    revision = 2;
    auto d = poller.poll(c, 2.5);
    CHECK(looks == 6 && d && d->count("B1"));
    CHECK(poller.poll(c, 2.6) == d && looks == 6);  // the look's own hash differs from the list's: no refetch loop
    missing = true;  // an older DLL: the looks held stay, nothing breaks
    revision = 3;
    CHECK(poller.poll(c, 5) == d);
}

namespace {
#ifdef KSPHMI_HAVE_ZLIB
// A PNG as zlib writes it, each row with filter `y % 5` (None, Sub, Up, Average, Paeth), RGBA or RGB.
std::vector<uint8_t> test_png(int w, int h, const std::vector<uint8_t>& rgba, bool alpha) {
    const int bpp = alpha ? 4 : 3;
    const size_t stride = size_t(w) * bpp;
    std::vector<uint8_t> raw;
    std::vector<uint8_t> prev(stride, 0), row(stride);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < bpp; ++c) row[size_t(x) * bpp + c] = rgba[(size_t(y) * w + x) * 4 + c];
        const int filter = y % 5;
        raw.push_back(uint8_t(filter));
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= size_t(bpp) ? row[i - bpp] : 0, b = y > 0 ? prev[i] : 0, c = y > 0 && i >= size_t(bpp) ? prev[i - bpp] : 0;
            int p = 0;
            if (filter == 1) p = a;
            if (filter == 2) p = b;
            if (filter == 3) p = (a + b) / 2;
            if (filter == 4) {
                const int q = a + b - c, pa = std::abs(q - a), pb = std::abs(q - b), pc = std::abs(q - c);
                p = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            raw.push_back(uint8_t(row[i] - p));
        }
        prev = row;
    }
    uLongf n = compressBound(uLong(raw.size()));
    std::vector<uint8_t> z(n);
    compress(z.data(), &n, raw.data(), uLong(raw.size()));
    z.resize(n);
    std::vector<uint8_t> png = {137, 80, 78, 71, 13, 10, 26, 10};
    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        const uint32_t len = uint32_t(data.size());
        for (int s = 24; s >= 0; s -= 8) png.push_back(uint8_t(len >> s));
        std::vector<uint8_t> body(type, type + 4);
        body.insert(body.end(), data.begin(), data.end());
        png.insert(png.end(), body.begin(), body.end());
        const uint32_t crc = uint32_t(crc32(0, body.data(), uInt(body.size())));
        for (int s = 24; s >= 0; s -= 8) png.push_back(uint8_t(crc >> s));
    };
    std::vector<uint8_t> ihdr;
    for (uint32_t v : {uint32_t(w), uint32_t(h)})
        for (int s = 24; s >= 0; s -= 8) ihdr.push_back(uint8_t(v >> s));
    ihdr.insert(ihdr.end(), {8, uint8_t(alpha ? 6 : 2), 0, 0, 0});
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    return png;
}
#endif
}  // namespace

TEST(body_detail_looks_parse_decode_and_find_the_water) {
    // The shared fixture (tools/plugin-shipreport-tests/BodyLookTests.cs writes it): an 8 x 4 RGBA map, left half
    // ocean (alpha 255, bluer), right half land, as a PNG with stored deflate blocks.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_look_detail_v2.txt");
    std::string list_line, part_line;
    std::getline(in, list_line);
    std::getline(in, part_line);
    const auto list = parse_body_detail_list(list_line);
    CHECK(list && list->size() == 1 && list->count("The Mun"));
    if (!list || !list->count("The Mun")) return;
    const BodyDetailInfo info = list->at("The Mun");
    CHECK(info.width == 8 && info.height == 4 && info.hash.size() == 8 && info.bytes == 200);
    const auto part = parse_body_detail_part(part_line);
    CHECK(part && part->hash == info.hash && part->total == info.bytes && part->offset == 0 && part->bytes.size() == info.bytes);
    if (!part) return;
    CHECK(fnv1a_hex(part->bytes) == info.hash);
    CHECK(!parse_body_detail_list("v1 Kerbin=8x4:00000000:10") && !parse_body_detail_list("v2 Kerbin=8x4:00000000:0"));
    CHECK(parse_body_detail_list("v2") && parse_body_detail_list("v2")->empty());
    CHECK(!parse_body_detail_part("") && !parse_body_detail_part("v2 abcd 10 10 AAAA"));  // offset past the end
    CHECK(body_detail_file("/c", "The Mun", "0a1b2c3d") == "/c/The%20Mun-0a1b2c3d.png");
    if (!png_supported()) return;  // a build without zlib keeps the small looks
    const auto detail = make_body_detail(part->bytes, info.hash);
    CHECK(detail && detail->width == 8 && detail->height == 4 && detail->argb.size() == 32 && detail->gloss.size() == 32);
    if (!detail || detail->gloss.size() != 32) return;
    // Pixel (x, y): red x * 30, green y * 60 + 10, blue 200 - x * 20, opaque; water on the left.
    CHECK(detail->argb[size_t(1 * 8 + 3)] == (0xff000000u | uint32_t(90) << 16 | uint32_t(70) << 8 | 140u));
    CHECK(detail->gloss[0] == 255 && detail->gloss[7] == 0 && detail->gloss[3 * 8 + 3] == 255 && detail->gloss[3 * 8 + 4] == 0);
#ifdef KSPHMI_HAVE_ZLIB
    // Every PNG filter, compressed; RGB has no gloss; a mask whose low side is the bluer one is turned round.
    std::vector<uint8_t> rgba;
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 12; ++x)
            rgba.insert(rgba.end(), {uint8_t(x * 21 + y), uint8_t(y * 25), uint8_t(x < 6 ? 30 : 220), uint8_t(x < 6 ? 255 : 0)});
    const auto png = test_png(12, 10, rgba, true);
    const auto img = decode_png(png);
    CHECK(img && img->width == 12 && img->height == 10 && img->channels == 4 && img->pixels == rgba);
    const auto turned = make_body_detail(png, "x");
    CHECK(turned && turned->gloss.size() == 120 && turned->gloss[0] == 0 && turned->gloss[11] == 255);
    const auto rgb = make_body_detail(test_png(12, 10, rgba, false), "y");
    CHECK(rgb && rgb->gloss.empty() && rgb->argb[5] == (0xff000000u | uint32_t(105) << 16 | 30u));
    std::vector<uint8_t> broken = png;
    broken[broken.size() / 2] ^= 0x55;
    CHECK(!decode_png(broken));
    CHECK(!decode_png({1, 2, 3}));
#endif
}

TEST(body_detail_poller_downloads_once_and_reads_the_disk_cache_after) {
    // MAP VIEW asks for Kerbin's detail look: the PNG comes in parts, is checked against its hash, saved and decoded;
    // a new poller (a restart) reads it from the disk without asking the game; a body no longer wanted is dropped.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_look_detail_v2.txt");
    std::string fixture_list, fixture_part;
    std::getline(in, fixture_list);
    std::getline(in, fixture_part);
    const auto part = parse_body_detail_part(fixture_part);
    CHECK(part.has_value());
    if (!part) return;
    const std::vector<uint8_t> png = part->bytes;
    const std::string hash = part->hash;
    std::atomic<int> details_calls{0}, part_calls{0};
    std::atomic<bool> missing{false};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (missing) return {"", false, "No such procedure KSPHMIBodies.Details"};
        if (proc == "Details") {
            ++details_calls;
            return {pb::enc_string("v2 Kerbin=8x4:" + hash + ":" + std::to_string(png.size()))};
        }
        if (proc == "DetailPart") {  // 64 bytes per part, so the download takes several polls
            ++part_calls;
            const std::string name = pb::dec_string(args.at(0)), h = pb::dec_string(args.at(1));
            const size_t offset = size_t(pb::dec_sint32(args.at(2)));
            if (name != "Kerbin" || h != hash || offset >= png.size()) return {pb::enc_string("")};
            const size_t n = std::min<size_t>(64, png.size() - offset);
            return {pb::enc_string("v2 " + hash + " " + std::to_string(png.size()) + " " + std::to_string(offset) + " " +
                                   base64(std::vector<uint8_t>(png.begin() + long(offset), png.begin() + long(offset + n))))};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    const std::string dir = check::make_temp_dir("ksphmi-looks");
    BodyDetailPoller poller(dir);
    CHECK(!poller.poll(c, 0, {}) && details_calls == 0);  // nothing drawn large: no calls
    std::shared_ptr<const BodyDetails> got;
    for (int i = 0; i < 10 && !(got && got->count("Kerbin")); ++i) got = poller.poll(c, .1 * (i + 1), {"Kerbin", "Mun"});
    if (!png_supported()) {
        CHECK(!got && part_calls == 0);
        return;
    }
    CHECK(got && got->count("Kerbin") && part_calls == 4 && details_calls == 1);  // 200 bytes in 64-byte parts
    if (!got || !got->count("Kerbin")) return;
    CHECK(got->at("Kerbin")->width == 8 && !got->at("Kerbin")->gloss.empty());
    CHECK(std::filesystem::file_size(body_detail_file(dir, "Kerbin", hash)) == png.size());
    CHECK(poller.poll(c, 2, {"Kerbin"}) == got && part_calls == 4);  // held: nothing fetched again
    const auto dropped = poller.poll(c, 3, {"Mun"});
    CHECK(dropped && dropped->empty());  // Kerbin no longer drawn large: its 8 MB go
    BodyDetailPoller restarted(dir);
    const auto again = restarted.poll(c, 0, {"Kerbin"});
    CHECK(again && again->count("Kerbin") && restarted.disk_reads == 1 && part_calls == 4);
    missing = true;  // an older DLL: the details held stay, nothing breaks
    BodyDetailPoller old(dir);
    CHECK(!old.poll(c, 0, {"Kerbin"}) && old.lists == 1);
    CHECK(!old.poll(c, 1, {"Kerbin"}) && old.lists == 1);  // retried after 30 s, not every poll
}

TEST(cloud_report_v1_fixture_places_and_turns_the_layers) {
    // hmi-cpp/tests/data/body_clouds_v1.txt (written by the plugin tests, CloudFormat): two synthetic Kerbin layers.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_clouds_v1.txt");
    std::stringstream text;
    text << in.rdbuf();
    const auto r = parse_cloud_report(text.str());
    CHECK(r && r->ut == 1000 && r->layers.size() == 2);
    if (!r || r->layers.size() != 2) return;
    const CloudLayer& base = r->layers[0];
    CHECK(base.name == "Kerbin-base-layer" && base.body == "Kerbin" && base.detail == std::string("Kerbin") + CLOUD_LOOK + "Kerbin-base-layer");
    CHECK(base.altitude == 2200 && base.tint[0] == 2 && base.tint[3] == 1);
    CHECK(r->layers[1].name == "Kerbin top" && r->layers[1].altitude == 10000 && r->layers[1].rate == 0);
    CHECK(r->of("Kerbin").size() == 2 && r->of("Duna").empty());
    // The base layer: EVE's mainRotationQ of 30 degrees about the axis at UT 1000, turning once per 120000 s.
    CHECK(std::fabs(base.rate - 2 * PI / 120000) < 1e-15 && std::fabs(base.axis[2] - 1) < 1e-12);
    double m[9];
    cloud_frame(base, r->ut, r->ut, m);
    for (int i = 0; i < 9; ++i) CHECK(m[i] == base.c[i]);
    // Longitude 90 on the equator: EVE's u is 0.5 - 30/360 at UT, and a quarter turn (30000 s) later another
    // 90 degrees on: the same cloud is then over longitude 0.
    const double east[3] = {0, 1, 0}, zero[3] = {1, 0, 0}, pole[3] = {0, 0, 1};
    double u = 0, v = 0;
    cloud_uv(m, east, &u, &v);
    CHECK(std::fabs(u - (.5 - 30.0 / 360)) < 1e-9 && std::fabs(v - .5) < 1e-9);
    cloud_uv(m, pole, &u, &v);
    CHECK(std::fabs(v) < 1e-9);  // the layer's north is the texture's first row
    double later[9];
    cloud_frame(base, r->ut, r->ut + 30000, later);
    double u2 = 0;
    cloud_uv(later, zero, &u2, &v);
    cloud_uv(m, east, &u, &v);
    CHECK(std::fabs(std::remainder(u2 - u, 1.0)) < 1e-9);
    // Malformed: no header, a bad line dropped, the rest kept; no layers without EVE.
    CHECK(!parse_cloud_report("") && !parse_cloud_report("v2 clouds 1") && !parse_cloud_report("v1 clouds nan"));
    const auto partial = parse_cloud_report("v1 clouds 5\nbad line\n" + text.str().substr(text.str().find('\n') + 1));
    CHECK(partial && partial->layers.size() == 2 && partial->ut == 5);
    CHECK(parse_cloud_report("v1 clouds 7") && parse_cloud_report("v1 clouds 7")->layers.empty());
}

TEST(cloud_poller_reads_the_layers_and_their_textures_keep_the_cover) {
    // KSPHMIBodies.Clouds every 10 s while MAP VIEW draws a body large; an older plugin means no clouds (retried every
    // 60 s); the layer's texture comes through the detail poller with its alpha (the cover), not as an ocean mask.
    std::ifstream fx(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_clouds_v1.txt");
    std::stringstream clouds;
    clouds << fx.rdbuf();
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_look_detail_v2.txt");
    std::string fixture_list, fixture_part;
    std::getline(in, fixture_list);
    std::getline(in, fixture_part);
    const auto part = parse_body_detail_part(fixture_part);
    CHECK(part.has_value());
    if (!part) return;
    const std::vector<uint8_t> png = part->bytes;
    const std::string hash = part->hash, layer = std::string("Kerbin") + CLOUD_LOOK + "Kerbin-base-layer";
    std::atomic<bool> old{true};
    std::atomic<int> cloud_calls{0};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (proc == "Clouds") {
            ++cloud_calls;
            if (old) return {"", false, "No such procedure KSPHMIBodies.Clouds"};
            return {pb::enc_string(clouds.str())};
        }
        if (proc == "Details") return {pb::enc_string("v2 Kerbin%23clouds%3AKerbin-base-layer=8x4:" + hash + ":" + std::to_string(png.size()))};
        if (proc == "DetailPart") {
            if (pb::dec_string(args.at(0)) != layer) return {pb::enc_string("")};
            return {pb::enc_string("v2 " + hash + " " + std::to_string(png.size()) + " 0 " + base64(png))};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    CloudPoller poller;
    CHECK(!poller.poll(c, 0, false) && cloud_calls == 0);  // MAP VIEW draws nothing large: no calls
    CHECK(!poller.poll(c, 1, true) && cloud_calls == 1);   // an older plugin: no clouds
    CHECK(!poller.poll(c, 30, true) && cloud_calls == 1);  // not asked again before 60 s
    old = false;
    const auto got = poller.poll(c, 62, true);
    CHECK(got && got->layers.size() == 2 && cloud_calls == 2);
    CHECK(poller.poll(c, 65, true) == got && cloud_calls == 2);  // every 10 s
    if (!png_supported()) return;
    const std::string dir = check::make_temp_dir("ksphmi-clouds");
    BodyDetailPoller details(dir);
    // Only the cloud layers of a body asked for itself are fetched.
    CHECK(!details.poll(c, 0, {layer}) && details.parts == 0);
    std::shared_ptr<const BodyDetails> held;
    for (int i = 0; i < 4 && !(held && held->count(layer)); ++i) held = details.poll(c, i + 1, {"Kerbin", layer});
    CHECK(held && held->count(layer));
    if (!held || !held->count(layer)) return;
    const BodyDetail& t = *held->at(layer);
    // The fixture's left half has alpha 255, the right half 0: kept as the texture's alpha, no gloss mask.
    CHECK(t.width == 8 && t.gloss.empty() && (t.argb[0] >> 24) == 255 && (t.argb[7] >> 24) == 0);
    // Halved (2 x 2 box) down to the Pi's width: alpha and colour averaged, no wrap between rows.
    const auto small = make_cloud_detail(png, hash, 4);
    CHECK(small && small->width == 4 && small->height == 2 && (small->argb[0] >> 24) == 255 && (small->argb[3] >> 24) == 0);
    if (small) CHECK(((small->argb[1] >> 16) & 255) == 75);  // red x * 30 over x = 2, 3
}

TEST(cloud_layers_turning_together_merge_into_one_tinted_texture) {
    // Kerbin's two EVE layers share one frame and rate: one shell, the upper layer over the lower, each tinted.
    CloudLayer low, high;
    low.tint[0] = low.tint[1] = low.tint[2] = 2, low.tint[3] = 1;
    high.tint[3] = .5;
    BodyDetail a, b;
    a.width = b.width = 2, a.height = b.height = 1, a.hash = "aaaaaaaa", b.hash = "bbbbbbbb";
    a.argb = {0xff404040u, 0x00000000u};  // grey cloud x2 = 128 grey, then clear
    b.argb = {0x00ffffffu, 0xffff0000u};  // clear, then red at half cover
    const auto m = merge_cloud_textures({&low, &high}, {&a, &b});
    CHECK(m && m->width == 2 && m->argb.size() == 2);
    if (!m) return;
    CHECK(m->argb[0] == 0xff808080u);
    CHECK((m->argb[1] >> 24) == 128 && ((m->argb[1] >> 16) & 255) == 255 && (m->argb[1] & 255) == 0);
    high.rate = 1e-3;  // turning differently: not one shell
    CHECK(!merge_cloud_textures({&low, &high}, {&a, &b}) && !same_cloud_frame(low, high));
}

TEST(body_relief_parses_heights_and_true_scale_normals) {
    // The shared fixture (plugin tests write it): 8 x 4 heights of "The Mun", a ramp from -1000 m by 113 m per cell.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_relief_v1.txt");
    std::string line;
    std::getline(in, line);
    const auto r = parse_body_relief(line, 200000);
    CHECK(r && r->name == "The Mun" && r->width == 8 && r->height == 4 && r->sig == "1a2b3c4d" && !r->ocean);
    if (!r) return;
    CHECK(r->heights[0] == -1000 && r->heights[31] == 31 * 113 - 1000 && r->highest == 31 * 113 - 1000);
    CHECK(!parse_body_relief("v1 pending", 200000) && !parse_body_relief("v1 none", 200000));
    CHECK(!parse_body_relief(line, 0));
    // Cell (x, y) is at latitude 90 - (y + .5) * 45, longitude -180 + (x + .5) * 45 (degrees).
    const double deg = 3.14159265358979 / 180;
    CHECK_NEAR(r->height_at(22.5 * deg, -112.5 * deg), 9 * 113 - 1000, 1e-6);  // cell (1, 1)
    // Heights grow eastwards and southwards: normals lean west (against +east) and north.
    float n[3];
    r->normal_at(22.5 * deg, -112.5 * deg, n);
    const double lon = -112.5 * deg, lat = 22.5 * deg;
    const double east = -std::sin(lon) * n[0] + std::cos(lon) * n[1];
    const double north = -std::sin(lat) * std::cos(lon) * n[0] - std::sin(lat) * std::sin(lon) * n[1] + std::cos(lat) * n[2];
    CHECK(east < 0 && north > 0 && std::fabs(n[0] * n[0] + n[1] * n[1] + n[2] * n[2] - 1) < 1e-5);
    // True scale: 113 m over 45 degrees of a 200 km moon is a slope of 0.0007, no exaggeration.
    CHECK(std::fabs(east) < .002);
}

TEST(map_view_turns_the_bodies_as_the_game_does) {
    // Live dumps 9.8 s apart (2026-12-04, Station Eta orbiting Minmus) with the game's own answers at those moments
    // (kRPC Flight(body frame) latitude / longitude: -7.975, 47.162 then -7.692, 47.636). The map frame's axes must
    // put the vessel where the game says, turn the body the way it turns, and the vessel's orbit must arrive there.
    auto load = [](const char* name) {
        std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + name, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return parse_map_report(text.str());
    };
    const auto r0 = load("map_view_minmus_t0_v1.txt"), r1 = load("map_view_minmus_t1_v1.txt");
    CHECK(r0 && r1);
    if (!r0 || !r1) return;
    const MapBody* m0 = r0->body("Minmus");
    const MapBody* m1 = r1->body("Minmus");
    const MapVessel* v0 = r0->active();
    CHECK(m0 && m1 && v0);
    if (!m0 || !m1 || !v0) return;
    auto latlon = [](const MapBody& b, const Vec3& a, const Vec3& e, const Vec3& pos) {
        const Vec3 d = pos * (1 / std::sqrt(dot(pos, pos)));
        return std::make_pair(std::asin(dot(d, b.north)) * 180 / PI, std::atan2(dot(d, e), dot(d, a)) * 180 / PI);
    };
    auto [lat0, lon0] = latlon(*m0, m0->lon0, m0->lon90, v0->pos);
    CHECK_NEAR(lat0, -7.975, .01);
    CHECK_NEAR(lon0, 47.162, .01);
    // Turned on by the HMI to the second dump's time: the same axes the game reported then.
    const double dt = r1->ut - r0->ut;
    Vec3 a, e;
    m0->axes(dt, &a, &e);
    CHECK(std::acos(std::clamp(dot(a, m1->lon0), -1.0, 1.0)) < 2e-5 && std::acos(std::clamp(dot(e, m1->lon90), -1.0, 1.0)) < 2e-5);
    // The vessel propagated on its orbit from the first dump, against the turned axes: the game's second answer.
    const Vec3 pos = r0->vessel_position(*v0, r1->ut) - r0->body_position("Minmus", r1->ut);
    auto [lat1, lon1] = latlon(*m0, a, e, pos);
    CHECK_NEAR(lat1, -7.692, .02);
    CHECK_NEAR(lon1, 47.636, .02);
}

TEST(body_relief_poller_waits_for_the_game_then_keeps_it_on_disk) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/body_relief_v1.txt");
    std::string fixture;
    std::getline(in, fixture);
    std::atomic<int> asks{0};
    std::atomic<bool> pending{true}, missing{false};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (missing) return {"", false, "No such procedure KSPHMIBodies.Relief"};
        if (proc != "Relief") return {"", false, "no such procedure " + proc};
        ++asks;
        const std::string name = pb::dec_string(args.at(0));
        if (name == "Jool") return {pb::enc_string("v1 none")};
        return {pb::enc_string(pending ? "v1 pending" : fixture)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    auto map = std::make_shared<MapReport>();
    for (const char* name : {"Mun", "Jool"}) {
        MapBody b;
        b.name = name, b.radius = 200000;
        map->bodies.push_back(b);
    }
    const std::string dir = check::make_temp_dir("ksphmi-relief");
    BodyReliefPoller poller(dir);
    CHECK(!poller.poll(c, 0, {"Mun"}, map) && asks == 1);       // sampling in the game
    CHECK(!poller.poll(c, 1, {"Mun"}, map) && asks == 1);       // asked again after 2 s, not every poll
    pending = false;
    auto got = poller.poll(c, 2.1, {"Mun"}, map);
    CHECK(got && got->count("Mun") && asks == 2 && got->at("Mun")->width == 8);
    CHECK(poller.poll(c, 3, {"Mun"}, map) == got && asks == 2);  // confirmed this session: no more calls
    CHECK(poller.poll(c, 4, {"Jool"}, map)->empty() && asks == 3);  // a gas giant: none, the Mun's dropped
    CHECK(poller.poll(c, 9, {"Jool"}, map)->empty() && asks == 3);
    missing = true;  // an older plugin, a restart: the disk's relief at once
    BodyReliefPoller restarted(dir);
    auto again = restarted.poll(c, 0, {"Mun"}, map);
    CHECK(again && again->count("Mun") && restarted.disk_reads == 1);
    CHECK(restarted.poll(c, 1, {"Mun"}, map) == again);  // the RpcError keeps it
}

TEST(fleet_poller_lists_the_fleet_and_the_planets) {
    // Kerbol (1) > Kerbin (2) > Mun (3); vessels 10 (relay at Kerbin), 11 (sub-orbital at the Mun), 12 (gone).
    auto list = [](std::initializer_list<uint64_t> ids) {
        std::string out;
        for (uint64_t id : ids) {
            const std::string item = pb::enc_object(id);
            out += '\x0a' + pb::varint(item.size()) + item;
        }
        return out;
    };
    std::atomic<bool> sandbox{false};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        const uint64_t id = args.empty() ? 0 : pb::dec_object(args[0]);
        if (proc == "get_UT") return {pb::enc_double(1000)};
        if (proc == "get_Funds") return sandbox ? FakeResult{"", false, "career only"} : FakeResult{pb::enc_double(5000)};
        if (proc == "get_Science") return sandbox ? FakeResult{"", false, "career only"} : FakeResult{pb::enc_float(12)};
        if (proc == "get_Reputation") return {"", false, "career only"};
        if (proc == "get_ContractManager") return {"", true};
        if (proc == "get_Vessels") return {list({10, 11, 12})};
        if (proc == "Vessel_get_Name") {
            if (id == 12) return {"", false, "vessel no longer exists"};
            return {pb::enc_string(id == 10 ? "Relay" : "Lander")};
        }
        if (proc == "Vessel_get_Type") return {pb::enc_sint32(id == 10 ? 5 : 2)};  // relay, lander
        if (proc == "Vessel_get_Situation") return {pb::enc_sint32(id == 10 ? 1 : 2)};  // orbiting, sub_orbital
        if (proc == "Vessel_get_CrewCount") return {pb::enc_sint32(id == 10 ? 0 : 2)};
        if (proc == "Vessel_get_Orbit") return {pb::enc_object(100 + id)};
        if (proc == "Orbit_get_Body") return {pb::enc_object(id == 110 ? 2 : id == 111 ? 3 : id == 203 ? 2 : 1)};
        if (proc == "Orbit_get_ApoapsisAltitude") return {pb::enc_double(id == 110 ? 3e6 : 20000)};
        if (proc == "Orbit_get_PeriapsisAltitude") return {pb::enc_double(id == 110 ? 2.9e6 : -5000)};
        if (proc == "CelestialBody_get_Name") return {pb::enc_string(id == 1 ? "Sun" : id == 2 ? "Kerbin" : "Mun")};
        if (proc == "CelestialBody_get_HasAtmosphere") return {pb::enc_bool(id == 2)};
        if (proc == "CelestialBody_get_AtmosphereDepth") return {pb::enc_double(70000)};
        if (proc == "CelestialBody_get_Orbit") return id == 1 ? FakeResult{"", true} : FakeResult{pb::enc_object(200 + id)};
        if (proc == "CelestialBody_get_NonRotatingReferenceFrame") return {pb::enc_object(900)};
        if (proc == "CelestialBody_get_Satellites") return {id == 1 ? list({2}) : id == 2 ? list({3}) : list({})};
        if (proc == "CelestialBody_Position") return {pb::enc_tuple({0, 0, 1.36e10})};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    FleetPoller poller(5.0);
    auto f = poller.poll(c, 0);
    CHECK(f && f->vessels.size() == 2);  // the vanished vessel is skipped, not the whole fleet
    CHECK(f && f->funds && *f->funds == 5000 && f->science && !f->reputation && !f->contracts);
    if (f && f->vessels.size() == 2) {
        CHECK_EQ(f->vessels[0].type, "relay");
        CHECK_EQ(f->vessels[0].body, "Kerbin");
        CHECK(!f->vessels[0].decaying());
        CHECK_EQ(f->vessels[1].body, "Mun");
        CHECK(f->vessels[1].crew == 2 && f->vessels[1].decaying());  // Pe under the surface
        CHECK_EQ(f->planet_of("Mun"), "Kerbin");
        CHECK_EQ(f->planet_of("Kerbol"), "");
        CHECK(f->bodies.size() == 2 && f->bodies[0].name == "Kerbin" && f->bodies[1].parent == "Kerbin");
        CHECK(std::fabs(f->bodies[0].distance - 1.36e10) < 1 && std::fabs(f->bodies[0].angle - PI / 2) < 1e-9);
        const std::vector<FleetRow> rows = fleet_rows(*f);
        CHECK(rows.size() == 6 && rows[0].text == "COMING DOWN" && rows[1].text == "Lander" && rows[2].text == "KERBIN" &&
              rows[4].text == "MUN");
    }
    CHECK(poller.poll(c, 2) == f);  // within the period: the same fleet, no calls
    sandbox = true;
    auto g = poller.poll(c, 5.1);
    CHECK(g && g != f && !g->funds && !g->science && g->vessels.size() == 2);
    CHECK_EQ(poller.reads, 2);
}

TEST(demo_tracking_station_and_fleet_rows) {
    const Snapshot s = demo_tracking(0);
    CHECK(tracking_shown(s));
    const std::vector<FleetRow> rows = fleet_rows(*s.fleet);
    CHECK(!rows.empty() && rows[0].text == "COMING DOWN" && rows[1].vessel && rows[1].vessel->type == "debris");
    // Kerbin's group: crewed first, debris last.
    size_t kerbin = 0;
    while (kerbin < rows.size() && rows[kerbin].text != "KERBIN") ++kerbin;
    CHECK(kerbin + 1 < rows.size() && rows[kerbin + 1].vessel->crew > 0);
    CHECK(rows[kerbin].count == 7 && rows[kerbin + 7].vessel->type == "debris");
    CHECK_EQ(program_value(2087800.79), "2,087,801");
    CHECK_EQ(program_value(-1234), "-1,234");
    CHECK_EQ(program_value(12), "12");
    Snapshot flight = s;
    flight.scene = "space_center";
    CHECK(!tracking_shown(flight));
}

TEST(ship_report_poller_fetches_on_revision_change_and_survives_errors) {
    std::atomic<uint32_t> revision{5};
    std::atomic<int> mode{0};  // 0 serve, 1 no service, 2 malformed text, 3 empty text, 4 dv=pending, 5 other ship pending
    std::atomic<int> reports{0};
    const std::string good = golden_ship_report();
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (mode == 1) return {"", false, "No such service KSPHMI"};
        if (proc == "Revision") return {pb::enc_uint32(revision)};
        if (proc == "ShipReport") {
            ++reports;
            if (mode == 2) return {pb::enc_string("v=1 rev=1\nst=broken\n")};
            if (mode == 3) return {pb::enc_string("")};
            if (mode == 4 || mode == 5) {  // KSP recomputing delta-v after an edit: no st= lines
                std::string head = good.substr(0, good.find("\nst="));
                if (mode == 5) head.replace(head.find("Kerbal%20X"), 10, "Other");
                return {pb::enc_string(head + " dv=pending\n")};
            }
            return {pb::enc_string(good)};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    ShipReportPoller poller(1.0);
    auto r = poller.poll(c, 0);
    CHECK(r && r->name == "Kerbal X" && r->stages.size() == 3);
    CHECK(poller.poll(c, .5) == r);  // same revision: no new ShipReport call, same object
    CHECK_EQ(reports.load(), 1);
    revision = 6;
    auto r2 = poller.poll(c, 1);
    CHECK(r2 && r2 != r);
    CHECK_EQ(reports.load(), 2);
    // the DLL or kRPC is missing: no report (static cards), the session goes on, retried after the back-off
    mode = 1;
    revision = 7;
    CHECK(!poller.poll(c, 2));
    CHECK(poller.problem().find("No such service") != std::string::npos);
    mode = 0;
    CHECK(!poller.poll(c, 2.5));  // still backing off
    auto r3 = poller.poll(c, 3.1);
    CHECK(r3 && poller.problem().empty());
    // a malformed report is dropped and not fetched again for the same revision
    mode = 2;
    revision = 8;
    int before = reports;
    CHECK(!poller.poll(c, 4));
    CHECK(!poller.poll(c, 4.5));
    CHECK_EQ(reports.load(), before + 1);
    CHECK(poller.problem().find("revision 8 rejected") != std::string::npos);
    // an editor without a ship yet answers ""
    mode = 3;
    revision = 9;
    CHECK(!poller.poll(c, 5));
    CHECK_EQ(poller.problem(), "no ship reported yet");
    mode = 0;
    revision = 10;
    CHECK(poller.poll(c, 5.5) != nullptr);
    // dv=pending for the same ship keeps the previous stages (the VAB list blanked at every edit); another ship
    // or a fresh poller shows it pending
    mode = 4;
    revision = 11;
    auto kept = poller.poll(c, 6);
    CHECK(kept && !kept->delta_v_pending && kept->stages.size() == 3);
    mode = 5;
    revision = 12;
    auto other = poller.poll(c, 6.5);
    CHECK(other && other->delta_v_pending && other->stages.empty());
    mode = 0;
    poller.reset();
    CHECK(poller.problem().empty());
}

TEST(editor_report_contract_and_page_models) {
    std::ifstream file(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/editor_report_v1.txt");
    std::stringstream text;
    text << file.rdbuf();
    auto report = parse_ship_report(text.str());
    CHECK(report.has_value());
    CHECK(report->has_editor);
    CHECK_EQ(report->editor_mode, "actions");
    CHECK_EQ(report->selected_group, "custom1");
    CHECK_EQ(report->actions.size(), size_t(1));
    CHECK_EQ(report->manifest.size(), size_t(3));
    CHECK_EQ(report->manifest[0].name, "Valentina Kerman");
    CHECK(report->manifest[1].name.empty());
    CHECK_EQ(report->inventories.size(), size_t(1));
    CHECK_EQ(report->cargo.size(), size_t(2));
    CHECK_EQ(report->stages[0].items[0].count, 3);
    CHECK(stage_detail_lines(report->stages[0])[0].find("Engine x3") != std::string::npos);
    auto actions = editor_page(*report);
    CHECK_EQ(actions.left.size(), size_t(17));
    CHECK_EQ(actions.right.back().detail, "Toggle antenna");
    report->selected_group = "sas";
    actions = editor_page(*report);
    CHECK_EQ(actions.right[1].detail, "Toggle stability assist");
    // S-030: CREW and CARGO are one page in either KSP screen.
    report->editor_mode = "crew";
    auto crew = editor_page(*report);
    CHECK_EQ(crew.title, "CREW & CARGO");
    CHECK_EQ(crew.metrics[0].second, "1");   // assigned
    CHECK_EQ(crew.metrics[1].second, "2");   // free seats
    CHECK_EQ(crew.metrics[2].second, "3");   // items
    CHECK_EQ(crew.metrics[3].second, "22.0");  // cargo kg
    CHECK_EQ(crew.left.size(), size_t(3 + 3));  // three seats, then the complement
    report->editor_mode = "cargo";
    auto cargo = editor_page(*report);
    CHECK_EQ(cargo.metrics.size(), crew.metrics.size());
    CHECK_EQ(cargo.right.size(), crew.right.size());
    auto inventory_detail = [&](const char* text) {
        for (const auto& row : editor_page(*report).right)
            if (row.detail.find(text) != std::string::npos) return true;
        return false;
    };
    report->inventories[0].volume_capacity = -1;
    CHECK(inventory_detail("NO LIMIT"));
    report->inventories[0].volume_capacity.reset();
    CHECK(inventory_detail("UNKNOWN"));
    CHECK(parse_ship_report(golden_ship_report())->editor_mode == "construction");
    CHECK(rejects(golden_ship_report() + "editor=invalid,\n", "bad editor"));
    CHECK(rejects(golden_ship_report() + "seat=1,Pod,0,A,Pilot,NaN\n", "bad seat"));
    CHECK(rejects(golden_ship_report() + "inv=1,Pod,3,inf,1,2,3\n", "bad inv"));
    CHECK(rejects(golden_ship_report() + "sp=999,engines,Engine,1\n", "without a stage"));
    CHECK(rejects(golden_ship_report() + "cargo=missing,0,Kit,1,1,1\n", "without an inventory"));
}

TEST(editor_pagination_visits_every_row_without_unbounded_casts) {
    CHECK_EQ(page_slice(0, 0, 0).pages, size_t(1));
    CHECK_EQ(page_slice(21, 10, 0).end, size_t(10));
    CHECK_EQ(page_slice(21, 10, 8).begin, size_t(10));
    CHECK_EQ(page_slice(21, 10, 16).end, size_t(21));
    CHECK_EQ(page_slice(21, 10, 24).begin, size_t(0));
    CHECK_EQ(page_slice(21, 10, std::numeric_limits<double>::infinity()).page, size_t(0));
    CHECK(page_slice(21, 10, 1e300).page < 3);
}


// ------------------------------------------------------------------------------------------- cockpit panel
TEST(ctrl_plus_and_minus_step_the_flight_scene_without_moving_the_throttle) {
    Keyboard kb{true};  // the HMI shortcuts on ([input] hmi_shortcuts = true)
    KeyEvent ctrl{Key::LeftCtrl}, plus{Key::Plus, -1, true}, minus{Key::Minus, -1, true};
    kb.down(ctrl, 0);
    KeyResult r = kb.down(plus, 0.05);
    CHECK_EQ(r.flight_scene, 1);
    CHECK(r.commands.empty());
    kb.up(plus, 0.1);
    CHECK_EQ(kb.down(minus, 0.2).flight_scene, -1);
    CHECK_EQ(kb.held(5).throttle, 0);  // a chord: this Ctrl press never ramps the throttle down
    kb.up(ctrl, 5);
    CHECK_EQ(kb.down(KeyEvent{Key::Plus}, 6).flight_scene, 0);  // "+" alone is not a KSP flight key
    CHECK(step_scene(FlightScene::Instruments, 1) == FlightScene::Cameras);  // user order, 2026-12-04
    CHECK(step_scene(FlightScene::Cameras, 1) == FlightScene::Cockpit);
    CHECK(step_scene(FlightScene::Cockpit, -1) == FlightScene::Cameras);
    CHECK(parse_flight_scene("cameras") == FlightScene::Cameras);
    CHECK_EQ(std::string(flight_scene_name(FlightScene::Cameras)), "cameras");
    CHECK(step_scene(FlightScene::Cockpit, 1) == FlightScene::MechJeb);
    CHECK(step_scene(FlightScene::MechJeb, 1) == FlightScene::Orbit);
    CHECK(step_scene(FlightScene::Orbit, 1) == FlightScene::Docking);  // DOCKING between ORBIT and VESSEL
    CHECK(step_scene(FlightScene::Docking, 1) == FlightScene::Vessel);
    CHECK(step_scene(FlightScene::Vessel, -1) == FlightScene::Docking);
    CHECK(parse_flight_scene("docking") == FlightScene::Docking);
    CHECK_EQ(std::string(flight_scene_name(FlightScene::Docking)), "docking");
    CHECK(step_scene(FlightScene::Vessel, 1) == FlightScene::Contracts);
    CHECK(step_scene(FlightScene::Instruments, -5) == FlightScene::Vessel);  // numpad / five times from instruments
    CHECK(parse_flight_scene("vessel") == FlightScene::Vessel);
    CHECK(step_scene(FlightScene::Contracts, 1) == FlightScene::Map);
    // S-031: GLANCE is the last scene, so "/" once from INSTRUMENTS wraps to it, then SCANSAT (after MAP VIEW,
    // user 2026-12-12) and MAP VIEW.
    CHECK(step_scene(FlightScene::Map, 1) == FlightScene::Scansat);
    CHECK(step_scene(FlightScene::Scansat, 1) == FlightScene::Glance);
    CHECK(step_scene(FlightScene::Glance, 1) == FlightScene::Instruments);
    CHECK(step_scene(FlightScene::Instruments, -1) == FlightScene::Glance);  // numpad / once from instruments
    CHECK(step_scene(FlightScene::Instruments, -2) == FlightScene::Scansat);
    CHECK(step_scene(FlightScene::Instruments, -3) == FlightScene::Map);
    CHECK(step_scene(FlightScene::Instruments, -4) == FlightScene::Contracts);
    CHECK(parse_flight_scene("scansat") == FlightScene::Scansat);
    CHECK_EQ(std::string(flight_scene_name(FlightScene::Scansat)), "scansat");
    CHECK_EQ(std::string(ctl_legend(Ctl::TabScansat)), "SCANSAT");
    CHECK_EQ(std::string(flight_scene_name(FlightScene::Glance)), "glance");
    CHECK(parse_flight_scene("contracts") == FlightScene::Contracts);
    CHECK_EQ(std::string(flight_scene_name(FlightScene::Contracts)), "contracts");
    CHECK(parse_flight_scene("mechjeb") == FlightScene::MechJeb);
    CHECK_EQ(std::string(flight_scene_name(FlightScene::MechJeb)), "mechjeb");
    CHECK(parse_flight_scene("cockpit") == FlightScene::Cockpit);
    CHECK(parse_flight_scene("panel") == FlightScene::Cockpit);
    CHECK(parse_flight_scene("instruments") == FlightScene::Instruments);
    CHECK(parse_flight_scene("map") == FlightScene::Map);
    CHECK_EQ(std::string(flight_scene_name(FlightScene::Map)), "map");
    CHECK(!parse_flight_scene("atlas"));
}

TEST(numpad_scene_remote_steps_by_the_change_in_ksps_count) {
    SceneRemote r;
    CHECK_EQ(r.step(7, 0), 0);  // the first sample is a baseline: earlier presses are not replayed
    CHECK_EQ(r.step(7, .1), 0);
    CHECK_EQ(r.step(8, .2), 1);   // numpad *
    CHECK_EQ(r.step(6, .3), -2);  // numpad / twice between samples
    CHECK_EQ(r.step(std::nullopt, .4), 0);  // a sample without the count (2026-12-02: presses were lost here)
    CHECK_EQ(r.step(std::nullopt, .5), 0);
    CHECK_EQ(r.step(8, .6), 2);             // ... the presses made meanwhile still count
    CHECK_EQ(r.step(std::nullopt, 1), 0);   // reconnecting, older plugin: gone for longer than `forget`
    CHECK_EQ(r.step(12, 20), 0);            // a new baseline
    CHECK_EQ(r.step(13, 20.1), 1);
    // The RemoteKeys text (KSPSerialIO.Hmi 0.19.8.3).
    const auto k = parse_remote_keys("v1 steps=-3 side=2 system=0 vessel=11 later=5");
    CHECK(k && k->steps == -3 && k->side == 2 && k->system == 0 && k->vessel == 11);
    CHECK(!parse_remote_keys("v2 steps=1"));
    CHECK(!parse_remote_keys("v1 side=1"));  // no steps
    CHECK(!parse_remote_keys("v1 steps=x"));
    const auto old = parse_remote_keys("v1 steps=4");
    CHECK(old && old->steps == 4 && !old->side);
    CHECK(!old->skin && !old->skins);
    const auto skin = parse_remote_keys("v1 steps=0 side=0 system=0 vessel=0 skin=4 skins=7");  // 0.19.9.0: numpad 1-5
    CHECK(skin && skin->skin == 4 && skin->skins == 7);
}

namespace {
Snapshot panel_snapshot(bool sas = false) {
    Snapshot s;
    s.state = State::Flight;
    Navigation n;
    n.sas = sas;
    s.nav = n;
    Systems sys;
    sys.current_stage = 3;
    s.systems = sys;
    Cockpit k;
    k.at(CockpitSwitch::SolarPanels) = SwitchState{false, true};
    k.groups[0] = false;
    k.chutes = 2, k.chute_states = 1u << CHUTE_STOWED;
    s.cockpit = k;
    return s;
}
}  // namespace

TEST(cockpit_clicks_send_the_same_commands_as_the_keys) {
    CockpitInput in;
    const Snapshot s = panel_snapshot();
    auto only = [&](Ctl c, Command expected) {
        CockpitPress p = in.press(c, s, 0);
        return p.commands.size() == 1 && p.commands[0] == expected;
    };
    CHECK(only(Ctl::Sas, {Command::ToggleSas, 0, 1}));  // the lamp shows off: set on in one call
    CHECK(only(Ctl::Rcs, {Command::ToggleRcs, 0, 1}));
    CHECK(only(Ctl::Gear, {Command::ToggleGear}));  // state unknown: read, then flip
    CHECK(only(Ctl::Lights, {Command::ToggleLights}));
    CHECK(only(Ctl::Wheels, {Command::ToggleControl, 0}));
    CHECK(only(Ctl::Solar, {Command::ToggleControl, 1, 1}));
    CHECK(only(Ctl::Intakes, {Command::ToggleControl, 5}));
    CHECK(only(Ctl::Mode1, {Command::SasMode, 2}));  // PRO = kRPC Prograde, as Alt+2
    CHECK(only(Ctl::Mode9, {Command::SasMode, 1}));  // NODE = kRPC Maneuver, as Alt+0
    CHECK(only(Ctl::RefSurface, {Command::SpeedMode, 1}));
    CHECK(only(Ctl::Group1, {Command::ActionGroup, 1, 1}));
    CHECK(only(Ctl::Group10, {Command::ActionGroup, 0}));  // kRPC group 0 = custom group 10, as key 0
    CHECK(only(Ctl::Deploy, {Command::DeployChutes}));
    CHECK(only(Ctl::ThrottleFull, {Command::ThrottleFull}));
    CHECK(only(Ctl::WarpUp, {Command::WarpUp}));
    CHECK(only(Ctl::Map, {Command::ToggleMap}));
    CHECK(only(Ctl::Quicksave, {Command::Quicksave}));
    CHECK(in.press(Ctl::TabInstruments, s, 0).scene == FlightScene::Instruments);
    CHECK(in.press(Ctl::TabCockpit, s, 0).commands.empty());
    CHECK_EQ(std::string(ctl_key(Ctl::Mode1)), "Alt+2");
    CHECK_EQ(std::string(ctl_key(Ctl::Group10)), "0");
    // Held like the B key: brakes on while the button is down, off on release or when everything is reset
    CHECK(only(Ctl::Brakes, {Command::SetBrakes, 1}));
    auto up = in.release(1);
    CHECK(up.size() == 1 && up[0] == (Command{Command::SetBrakes, 0}));
    CHECK(in.release(1).empty());
    in.press(Ctl::Brakes, s, 2);
    auto reset = in.reset();
    CHECK(reset.size() == 1 && reset[0] == (Command{Command::SetBrakes, 0}));
}

TEST(cockpit_stage_needs_arm_and_guards_need_two_clicks) {
    CockpitInput in;
    const Snapshot s = panel_snapshot();
    // STAGE without ARM does nothing and flashes the ARM lamp
    CHECK(in.press(Ctl::Stage, s, 0).commands.empty());
    CHECK(in.feedback(Ctl::Arm, 0.1) == CockpitInput::Feedback::Rejected);
    in.press(Ctl::Arm, s, 1);
    CHECK(in.armed(2) && in.busy(2));
    CHECK(std::fabs(in.armed_left(2) - (CockpitInput::ARM_WINDOW - 1)) < 1e-9);
    auto staged = in.press(Ctl::Stage, s, 2).commands;
    CHECK(staged.size() == 1 && staged[0] == Command{Command::Stage});
    CHECK(!in.armed(2));  // one stage per arming
    CHECK(in.press(Ctl::Stage, s, 3).commands.empty());
    in.press(Ctl::Arm, s, 10);
    in.update(s, 10 + CockpitInput::ARM_WINDOW + .1);
    CHECK(in.press(Ctl::Stage, s, 10 + CockpitInput::ARM_WINDOW + .1).commands.empty());  // the window closed
    in.press(Ctl::Arm, s, 20), in.press(Ctl::Arm, s, 21);  // a second ARM click disarms
    CHECK(!in.armed(21));
    // ABORT, CUT and QUICK LOAD: the first click lifts the guard, the second one acts
    for (auto [ctl, cmd] : {std::pair<Ctl, Command::Kind>{Ctl::Abort, Command::Abort}, {Ctl::Cut, Command::CutChutes},
                            {Ctl::Quickload, Command::Quickload}}) {
        CHECK(in.press(ctl, s, 30).commands.empty());
        // an accidental double tap (50 ms, or both taps in one frame) only opens the guard; the time is not extended
        CHECK(in.press(ctl, s, 30).commands.empty() && in.press(ctl, s, 30.05).commands.empty());
        CHECK(in.press(ctl, s, 30 + CockpitInput::GUARD_SETTLE - .01).commands.empty());
        CHECK(in.cover_open(ctl, 30.5));
        auto act = in.press(ctl, s, 31).commands;
        CHECK(act.size() == 1 && act[0].kind == cmd);
        CHECK(!in.cover_open(ctl, 31));
        in.press(ctl, s, 35);
        CHECK(in.press(ctl, s, 35 + CockpitInput::GUARD_SETTLE + .01).commands.size() == 1);
        in.press(ctl, s, 40);
        in.update(s, 40 + CockpitInput::COVER_WINDOW + .1);
        CHECK(!in.cover_open(ctl, 40 + CockpitInput::COVER_WINDOW + .1));
        CHECK(in.press(ctl, s, 46).commands.empty());  // closed again: the next click only lifts it
        in.reset();
    }
}

TEST(cockpit_lamps_follow_the_game_never_the_click) {
    CockpitInput in;
    Snapshot off = panel_snapshot(false), on = panel_snapshot(true);
    in.press(Ctl::Sas, off, 0);
    CHECK(in.feedback(Ctl::Sas, 0.1) == CockpitInput::Feedback::Sent);
    in.update(off, 0.5);
    CHECK(in.feedback(Ctl::Sas, 0.5) == CockpitInput::Feedback::Sent);  // not yet confirmed
    in.update(on, 0.7);
    CHECK(in.feedback(Ctl::Sas, 0.7) == CockpitInput::Feedback::None);  // the game reports it: confirmed
    // No change within the timeout: rejected for a moment (e.g. KSP refused the SAS mode)
    in.press(Ctl::Mode7, on, 10);  // TGT without a target
    in.update(on, 10 + CockpitInput::CONFIRM_TIMEOUT + .1);
    CHECK(in.feedback(Ctl::Mode7, 10 + CockpitInput::CONFIRM_TIMEOUT + .2) == CockpitInput::Feedback::Rejected);
    in.update(on, 20);
    CHECK(in.feedback(Ctl::Mode7, 20) == CockpitInput::Feedback::None);
    CHECK(!in.busy(20));
    // A switch the game does not report (no cockpit data) only flashes "sent"
    Snapshot bare = off;
    bare.cockpit.reset();
    in.press(Ctl::Solar, bare, 30);
    CHECK(in.feedback(Ctl::Solar, 30.1) == CockpitInput::Feedback::Sent);
    in.update(bare, 30 + CockpitInput::SENT_FLASH + .1);
    CHECK(in.feedback(Ctl::Solar, 30 + CockpitInput::SENT_FLASH + .1) == CockpitInput::Feedback::None);
    // Staging is confirmed by the stage number changing
    Snapshot after = on;
    after.systems->current_stage = 2;
    in.press(Ctl::Arm, on, 40);
    in.press(Ctl::Stage, on, 40.5);
    in.update(after, 41);
    CHECK(in.feedback(Ctl::Stage, 41) == CockpitInput::Feedback::None);
    // SAS modes unavailable without their reference
    CHECK(sas_mode_unavailable(7, on) && sas_mode_unavailable(9, on) && !sas_mode_unavailable(1, on));
}

TEST(cockpit_commands_reach_krpc) {
    std::mutex m;
    std::map<std::string, std::string> last_args;
    std::vector<std::string> cut;
    bool solar = false;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        std::lock_guard<std::mutex> lock(m);
        std::string rest;
        for (size_t i = 1; i < args.size(); ++i) rest += args[i];
        last_args[proc] = rest;
        auto list = [](std::initializer_list<uint64_t> ids) {
            pb::Writer w;
            for (uint64_t id : ids) w.field_bytes(1, pb::enc_object(id));
            return w.out;
        };
        if (proc == "Vessel_get_Control") return {pb::enc_object(42)};
        if (proc == "Vessel_get_Parts") return {pb::enc_object(43)};
        if (proc == "Parts_get_Parachutes") return {list({51, 52, 53})};
        if (proc == "Parachute_get_State") {  // 51 stowed, 52 deployed, 53 semi-deployed
            const uint64_t id = pb::dec_object(args.at(0));
            return {pb::enc_sint32(id == 51 ? CHUTE_STOWED : id == 52 ? CHUTE_DEPLOYED : CHUTE_SEMI_DEPLOYED)};
        }
        if (proc == "Parachute_Cut") return cut.push_back(std::to_string(pb::dec_object(args.at(0)))), FakeResult{""};
        if (proc == "Control_get_SolarPanels") return {pb::enc_bool(solar)};
        if (proc == "Control_set_SolarPanels") return solar = pb::dec_bool(args.at(1)), FakeResult{""};
        if (proc == "Control_set_SpeedMode" || proc == "Control_set_Parachutes" || proc == "Control_SetActionGroup") return {""};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    CHECK_EQ(send_command(c, {Command::ToggleControl, 1}, 7, "flight"), "SolarPanels on");
    CHECK(solar);
    CHECK_EQ(send_command(c, {Command::SpeedMode, 1}, 7, "flight"), "speed mode surface");
    {
        std::lock_guard<std::mutex> lock(m);
        CHECK_EQ(last_args["Control_set_SpeedMode"], pb::enc_sint32(1));
    }
    CHECK_EQ(send_command(c, {Command::DeployChutes}, 7, "flight"), "deploy parachutes");
    {
        std::lock_guard<std::mutex> lock(m);
        CHECK_EQ(last_args["Control_set_Parachutes"], pb::enc_bool(true));
    }
    CHECK_EQ(send_command(c, {Command::CutChutes}, 7, "flight"), "2 parachutes cut");  // only the open ones
    {
        std::lock_guard<std::mutex> lock(m);
        CHECK_EQ(cut.size(), size_t(2));
        last_args.clear();
    }
    // A click that knows the state: one write with the cached Control object, no lookup and no read
    CHECK_EQ(send_command(c, {Command::ToggleControl, 1, 0}, 7, "flight", 42), "SolarPanels off");
    CHECK(!solar);
    CHECK_EQ(send_command(c, {Command::ActionGroup, 0, 1}, 7, "flight", 42), "action group 10 on");
    std::lock_guard<std::mutex> lock(m);
    CHECK(!last_args.count("Vessel_get_Control") && !last_args.count("Control_get_SolarPanels"));
    CHECK_EQ(last_args["Control_SetActionGroup"], pb::enc_uint32(0) + pb::enc_bool(true));
}

TEST(krpc_client_serializes_calls_from_two_threads) {
    // The telemetry thread and the in-flight command thread share one connection: replies never cross.
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (proc == "Echo") return {args.at(0)};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    std::atomic<int> wrong{0};
    auto run = [&](int base) {
        for (int i = 0; i < 200; ++i) {
            const std::string v = pb::enc_sint32(base + i);
            if (c.invoke(krpc::Call{"SpaceCenter", "Echo", {v}}).data != v) ++wrong;
        }
    };
    std::thread a(run, 0), b(run, 100000);
    a.join(), b.join();
    CHECK_EQ(wrong.load(), 0);
}


// ================================================================================================ MechJeb scene
namespace {
std::string mechjeb_fixture() {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/mechjeb_report_v1.txt", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
Snapshot mechjeb_snapshot(const std::string& text) {
    Snapshot s;
    s.state = State::Flight;
    auto r = parse_mechjeb_report(text);
    if (r) s.mechjeb = std::make_shared<const MechJebReport>(std::move(*r));
    return s;
}
std::string replace_line(std::string text, const std::string& key, const std::string& value) {
    const size_t at = text.find("\n" + key + "=");
    const size_t end = text.find('\n', at + 1);
    return text.replace(at + 1, end - at - 1, key + "=" + value);
}
}  // namespace

TEST(mechjeb_report_v1_parses_the_shared_fixture) {
    std::string error;
    const std::string text = mechjeb_fixture();
    CHECK(!text.empty());
    auto r = parse_mechjeb_report(text, &error);
    CHECK(r.has_value());
    if (!r) return;
    CHECK(r->ok());
    CHECK_EQ(r->rev, 42u);
    CHECK_EQ(r->version, "2.15.3.0");
    CHECK_EQ(*r->text("ascent.status"), "Awaiting liftoff");  // percent-decoded
    CHECK_EQ(*r->number("ascent.altitude"), 80000.0);
    CHECK_EQ(*r->number("thrust.min_throttle"), 0.05);
    CHECK(*r->flag("ascent.force_roll"));
    CHECK(!*r->flag("ascent.limit_qa"));
    CHECK(!r->number("ascent.no_such_key"));  // missing = unknown, never zero
    CHECK(!r->flag("ascent.altitude"));       // 80000 is not a flag
    // every key the page shows is in the fixture
    for (const MjField& f : mj_fields()) CHECK(r->has(f.key));
    // CRLF, unknown keys and an empty line are fine; the demo source serves the same values
    std::string crlf;
    for (char c : text) crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
    auto r2 = parse_mechjeb_report(crlf + "\nlanding.future_key=1\n");
    CHECK(r2 && r2->values.size() == r->values.size() + 1 && *r2->number("ascent.altitude") == 80000.0);
    CHECK_EQ(std::string(demo_mechjeb_text()), text);
    CHECK(demo_mechjeb_report() && demo_mechjeb_report()->values == r->values);
}

TEST(mechjeb_report_states_and_rejections) {
    auto missing = parse_mechjeb_report("v=1 rev=3 mj=missing\n");
    CHECK(missing && missing->status == MechJebReport::Status::Missing && missing->values.empty());
    auto nocore = parse_mechjeb_report("v=1 rev=4 mj=nocore version=2.15.3.0\n");
    CHECK(nocore && nocore->status == MechJebReport::Status::NoCore && nocore->version == "2.15.3.0");
    auto err = parse_mechjeb_report("v=1 rev=5 mj=error:core%20not%20ready\n");
    CHECK(err && err->status == MechJebReport::Status::Error && err->error == "core not ready");
    std::string why;
    CHECK(!parse_mechjeb_report("", &why) && !why.empty());
    CHECK(!parse_mechjeb_report("v=2 rev=1 mj=ok\n", &why) && why.find("version") != std::string::npos);
    CHECK(!parse_mechjeb_report("v=1 mj=ok\n", &why));
    CHECK(!parse_mechjeb_report("v=1 rev=1\n", &why));
    CHECK(!parse_mechjeb_report("v=1 rev=1 mj=sleepy\n", &why));
    CHECK(!parse_mechjeb_report("v=1 rev=1 mj=ok\nnot a pair\n", &why));
    auto nan = parse_mechjeb_report("v=1 rev=1 mj=ok\nascent.altitude=nan\n");
    CHECK(nan && !nan->number("ascent.altitude"));
    bool ok = true;
    CHECK_EQ(percent_decode("a%2", &ok), "a%2");
    CHECK(!ok);
    CHECK_EQ(percent_decode("T%2D10%25", &ok), "T-10%");
    CHECK(ok);
}

TEST(mechjeb_fields_format_step_and_validate) {
    const MjField& alt = *mj_field("ascent.altitude");
    CHECK_EQ(mj_format(alt, 80000), "80.0");
    CHECK_EQ(mj_wire(*mj_si(alt, 85.5)), "85500");
    CHECK(std::fabs(mj_step(alt, 80000, 1, false) - 81000) < 1e-6);
    CHECK(std::fabs(mj_step(alt, 80000, -1, true) - 70000) < 1e-6);  // right click: ten steps
    CHECK(std::fabs(mj_step(alt, 500, -1, true)) < 1e-9);            // clamped to the range
    const MjField& shape = *mj_field("ascent.classic.turn_shape_exponent");
    CHECK_EQ(mj_format(shape, 0.4), "40");
    CHECK_EQ(mj_wire(mj_step(shape, 0.4, 1, false)), "0.45");
    CHECK(!mj_si(shape, 101));
    const MjField& stage = *mj_field("ascent.last_stage");
    CHECK(!mj_si(stage, 1.5));  // whole numbers only
    CHECK(mj_si(stage, 3) && *mj_si(stage, 3) == 3);
    CHECK_EQ(mj_format(*mj_field("ascent.inclination"), -0.01), "0.0");  // never "-0.0"
    CHECK_EQ(mj_pattern(alt), "88888.8");
    CHECK_EQ(mj_pattern(*mj_field("ascent.inclination")), "8888.8");
    for (const MjField& f : mj_fields()) {
        CHECK(f.key && *f.label);
        if (f.flag) continue;
        CHECK(f.step > 0 && f.max > f.min && f.scale > 0);
        CHECK(mj_format(f, f.max / f.scale).size() <= mj_pattern(f).size());
        CHECK(mj_format(f, f.min / f.scale).size() <= mj_pattern(f).size());
    }
    CHECK(!mj_field("nope"));
    CHECK_EQ(std::string(MJ_MODULES[0].title), "ASCENT GUIDANCE");
    CHECK_EQ(std::string(MJ_MODULES[MJ_MODULE_COUNT - 1].title), "SMART A.S.S.");
    for (int i = 0; i < MJ_MODULE_COUNT; ++i) CHECK(MJ_MODULES[i].live && *MJ_MODULES[i].state);  // phase 2: all live
}

TEST(mechjeb_keypad_types_edits_and_validates) {
    Keypad k;
    const MjField& alt = *mj_field("ascent.altitude");
    k.open(alt, 80000.0);
    CHECK(k.is_open() && k.fresh() && k.text() == "80.0");
    k.type('1');  // the first digit replaces the shown value
    k.type('2'), k.type('.'), k.type('.'), k.type('5');
    CHECK_EQ(k.text(), "12.5");
    k.backspace();
    CHECK_EQ(k.text(), "12.");
    k.type('-');
    CHECK_EQ(k.text(), "-12.");
    CHECK(!k.accept());  // below the range
    CHECK(k.error().find("RANGE") == 0);
    k.type('-');
    CHECK_EQ(*k.accept(), 12000.0);
    k.open(alt, 80000.0);
    k.backspace();  // a fresh value is cleared at once
    CHECK(k.text().empty());
    CHECK(!k.accept() && k.error() == "TYPE A VALUE");
    k.type('.');
    CHECK_EQ(k.text(), "0.");
    for (int i = 0; i < 20; ++i) k.type('9');
    CHECK(k.text().size() <= Keypad::MAX_CHARS);
    k.open(*mj_field("ascent.last_stage"), std::nullopt);  // unknown value: empty entry
    CHECK(k.text().empty());
    k.type('2'), k.type('.'), k.type('5');
    CHECK(!k.accept() && k.error() == "WHOLE NUMBERS ONLY");
    k.close();
    CHECK(!k.is_open());
}

TEST(mechjeb_clicks_send_settings_and_wait_for_the_report) {
    const std::string text = mechjeb_fixture();
    const Snapshot s = mechjeb_snapshot(text);
    MechJebInput in;
    CHECK(in.page() == MjPage::Ascent);  // the menu is beside the module page; Ascent Guidance first
    // every menu button opens its module (button i, page i + 1) from its first sheet
    in.press({MjControl::Sheet}, s, 0);
    CHECK_EQ(in.sheet(), 1);
    CHECK(in.press({MjControl::Module, 3}, s, 0).commands.empty());
    CHECK(in.page() == MjPage::Landing && in.sheet() == 0);
    in.press({MjControl::Module, 0}, s, 0);
    CHECK(in.page() == MjPage::Ascent);
    in.set_page(MjPage::Menu);
    CHECK(in.page() == MjPage::Ascent);  // --mechjeb-page menu: Ascent Guidance
    // + on the altitude: one MechJebSet with the SI value, "sent" until the report carries it
    auto p = in.press({MjControl::Plus, 0, "ascent.altitude"}, s, 1);
    CHECK_EQ(p.commands.size(), size_t(1));
    CHECK(p.commands[0].kind == Command::MechJebSet && p.commands[0].key == "ascent.altitude" &&
          p.commands[0].text == "81000");
    p = in.press({MjControl::Minus, 0, "ascent.max_aoa"}, s, 1, true);
    CHECK_EQ(p.commands[0].text, "0");  // 5 - 10, clamped at 0
    in.update(s, 1.5);
    CHECK(in.feedback("ascent.altitude", 1.5) == CockpitInput::Feedback::Sent);
    CHECK(in.busy(1.5));
    in.update(mechjeb_snapshot(replace_line(text, "ascent.altitude", "81000")), 2);
    CHECK(in.feedback("ascent.altitude", 2) == CockpitInput::Feedback::None);  // confirmed
    in.update(s, 4.2);  // max_aoa never changed: rejected after the timeout
    CHECK(in.feedback("ascent.max_aoa", 4.2) == CockpitInput::Feedback::Rejected);
    // a flag click writes the other state; the path selector writes ascent.path
    p = in.press({MjControl::Flag, 0, "ascent.force_roll"}, s, 5);
    CHECK(p.commands[0].key == "ascent.force_roll" && p.commands[0].text == "0");
    p = in.press({MjControl::Path, 2}, s, 5);
    CHECK(p.commands[0].key == "ascent.path" && p.commands[0].text == "2");
    // the plugin's refusal ends the change at once, with a notice
    Snapshot refused = s;
    refused.mechjeb_reply = MechJebReply{1, "ascent.path", "invalid value"};
    in.update(refused, 5.2);
    CHECK(in.feedback("path:2", 5.2) == CockpitInput::Feedback::Rejected);
    CHECK_EQ(in.notice(5.2), "ASCENT PATH: INVALID VALUE");
    in.update(refused, 5.3);  // the same reply is not counted twice
    CHECK(in.notice(20).empty());
    // unknown values cannot be stepped, toggled or typed; without MechJeb nothing acts
    const Snapshot unknown = mechjeb_snapshot(replace_line(text, "ascent.turn_roll", "nan"));
    CHECK(in.press({MjControl::Plus, 0, "ascent.turn_roll"}, unknown, 6).commands.empty());
    Snapshot none = s;
    none.mechjeb.reset();
    CHECK(in.press({MjControl::Plus, 0, "ascent.altitude"}, none, 6).commands.empty());
    CHECK(in.press({MjControl::Flag, 0, "ascent.force_roll"}, mechjeb_snapshot("v=1 rev=1 mj=missing\n"), 6).commands.empty());
    // the tabs change the scene; the page is kept by reset()
    CHECK(in.press({MjControl::Tab, 2}, s, 7).scene == FlightScene::Cockpit);
    in.reset();
    CHECK(in.page() == MjPage::Ascent && !in.busy(7));
    in.press({MjControl::Arm}, s, 7);
    in.press({MjControl::Module, 4}, s, 7);  // another module: disarmed
    CHECK(in.page() == MjPage::Rendezvous && !in.armed(7));
}

TEST(mechjeb_engage_needs_arm_and_keypad_sets_values) {
    const std::string text = mechjeb_fixture();
    const Snapshot off = mechjeb_snapshot(replace_line(text, "ascent.enabled", "0"));
    MechJebInput in;
    in.set_page(MjPage::Ascent);
    const MjControl engage{MjControl::Action, int(MjAction::Engage)};
    CHECK(in.press(engage, off, 0).commands.empty());  // not armed: the ARM lamp blinks
    CHECK(in.feedback("arm", 0) == CockpitInput::Feedback::Rejected);
    in.press({MjControl::Arm}, off, 1);
    CHECK(in.armed(1) && std::fabs(in.armed_left(1) - MechJebInput::ARM_WINDOW) < 1e-9);
    auto p = in.press(engage, off, 2);
    CHECK(p.commands.size() == 1 && p.commands[0].kind == Command::MechJebAction && p.commands[0].key == "ascent.engage");
    CHECK(!in.armed(2));  // one engage per arming
    CHECK(in.press(engage, off, 2.5).commands.empty());
    in.update(mechjeb_snapshot(text), 3);  // ascent.enabled=1 confirms it
    CHECK(in.feedback("action:0", 3) == CockpitInput::Feedback::None);
    in.press({MjControl::Arm}, off, 10);
    in.update(off, 15.1);
    CHECK(!in.armed(15.1));  // the window closes by itself
    // DISENGAGE and ABORT TIMED LAUNCH need no arming
    CHECK_EQ(in.press({MjControl::Action, int(MjAction::Disengage)}, off, 16).commands[0].key, "ascent.disengage");
    CHECK_EQ(in.press({MjControl::Action, int(MjAction::AbortTimedLaunch)}, off, 16).commands[0].key,
             "ascent.abort_timed_launch");
    CHECK(in.press({MjControl::Action, int(MjAction::LaunchRendezvous)}, off, 16).commands.empty());
    CHECK(mj_action_needs_arm(MjAction::LaunchTargetPlane));
    // a click on a value opens the keypad; the keyboard types into it; Escape only closes it
    in.press({MjControl::Value, 0, "ascent.inclination"}, off, 20);
    CHECK(in.keypad().is_open() && in.keypad().key() == "ascent.inclination");
    CHECK(in.press({MjControl::Plus, 0, "ascent.altitude"}, off, 20).commands.empty());  // modal
    MechJebPress typed;
    KeyEvent six{Key::Digit, 6}, five{Key::Digit, 5};
    CHECK(in.key(six, off, 20, typed));
    CHECK(in.key(KeyEvent{Key::Period}, off, 20, typed));
    CHECK(in.key(five, off, 20, typed));
    CHECK(in.key(KeyEvent{Key::Minus}, off, 20, typed));
    CHECK(!in.key(KeyEvent{Key::W}, off, 20, typed));  // other keys stay KSP keys
    KeyEvent scene{Key::Minus};
    scene.ctrl = true;
    CHECK(!in.key(scene, off, 20, typed));  // Ctrl+"-" still changes the scene
    CHECK_EQ(in.keypad().text(), "-6.5");
    CHECK(in.key(KeyEvent{Key::Enter}, off, 21, typed));
    CHECK(!in.keypad().is_open());
    CHECK(typed.commands.size() == 1 && typed.commands[0].key == "ascent.inclination" && typed.commands[0].text == "-6.5");
    in.press({MjControl::Value, 0, "ascent.altitude"}, off, 22);
    CHECK(in.press({MjControl::Pad, 9}, off, 22).commands.empty());
    CHECK(in.key(KeyEvent{Key::Escape}, off, 22, typed));  // closes the keypad, never quits the HMI
    CHECK(!in.keypad().is_open());
    CHECK(!in.key(KeyEvent{Key::Escape}, off, 22, typed));  // closed: Escape is the HMI's own again
    in.press({MjControl::Value, 0, "ascent.altitude"}, off, 23);
    for (int k : {1, 2, 0}) in.press({MjControl::Pad, k}, off, 23);
    p = in.press({MjControl::Pad, PAD_SET}, off, 23);
    CHECK(p.commands.size() == 1 && p.commands[0].text == "120000");
    in.press({MjControl::Value, 0, "ascent.altitude"}, off, 24);
    in.press({MjControl::Pad, PAD_CANCEL}, off, 24);
    CHECK(!in.keypad().is_open());
}

TEST(mechjeb_phase2_pages_send_choices_and_actions) {
    // "Finish phase 2 of the MechJeb screen" (user, 2026-12-02): every module page writes its settings, sends its
    // actions (ARM first for the ones that start an autopilot) and waits for the report like Ascent Guidance.
    const std::string text = mechjeb_fixture();
    const Snapshot s = mechjeb_snapshot(text);
    for (int i = 0; i < MJ_PAGE_COUNT; ++i) CHECK(mj_page_named(mj_page_name(MjPage(i))) == MjPage(i));
    CHECK(!mj_page_named("nope"));
    // the first five actions are Ascent Guidance's, in MjAction order; names are unique and known to the plugin's list
    CHECK_EQ(std::string(mj_action_name(MjAction::AbortTimedLaunch)), "ascent.abort_timed_launch");
    for (size_t i = 0; i < mj_actions().size(); ++i) {
        CHECK_EQ(mj_action_index(mj_actions()[i].name), int(i));
        if (*mj_actions()[i].confirm) CHECK(mj_field(mj_actions()[i].confirm) || s.mechjeb->has(mj_actions()[i].confirm));
    }
    CHECK(mj_action_index("all.disengage") >= 0);  // the touch screen's red DISENGAGE (2026-12-05)
    // menu tiles follow the report
    const MechJebReport& r = *s.mechjeb;
    CHECK(*mj_module_engaged(1, r));   // one node planned
    CHECK(!*mj_module_engaged(2, r));  // not executing
    CHECK(!*mj_module_engaged(8, r));  // Smart A.S.S. off
    // menu tiles carry a live summary of every module (user, 2026-12-02: "the panels look empty")
    for (int i = 0; i < MJ_MODULE_COUNT; ++i) {
        const auto lines = mj_module_lines(i, r);
        CHECK(!lines.empty() && lines.size() <= 4);
        for (const auto& l : lines) CHECK(!l.first.empty() && !l.second.empty());
    }
    CHECK(mj_module_lines(0, r)[0].second == "80.0 km" && mj_module_lines(1, r)[0].second == "CIRCULARIZE");
    CHECK_EQ(mj_module_lines(4, r)[1].second, "KERBIN STATION");
    CHECK_EQ(mj_module_lines(0, *parse_mechjeb_report("v=1 rev=1 mj=ok\n"))[0].second, "--");  // never a made-up value
    // statuses
    CHECK_EQ(mechjeb_status(MjPage::Maneuver, r), "1 NODE PLANNED");
    CHECK_EQ(mechjeb_status(MjPage::Landing, r), "OFF  \xC2\xB7  TARGET SET");
    CHECK_EQ(mechjeb_status(MjPage::SmartAss, *mechjeb_snapshot(replace_line(text, "smartass.target", "4")).mechjeb),
             "HOLDING PROGRADE");
    CHECK(mechjeb_status(MjPage::Maneuver, *mechjeb_snapshot(replace_line(text, "maneuver.error", "Target%20required")).mechjeb) ==
          "TARGET REQUIRED");

    MechJebInput in;
    in.press({MjControl::Module, 1}, s, 0);
    CHECK(in.page() == MjPage::Maneuver);
    // a choice lamp writes its value and waits for the report
    auto p = in.press({MjControl::Choice, 4, "maneuver.operation"}, s, 1);
    CHECK(p.commands.size() == 1 && p.commands[0].key == "maneuver.operation" && p.commands[0].text == "4");
    in.update(s, 1.1);
    CHECK(in.feedback("choice:maneuver.operation:4", 1.1) == CockpitInput::Feedback::Sent);
    in.update(mechjeb_snapshot(replace_line(text, "maneuver.operation", "4")), 1.5);
    CHECK(in.feedback("choice:maneuver.operation:4", 1.5) == CockpitInput::Feedback::None);
    CHECK(in.press({MjControl::Choice, 99, "maneuver.time_ref"}, s, 2).commands.empty());  // out of range
    // CREATE NODE needs no ARM and only flashes; EXECUTE NEXT NODE needs ARM and node.enabled=1 confirms it
    p = in.press({MjControl::Action, mj_action_index("maneuver.create")}, s, 3);
    CHECK(p.commands.size() == 1 && p.commands[0].kind == Command::MechJebAction && p.commands[0].key == "maneuver.create");
    const MjControl execute{MjControl::Action, mj_action_index("node.execute_one")};
    CHECK(in.press(execute, s, 4).commands.empty());
    CHECK(in.feedback("arm", 4) == CockpitInput::Feedback::Rejected);
    in.press({MjControl::Arm}, s, 5);
    CHECK_EQ(in.press(execute, s, 5.5).commands[0].key, "node.execute_one");
    in.update(mechjeb_snapshot(replace_line(text, "node.enabled", "1")), 6);
    CHECK(in.feedback(execute.id(), 6) == CockpitInput::Feedback::None);
    // a refusal names the action
    Snapshot refused = s;
    refused.mechjeb_reply = MechJebReply{7, "landing.land_target", "unavailable"};
    in.update(refused, 7);
    CHECK_EQ(in.notice(7), "LAND AT TARGET: UNAVAILABLE");
    // Translatron modes take the throttle: ARM first; OFF does not need it
    in.set_page(MjPage::Translatron);
    CHECK(in.press({MjControl::Action, mj_action_index("translatron.keep_vertical")}, s, 8).commands.empty());
    CHECK_EQ(in.press({MjControl::Action, mj_action_index("translatron.off")}, s, 8).commands[0].key, "translatron.off");
    // Smart A.S.S. choices engage at once, like MechJeb's buttons
    in.set_page(MjPage::SmartAss);
    p = in.press({MjControl::Choice, 5, "smartass.target"}, s, 9);
    CHECK(p.commands.size() == 1 && p.commands[0].key == "smartass.target" && p.commands[0].text == "5");
    // a landing target typed on the keypad
    in.set_page(MjPage::Landing);
    in.press({MjControl::Value, 0, "landing.target_lat"}, s, 10);
    for (int k : {1, 2}) in.press({MjControl::Pad, k}, s, 10);
    p = in.press({MjControl::Pad, PAD_SET}, s, 10);
    CHECK(p.commands.size() == 1 && p.commands[0].key == "landing.target_lat" && p.commands[0].text == "12");
}

TEST(mechjeb_rendezvous_planner_and_touch_module_list) {
    // MechJeb's Rendezvous Autopilot and Planner windows on one page (user, 2026-12-05, with an in-game screenshot),
    // and the touch screen's module list: MODULES back to it, the last module again when the scene comes back, the
    // red DISENGAGE only while an autopilot runs, modules dimmed when they cannot act.
    const std::string text = mechjeb_fixture();
    const Snapshot s = mechjeb_snapshot(text);
    const MechJebReport& r = *s.mechjeb;
    // the planner's readouts and settings come from the report
    CHECK_EQ(r.number("rendezvous.target_pe").value_or(0), 99800.0);
    CHECK_EQ(r.number("rendezvous.closest_approach_in").value_or(0), 1520.5);
    CHECK(r.flag("rendezvous.autowarp").value_or(false));
    CHECK(mj_field("rendezvous.autowarp") && mj_field("rendezvous.autowarp")->flag);
    CHECK_EQ(mj_format(*mj_field("rendezvous.phasing_altitude"), 200000), "200");  // km, as MechJeb's text box
    CHECK_EQ(mj_rendezvous_message(r), "");
    CHECK_EQ(mj_rendezvous_message(*mechjeb_snapshot(replace_line(text, "rendezvous.same_soi", "0")).mechjeb),
             "RENDEZVOUS TARGET MUST BE IN THE SAME SPHERE OF INFLUENCE.");
    CHECK_EQ(mj_rendezvous_message(*mechjeb_snapshot(replace_line(text, "target.name", "")).mechjeb), "");  // named ""
    CHECK_EQ(mj_rendezvous_message(*mechjeb_snapshot(replace_line(text, "rendezvous.planner_error",
                                                                  "Target%20is%20escaping")).mechjeb),
             "TARGET IS ESCAPING");
    {
        std::string none = text;
        none.erase(none.find("target.name="), none.find('\n', none.find("target.name=")) - none.find("target.name=") + 1);
        const Snapshot ns = mechjeb_snapshot(none);
        CHECK_EQ(mj_rendezvous_message(*ns.mechjeb), "SELECT A TARGET TO RENDEZVOUS WITH.");
        CHECK(mj_module_unavailable(4, *ns.mechjeb, ns) == std::optional<std::string>("NEEDS A TARGET"));
        CHECK(mj_module_unavailable(5, *ns.mechjeb, ns).has_value());
    }
    CHECK(!mj_module_unavailable(4, r, s));  // a target in the fixture
    Snapshot ground = s;
    ground.situation = "landed";
    CHECK(mj_module_unavailable(3, r, ground) == std::optional<std::string>("ON THE GROUND"));
    CHECK(!mj_module_unavailable(3, r, s));
    CHECK(mj_module_unavailable(2, *mechjeb_snapshot(replace_line(text, "node.count", "0")).mechjeb, s).has_value());
    // the planner's buttons: no ARM, one MechJebAction each; REMOVE ALL NODES waits for node.count 0
    MechJebInput in;
    CHECK(in.home());  // the touch screen opens on the module list
    in.press({MjControl::Module, 4}, s, 0);
    CHECK(in.page() == MjPage::Rendezvous && !in.home());
    for (const char* a : {"rendezvous.align_planes", "rendezvous.establish_orbit", "rendezvous.hohmann",
                          "rendezvous.match_velocities", "rendezvous.get_closer", "rendezvous.remove_nodes"}) {
        const int i = mj_action_index(a);
        CHECK(i >= 0 && !mj_actions()[size_t(i)].arm);
        const auto p = in.press({MjControl::Action, i}, s, 1);
        CHECK(p.commands.size() == 1 && p.commands[0].kind == Command::MechJebAction && p.commands[0].key == a);
    }
    // NEW ORBIT AT: typed in km, sent in metres
    in.press({MjControl::Value, 0, "rendezvous.phasing_altitude"}, s, 2);
    for (int k : {3, 5, 0}) in.press({MjControl::Pad, k}, s, 2);
    auto p = in.press({MjControl::Pad, PAD_SET}, s, 2);
    CHECK(p.commands.size() == 1 && p.commands[0].key == "rendezvous.phasing_altitude" && p.commands[0].text == "350000");
    p = in.press({MjControl::Flag, 0, "rendezvous.autowarp"}, s, 3);
    CHECK(p.commands.size() == 1 && p.commands[0].text == "0");
    // DISENGAGE (every autopilot): nothing while none runs, all.disengage while one does
    const MjControl all{MjControl::Action, mj_action_index("all.disengage")};
    const std::string idle_text = replace_line(text, "ascent.enabled", "0");  // the fixture's ascent is engaged
    const Snapshot idle = mechjeb_snapshot(idle_text);
    CHECK(mj_any_engaged(r) && !mj_any_engaged(*idle.mechjeb));
    CHECK(in.press(all, idle, 4).commands.empty());
    const Snapshot flying = mechjeb_snapshot(replace_line(idle_text, "rendezvous.enabled", "1"));
    CHECK(mj_any_engaged(*flying.mechjeb));
    CHECK_EQ(in.press(all, flying, 4).commands.at(0).key, "all.disengage");
    CHECK(!mj_any_engaged(*mechjeb_snapshot(replace_line(idle_text, "node.count", "3")).mechjeb));  // planned nodes do not fly
    // MODULES goes back to the list; leaving the scene and coming back opens the last module again
    in.press({MjControl::Back}, s, 5);
    CHECK(in.home() && in.page() == MjPage::Rendezvous);
    in.reset();
    CHECK(!in.home() && in.page() == MjPage::Rendezvous);
    MechJebInput fresh;
    fresh.reset();
    CHECK(fresh.home());  // nothing opened yet: still the list
    fresh.set_page(MjPage::Menu);
    CHECK(fresh.home());
    fresh.set_page(MjPage::Docking);
    CHECK(!fresh.home() && fresh.page() == MjPage::Docking);
}

TEST(mechjeb_poller_fetches_on_revision_change_and_commands_reach_krpc) {
    std::atomic<uint32_t> revision{7};
    std::atomic<int> mode{0};  // 0 serve, 1 no procedure, 2 malformed
    std::atomic<int> reports{0};
    std::mutex m;
    std::vector<std::string> args_seen;
    const std::string good = mechjeb_fixture();
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (mode == 1) return {"", false, "No such procedure MechJebRevision"};
        if (proc == "MechJebRevision") return {pb::enc_uint32(revision)};
        if (proc == "MechJebReport") return ++reports, FakeResult{pb::enc_string(mode == 2 ? "v=9 rev=1 mj=ok\n" : good)};
        if (proc == "MechJebSet" || proc == "MechJebAction") {
            std::lock_guard<std::mutex> lock(m);
            for (const auto& a : args) args_seen.push_back(pb::dec_string(a));
            return {pb::enc_string(args.size() == 2 && pb::dec_string(args[0]) == "ascent.enabled" ? "read only" : "ok")};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    MechJebPoller poller(0.5, 2.0);
    auto r = poller.poll(c, 0);
    CHECK(r && r->ok() && poller.problem().empty());
    CHECK(poller.poll(c, 0.2) == r);  // within the period: no call at all
    CHECK(poller.poll(c, 0.6) == r);  // same revision: no new report
    CHECK_EQ(reports.load(), 1);
    revision = 8;
    CHECK(poller.poll(c, 1.2) != r);
    CHECK_EQ(reports.load(), 2);
    mode = 1;
    CHECK(!poller.poll(c, 1.8) && !poller.problem().empty());  // no data, never fake values
    mode = 0;
    CHECK(!poller.poll(c, 2.5));  // retried after 2 s only
    CHECK(poller.poll(c, 3.9));
    mode = 2, revision = 9;
    CHECK(!poller.poll(c, 4.5) && poller.problem().find("version") != std::string::npos);
    Command set{Command::MechJebSet};
    set.key = "ascent.altitude", set.text = "90000";
    CHECK_EQ(send_mechjeb(c, set), "ok");
    set.key = "ascent.enabled", set.text = "0";
    CHECK_EQ(send_command(c, set, 7, "flight"), "MechJeb ascent.enabled=0: read only");
    Command act{Command::MechJebAction};
    act.key = "ascent.engage";
    CHECK_EQ(send_mechjeb(c, act), "ok");
    std::lock_guard<std::mutex> lock(m);
    CHECK((args_seen == std::vector<std::string>{"ascent.altitude", "90000", "ascent.enabled", "0", "ascent.engage"}));
}

// ================================================================================================ SCANSAT scene
namespace {
std::string scansat_fixture(const char* name) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + name, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
}  // namespace

TEST(scansat_report_v1_parses_the_shared_fixture) {
    std::string error;
    const auto r = parse_scansat_report(scansat_fixture("scansat_report_v1.txt"), &error);
    CHECK(r.has_value());
    if (!r) return;
    CHECK(r->ok() && r->version == "22.1" && r->body == "Kerbin");
    CHECK_NEAR(r->ut, 5012345.7, 1e-6);
    CHECK(r->has_vessel && r->vessel == "Scan Sat 1");
    CHECK_NEAR(r->lat, 12.3457, 1e-9);
    CHECK_NEAR(r->alt, 312456, 1e-9);
    CHECK_NEAR(r->covered(ScanType::VisualLo), 87.3, 1e-9);
    CHECK_NEAR(r->covered(ScanType::AnomalyDetail), 12, 1e-9);
    CHECK(std::isnan(r->covered(ScanType::ResourceHi)));  // "-": SCANsat has no such scanner type loaded
    CHECK(r->legend_colors.size() == 7 && r->legend_colors[0] == 0x35063eu && r->legend_colors[6] == 0xffffffu);
    CHECK(r->legend_clamp && *r->legend_clamp == 0);
    CHECK(r->resources.size() == 2 && r->resources[1].display == "Heavy Water");
    CHECK_EQ(r->scanners.size(), size_t(2));
    CHECK_EQ(r->scanners[1].types,
             scan_bit(ScanType::VisualLo) | scan_bit(ScanType::Biome) | scan_bit(ScanType::Anomaly));
    CHECK(r->scanners[1].state == ScansatScanner::State::Ideal && r->scanners[1].needs_light);
    CHECK(r->anomalies.size() == 2 && r->anomalies[0].identified && r->anomalies[0].name == "KSC");
    CHECK(!r->anomalies[1].identified && r->anomalies[1].name.empty());  // unidentified: no name sent
    CHECK(r->target() && r->target()->name == "HMI target");
    // The demo shows exactly the fixture's values.
    const ScansatReport d = demo_scansat_report();
    CHECK(d.body == r->body && d.vessel == r->vessel && d.waypoints.size() == r->waypoints.size());
    CHECK(d.anomalies.size() == r->anomalies.size() && d.scanners.size() == r->scanners.size());
    // Points of interest: identified anomalies, the unidentified, then waypoints.
    const auto pois = scansat_pois(*r);
    CHECK_EQ(pois.size(), size_t(4));
    CHECK(pois[0].kind == ScansatPoi::Kind::Anomaly && pois[1].kind == ScansatPoi::Kind::Anomaly);
    // Other states and bad text
    const auto missing = parse_scansat_report("v1 scansat state=missing\n");
    CHECK(missing && missing->status == ScansatReport::Status::Missing && !missing->ok());
    const auto err = parse_scansat_report("v1 scansat state=error:Body%20gone\n");
    CHECK(err && err->status == ScansatReport::Status::Error && err->error == "Body gone");
    CHECK(!parse_scansat_report("v2 scansat state=ok\n", &error) && !error.empty());
    CHECK(!parse_scansat_report(""));
}

TEST(scansat_site_and_map_replies_parse) {
    const auto s = parse_scansat_site(scansat_fixture("scansat_site_v1.txt"));
    CHECK(s.has_value());
    if (s) {
        CHECK_NEAR(s->lat, -0.0972, 1e-9);
        CHECK(s->has(ScanType::AltHi) && s->has(ScanType::Biome) && !s->has(ScanType::Anomaly));
        CHECK(s->elevation && *s->elevation == 64 && s->slope && std::fabs(*s->slope - 1.8) < 1e-9);
        CHECK(s->biome == "Shores" && s->resource == "Ore" && s->resource_percent && std::fabs(*s->resource_percent - 3.21) < 1e-9);
    }
    const auto pending = parse_scansat_map_reply("v1 pending progress=0.25");
    CHECK(pending && pending->kind == ScansatMapReply::Kind::Pending && pending->progress == 0.25);
    const auto ready = parse_scansat_map_reply(
        "v1 map hash=0a1b2c3d width=720 height=360 bytes=51234 projection=polar scale=2 lon_offset=0.5 lat_offset=-1");
    CHECK(ready && ready->kind == ScansatMapReply::Kind::Ready && ready->hash == "0a1b2c3d" && ready->bytes == 51234u);
    CHECK(ready && ready->projection == ScansatProjection::Polar && ready->lon_offset == 0.5 && ready->lat_offset == -1);
    const auto none = parse_scansat_map_reply("v1 none reason=no%20body");
    CHECK(none && none->kind == ScansatMapReply::Kind::None && none->reason == "no body");
    CHECK(!parse_scansat_map_reply("v1 map width=10"));  // no hash
    // The request text is the plugin's cache key (ScansatFormat.ParseRequest's Key), byte for byte.
    ScansatMapRequest q;
    q.body = "The Mun", q.type = ScansatMapType::Biome, q.projection = ScansatProjection::Polar, q.color = false;
    q.resource = "Ore", q.lat = 10, q.lon = 190, q.zoom = 2;
    CHECK_EQ(q.text(), "body=The%20Mun type=biome projection=polar width=720 height=360 color=0 resource=Ore lat=10 "
                       "lon=-170 zoom=2");
    CHECK_EQ(scansat_target_command(-0.09721, 285.4423), "target.set -0.0972 -74.5577");
    CHECK_EQ(scansat_clear_command(), "target.clear");
}

TEST(scansat_maps_with_absurd_frames_are_refused_and_never_loop) {
    const std::string map = "v1 map hash=0a1b2c3d projection=rect scale=2 ";
    CHECK(parse_scansat_map_reply(map + "width=720 height=360 bytes=51234 lon_offset=0.5").has_value());
    CHECK(!parse_scansat_map_reply(map + "width=720 height=360 bytes=51234 lon_offset=1e20"));
    CHECK(!parse_scansat_map_reply(map + "width=720 height=360 bytes=51234 lat_offset=-1e20"));
    CHECK(!parse_scansat_map_reply(map + "width=720 height=360 bytes=99999999999"));
    CHECK(!parse_scansat_map_reply(map + "width=720000 height=360 bytes=51234"));
    ScansatMap m;  // adding one turn at a time to 1e20 never changed it: the drawing thread hung
    m.width = 720, m.height = 360, m.projection = ScansatProjection::Rect, m.scale = 2, m.lon_offset = 1e20;
    double x = 0, y = 0;
    m.to_pixel(0, 0, x, y);
    CHECK(x >= 0 && x <= 720);
}

TEST(scansat_projections_and_map_framing_round_trip) {
    for (auto p : {ScansatProjection::Rect, ScansatProjection::Kavrayskiy, ScansatProjection::Polar}) {
        ScansatMap m;
        m.width = 720, m.height = 360, m.projection = p, m.scale = 2;
        double worst = 0;
        int off = 0;
        for (double lat = -85; lat <= 85; lat += 7.3)
            for (double lon = -175; lon <= 175; lon += 11.1) {
                double x, y, lat2, lon2;
                if (!m.to_pixel(lat, lon, x, y) || !m.to_body(x, y, lat2, lon2)) {
                    ++off;
                    continue;
                }
                worst = std::max({worst, std::fabs(lat - lat2), std::fabs(std::remainder(lon - lon2, 360.0))});
            }
        CHECK(off == 0 && worst < 1e-6);
    }
    // A zoomed map (MapScale *= zoom, centerAround) puts the asked point at its centre.
    ScansatMapRequest z;
    z.body = "Kerbin", z.width = 480, z.height = 320, z.zoom = 6, z.lat = 12.3, z.lon = -74.5;
    const auto m = demo_scansat_map(z);
    double x = 0, y = 0;
    CHECK(m && m->to_pixel(12.3, -74.5, x, y));
    CHECK(std::fabs(x - 240) < 1e-6 && std::fabs(y - 160) < 1e-6);
    CHECK(m && m->width == 480 && m->height == 320 && m->argb.size() == size_t(480 * 320) && m->request == z.text());
    ScansatMap polar;
    polar.width = 720, polar.height = 360, polar.projection = ScansatProjection::Polar, polar.scale = 2;
    double lat = 0, lon = 0;
    CHECK(!polar.to_body(360, 180, lat, lon));  // between the two discs
    const ScansatSite site = demo_scansat_site(12.3, -74.5);
    CHECK(site.lat == 12.3 && site.lon == -74.5);
}

TEST(scansat_control_lists_points_nearest_first_and_steps_the_zoom_focus) {
    std::string error;
    const auto parsed = parse_scansat_report(scansat_fixture("scansat_report_v1.txt"), &error);
    CHECK(parsed.has_value());
    if (!parsed) return;
    const ScansatReport& r = *parsed;
    const double radius = 600000;
    // POINTS OF INTEREST, nearest the vessel (12.3 N 74.6 W) first: KSC, the landing target, the waypoint, the
    // anomaly not yet identified.
    const auto rows = scansat_poi_rows(r, radius);
    CHECK_EQ(int(rows.size()), 4);
    CHECK_EQ(rows[0].label, "KSC");
    CHECK_EQ(rows[0].state, "IDENTIFIED");
    CHECK_EQ(rows[1].state, "TARGET");
    CHECK_EQ(rows[2].label, "Survey Site Alpha");
    CHECK_EQ(rows[2].state, "WAYPOINT");
    CHECK_EQ(rows[3].label, "UNKNOWN ANOMALY");
    CHECK_EQ(rows[3].state, "DETECTED");
    CHECK(rows[0].distance && *rows[0].distance > 120e3 && *rows[0].distance < 135e3);  // 12.2 degrees of 600 km
    CHECK(rows[0].bearing && *rows[0].bearing > 170 && *rows[0].bearing < 190);         // due south
    CHECK_EQ(scansat_distance(850.0), "850 m");
    CHECK_EQ(scansat_distance(1234.0), "1.2 km");
    CHECK_EQ(scansat_distance(1210000.0), "1,210 km");
    CHECK_EQ(scansat_distance(std::nullopt), "--");
    CHECK_EQ(scansat_latlon(12.6, -64.2), "12.6 N  64.2 W");

    ScansatControl ctl;
    auto press = [&](ScansatHit::Kind k, int index = 0) {
        ScansatHit h;
        h.kind = k, h.index = index;
        return ctl.apply(h, &r, radius);
    };
    // The zoom starts on the nearest point of interest; PREV / NEXT step the list's order and wrap.
    auto c = ctl.centre(&r, radius);
    CHECK(c && c->name == "KSC" && c->locked == "POINT OF INTEREST" && !c->target);
    CHECK_EQ(press(ScansatHit::Target), scansat_target_command(0.1023, -74.5751));
    press(ScansatHit::Next);
    c = ctl.centre(&r, radius);
    CHECK(c && c->name == "HMI TARGET" && c->target);
    CHECK_EQ(press(ScansatHit::Target), scansat_clear_command());  // the focus is the target: CLEAR TARGET
    press(ScansatHit::Prev), press(ScansatHit::Prev);
    c = ctl.centre(&r, radius);
    CHECK(c && c->name == "UNKNOWN ANOMALY");
    // A row of the list, then a point pressed on the map (wrapped into -180..180).
    ScansatHit row;
    row.kind = ScansatHit::Poi, row.lat = 8.25, row.lon = -120.5;
    ctl.apply(row, &r, radius);
    CHECK(ctl.centre(&r, radius)->name == "SURVEY SITE ALPHA");
    ScansatHit point;
    point.kind = ScansatHit::MapPoint, point.lat = 10, point.lon = 190;
    ctl.apply(point, &r, radius);
    c = ctl.centre(&r, radius);
    CHECK(c && c->locked == "MAP POINT" && c->name == "10.0 N  170.0 W");
    CHECK_NEAR(c->lon, -170, 1e-9);
    // Zoom 5X to 80X, 20X first; a pan moves the centre a quarter of the inset's width (latitude half that).
    CHECK_EQ(ctl.zoom(), 20.0);
    for (int i = 0; i < 4; ++i) press(ScansatHit::ZoomIn);
    CHECK_EQ(ctl.zoom(), 80.0);
    for (int i = 0; i < 6; ++i) press(ScansatHit::ZoomOut);
    CHECK_EQ(ctl.zoom(), 5.0);
    press(ScansatHit::ZoomIn), press(ScansatHit::ZoomIn);
    ScansatHit pan;
    pan.kind = ScansatHit::Pan, pan.dx = 1, pan.dy = -1;
    ctl.apply(pan, &r, radius);
    c = ctl.centre(&r, radius);
    CHECK_NEAR(c->lon, -165.5, 1e-9);
    CHECK_NEAR(c->lat, 12.25, 1e-9);
    // VESSEL: the zoom follows the vessel, its request held on a grid of a sixteenth of the inset (1.125 degrees).
    press(ScansatHit::Vessel);
    c = ctl.centre(&r, radius);
    CHECK(c && c->locked == "VESSEL" && c->name == "SCAN SAT 1");
    CHECK(!ctl.wants(&r, false).map && !ctl.wants(&r, false).zoom);  // hidden: the report only
    const ScansatWants w = ctl.wants(&r, true);
    CHECK(w.shown && w.map && w.zoom && w.site);
    CHECK_EQ(w.map->body, "Kerbin");
    CHECK(w.map->type == ScansatMapType::Altimetry && w.map->projection == ScansatProjection::Rect);
    CHECK_EQ(w.map->width, 720);
    CHECK(w.zoom->projection == ScansatProjection::Rect && w.zoom->zoom == 20 && w.zoom->width == 480);
    CHECK_NEAR(w.zoom->lat, 12.375, 1e-9);
    CHECK_NEAR(w.zoom->lon, -74.25, 1e-9);
    // The map keys.
    press(ScansatHit::Type, 2), press(ScansatHit::Projection, 2), press(ScansatHit::Colour), press(ScansatHit::Resource);
    const ScansatWants w2 = ctl.wants(&r, true);
    CHECK(w2.map->type == ScansatMapType::Biome && w2.map->projection == ScansatProjection::Polar);
    CHECK(!w2.map->color);
    CHECK_EQ(w2.map->resource, "Ore");
    CHECK(w2.zoom->projection == ScansatProjection::Rect);  // the inset is always a rect map
    ScansatControl bare;
    ScansatHit ore;
    ore.kind = ScansatHit::Resource;
    bare.apply(ore, nullptr);
    CHECK(!bare.resource);  // no report, no resource to show
    press(ScansatHit::Overlay, 0), press(ScansatHit::Overlay, 1), press(ScansatHit::Overlay, 2);
    CHECK(!ctl.track && !ctl.sites && !ctl.waypoints);
}

TEST(scansat_control_keeps_the_track_and_the_target_answer_and_hides_the_scene_without_scansat) {
    ScansatReport r;
    r.body = "Kerbin", r.has_vessel = true, r.lat = 1, r.lon = 2;
    ScansatControl ctl;
    ctl.note(r);
    r.lat = 1.1;  // under a quarter degree: not a new point
    ctl.note(r);
    r.lat = 1.5, r.lon = 179.9;
    ctl.note(r);
    r.lon = -179.95;  // across the date line, under a quarter degree
    ctl.note(r);
    CHECK_EQ(int(ctl.track_points().size()), 2);
    r.body = "Mun";
    ctl.note(r);
    CHECK_EQ(int(ctl.track_points().size()), 1);  // another body: a new track
    for (int i = 0; i < 700; ++i) r.lon = -179 + i * .5, ctl.note(r);
    CHECK_EQ(int(ctl.track_points().size()), int(ScansatControl::TRACK_POINTS));
    // SET TARGET's answer shows for six seconds, once per reply.
    ScansatReply reply;
    reply.seq = 1, reply.command = "target.set 1 2", reply.reply = "off";
    ctl.hear(reply, 10);
    CHECK(ctl.answer(12) && ctl.answer(12)->reply == "off");
    CHECK(!ctl.answer(17));
    ctl.hear(reply, 20);  // the same reply in later samples
    CHECK(!ctl.answer(21));
    reply.seq = 2, reply.reply = "ok";
    ctl.hear(reply, 30);
    CHECK(ctl.answer(31) && ctl.answer(31)->reply == "ok");
    // The tab: only once a report says SCANsat is installed.
    Snapshot s;
    CHECK(!scansat_available(s));
    auto missing = std::make_shared<ScansatReport>();
    missing->status = ScansatReport::Status::Missing;
    s.scansat = missing;
    CHECK(!scansat_available(s));
    s.scansat = std::make_shared<ScansatReport>(r);
    CHECK(scansat_available(s));
}

#ifdef KSPHMI_HAVE_ZLIB
TEST(scansat_poller_reads_the_report_maps_and_site_and_actions_reach_krpc) {
    // A 4 x 2 map whose PNG goes in 7-byte parts (a dozen calls), framed as SCANsat frames a whole rect map.
    std::vector<uint8_t> rgb;
    for (int i = 0; i < 8; ++i) rgb.insert(rgb.end(), {uint8_t(i * 30), 0x40, 0x80, 0xff});  // RGBA in, RGB written
    const std::vector<uint8_t> png = test_png(4, 2, rgb, false);
    const std::string hash = fnv1a_hex(png);
    std::atomic<uint32_t> revision{3};
    std::atomic<int> reports{0}, map_calls{0}, mode{0};  // mode 1: no SCANsat procedures (older plugin)
    std::mutex m;
    std::vector<std::string> requests, actions;
    const std::string fixture = scansat_fixture("scansat_report_v1.txt");
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (mode == 1) return {"", false, "No such procedure " + proc};
        if (proc == "ScansatRevision") return {pb::enc_uint32(revision)};
        if (proc == "ScansatReport") return ++reports, FakeResult{pb::enc_string(fixture)};
        if (proc == "ScansatSite")
            return {pb::enc_string(fmt::str("v1 site lat=%g lon=%g covered=alt_lo elevation=12",
                                            pb::dec_double(args.at(0)), pb::dec_double(args.at(1))))};
        if (proc == "ScansatMap") {
            std::lock_guard<std::mutex> lock(m);
            requests.push_back(pb::dec_string(args.at(0)));
            if (++map_calls == 1) return {pb::enc_string("v1 pending progress=0.4")};
            return {pb::enc_string("v1 map hash=" + hash + " width=4 height=2 bytes=" + std::to_string(png.size()) +
                                   " projection=rect scale=0.011111 lon_offset=0 lat_offset=0")};
        }
        if (proc == "ScansatMapPart") {
            const std::string h = pb::dec_string(args.at(0));
            const size_t offset = size_t(pb::dec_sint32(args.at(1)));
            if (h != hash || offset >= png.size()) return {pb::enc_string("")};
            const size_t n = std::min<size_t>(7, png.size() - offset);
            return {pb::enc_string("v1 " + hash + " " + std::to_string(png.size()) + " " + std::to_string(offset) + " " +
                                   base64(std::vector<uint8_t>(png.begin() + long(offset), png.begin() + long(offset + n))))};
        }
        if (proc == "ScansatAction") {
            std::lock_guard<std::mutex> lock(m);
            actions.push_back(pb::dec_string(args.at(0)));
            return {pb::enc_string(actions.back() == "target.clear" ? "off" : "ok")};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    ScansatPoller poller(1.0, 5.0, 2.0, 10.0, 30.0);
    ScansatWants hidden;
    Snapshot s;
    poller.poll(c, 0, hidden, s);  // hidden: the report only (the tab shows with SCANsat), no map, no site
    CHECK(s.scansat && s.scansat->ok() && !s.scansat_map && !s.scansat_site && map_calls == 0);
    Snapshot again;
    poller.poll(c, 3, hidden, again);  // within the idle period: no call
    CHECK(again.scansat == s.scansat && reports == 1);
    ScansatWants shown;
    shown.shown = true;
    shown.map = ScansatMapRequest{};
    shown.map->body = "Kerbin";
    shown.map->width = 4, shown.map->height = 2;
    shown.site = true, shown.site_lat = 1.5, shown.site_lon = -70;
    Snapshot a;
    poller.poll(c, 5.1, shown, a);  // SCANsat still drawing
    CHECK(!a.scansat_map && std::fabs(a.scansat_map_progress - 0.4) < 1e-9);
    CHECK(a.scansat_site && a.scansat_site->lat == 1.5 && a.scansat_site->elevation && *a.scansat_site->elevation == 12);
    Snapshot b;
    poller.poll(c, 5.3, shown, b);  // asked again only after half a second
    CHECK(map_calls == 1 && !b.scansat_map);
    Snapshot d;
    poller.poll(c, 5.7, shown, d);  // drawn: every part within the budget, checked against the hash
    CHECK(d.scansat_map && d.scansat_map->width == 4 && d.scansat_map->hash == hash && d.scansat_map_progress == -1);
    if (d.scansat_map) {
        CHECK_EQ(d.scansat_map->argb[1], 0xff1e4080u);  // the second pixel: (30, 0x40, 0x80)
        CHECK_EQ(d.scansat_map->request, shown.map->text());
    }
    CHECK(poller.parts > 1);
    Snapshot e;
    poller.poll(c, 20, shown, e);  // the map held stays until its refresh time
    CHECK(e.scansat_map == d.scansat_map && map_calls == 2);
    {
        std::lock_guard<std::mutex> lock(m);
        CHECK(requests.size() == 2 && requests[0] == shown.map->text());
    }
    revision = 4;
    Snapshot f;
    poller.poll(c, 21, shown, f);
    CHECK_EQ(reports.load(), 2);
    mode = 1;
    Snapshot g;
    poller.poll(c, 22.5, shown, g);  // an older plugin: no report, no maps, why in the problem
    CHECK(!g.scansat && !g.scansat_problem.empty() && !g.scansat_map);
    mode = 0;
    Command set{Command::ScansatAction};
    set.key = scansat_target_command(1.5, -70);
    CHECK_EQ(send_scansat(c, set), "ok");
    set.key = scansat_clear_command();
    CHECK_EQ(send_command(c, set, 7, "flight"), "SCANsat target.clear: off");
    std::lock_guard<std::mutex> lock(m);
    CHECK((actions == std::vector<std::string>{"target.set 1.5 -70", "target.clear"}));
}
#endif

// ================================================================================================ CONTRACTS scene
namespace {
std::string contracts_fixture() {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/contracts_report_v1.txt", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
}  // namespace

TEST(contracts_report_v1_parses_the_shared_fixture) {
    std::string error;
    const std::string text = contracts_fixture();
    CHECK(!text.empty());
    CHECK_EQ(demo_contracts_text(), text);  // the demo shows exactly the fixture
    auto r = parse_contracts(text, &error);
    CHECK(r.has_value());
    if (!r) return;
    CHECK_EQ(r->mode, "career");
    CHECK_NEAR(r->ut, 5012345.67, 1e-6);
    CHECK(r->funds && std::fabs(*r->funds - 152340.5) < 1e-9);
    CHECK(r->reputation && r->science);
    CHECK_EQ(r->contracts.size(), size_t(6));
    const Contract& sat = r->contracts[1];
    CHECK_EQ(sat.title, "Position satellite in a specific orbit of the Mun.");
    CHECK_EQ(sat.agent, "Zaltonic Electronics");  // rich text removed by the plugin
    CHECK_EQ(sat.prestige, 1);
    CHECK(sat.deadline && *sat.deadline == 6200000);
    CHECK_NEAR(sat.advance, 18250.5, 1e-9);
    CHECK_EQ(sat.params.size(), size_t(6));
    CHECK_EQ(sat.params[1].title, "Inclination: 23.5\xC2\xB0");
    CHECK_EQ(sat.params[1].depth, 1);
    CHECK(sat.params[1].state == ContractParam::State::Complete);
    CHECK_EQ(sat.required(), 3);  // top-level, not optional
    CHECK_EQ(sat.done(), 2);
    const Contract& test = r->contracts[2];
    CHECK_EQ(test.title, "Test RT-10 \"Hammer\" Solid Fuel Booster in flight over Kerbin.");
    CHECK(test.failing() && !sat.failing());
    const Contract& explore = r->contracts[3];
    CHECK(!explore.deadline);
    CHECK(explore.params.back().optional);
    CHECK_EQ(explore.required(), 3);
    CHECK_EQ(explore.done(), 2);
    CHECK(explore.active() && explore.id == "2104" && !explore.finished);
    // Finished since the last Space Center visit (user, 2026-12-04).
    const Contract& science = r->contracts[4];
    const Contract& decoupler = r->contracts[5];
    CHECK(science.status == Contract::Status::Completed && science.finished && *science.finished == 5011800);
    CHECK(decoupler.status == Contract::Status::Failed && decoupler.finished && *decoupler.finished == 5012000.5);
    CHECK_EQ(std::string(contract_status_label(decoupler.status)), "FAILED");
    CHECK(!science.active() && science.id == "2105");
    // Active first, soonest deadline first and none last; then the finished ones, the newest first.
    const auto order = contracts_by_deadline(*r);
    CHECK(order.size() == 6 && order[0] == &test && order[1] == &r->contracts[0] && order[2] == &sat &&
          order[3] == &explore && order[4] == &decoupler && order[5] == &science);
}

TEST(contracts_report_states_and_plugin_0_19_9_lines) {
    // A contract line without state= (plugin 0.19.9.0) is active; unknown state words are kept as Other.
    auto r = parse_contracts("v=1 mode=career count=3\nut=10\ncontract title=a agent=x\n"
                             "contract title=b state=expired finished=9\ncontract title=c state=offered id=7\n");
    CHECK(r && r->contracts.size() == 3);
    if (!r || r->contracts.size() != 3) return;
    CHECK(r->contracts[0].active() && r->contracts[0].id.empty());
    CHECK(r->contracts[1].status == Contract::Status::Expired && *r->contracts[1].finished == 9);
    CHECK(r->contracts[2].status == Contract::Status::Other && r->contracts[2].id == "7");
    CHECK(!parse_contracts("v=1 mode=career count=1\ncontract title=a finished=later\n"));
}

TEST(contract_events_from_two_reports) {
    // The popups' events (user, 2026-12-04): active -> completed / failed, a parameter met or failed; nothing for
    // what did not change, a quickload (older UT) or another game mode.
    const auto base = *parse_contracts(contracts_fixture());
    ContractsReport after = base;
    after.ut += 2;
    CHECK(contract_events(base, after).empty());
    after.contracts[0].params[1].state = ContractParam::State::Complete;  // Recover Jebdorf Kerman on Kerbin
    after.contracts[1].params[2].state = ContractParam::State::Failed;    // Apoapsis
    auto ev = contract_events(base, after);
    CHECK_EQ(ev.size(), size_t(2));
    if (ev.size() == 2) {
        CHECK(ev[0].kind == ContractEvent::Kind::ParamComplete && ev[0].param == "Recover Jebdorf Kerman on Kerbin");
        CHECK_EQ(ev[0].contract, "Rescue Jebdorf Kerman from orbit of Kerbin.");
        CHECK(ev[1].kind == ContractEvent::Kind::ParamFailed && !ev[1].contract_event());
    }
    // The contract completes in the same report: one event, its rewards (no parameter notice).
    after.contracts[0].status = Contract::Status::Completed, after.contracts[0].finished = after.ut;
    after.contracts[2].status = Contract::Status::Failed, after.contracts[2].finished = after.ut;  // RT-10 test
    ev = contract_events(base, after);
    CHECK_EQ(ev.size(), size_t(3));
    if (ev.size() == 3) {
        CHECK(ev[0].kind == ContractEvent::Kind::Completed && ev[0].funds == 42300 && ev[0].reputation == 7.5);
        CHECK(ev[1].kind == ContractEvent::Kind::ParamFailed);
        CHECK(ev[2].kind == ContractEvent::Kind::Failed && ev[2].funds == 6600 && ev[2].reputation == 8 &&
              ev[2].science == 0);
    }
    // Matched by id even when renamed; a new contract already finished after the last report counts too.
    ContractsReport renamed = base;
    renamed.ut += 1;
    renamed.contracts[0].title = "Rescue (renamed)";
    renamed.contracts[0].status = Contract::Status::Cancelled;
    Contract fresh = base.contracts[4];
    fresh.id = "9999", fresh.finished = base.ut + .5;
    renamed.contracts.push_back(fresh);
    Contract old = base.contracts[4];
    old.id = "9998", old.finished = base.ut - 50;  // finished before: not news
    renamed.contracts.push_back(old);
    ev = contract_events(base, renamed);
    CHECK(ev.size() == 2 && ev[0].kind == ContractEvent::Kind::Cancelled && ev[0].funds == 0 &&
          ev[1].kind == ContractEvent::Kind::Completed && ev[1].science == 12);
    // A quickload (UT back) or another mode: no popups.
    ContractsReport back = after;
    back.ut = base.ut - 100;
    CHECK(contract_events(base, back).empty());
    ContractsReport other = after;
    other.mode = "science";
    CHECK(contract_events(base, other).empty());
    // The finished ones of the fixture stay finished: no event.
    ContractsReport same = base;
    same.ut += 5;
    CHECK(contract_events(base, same).empty());
}

TEST(contract_watcher_never_announces_the_first_report) {
    ContractWatcher w;
    auto base = std::make_shared<const ContractsReport>(*parse_contracts(contracts_fixture()));
    ContractsReport done = *base;
    done.ut += 1;
    done.contracts[3].status = Contract::Status::Completed;  // Explore Duna
    auto finished = std::make_shared<const ContractsReport>(done);
    CHECK(w.feed(finished).empty() && !w.recent());  // a reconnect while it is already completed: no popup
    w.reset();
    CHECK(w.feed(base).empty());
    CHECK(w.feed(base).empty());  // the same report again
    auto added = w.feed(finished);
    CHECK(added.size() == 1 && added[0].seq == 1 && w.recent() && w.recent()->size() == 1);
    w.reset();  // left flight
    CHECK(w.feed(base).empty() && w.recent()->size() == 1);  // kept, no new event
    added = w.feed(finished);
    CHECK(added.size() == 1 && added[0].seq == 2 && w.recent()->back().seq == 2);
    // The demo: a requirement met at DEMO_PARAM_AT, the contract completed at DEMO_DONE_AT.
    ContractWatcher demo;
    std::vector<ContractEvent> seen;
    for (double t = 0; t < 8; t += .1)
        for (const auto& e : demo.feed(demo_contracts_report(1000 + t * 20, t))) seen.push_back(e);
    CHECK(seen.size() == 2 && seen[0].kind == ContractEvent::Kind::ParamComplete &&
          seen[1].kind == ContractEvent::Kind::Completed && seen[1].funds == 42300);
}

TEST(contracts_report_rejects_other_versions_and_keeps_unknown_words) {
    std::string error;
    CHECK(!parse_contracts("v=2 mode=career count=0\n", &error) && !error.empty());
    CHECK(!parse_contracts("", &error));
    CHECK(!parse_contracts("v=1 mode=career count=1\nparam depth=0 state=complete optional=0 title=x\n", &error));
    CHECK(!parse_contracts("v=1 mode=career count=1\ncontract title=a deadline=soon\n", &error));
    auto r = parse_contracts("v=1 mode=sandbox count=0 later=1\nut=100\nfuture=3\nwaypoint lat=1\n");
    CHECK(r && r->mode == "sandbox" && r->contracts.empty() && !r->funds && r->ut == 100);
    auto d = demo_contracts_report(1000);
    CHECK(d && d->ut == 1000 && d->contracts[0].deadline);
    if (d && d->contracts[0].deadline) CHECK_NEAR(*d->contracts[0].deadline - d->ut, 5480000 - 5012345.67, 1e-6);
}

TEST(contracts_poller_keeps_the_last_report_through_errors) {
    std::atomic<int> mode{0};  // 0 serve, 1 no procedure, 2 malformed
    std::atomic<int> calls{0};
    const std::string good = contracts_fixture();
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (proc != "Contracts" || mode == 1) return {"", false, "No such procedure Contracts"};
        ++calls;
        return {pb::enc_string(mode == 2 ? "v=9\n" : good)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    ContractsPoller poller(1.0, 5.0);
    auto r = poller.poll(c, 0);
    CHECK(r && r->contracts.size() == 6 && poller.problem().empty());
    CHECK(poller.poll(c, 0.5) == r);  // within the period: no call
    CHECK_EQ(calls.load(), 1);
    CHECK(poller.poll(c, 1.1) == r);  // same text: same report
    CHECK_EQ(calls.load(), 2);
    mode = 1;
    CHECK(poller.poll(c, 2.2) == r && !poller.problem().empty());  // the last report stays
    mode = 0;
    CHECK(poller.poll(c, 3.0) == r && !poller.problem().empty());  // retried after 5 s only
    CHECK(poller.poll(c, 7.3) == r && poller.problem().empty());
    mode = 2;
    CHECK(poller.poll(c, 8.4) == r && poller.problem().find("parse") != std::string::npos);
    poller.reset();
    CHECK(poller.problem().empty());
    mode = 0;
    CHECK(poller.poll(c, 8.5) && poller.poll(c, 8.5) != r);  // a fresh report after a reset
    CHECK(!poller.events());  // the same contracts throughout: no popup
}

TEST(contracts_poller_turns_a_completion_into_one_event) {
    // Polled in every flight scene (every 2 s, every second while CONTRACTS shows); the first report is a baseline.
    std::atomic<int> step{0};
    std::string before = contracts_fixture(), after = before;
    const std::string active = "id=2104 state=active";
    after.replace(after.find(active), active.size(), "id=2104 state=completed finished=5012345");
    after.replace(after.find("ut=5012345.67"), 13, "ut=5012346.67");
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (proc != "Contracts") return {"", false, "No such procedure"};
        return {pb::enc_string(step == 0 ? before : after)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    ContractsPoller poller;
    poller.poll(c, 0);
    CHECK_EQ(poller.fetches, 1);
    poller.poll(c, 1.2);  // slow outside CONTRACTS
    CHECK_EQ(poller.fetches, 1);
    poller.poll(c, 1.2, true);  // faster while it is shown
    CHECK_EQ(poller.fetches, 2);
    step = 1;
    poller.poll(c, 3.3);
    CHECK(poller.events() && poller.events()->size() == 1 && poller.events()->front().contract == "Explore Duna.");
    poller.reset();  // a new connection: the completed contract is the baseline, no second popup
    poller.poll(c, 3.4);
    poller.poll(c, 6.0);
    CHECK(poller.events()->size() == 1);
}

// ---------------------------------------------------------------------------------- PC endpoint (prefer_mac)
// Made-up MACs only: the real ones are private per installation.
namespace {
const char* const ETH_MAC = "02:00:5e:10:00:01";   // the PC's "Ethernet"
const char* const WIFI_MAC = "02:00:5e:10:00:02";  // the PC's "Wi-Fi"
const std::string ETH = "192.168.50.17", WIFI = "192.168.50.29";
std::vector<ArpEntry> arp_with(std::initializer_list<std::pair<std::string, const char*>> rows) {
    std::vector<ArpEntry> out;
    for (const auto& r : rows) out.push_back({r.first, r.second, "eth0"});
    return out;
}
}  // namespace

TEST(normalise_mac_accepts_colons_dashes_any_case) {
    CHECK_EQ(normalise_mac("02:00:5E:10:00:01"), "02:00:5e:10:00:01");
    CHECK_EQ(normalise_mac("02-00-5e-10-00-01"), "02:00:5e:10:00:01");
    CHECK_EQ(normalise_mac("2:0:5e:10:0:1"), "02:00:5e:10:00:01");
    for (const char* bad : {"", "02:00:5e:10:00", "02:00:5e:10:00:01:02", "02:00:5e:10:00:0g", "0200.5e10.0001",
                            "02:00:5e:10:00:01 ", "002:00:5e:10:00:01", "02::5e:10:00:01"})
        CHECK_EQ(normalise_mac(bad), "");
}

TEST(parse_arp_table_keeps_complete_entries) {
    const std::string text =
        "IP address       HW type     Flags       HW address            Mask     Device\n"
        "192.168.50.17    0x1         0x2         02:00:5E:10:00:01     *        eth0\n"
        "192.168.50.29    0x1         0x2         02:00:5e:10:00:02     *        eth0\n"
        "192.168.50.40    0x1         0x0         00:00:00:00:00:00     *        eth0\n"   // incomplete
        "192.168.50.41    0x1         0x2         00:00:00:00:00:00     *        eth0\n"   // no MAC
        "10.9.0.5         0x1         0x2         02:00:5e:10:00:01     *        wlan0\n"  // other interface
        "garbage line\n";
    auto rows = parse_arp_table(text);
    CHECK_EQ(rows.size(), size_t(3));
    CHECK_EQ(rows[0].ip, ETH);
    CHECK_EQ(rows[0].mac, std::string(ETH_MAC));
    CHECK_EQ(rows[0].device, "eth0");
    CHECK_EQ(rows[1].mac, std::string(WIFI_MAC));
    CHECK_EQ(rows[2].device, "wlan0");
    CHECK(parse_arp_table("").empty());
    CHECK(is_ipv4_literal("192.168.50.17") && !is_ipv4_literal("Gaming-PC.local") && !is_ipv4_literal(""));
}

TEST(endpoint_without_prefer_mac_is_the_first_answer) {
    EndpointMemory m;
    auto arp = arp_with({{ETH, ETH_MAC}});
    CHECK_EQ(choose_endpoint({WIFI}, arp, "", true, m).address, WIFI);
    CHECK_EQ(choose_endpoint({ETH}, arp, "", true, m).address, ETH);  // old behaviour: follows every answer
    CHECK_EQ(choose_endpoint({WIFI, ETH}, arp, "", true, m).reason, "");
    CHECK_EQ(choose_endpoint({}, arp, "", true, m).address, "");  // does not resolve: the caller keeps its socket
    CHECK_EQ(m.current, WIFI);
}

TEST(endpoint_flip_flop_stays_on_ethernet) {
    // 2026-11-18: mDNS answered .17 and .29 in turn and the Redux endpoint followed every answer.
    EndpointMemory m;
    auto arp = arp_with({{ETH, ETH_MAC}, {WIFI, WIFI_MAC}});
    auto first = choose_endpoint({WIFI}, arp, ETH_MAC, false, m);
    CHECK_EQ(first.address, ETH);
    CHECK_EQ(first.reason, "preferred MAC");
    CHECK_EQ(endpoint_note(first, WIFI), " (preferred MAC, was " + WIFI + ")");
    for (int i = 0; i < 20; ++i) {
        CHECK_EQ(choose_endpoint({i % 2 ? ETH : WIFI}, arp, ETH_MAC, i % 3 == 0, m).address, ETH);
        CHECK_EQ(choose_endpoint({WIFI, ETH}, arp, ETH_MAC, false, m).address, ETH);
    }
    // The name stops resolving: the neighbour table still knows the PC's Ethernet address.
    CHECK_EQ(choose_endpoint({}, arp, ETH_MAC, false, m).address, ETH);
    CHECK_EQ(m.learned, ETH);
}

TEST(endpoint_learns_ethernet_when_its_mac_appears) {
    EndpointMemory m;
    // Only Wi-Fi has been talked to: no preference known yet, the first answer.
    auto wifi_only = arp_with({{WIFI, WIFI_MAC}});
    auto c = choose_endpoint({WIFI}, wifi_only, ETH_MAC, false, m);
    CHECK_EQ(c.address, WIFI);
    CHECK_EQ(c.reason, "resolved");
    // The name now answers .17, but Wi-Fi still answers: no flip on an equivalent answer...
    CHECK_EQ(choose_endpoint({ETH}, wifi_only, ETH_MAC, true, m).address, WIFI);
    CHECK_EQ(choose_endpoint({ETH}, wifi_only, ETH_MAC, false, m).reason, "kept");  // complete ARP row = alive
    // ...until the preferred MAC appears (the resolver poked .17): then Ethernet, and it stays.
    auto both = arp_with({{WIFI, WIFI_MAC}, {ETH, ETH_MAC}});
    c = choose_endpoint({WIFI}, both, ETH_MAC, true, m);
    CHECK_EQ(c.address, ETH);
    CHECK_EQ(c.reason, "preferred MAC");
    CHECK_EQ(choose_endpoint({WIFI}, both, ETH_MAC, true, m).address, ETH);
}

TEST(endpoint_keeps_remembered_ethernet_when_arp_entry_expires) {
    EndpointMemory m;
    CHECK_EQ(choose_endpoint({ETH}, arp_with({{ETH, ETH_MAC}}), ETH_MAC, true, m).address, ETH);
    // The entry was flushed and mDNS points at Wi-Fi: the learned Ethernet address stays while it answers.
    auto c = choose_endpoint({WIFI}, arp_with({{WIFI, WIFI_MAC}}), ETH_MAC, true, m);
    CHECK_EQ(c.address, ETH);
    CHECK_EQ(c.reason, "remembered preferred MAC");
    CHECK_EQ(choose_endpoint({WIFI}, {}, ETH_MAC, true, m).address, ETH);
    // No /proc/net/arp (macOS, Windows) and the link silent but the name still answers .17: kept.
    CHECK_EQ(choose_endpoint({ETH}, {}, ETH_MAC, false, m).address, ETH);
    // Ethernet unplugged: .17 neither answers nor appears in the table nor among the answers: Wi-Fi.
    c = choose_endpoint({WIFI}, arp_with({{WIFI, WIFI_MAC}}), ETH_MAC, false, m);
    CHECK_EQ(c.address, WIFI);
    CHECK_EQ(c.reason, "resolved");
    CHECK_EQ(endpoint_note(c, ETH), " (resolved, was " + ETH + ")");
    CHECK_EQ(m.learned, ETH);  // still remembered: it wins again as soon as its MAC reappears
    CHECK_EQ(choose_endpoint({WIFI}, arp_with({{WIFI, WIFI_MAC}, {ETH, ETH_MAC}}), ETH_MAC, true, m).address, ETH);
}

TEST(endpoint_ignores_preferred_mac_on_another_subnet) {
    EndpointMemory m;
    // The same MAC on an unrelated network (a VPN or a stale row) is not the PC's address on this LAN.
    auto c = choose_endpoint({WIFI}, arp_with({{"10.9.0.5", ETH_MAC}}), ETH_MAC, false, m);
    CHECK_EQ(c.address, WIFI);
    // Nothing resolves and nothing is known yet: any row with the MAC is the best guess.
    EndpointMemory fresh;
    CHECK_EQ(choose_endpoint({}, arp_with({{ETH, ETH_MAC}}), ETH_MAC, false, fresh).address, ETH);
    EndpointMemory none;
    CHECK_EQ(choose_endpoint({}, {}, ETH_MAC, false, none).address, "");
}

TEST(config_prefer_mac_setting) {
    Config cfg;
    CHECK_EQ(cfg.krpc.prefer_mac, "");
    apply_toml(cfg, parse_toml("[krpc]\nprefer_mac = \"02-00-5E-10-00-01\""));
    CHECK_EQ(cfg.krpc.prefer_mac, std::string(ETH_MAC));
    bool threw = false;
    try {
        apply_toml(cfg, parse_toml("[krpc]\nprefer_mac = \"not a mac\""));
    } catch (const std::runtime_error& e) {
        threw = std::string(e.what()).find("krpc.prefer_mac") != std::string::npos;
    }
    CHECK(threw);
    // The repository's config.toml never carries a MAC (private per installation).
    Config shipped;
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/config.toml");
    std::stringstream buf;
    buf << in.rdbuf();
    apply_toml(shipped, parse_toml(buf.str()));
    CHECK_EQ(shipped.krpc.prefer_mac, "");
}

namespace {
// Every attempt fails; discovery finds an old number once. Records the address each attempt starts with.
class NameAgainProbe : public KrpcSource {
public:
    using KrpcSource::KrpcSource;
    std::vector<std::string> tried;
    void go() { run(); }

protected:
    std::unique_ptr<krpc::Client> connect() override {
        tried.push_back(address());
        if (tried.size() >= 5) request_stop();
        throw krpc::ConnectionError("timed out");
    }
    std::string discover_server() override { return tried.size() == 1 ? "192.0.2.152" : ""; }
};
}  // namespace

TEST(reconnect_resolves_the_configured_name_again_after_a_discovered_number_fails) {
    // The Mac kept "kRPC at 192.168.0.152:50000: timed out" for hours after the LAN moved (2026-11-18).
    KrpcSource::Options o;
    o.address = "gaming-pc.invalid";
    o.retry_seconds = 0.01;
    NameAgainProbe probe(o);
    probe.go();
    CHECK((probe.tried == std::vector<std::string>{"gaming-pc.invalid", "192.0.2.152", "gaming-pc.invalid",
                                                   "gaming-pc.invalid", "gaming-pc.invalid"}));
    CHECK_EQ(probe.address(), "gaming-pc.invalid");
}

TEST(endpoint_follows_a_name_whose_address_changes_between_reconnects) {
    // The LAN moved: the old address neither answers nor is among the answers any more.
    for (const char* mac : {"", ETH_MAC}) {
        EndpointMemory m;
        CHECK_EQ(choose_endpoint({"192.168.0.152"}, {}, mac, true, m).address, "192.168.0.152");
        CHECK_EQ(choose_endpoint({"192.168.0.152"}, {}, mac, false, m).address, "192.168.0.152");
        CHECK_EQ(choose_endpoint({ETH}, {}, mac, false, m).address, ETH);
    }
}

TEST(touch_finger_maps_to_window_pixels) {
    using P = std::pair<int, int>;
    CHECK(finger_to_window(0.f, 0.f, 1920, 1080) == P(0, 0));
    CHECK(finger_to_window(.5f, .5f, 1920, 1080) == P(960, 540));
    CHECK(finger_to_window(1.f, 1.f, 1920, 1080) == P(1919, 1079));  // the far edge stays on screen
    CHECK(finger_to_window(-.2f, 1.7f, 800, 480) == P(0, 479));       // out of range: clamped
    CHECK(finger_to_window(.25f, .75f, 0, 0) == P(0, 0));              // no window size yet
}

TEST(touch_primary_finger_drives_the_pointer_once) {
    using Ph = TouchPointer::Phase;
    TouchPointer t;
    CHECK(!t.screen_known());
    CHECK(!t.ignore_mouse(true));  // no touch screen yet: a pen's or another source's touch-mouse still clicks
    // A macOS trackpad (indirect) never drives the pointer: its mouse events are real ones.
    CHECK(t.finger(Ph::Down, 1, 0, TouchKind::IndirectRelative) == PointerAct::None);
    CHECK(!t.screen_known());
    // A touch screen tap: down, move, up.
    CHECK(t.finger(Ph::Down, 7, 3, TouchKind::Direct) == PointerAct::Down);
    CHECK(t.active() && t.screen_known());
    CHECK(t.ignore_mouse(true));    // the platform's mouse twin of that tap is dropped
    CHECK(!t.ignore_mouse(false));  // a real mouse still works
    CHECK(t.finger(Ph::Motion, 7, 3, TouchKind::Direct) == PointerAct::Move);
    // A second finger (pinch) neither presses nor moves nor releases.
    CHECK(t.finger(Ph::Down, 7, 4, TouchKind::Direct) == PointerAct::None);
    CHECK(t.finger(Ph::Motion, 7, 4, TouchKind::Direct) == PointerAct::None);
    CHECK(t.finger(Ph::Up, 7, 4, TouchKind::Direct) == PointerAct::None);
    CHECK(t.active());
    CHECK(t.finger(Ph::Up, 7, 3, TouchKind::Direct) == PointerAct::Up);
    CHECK(!t.active());
    CHECK(t.finger(Ph::Motion, 7, 3, TouchKind::Direct) == PointerAct::None);  // lifted
    // The same finger id on another panel is another finger.
    CHECK(t.finger(Ph::Down, 8, 3, TouchKind::Direct) == PointerAct::Down);
    CHECK(t.finger(Ph::Up, 7, 3, TouchKind::Direct) == PointerAct::None);
    t.reset();  // focus lost: the next touch presses again
    CHECK(t.finger(Ph::Down, 7, 5, TouchKind::Direct) == PointerAct::Down);
}

// Two displays (docs/hmi.rst "Two displays"): the touch panel reports fingers in its own landscape pixels; the
// picture is turned 90 or 270 degrees clockwise onto it, so the finger turns the same way back.
TEST(touch_finger_on_a_panel_turned_90_degrees_maps_to_the_portrait_canvas) {
    using P = std::pair<int, int>;
    CHECK(rotated_size(1920, 1080, 90) == P(1080, 1920));
    CHECK(rotated_size(1920, 1080, 270) == P(1080, 1920));
    CHECK(rotated_size(1920, 1080, 0) == P(1920, 1080));
    // 90: the canvas's top-left corner shows at the panel's top-right corner, its bottom-left at the top-left.
    CHECK(finger_to_canvas(1.f, 0.f, 1920, 1080, 90) == P(0, 0));
    CHECK(finger_to_canvas(0.f, 0.f, 1920, 1080, 90) == P(0, 1919));
    CHECK(finger_to_canvas(1.f, 1.f, 1920, 1080, 90) == P(1079, 0));
    CHECK(finger_to_canvas(0.f, 1.f, 1920, 1080, 90) == P(1079, 1919));
    CHECK(finger_to_canvas(.5f, .5f, 1920, 1080, 90) == P(540, 960));
    // A tap near the panel's left edge, a quarter down: the bottom of the portrait canvas, a quarter across.
    CHECK(finger_to_canvas(.05f, .25f, 1920, 1080, 90) == P(270, 1824));
    // Out of range and NaN are clamped like finger_to_window.
    CHECK(finger_to_canvas(2.f, -1.f, 1920, 1080, 90) == P(0, 0));
    CHECK(finger_to_canvas(std::nanf(""), 0.f, 1920, 1080, 90) == P(0, 1919));
    // 0: the plain window mapping.
    CHECK(finger_to_canvas(.5f, .25f, 1920, 1080, 0) == P(960, 270));
}

TEST(touch_finger_on_a_panel_turned_270_degrees_maps_to_the_portrait_canvas) {
    using P = std::pair<int, int>;
    // 270 (counter-clockwise): the canvas's top-left corner shows at the panel's bottom-left corner.
    CHECK(finger_to_canvas(0.f, 1.f, 1920, 1080, 270) == P(0, 0));
    CHECK(finger_to_canvas(0.f, 0.f, 1920, 1080, 270) == P(1079, 0));
    CHECK(finger_to_canvas(1.f, 1.f, 1920, 1080, 270) == P(0, 1919));
    CHECK(finger_to_canvas(1.f, 0.f, 1920, 1080, 270) == P(1079, 1919));
    CHECK(finger_to_canvas(.05f, .25f, 1920, 1080, 270) == P(810, 96));
    // Both mappings invert each other on every corner and an inner point, for both rotations.
    for (int rot : {0, 90, 270}) {
        for (const Point2 c : {Point2{0, 0}, Point2{1080, 0}, Point2{0, 1920}, Point2{333, 1234}}) {
            const Point2 p = canvas_to_panel(c.first, c.second, 1920, 1080, rot);
            const Point2 back = panel_to_canvas(p.first, p.second, 1920, 1080, rot);
            if (rot == 0) continue;  // a landscape canvas: the portrait corners are off it
            CHECK(std::fabs(back.first - c.first) < 1e-9 && std::fabs(back.second - c.second) < 1e-9);
            CHECK(p.first >= 0 && p.first <= 1920 && p.second >= 0 && p.second <= 1080);
        }
    }
    CHECK(valid_rotation(0) && valid_rotation(90) && valid_rotation(270));
    CHECK(!valid_rotation(180) && !valid_rotation(45) && !valid_rotation(-90));
}

TEST(dual_screen_rotated_copy_lands_where_the_canvas_rectangle_is_on_the_panel) {
    // SDL_RenderCopyEx turns the unrotated destination about its centre: that centre must be the canvas rectangle's
    // centre on the panel, and the size stays the canvas rectangle's.
    const RotatedRect full = panel_dest(Box{0, 0, 1080, 1920}, 1920, 1080, 90);
    CHECK(full.x == 420 && full.y == -420 && full.w == 1080 && full.h == 1920);
    // The strip (bottom 160 px of the portrait canvas) lands along the panel's left edge with 90, the right with 270.
    const RotatedRect s90 = panel_dest(Box{0, 1760, 1080, 160}, 1920, 1080, 90);
    CHECK(std::fabs(s90.x + s90.w / 2 - 80) < 1e-9 && std::fabs(s90.y + s90.h / 2 - 540) < 1e-9);
    const RotatedRect s270 = panel_dest(Box{0, 1760, 1080, 160}, 1920, 1080, 270);
    CHECK(std::fabs(s270.x + s270.w / 2 - 1840) < 1e-9 && std::fabs(s270.y + s270.h / 2 - 540) < 1e-9);
    const RotatedRect s0 = panel_dest(Box{10, 20, 30, 40}, 1920, 1080, 0);
    CHECK(s0.x == 10 && s0.y == 20 && s0.w == 30 && s0.h == 40);
}

TEST(dual_screen_layouts_fit_the_landscape_scene_and_the_strip) {
    // The touch screen: 1080 x 1920 portrait, a 160 px strip at the bottom, the 16:9 scene centred above it.
    const ScreenLayout t = screen_layout(1920, 1080, 90, 1.0, true);
    CHECK(t.w == 1080 && t.h == 1920);
    CHECK(t.strip == (Box{0, 1760, 1080, 160}));
    CHECK(t.scene.w == 1080 && t.scene.h == 608 && t.scene.x == 0);
    CHECK(t.scene.y + t.scene.h <= t.strip.y && t.scene.y == (1760 - 608) / 2);
    CHECK(t.picker == (Box{0, 0, 1080, 1760}));
    CHECK(t.scene_px_w == 1080 && t.scene_px_h == 608);
    // The main screen: 1680 x 2520, no strip, the 3:2 scene centred; render scale 0.75 draws fewer pixels.
    const ScreenLayout m = screen_layout(2520, 1680, 270, .75, false);
    CHECK(m.w == 1680 && m.h == 2520 && m.strip.w == 0);
    CHECK(m.scene == (Box{0, 700, 1680, 1120}));
    CHECK(m.scene_px_w == 1260 && m.scene_px_h == 840);
    // A landscape canvas (rotation 0, desktop window): the scene fills the height above the strip, centred across.
    const ScreenLayout l = screen_layout(1600, 900, 0, 1.0, true);
    CHECK(l.scene.y == 0 && l.scene.h == 900 - strip_height(1600, 900) && l.scene.x > 0);
    CHECK(strip_height(1080, 1920) == 160 && strip_height(540, 960) == 150);
}

TEST(dual_screen_scene_lists_step_within_their_own_scenes) {
    std::vector<std::string> unknown;
    const auto touch = parse_scene_list(" MechJeb , cockpit,nope", &unknown);
    CHECK(touch == (std::vector<FlightScene>{FlightScene::Cockpit, FlightScene::MechJeb}));
    CHECK(unknown == std::vector<std::string>{"nope"});
    const auto main = scenes_except(touch);
    CHECK_EQ(int(main.size()), FLIGHT_SCENES - 2);
    CHECK(!has_scene(main, FlightScene::Cockpit) && has_scene(main, FlightScene::Glance) && has_scene(main, FlightScene::Map));
    CHECK(main.front() == FlightScene::Instruments && main[1] == FlightScene::Cameras && main[2] == FlightScene::Orbit);
    CHECK(step_in(main, FlightScene::Cameras, 1) == FlightScene::Orbit);   // skips COCKPIT and MECHJEB
    CHECK(step_in(main, FlightScene::Instruments, -1) == main.back());    // wraps
    CHECK(step_in(main, FlightScene::Cockpit, 1) == FlightScene::Instruments);  // not listed: the first
    CHECK(step_in(touch, FlightScene::MechJeb, 1) == FlightScene::Cockpit);
    CHECK(first_scene(main, FlightScene::Orbit) == FlightScene::Orbit);
    CHECK(first_scene(main, FlightScene::Cockpit) == FlightScene::Instruments);
    CHECK(first_scene({}, FlightScene::Orbit) == FlightScene::Instruments);
}

TEST(dual_screen_control_strip_buttons_and_picker) {
    const ScreenLayout t = screen_layout(1920, 1080, 90, 1.0, true);
    const auto main = scenes_except({FlightScene::Cockpit, FlightScene::MechJeb});
    ControlStrip strip;
    strip.layout(t.strip, t.picker, main);
    using B = ControlStrip::Button;
    using A = ControlStrip::Action;
    // Every button is at least 90 px both ways (about 12 mm on the 15.6 in panel), inside the strip, not overlapping.
    for (int i = 0; i < ControlStrip::BUTTONS; ++i) {
        const Box b = strip.button(static_cast<B>(i));
        CHECK(b.w >= 90 && b.h >= 90);
        CHECK(b.x >= 0 && b.x + b.w <= 1080 && b.y >= t.strip.y && b.y + b.h <= 1920);
        if (i > 0) CHECK(strip.button(static_cast<B>(i - 1)).x + strip.button(static_cast<B>(i - 1)).w <= b.x);
    }
    auto at = [&](B b) {
        const Box r = strip.button(b);
        return strip.hit(r.x + r.w / 2, r.y + r.h / 2);
    };
    CHECK(at(B::Prev)->kind == A::Prev && at(B::Next)->kind == A::Next && at(B::Name)->kind == A::OpenPicker);
    CHECK(at(B::Cockpit)->kind == A::Touch && at(B::Cockpit)->scene == FlightScene::Cockpit);
    CHECK(at(B::MechJeb)->kind == A::Touch && at(B::MechJeb)->scene == FlightScene::MechJeb);
    CHECK(!strip.hit(540, 800));                              // the scene: not the strip's
    CHECK(strip.hit(2, t.strip.y + 2)->kind == A::None);       // the strip's margin: taken, does nothing
    // The picker: one row per main scene, at least 90 px tall, just above the strip; a row picks, anything else closes.
    strip.set_picker_open(true);
    CHECK_EQ(int(strip.rows().size()), int(main.size()));
    for (const Box& r : strip.rows()) CHECK(r.h >= 90 && r.y >= 0 && r.y + r.h <= t.strip.y);
    CHECK(strip.rows().back().y + strip.rows().back().h == t.strip.y);
    const Box orbit = strip.rows()[2];
    const auto pick = strip.hit(orbit.x + 5, orbit.y + orbit.h / 2);
    CHECK(pick->kind == A::Pick && pick->scene == FlightScene::Orbit);
    CHECK(strip.hit(540, 10)->kind == A::ClosePicker);
    CHECK(at(B::Prev)->kind == A::ClosePicker);  // the strip waits while the picker is open
}

TEST(dual_screen_display_for_a_connector_by_order_and_size) {
    DrmConnector a{"card0", "HDMI-A-1", 35, true, {{1920, 1080}, {1280, 720}}};
    DrmConnector b{"card0", "HDMI-A-2", 44, true, {{2520, 1680}, {2560, 1600}}};
    DrmConnector wb{"card0", "Writeback-1", 61, false, {}};
    DrmConnector other{"card1", "HDMI-A-1", 10, true, {{800, 480}}};
    const auto order = connected_in_sdl_order({b, wb, other, a});
    CHECK_EQ(int(order.size()), 2);
    CHECK(order[0].name == "HDMI-A-1" && order[1].name == "HDMI-A-2");  // card0, by connector id
    std::string why;
    CHECK_EQ(pick_display("HDMI-A-1", order, {{1920, 1080}, {2520, 1680}}, &why), 0);
    CHECK_EQ(pick_display("HDMI-A-2", order, {{1920, 1080}, {2520, 1680}}, &why), 1);
    // SDL numbered them the other way round: the sizes decide.
    CHECK_EQ(pick_display("HDMI-A-1", order, {{2520, 1680}, {1920, 1080}}, &why), 1);
    CHECK(why == "preferred mode size");
    CHECK_EQ(pick_display("HDMI-A-2", order, {{2520, 1680}, {1920, 1080}}, &why), 0);
    // A plain index, a missing connector, one display only.
    CHECK_EQ(pick_display("1", order, {{1920, 1080}, {2520, 1680}}), 1);
    CHECK_EQ(pick_display("3", order, {{1920, 1080}, {2520, 1680}}), -1);
    CHECK_EQ(pick_display("DSI-1", order, {{1920, 1080}, {2520, 1680}}), -1);
    CHECK_EQ(pick_display("HDMI-A-2", {a}, {{1920, 1080}}), -1);
}

TEST(dual_screen_reads_drm_connectors_from_sysfs) {
#if defined(__linux__)
    const std::string dir = check::make_temp_dir("ksphmi-drm");
    CHECK(!dir.empty());
    namespace fs = std::filesystem;
    auto connector = [&](const std::string& name, const char* status, const char* id, const char* modes) {
        fs::create_directories(dir + "/" + name);
        std::ofstream(dir + "/" + name + "/status") << status << "\n";
        if (id) std::ofstream(dir + "/" + name + "/connector_id") << id << "\n";
        std::ofstream(dir + "/" + name + "/modes") << modes;
    };
    connector("card0-HDMI-A-1", "connected", "35", "1920x1080\n1920x1080\n1280x720\n");
    connector("card0-HDMI-A-2", "connected", "44", "2520x1680\n2560x1600\n");
    connector("card0-Writeback-1", "unknown", "61", "");
    fs::create_directories(dir + "/card0");
    fs::create_directories(dir + "/renderD128");
    const auto all = read_drm_connectors(dir);
    CHECK_EQ(int(all.size()), 3);
    const auto order = connected_in_sdl_order(all);
    CHECK_EQ(int(order.size()), 2);
    CHECK(order[0].name == "HDMI-A-1" && order[0].id == 35 && order[0].modes.size() == 3);
    CHECK(order[1].modes.front() == (std::pair<int, int>{2520, 1680}));
    fs::remove_all(dir);
    CHECK(read_drm_connectors(dir).empty());  // no DRM: nothing
#endif
}

TEST(dual_screen_settings_parse_and_reject_bad_values) {
    Config cfg;
    CHECK(cfg.display.dual.mode == "auto");
    CHECK(cfg.display.dual.touch.connector == "HDMI-A-1" && cfg.display.dual.main.connector == "HDMI-A-2");
    CHECK(cfg.display.dual.touch.rotation == 90 && cfg.display.dual.main.rotation == 90);
    apply_toml(cfg, parse_toml("[display]\ndual = \"on\"\n[display.touch]\nrotation = 270\nscenes = \"cockpit\"\n"
                               "[display.main]\nconnector = \"HDMI-A-1\"\nscale = 0.75\nidle_fps = 5\nsize = \"1280x800\"\n"));
    CHECK(cfg.display.dual.mode == "on" && cfg.display.dual.touch.rotation == 270 && cfg.display.dual.touch.scenes == "cockpit");
    CHECK(cfg.display.dual.main.connector == "HDMI-A-1" && cfg.display.dual.main.scale == .75);
    CHECK(cfg.display.dual.main.idle_fps == 5 && cfg.display.dual.main.size == "1280x800");
    for (const char* bad : {"[display]\ndual = \"yes\"", "[display.touch]\nrotation = 180", "[display.main]\nscale = 2",
                            "[display.main]\nscale = 0.1", "[display.touch]\nscenes = \"cockpit,radar\"",
                            "[display.touch]\nsize = \"big\"", "[display.touch]\nidle_fps = -1"}) {
        Config c;
        bool rejected = false;
        try {
            apply_toml(c, parse_toml(bad));
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        CHECK(rejected);
    }
    CHECK(parse_size("2520x1680") == (std::pair<int, int>{2520, 1680}));
    CHECK(!parse_size("2520") && !parse_size("x1680") && !parse_size("-1x5") && !parse_size("1920x1080 "));
}

int main(int argc, char** argv) {
    log::set_quiet(true);
    return RUN_TESTS(argc, argv);
}

TEST(descent_report_parses_and_rejects_none_or_malformed) {
    // KSPHMIFlight.Descent format v1 (docs/hmi.rst "DESCENT view").
    CHECK(!parse_descent("v1 none"));
    CHECK(!parse_descent("v1 none error=boom"));
    CHECK(!parse_descent("v2 in=3 lat=1 lon=2 ground=4"));
    CHECK(!parse_descent("v1 in=3 lat=1 lon=2"));  // no ground
    const auto r = parse_descent(
        "v1 source=path in=60 lat=-1.5 lon=170.25 ground=12.5 water=1 ocean=1 biome=Crater%20Bay speed=210.5 "
        "down=80 radar=900 elevation=0 g=9.7 mass=5000 thrust=120000 range=15000 mj_in=72 mj_lat=-1.4 mj_lon=170.1 "
        "profile=0,1000,0,-1.6,170;7500,500,0,-1.55,170.1;15000,12,12,-1.5,170.25");
    CHECK(r && r->in == 60 && r->lat == -1.5 && r->lon == 170.25 && r->ground == 12.5);
    if (!r) return;
    CHECK(r->water && r->ocean && r->biome == "Crater Bay");
    CHECK(r->speed == 210.5 && r->down == 80 && r->radar == 900 && r->thrust == 120000 && r->mj_in == 72);
    CHECK(r->profile.size() == 3 && r->profile[1].time == 30 && r->profile[2].range == 15000);
    CHECK(!parse_descent("v1 in=3 lat=1 lon=2 ground=4 profile=1,2,3"));  // a short sample: malformed
}

TEST(suicide_burn_stops_at_the_ground) {
    // 100 m/s, 2 t, 40 kN, g 10: twr 2, start at m v^2 / 2T = 250 m; v there = v sqrt(1 - 1/twr), decel T/m - g = 10.
    const auto b = suicide_burn(100, 40000, 2000, 10);
    CHECK(b && b->possible && std::fabs(b->twr - 2) < 1e-9 && std::fabs(b->height - 250) < 1e-9);
    if (b) CHECK(std::fabs(b->duration - 100 * std::sqrt(.5) / 10) < 1e-9);
    // Check the physics: fall the last 250 m from v(h), then a full burn stops exactly at the ground.
    const double vh = 100 * std::sqrt(.5);
    CHECK(std::fabs(vh * vh + 2 * 10 * 250 - 100 * 100) < 1e-6);
    CHECK(std::fabs(vh * vh / (2 * (40000 / 2000.0 - 10)) - 250) < 1e-6);
    const auto weak = suicide_burn(100, 15000, 2000, 10);
    CHECK(weak && !weak->possible && weak->twr < 1);
    CHECK(!suicide_burn(100, 1000, 0, 10));
}

TEST(descent_view_opens_only_while_coming_down) {
    Snapshot s = demo_descent(2);
    const auto d = descent(s, false);
    CHECK(d && d->terrain && d->located && d->water && !*d->water && d->biome == "Midland Craters");
    if (!d) return;
    CHECK(d->impact_in > 0 && d->profile.size() == 49 && d->profile.front().range == 0);
    CHECK(d->burn && d->burn->possible && d->burn->in && *d->burn->in > 0 && *d->burn->in < d->impact_in);
    CHECK(!d->in_atmosphere && !d->atmosphere_in);
    // On the way up (a launch, a hop before its apoapsis) the orbit view stays...
    Snapshot up = s;
    up.vertical_speed = 30;
    CHECK(!descent(up, false));
    // ...but a hover over the landing site keeps the DESCENT view open.
    up.vertical_speed = 5;
    CHECK(descent(up, true));
    // On the ground: never.
    Snapshot landed = s;
    landed.situation = "landed";
    CHECK(!descent(landed, true));
    // The plugin answered that the path clears the ground: no view, even with a periapsis under sea level.
    Snapshot clear = s;
    clear.descent.reset();
    CHECK(!descent(clear, false));
    // An older plugin (or KSP 2): the conic to sea level stands in, with the navball's thrust and mass.
    Snapshot old = s;
    old.descent.reset();
    old.descent_known = false;
    const auto c = descent(old, false);
    CHECK(c && !c->terrain && !c->located && c->profile.size() > 10 && c->impact_in > d->impact_in);
    if (c) CHECK(c->profile.back().altitude < 1 && c->impact_speed && c->burn && c->burn->possible);
    // The report's times count down between polls.
    Snapshot later = s;
    later.received = s.descent_at + 3;
    const auto l = descent(later, true);
    CHECK(l && std::fabs(l->impact_in - (d->impact_in - 3)) < 1e-6);
    // NEXT EVENTS takes the terrain impact.
    const auto events = flight_events(s);
    bool surface = false;
    for (const auto& e : events)
        if (e.label == "SURFACE") surface = std::fabs(e.seconds - d->impact_in) < 1e-6 && e.detail == "terrain, no drag";
    CHECK(surface);
}

TEST(descent_poller_reads_the_plugin_and_falls_back_on_an_older_one) {
    std::atomic<bool> missing{false};
    std::atomic<int> calls{0};
    std::string text = "v1 in=40 lat=0 lon=0 ground=100 profile=0,900,100,0,0;500,100,100,0,0.1";
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (missing) return {"", false, "No such procedure KSPHMIFlight.Descent"};
        if (proc == "Descent") return ++calls, FakeResult{pb::enc_string(text)};
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    DescentPoller poller;
    CHECK(!poller.poll(c, 0, false).known && calls == 0);  // not wanted: no call
    auto a = poller.poll(c, 1, true);
    CHECK(a.known && a.report && a.report->in == 40 && a.at == 1 && calls == 1);
    CHECK(poller.poll(c, 1.2, true).report == a.report && calls == 1);  // twice a second at most
    text = "v1 none";
    auto b = poller.poll(c, 1.6, true);
    CHECK(b.known && !b.report && calls == 2);
    missing = true;
    auto m = poller.poll(c, 2.2, true);
    CHECK(!m.known && !m.report);
    CHECK(!poller.poll(c, 10, true).known && calls == 2);  // retried only after 30 s
}

TEST(krpc_resources_list_the_six_slots_then_every_other_propellant) {
    // User, 2026-12-04: LqdMethane (and other mod propellants) never showed on the kRPC source.
    Snapshot s;
    s.systems = Systems{};
    for (const char* name : RESOURCE_NAMES) s.systems->resources.push_back({name, 0.0, 0.0});
    s.systems->resources.push_back({"LqdMethane", 40.0, 100.0});
    s.systems->resources.push_back({"Ore", 0.0, 0.0});  // no capacity: not listed
    const auto names = hmi_resource_names(s);
    CHECK_EQ(names.size(), size_t(7));
    CHECK(names.back() == "LqdMethane");
    const auto labels = hmi_resource_labels(s, RESOURCE_LABELS.data());
    CHECK(labels[1] == "LIQUID FUEL");
    CHECK(labels.back() == "LQD METHANE");
    CHECK(hmi_resource_label("LqdHydrogen") == "LQD HYDROGEN");
}

namespace {
std::string read_fixture(const std::string& name) {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/" + name);
    std::ostringstream text;
    text << in.rdbuf();
    std::string s = text.str();
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    return s;
}
}  // namespace

TEST(descent_report_v1_fixture_has_the_map_words) {
    // hmi-cpp/tests/data/descent_report_v1.txt: the plugin's sites= (TerrainFormat.Sites) and kspsim read it too.
    const auto r = parse_descent(read_fixture("descent_report_v1.txt"));
    CHECK(r.has_value());
    if (!r) return;
    CHECK(r->slope && *r->slope == 7.4 && !r->depth && r->terrain && *r->terrain == 0x1a2b3c4du);
    CHECK(r->sites.size() == 3);
    if (r->sites.size() == 3) {
        CHECK(r->sites[0].kind == "ksc" && r->sites[0].name == "KSC" && r->sites[0].lon == -74.5577);
        CHECK(r->sites[1].name == "Desert Launch Site" && r->sites[2].kind == "waypoint" && r->sites[2].name == "Site Alpha-7");
    }
    CHECK(r->mj_lat == 2.08 && r->profile.size() == 5 && r->biome == "Midland Craters");
    // Older reports (no map words) still parse; a malformed landmark is left out, never the report.
    const auto old = parse_descent("v1 in=3 lat=1 lon=2 ground=4 terrain=xyz sites=ksc:1:2;bad");
    CHECK(old && !old->terrain && old->sites.empty() && !old->slope);
}

TEST(descent_site_name_says_water_when_the_biome_map_says_land) {
    // 2026-12-04, Kerbin 1.33N 60.57E: the terrain is 79 m under the sea, KSP's coarse biome map says Grasslands.
    Descent d;
    d.water = true, d.biome = "Grasslands";
    CHECK(descent_site_name(d) == "WATER, Grasslands biome");
    d.biome = "Shores";
    CHECK(descent_site_name(d) == "Shores");
    d.biome = "";
    CHECK(descent_site_name(d) == "WATER");
    d.water = false, d.biome = "Grasslands";
    CHECK(descent_site_name(d) == "Grasslands");
    CHECK(slope_level(4) == 0 && slope_level(12) == 1 && slope_level(25) == 2);
    CHECK(descent_latlon(-1.333, 190) == "1.33\xc2\xb0S 170.00\xc2\xb0W");
}

TEST(terrain_tile_fixture_parses_as_the_plugin_wrote_it) {
    // hmi-cpp/tests/data/terrain_tile_v1.txt: written by the plugin's TerrainFormat (tools/plugin-shipreport-tests).
    const auto t = parse_terrain_tile(read_fixture("terrain_tile_v1.txt"));
    CHECK(t.has_value());
    if (!t) return;
    CHECK(t->body == "Mun" && t->level == 9 && t->x == 700 && t->y == 255 && t->size == 4 && t->sig == 0x1a2b3c4du && !t->ocean);
    CHECK(t->heights.size() == 16 && t->heights[0] == -600 && t->heights[1] == -463 && t->heights[15] == 1461);
    CHECK(t->rgb.size() == 48 && t->rgb[3] == 16 && t->rgb[4] == 56 && t->rgb[5] == 96 && t->has_color);
    CHECK(t->biomes.size() == 2 && t->biomes[0] == "Midland Craters" && t->biomes[1] == "East Crater");
    CHECK(t->biome[0] == 0 && t->biome[8] == 1 && t->biome[15] == 255);
    CHECK(!parse_terrain_tile("v1 pending") && terrain_tile_pending("v1 pending") && !parse_terrain_tile("v1 none"));
    CHECK(!parse_terrain_tile("v1 tile body=Mun level=12 x=0 y=0 size=1 heights=AAA= colors=AAAA biome=AA=="));
    CHECK(!parse_terrain_tile("v1 tile body=Mun level=0 x=2 y=0 size=1 heights=AAA= colors=AAAA biome=AA=="));
    const auto one = parse_terrain_tile("v1 tile body=Mun level=0 x=1 y=0 size=1 heights=AAA= colors=AAAA biome=/w==");
    CHECK(one && one->heights[0] == 0 && !one->has_color && one->biome[0] == 255);
    CHECK(!parse_terrain_tile("v1 tile body=Mun level=0 x=1 y=0 size=2 heights=AAA= colors=AAAA biome=/w=="));
}

TEST(terrain_windows_levels_and_tiles) {
    // A 60 km descent along the Mun's equator: the window holds the whole path, equal distances across and up.
    std::vector<DescentSample> path;
    for (int i = 0; i <= 10; ++i) path.push_back({double(i), i * 6000.0, 0, 0, 2.0, 30 + i * 1.72});
    const GeoWindow w = descent_window(path, std::nullopt, std::nullopt, 3.0, 200000);
    CHECK(w.clon - w.lon_span / 2 < 30 && w.clon + w.lon_span / 2 > 47.2 && std::fabs(w.clat - 2) < w.lat_span / 4);
    CHECK(std::fabs(w.lon_span * std::cos(2 * PI / 180) / w.lat_span - 3) < .05);
    // A short hop still shows 24 km.
    std::vector<DescentSample> hop{{0, 0, 0, 0, 0, 10}, {1, 10, 0, 0, 0, 10.0001}};
    const GeoWindow h = descent_window(hop, std::nullopt, std::nullopt, 3, 200000);
    CHECK(h.lon_span * PI / 180 * 200000 >= 24000);
    // The same window for a slightly different path (no rebuild every frame).
    path[0].lon += .01;
    CHECK(descent_window(path, std::nullopt, std::nullopt, 3.0, 200000) == w);
    const int level = terrain_level(w);
    CHECK(tile_span(level) > w.lon_span / 3 && tile_span(level) < w.lon_span);
    const auto tiles = tiles_covering(w, level);
    CHECK(!tiles.empty() && tiles.size() <= 12);
    for (const auto& id : tiles) CHECK(id.level == level && id.x >= 0 && id.x < (2 << level) && id.y >= 0 && id.y < (1 << level));
    // Across the date line the columns wrap.
    GeoWindow edge{0, 179.9, 2, 4};
    bool west = false, east = false;
    for (const auto& id : tiles_covering(edge, 5)) west |= id.x == 0, east |= id.x == (2 << 5) - 1;
    CHECK(west && east);
}

TEST(terrain_set_samples_the_finest_tiles_it_has) {
    TerrainSet set;
    set.body = "Mun";
    auto flat = [](int level, int x, int y, int16_t h, uint8_t grey) {
        TerrainTile t;
        t.body = "Mun", t.level = level, t.x = x, t.y = y, t.size = 2;
        t.heights.assign(4, h), t.rgb.assign(12, grey), t.has_color = true;
        t.biomes = {"Flats"}, t.biome.assign(4, 0);
        return std::make_shared<const TerrainTile>(t);
    };
    set.tiles[{0, 1, 0}] = flat(0, 1, 0, 100, 50);  // the eastern hemisphere, coarse
    CHECK(set.at(10, 10).has_value() && set.at(10, 10)->height == 100 && set.at(10, 10)->level == 0);
    CHECK(!set.at(10, -100).has_value());  // nothing covers the west
    CHECK(set.at(10, 10)->biome && *set.at(10, 10)->biome == "Flats");
    // A finer tile wins where all four cells around a point are inside it.
    set.tiles[{3, 9, 3}] = flat(3, 9, 3, 300, 200);  // lon 22.5..45, lat 0..22.5
    const auto fine = set.at(11.25, 33.75);
    CHECK(fine && fine->height == 300 && fine->level == 3 && fine->r == 200);
    CHECK(set.at(11.25, 33.75, 2)->level == 0);  // capped below it
    // Bilinear between cells: a tile with a slope.
    TerrainTile ramp;
    ramp.level = 0, ramp.x = 0, ramp.y = 0, ramp.size = 2;
    ramp.heights = {0, 1000, 0, 1000};  // west column 0, east column 1000 (cell centres at lon -135 and -45)
    ramp.rgb.assign(12, 0), ramp.biome.assign(4, 255);
    set.tiles[{0, 0, 0}] = std::make_shared<const TerrainTile>(ramp);
    const auto mid = set.at(0, -90);
    CHECK(mid && std::fabs(mid->height - 500) < 1e-6 && !mid->color && !mid->biome);
}

TEST(terrain_poller_fetches_caches_and_falls_back_on_an_older_plugin) {
    std::atomic<bool> missing{false};
    std::atomic<int> calls{0}, pending{2};
    std::vector<std::string> asked;
    std::mutex asked_mutex;
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (missing) return {"", false, "No such procedure KSPHMIFlight.TerrainTile"};
        if (proc != "TerrainTile" || args.size() != 4) return {"", false, "no such procedure " + proc};
        ++calls;
        const int level = pb::dec_sint32(args[1]), x = pb::dec_sint32(args[2]), y = pb::dec_sint32(args[3]);
        {
            std::lock_guard<std::mutex> lock(asked_mutex);
            asked.push_back(pb::dec_string(args[0]) + fmt::str(" %d %d %d", level, x, y));
        }
        if (pending-- > 0) return FakeResult{pb::enc_string("v1 pending")};
        TerrainTile t = demo_terrain_tile("Mun", level, x, y, 4);
        std::string text = fmt::str("v1 tile body=Mun level=%d x=%d y=%d size=4 sig=00c0ffee ocean=0 heights=", level, x, y);
        static const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        auto b64 = [&](const std::vector<uint8_t>& bytes) {
            std::string out;
            for (size_t i = 0; i < bytes.size(); i += 3) {
                const uint32_t v = uint32_t(bytes[i]) << 16 | (i + 1 < bytes.size() ? uint32_t(bytes[i + 1]) << 8 : 0) |
                                   (i + 2 < bytes.size() ? bytes[i + 2] : 0);
                out += B64[v >> 18 & 63], out += B64[v >> 12 & 63];
                out += i + 1 < bytes.size() ? B64[v >> 6 & 63] : '=';
                out += i + 2 < bytes.size() ? B64[v & 63] : '=';
            }
            return out;
        };
        std::vector<uint8_t> h;
        for (int16_t v : t.heights) h.push_back(uint8_t(v & 255)), h.push_back(uint8_t((v >> 8) & 255));
        text += b64(h) + " colors=" + b64(t.rgb) + " biomes=Midlands,Midland%20Craters,Highlands biome=" + b64(t.biome);
        return FakeResult{pb::enc_string(text)};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
#if defined(_WIN32)
    const char* tmp = std::getenv("TEMP");
#else
    const char* tmp = std::getenv("TMPDIR");
#endif
    const std::string dir = std::string(tmp && *tmp ? tmp : "/tmp") + "/ksphmi-terrain-" + std::to_string(std::random_device{}());
    auto report = std::make_shared<DescentReport>();
    for (int i = 0; i <= 4; ++i) report->profile.push_back({double(i), i * 3000.0, 0, 0, 1.0, 20 + i * .86});
    TerrainPoller poller(dir);
    // No terrain= in the report (an older plugin): no call, no tiles.
    CHECK(!poller.poll(c, 0, "Mun", report, 200000) && calls == 0);
    report->terrain = 0x00c0ffeeu;
    auto a = poller.poll(c, 1, "Mun", report, 200000);
    CHECK(a && a->tiles.empty() && calls == 2 && poller.pending == 2);  // both still being sampled
    CHECK(poller.poll(c, 1.2, "Mun", report, 200000) == a && calls == 2);  // twice a second at most
    auto b = poller.poll(c, 1.6, "Mun", report, 200000);
    CHECK(b && b->tiles.size() == 2 && calls == 4 && b->revision == 2 && b->sig == 0x00c0ffeeu);
    double t = 2;
    while (t < 20) {  // the rest arrive two per poll
        const int before = calls;
        b = poller.poll(c, t += .6, "Mun", report, 200000);
        if (calls == before) break;
    }
    const size_t all = b->tiles.size();
    CHECK(all > 2 && b->at(1, 21).has_value());
    // A fresh poller (an HMI restart) reads them from the disk cache: no calls.
    const int before = calls;
    TerrainPoller again(dir);
    std::shared_ptr<const TerrainSet> r;
    for (double k = 0; k < 6; k += .6) r = again.poll(c, k, "Mun", report, 200000);
    CHECK(r && r->tiles.size() == all && calls == before && again.disk_reads == int(all));
    // Another body starts over; a missing procedure is retried after 30 s, logged once.
    missing = true;
    auto m = again.poll(c, 10, "Minmus", report, 200000);
    CHECK(m && m->tiles.empty() && m->body == "Minmus");
    const int at_missing = calls;
    CHECK(again.poll(c, 20, "Minmus", report, 200000)->tiles.empty() && calls == at_missing);
#if !defined(_WIN32)
    std::string cmd = "rm -rf '" + dir + "'";
    CHECK(std::system(cmd.c_str()) == 0);
#endif
}

TEST(demo_descent_has_synthetic_terrain_under_its_map) {
    Snapshot s = demo_descent(3);
    CHECK(s.terrain && !s.terrain->tiles.empty() && s.descent && s.descent->terrain && s.descent->slope);
    if (!s.terrain || !s.descent) return;
    const auto g = s.terrain->at(s.descent->lat, s.descent->lon);
    CHECK(g && std::fabs(g->height - s.descent->ground) < 120 && g->biome && g->color);
}


// ================================================================================================ MAP VIEW scene
namespace {
std::string map_fixture() {
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/map_view_v1.txt", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
double gap(const Vec3& a, const Vec3& b) { return std::sqrt(dot(a - b, a - b)); }
}  // namespace

TEST(map_view_v1_parses_the_shared_fixture) {
    const std::string text = map_fixture();
    CHECK(!text.empty());
    CHECK_EQ(std::string(demo_map_text()), text);  // the demo shows exactly the fixture
    std::string why;
    auto r = parse_map_report(text, &why);
    CHECK(r.has_value());
    if (!r) return;
    CHECK_EQ(r->rev, 7u);
    CHECK_NEAR(r->ut, 1000000, 1e-9);
    CHECK_EQ(r->sun, "Kerbol");
    CHECK_EQ(r->source, "plugin");
    CHECK_EQ(r->bodies.size(), size_t(4));
    CHECK_EQ(r->vessels.size(), size_t(5));
    CHECK_EQ(r->patches.size(), size_t(4));
    CHECK_EQ(r->nodes.size(), size_t(1));
    CHECK_EQ(r->patch_colors.size(), size_t(5));
    CHECK(r->patch_colors[1] == (MapRgb{0xff, 0xa1, 0x3a}));
    CHECK(r->camera && r->camera->focus == "Kerbal X" && r->camera->kind == "vessel" && r->camera->map);
    CHECK_NEAR(r->camera->fov, 60, 1e-9);
    CHECK_EQ(r->target_kind, "vessel");
    CHECK_EQ(r->target_name, "Kerbin Station");
    const MapBody* kerbin = r->body("Kerbin");
    CHECK(kerbin && kerbin->parent == "Kerbol" && kerbin->parent_index == 0 && kerbin->atmosphere == 70000);
    CHECK(kerbin && kerbin->u0 && kerbin->u90 && kerbin->orbit && kerbin->orbit->body == "Kerbol");
    CHECK(r->bodies[0].parent.empty() && !r->bodies[0].orbit);
    const MapVessel* active = r->active();
    CHECK(active && active->name == "Kerbal X" && active->type == "ship" && active->orbit && active->orbit->body == "Kerbin");
    CHECK(r->target_vessel() && r->target_vessel()->name == "Kerbin Station");
    CHECK(r->vessels[4].fixed && !r->vessels[4].orbit && r->vessels[4].type == "flag");
    CHECK(r->patches[0].approach && !r->patches[0].end && !r->patches[0].plan);
    CHECK(r->patches[2].plan && r->patches[2].from == "encounter" && r->patches[2].to == "escape" && r->patches[2].dashed);
    CHECK_NEAR(r->nodes[0].magnitude(), 846.931, .01);
    // Propagated from the elements, every position meets the one reported at the report's UT.
    for (size_t i = 0; i < r->bodies.size(); ++i) CHECK(gap(r->body_position(int(i), r->ut), r->bodies[i].pos) < 5);
    for (const MapVessel& v : r->vessels) {
        const Vec3 rel = r->vessel_position(v, r->ut) - r->body_position(v.body, r->ut);
        CHECK(gap(rel, v.pos) < 5);
    }
    // The flight plan is continuous: each patch starts where the one before ends, in absolute positions.
    auto absolute = [&](const MapPatch& p, double ut) {
        const MapBody* b = r->body(p.orbit.body);
        return r->body_position(p.orbit.body, ut) + p.orbit.position(b->mu, ut).value_or(Vec3{});
    };
    for (size_t i = 2; i < r->patches.size(); ++i) {
        const MapPatch &a = r->patches[i - 1], &b = r->patches[i];
        CHECK(a.end && std::fabs(*a.end - b.start) < 1e-3);
        CHECK(gap(absolute(a, *a.end), absolute(b, b.start)) < 50);
    }
    // The Mun flyby's encounter sits on the Mun's sphere of influence; the flyby misses the surface.
    const MapPatch& flyby = r->patches[2];
    CHECK_NEAR(std::sqrt(dot(*flyby.orbit.position(r->body("Mun")->mu, flyby.start), *flyby.orbit.position(r->body("Mun")->mu, flyby.start))),
               r->body("Mun")->soi, 100);
    CHECK(flyby.orbit.periapsis() > r->body("Mun")->radius);
}

namespace {
/// The shared fixture after its burn (user, 2026-12-18, a Saturn V on its way to the Mun): the flight plan flown, so
/// the vessel's own patches are the Kerbin transfer up to the Mun's sphere, the Mun flyby and the Kerbin orbit after
/// the escape (3 patches, KSP's default conic patch limit), 700 s after the fixture's UT.
std::string mun_transfer_text() {
    std::istringstream in(map_fixture());
    std::string out, line;
    while (std::getline(in, line)) {
        if (line.rfind("node ", 0) == 0 || line.rfind("patch plan=0 ", 0) == 0) continue;
        if (line.rfind("v=1 ", 0) == 0) line.replace(line.find("ut=1000000"), 10, "ut=1000700");
        if (line.rfind("patch plan=1 ", 0) == 0) line.replace(0, 13, "patch plan=0 ");
        if (line.rfind("patch plan=0 i=0 ", 0) == 0) line.replace(line.find("from=maneuver"), 13, "from=initial");
        out += line + "\n";
    }
    return out;
}
}  // namespace

TEST(map_view_ghost_of_a_mun_flyby_sits_at_its_periapsis) {
    // The user, 2026-12-18, on the way to the Mun: the Pi drew the Mun's ghost at the sphere-of-influence entry,
    // thousands of km from where the flyby bends. KSP draws the ghost of a RELATIVE patch at the patch's periapsis
    // (PatchRendering.UpdatePR: cb = GetRefBodyPosRelative, UTcb = UTpe).
    auto r = parse_map_report(mun_transfer_text());
    CHECK(r.has_value());
    if (!r) return;
    CHECK_EQ(r->patches.size(), size_t(3));
    for (const MapPatch& p : r->patches) CHECK(!p.plan);
    const MapPatch &transfer = r->patches[0], &flyby = r->patches[1], &after = r->patches[2];
    CHECK(transfer.to == "encounter" && flyby.orbit.body == "Mun" && flyby.from == "encounter" && flyby.to == "escape");
    CHECK(after.orbit.body == "Kerbin" && after.from == "escape");
    const MapBody* mun = r->body("Mun");
    CHECK(mun != nullptr);
    if (!mun) return;
    // The flyby's ghost time is its periapsis, inside the patch.
    const double tpe = flyby.ghost_ut(mun->mu);
    CHECK(tpe > flyby.start && flyby.end && tpe < *flyby.end);
    const Vec3 pe = *flyby.orbit.at(0);
    CHECK(gap(*flyby.orbit.position(mun->mu, tpe), pe) < 1);
    // Drawn relative to Kerbin, the Pe sits by the ghost (at the periapsis radius); a ghost at the entry would be
    // farther than the Mun's sphere of influence from it, the Mun having moved on.
    auto ghost = [&](double ut) { return r->body_position("Mun", ut) - r->body_position("Kerbin", ut); };
    const Vec3 pe_drawn = ghost(tpe) + pe;
    CHECK_NEAR(gap(pe_drawn, ghost(tpe)), flyby.orbit.periapsis(), 1);
    CHECK(gap(pe_drawn, ghost(flyby.start)) > mun->soi);
    // A closed patch that is not FINAL keeps the periapsis before its end; FINAL or open-ended, the next one.
    const MapBody* kerbin = r->body("Kerbin");
    MapPatch closed = after;
    closed.end = after.start + 600;
    closed.to = "encounter";
    const double t_next = *closed.orbit.time_of(kerbin->mu, 0, closed.start);
    CHECK(t_next > *closed.end);
    CHECK_NEAR(closed.ghost_ut(kerbin->mu), t_next - *closed.orbit.period(kerbin->mu), 1e-3);
    CHECK_NEAR(after.ghost_ut(kerbin->mu), t_next, 1e-3);
    // No usable orbit: the start.
    MapPatch broken = flyby;
    broken.orbit.sma = 0;
    CHECK_NEAR(broken.ghost_ut(mun->mu), flyby.start, 1e-9);
}

TEST(map_report_rejects_other_versions_and_keeps_unknown_words) {
    std::string why;
    CHECK(!parse_map_report("v=2 rev=1 ut=1\n", &why) && why.find("v1") != std::string::npos);
    CHECK(!parse_map_report("", &why));
    CHECK(!parse_map_report("v=1 ut=1\nbody name=X radius=oops\n", &why) && why.find("line 2") != std::string::npos);
    auto r = parse_map_report("v=1 rev=3 ut=10 later=1\nfuture kind=1\nbody name=Sun%20X parent=- radius=5 mu=7 extra=1 pos=0,0,0 orbit=0\n");
    CHECK(r && r->bodies.size() == 1 && r->bodies[0].name == "Sun X" && r->bodies[0].radius == 5);
    CHECK(r && !r->camera && r->vessels.empty());
    double ut = 0;
    auto cam = parse_map_camera("v=1 ut=12.5\ncamera focus=Mun kind=body map=0 fov=55 pivot=1,2,3 eye=0,0,10 fwd=0,0,-1 up=0,1,0\n", &ut);
    CHECK(cam && cam->focus == "Mun" && cam->kind == "body" && !cam->map && cam->fov == 55 && cam->eye.z == 10);
    CHECK_NEAR(ut, 12.5, 1e-12);
    CHECK(!parse_map_camera("v=1 ut=12.5\ncamera=-\n"));
    CHECK(map_rgb("4dd2ff") == (MapRgb{0x4d, 0xd2, 0xff}) && map_rgb("zz") == MapRgb{});
    // fade= (OrbitRendererBase lower/upperCamVsSmaRatio, plugin 0.19.18.0): absent or malformed keeps KSP's 0.03 / 25.
    auto f = parse_map_report("v=1 rev=3 ut=10\nbody name=A parent=- radius=5 mu=7 fade=0.001,40 pos=0,0,0 orbit=0\n"
                              "body name=B parent=- radius=5 mu=7 fade=9,1 pos=0,0,0 orbit=0\n"
                              "vessel name=V type=ship situation=orbiting body=A fade=0.5,2 pos=1,0,0\n");
    CHECK(f && f->bodies.size() == 2 && f->vessels.size() == 1);
    if (f && f->bodies.size() == 2 && f->vessels.size() == 1) {
        CHECK_NEAR(f->bodies[0].fade_lower, .001, 1e-12);
        CHECK_NEAR(f->bodies[0].fade_upper, 40, 1e-12);
        CHECK_NEAR(f->bodies[1].fade_lower, .03, 1e-12);
        CHECK_NEAR(f->bodies[1].fade_upper, 25, 1e-12);
        CHECK_NEAR(f->vessels[0].fade_lower, .5, 1e-12);
    }
}

TEST(map_orbit_propagates_like_ksp_elements) {
    // A state vector, its conic and back: elliptic and hyperbolic, positions within a millimetre.
    const double mu = 3.5316e12;
    for (const Vec3 v : {Vec3{0, 2300, 150}, Vec3{0, 4200, 300}}) {
        const Vec3 r0{700000, 0, 0};
        auto o = MapOrbit::from_state("Kerbin", mu, r0, v, 500);
        CHECK(o && o->usable());
        if (!o) continue;
        CHECK(gap(*o->position(mu, 500), r0) < 1e-3);
        CHECK((o->ecc > 1) == (v.y > 3000) && o->inc > 0 && o->inc < 10);
        // Energy is kept along the conic (vis-viva), an hour later.
        const Vec3 later = *o->position(mu, 500 + 3600);
        const double r = std::sqrt(dot(later, later));
        CHECK(r > 600000);
        // The next periapsis: its UT gives the periapsis radius.
        auto when = o->time_of(mu, 0, 500);
        if (o->ecc < 1) {
            CHECK(when && *when >= 500);
            CHECK_NEAR(std::sqrt(dot(*o->position(mu, *when), *o->position(mu, *when))), o->periapsis(), 1e-3);
            auto period = o->period(mu);
            CHECK(period && gap(*o->position(mu, 500 + *period), r0) < 1e-2);
        }
    }
    MapOrbit bad;
    bad.sma = 0;
    CHECK(!bad.usable() && !bad.position(1, 1));
}

TEST(map_control_follows_the_game_and_takes_over_on_a_drag) {
    auto r = demo_map_report();
    MapControl m;
    CHECK(m.mode() == MapControl::Mode::Follow);
    const MapCamera& game = *r->camera;
    MapPose p = m.pose(*r, r->ut, &game, 0);
    CHECK(m.following());
    const MapVessel* active = r->active();
    CHECK(gap(p.pivot, r->vessel_position(*active, r->ut)) < 5);  // the pivot is the vessel KSP follows
    CHECK(gap(p.eye - p.pivot, game.eye) < 1e-6);
    // Without KSP's camera it draws its own view, still in FOLLOW mode.
    p = m.pose(*r, r->ut, nullptr, .1);
    CHECK(!m.following() && m.mode() == MapControl::Mode::Follow);
    p = m.pose(*r, r->ut, &game, .2);
    // A drag takes over from the game's view: FREE, from the same eye.
    m.drag(0, 0, 800);
    CHECK(m.mode() == MapControl::Mode::Free);
    const MapPose q = m.pose(*r, r->ut, &game, .3);
    CHECK(!m.following());
    CHECK(gap(q.eye - q.pivot, p.eye - p.pivot) < 1);
    const double yaw0 = m.yaw();
    CHECK_NEAR(yaw0, std::atan2(game.eye.y, game.eye.x), .05);  // the game's heading (smoothed a little)
    m.drag(400, 0, 800);  // half the height: a quarter turn
    CHECK_NEAR(m.yaw(), yaw0 - PI / 2, 1e-9);
    m.drag(0, 1e6, 800);
    CHECK(m.pitch() <= 1.53);
    const double d = m.distance();
    m.zoom(2);
    CHECK_NEAR(m.distance(), d / 2, 1e-6);
    m.toggle_mode();
    CHECK(m.mode() == MapControl::Mode::Follow);
    // FREE settings from the command line; focus on the body: the pivot is Kerbin's centre.
    CHECK(m.configure("free,-40,25,30000,body"));
    CHECK(m.mode() == MapControl::Mode::Free && m.focus() == MapControl::Focus::Body);
    const MapPose b = m.pose(*r, r->ut, &game, 1);
    CHECK(gap(b.pivot, r->body_position("Kerbin", r->ut)) < 1e-6);
    CHECK_NEAR(std::sqrt(dot(b.eye - b.pivot, b.eye - b.pivot)), 3e7, 1e-3);
    CHECK_NEAR((b.eye - b.pivot).z / 3e7, std::sin(25 * PI / 180), 1e-9);
    CHECK(m.configure("free"));
    CHECK(m.configure("follow") && m.mode() == MapControl::Mode::Follow);
    CHECK(!m.configure("free,x") && !m.configure("orbit") && !m.configure("free,1,2,3,moon"));
    m.next_focus();
    CHECK(m.mode() == MapControl::Mode::Free && m.focus() == MapControl::Focus::Body);
    m.next_focus();
    CHECK(m.focus() == MapControl::Focus::Target && m.focus_point(*r, r->ut).second == "Kerbin Station");
}

TEST(map_follow_outside_the_game_map_uses_ksp_map_framing) {
    // The user, 2026-12-04, on the pad: FOLLOW GAME copied the flight camera (79 m behind the rocket, no Kerbin).
    // Outside the map the plugin (0.19.16.0) sends the framing KSP's map view opens with (framing=map); an older
    // plugin's flight camera gives way to KSP's map distance (200 scaled units = 1200 km) and pitch around the vessel.
    const auto flight = parse_map_report(read_data("map_view_suborbital_v1.txt"));
    const auto pad = parse_map_report(read_data("map_view_pad_v1.txt"));
    CHECK(flight && pad && flight->camera && pad->camera);
    if (!flight || !pad || !flight->camera || !pad->camera) return;
    CHECK(!flight->camera->map && flight->camera->framing);
    CHECK(!pad->camera->map && !pad->camera->framing);
    // The user, 2026-12-05, approaching the Mun: KSP's map framing was 11.7 Mm away and the Mun a dot. In the flight
    // view FOLLOW GAME now frames the active vessel's body (the pivot), the body and the vessel's orbit filling the
    // view, from the direction KSP's map framing looks.
    MapControl m;
    MapPose p = m.pose(*flight, flight->ut, &*flight->camera, 0);
    CHECK(m.following());
    const MapVessel* fv = flight->active();
    CHECK(fv != nullptr);
    if (fv) CHECK(gap(p.pivot, flight->body_position(fv->body, flight->ut)) < 1e-6);
    const Vec3 dir = flight->camera->eye * (1 / std::sqrt(dot(flight->camera->eye, flight->camera->eye)));
    const double dist = std::sqrt(dot(p.eye - p.pivot, p.eye - p.pivot));
    CHECK(gap((p.eye - p.pivot) * (1 / dist), dir) < 1e-9);
    CHECK_NEAR(dist, map_fit_distance(*flight, "vessel", p.pivot, flight->ut, flight->camera->fov), 1e-3);
    MapControl old;
    p = old.pose(*pad, pad->ut, &*pad->camera, 0);
    CHECK(old.following());
    const Vec3 off = p.eye - p.pivot;
    CHECK_NEAR(std::sqrt(dot(off, off)), map_fit_distance(*pad, "vessel", p.pivot, pad->ut, pad->camera->fov), 1e-3);
    CHECK(std::sqrt(dot(off, off)) > 1e6);  // not the flight camera's 50 m
    CHECK_NEAR(off.z / std::sqrt(dot(off, off)), std::sin(28.6479 * PI / 180), 1e-6);
    // In KSP's map view FOLLOW GAME stays exact: the game's own eye offset.
    MapCamera in_map = *flight->camera;
    in_map.map = true;
    MapControl exact;
    p = exact.pose(*flight, flight->ut, &in_map, 0);
    CHECK(gap(p.eye - p.pivot, in_map.eye) < 1e-6);
    // From above the vessel's longitude: the vessel is on the near side of Kerbin.
    const MapVessel* v = pad->active();
    CHECK(v && v->fixed && v->situation == "prelaunch");
    if (v) {
        const Vec3 kerbin = pad->body_position("Kerbin", pad->ut), at = pad->vessel_position(*v, pad->ut);
        CHECK(dot(p.eye - kerbin, at - kerbin) > 0);
        const MapProjector P(p, 1000, 800);
        CHECK(!P.hidden_by(at, kerbin, 600000));
    }
    // A camera line without the word parses as before; MapCamera alone carries it too.
    double ut = 0;
    const auto cam = parse_map_camera("v=1 ut=5\ncamera focus=X kind=vessel map=0 framing=map fov=60 distance=200 hdg=0 "
                                      "pitch=28 pivot=0,0,0 eye=1,2,3 fwd=1,0,0 up=0,0,1\n", &ut);
    CHECK(cam && cam->framing && !cam->map && ut == 5);
}

TEST(map_body_without_a_look_and_pins_keep_the_focused_body_visible) {
    // The user, 2026-12-05: no Mun in MAP VIEW. A body without a colour map keeps a visible colour; a cluster pin
    // leaves the focused body's centre clear.
    auto lum = [](const MapRgb& c) { return .2126 * c.r + .7152 * c.g + .0722 * c.b; };
    CHECK(visible_body_color({155, 155, 155}) == (MapRgb{155, 155, 155}));  // bright enough: unchanged
    const MapRgb black = visible_body_color({0, 0, 0});
    CHECK(black == (MapRgb{150, 150, 150}));                              // unknown: a moon grey
    const uint8_t avg[3] = {160, 120, 80};
    CHECK(visible_body_color({0, 0, 0}, avg) == (MapRgb{160, 120, 80}));   // the look's average when given
    const MapRgb navy = visible_body_color({0, 0, 60});
    CHECK(lum(navy) >= 89 && navy.b > navy.r);                             // dark blue lifted, still bluish
    const MapRgb red = visible_body_color({40, 10, 10});
    CHECK(lum(red) >= 89 && red.r > red.g);
    const double u = 10;
    const Point2 centre{500, 400};
    // A pin far from the disc stays; one over the centre is lifted above the protected circle (radius 8 + 4).
    CHECK(pin_clear_of_disc({200, 400}, 60, 26, centre, 8, u, 0) == (Point2{200, 400}));
    const Point2 up = pin_clear_of_disc({500, 400}, 60, 26, centre, 8, u, 0);
    CHECK(up.first == 500 && up.second <= 400 - 12 && up.second > 400 - 20);
    // A big disc: only its centre region (4 units) is kept clear, the pin stays near its markers.
    const Point2 big = pin_clear_of_disc({500, 420}, 60, 26, centre, 300, u, 0);
    CHECK(big.second <= 400 - 44 + 1e-9 && big.second > 400 - 60);
    // No room above (the view's top edge): below the circle.
    const Point2 down = pin_clear_of_disc({500, 400}, 60, 26, centre, 8, u, 390);
    CHECK(down.second - 26 >= 400 + 12);
}

TEST(map_projector_projects_and_hides_behind_spheres) {
    MapPose pose;
    pose.eye = {0, 0, 0};
    pose.forward = {1, 0, 0};
    pose.up = {0, 0, 1};
    pose.pivot = {100, 0, 0};
    pose.fov = 90;
    const MapProjector P(pose, 200, 100);
    auto c = P.project({100, 0, 0});
    CHECK(c && std::fabs(c->first - 100) < 1e-9 && std::fabs(c->second - 50) < 1e-9);
    auto up = P.project({100, 0, 100});  // 45 degrees up: the top edge with a 90 degree vertical field
    CHECK(up && std::fabs(up->second) < 1e-9);
    auto right = P.project({100, -50, 0});  // right-handed: -y is to the right when looking along +x with z up
    CHECK(right && right->first > 100);
    CHECK(!P.project({-10, 0, 0}));
    CHECK(P.hidden_by({300, 0, 0}, {200, 0, 0}, 20));
    CHECK(!P.hidden_by({150, 0, 0}, {200, 0, 0}, 20));
    CHECK(!P.hidden_by({300, 0, 100}, {200, 0, 0}, 20));
    CHECK(!P.hidden_by({180, 0, 0}, {200, 0, 0}, 20));  // on the near surface
    CHECK_NEAR(P.sphere_radius({200, 0, 0}, 20), 50 * 20 / std::sqrt(200.0 * 200 - 400), 1e-9);
}

TEST(map_from_snapshot_is_what_krpc_gives) {
    // An older plugin: the current body, its moons, the orbit, node and target from kRPC, in the map's frame.
    Snapshot s = DemoSource().sample(0);
    MapReport r = map_from_snapshot(s);
    CHECK_EQ(r.source, "krpc");
    CHECK(!r.bodies.empty() && r.bodies[0].name == s.body && r.bodies[0].radius == s.body_radius);
    CHECK(r.active() && r.active()->orbit);
    CHECK(!r.patches.empty() && !r.patches[0].plan);
    const Vec3 k = s.orbit_state->position;
    CHECK(gap(r.active()->pos, Vec3{k.x, k.z, k.y}) < 1e-9);  // kRPC's y (north) is the map's z
    CHECK(gap(r.vessel_position(*r.active(), s.ut), Vec3{k.x, k.z, k.y}) < 1e-3);
    CHECK_EQ(r.bodies.size(), size_t(1 + s.satellites.size()));
    if (s.maneuver_orbit) CHECK(r.patches.size() == 2 && r.patches[1].plan && r.patches[1].dashed && r.nodes.size() == 1);
    Snapshot none;
    CHECK(map_from_snapshot(none).bodies.empty());
}

TEST(map_poller_reads_the_report_and_the_camera) {
    std::atomic<int> mode{0};  // 0 serve, 1 no procedure
    std::atomic<int> reports{0}, cameras{0};
    const std::string good = map_fixture();
    FakeServer server([&](const std::string& proc, const std::vector<std::string>&) -> FakeResult {
        if (mode == 1) return {"", false, "No such procedure " + proc};
        if (proc == "MapView") return ++reports, FakeResult{pb::enc_string(good)};
        if (proc == "MapCamera")
            return ++cameras, FakeResult{pb::enc_string("v=1 ut=1000001\ncamera focus=Mun kind=body map=1 fov=50 pivot=0,0,0 eye=0,0,1 fwd=0,0,-1 up=0,1,0\n")};
        return {"", false, "No such procedure"};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    MapPoller poller(.5, 5);
    Snapshot s;
    poller.poll(c, 10, s);
    CHECK(s.map && s.map->bodies.size() == 4 && s.map_problem.empty() && s.map_at == 10);
    CHECK(s.map_camera && s.map_camera->focus == "Mun" && s.map_camera_at == 10);
    const auto first = s.map;
    poller.poll(c, 10.2, s);  // within the period: the camera only
    CHECK_EQ(reports.load(), 1);
    CHECK_EQ(cameras.load(), 2);
    poller.poll(c, 10.6, s);  // the same text: the same report, still from its arrival time
    CHECK(s.map == first && s.map_at == 10 && reports == 2);
    mode = 1;
    poller.poll(c, 11.2, s);
    CHECK(s.map == first && !s.map_problem.empty());  // an older plugin: the last report stays, and why
    poller.reset();
    Snapshot after;
    poller.poll(c, 12, after);  // a reset forgets the report; the plugin still does not answer
    CHECK(!after.map && !after.map_problem.empty() && reports == 2);
}

TEST(map_keys_and_numpad_counts) {
    Keyboard kb{true};  // the HMI shortcuts on ([input] hmi_shortcuts = true)
    KeyEvent six{Key::Digit, 6, true}, seven{Key::Digit, 7, true};
    CHECK(kb.down(six, 0).map_follow);
    CHECK(kb.down(seven, 0).map_focus == 1);
    CHECK(kb.down(KeyEvent{Key::Digit, 6}, 0).commands.size() == 1);  // plain 6 stays action group 6
    auto k = parse_remote_keys("v1 steps=1 side=0 system=0 vessel=0 skin=0 skins=0 map=3 focus=2");
    CHECK(k && k->map == 3 && k->focus == 2 && !k->real);
    auto old = parse_remote_keys("v1 steps=1 side=0 system=0 vessel=0 skin=0 skins=0");
    CHECK(old && !old->map && !old->focus);
    // Numpad "." (0.19.15.0) / Ctrl+".": the VESSEL drawing's REAL mode and back; "." alone stays warp up.
    auto real = parse_remote_keys("v1 steps=1 side=0 system=0 vessel=0 skin=0 skins=0 map=0 focus=0 real=5");
    CHECK(real && real->real == 5 && !real->view);
    // Numpad Enter (0.19.17.0): the VESSEL 3D switch, as Ctrl+7 outside MAP VIEW.
    auto view = parse_remote_keys("v1 steps=1 side=0 system=0 vessel=0 skin=0 skins=0 map=0 focus=0 real=0 view=3");
    CHECK(view && view->view == 3 && view->real == 0);
    const KeyResult dot = kb.down(KeyEvent{Key::Period, -1, true}, 0);
    CHECK(dot.vessel_real == 1 && dot.commands.empty());
    kb.release_all();
    const KeyResult warp = kb.down(KeyEvent{Key::Period}, 0);
    CHECK(warp.vessel_real == 0 && warp.commands.size() == 1 && warp.commands[0].kind == Command::WarpUp);
}

// ================================================================================================ CAMERAS scene

TEST(camera_stream_v1_parses_the_shared_fixture) {
    // tests/data/camera_stream_v1.txt: written by the plugin's CameraFormat (tools/plugin-shipreport-tests), read by
    // kspsim's camera server too. List, then one frame header line, then one status line.
    const std::string text = read_data("camera_stream_v1.txt");
    const size_t frame = text.find("v1 frame ");
    CHECK(frame != std::string::npos);
    const auto list = parse_camera_list(text.substr(0, frame));
    CHECK(list.has_value());
    if (!list) return;
    CHECK_EQ(list->vessel, "Kerbal X");
    CHECK_EQ(list->cameras.size(), size_t(3));
    CHECK_EQ(list->cameras[0].id, "4100200300:dock:0");
    CHECK_EQ(list->cameras[0].name, "Docking port");
    CHECK_EQ(list->cameras[0].part, "Clamp-O-Tron Docking Port");
    CHECK_EQ(list->cameras[1].kind, "claw");
    CHECK_EQ(list->cameras[2].part, "JSI External Radial-mount Camera");
    CHECK(std::fabs(list->cameras[2].fov - 60) < 1e-9);
    CHECK_EQ(camera_kind_label("rpm"), "RPM CAMERA");
    std::istringstream rest(text.substr(frame));
    std::string head, hex, status;
    std::getline(rest, head);
    std::getline(rest, hex);
    std::getline(rest, status);
    const auto h = parse_camera_frame_header(head);
    CHECK(h.has_value());
    if (h) {
        CHECK_EQ(h->id, "4100200300:dock:0");
        CHECK(h->seq == 7 && h->w == 4 && h->h == 2 && !h->zlib && h->age_ms == 12 && h->bytes == 16);
        CHECK(std::fabs(h->render_ms - 1.25) < 1e-9);
        // The pixels: the plugin's Rgb565 of a colour bar (red, green, blue, yellow / white, grey, black, cyan), decoded
        // here exactly as the Pi does: a red / blue swap or a byte-order slip shows as the wrong colours.
        CHECK(hex.rfind("hex ", 0) == 0 && hex.size() == 4 + 32);
        std::string bytes;
        for (size_t i = 4; i + 1 < hex.size(); i += 2) bytes += char(std::stoi(hex.substr(i, 2), nullptr, 16));
        std::vector<uint32_t> px;
        CHECK(decode_camera_pixels(*h, bytes, px));
        const std::vector<uint32_t> bar = {0xffff0000u, 0xff00ff00u, 0xff0000ffu, 0xffffff00u,
                                           0xffffffffu, 0xff848284u, 0xff000000u, 0xff00ffffu};
        CHECK(px == bar);
    }
    const auto st = parse_camera_status(status);
    CHECK(st && st->state == "paused" && st->reason == "not in flight");
    // Rejected: another version, a count that does not match, odd sizes and formats.
    CHECK(!parse_camera_list("v2 cameras=0 vessel=x\n"));
    CHECK(!parse_camera_list("v1 cameras=2 vessel=x\ncam id=a kind=dock\n"));
    CHECK(parse_camera_list("v1 cameras=0 vessel=\n")->cameras.empty());
    CHECK(!parse_camera_frame_header("v1 frame id=a seq=1 w=4 h=2 fmt=jpeg bytes=16"));
    CHECK(!parse_camera_frame_header("v1 frame id=a seq=1 w=0 h=2 fmt=rgb565 bytes=16"));
    CHECK_EQ(camera_request("4100200300:dock:0", 8, 640, 360, true), "v1 want id=4100200300%3Adock%3A0 fps=8 w=640 h=360 z=1\n");
}

TEST(camera_pixels_decode_rgb565_and_zlib) {
    const std::vector<uint32_t> argb = {0xffff0000u, 0xff00ff00u, 0xff0000ffu, 0xffffffffu};
    const std::string raw = encode_rgb565(argb);
    CHECK_EQ(raw.size(), size_t(8));
    CHECK((unsigned char)raw[0] == 0x00 && (unsigned char)raw[1] == 0xf8);  // red, little-endian
    CameraFrameHeader h;
    h.w = 2, h.h = 2, h.bytes = raw.size();
    std::vector<uint32_t> out;
    CHECK(decode_camera_pixels(h, raw, out));
    CHECK(out == argb);  // the pure colours survive 5-6-5 exactly
    std::string why;
    h.bytes = 6;
    CHECK(!decode_camera_pixels(h, raw.substr(0, 6), out, &why) && !why.empty());
#ifdef KSPHMI_HAVE_ZLIB
    const std::vector<uint32_t> picture = synthetic_camera_frame(64, 36, "dock", 3.0);
    const std::string plain = encode_rgb565(picture);
    std::string packed(compressBound(uLong(plain.size())), '\0');
    uLongf n = uLongf(packed.size());
    CHECK(compress2(reinterpret_cast<Bytef*>(&packed[0]), &n, reinterpret_cast<const Bytef*>(plain.data()), uLong(plain.size()), 1) == Z_OK);
    packed.resize(n);
    CameraFrameHeader z;
    z.w = 64, z.h = 36, z.zlib = true, z.bytes = packed.size();
    std::vector<uint32_t> back;
    CHECK(decode_camera_pixels(z, packed, back));
    CameraFrameHeader p;
    p.w = 64, p.h = 36, p.bytes = plain.size();
    std::vector<uint32_t> direct;
    CHECK(decode_camera_pixels(p, plain, direct) && back == direct);
    packed[packed.size() / 2] ^= 0x55;
    CHECK(!decode_camera_pixels(z, packed, back, &why));
#endif
}

TEST(camera_selection_keeps_the_camera_by_id) {
    CameraList list;
    list.cameras = {{"a", "dock", "A", "", 60}, {"b", "claw", "B", "", 60}, {"c", "rpm", "C", "", 60}};
    CameraSelection sel;
    CHECK_EQ(sel.apply(list), 0);
    CHECK_EQ(sel.step(list, 1), 1);
    CHECK_EQ(sel.step(list, -2), 2);  // wraps
    CHECK_EQ(sel.step(list, 4), 0);
    CHECK_EQ(sel.pick(list, 2), 2);
    list.cameras.erase(list.cameras.begin());  // a part lost: "c" moves up, still chosen
    CHECK_EQ(sel.apply(list), 1);
    list.cameras.pop_back();  // the chosen camera gone: the first one
    CHECK_EQ(sel.apply(list), 0);
    CHECK_EQ(sel.id(), "b");
    CHECK_EQ(sel.step(CameraList{}, 1), -1);
}

TEST(demo_camera_feed_frames_only_while_active) {
    DemoCameraFeed feed(3, 160, 90);
    auto s = feed.latest();
    CHECK(s->listed && s->list.cameras.size() == 3 && s->selected == 0 && !s->frame);  // not shown: no frame made
    feed.set_active(true);
    s = feed.latest();
    CHECK(s->frame && s->frame->w == 160 && s->frame->pixels.size() == size_t(160 * 90));
    feed.step(-1);
    CHECK_EQ(feed.latest()->current()->kind, "rpm");
    DemoCameraFeed none(0);
    none.set_active(true);
    CHECK(none.latest()->list.cameras.empty() && !none.latest()->frame && none.latest()->selected == -1);
}

#if !defined(_WIN32)
TEST(tcp_camera_feed_streams_from_the_channel_and_stops_when_hidden) {
    // A one-shot stand-in for the plugin: list, a frame for the camera asked for, and the HMI's "v1 stop" when the
    // scene is left. The HMI only connects while active.
    net::socket_t lfd = net::open_socket(SOCK_STREAM);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(lfd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    listen(lfd, 2);
    socklen_t len = sizeof a;
    getsockname(lfd, reinterpret_cast<sockaddr*>(&a), &len);
    const int port = ntohs(a.sin_port);
    std::atomic<bool> got_stop{false}, accepted{false};
    std::mutex asked_mutex;
    std::string asked;  ///< every want line (asked_mutex)
    std::thread server([&] {
        net::socket_t c = ::accept(lfd, nullptr, nullptr);
        if (c < 0) return;
        accepted = true;
        auto send_all = [&](const std::string& m) { net::send_some(c, m.data(), m.size()); };
        send_all(camera_message('L', read_data("camera_stream_v1.txt").substr(0, read_data("camera_stream_v1.txt").find("v1 frame "))));
        std::string in;
        char buf[512];
        while (true) {
            const long n = net::recv_some(c, buf, sizeof buf);
            if (n <= 0) break;
            in.append(buf, size_t(n));
            size_t eol;
            while ((eol = in.find('\n')) != std::string::npos) {
                const std::string line = in.substr(0, eol);
                in.erase(0, eol + 1);
                if (line.rfind("v1 want ", 0) == 0) {
                    {
                        std::lock_guard<std::mutex> lock(asked_mutex);
                        asked += line + "\n";
                    }
                    const std::string px = encode_rgb565(synthetic_camera_frame(32, 18, "claw", 1));
                    send_all(camera_message('F', "v1 frame id=4100200301%3Aclaw%3A0 seq=5 w=32 h=18 fmt=rgb565 render=2.50 age=4 bytes=" +
                                                     std::to_string(px.size()) + "\n" + px));
                } else if (line == "v1 stop") {
                    got_stop = true;
                }
            }
        }
        net::close_socket(c);
    });
    CameraFeedOptions o;
    o.port = port, o.width = 32, o.height = 18, o.retry_seconds = 0.2;
    {
        TcpCameraFeed feed([] { return std::string("127.0.0.1"); }, o);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(!accepted);  // hidden: no connection
        feed.set_active(true);
        double end = monotonic() + 5;
        while (monotonic() < end && !(feed.latest()->listed)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(feed.latest()->listed && feed.latest()->list.cameras.size() == 3);
        feed.step(1);  // the claw
        auto asked_for_claw = [&] {
            std::lock_guard<std::mutex> lock(asked_mutex);
            return asked.find("id=4100200301%3Aclaw%3A0 fps=8 w=32 h=18") != std::string::npos;
        };
        end = monotonic() + 5;
        while (monotonic() < end && !(feed.latest()->frame && asked_for_claw())) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const auto s = feed.latest();
        CHECK(s->frame && s->frame->id == "4100200301:claw:0" && s->frame->w == 32 && s->frame->seq == 5);
        CHECK(s->link == CameraFeedState::Link::Linked && s->current() && s->current()->kind == "claw");
        CHECK(asked_for_claw());
        feed.set_active(false);
        end = monotonic() + 5;
        while (monotonic() < end && !got_stop) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(got_stop);
    }
    server.join();
    net::close_socket(lfd);
}

TEST(tcp_camera_feed_backs_off_when_the_plugin_closes_at_once) {
    // 0.19.26.0's plugin kept one client and closed the other: the Pi and the Mac reconnected every 3 s and kicked each
    // other out. A connection that ends at once (or "too many camera clients") now backs off, doubling.
    net::socket_t lfd = net::open_socket(SOCK_STREAM);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(lfd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    listen(lfd, 8);
    socklen_t len = sizeof a;
    getsockname(lfd, reinterpret_cast<sockaddr*>(&a), &len);
    std::atomic<int> accepts{0};
    std::atomic<bool> done{false};
    std::thread server([&] {
        while (!done) {
            if (net::wait(lfd, false, 50) <= 0) continue;
            net::socket_t c = ::accept(lfd, nullptr, nullptr);
            if (c < 0) continue;
            ++accepts;
            const std::string no = camera_message('S', "v1 status paused reason=too%20many%20camera%20clients%20(4)");
            net::send_some(c, no.data(), no.size());
            net::close_socket(c);
        }
    });
    CameraFeedOptions o;
    o.port = ntohs(a.sin_port), o.retry_seconds = 0.1, o.max_retry_seconds = 0.8;
    {
        TcpCameraFeed feed([] { return std::string("127.0.0.1"); }, o);
        feed.set_active(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        // Without back-off: one try every 0.1 s (~25). With it: 0.1, 0.2, 0.4, 0.8, 0.8 ... (~6).
        CHECK(accepts >= 3 && accepts <= 9);
        CHECK(feed.latest()->problem.find("too many camera clients") != std::string::npos);
    }
    done = true;
    server.join();
    net::close_socket(lfd);
}

TEST(tcp_camera_feed_reports_a_refused_channel) {
    net::socket_t lfd = net::open_socket(SOCK_STREAM);  // a free port nobody listens on
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(lfd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t len = sizeof a;
    getsockname(lfd, reinterpret_cast<sockaddr*>(&a), &len);
    CameraFeedOptions o;
    o.port = ntohs(a.sin_port), o.retry_seconds = 0.2;
    TcpCameraFeed feed([] { return std::string("127.0.0.1"); }, o);
    feed.set_active(true);
    const double end = monotonic() + 5;
    while (monotonic() < end && feed.latest()->link != CameraFeedState::Link::Unreachable)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(feed.latest()->link == CameraFeedState::Link::Unreachable && !feed.latest()->problem.empty());
    net::close_socket(lfd);
}
#endif

// ------------------------------------------------------------------------------------------------ game art (0.19.23.0)
TEST(game_art_fixture_parses_and_decodes_the_synthetic_atlases) {
    // The shared fixture: KSPHMIBodies.GameArt's description and one GameArtPart per atlas, SYNTHETIC atlases drawn by
    // tools/gameart/synthetic_atlas.py (never the game's art). The plugin's format test reads the same file.
#ifdef KSPHMI_HAVE_ZLIB
    std::string why;
    const auto art = load_game_art_file(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/game_art_v1.txt", &why);
    CHECK(art != nullptr);
    if (!art) return;
    CHECK(art->atlases.size() == 3 && art->atlases.count("OrbitIcons") && art->atlases.count("navBall_vectors"));
    CHECK(art->atlases.at("OrbitIcons")->info.cell_w == 32 && art->atlases.at("OrbitIcons")->info.width == 256);
    const GameSprite* ship = art->find("map.vessel.ship");
    CHECK(ship && ship->index == 20 && ship->w == 32 && !ship->coloured);  // white: KSP tints it at runtime
    const GameSprite* pro = art->find("navball.prograde");
    CHECK(pro && pro->coloured && pro->w == 64);  // the NavBall markers carry their colours
    CHECK(art->find("map.ap") && art->find("map.ap")->index == 2 && art->find("map.launch_site"));
    CHECK(art->find("waypoint.marker") && !art->find("no.such.icon"));
    CHECK(game_art_vessel_key("space_object") == "map.vessel.space_object" && game_art_vessel_key("") == "map.vessel.unknown");
    // A wrong hash drops the atlas; no atlas at all: no art.
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/game_art_v1.txt");
    std::string description, line;
    while (std::getline(in, line))
        if (line.rfind("v1 ", 0) != 0 || line == "v1 gameart") description += line + "\n";
    CHECK(!make_game_art(description, {}, &why) && !why.empty());
    CHECK(!parse_game_art("v2 gameart\n") && parse_game_art("v1 gameart\n").has_value());
    CHECK(!parse_game_art("v1 gameart\nsprite k a 0 0 0 4 1 ffffffff -\n"));  // zero width
    CHECK(!parse_game_art_part("") && !parse_game_art_part("v1 abc 10 10 AAAA"));
#endif
}

TEST(game_art_with_sizes_out_of_range_is_refused) {
    const std::string head = "v1 gameart\n";
    CHECK(parse_game_art(head + "sprite k a 1 0 4 4 1 ffffffff -\n").has_value());
    CHECK(!parse_game_art(head + "sprite k a 1 0 2147483647 4 1 ffffffff -\n"));  // x + w overflowed int
    CHECK(!parse_game_art(head + "sprite k a 1 0 4294967300 4 1 ffffffff -\n"));
    CHECK(parse_game_art(head + "atlas a 256 256 0a1b2c3d 5000 32 32 -\n").has_value());
    CHECK(!parse_game_art(head + "atlas a 256 256 0a1b2c3d 99999999999 32 32 -\n"));  // a download without end
}

TEST(game_art_poller_downloads_once_then_reads_the_disk_cache) {
#ifdef KSPHMI_HAVE_ZLIB
    std::ifstream in(std::string(KSPHMI_SOURCE_DIR) + "/tests/data/game_art_v1.txt");
    std::string description, line;
    std::vector<std::string> parts;
    while (std::getline(in, line)) {
        if (line.rfind("v1 ", 0) == 0 && line != "v1 gameart") parts.push_back(line);
        else description += line + "\n";
    }
    const auto list = parse_game_art(description);
    CHECK(list.has_value());
    if (!list) return;
    std::map<std::string, std::vector<uint8_t>> pngs;
    for (const std::string& p : parts) {
        const auto part = parse_game_art_part(p);
        for (const auto& [name, info] : list->atlases)
            if (part && info.hash == part->hash) pngs[name] = part->bytes;
    }
    std::atomic<int> lists{0}, part_calls{0};
    std::atomic<bool> missing{false};
    FakeServer server([&](const std::string& proc, const std::vector<std::string>& args) -> FakeResult {
        if (missing) return {"", false, "No such procedure KSPHMIBodies.GameArt"};
        if (proc == "GameArt") return ++lists, FakeResult{pb::enc_string(description)};
        if (proc == "GameArtPart") {  // 1000 bytes per part: several polls per atlas
            ++part_calls;
            const std::string name = pb::dec_string(args.at(0)), h = pb::dec_string(args.at(1));
            const size_t offset = size_t(pb::dec_sint32(args.at(2)));
            const auto it = pngs.find(name);
            if (it == pngs.end() || offset >= it->second.size()) return {pb::enc_string("")};
            const auto& png = it->second;
            const size_t n = std::min<size_t>(1000, png.size() - offset);
            return {pb::enc_string("v1 " + h + " " + std::to_string(png.size()) + " " + std::to_string(offset) + " " +
                                   base64(std::vector<uint8_t>(png.begin() + long(offset), png.begin() + long(offset + n))))};
        }
        return {"", false, "no such procedure " + proc};
    });
    krpc::Client::Options o;
    o.address = "127.0.0.1";
    o.rpc_port = server.rpc_port;
    o.stream_port = server.stream_port;
    krpc::Client c(o);
    const std::string dir = check::make_temp_dir("ksphmi-gameart");
    GameArtPoller poller(dir);
    std::shared_ptr<const GameArt> art;
    for (int i = 0; i < 40 && !art; ++i) art = poller.poll(c, 100 + i);
    CHECK(art && art->atlases.size() == 3 && art->find("navball.level"));
    CHECK(part_calls >= 3);
    const int fetched = part_calls;
    CHECK(poller.poll(c, 200) == art && part_calls == fetched);  // same description: nothing fetched again
    // A restart: the art comes from the disk cache at once, and the game is only asked for the description.
    missing = true;
    GameArtPoller again(dir);
    const auto cached = again.poll(c, 1);
    CHECK(cached && cached->id == art->id && part_calls == fetched);
    CHECK(again.poll(c, 100) == cached);  // an older plugin keeps the cached art
#endif
}

TEST(map_report_reads_the_launch_sites_and_waypoints) {
    // Plugin 0.19.23.0: KSP's map markers on bodies (FinePrint waypoints: launch sites, runway, KSC, contracts).
    const auto r = demo_map_report();
    CHECK(r && r->sites.size() == 5);
    if (!r || r->sites.size() != 5) return;
    CHECK(r->sites[0].kind == "launch_site" && r->sites[0].icon == "launchsite" && r->sites[0].name == "Launch Pad");
    CHECK(r->sites[3].name == "Desert Launch Site" && !r->sites[3].shown);
    CHECK(r->sites[4].kind == "waypoint" && r->sites[4].icon == "dish" && r->sites[4].color == (MapRgb{0xf0, 0x8a, 0x24}));
    // On Kerbin's surface (radius + altitude from its centre) at the report's time.
    const auto p = r->site_position(r->sites[0], r->ut);
    CHECK(p.has_value());
    if (p) {
        const Vec3 d = *p - r->body_position("Kerbin", r->ut);
        CHECK(std::fabs(std::sqrt(dot(d, d)) - 600068.2) < 1);
    }
    MapSite nowhere = r->sites[0];
    nowhere.body = "Eeloo";
    CHECK(!r->site_position(nowhere, r->ut));
}


// ================================================================================================ DOCKING scene
namespace {

Quat axis_angle(const Vec3& axis, double degrees) {
    const double h = degrees * PI / 360;
    const Vec3 a = *unit(axis);
    return {a.x * std::sin(h), a.y * std::sin(h), a.z * std::sin(h), std::cos(h)};
}
Quat conj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

/// Two ports placed in a world frame, read the way kRPC reports them: everything in the own port's frame (its axes
/// rotated to the world by `own`; x right, y out of the port, z out of its bottom).
Docking synthetic(const Quat& own, const Vec3& own_at, const Quat& target, const Vec3& target_at, const Vec3& velocity) {
    Docking d;
    d.target = Docking::Target::Port;
    d.geometry = true;
    d.position = rotate(conj(own), target_at - own_at);
    d.velocity = rotate(conj(own), velocity);
    d.facing = rotate(conj(own), rotate(target, {0, 1, 0}));
    d.bottom = rotate(conj(own), rotate(target, {0, 0, 1}));
    return d;
}

}  // namespace

TEST(docking_solution_from_synthetic_port_frames) {
    const Quat head_on = axis_angle({0, 0, 1}, 180);  // facing back at the own port, tops together
    // Head on, 20 m ahead, 0.5 m right and 0.3 m up (up is -z), closing at 0.8 m/s: aligned and on axis.
    for (const Quat& world : {Quat{}, axis_angle({1, 2, -3}, 71), axis_angle({-4, .5, 1}, 200)}) {
        // The same scene turned anywhere in the world: the own port's frame sees the same thing.
        const Vec3 at = rotate(world, {.5, 20, -.3}), v = rotate(world, {0, -.8, 0});
        const auto s = solve_docking(synthetic(world, {100, -50, 7}, world * head_on, Vec3{100, -50, 7} + at, v));
        CHECK(s);
        CHECK_NEAR(s->distance, std::sqrt(.25 + 400 + .09), 1e-9);
        CHECK_NEAR(s->axial, 20, 1e-9);
        CHECK_NEAR(s->x, .5, 1e-9);
        CHECK_NEAR(s->y, .3, 1e-9);
        CHECK_NEAR(s->closure, .8 * 20 / s->distance, 1e-9);
        CHECK_NEAR(s->vx, 0, 1e-9);
        CHECK_NEAR(*s->yaw, 0, 1e-7);
        CHECK_NEAR(*s->pitch, 0, 1e-7);
        CHECK_NEAR(*s->roll, 0, 1e-7);
        CHECK_NEAR(*s->off_axis, std::hypot(.5, .3), 1e-9);
        CHECK_NEAR(*s->cone, std::atan2(std::hypot(.5, .3), 20) * 180 / PI, 1e-7);
        CHECK(s->aligned && s->on_axis && !s->too_fast);
        CHECK_NEAR(s->speed_limit, docking_speed_limit(s->distance), 1e-12);
    }
    // The target port turned 10 degrees: its axis reversed points 10 degrees right, so steer right (+yaw).
    auto s = solve_docking(synthetic({}, {}, axis_angle({0, 0, 1}, 170), {0, 30, 0}, {}));
    CHECK(s && std::fabs(*s->yaw - 10) < 1e-7 && std::fabs(*s->pitch) < 1e-7 && !s->aligned);
    CHECK(s->on_axis == false);  // 30 m out on our axis is 5.2 m off its (tilted) axis: 10 degrees
    CHECK_NEAR(*s->cone, 10, 1e-7);
    // Tilted about our right axis: its axis reversed points up, so pitch up.
    s = solve_docking(synthetic({}, {}, head_on * axis_angle({1, 0, 0}, 4), {0, 30, 0}, {}));
    CHECK(s && std::fabs(std::fabs(*s->pitch) - 4) < 1e-7 && std::fabs(*s->yaw) < 1e-7);
    // Rolled about its own axis by 25 degrees: roll +25 brings the tops together; 3 degrees is within the band.
    s = solve_docking(synthetic({}, {}, head_on * axis_angle({0, 1, 0}, 25), {0, 30, 0}, {}));
    CHECK(s && std::fabs(*s->roll - 25) < 1e-7 && s->aligned);
    s = solve_docking(synthetic({}, {}, head_on * axis_angle({0, 1, 0}, -3), {0, 30, 0}, {}));
    CHECK(s && std::fabs(*s->roll + 3) < 1e-7);
    // Closing too fast for the distance; opening (negative closure); behind the port.
    s = solve_docking(synthetic({}, {}, head_on, {0, 10, 0}, {0, -1.5, 0}));
    CHECK(s && s->too_fast && std::fabs(s->speed_limit - 1) < 1e-12);
    s = solve_docking(synthetic({}, {}, head_on, {0, 10, 0}, {.2, .3, -.1}));
    CHECK(s && s->closure < 0 && !s->too_fast && std::fabs(s->vx - .2) < 1e-12 && std::fabs(s->vy - .1) < 1e-12);
    s = solve_docking(synthetic({}, {}, head_on, {0, -5, 0}, {}));
    CHECK(s && s->axial < 0 && !s->on_axis);
    // A vessel's centre of mass: no axis, so no alignment, roll or cone.
    Docking com = synthetic({}, {}, head_on, {1, 40, 2}, {0, -1, 0});
    com.target = Docking::Target::Vessel, com.facing.reset(), com.bottom.reset();
    s = solve_docking(com);
    CHECK(s && !s->yaw && !s->pitch && !s->roll && !s->cone && !s->aligned && !s->on_axis);
    // No geometry, or a broken value: nothing to show.
    Docking none;
    CHECK(!solve_docking(none));
    Docking broken = synthetic({}, {}, head_on, {0, 10, 0}, {});
    broken.position.x = std::numeric_limits<double>::quiet_NaN();
    CHECK(!solve_docking(broken));
}

TEST(docking_scale_and_speed_limit) {
    CHECK_EQ(docking_scale(0), .5);
    CHECK_EQ(docking_scale(.43), .5);
    CHECK_EQ(docking_scale(.44), 1.0);
    CHECK_EQ(docking_scale(.8), 1.0);
    CHECK_EQ(docking_scale(.95), 2.0);
    CHECK_EQ(docking_scale(3), 5.0);
    CHECK_EQ(docking_scale(-40), 50.0);
    CHECK_EQ(docking_scale(90), 200.0);
    CHECK_EQ(docking_scale(std::numeric_limits<double>::infinity()), .5);
    CHECK_EQ(docking_speed_limit(1), .2);
    CHECK_NEAR(docking_speed_limit(20), 2, 1e-12);
    CHECK_EQ(docking_speed_limit(1000), 5.0);
}

TEST(docking_demo_approach_closes_then_docks) {
    // --demo's approach: geometry while closing, the velocity is the position's rate, then docked.
    double last = 1e9;
    for (double t = 0; t < 85; t += 5) {
        const Docking d = demo_docking(t);
        const auto s = solve_docking(d);
        CHECK(s && d.own_state == "ready" && d.target == Docking::Target::Port);
        CHECK(s->distance < last);
        last = s->distance;
        const double before = solve_docking(demo_docking(t - .01))->distance;
        const double after = solve_docking(demo_docking(t + .01))->distance;
        CHECK_NEAR(s->closure, (before - after) / .02, 1e-3);
    }
    const Docking docked = demo_docking(90);
    CHECK(!docked.geometry && docked.own_state == "docked" && !docked.docked_to.empty());
    CHECK(demo_docking(150).geometry);  // the loop starts again
}

// ------------------------------------------------------------------------------------------- Pi screen source switch
TEST(screen_target_file_parses_game_and_sim_only) {
    CHECK(parse_screen_target("source = \"sim\"\n") == ScreenTarget::Sim);
    CHECK(parse_screen_target("# chosen on the page\nsource = \"game\"  # default\n") == ScreenTarget::Game);
    std::string why;
    CHECK(!parse_screen_target("source = \"both\"\n", &why));
    CHECK(why.find("neither") != std::string::npos);
    CHECK(!parse_screen_target("", &why));
    CHECK(!parse_screen_target("source = \n", &why));
    CHECK_EQ(std::string(screen_target_name(ScreenTarget::Sim)), "sim");
    CHECK_EQ(screen_applied_file("/home/p/dev/run/ksphmi/source.toml"), "/home/p/dev/run/ksphmi/source.applied");
}

TEST(screen_source_file_comes_from_the_unit_or_the_private_state_folder) {
    check::unset_env("KSPHMI_SOURCE_FILE");
    check::set_env("KSPHMI_LOCAL_CONFIG", "/dev/null");  // tests and screenshots: no switch
    CHECK_EQ(screen_source_file(), "");
    check::set_env("KSPHMI_LOCAL_CONFIG", "/home/p/dev/run/ksphmi/config.local.toml");
    CHECK_EQ(screen_source_file(), "/home/p/dev/run/ksphmi/source.toml");
    check::set_env("KSPHMI_SOURCE_FILE", "/tmp/x/source.toml");
    CHECK_EQ(screen_source_file(), "/tmp/x/source.toml");
    check::unset_env("KSPHMI_SOURCE_FILE");
    check::unset_env("KSPHMI_LOCAL_CONFIG");
    CHECK_EQ(screen_source_file(), "");
}

TEST(simulator_target_is_the_pis_kspsim_without_discovery) {
    KrpcSource::Options game;
    game.address = "Alan-TR.local";
    game.prefer_mac = "74:d4:dd:07:e7:ed";
    game.rate_hz = 7;
    const KrpcSource::Options sim = simulator_options(game);
    CHECK_EQ(sim.address, "127.0.0.1");
    CHECK(sim.rpc_port == 50010 && sim.stream_port == 50011 && sim.context_port == 50012);
    CHECK(!sim.discovery && sim.prefer_mac.empty());
    CHECK_EQ(sim.label, "SIMULATOR");
    CHECK_NEAR(sim.rate_hz, 7, 1e-12);
    CHECK(game.label.empty() && game.rpc_port == 50000);
}

TEST(simulator_art_is_kept_apart_from_the_games) {
    // Disk: the simulator target caches its art beside the game's, never in the same dirs.
    KrpcSource::Options game;
    const KrpcSource::Options sim = simulator_options(game);
    CHECK(game.cache_scope.empty());
    CHECK_EQ(sim.cache_scope, "sim");
    CHECK_EQ(scoped_cache_dir("/home/p/.cache/ksphmi/looks", game.cache_scope), "/home/p/.cache/ksphmi/looks");
    CHECK_EQ(scoped_cache_dir("/home/p/.cache/ksphmi/looks", sim.cache_scope), "/home/p/.cache/ksphmi/looks-sim");
    CHECK_EQ(scoped_cache_dir("", sim.cache_scope), "");  // no cache stays no cache

    // Memory: the game's looks, then the simulator (2026-12-04: its Kerbin stayed on the game's LINK SEARCH screen).
    auto look = [](const std::string& hash) {
        auto l = std::make_shared<BodyLook>();
        l->width = 2, l->height = 1, l->hash = hash, l->rgb.assign(6, 9);
        auto all = std::make_shared<BodyLooks>();
        (*all)["Kerbin"] = l;
        return std::shared_ptr<const BodyLooks>(all);
    };
    auto details = std::make_shared<const BodyDetails>();
    auto reliefs = std::make_shared<const BodyReliefs>();
    auto art = std::make_shared<const GameArt>();
    HeldLooks held;
    CHECK(!held.take("", look("game0001"), details, reliefs, art));
    CHECK(!held.take("", nullptr, nullptr, nullptr, nullptr));  // a sample without looks keeps them
    CHECK_EQ(held.looks()->at("Kerbin")->hash, "game0001");
    CHECK(held.details() && held.reliefs() && held.game_art());
    // Switched to the simulator: nothing of the game's is shown, even before the simulator sends anything.
    CHECK(held.take("SIMULATOR", nullptr, nullptr, nullptr, nullptr));
    CHECK(!held.looks() && !held.details() && !held.reliefs() && !held.game_art());
    CHECK(!held.take("SIMULATOR", look("sim00001"), nullptr, nullptr, nullptr));
    CHECK_EQ(held.looks()->at("Kerbin")->hash, "sim00001");
    // Back to the game, still searching for it: the waiting screen gets no look (the bundled illustration).
    CHECK(held.take("", nullptr, nullptr, nullptr, nullptr));
    CHECK(!held.looks());
    CHECK_EQ(held.source(), "");
    CHECK(!held.take("", look("game0001"), nullptr, nullptr, nullptr));
    CHECK_EQ(held.looks()->at("Kerbin")->hash, "game0001");
}

namespace {
// A target that records the commands and flags it receives.
struct SwitchLog {
    std::mutex mutex;
    std::vector<std::string> lines;
    void add(const std::string& s) {
        std::lock_guard<std::mutex> lock(mutex);
        lines.push_back(s);
    }
    int count(const std::string& s) {
        std::lock_guard<std::mutex> lock(mutex);
        return static_cast<int>(std::count(lines.begin(), lines.end(), s));
    }
};
class RecordingTarget : public Source {
public:
    RecordingTarget(std::string tag, SwitchLog& log) : Source("Recording"), tag_(std::move(tag)), log_(log) {
        Snapshot s;
        s.source_label = tag_ == "sim" ? "SIMULATOR" : "";
        s.detail = tag_;
        Source::publish(s);
    }
    ~RecordingTarget() override {
        stop();
        log_.add(tag_ + " destroyed");
    }
    void command(const Command& c) override { log_.add(tag_ + " " + command_name(c)); }
    void set_map(bool shown) override { log_.add(tag_ + (shown ? " map on" : " map off")); }

protected:
    void run() override {
        while (!wait(1)) {
        }
    }

private:
    std::string tag_;
    SwitchLog& log_;
};

void write_text(const std::string& path, const std::string& text) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << text;
    }
    std::filesystem::rename(tmp, path);
}

template <class F>
bool wait_for(F ready, double seconds = 5) {
    const double end = monotonic() + seconds;
    while (monotonic() < end) {
        if (ready()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return ready();
}
}  // namespace

TEST(switch_source_follows_the_control_file_and_sends_commands_only_to_the_current_target) {
    const std::string dir = check::make_temp_dir("ksphmi-switch");
    const std::string control = dir + "/source.toml", applied = screen_applied_file(control);
    SwitchLog log;
    SwitchSource src([&](ScreenTarget t) { return std::make_unique<RecordingTarget>(screen_target_name(t), log); },
                     control, applied, 0.05);
    src.set_map(true);
    src.start();
    // No file: the game, the default.
    CHECK(wait_for([&] { return src.latest()->detail == "game"; }));
    CHECK(src.target() == ScreenTarget::Game);
    CHECK_EQ(log.count("game map on"), 1);  // flags set before the switch reach the target
    CHECK(wait_for([&] { return std::filesystem::exists(applied); }));
    Command sas{Command::ToggleSas};
    src.command(sas);
    CHECK_EQ(log.count("game " + command_name(sas)), 1);

    write_text(control, "source = \"sim\"\n");
    CHECK(wait_for([&] { return src.latest()->source_label == "SIMULATOR"; }));
    CHECK(src.target() == ScreenTarget::Sim);
    CHECK(wait_for([&] { return log.count("game destroyed") == 1; }));  // the old target is stopped
    CHECK_EQ(log.count("sim map on"), 1);
    src.command(sas);
    CHECK_EQ(log.count("sim " + command_name(sas)), 1);
    CHECK_EQ(log.count("game " + command_name(sas)), 1);  // nothing more reached the game
    {
        std::ifstream in(applied);
        std::stringstream text;
        text << in.rdbuf();
        CHECK(parse_screen_target(text.str()) == ScreenTarget::Sim);
    }

    // An invalid file keeps the current target; a valid one switches back.
    write_text(control, "source = \"nonsense\"\n");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(src.target() == ScreenTarget::Sim);
    write_text(control, "source = \"game\"\n");
    CHECK(wait_for([&] { return src.target() == ScreenTarget::Game && src.latest()->detail == "game"; }));
    CHECK_EQ(src.switches(), 2);
    src.stop();
    check::remove_dir(dir);
}

TEST(switch_source_retargets_krpc_between_the_game_and_the_simulator_endpoints) {
    // Two fake kRPC servers stand for the game PC and kspsim; neither has a vessel (NoVessel loop).
    FakeServer game_server([](const std::string&, const std::vector<std::string>&) { return FakeResult{"", true}; });
    FakeServer sim_server([](const std::string&, const std::vector<std::string>&) { return FakeResult{"", true}; });
    KrpcSource::Options game;
    game.address = "127.0.0.1";
    game.rpc_port = game_server.rpc_port;
    game.stream_port = game_server.stream_port;
    game.context_port = 9;  // nobody answers: no scene
    game.discovery = false;
    game.retry_seconds = 0.1;
    KrpcSource::Options sim = simulator_options(game);
    sim.rpc_port = sim_server.rpc_port;
    sim.stream_port = sim_server.stream_port;
    sim.context_port = 9;
    const std::string dir = check::make_temp_dir("ksphmi-switch-krpc");
    const std::string control = dir + "/source.toml";
    write_text(control, "source = \"sim\"\n");  // chosen before a restart: the simulator from the start
    SwitchSource src(
        [&](ScreenTarget t) -> std::unique_ptr<Source> {
            return std::make_unique<KrpcSource>(t == ScreenTarget::Sim ? sim : game);
        },
        control, screen_applied_file(control), 0.05);
    src.start();
    CHECK(wait_for([&] { return src.latest()->state == State::NoVessel && sim_server.calls > 0; }));
    auto s = src.latest();
    CHECK_EQ(s->source_label, "SIMULATOR");
    CHECK(s->server.find("SIMULATOR") == 0);
    CHECK(s->server.find(std::to_string(sim_server.rpc_port)) != std::string::npos);
    CHECK_EQ(game_server.calls.load(), 0);  // the game was never asked

    write_text(control, "source = \"game\"\n");
    CHECK(wait_for([&] {
        auto now = src.latest();
        return now->state == State::NoVessel && now->source_label.empty() && game_server.calls > 0;
    }));
    CHECK_EQ(src.latest()->server, "kRPC 127.0.0.1:" + std::to_string(game_server.rpc_port));
    const int sim_calls = sim_server.calls;
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    CHECK_EQ(sim_server.calls.load(), sim_calls);  // the simulator's session is closed
    src.stop();
    check::remove_dir(dir);
}

// The single caution every skin shows follows one order (owner, 2026-12-05):
// NO LINK > NO DATA > PE SURF > PE ATMO > LOW PWR > LOW FUEL > ESCAPE.
TEST(top_caution_follows_the_shared_priority_order) {
    const double now = 1000;
    auto flight = [&] {
        Snapshot s;
        s.state = State::Flight, s.received = now, s.situation = "orbiting";
        s.periapsis = 100000, s.atmosphere_depth = 70000, s.eccentricity = .1;
        Systems sys;
        sys.resources = {{"ElectricCharge", 100.0, 100.0}, {"LiquidFuel", 100.0, 100.0}};
        s.systems = sys;
        return s;
    };
    Snapshot s = flight();
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::None);
    // Pairwise: each caution beats the next one in the order.
    auto top = [&](CautionFlags f) { return top_caution(f); };
    CautionFlags f;
    f.no_link = f.no_data = true;
    CHECK(top(f) == Caution::NoLink);
    f = {}, f.no_data = f.pe_surf = true;
    CHECK(top(f) == Caution::NoData);
    f = {}, f.pe_surf = f.pe_atmo = true;
    CHECK(top(f) == Caution::PeSurf);
    f = {}, f.pe_atmo = f.low_power = true;
    CHECK(top(f) == Caution::PeAtmo);
    f = {}, f.low_power = f.low_fuel = true;
    CHECK(top(f) == Caution::LowPower);
    f = {}, f.low_fuel = f.escape = true;
    CHECK(top(f) == Caution::LowFuel);
    f = {}, f.escape = true;
    CHECK(top(f) == Caution::Escape);
    CHECK(caution_red(Caution::PeSurf) && caution_red(Caution::NoLink, true) && !caution_red(Caution::NoLink));
    CHECK(!caution_red(Caution::PeAtmo) && !caution_red(Caution::LowFuel) && !caution_red(Caution::Escape));
    // From a snapshot: an impact on a hyperbolic arc with little fuel shows PE SURF; above the air, LOW FUEL.
    s.eccentricity = 1.3, s.periapsis = -40000, s.vertical_speed = -200;
    s.systems->resources[1].amount = 10.0;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::PeSurf);
    s.periapsis = 40000;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::PeAtmo);
    s.periapsis = 250000;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::LowFuel);
    s.systems->resources[0].amount = 5.0;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::LowPower);
    // A stale sample: NO DATA over everything in flight.
    s.received = now - 10;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::NoData);
    // Climbing out (every ascent) or level with the periapsis still below the surface is no caution, so LOW PWR and
    // LOW FUEL show; falling is. A periapsis in the air warns both ways.
    s = flight();
    s.situation = "flying", s.periapsis = -550000;
    s.systems->resources[1].amount = 10.0;
    for (double speed : {300.0, 0.0, -FALLING_SPEED}) {
        s.vertical_speed = speed;
        const auto up = caution_flags(s, now, resource_fraction(s, "LiquidFuel"));
        CHECK(!up.pe_surf && top_caution(up) == Caution::LowFuel && other_cautions(up) == 0);
        CHECK(periapsis_level(s) == Level::Normal);
    }
    s.vertical_speed = -FALLING_SPEED - 1;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::PeSurf);
    CHECK(periapsis_level(s) == Level::Bad);
    s.vertical_speed = 300, s.periapsis = 40000;
    CHECK(top_caution(caution_flags(s, now, resource_fraction(s, "LiquidFuel"))) == Caution::PeAtmo);
    // On the ground the periapsis cautions are off: a ballistic arc means nothing there.
    for (const char* situation : {"landed", "splashed", "pre_launch", "PreLaunch"}) {
        Snapshot g = flight();
        g.situation = situation, g.periapsis = -500000;
        const auto gf = caution_flags(g, now, resource_fraction(g, "LiquidFuel"));
        CHECK(!gf.pe_surf && !gf.pe_atmo);
        CHECK(top_caution(gf) == Caution::None);
    }
    // Outside flight only the link cautions count.
    Snapshot searching;
    searching.periapsis = -1, searching.eccentricity = 2;
    CHECK(top_caution(caution_flags(searching, now, 0.0)) == Caution::NoLink);
    // The count of the other active cautions, shown as "+N" after the legend.
    f = {};
    CHECK_EQ(other_cautions(f), 0);
    f.escape = true;
    CHECK_EQ(other_cautions(f), 0);
    f.no_data = f.pe_surf = f.low_fuel = true;
    CHECK_EQ(other_cautions(f), 3);
    CHECK(top(f) == Caution::NoData);
    CHECK(caution_text(caution_legend(top(f)), other_cautions(f)) == "NO DATA +3");
    CHECK(caution_text("ESCAPE", 0) == "ESCAPE");
    CHECK(std::string(caution_legend(Caution::PeSurf)) == "PE SURF");
    CHECK(std::string(caution_legend(Caution::LowPower)) == "LOW PWR");
}

// R-007 (owner, 2026-12-05): one link vocabulary in every skin. SEARCHING amber before the first link, LINK LOST red
// only after a link dropped (Source::publish remembers it), NO DATA 10s amber when stale, LIVE / CONNECTED green.
namespace {
class PublishProbe : public Source {
public:
    PublishProbe() : Source("probe") {}
    void send(State st) {
        Snapshot s;
        s.state = st;
        publish(std::move(s));
    }

protected:
    void run() override {}
};
}  // namespace

TEST(link_status_maps_every_state_to_one_vocabulary) {
    const double now = 1000;
    Snapshot s;
    CHECK(link_status(s, now) == LinkStatus::Searching);
    CHECK(link_status_text(LinkStatus::Searching, s, now) == "SEARCHING");
    CHECK(link_status_level(LinkStatus::Searching) == Level::Warn);
    s.link_lost = true;
    CHECK(link_status(s, now) == LinkStatus::LinkLost);
    CHECK(link_status_text(LinkStatus::LinkLost, s, now) == "LINK LOST");
    CHECK(link_status_level(LinkStatus::LinkLost) == Level::Bad);
    s = {};
    s.state = State::NoVessel, s.received = now - 60;  // outside flight nothing goes stale
    CHECK(link_status(s, now) == LinkStatus::Connected);
    CHECK(link_status_text(LinkStatus::Connected, s, now) == "CONNECTED");
    CHECK(link_status_level(LinkStatus::Connected) == Level::Normal);
    s.state = State::Flight, s.received = now - .5;
    CHECK(link_status(s, now) == LinkStatus::Live);
    CHECK(link_status_text(LinkStatus::Live, s, now) == "LIVE");
    CHECK(link_status_level(LinkStatus::Live) == Level::Normal);
    s.received = now - 10.4;
    CHECK(link_status(s, now) == LinkStatus::NoData);
    CHECK(link_status_text(LinkStatus::NoData, s, now) == "NO DATA 10s");
    CHECK(link_status_level(LinkStatus::NoData) == Level::Warn);
    // The caution legends and colours follow: NO LINK reads SEARCHING (amber) or LINK LOST (red).
    Snapshot lost;
    lost.link_lost = true;
    const CautionFlags lf = caution_flags(lost, now, std::nullopt);
    CHECK(lf.no_link && lf.link_lost && top_caution(lf) == Caution::NoLink);
    CHECK(std::string(caution_legend(Caution::NoLink, lf.link_lost)) == "LINK LOST");
    CHECK(caution_red(Caution::NoLink, lf.link_lost));
    const CautionFlags sf = caution_flags(Snapshot{}, now, std::nullopt);
    CHECK(sf.no_link && !sf.link_lost);
    CHECK(std::string(caution_legend(Caution::NoLink, sf.link_lost)) == "SEARCHING");
    CHECK(!caution_red(Caution::NoLink, sf.link_lost));
    // A source marks LINK LOST only once a published snapshot had a link.
    PublishProbe probe;
    probe.send(State::Connecting);
    CHECK(!probe.latest()->link_lost);
    probe.send(State::NoVessel);
    CHECK(!probe.latest()->link_lost);
    probe.send(State::Connecting);
    CHECK(probe.latest()->link_lost);
    probe.send(State::Flight);
    CHECK(!probe.latest()->link_lost);
    probe.send(State::Connecting);
    CHECK(probe.latest()->link_lost);
}

// R-001c and R-020 (owner, 2026-12-05): PERIAPSIS is red below the surface, amber inside the atmosphere and plain on
// the ground; a resource readout is red at or below 10 %, amber at or below 25 % (Steampunk's thresholds; Apollo's
// bars use < and keep their own comparison), plain otherwise or when the amount is unknown.
TEST(periapsis_and_resource_levels_follow_the_approved_thresholds) {
    Snapshot s;
    s.state = State::Flight, s.situation = "orbiting", s.atmosphere_depth = 70000;
    s.periapsis = -1, s.vertical_speed = -200;
    CHECK(periapsis_level(s) == Level::Bad);
    s.periapsis = 0;
    CHECK(periapsis_level(s) == Level::Warn);
    s.periapsis = 69999;
    CHECK(periapsis_level(s) == Level::Warn);
    s.periapsis = 70000;
    CHECK(periapsis_level(s) == Level::Normal);
    for (const char* situation : {"landed", "splashed", "pre_launch"}) {
        s.situation = situation;
        for (double pe : {-600000.0, 30000.0}) {
            s.periapsis = pe;
            CHECK(periapsis_level(s) == Level::Normal);
        }
    }
    // A world without air: any periapsis above the surface is plain.
    s.situation = "sub_orbital", s.atmosphere_depth = 0, s.periapsis = 5;
    CHECK(periapsis_level(s) == Level::Normal);
    CHECK(resource_level(std::nullopt) == Level::Normal);
    CHECK(resource_level(0.0) == Level::Bad);
    CHECK(resource_level(0.10) == Level::Bad);
    CHECK(resource_level(0.1001) == Level::Warn);
    CHECK(resource_level(0.25) == Level::Warn);
    CHECK(resource_level(0.2501) == Level::Normal);
    CHECK(resource_level(1.0) == Level::Normal);
    // R-005: the redundant word follows the same thresholds.
    CHECK_EQ(std::string(resource_tag(0.10)), std::string("CRIT"));
    CHECK_EQ(std::string(resource_tag(0.1001)), std::string("LOW"));
    CHECK_EQ(std::string(resource_tag(0.25)), std::string("LOW"));
    CHECK_EQ(std::string(resource_tag(0.2501)), std::string(""));
    CHECK_EQ(std::string(resource_tag(std::nullopt)), std::string(""));
    // The longest counts the windows must hold: NO LINK and NO DATA exclude each other, so do PE SURF and PE ATMO.
    CautionFlags all;
    all.no_data = all.pe_atmo = all.low_power = all.low_fuel = all.escape = true;
    CHECK(caution_text(caution_legend(top_caution(all)), other_cautions(all)) == "NO DATA +4");
    all.pe_atmo = false, all.pe_surf = true;
    CHECK(caution_text(caution_legend(top_caution(all)), other_cautions(all)) == "NO DATA +4");
    // A resource the vessel lacks, or with unknown amounts, raises no caution.
    Snapshot dry;
    dry.state = State::Flight, dry.situation = "orbiting", dry.periapsis = 100000, dry.atmosphere_depth = 70000;
    Systems sys;
    sys.resources = {{"ElectricCharge", std::nullopt, 100.0}};
    dry.systems = sys;
    const CautionFlags none = caution_flags(dry, 0, resource_fraction(dry, "LiquidFuel"));
    CHECK(!none.low_power && !none.low_fuel && top_caution(none) == Caution::None);
}
