#include "cautions.hpp"

#include "gauges.hpp"

namespace ksphmi {

bool CautionFlags::active(Caution c) const {
    switch (c) {
        case Caution::NoLink: return no_link;
        case Caution::NoData: return no_data;
        case Caution::PeSurf: return pe_surf;
        case Caution::PeAtmo: return pe_atmo;
        case Caution::LowPower: return low_power;
        case Caution::LowFuel: return low_fuel;
        case Caution::Escape: return escape;
        case Caution::None: break;
    }
    return false;
}

std::optional<double> resource_fraction(const Snapshot& s, const char* name) {
    if (s.systems)
        for (const auto& r : s.systems->resources)
            if (r.name == name) return r.fraction();
    return std::nullopt;
}

std::optional<double> caution_fuel(const Snapshot& s, bool lowest_native) {
    auto ff = resource_fraction(s, "LiquidFuel");
    if (lowest_native && s.systems && s.systems->native_resources)
        for (const auto& r : s.systems->resources) {
            if (r.name == "ElectricCharge") continue;
            const auto fraction = r.fraction();
            if (fraction && (!ff || *fraction < *ff)) ff = fraction;
        }
    return ff;
}

bool falling(const Snapshot& s) { return s.vertical_speed < -FALLING_SPEED; }

CautionFlags caution_flags(const Snapshot& s, double now, std::optional<double> fuel) {
    CautionFlags f;
    const bool flight = s.state == State::Flight, orbit = flight && !s.on_ground();
    const auto power = resource_fraction(s, "ElectricCharge");
    f.no_link = s.state == State::Connecting;
    f.link_lost = f.no_link && s.link_lost;
    f.no_data = stale(s, now);
    f.pe_surf = orbit && s.periapsis < 0 && falling(s);
    f.pe_atmo = orbit && s.periapsis >= 0 && s.periapsis < s.atmosphere_depth;
    f.low_power = flight && power && *power <= gauges::WARN_BELOW;
    f.low_fuel = flight && fuel && *fuel <= gauges::WARN_BELOW;
    f.escape = flight && s.eccentricity >= 1;
    return f;
}

Caution top_caution(const CautionFlags& flags) {
    for (Caution c : CAUTION_ORDER)
        if (flags.active(c)) return c;
    return Caution::None;
}

int other_cautions(const CautionFlags& flags) {
    int n = 0;
    for (Caution c : CAUTION_ORDER) n += flags.active(c);
    return n > 1 ? n - 1 : 0;
}

std::string caution_text(const std::string& legend, int others) {
    return others > 0 ? legend + " +" + std::to_string(others) : legend;
}

Level periapsis_level(const Snapshot& s) {
    if (s.on_ground()) return Level::Normal;
    if (s.periapsis < 0) return falling(s) ? Level::Bad : Level::Normal;
    return s.periapsis < s.atmosphere_depth ? Level::Warn : Level::Normal;
}

Level resource_level(std::optional<double> fraction) {
    if (!fraction) return Level::Normal;
    return *fraction <= gauges::BAD_BELOW ? Level::Bad : *fraction <= gauges::WARN_BELOW ? Level::Warn : Level::Normal;
}

const char* resource_tag(std::optional<double> fraction) {
    const Level level = resource_level(fraction);
    return level == Level::Bad ? "CRIT" : level == Level::Warn ? "LOW" : "";
}

bool caution_red(Caution c, bool link_lost) { return (c == Caution::NoLink && link_lost) || c == Caution::PeSurf; }

const char* caution_legend(Caution c, bool link_lost) {
    switch (c) {
        case Caution::NoLink: return link_lost ? "LINK LOST" : "SEARCHING";
        case Caution::NoData: return "NO DATA";
        case Caution::PeSurf: return "PE SURF";
        case Caution::PeAtmo: return "PE ATMO";
        case Caution::LowPower: return "LOW PWR";
        case Caution::LowFuel: return "LOW FUEL";
        case Caution::Escape: return "ESCAPE";
        case Caution::None: break;
    }
    return "";
}

LinkStatus link_status(const Snapshot& s, double now) {
    if (s.state == State::Connecting) return s.link_lost ? LinkStatus::LinkLost : LinkStatus::Searching;
    if (stale(s, now)) return LinkStatus::NoData;
    return s.state == State::Flight ? LinkStatus::Live : LinkStatus::Connected;
}

std::string link_status_text(LinkStatus st, const Snapshot& s, double now) {
    switch (st) {
        case LinkStatus::Searching: return "SEARCHING";
        case LinkStatus::LinkLost: return "LINK LOST";
        case LinkStatus::NoData: return "NO DATA " + std::to_string(static_cast<int>(now - s.received)) + "s";
        case LinkStatus::Live: return "LIVE";
        case LinkStatus::Connected: return "CONNECTED";
    }
    return "";
}

Level link_status_level(LinkStatus st) {
    switch (st) {
        case LinkStatus::Searching:
        case LinkStatus::NoData: return Level::Warn;
        case LinkStatus::LinkLost: return Level::Bad;
        case LinkStatus::Live:
        case LinkStatus::Connected: break;
    }
    return Level::Normal;
}

}  // namespace ksphmi
