#include "events.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "fmt.hpp"

namespace ksphmi {
namespace {

constexpr double TAU = 6.283185307179586;

bool ahead(double t) { return std::isfinite(t) && t >= 0; }

std::string upper(std::string text) {
    for (char& ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return text;
}

// Mean anomaly at true anomaly `nu` (radians) for eccentricity e: elliptic (e < 1) or hyperbolic (e > 1).
double mean_anomaly(double nu, double e) {
    if (e < 1) {
        const double E = 2 * std::atan2(std::sqrt(1 - e) * std::sin(nu / 2), std::sqrt(1 + e) * std::cos(nu / 2));
        return E - e * std::sin(E);
    }
    const double H = 2 * std::atanh(std::sqrt((e - 1) / (e + 1)) * std::tan(nu / 2));
    return e * std::sinh(H) - H;
}

}  // namespace

std::optional<double> seconds_to_radius(const Snapshot& s, double radius) {
    const double a = s.semi_major_axis, e = s.eccentricity, nu = s.true_anomaly;
    if (!std::isfinite(a) || !std::isfinite(e) || !std::isfinite(nu) || !(radius > 0) || e < 1e-9) return std::nullopt;
    if (!(s.body_radius + s.altitude > radius)) return std::nullopt;  // already below it
    const double p = a * (1 - e * e);                                // semi-latus rectum (a < 0 when open)
    if (!(p > 0)) return std::nullopt;
    const double c = (p / radius - 1) / e;
    if (!(c > -1 && c < 1)) return std::nullopt;  // the conic stays above (or below) that radius
    const double crossing = -std::acos(c);       // the inbound crossing, before periapsis
    if (e < 1) {
        if (!(s.period > 0) || !std::isfinite(s.period)) return std::nullopt;
        double dt = (mean_anomaly(crossing, e) - mean_anomaly(nu, e)) / TAU * s.period;
        dt = std::fmod(dt, s.period);
        if (dt < 0) dt += s.period;
        return dt;
    }
    if (std::fabs(nu) >= std::acos(-1 / e)) return std::nullopt;  // beyond the asymptote: bad sample
    const double mu = s.orbit_state ? s.orbit_state->mu : 0;
    if (!(mu > 0) || !(a < 0)) return std::nullopt;
    const double n = std::sqrt(mu / (-a * -a * -a));
    const double dt = (mean_anomaly(crossing, e) - mean_anomaly(nu, e)) / n;
    if (!(dt >= 0) || !std::isfinite(dt)) return std::nullopt;  // already past periapsis, leaving
    return dt;
}

std::vector<FlightEvent> flight_events(const Snapshot& s) {
    std::vector<FlightEvent> events;
    if (s.nav && s.nav->node_time && ahead(*s.nav->node_time)) {
        const std::optional<double> dv = s.nav->node_remaining ? s.nav->node_remaining : s.nav->node_dv;
        std::string detail = dv && std::isfinite(*dv) ? "dv " + fmt::speed(std::max(0.0, *dv)) : "";
        if (s.nav->burn_seconds && std::isfinite(*s.nav->burn_seconds))
            detail += (detail.empty() ? "burn " : "  burn ") + fmt::duration(*s.nav->burn_seconds);
        events.push_back({"MANEUVER", *s.nav->node_time, detail});
    }
    // Anything on the ground (a landed ship, a kerbal) has no orbit to speak of: its apsides, "atmosphere entry" and "impact" belong to the
    // ballistic arc of the planet's rotation, never to anything that will happen.
    const bool ground = s.on_ground();
    const bool closed = s.eccentricity < 1;
    if (!ground && closed && ahead(s.time_to_apoapsis))
        events.push_back({"APOAPSIS", s.time_to_apoapsis, fmt::distance(s.apoapsis)});

    const double surface = s.body_radius;
    const double top = s.body_radius + s.atmosphere_depth;
    std::optional<double> atmosphere, impact;
    if (!ground && s.atmosphere_depth > 0 && s.periapsis < s.atmosphere_depth) atmosphere = seconds_to_radius(s, top);
    if (!ground && s.periapsis < 0) impact = seconds_to_radius(s, surface);
    if (atmosphere) events.push_back({"ATMOSPHERE", *atmosphere, fmt::distance(s.atmosphere_depth), false, true});
    std::string impact_detail = "sea level, no drag";
    if (!ground && s.descent) {  // KSPHMIFlight.Descent: the real ground, wherever the path meets it
        impact = std::max(0.0, s.descent->in - std::max(0.0, s.received - s.descent_at));
        impact_detail = "terrain, no drag";
    }
    if (impact) events.push_back({"SURFACE", *impact, impact_detail, false, true});
    // A periapsis under the surface is never reached: SURFACE comes first.
    if (!ground && s.periapsis >= 0 && ahead(s.time_to_periapsis))
        events.push_back({"PERIAPSIS", s.time_to_periapsis, fmt::distance(s.periapsis)});

    if (std::isfinite(s.ut)) {
        for (const Encounter& e : s.encounters) {
            if (!(e.ut > s.ut)) continue;
            const std::optional<double> pe = e.periapsis_altitude();
            events.push_back({"SOI " + upper(e.body), e.ut - s.ut,
                              pe && std::isfinite(*pe) ? "Pe " + fmt::distance(*pe) : "", e.planned});
        }
        if (s.approach && s.approach->ut > s.ut) {
            std::string detail = fmt::distance(s.approach->distance());
            if (s.target_orbit && !s.target_orbit->name.empty()) detail += "  " + s.target_orbit->name;
            events.push_back({"CLOSEST", s.approach->ut - s.ut, detail, s.approach->planned});
        }
    }
    // Soonest first. Events at practically the same time (a node on an apsis) come from different streams whose
    // samples are a few frames apart: a plain sort would swap them back and forth. Within that tolerance the order
    // they were listed in above wins, so the rows hold still.
    const std::optional<double> rate = s.warp_rate ? s.warp_rate : s.cockpit ? s.cockpit->warp_rate : std::nullopt;
    const double warp = rate && std::isfinite(*rate) ? std::max(1.0, *rate) : 1.0;
    auto tied = [&](double a, double b) {
        return std::fabs(a - b) <= std::max({2.0, 0.01 * std::min(a, b), 0.25 * warp});
    };
    std::vector<size_t> rank(events.size());
    for (size_t i = 0; i < rank.size(); ++i) rank[i] = i;
    std::stable_sort(rank.begin(), rank.end(), [&](size_t a, size_t b) { return events[a].seconds < events[b].seconds; });
    for (size_t i = 1; i < rank.size(); ++i)
        for (size_t j = i; j > 0 && rank[j] < rank[j - 1] && tied(events[rank[j]].seconds, events[rank[j - 1]].seconds); --j)
            std::swap(rank[j], rank[j - 1]);
    std::vector<FlightEvent> sorted;
    sorted.reserve(events.size());
    for (size_t i : rank) sorted.push_back(std::move(events[i]));
    return sorted;
}

bool eva_card_left(const Snapshot& s) { return s.eva() && flight_events(s).empty(); }

}  // namespace ksphmi
