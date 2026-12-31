// The single flight caution every skin shows (owner, 2026-12-05): one priority order for Apollo's fourth lamp,
// Steampunk's CAUTION lamp, the KSP1/KSP2 status button and Classic's header word. Pure logic, no SDL.
#pragma once

#include <array>
#include <optional>
#include <string>

#include "model.hpp"

namespace ksphmi {

/// In priority order: the first active one is the caution shown.
enum class Caution { NoLink, NoData, PeSurf, PeAtmo, LowPower, LowFuel, Escape, None };

/// NO LINK > NO DATA > PE SURF > PE ATMO > LOW PWR > LOW FUEL > ESCAPE.
constexpr std::array<Caution, 7> CAUTION_ORDER = {Caution::NoLink, Caution::NoData,   Caution::PeSurf, Caution::PeAtmo,
                                                  Caution::LowPower, Caution::LowFuel, Caution::Escape};

/// Which cautions are active. Each skin keeps its own inputs (its fuel measure); the order is shared.
struct CautionFlags {
    bool no_link = false;    ///< no game link (State::Connecting): SEARCHING, or LINK LOST once a link existed
    bool link_lost = false;  ///< no_link after a link had been up (Snapshot::link_lost): red, not amber
    bool no_data = false;    ///< a flight snapshot not refreshed for 3 s
    bool pe_surf = false;    ///< falling() with the periapsis below the surface (red)
    bool pe_atmo = false;    ///< in flight, off the ground, periapsis in the atmosphere
    bool low_power = false;  ///< in flight, ElectricCharge at or below gauges::WARN_BELOW
    bool low_fuel = false;   ///< in flight, the skin's fuel fraction at or below gauges::WARN_BELOW
    bool escape = false;     ///< in flight, a hyperbolic orbit
    bool active(Caution c) const;
};

/// The fraction of the first resource with this name, if the vessel has it and both amounts are known.
std::optional<double> resource_fraction(const Snapshot& s, const char* name);

/// The fuel fraction a skin's LOW FUEL judges: LiquidFuel, or with `lowest_native` (the KSP1 / KSP2 skins) the lowest
/// of KSP's native propellants when the report lists them (ElectricCharge aside).
std::optional<double> caution_fuel(const Snapshot& s, bool lowest_native);

/// Coming down faster than FALLING_SPEED. A periapsis below the surface warns only then: every ascent has one until it
/// is nearly in orbit, and a red caution all the way up hid LOW PWR and LOW FUEL. The margin keeps level flight and
/// the end of a circularization burn from flickering.
constexpr double FALLING_SPEED = 10;  // m/s
bool falling(const Snapshot& s);

/// The shared inputs; `fuel` is the skin's fuel fraction (LiquidFuel, or KSP's lowest native resource).
/// Periapsis cautions are off on the ground: a ballistic arc there means nothing.
CautionFlags caution_flags(const Snapshot& s, double now, std::optional<double> fuel);

/// The first active caution in CAUTION_ORDER, or Caution::None.
Caution top_caution(const CautionFlags& flags);

/// How many active cautions the shown one hides (the "+N" after its legend): all active ones but the first.
int other_cautions(const CautionFlags& flags);

/// The legend with the hidden count: "NO DATA +3", or the legend alone when nothing else is active.
std::string caution_text(const std::string& legend, int others);

/// How a value is coloured where it is shown, apart from the caution window (R-001c, R-020).
enum class Level { Normal, Warn, Bad };

/// PERIAPSIS: Bad below the surface while falling(), Warn inside the atmosphere; Normal on the ground and while
/// climbing out with the periapsis still below the surface, like the cautions.
Level periapsis_level(const Snapshot& s);

/// A resource fraction: Bad at or below gauges::BAD_BELOW, Warn at or below WARN_BELOW, Normal otherwise or unknown.
Level resource_level(std::optional<double> fraction);

/// R-005: the word that repeats a resource's colour for readers who cannot tell amber from green: "CRIT" (Bad),
/// "LOW" (Warn), "" otherwise. Drawn next to the readout in every skin, never instead of the colour.
const char* resource_tag(std::optional<double> fraction);

/// Red (warning) rather than amber (caution): PE SURF, and NO LINK only as LINK LOST (`link_lost`, R-007).
bool caution_red(Caution c, bool link_lost = false);

/// The short legend: NO LINK reads "SEARCHING" (or "LINK LOST" with `link_lost`), then "NO DATA", "PE SURF",
/// "PE ATMO", "LOW PWR", "LOW FUEL", "ESCAPE", "". Apollo's engraved lamp keeps NO LINK; its colour follows these.
const char* caution_legend(Caution c, bool link_lost = false);

/// One link-status vocabulary for every skin's header (R-007, owner 2026-12-05).
enum class LinkStatus {
    Searching,  ///< no link yet: "SEARCHING", amber
    LinkLost,   ///< a link existed and dropped: "LINK LOST", red (the link-lost sound plays then)
    NoData,     ///< a flight snapshot not refreshed for 3 s: "NO DATA 10s", amber
    Live,       ///< in flight with fresh data: "LIVE", green
    Connected,  ///< linked, outside flight: "CONNECTED", green
};

LinkStatus link_status(const Snapshot& s, double now);

/// The word: "SEARCHING", "LINK LOST", "NO DATA 10s" (whole seconds since the sample), "LIVE", "CONNECTED".
std::string link_status_text(LinkStatus st, const Snapshot& s, double now);

/// Warn for SEARCHING and NO DATA, Bad for LINK LOST, Normal (the skin's green) for LIVE and CONNECTED.
Level link_status_level(LinkStatus st);

}  // namespace ksphmi
